#pragma once
// PPA (Accurate Penetration) support. Completely optional: nothing happens when it is not installed.
// PPA calls us on the main thread every frame, so the callback only copies a little data; the rest of the plugin reads
// that copy from its own thread.
#include <cstdint>
#include <vector>

#include "Engine.h"

namespace OInf::PPA
{
	struct PartnerInfo
	{
		std::uint32_t actorID{ 0 };
		std::uint8_t  site{ 0 };  // 1 mouth, 2 anus, 3 vagina, 4 both, 5-7 hands
		float         depth{ 0.0f };
		float         length{ 0.0f };
		float         girth{ 0.0f };
	};

	struct ReceiverInfo
	{
		std::uint32_t            receiverID{ 0 };
		std::uint32_t            context{ 0 };  // PPA scene context bits
		float                    vaginalOpening{ 0.0f };
		float                    anusOpening{ 0.0f };
		std::vector<PartnerInfo> partners;
	};

	void Install();  // main thread, once the game data is loaded: registers with PPA if it is there
	bool Installed();   // found AND registered
	bool DllFound();    // the DLL is loaded (even if its interface is not the one we know)
	void SetWanted(bool wanted);  // false = no enabled effect needs PPA's data: the per-frame callback does nothing
	void KeepLive();              // the menu shows live data: keep collecting for a moment

	bool          PartnerPenis(std::uint32_t actorID, float& length, float& girth);  // last size PPA reported for this actor's penis
	std::uint32_t SceneFlags(std::uint32_t receiverID);                              // scene context bits (0 = unknown)
	void          BulgeInputs(std::vector<BulgeInput>& out);                         // everybody with something deep in the vagina / anus

	std::vector<ReceiverInfo> Snapshots();  // what PPA reports right now (for the menu)
	void                      WashNow(std::uint32_t actorID);  // main thread only
}
