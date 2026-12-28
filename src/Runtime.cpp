#include "PCH.h"

#include <condition_variable>
#include <cmath>
#include <limits>
#include <stop_token>
#include <string_view>
#include <type_traits>

#include <windows.h>  // after CommonLib

#include "OStimAPI.h"
#include "PPA.h"
#include "SLIFNG_API.h"
#include "Runtime.h"
#include "SceneData.h"
#include "Settings.h"
#include "UI.h"
#include "WidgetModule.h"

namespace OStimAPI
{
	IThreadInterface* Get()
	{
		// Function-local static initialization is serialized by the C++ runtime.
		// The old pointer + bool pair was a data race if two callers made the first query
		// at nearly the same time.
		static IThreadInterface* const api = []() -> IThreadInterface* {
			HMODULE dll = GetModuleHandleA("OStim.dll");
			if (!dll) return nullptr;
			using Request = IThreadInterface* (*)(InterfaceVersion, const char*, Version4);
			auto fn = reinterpret_cast<Request>(reinterpret_cast<void*>(GetProcAddress(dll, "RequestPluginAPI_Thread")));
			return fn ? fn(InterfaceVersion::V1, "OInflation", Version4{ { 1, 0, 0, 0 } }) : nullptr;
		}();
		return api;
	}
}

namespace OInf::Runtime
{
	namespace
	{
		constexpr const char* kSLIFModName = "OInflation";

		// ------------------------------------------------------------------
		// Writes the morphs into SLIF NG by calling its Papyrus functions
		// (SLIF_Morph.morph / SLIF_Morph.unregisterActor). No scripts of our own are needed.
		// ------------------------------------------------------------------
		// ------------------------------------------------------------------
		// Lacrima (tears) is optional. Its functions are looked up by name when needed; nothing is linked,
		// and nothing happens if the mod is not installed.
		// ------------------------------------------------------------------
		struct LacrimaFns
		{
			using CryFn = void (*)(RE::Actor*, float, float);                       // actor, intensity 0-1, seconds
			using CryExFn = void (*)(RE::Actor*, float, float, std::int32_t, float);  // + streams (0 = player's setting), mascara 0-1
			using StopFn = void (*)(RE::Actor*, bool);                              // actor, wipe the tears at once
			using VersionFn = std::uint32_t (*)();
			CryFn   cry{ nullptr };
			StopFn  stop{ nullptr };
			CryExFn cryEx{ nullptr };  // only with interface version 10100 or newer
		};

		const LacrimaFns& Lacrima()
		{
			static const LacrimaFns fns = []() {
				LacrimaFns f;
				if (HMODULE dll = GetModuleHandleA("Lacrima.dll")) {
					f.cry = reinterpret_cast<LacrimaFns::CryFn>(reinterpret_cast<void*>(GetProcAddress(dll, "Lacrima_Cry")));
					f.stop = reinterpret_cast<LacrimaFns::StopFn>(reinterpret_cast<void*>(GetProcAddress(dll, "Lacrima_StopCrying")));
					auto version = reinterpret_cast<LacrimaFns::VersionFn>(reinterpret_cast<void*>(GetProcAddress(dll, "Lacrima_GetInterfaceVersion")));
					if (version && version() >= 10100) f.cryEx = reinterpret_cast<LacrimaFns::CryExFn>(reinterpret_cast<void*>(GetProcAddress(dll, "Lacrima_CryEx")));
				}
				logger::info("OInflation: Lacrima {}", f.cry ? "found (tears are on)" : "not installed (no tears)");
				return f;
			}();
			return fns;
		}

		// Lactis (milk) is optional. It only offers Papyrus functions (LactisNative), so we call those, and only when its
		// DLL is loaded (otherwise Papyrus would fill its log with errors).
		bool LactisLoaded()
		{
			static const bool loaded = GetModuleHandleA("OninusLactis.dll") != nullptr;
			return loaded;
		}

