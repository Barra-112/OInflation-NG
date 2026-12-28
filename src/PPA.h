#pragma once
#include <cstdint>

namespace OInf::PPA
{
	// Optional PPA integration: only its native wash API is used by OInflation.
	void Install();                 // main thread, after plugin DLLs are loaded
	bool Installed();               // PPA DLL and WashActor export are available
	bool DllFound();
	void WashNow(std::uint32_t actorID); // main thread only; checks HasFluid first when available
}
