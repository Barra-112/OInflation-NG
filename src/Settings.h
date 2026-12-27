#pragma once
// User settings, saved in Data/SKSE/Plugins/OInflation.ini  (pure standard C++)
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace OInf
{
	// Upper limit of slots per list. It is only a safety net (a list this long is already absurd).
	inline constexpr int kMaxSlots = 64;

	enum class AmountMode : int
	{
		Fixed = 0,   // every cum shot adds "fixedAmount" % of the maximum
		Random = 1   // random % between randomMin and randomMax
	};

	// What a slot drives. A slider name only exists on bodies that ship it; the body parts below are
	// translated by SLIF NG for EVERY body (also male ones) and fall back to the skeleton bone.
	enum class Target : int
	{
		Morph = 0,    // a BodySlide slider, by name
		Belly = 1,    // slif_belly
		Breasts = 2,  // slif_breast
		Butt = 3,     // slif_butt
		Scrotum = 4   // slif_scrotum
	};

	struct MorphSlot
	{
		Target      target{ Target::Morph };
		std::string name;              // slider name (only for Target::Morph)
		float       maxSize{ 0.0f };   // in percent: 60 = morph value 0.6 / bone scale 1.6
		bool        negative{ false }; // inflate towards negative values / shrink the bone

		bool Active() const { return maxSize > 0.0f && (target != Target::Morph || !name.empty()); }
		bool IsNode() const { return target != Target::Morph; }

		// The target as SLIF NG spells it ("morph:<slider>" or "slif_belly" ...)
		std::string Key() const
		{
			switch (target) {
			case Target::Belly: return "slif_belly";
			case Target::Breasts: return "slif_breast";
			case Target::Butt: return "slif_butt";
			case Target::Scrotum: return "slif_scrotum";
			default: return "morph:" + name;
			}
		}
		// Name for the menus
		std::string Label() const
		{
			switch (target) {
			case Target::Belly: return "Belly";
			case Target::Breasts: return "Breasts";
			case Target::Butt: return "Butt";
			case Target::Scrotum: return "Scrotum";
			default: return name;
			}
		}
		bool operator==(const MorphSlot& o) const { return target == o.target && name == o.name && maxSize == o.maxSize && negative == o.negative; }
	};

	// Identifies WHAT a list drives (not how much). Saved with every inflated actor, so a save game
	// made with another list is noticed after loading. Never 0.
	inline std::uint32_t SlotsSignature(const std::vector<MorphSlot>& list)
	{
		std::uint32_t h = 2166136261u;  // FNV-1a
		for (const auto& slot : list) {
			for (char c : slot.Key()) h = (h ^ (std::uint8_t)c) * 16777619u;
			h = (h ^ (slot.negative ? 0xA5u : 0x5Au)) * 16777619u;
		}
		return h == 0 ? 1u : h;
	}

	struct Settings
	{
		// general
		bool       enabled{ true };
		bool       npcScenes{ false };       // also react to scenes that do not include the player
		bool       alwaysFillToMax{ false };
		bool       alwaysInflate{ false };   // inflate no matter where the cum lands
		bool       vagina{ true };
		bool       rectum{ true };
		bool       throat{ false };
		AmountMode amountMode{ AmountMode::Fixed };
		float      fixedAmount{ 20.0f };     // % of max per cum shot
		float      randomMin{ 10.0f };
		float      randomMax{ 50.0f };
		int        cumSpurts{ 2 };
		float      spurtInterval{ 0.5f };    // seconds between spurts
		bool       autoCleanup{ true };           // deflate by itself after the scene
		float      cleanupMinutes{ 5.0f };        // minutes the body needs to be back to normal, counted from the end of the scene
		bool       progressiveDeflate{ true };    // shrink step by step (otherwise everything goes away at once when the time is over)
		float      deflateInterval{ 10.0f };      // seconds between two shrink steps (the size of a step is calculated from the total time)
		// tears (Lacrima): the inflated actor cries, more the fuller she is
		bool       cryEnabled{ true };
		float      cryStartFill{ 30.0f };         // % filled at which the crying starts
		float      cryMaxIntensity{ 80.0f };      // % intensity when completely full
		bool       cryWhileInflated{ true };      // keeps crying as long as she is inflated, also outside the scene
		float      crySeconds{ 30.0f };           // only when cryWhileInflated is off: every orgasm keeps her crying this long
		bool       cryMascara{ false };           // running mascara
		bool       cryMales{ true };              // men cry too

		// milk leak (Lactis), women only
		bool       lactisEnabled{ false };
		float      lactisStartFill{ 30.0f };      // % filled at which the leak starts
		float      lactisMaxIntensity{ 70.0f };   // % intensity when completely full
		bool       lactisDrip{ true };            // a drop from both sides with every orgasm that inflates her
		// effects that use PPA (Accurate Penetration), all optional
		bool       ppaSizeScales{ false };        // a bigger partner inflates more
		float      ppaRefLength{ 20.0f };         // shaft length (PPA units) that counts as "normal"
		float      ppaSizeStrength{ 100.0f };     // % of the size difference that is applied
		bool       ppaContextTears{ true };       // aggressive scenes: stronger tears, loving scenes: weaker
		float      ppaAggressiveBoost{ 40.0f };   // %
		float      ppaLovingReduction{ 40.0f };   // %
		bool       ppaWash{ false };              // wash the cum off the skin when the body is back to normal
		bool       bulgeEnabled{ false };         // the belly bulges while something is deep inside
		MorphSlot  bulgeSlot{ Target::Belly, "", 40.0f, false };
		float      bulgeStartDepth{ 50.0f };      // % of the shaft that must be inside before the bulge starts
		bool       useSlifRamp{ true };
		float      slifGlideSeconds{ 1.0f };      // how long SLIF NG glides per step (longer = smoother, but its ramp timer runs more)           // let SLIF NG slide smoothly between values (only works if SLIF NG's incremental inflation is on)
		bool       debugLog{ false };

		// what gets inflated: one list for women (and anybody who is not a man), another for men
		std::vector<MorphSlot> slots;      // women / default: as many as the user wants
		std::vector<MorphSlot> maleSlots;  // men

		const std::vector<MorphSlot>& SlotsFor(bool male) const { return male ? maleSlots : slots; }

		bool operator==(const Settings&) const = default;

		Settings()
		{
			MorphSlot woman;
			woman.name = "PregnancyBelly";  // women: the usual 3BA / CBBE slider
			woman.maxSize = 60.0f;
			slots.push_back(woman);
			MorphSlot man;
			man.target = Target::Belly;  // men: the belly bone, works on every male body (HIMBO, ...)
			man.maxSize = 60.0f;
			maleSlots.push_back(man);
		}
	};

	namespace Config
	{
		// Thread-safe access
		Settings Copy();
		void     Replace(const Settings& s);  // store + mark as "needs saving"
		void     Load(const std::string& path);
		void     SaveIfDirty();               // call it from time to time (cheap if nothing changed)
		void     ResetDefaults();

		// Picks up edits made to the .ini by hand while the game runs (also keeps the menu and the file in step).
		struct ReloadResult
		{
			bool applied{ false };       // the file had different settings and they are active now
			bool slotsChanged{ false };  // ... and the slot lists are different (the bodies must be cleaned)
		};
		ReloadResult ReloadIfChangedOnDisk();

		// text helpers (exposed so they can be tested)
		std::string ToIni(const Settings& s);
		Settings    FromIni(const std::string& text);
		// Changes every time the settings change: lets other threads skip copying them when nothing happened
		std::uint32_t Version();
	}
}
