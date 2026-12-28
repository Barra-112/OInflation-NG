#include "PCH.h"

#include <cstdio>

#include "SKSEMenuFramework.h"
#include "PPA.h"
#include "Runtime.h"
#include "Settings.h"
#include "UI.h"
#include "WidgetModule.h"

// The menu has three practical pages: General, Morphs, and Effects.
namespace OInf::UI
{
	namespace
	{
		using namespace ImGuiMCP;

		void Tip(const char* text)
		{
			if (IsItemHovered()) SetTooltip("%s", text);
		}

		// Compact dependency status used by optional effects.
		void InstalledLine(bool installed, const char* name, const char* missing)
		{
			Text("%s: %s", name, installed ? "found" : missing);
		}

		// OviBody sliders managed as one group by the global control below.
		static constexpr const char* kOviBodySliders[] = {
			"Oviposition_1", "Oviposition_2", "Oviposition_3", "Oviposition_4", "Oviposition_5", "Oviposition_6",
			"Egg_1", "Egg_2", "Egg_3", "Egg_4", "Egg_5", "Egg_6", "Egg_7", "Egg_8", "Egg_9", "Egg_10",
			"Egg_11", "Egg_12", "Egg_13", "Egg_14", "Egg_15", "Egg_16", "Egg_17", "Egg_18", "Egg_19", "Egg_20"
		};

		bool IsOviBodySlot(const MorphSlot& slot)
		{
			if (slot.target != Target::Morph) return false;
			for (const char* name : kOviBodySliders) {
				if (slot.name == name) return true;
			}
			return false;
		}

		int CountOviBodySlots(const std::vector<MorphSlot>& slots)
		{
			return static_cast<int>(std::count_if(slots.begin(), slots.end(), IsOviBodySlot));
		}

		bool HasAllOviBodySlots(const std::vector<MorphSlot>& slots)
		{
			return std::all_of(std::begin(kOviBodySliders), std::end(kOviBodySliders),
				[&slots](const char* name) {
					return std::any_of(slots.begin(), slots.end(), [name](const MorphSlot& slot) {
						return slot.target == Target::Morph && slot.name == name;
					});
				});
		}

		// ======================= GENERAL =======================
		void __stdcall RenderGeneral()
		{
			Settings s = Config::Copy();
			Settings before = s;

			SeparatorText("Required dependencies");
			InstalledLine(Runtime::SLIFInstalled(), "SLIF NG", "MISSING (required)");
			InstalledLine(Runtime::OStimInstalled(), "OStim Standalone", "MISSING (required)");

			SeparatorText("Basics");
			Checkbox("Enabled", &s.enabled);
			Checkbox("Also inflate in scenes without the player (NPC scenes)", &s.npcScenes);
			Tip("Off = only scenes in which the player takes part, like the original mod.");

			SeparatorText("Where the cum has to land to inflate");
			Checkbox("Vagina", &s.vagina);
			SameLine();
			Checkbox("Rectum", &s.rectum);
			SameLine();
			Checkbox("Throat", &s.throat);
			Checkbox("Always inflate (any area: face, chest, back...)", &s.alwaysInflate);

			SeparatorText("How much per orgasm");
			int mode = (int)s.amountMode;
			RadioButton("Fixed", &mode, 0);
			SameLine();
			RadioButton("Random", &mode, 1);
			s.amountMode = (AmountMode)mode;
			Tip("Fixed: the same percent every time.\nRandom: a different percent between min and max each time.");
			if (s.amountMode == AmountMode::Fixed) {
				SliderFloat("Amount per orgasm (% of max)", &s.fixedAmount, 0.0f, 100.0f, "%.0f%%");
			} else {
				SliderFloat("Minimum (% of max)", &s.randomMin, 0.0f, 100.0f, "%.0f%%");
				SliderFloat("Maximum (% of max)", &s.randomMax, 0.0f, 100.0f, "%.0f%%");
			}
			Checkbox("Always fill to max", &s.alwaysFillToMax);
			Tip("Every orgasm fills the body all the way to the maximum size.");
			SliderInt("Cum spurts", &s.cumSpurts, 1, 10);
			Tip("The inflation is split into this many steps.");
			SliderFloat("Seconds between spurts", &s.spurtInterval, 0.1f, 5.0f, "%.1f");

			SeparatorText("Smooth transitions (SLIF NG)");
			Checkbox("Let SLIF NG glide between sizes", &s.useSlifRamp);
			Tip("Inflation and deflation slide smoothly instead of jumping.\nOnly works while Incremental Inflation is enabled in SLIF NG's MCM.\nThe spurts then set how long the slide takes.");
			if (s.useSlifRamp) {
				SliderFloat("Glide time per step (s)", &s.slifGlideSeconds, 0.25f, 10.0f, "%.2f");
				Tip("How long SLIF NG glides for every step. Longer = smoother, but SLIF NG keeps rebuilding the body for longer.\nIf the game slows down after a scene, make it shorter or switch smooth transitions off.");
			}

			SeparatorText("Deflation");
			Checkbox("Deflate automatically after the scene", &s.autoCleanup);
			Tip("The timer only starts when the actors are out of the scene.");
			if (s.autoCleanup) {
				SliderFloat("Minutes until back to normal", &s.cleanupMinutes, 0.0f, 60.0f, "%.1f");
				Tip("Counted from the moment the scene ends. 0 = removed immediately.");
				Checkbox("Deflate progressively", &s.progressiveDeflate);
				Tip("On: the body shrinks a little every few seconds and is back to normal exactly when the time is over.\nOff: nothing happens until the time is over, then everything is removed at once.");
				if (s.progressiveDeflate) {
					SliderFloat("Shrink every (seconds)", &s.deflateInterval, 1.0f, 120.0f, "%.0f");
					Tip("How often the body shrinks. The size of each step is calculated so the total time is respected.");
				}
			}

			Spacing();
			if (Button("Remove all inflation now")) Runtime::GetEngine().RemoveAll();
			SameLine();
			if (Button("Reset to defaults")) {
				Runtime::GetEngine().RemoveAll();
				Config::ResetDefaults();
				Widget::ApplySettings(Config::Copy());
				return;
			}

			if (s.randomMax < s.randomMin) s.randomMax = s.randomMin;  // keep the numbers sane while dragging
			if (!(s == before)) Config::Replace(s);
		}

