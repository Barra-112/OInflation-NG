#include "PCH.h"

#include <windows.h>  // after CommonLib

#include <unordered_map>

#include "AccuratePenetrationAPI.h"
#include "Perf.h"
#include "PPA.h"

namespace OInf::PPA
{
	namespace
	{
		namespace API = AccuratePenetration::API;

		struct Cached
		{
			ReceiverInfo                          info;
			std::chrono::steady_clock::time_point stamp;
		};

		std::mutex                                  g_mutex;
		std::unordered_map<std::uint32_t, Cached>   g_cache;  // receiver form ID -> latest report
		std::atomic<bool>                           g_installed{ false };
		constexpr std::chrono::milliseconds         kStale{ 3000 };  // PPA reports every frame; older than this = the scene is gone

		std::atomic<bool>         g_wanted{ true };    // does any enabled effect need PPA's data?
		std::atomic<std::int64_t> g_liveUntilNs{ 0 };  // the menu shows the live data until this moment

		// Runs on the main thread, every frame for every receiver PPA tracks: keep it tiny.
		// It does nothing at all unless an effect (or the open menu) needs the data, and it reuses its memory.
		void __cdecl OnUpdate(const API::AnimationUpdateEvent* ev, void*)
		{
			Perf::Scope perf(Perf::ppaCallback);
			if (!ev || ev->apiVersion != API::kVersion || ev->size < sizeof(API::AnimationUpdateEvent)) return;
			if (!g_wanted.load(std::memory_order_relaxed) && Perf::NowNs() > g_liveUntilNs.load(std::memory_order_relaxed)) return;

			auto receiver = ev->receiver.get();
			if (!receiver) return;
			const std::uint32_t id = receiver->GetFormID();

			std::lock_guard lk(g_mutex);
			if (ev->ending) {
				g_cache.erase(id);
				return;
			}
			Cached& c = g_cache[id];  // updated in place: no memory is allocated once the scene runs
			c.stamp = std::chrono::steady_clock::now();
			c.info.receiverID = id;
			c.info.context = static_cast<std::uint32_t>(ev->context);
			c.info.vaginalOpening = ev->vaginalOpening;
			c.info.anusOpening = ev->anusOpening;
			c.info.partners.clear();
			for (std::uint32_t i = 0; i < ev->actorCount && ev->actors; ++i) {
				const auto& p = ev->actors[i];
				auto        partner = p.actor.get();
				if (!partner) continue;
				PartnerInfo pi;
				pi.actorID = partner->GetFormID();
				pi.site = static_cast<std::uint8_t>(p.site);
				pi.depth = p.penetrationDepth;
				pi.length = p.penisSize;
				pi.girth = p.penisGirth;
				c.info.partners.push_back(pi);
			}
		}

		bool Fresh(const Cached& c, std::chrono::steady_clock::time_point now)
		{
			return now - c.stamp <= kStale;
		}

		struct Exports
		{
			API::WashActorFn wash{ nullptr };
			API::HasFluidFn  hasFluid{ nullptr };
		};

		const Exports& GetExports()
		{
			static const Exports ex = []() {
				Exports e;
				if (HMODULE dll = GetModuleHandleW(API::kPluginDLL)) {
					e.wash = reinterpret_cast<API::WashActorFn>(reinterpret_cast<void*>(GetProcAddress(dll, API::kWashActorFunctionName)));
					e.hasFluid = reinterpret_cast<API::HasFluidFn>(reinterpret_cast<void*>(GetProcAddress(dll, API::kHasFluidFunctionName)));
				}
				return e;
			}();
			return ex;
		}
	}

