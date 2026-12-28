#include "PCH.h"

#include <windows.h>  // after CommonLib

#include "AccuratePenetrationAPI.h"
#include "PPA.h"

namespace OInf::PPA
{
	namespace
	{
		namespace API = AccuratePenetration::API;

		struct Exports
		{
			API::WashActorFn wash{ nullptr };
			API::HasFluidFn hasFluid{ nullptr };
		};

		const Exports& GetExports()
		{
			static const Exports ex = [] {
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
		if (!DllFound()) logger::info("OInflation: PPA not installed; PPA wash integration is disabled");
		else if (GetExports().wash) logger::info("OInflation: PPA wash API available");
		else logger::warn("OInflation: PPA DLL found, but WashActor export is unavailable");
	}

	bool DllFound() { return GetModuleHandleW(API::kPluginDLL) != nullptr; }
	bool Installed() { return DllFound() && GetExports().wash != nullptr; }

	void WashNow(std::uint32_t actorID)
	{
		const auto& ex = GetExports();
		if (!ex.wash) return;
		auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
		if (!actor) return;
		const RE::ActorHandle handle = actor->GetHandle();
		if (ex.hasFluid && !ex.hasFluid(handle)) return;
		ex.wash(handle);
	}
}
