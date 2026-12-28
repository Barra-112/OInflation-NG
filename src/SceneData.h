#pragma once
// Reads OStim scene / action JSON files to find out WHERE a cum shot lands
// (vagina, rectum, throat, ...). Pure standard C++ (no game headers).
#include <string>
#include <vector>

namespace OInf::SceneData
{
	struct CumTarget
	{
		int         receiverPos{ -1 };  // position (index) of the actor that receives the cum
		std::string area;               // "vagina", "rectum", "throat", "mouth", "chest", ...
		int         actionIndex{ -1 };  // index of the action inside the scene (used to avoid double counting)
	};

	// Root folder that contains "scenes" and "actions" (default: Data/SKSE/Plugins/OStim)
	void SetRoot(const std::string& root);

	// Scans the folders once (slow, call it from a background thread).
	void BuildIndex();

	// True once the background scan and scene pre-parse have completed.
	bool IsIndexed();

	// Returns every place where the actor at position "orgasmerPos" cums inside "sceneID".
	std::vector<CumTarget> GetCumTargets(const std::string& sceneID, int orgasmerPos);

	// Index counts for startup logging.
	size_t SceneCount();
	size_t ActionCount();
}