	void Install()
	{
		HMODULE dll = GetModuleHandleW(API::kPluginDLL);
		if (!dll) {
			logger::info("OInflation: PPA not installed (the PPA effects stay off)");
			return;
		}
		using GetApiFn = const API::InterfaceV1* (*)();
		auto getApi = reinterpret_cast<GetApiFn>(reinterpret_cast<void*>(GetProcAddress(dll, API::kGetAPIFunctionNameV1)));
		const API::InterfaceV1* api = getApi ? getApi() : nullptr;
		if (!api || api->version != API::kVersion || api->size < sizeof(API::InterfaceV1) || !api->RegisterAnimationUpdateListener) {
			logger::warn("OInflation: PPA found, but its interface is not the one we know (the PPA effects stay off)");
			return;
		}
		api->RegisterAnimationUpdateListener(&OnUpdate, nullptr);
		g_installed = true;
		logger::info("OInflation: PPA found (PPA effects available)");
	}

	bool Installed() { return g_installed.load(); }
	bool DllFound() { return GetModuleHandleW(API::kPluginDLL) != nullptr; }

	void SetWanted(bool wanted) { g_wanted.store(wanted, std::memory_order_relaxed); }

	void KeepLive()
	{
		g_liveUntilNs.store(Perf::NowNs() + 2'000'000'000LL, std::memory_order_relaxed);  // the menu is open: collect for two more seconds
	}

	bool PartnerPenis(std::uint32_t actorID, float& length, float& girth)
	{
		if (!g_installed.load()) return false;
		const auto      now = std::chrono::steady_clock::now();
		std::lock_guard lk(g_mutex);
		const Cached*   best = nullptr;
		const PartnerInfo* bestPartner = nullptr;
		for (const auto& [id, c] : g_cache) {
			if (!Fresh(c, now)) continue;
			for (const auto& p : c.info.partners) {
				if (p.actorID != actorID || p.length <= 0.0f) continue;
				if (!best || c.stamp > best->stamp) {
					best = &c;
					bestPartner = &p;
				}
			}
		}
		if (!bestPartner) return false;
		length = bestPartner->length;
		girth = bestPartner->girth;
		return true;
	}

	std::uint32_t SceneFlags(std::uint32_t receiverID)
	{
		if (!g_installed.load()) return 0;
		const auto      now = std::chrono::steady_clock::now();
		std::lock_guard lk(g_mutex);
		auto            it = g_cache.find(receiverID);
		return (it != g_cache.end() && Fresh(it->second, now)) ? it->second.info.context : 0u;
	}

	void BulgeInputs(std::vector<BulgeInput>& out)
	{
		out.clear();
		if (!g_installed.load()) return;
		const auto      now = std::chrono::steady_clock::now();
		std::lock_guard lk(g_mutex);
		for (const auto& [id, c] : g_cache) {
			if (!Fresh(c, now)) continue;
			float ratio = 0.0f;
			for (const auto& p : c.info.partners) {
				// 2 = anus, 3 = vagina, 4 = both (the mouth and the hands do not reach the belly)
				if ((p.site != 2 && p.site != 3 && p.site != 4) || p.length <= 0.0f) continue;
				ratio = (std::max)(ratio, p.depth / p.length);  // how much of the shaft is inside: no matter which units PPA uses
			}
			if (ratio > 0.0f) out.push_back({ id, (std::min)(ratio, 1.0f) });
		}
	}

	std::vector<ReceiverInfo> Snapshots()
	{
		std::vector<ReceiverInfo> out;
		if (!g_installed.load()) return out;
		const auto      now = std::chrono::steady_clock::now();
		std::lock_guard lk(g_mutex);
		for (const auto& [id, c] : g_cache) {
			if (Fresh(c, now)) out.push_back(c.info);
		}
		return out;
	}

	void WashNow(std::uint32_t actorID)
	{
		const auto& ex = GetExports();
		if (!ex.wash) return;
		auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
		if (!actor) return;
		const RE::ActorHandle handle = actor->GetHandle();
		if (ex.hasFluid && !ex.hasFluid(handle)) return;  // nothing on the skin
		ex.wash(handle);
	}
}
