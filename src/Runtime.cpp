#include "PCH.h"

#include <condition_variable>
#include <cstdio>

#include <windows.h>  // after CommonLib

#include "OStimAPI.h"
#include "Perf.h"
#include "PPA.h"
#include "SLIFNG_API.h"
#include "Runtime.h"
#include "SceneData.h"
#include "Settings.h"
#include "UI.h"

namespace OStimAPI
{
	IThreadInterface* Get()
	{
		static IThreadInterface* api = nullptr;
		static bool              tried = false;
		if (!tried) {
			tried = true;
			HMODULE dll = GetModuleHandleA("OStim.dll");
			if (!dll) return nullptr;
			using Request = IThreadInterface* (*)(InterfaceVersion, const char*, Version4);
			auto fn = reinterpret_cast<Request>(reinterpret_cast<void*>(GetProcAddress(dll, "RequestPluginAPI_Thread")));
			if (!fn) return nullptr;
			api = fn(InterfaceVersion::V1, "OInflation", Version4{ { 1, 0, 0, 0 } });
		}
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
			Perf::Scope                                              perf(Perf::lactisCalls);
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			auto                                                     packed = RE::MakeFunctionArguments((RE::Actor*)actor, std::move(args)...);
			vm->DispatchStaticCall("LactisNative", function, packed, callback);
		}

		constexpr const char* kBulgeModName = "OInflation Bulge";  // the temporary penetration bulge lives under its own name

		// Sends one value to SLIF NG (main thread). Bones go through SLIF_Main.inflate, sliders through SLIF_Morph.morph.
		void DispatchWrite(RE::BSScript::Internal::VirtualMachine* vm, RE::Actor* actor, const char* modName, const MorphWrite& m)
		{
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			if (m.node) {
				// body part (belly, breasts, butt, scrotum): SLIF NG translates it for the body of THIS actor
				// inflate(Actor, modName, node, value, gender, perspective, oldModName, minimum, maximum, multiplier, increment)
				auto args = RE::MakeFunctionArguments(
					(RE::Actor*)actor,
					RE::BSFixedString(modName),
					RE::BSFixedString(m.name.c_str()),
					(float)m.value,
					(std::int32_t)-1,
					(std::int32_t)-1,
					RE::BSFixedString(""),
					(float)-1.0f,
					(float)-1.0f,
					(float)-1.0f,
					(float)m.increment);
				vm->DispatchStaticCall("SLIF_Main", "inflate", args, callback);
			} else {
				// morph(Actor, modName, morphName, value, oldModName, minimum, maximum, multiplier, increment)
				// min/max are widened to -100..100 so negative morphs are not cut at 0; -1.0 = "keep SLIF default".
				// increment = how fast SLIF NG slides to the new value (only used if its incremental inflation is on)
				auto args = RE::MakeFunctionArguments(
					(RE::Actor*)actor,
					RE::BSFixedString(modName),
					RE::BSFixedString(m.name.c_str()),
					(float)m.value,
					RE::BSFixedString(""),
					(float)-100.0f,
					(float)100.0f,
					(float)-1.0f,
					(float)m.increment);
				vm->DispatchStaticCall("SLIF_Morph", "morph", args, callback);
			}
		}

		void DispatchUnregister(const char* modName, std::uint32_t actorID)
		{
			SKSE::GetTaskInterface()->AddTask([modName, actorID]() {
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
				auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
				if (!actor || !vm) return;
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
				Perf::Scope perf(Perf::slifWrites);
				auto        args = RE::MakeFunctionArguments((RE::Actor*)actor, RE::BSFixedString(modName));
				vm->DispatchStaticCall("SLIF_Morph", "unregisterActor", args, callback);  // clears sliders AND bones of that mod name
			});
		}

		class SLIFWriter final : public IBodyWriter
		{
		public:
			void SetMorphs(std::uint32_t actorID, const MorphValues& morphs) override
			{
				SKSE::GetTaskInterface()->AddTask([actorID, morphs]() {
					auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
					auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
					if (!actor || !vm) return;
					for (const auto& m : morphs) {
						Perf::Scope perf(Perf::slifWrites);
						DispatchWrite(vm, actor, kSLIFModName, m);
					}
				});
			}

			void RemoveActor(std::uint32_t actorID) override { DispatchUnregister(kSLIFModName, actorID); }

			void SetBulge(std::uint32_t actorID, const MorphWrite& write) override
			{
				SKSE::GetTaskInterface()->AddTask([actorID, write]() {
					auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
					auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
					if (actor && vm) {
						Perf::Scope perf(Perf::slifWrites);
						DispatchWrite(vm, actor, kBulgeModName, write);
					}
				});
			}

