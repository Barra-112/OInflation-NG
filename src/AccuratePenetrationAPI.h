#pragma once

#include <cstdint>
#include "RE/B/BSPointerHandle.h"

namespace AccuratePenetration::API
{
	inline constexpr auto kPluginDLL = L"AccuratePenetration.dll";
	inline constexpr auto kWashActorFunctionName = "AccuratePenetration_WashActor";
	inline constexpr auto kHasFluidFunctionName = "AccuratePenetration_HasFluid";

	// Both functions are native PPA exports and must be called on Skyrim's main thread.
	// WashActor removes fluid on the actor's body, not fluid still inside the body.
	using WashActorFn = bool(__cdecl*)(RE::ActorHandle actor);
	using HasFluidFn = bool(__cdecl*)(RE::ActorHandle actor);
}