		// The controls of ONE slot: what it drives, its name, its maximum size, negative. Returns true if something changed.
		bool EditSlot(MorphSlot& slot)
		{
			static const char* kTargets[] = { "BodySlide slider (by name)", "Belly", "Breasts", "Butt", "Scrotum" };
			bool               changed = false;

			PushItemWidth(-1.0f);
			int current = std::clamp((int)slot.target, 0, 4);
			if (BeginCombo("What", kTargets[current])) {
				for (int k = 0; k < 5; ++k) {
					if (Selectable(kTargets[k], current == k)) {
						slot.target = (Target)k;
						changed = true;
					}
				}
				EndCombo();
			}
			Tip("Slider: only works on bodies that have that slider.\nBelly / Breasts / Butt / Scrotum: SLIF NG translates them for every body (also men's),\nusing the sliders of the body profile or the skeleton bone when there are none.");

			if (slot.target == Target::Morph) {
				char buf[64];
				std::snprintf(buf, sizeof(buf), "%s", slot.name.c_str());
				if (InputText("Slider name", buf, sizeof(buf))) {
					slot.name = buf;
					changed = true;
				}
			}
			if (SliderFloat("Max size (%)", &slot.maxSize, 0.0f, 500.0f, "%.0f%%")) changed = true;
			PopItemWidth();
			if (Checkbox("Negative (works backwards)", &slot.negative)) changed = true;
			return changed;
		}