			void ClearBulge(std::uint32_t actorID) override { DispatchUnregister(kBulgeModName, actorID); }

			void Wash(std::uint32_t actorID) override
			{
				SKSE::GetTaskInterface()->AddTask([actorID]() { PPA::WashNow(actorID); });  // PPA wants the main thread
			}

			void Leak(std::uint32_t actorID, float intensity, float seconds) override
			{
				if (!LactisLoaded()) return;
				SKSE::GetTaskInterface()->AddTask([actorID, intensity, seconds]() {  // Papyrus calls: main thread
					CallLactis("Leak", RE::TESForm::LookupByID<RE::Actor>(actorID), (float)intensity, (float)seconds);
				});
			}

			void StopLeak(std::uint32_t actorID) override
			{
				if (!LactisLoaded()) return;
				SKSE::GetTaskInterface()->AddTask([actorID]() { CallLactis("StopLeak", RE::TESForm::LookupByID<RE::Actor>(actorID), false); });  // false = let it dry, do not wipe
			}

			void Drip(std::uint32_t actorID) override
			{
				if (!LactisLoaded()) return;
				SKSE::GetTaskInterface()->AddTask([actorID]() { CallLactis("Drip", RE::TESForm::LookupByID<RE::Actor>(actorID), (std::int32_t)2); });  // 2 = both sides
			}

			void Cry(std::uint32_t actorID, float intensity, float seconds, bool mascara) override
			{
				const auto& lacrima = Lacrima();
				if (!lacrima.cry) return;
				auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
				if (!actor) return;
				Perf::Scope perf(Perf::tearCalls);
				if (mascara && lacrima.cryEx) lacrima.cryEx(actor, intensity, seconds, 0, 1.0f);  // Lacrima is safe to call from any thread
				else lacrima.cry(actor, intensity, seconds);
			}

