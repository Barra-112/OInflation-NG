#pragma once
#include "Engine.h"

namespace OInf::Runtime
{
	// Called from main.cpp
	void OnPostLoad();     // SKSE: every plugin is loaded
	void OnDataLoaded();   // SKSE: game data loaded
	void OnNewGame();
	void OnPreLoadGame();
	void OnPostLoadGame();

	// Used by the menu
	Engine& GetEngine();
	double  GameNow();
	bool    SLIFInstalled();
	bool    OStimInstalled();
	bool    LacrimaInstalled();
	bool    LactisInstalled();                                                           // optional milk mod
	bool    SlifQueryAvailable();
	void    ReloadActor3D(std::uint32_t formID);                                         // rebuilds the body of an actor (like qnnu)                                                        // SLIF NG's read interface (0.4.18+)
	bool    OStimDllFound();                                                             // OStim.dll is loaded (its API may still be too old)                                                          // optional tears mod
	bool    SlifIncremental();                                                           // is SLIF NG's incremental (smooth) inflation on?
	bool    VisibleMorph(std::uint32_t actorID, const std::string& target, float& value);  // what the body really shows (all mods)
	std::string ActorName(std::uint32_t formID);
}
