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
	bool    InGame();  // a save is loaded and running
	double  Now();     // engine clock in seconds (stops while paused)
	bool SLIFInstalled();
	bool OStimInstalled();
	bool    LacrimaInstalled();
	bool    LactisInstalled();                                                           // optional milk mod
}