			void StopCry(std::uint32_t actorID) override
			{
				const auto& lacrima = Lacrima();
				if (!lacrima.stop) return;
				if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID)) lacrima.stop(actor, false);  // the tears on the face dry up by themselves
			}
		};

		// SLIF NG's read interface (SLIFNG_API.h). Looked up once; it stays valid for the whole game session.
		SLIFNG_API::IQueryInterface1* Slif()
		{
			static SLIFNG_API::IQueryInterface1* q = nullptr;
			static bool                          tried = false;
			if (!tried) {
				tried = true;
				if (HMODULE dll = GetModuleHandleA(SLIFNG_API::kModuleName)) {
					auto get = reinterpret_cast<SLIFNG_API::GetQueryInterfaceFn>(reinterpret_cast<void*>(GetProcAddress(dll, SLIFNG_API::kGetQueryInterfaceExport)));
					if (get) q = get();
				}
				logger::info("OInflation: SLIF NG query interface {}", q ? "found (sync with SLIF NG is on)" : "NOT found (SLIF NG 0.4.18 or newer is needed for the sync)");
			}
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

			bool          PartnerPenis(std::uint32_t actorID, float& length, float& girth) override { return PPA::PartnerPenis(actorID, length, girth); }
			std::uint32_t SceneFlags(std::uint32_t actorID) override { return PPA::SceneFlags(actorID); }
			void          BulgeInputs(std::vector<BulgeInput>& out) override { PPA::BulgeInputs(out); }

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
		std::atomic<bool>   g_stop{ false };
		std::atomic<double> g_now{ 0.0 };
		std::atomic<bool>   g_slifInstalled{ false };

		// ------------------------------------------------------------------
		// OStim events are only queued here (in order). The worker thread handles them a moment later:
		// calling OStim from inside its own event could block on its internal locks.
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

		void PumpRawOrgasms(const Settings& settings)
		{
			std::vector<RawOrgasm> local;
			{
				std::lock_guard lk(g_rawMutex);
				if (g_raw.empty()) return;
				local.swap(g_raw);
			}

			auto*      api = OStimAPI::Get();
			const bool debug = settings.debugLog;

			for (auto& r : local) {
				if (!api) continue;
				if (!api->IsThreadValid(r.threadID)) {
					if (debug) logger::info("OInflation: thread {} is already gone, orgasm ignored", r.threadID);
					continue;
				}
				OStimAPI::ActorData buf[16];
				const auto          n = api->GetActors(r.threadID, buf, 16);

				OrgasmInfo info;
				info.threadID = r.threadID;
				info.sceneID = std::move(r.sceneID);
				info.orgasmerID = r.orgasmerID;
				for (std::uint32_t i = 0; i < n; ++i) {
					info.actorIDs.push_back(buf[i].formID);
					info.actorIsFemale.push_back(buf[i].isFemale);
					if (buf[i].formID == r.orgasmerID) {
						info.orgasmerPos = (int)i;
						info.orgasmerHasPenis = buf[i].hasSchlong;
					}
				}
				if (info.orgasmerPos < 0) continue;
				if (debug) {
					logger::info("OInflation: orgasm thread={} scene={} pos={} penis={} actors={}", info.threadID, info.sceneID, info.orgasmerPos, info.orgasmerHasPenis, info.actorIDs.size());
				}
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
					auto* actor = a_event->sender ? a_event->sender->As<RE::Actor>() : nullptr;
					if (actor) {
						const char* scene = a_event->strArg.c_str();
						{
							std::lock_guard lk(g_rawMutex);
							g_raw.push_back({ (std::uint32_t)a_event->numArg, scene ? scene : "", actor->GetFormID() });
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
		void WorkerLoop()
		{
			using clock = std::chrono::steady_clock;
			auto          last = clock::now();
			auto          lastSave = last;
			Settings      settings = Config::Copy();
			std::uint32_t settingsVersion = Config::Version();

			while (!g_stop.load()) {
				const double sleepSeconds = g_inGame.load() ? g_engine.SecondsUntilNextWork(g_now.load()) : 1.0;
				const auto   sleepFor = std::chrono::milliseconds((int)std::clamp(sleepSeconds * 1000.0, 20.0, 1000.0));
				{
					std::unique_lock lk(g_rawMutex);
					g_wake.wait_for(lk, sleepFor, [] { return !g_raw.empty() || g_stop.load(); });
				}

				const auto   t = clock::now();
				const double dt = std::chrono::duration<double>(t - last).count();
				last = t;

				if (t - lastSave > 2s) {  // write the .ini if the menu changed something
					lastSave = t;
					Config::SaveIfDirty();
					const auto reloaded = Config::ReloadIfChangedOnDisk();  // edits made to the .ini by hand while playing
					if (reloaded.applied) {
						logger::info("OInflation: OInflation.ini changed on disk, settings reloaded");
						if (reloaded.slotsChanged) g_engine.RemoveAll();  // other sliders: start from a clean body
					}
				}
				if (!g_inGame.load()) continue;

				// the settings are only copied when they actually changed
				if (const auto v = Config::Version(); v != settingsVersion) {
					settingsVersion = v;
					settings = Config::Copy();
				}

				bool paused = false;
				if (auto* ui = RE::UI::GetSingleton()) paused = ui->GameIsPaused();
				if (!paused) g_now.store(g_now.load() + dt);

				PPA::SetWanted(settings.ppaSizeScales || (settings.ppaContextTears && settings.cryEnabled) || settings.bulgeEnabled);

				Perf::Scope perf(Perf::worker);
				PumpRawOrgasms(settings);
				if (g_engine.HasWork() || settings.bulgeEnabled) g_engine.Tick(g_now.load(), settings);
			}
		}

		// ------------------------------------------------------------------
		constexpr std::uint32_t kRecordType = 'ACTS';
		// 1: ten sizes per actor.  2: + sex.  3: + signature of the slot list and a variable number of sizes.
		constexpr std::uint32_t kRecordVersion = 3;
		constexpr std::uint32_t kBulgeRecordType = 'BLGE';  // actors that may carry a temporary bulge row in SLIF NG

		void OnSave(SKSE::SerializationInterface* intfc)
		{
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

			// the bulge rows are saved by SLIF NG too: remember who may carry one, to clean it after loading
			const auto bulge = g_engine.ExportBulge();
			if (!bulge.empty() && intfc->OpenRecord(kBulgeRecordType, 1)) {
				const std::uint32_t n = (std::uint32_t)bulge.size();
				intfc->WriteRecordData(n);
				for (auto id : bulge) intfc->WriteRecordData(id);
			}
		}

		void OnLoad(SKSE::SerializationInterface* intfc)
		{
			g_engine.Clear();
			std::uint32_t type, version, length;
			while (intfc->GetNextRecordInfo(type, version, length)) {
				if (type == kBulgeRecordType) {
					std::uint32_t n = 0;
					intfc->ReadRecordData(n);
					std::vector<std::uint32_t> ids;
					for (std::uint32_t i = 0; i < n; ++i) {
						std::uint32_t oldID = 0, newID = 0;
						intfc->ReadRecordData(oldID);
						if (intfc->ResolveFormID(oldID, newID)) ids.push_back(newID);
					}
					g_engine.ImportBulge(ids);
					continue;
				}
				if (type != kRecordType || version < 1 || version > kRecordVersion) continue;
				std::uint32_t count = 0;
				intfc->ReadRecordData(count);
				std::vector<SavedActor> actors;
				for (std::uint32_t i = 0; i < count; ++i) {
					SavedActor    a;
					std::uint32_t oldID = 0;
					intfc->ReadRecordData(oldID);
					if (version >= 2) {
						std::uint8_t male = 0;
						intfc->ReadRecordData(male);
						a.male = male != 0;
					}
					std::uint32_t n = 10;  // version 1 and 2 always had ten
					if (version >= 3) {
						intfc->ReadRecordData(a.sig);
						intfc->ReadRecordData(n);
					}
					const std::uint32_t keep = std::min<std::uint32_t>(n, (std::uint32_t)kMaxSlots);
					a.values.assign(keep, 0.0f);
					for (std::uint32_t k = 0; k < n; ++k) {
						float v = 0.0f;
						intfc->ReadRecordData(v);
						if (k < keep) a.values[k] = v;
					}
					std::uint32_t newID = 0;
					if (intfc->ResolveFormID(oldID, newID)) {
						a.actorID = newID;
						actors.push_back(std::move(a));
					}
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
	double  GameNow() { return g_now.load(); }
	bool    SLIFInstalled() { return g_slifInstalled.load(); }
	bool    OStimInstalled() { return OStimAPI::Get() != nullptr; }

	bool LacrimaInstalled() { return Lacrima().cry != nullptr; }
	bool LactisInstalled() { return LactisLoaded(); }
	bool SlifQueryAvailable() { return Slif() != nullptr; }

	void ReloadActor3D(std::uint32_t formID)
	{
		SKSE::GetTaskInterface()->AddTask([formID]() {  // main thread
			if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(formID)) actor->DoReset3D(true);  // like the console command qnnu
		});
	}
	bool OStimDllFound() { return GetModuleHandleA("OStim.dll") != nullptr; }

	bool SlifIncremental()
	{
		auto* slif = Slif();
		return slif && slif->IsIncrementalInflation();
	}

	bool VisibleMorph(std::uint32_t actorID, const std::string& target, float& value)
	{
		auto* slif = Slif();
		auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
		if (!slif || !actor) return false;
		constexpr float kAbsent = -12345.0f;
		const float     v = slif->GetValue(actor, "All Mods", target.c_str(), kAbsent);  // every mod + the user's magnitude
		if (v == kAbsent) return false;
		value = v;
		return true;
	}

	std::string ActorName(std::uint32_t formID)
	{
		if (auto* a = RE::TESForm::LookupByID<RE::Actor>(formID)) {
			if (auto n = a->GetDisplayFullName(); n && n[0]) return n;
		}
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%08X", formID);
		return buf;
	}

	void OnPostLoad()
	{
		Perf::ResetAll();
		g_engine.SetLogSink([](const std::string& text) { logger::info("OInflation: {}", text); });
		Config::Load("Data/SKSE/Plugins/OInflation.ini");

		// Is SLIF NG there?
		g_slifInstalled = GetModuleHandleA("BodyInflationNG.dll") != nullptr;
		logger::info("OInflation: SLIF NG {}", g_slifInstalled.load() ? "found" : "NOT found (inflation will do nothing)");

		if (auto* ser = SKSE::GetSerializationInterface()) {
			ser->SetUniqueID('OINF');
			ser->SetSaveCallback(OnSave);
			ser->SetLoadCallback(OnLoad);
			ser->SetRevertCallback(OnRevert);
		}

		if (auto* src = SKSE::GetModCallbackEventSource()) src->AddEventSink(&g_sink);

		UI::Register();

		std::thread(WorkerLoop).detach();
	}

	void OnDataLoaded()
	{
		PPA::Install();
		logger::info("OInflation: OStim {}", OStimInstalled() ? "found" : "NOT found (it must be OStim Standalone, recent version)");

		// scanning every OStim scene can take a second or two, so do it in the background
		std::thread([]() {
			SceneData::BuildIndex();
			logger::info("OInflation: indexed {} scenes and {} actions", SceneData::SceneCount(), SceneData::ActionCount());
		}).detach();
	}

	void OnNewGame() { g_inGame = true; }
	void OnPreLoadGame()
	{
		g_inGame = false;
		std::lock_guard lk(g_rawMutex);
		g_raw.clear();
	}
	void OnPostLoadGame() { g_inGame = true; }
}