		template <class... Args>
		void CallLactis(const char* function, RE::Actor* actor, Args... args)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm || !actor) return;
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			auto                                                     packed = RE::MakeFunctionArguments((RE::Actor*)actor, std::move(args)...);
			vm->DispatchStaticCall("LactisNative", function, packed, callback);
		}

		constexpr const char* kBulgeModName = "OInflation Bulge";  // legacy save cleanup only

		extern std::atomic<std::uint32_t> g_gameGeneration;

		template <class F>
		void AddMainThreadTask(F&& task)
		{
			const auto generation = g_gameGeneration.load();
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([generation, fn = std::forward<F>(task)]() mutable {
					if (generation != g_gameGeneration.load()) return;  // do not apply work from a previous save/game
					fn();
				});
			}
		}

		// SLIF NG exposes morphMultiple/inflateMultiple with the same pinned
		// argument contract as the single-target calls. Build real Papyrus arrays
		// here so one actor update crosses the VM boundary once per target kind.
		using ScriptArray = RE::BSTSmartPointer<RE::BSScript::Array>;

		bool CreateStringArray(RE::BSScript::Internal::VirtualMachine* vm,
			const std::vector<std::string>& values, ScriptArray& out)
		{
			if (!vm || values.empty()) return false;
			if (!vm->CreateArray(RE::BSScript::TypeInfo::RawType::kStringArray,
				RE::BSFixedString(""), static_cast<std::uint32_t>(values.size()), out)) {
				return false;
			}
			for (std::uint32_t i = 0; i < values.size(); ++i) {
				(*out)[i].SetString(values[i]);
			}
			return true;
		}

		bool CreateFloatArray(RE::BSScript::Internal::VirtualMachine* vm,
			const std::vector<float>& values, ScriptArray& out)
		{
			if (!vm || values.empty()) return false;
			if (!vm->CreateArray(RE::BSScript::TypeInfo::RawType::kFloatArray,
				RE::BSFixedString(""), static_cast<std::uint32_t>(values.size()), out)) {
				return false;
			}
			for (std::uint32_t i = 0; i < values.size(); ++i) {
				(*out)[i].SetFloat(values[i]);
			}
			return true;
		}

		class MorphMultipleArguments final : public RE::BSScript::IFunctionArguments
		{
		public:
			MorphMultipleArguments(RE::Actor* actor, ScriptArray names, ScriptArray values,
				ScriptArray minimum, ScriptArray maximum, ScriptArray multiplier, ScriptArray increment) :
				_actor(actor), _names(std::move(names)), _values(std::move(values)),
				_minimum(std::move(minimum)), _maximum(std::move(maximum)),
				_multiplier(std::move(multiplier)), _increment(std::move(increment))
			{}

			bool operator()(RE::BSScrapArray<RE::BSScript::Variable>& dst) const override
			{
				dst.resize(9);
				dst[0].Pack(_actor);
				dst[1].Pack(RE::BSFixedString(kSLIFModName));
				dst[2].SetArray(_names);
				dst[3].SetArray(_values);
				dst[4].Pack(RE::BSFixedString(""));
				dst[5].SetArray(_minimum);
				dst[6].SetArray(_maximum);
				dst[7].SetArray(_multiplier);
				dst[8].SetArray(_increment);
				return true;
			}

		private:
			RE::Actor* _actor;
			ScriptArray _names, _values, _minimum, _maximum, _multiplier, _increment;
		};

		class InflateMultipleArguments final : public RE::BSScript::IFunctionArguments
		{
		public:
			InflateMultipleArguments(RE::Actor* actor, ScriptArray names, ScriptArray values,
				ScriptArray minimum, ScriptArray maximum, ScriptArray multiplier, ScriptArray increment) :
				_actor(actor), _names(std::move(names)), _values(std::move(values)),
				_minimum(std::move(minimum)), _maximum(std::move(maximum)),
				_multiplier(std::move(multiplier)), _increment(std::move(increment))
			{}

			bool operator()(RE::BSScrapArray<RE::BSScript::Variable>& dst) const override
			{
				dst.resize(11);
				dst[0].Pack(_actor);
				dst[1].Pack(RE::BSFixedString(kSLIFModName));
				dst[2].SetArray(_names);
				dst[3].SetArray(_values);
				dst[4].Pack(static_cast<std::int32_t>(-1));
				dst[5].Pack(static_cast<std::int32_t>(-1));
				dst[6].Pack(RE::BSFixedString(""));
				dst[7].SetArray(_minimum);
				dst[8].SetArray(_maximum);
				dst[9].SetArray(_multiplier);
				dst[10].SetArray(_increment);
				return true;
			}

		private:
			RE::Actor* _actor;
			ScriptArray _names, _values, _minimum, _maximum, _multiplier, _increment;
		};

		void DispatchMorphBatch(RE::BSScript::Internal::VirtualMachine* vm, RE::Actor* actor,
			const std::vector<const MorphWrite*>& writes)
		{
			if (!vm || !actor || writes.empty()) return;
			std::vector<std::string> names;
			std::vector<float> values, minimum, maximum, multiplier, increment;
			names.reserve(writes.size()); values.reserve(writes.size()); minimum.reserve(writes.size());
			maximum.reserve(writes.size()); multiplier.reserve(writes.size()); increment.reserve(writes.size());
			for (const auto* write : writes) {
				names.push_back(write->name); values.push_back(write->value);
				minimum.push_back(-100.0f); maximum.push_back(100.0f);
				multiplier.push_back(-1.0f); increment.push_back(write->increment);
			}
			ScriptArray n, v, lo, hi, mult, inc;
			if (!CreateStringArray(vm, names, n) || !CreateFloatArray(vm, values, v) ||
				!CreateFloatArray(vm, minimum, lo) || !CreateFloatArray(vm, maximum, hi) ||
				!CreateFloatArray(vm, multiplier, mult) || !CreateFloatArray(vm, increment, inc)) {
				logger::error("OInflation: could not allocate Papyrus arrays for {} morph(s)", writes.size());
				return;
			}
			auto* args = new MorphMultipleArguments(actor, std::move(n), std::move(v),
				std::move(lo), std::move(hi), std::move(mult), std::move(inc));
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			if (!vm->DispatchStaticCall("SLIF_Morph", "morphMultiple", args, callback)) {
				logger::error("OInflation: SLIF_Morph.morphMultiple dispatch failed ({} morphs)", writes.size());
			}
		}

		void DispatchNodeBatch(RE::BSScript::Internal::VirtualMachine* vm, RE::Actor* actor,
			const std::vector<const MorphWrite*>& writes)
		{
			if (!vm || !actor || writes.empty()) return;
			std::vector<std::string> names;
			std::vector<float> values, minimum, maximum, multiplier, increment;
			names.reserve(writes.size()); values.reserve(writes.size()); minimum.reserve(writes.size());
			maximum.reserve(writes.size()); multiplier.reserve(writes.size()); increment.reserve(writes.size());
			for (const auto* write : writes) {
				names.push_back(write->name); values.push_back(write->value);
				minimum.push_back(-1.0f); maximum.push_back(-1.0f);
				multiplier.push_back(-1.0f); increment.push_back(write->increment);
			}
			ScriptArray n, v, lo, hi, mult, inc;
			if (!CreateStringArray(vm, names, n) || !CreateFloatArray(vm, values, v) ||
				!CreateFloatArray(vm, minimum, lo) || !CreateFloatArray(vm, maximum, hi) ||
				!CreateFloatArray(vm, multiplier, mult) || !CreateFloatArray(vm, increment, inc)) {
				logger::error("OInflation: could not allocate Papyrus arrays for {} node target(s)", writes.size());
				return;
			}
			auto* args = new InflateMultipleArguments(actor, std::move(n), std::move(v),
				std::move(lo), std::move(hi), std::move(mult), std::move(inc));
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			if (!vm->DispatchStaticCall("SLIF_Main", "inflateMultiple", args, callback)) {
				logger::error("OInflation: SLIF_Main.inflateMultiple dispatch failed ({} targets)", writes.size());
			}
		}

		void DispatchUnregister(const char* modName, std::uint32_t actorID)
		{
			AddMainThreadTask([modName, actorID]() {
				if (!GetModuleHandleA(SLIFNG_API::kModuleName)) return;
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
				auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
				if (!actor || !vm) return;
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
				auto        args = RE::MakeFunctionArguments((RE::Actor*)actor, RE::BSFixedString(modName));
				vm->DispatchStaticCall("SLIF_Morph", "unregisterActor", args, callback);  // clears sliders AND bones of that mod name
			});
		}

		class SLIFWriter final : public IBodyWriter
		{
		public:
			void SetMorphs(std::uint32_t actorID, const MorphValues& morphs) override
			{
				AddMainThreadTask([actorID, morphs]() {
					if (!GetModuleHandleA(SLIFNG_API::kModuleName)) return;
					auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
					auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
					if (!actor || !vm) return;
					std::vector<const MorphWrite*> morphWrites;
					std::vector<const MorphWrite*> nodeWrites;
					morphWrites.reserve(morphs.size());
					nodeWrites.reserve(morphs.size());
					for (const auto& m : morphs) {
						(m.node ? nodeWrites : morphWrites).push_back(&m);
					}
					// One Papyrus call for all BodySlide sliders, plus one only when
					// this update also contains SLIF node targets.
					DispatchMorphBatch(vm, actor, morphWrites);
					DispatchNodeBatch(vm, actor, nodeWrites);
				});
			}

			void RemoveActor(std::uint32_t actorID) override { DispatchUnregister(kSLIFModName, actorID); }


			void Wash(std::uint32_t actorID) override
			{
				AddMainThreadTask([actorID]() { PPA::WashNow(actorID); });  // PPA wants the main thread
			}

			void Leak(std::uint32_t actorID, float intensity, float seconds) override
			{
				if (!LactisLoaded()) return;
				AddMainThreadTask([actorID, intensity, seconds]() {  // Papyrus calls: main thread
					CallLactis("Leak", RE::TESForm::LookupByID<RE::Actor>(actorID), (float)intensity, (float)seconds);
				});
			}

			void StopLeak(std::uint32_t actorID) override
			{
				if (!LactisLoaded()) return;
				AddMainThreadTask([actorID]() { CallLactis("StopLeak", RE::TESForm::LookupByID<RE::Actor>(actorID), false); });  // false = let it dry, do not wipe
			}

			void Drip(std::uint32_t actorID) override
			{
				if (!LactisLoaded()) return;
				AddMainThreadTask([actorID]() { CallLactis("Drip", RE::TESForm::LookupByID<RE::Actor>(actorID), (std::int32_t)2); });  // 2 = both sides
			}

			void Cry(std::uint32_t actorID, float intensity, float seconds, bool mascara) override
			{
				AddMainThreadTask([actorID, intensity, seconds, mascara]() {
					const auto& lacrima = Lacrima();
					if (!lacrima.cry) return;
					auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
					if (!actor) return;
					if (mascara && lacrima.cryEx) lacrima.cryEx(actor, intensity, seconds, 0, 1.0f);
					else lacrima.cry(actor, intensity, seconds);
				});
			}

			void StopCry(std::uint32_t actorID) override
			{
				AddMainThreadTask([actorID]() {
					const auto& lacrima = Lacrima();
					if (!lacrima.stop) return;
					if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID)) lacrima.stop(actor, false);
				});
			}

		};

		// SLIF NG's read interface (SLIFNG_API.h). Looked up once; it stays valid for the whole game session.
		SLIFNG_API::IQueryInterface1* Slif()
		{
			// Resolve the export once. Function-local static initialization is race-free.
			static SLIFNG_API::IQueryInterface1* const q = []() -> SLIFNG_API::IQueryInterface1* {
				SLIFNG_API::IQueryInterface1* result = nullptr;
				if (HMODULE dll = GetModuleHandleA(SLIFNG_API::kModuleName)) {
					auto get = reinterpret_cast<SLIFNG_API::GetQueryInterfaceFn>(reinterpret_cast<void*>(GetProcAddress(dll, SLIFNG_API::kGetQueryInterfaceExport)));
					if (get) result = get();
				}
				logger::info("OInflation: SLIF NG query interface {}", result ? "found (sync with SLIF NG is on)" : "NOT found (SLIF NG 0.4.18 or newer is needed for the sync)");
				return result;
			}();
			return q;
		}

		// What the engine may ask the game: "is this actor in an OStim scene?" and "what does SLIF NG store?"
		class GameQuery final : public IGameQuery
		{
		public:
			bool IsInScene(std::uint32_t actorID) override
			{
				auto* api = OStimAPI::Get();
				return api && api->IsActorInAnyThread(actorID);
			}

			bool SlifAvailable() override { return Slif() != nullptr; }


			bool IsIncremental() override
			{
				auto* slif = Slif();
				return slif && slif->IsIncrementalInflation();
			}

			Row ReadMorph(std::uint32_t actorID, const std::string& target, float& value) override
			{
				auto* slif = Slif();
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
				if (!slif || !actor) return Row::Unknown;
				constexpr float kAbsent = -12345.0f;
				const float     v = slif->GetValue(actor, kSLIFModName, target.c_str(), kAbsent);
				if (v == kAbsent) return Row::Absent;
				value = v;
				return Row::Present;
			}
		};

		SLIFWriter g_writer;
		GameQuery  g_query;
		Engine     g_engine{ &g_writer, &g_query };

		std::atomic<bool>   g_inGame{ false };
		std::atomic<double> g_now{ 0.0 };
		std::atomic<std::int64_t> g_lastTickNs{ 0 };
		std::atomic<bool>   g_tickQueued{ false };
		std::atomic<std::uint32_t> g_gameGeneration{ 0 };

		// ------------------------------------------------------------------
		// OStim events are queued here; the OStim API is queried later by a main-thread task,
		// after the event callback has returned, avoiding re-entrant calls into OStim.
		// ------------------------------------------------------------------
		struct RawOrgasm
		{
			std::uint32_t threadID;
			std::string   sceneID;
			std::uint32_t orgasmerID;
		};
		std::mutex              g_rawMutex;  // protects g_raw (and is the mutex of g_wake)
		std::condition_variable g_wake;
		std::vector<RawOrgasm>  g_raw;
		// Declared after the queue primitives so their storage outlives the worker stop callback.
		std::jthread g_worker;
		std::jthread g_indexer;

		void PumpRawOrgasms()
		{
			if (!SceneData::IsIndexed()) return;
			std::vector<RawOrgasm> local;
			{
				std::lock_guard lk(g_rawMutex);
				if (g_raw.empty()) return;
				local.swap(g_raw);
			}

			auto*      api = OStimAPI::Get();

			for (auto& r : local) {
				if (!api) continue;
				if (!api->IsThreadValid(r.threadID)) {
					continue;
				}
				constexpr std::uint32_t kMaxSceneActors = 64;
				const auto actorCount = (std::min)(api->GetActorCount(r.threadID), kMaxSceneActors);
				if (actorCount == 0) continue;
				std::vector<OStimAPI::ActorData> actors(actorCount);
				const auto n = (std::min)(api->GetActors(r.threadID, actors.data(), actorCount), actorCount);

				OrgasmInfo info;
				info.threadID = r.threadID;
				info.sceneID = std::move(r.sceneID);
				info.orgasmerID = r.orgasmerID;
				for (std::uint32_t i = 0; i < n; ++i) {
					info.actorIDs.push_back(actors[i].formID);
					info.actorIsFemale.push_back(actors[i].isFemale);
					if (actors[i].formID == r.orgasmerID) {
						info.orgasmerPos = (int)i;
						info.orgasmerHasPenis = actors[i].hasSchlong;
					}
				}
				if (info.orgasmerPos < 0) continue;
				g_engine.OnOrgasm(std::move(info));
			}
		}

		// ------------------------------------------------------------------
		class ModEventSink final : public RE::BSTEventSink<SKSE::ModCallbackEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* a_event, RE::BSTEventSource<SKSE::ModCallbackEvent>*) override
			{
				if (!a_event || !g_inGame.load()) return RE::BSEventNotifyControl::kContinue;

				const char* nameC = a_event->eventName.c_str();
				if (!nameC) return RE::BSEventNotifyControl::kContinue;
				std::string_view name(nameC);

				if (name == "ostim_actor_orgasm") {
					const double rawThreadID = static_cast<double>(a_event->numArg);
					if (!std::isfinite(rawThreadID) || std::floor(rawThreadID) != rawThreadID || rawThreadID < 0.0 || rawThreadID > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) return RE::BSEventNotifyControl::kContinue;
					auto* actor = a_event->sender ? a_event->sender->As<RE::Actor>() : nullptr;
					if (actor) {
						const char* scene = a_event->strArg.c_str();
						{
							std::lock_guard lk(g_rawMutex);
							constexpr std::size_t kMaxQueuedOrgasms = 128;
							if (g_raw.size() < kMaxQueuedOrgasms) g_raw.push_back({ static_cast<std::uint32_t>(rawThreadID), scene ? scene : "", actor->GetFormID() });
						}
						g_wake.notify_one();
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		ModEventSink g_sink;

		// ------------------------------------------------------------------
		// The worker sleeps exactly until the next thing that has to happen (next shrink step, next scene check, ...),
		// at most one second. An orgasm wakes it up immediately. With nobody inflated it wakes once per second.
		void RunEngineTickOnMainThread()
		{
			using clock = std::chrono::steady_clock;
			const auto t = clock::now();
			const auto nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
			const auto previousNs = g_lastTickNs.exchange(nowNs);
			const double dt = previousNs > 0 ? (double)(nowNs - previousNs) / 1.0e9 : 0.0;

			if (!g_inGame.load()) {
				g_tickQueued.store(false);
				g_wake.notify_one();
				return;
			}

			const Settings settings = Config::Copy();
			bool paused = false;
			if (auto* ui = RE::UI::GetSingleton()) paused = ui->GameIsPaused();
			if (!paused) g_now.store(g_now.load() + dt);

			PumpRawOrgasms();
			if (g_engine.HasWork()) g_engine.Tick(g_now.load(), settings);
			Widget::Update(g_engine.GetWidgetSnapshot(settings));

			// Release only after the work is complete. The timer thread coalesces
			// requests, so a slow frame cannot build an unbounded task queue.
			g_tickQueued.store(false);
			g_wake.notify_one();
		}

		void QueueMainThreadTick()
		{
			if (!g_inGame.load()) return;
			bool expected = false;
			if (!g_tickQueued.compare_exchange_strong(expected, true)) return;
			auto* tasks = SKSE::GetTaskInterface();
			if (!tasks) {
				g_tickQueued.store(false);
				return;
			}
			const auto generation = g_gameGeneration.load();
			tasks->AddTask([generation]() {
				if (generation != g_gameGeneration.load()) return;  // discard a task queued for the previous save/game
				RunEngineTickOnMainThread();
			});
		}

		// This thread is only a timer and INI watcher. All Skyrim, OStim, SLIF,
		// Lacrima, and PPA-facing engine work is dispatched to the main thread.
		void WorkerLoop(std::stop_token stop)
		{
			using clock = std::chrono::steady_clock;
			auto lastSave = clock::now();
			std::stop_callback wakeOnStop(stop, [] { g_wake.notify_all(); });

			while (!stop.stop_requested()) {
				if (g_tickQueued.load()) {
					std::unique_lock lk(g_rawMutex);
					g_wake.wait_for(lk, 1s, [&] { return stop.stop_requested() || !g_tickQueued.load(); });
					if (stop.stop_requested()) break;
					continue;
				}
				const double sleepSeconds = g_inGame.load() ? g_engine.SecondsUntilNextWork(g_now.load()) : 1.0;
				const auto sleepFor = std::chrono::milliseconds((int)std::clamp(sleepSeconds * 1000.0, 20.0, 1000.0));
				{
					std::unique_lock lk(g_rawMutex);
					g_wake.wait_for(lk, sleepFor, [&] { return stop.stop_requested() || (!g_raw.empty() && SceneData::IsIndexed()); });
				}
				if (stop.stop_requested()) break;

				const auto t = clock::now();
				if (t - lastSave > 2s) {
					lastSave = t;
					Config::SaveIfDirty();
					const auto reloaded = Config::ReloadIfChangedOnDisk();
					if (reloaded.applied) {
						logger::info("OInflation: OInflation.ini changed on disk, settings reloaded");
						if (reloaded.slotsChanged) g_engine.RemoveAll();
					}
				}

				const Settings settings = Config::Copy();
					if (g_inGame.load()) QueueMainThreadTick();  // also advances the game clock while no actors are inflated
			}
		}

		// ------------------------------------------------------------------
		constexpr std::uint32_t kRecordType = 'ACTS';
		// 1: ten sizes per actor.  2: + sex.  3: + signature of the slot list and a variable number of sizes.
		constexpr std::uint32_t kRecordVersion = 3;
		constexpr std::uint32_t kBulgeRecordType = 'BLGE';  // legacy rows from older OInflation builds

		void OnSave(SKSE::SerializationInterface* intfc)
		{
			if (!intfc) return;
			auto saved = g_engine.Export();
			if (!intfc->OpenRecord(kRecordType, kRecordVersion)) return;
			std::uint32_t count = (std::uint32_t)saved.size();
			intfc->WriteRecordData(count);
			for (auto& a : saved) {
				intfc->WriteRecordData(a.actorID);
				intfc->WriteRecordData(static_cast<std::uint8_t>(a.male ? 1 : 0));
				intfc->WriteRecordData(a.sig);
				const std::uint32_t n = (std::uint32_t)a.values.size();
				intfc->WriteRecordData(n);
				for (float v : a.values) intfc->WriteRecordData(v);
			}
		}

		void OnLoad(SKSE::SerializationInterface* intfc)
		{
			g_engine.Clear();
			if (!intfc) return;

			std::uint32_t type = 0, version = 0, length = 0;
			while (intfc->GetNextRecordInfo(type, version, length)) {
				std::uint32_t remaining = length;
				auto read = [&](auto& value) -> bool {
					using T = std::remove_reference_t<decltype(value)>;
					if (remaining < sizeof(T) || !intfc->ReadRecordData(value)) return false;
					remaining -= static_cast<std::uint32_t>(sizeof(T));
					return true;
				};

				if (type == kBulgeRecordType) {
					std::uint32_t n = 0;
					if (version != 1 || !read(n) || n > 4096u || n > remaining / sizeof(std::uint32_t)) {
						logger::warn("OInflation: ignored malformed legacy bulge save record");
						continue;
					}
					for (std::uint32_t i = 0; i < n; ++i) {
						std::uint32_t oldID = 0, newID = 0;
						if (!read(oldID)) {
							logger::warn("OInflation: truncated legacy bulge save record");
							break;
						}
						if (intfc->ResolveFormID(oldID, newID)) DispatchUnregister(kBulgeModName, newID);
					}
					continue;
				}

				if (type != kRecordType || version < 1 || version > kRecordVersion) continue;

				std::uint32_t count = 0;
				if (!read(count)) {
					logger::warn("OInflation: ignored malformed actor save record");
					continue;
				}
				// Even an empty version-3 actor needs 13 bytes. Older formats are larger.
				const std::uint32_t minimumActorBytes = version >= 3 ? 13u : (version >= 2 ? 45u : 44u);
				if (count > 4096u || count > remaining / minimumActorBytes) {
					logger::warn("OInflation: ignored actor save record with an impossible actor count ({})", count);
					continue;
				}

				std::vector<SavedActor> actors;
				actors.reserve(count);
				bool malformed = false;
				for (std::uint32_t i = 0; i < count; ++i) {
					SavedActor a;
					std::uint32_t oldID = 0;
					if (!read(oldID)) { malformed = true; break; }
					if (version >= 2) {
						std::uint8_t male = 0;
						if (!read(male)) { malformed = true; break; }
						a.male = male != 0;
					}
					std::uint32_t n = 10;  // version 1 and 2 always had ten
					if (version >= 3 && (!read(a.sig) || !read(n))) { malformed = true; break; }
					if (n > static_cast<std::uint32_t>(kMaxSlots) || n > remaining / sizeof(float)) { malformed = true; break; }

					const std::uint32_t keep = n;
					a.values.assign(keep, 0.0f);
					for (std::uint32_t k = 0; k < n; ++k) {
						float v = 0.0f;
						if (!read(v)) { malformed = true; break; }
						if (k < keep) a.values[k] = std::isfinite(v) ? std::clamp(v, 0.0f, 5.0f) : 0.0f;
					}
					if (malformed) break;

					std::uint32_t newID = 0;
					if (intfc->ResolveFormID(oldID, newID)) {
						a.actorID = newID;
						actors.push_back(std::move(a));
					}
				}
				if (malformed) {
					logger::warn("OInflation: discarded truncated or malformed actor save record");
					continue;
				}
				g_engine.Import(actors);
			}
		}

		void OnRevert(SKSE::SerializationInterface*)
		{
			g_engine.Clear();
		}
	}

	Engine& GetEngine() { return g_engine; }
	bool SLIFInstalled() { return GetModuleHandleA(SLIFNG_API::kModuleName) != nullptr; }
	bool OStimInstalled() { return OStimAPI::Get() != nullptr; }

	bool LacrimaInstalled() { return Lacrima().cry != nullptr; }
	bool LactisInstalled() { return LactisLoaded(); }


	void OnPostLoad()
	{
		Config::Load("Data/SKSE/Plugins/OInflation.ini");
		Widget::Initialize();
		Widget::ApplySettings(Config::Copy());

		// Is SLIF NG there?
		const bool slifInstalled = GetModuleHandleA("BodyInflationNG.dll") != nullptr;
		logger::info("OInflation: SLIF NG {}", slifInstalled ? "found" : "NOT found (inflation will do nothing)");

		if (auto* ser = SKSE::GetSerializationInterface()) {
			ser->SetUniqueID('OINF');
			ser->SetSaveCallback(OnSave);
			ser->SetLoadCallback(OnLoad);
			ser->SetRevertCallback(OnRevert);
		}

		if (auto* src = SKSE::GetModCallbackEventSource()) src->AddEventSink(&g_sink);

		UI::Register();

		if (!g_worker.joinable()) g_worker = std::jthread(WorkerLoop);
	}

	void OnDataLoaded()
	{
		PPA::Install();
		logger::info("OInflation: OStim {}", OStimAPI::Get() ? "found" : "NOT found (it must be OStim Standalone, recent version)");

		// scanning every OStim scene can take a second or two, so do it in the background
		if (!g_indexer.joinable()) {
			g_indexer = std::jthread([](std::stop_token) {
				SceneData::BuildIndex();
				logger::info("OInflation: indexed {} scenes and {} actions", SceneData::SceneCount(), SceneData::ActionCount());
			});
		}
	}

	void OnNewGame()
	{
		++g_gameGeneration;
		g_tickQueued = false;
		g_lastTickNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		g_inGame = true;
		g_wake.notify_one();
	}
	void OnPreLoadGame()
	{
		++g_gameGeneration;
		g_tickQueued = false;
		g_lastTickNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		g_inGame = false;
		std::lock_guard lk(g_rawMutex);
		g_raw.clear();
		g_wake.notify_one();
	}
	void OnPostLoadGame()
	{
		g_lastTickNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		g_inGame = true;
		g_wake.notify_one();
	}
}