		// One list of slots: the user adds and removes them. Returns true if something changed.
		bool EditSlots(std::vector<MorphSlot>& slots, int profile)
		{
			bool changed = false;
			int  removeIndex = -1;

			if (slots.empty()) Text("Nothing is inflated in this group. Add a slot below.");

			// Two-column table keeps large profiles (notably the 26 OviBody sliders) compact.
			if (!slots.empty() && BeginTable(profile == 0 ? "FemaleMorphSlots" : "MaleMorphSlots", 2,
					ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
				for (int i = 0; i < (int)slots.size(); ++i) {
					TableNextColumn();
					PushID(profile * 1000 + i);
					const std::string label = slots[i].Label();
					char title[96];
					std::snprintf(title, sizeof(title), "%02d - %s", i + 1, label.empty() ? "Unnamed slot" : label.c_str());
					SeparatorText(title);
					if (EditSlot(slots[i])) changed = true;
					if (Button("Remove##slot")) removeIndex = i;
					PopID();
				}
				EndTable();
			}

			if (removeIndex >= 0) {
				slots.erase(slots.begin() + removeIndex);
				changed = true;
			}

			Spacing();
			PushID(profile * 1000 + 999);
			if ((int)slots.size() < kMaxSlots) {
				if (Button("Add a slot")) {
					MorphSlot fresh;
					fresh.maxSize = 50.0f;  // a slider with no name stays off until you type one
					slots.push_back(fresh);
					changed = true;
				}
			} else {
				Text("Limit reached (%d slots).", kMaxSlots);
			}
			PopID();
			return changed;
		}

		void __stdcall RenderMorphs()
		{
			Settings s = Config::Copy();

			TextWrapped("Add as many slots as you need, and remove the ones you do not. "
			            "A slot with max size 0 (or an empty slider name) does nothing. "
			            "Max size is a percent: 60 means a slider reaches 0.60 and a body part is scaled to x1.60. "
			            "Any change here removes the current inflation.");

			bool changed = false;
			if (CollapsingHeader("Women (and everybody who is not a man)")) {
				const int oviCount = CountOviBodySlots(s.slots);
				if (oviCount > 0) {
					float globalOviSize = 0.0f;
					for (const auto& slot : s.slots) {
						if (IsOviBodySlot(slot)) globalOviSize += slot.maxSize;
					}
					globalOviSize /= static_cast<float>(oviCount);

					SeparatorText("OviBody - global control");
					if (SliderFloat("All OviBody sliders (%)", &globalOviSize, 0.0f, 500.0f, "%.0f%%")) {
						for (auto& slot : s.slots) {
							if (IsOviBodySlot(slot)) slot.maxSize = globalOviSize;
						}
						changed = true;
					}
					Tip("Sets the maximum size of all OviBody morphs at once. This replaces their individual maximum values with the same percentage.");
					Text("%d OviBody sliders configured.", oviCount);
					if (Button("Remove all OviBody sliders")) {
						s.slots.erase(std::remove_if(s.slots.begin(), s.slots.end(), IsOviBodySlot), s.slots.end());
						changed = true;
					}
					Spacing();
				}
				changed |= EditSlots(s.slots, 0);
				// Hide the installer once every OviBody slot exists. If only some are
				// present, keep it available so the user can add only the missing ones.
				if (!HasAllOviBodySlots(s.slots)) {
					if (Button("Add OviBody sliders (Oviposition + Egg)")) {
						int added = 0;
						for (const char* name : kOviBodySliders) {
							const bool exists = std::any_of(s.slots.begin(), s.slots.end(), [name](const MorphSlot& slot) {
								return slot.target == Target::Morph && slot.name == name;
							});
							if (exists || s.slots.size() >= kMaxSlots) continue;
							MorphSlot slot;
							slot.target = Target::Morph;
							slot.name = name;
							slot.maxSize = 100.0f;
							s.slots.push_back(std::move(slot));
							++added;
						}
						if (added > 0) changed = true;
						Text("Added %d OviBody slider(s). Adjust them individually below or use the global control.", added);
					}
					Tip("Adds Oviposition_1–6 and Egg_1–20 as configurable female morph slots. OviBody must provide these sliders on the actor's body.");
				}
			}
			if (CollapsingHeader("Men")) {
				TextWrapped("Men have their own list because male bodies (HIMBO, ...) do not have the same sliders as female ones. "
				            "By default the belly bone is used, which works on every male body.");
				changed |= EditSlots(s.maleSlots, 1);
			}

			if (changed) {
				Runtime::GetEngine().RemoveAll();  // the list changed: start from a clean body
				Config::Replace(s);
			}
		}

		// ======================= WIDGET =======================
		void __stdcall RenderWidget()
		{
			Settings s = Config::Copy();
			Settings before = s;

			TextWrapped("Optional PrismaUI HUD showing each inflated character and their current inflation status. These options are saved in OInflation.ini.");
			InstalledLine(Widget::Available(), "PrismaUI HUD", "PrismaUI unavailable (install PrismaUI to use this page)");

			Checkbox("Enable inflation HUD", &s.widgetEnabled);
			Tip("Disabling this hides the PrismaUI view and stops sending HUD updates. The inflation engine keeps working normally.");
			Checkbox("Show percentage values", &s.widgetShowPercent);
			Checkbox("Compact mode", &s.widgetCompact);
			Checkbox("Automatically show when a new character becomes inflated", &s.widgetAutoShow);
			SliderFloat("HUD scale", &s.widgetScale, 0.5f, 2.0f, "%.2fx");

			if (Button("Show HUD")) Widget::Show();
			SameLine();
			if (Button("Hide HUD")) Widget::Hide();
			Spacing();
			if (Button("Show all characters")) Widget::ShowAll();
			SameLine();
			if (Button("Hide all characters")) Widget::HideAll();
			if (Button("Reset HUD position")) Widget::ResetPosition();

			if (!(s == before)) {
				Config::Replace(s);
				Widget::ApplySettings(s);
			}
			if (!Widget::Available()) TextWrapped("PrismaUI was not detected. Install/enable PrismaUI and restart the game; no Papyrus or ESP plugin is required.");
		}

		// ======================= EFFECTS =======================
		void __stdcall RenderEffects()
		{
			Settings s = Config::Copy();
			Settings before = s;

			TextWrapped("Optional effects that use other mods. Each one does nothing when its mod is not installed.");

			// ---- Lacrima ----
			if (CollapsingHeader("Tears (Lacrima)", ImGuiTreeNodeFlags_DefaultOpen)) {
				InstalledLine(Runtime::LacrimaInstalled(), "Lacrima", "not installed (optional)");
				Checkbox("Cries while inflated", &s.cryEnabled);
				Tip("The fuller the body, the harder the crying.");
				if (s.cryEnabled) {
					SliderFloat("Starts crying at (% filled)", &s.cryStartFill, 0.0f, 100.0f, "%.0f%%");
					SliderFloat("Intensity when full (%)", &s.cryMaxIntensity, 0.0f, 100.0f, "%.0f%%");
					Checkbox("Keep crying while inflated (also outside the scene)", &s.cryWhileInflated);
					Tip("The tears are renewed every few seconds with the current size: they get weaker while deflating\nand dry up when the body is back to normal. Off = only crying after each orgasm.");
					if (!s.cryWhileInflated) SliderFloat("Seconds of crying after each orgasm", &s.crySeconds, 5.0f, 300.0f, "%.0f");
					Checkbox("Men cry too", &s.cryMales);
					Checkbox("Running mascara", &s.cryMascara);
					Tip("Needs Lacrima 0.2.0 or newer.");
				}
			}

			// ---- Lactis ----
			if (CollapsingHeader("Milk leak (Lactis) - women only", ImGuiTreeNodeFlags_DefaultOpen)) {
				InstalledLine(Runtime::LactisInstalled(), "Lactis", "not installed (optional)");
				Checkbox("She leaks milk while inflated", &s.lactisEnabled);
				Tip("The fuller she is, the more she leaks. It is renewed every few seconds, gets weaker while she deflates\nand stops when she is back to normal. Men never leak.");
				if (s.lactisEnabled) {
					SliderFloat("Starts leaking at (% filled)##lactis", &s.lactisStartFill, 0.0f, 100.0f, "%.0f%%");
					SliderFloat("Intensity when full (%)##lactis", &s.lactisMaxIntensity, 0.0f, 100.0f, "%.0f%%");
					Checkbox("A drop from both sides with every orgasm", &s.lactisDrip);
				}
			}

			// ---- PPA ----
			if (CollapsingHeader("PPA integration (Accurate Penetration)", ImGuiTreeNodeFlags_DefaultOpen)) {
				InstalledLine(PPA::Installed(), "PPA wash API", PPA::DllFound() ? "DLL found, wash export unavailable" : "not installed (optional)");
				Checkbox("Wash the actor when inflation finishes", &s.ppaWash);
				Tip("Uses PPA's own WashActor and HasFluid API exports. It only runs on the main thread and only when PPA reports fluid on the actor. Fluid inside the body is not removed.");
				TextWrapped("OInflation does not reproduce PPA's penetration, bulge, ejaculation, or fluid effects. Those remain entirely under PPA's control.");
			}

			if (!(s == before)) Config::Replace(s);
		}


	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::warn("OInflation: SKSE Menu Framework not found, the in-game menu is disabled (edit OInflation.ini instead)");
			return;
		}
		SKSEMenuFramework::SetSection("OInflation");
		SKSEMenuFramework::AddSectionItem("General", RenderGeneral);
		SKSEMenuFramework::AddSectionItem("Morphs", RenderMorphs);
		SKSEMenuFramework::AddSectionItem("Effects", RenderEffects);
		SKSEMenuFramework::AddSectionItem("Widget", RenderWidget);
	}
}
