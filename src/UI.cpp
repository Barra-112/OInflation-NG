#include "PCH.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include "SKSEMenuFramework.h"
#include "Perf.h"
#include "PPA.h"
#include "Runtime.h"
#include "Settings.h"
#include "UI.h"

// The menu has four pages:
//   General - how and when the inflation happens          Morphs - what gets inflated (women / men)
//   Effects - tears (Lacrima), milk (Lactis), PPA effects  Debug  - traffic lights, log, actors, decisions, cost
namespace OInf::UI
{
	namespace
	{
		using namespace ImGuiMCP;

		void Tip(const char* text)
		{
			if (IsItemHovered()) SetTooltip("%s", text);
		}

		// ---- traffic lights ----
		enum class Light { Green, Yellow, Red, Gray };

		void TrafficLight(Light light, const char* name, const char* detail)
		{
			static const ImVec4 kGreen{ 0.40f, 1.00f, 0.40f, 1.0f };
			static const ImVec4 kYellow{ 1.00f, 0.85f, 0.30f, 1.0f };
			static const ImVec4 kRed{ 1.00f, 0.40f, 0.40f, 1.0f };
			static const ImVec4 kGray{ 0.65f, 0.65f, 0.65f, 1.0f };
			switch (light) {
			case Light::Green: TextColored(kGreen, "[ OK ]"); break;
			case Light::Yellow: TextColored(kYellow, "[ !! ]"); break;
			case Light::Red: TextColored(kRed, "[ XX ]"); break;
			default: TextColored(kGray, "[ -- ]"); break;
			}
			SameLine();
			Text("%s  -  %s", name, detail);
		}

		// small one-line status used at the top of an effect
		void InstalledLine(bool installed, const char* name, const char* missing)
		{
			TrafficLight(installed ? Light::Green : Light::Gray, name, installed ? "found" : missing);
		}

		// ======================= GENERAL =======================
		void __stdcall RenderGeneral()
		{
			Settings s = Config::Copy();
			Settings before = s;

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
			Tip("Inflation and deflation slide smoothly instead of jumping.\nOnly works while Incremental Inflation is on in SLIF NG's MCM (the Debug page shows if it is).\nThe spurts then set how long the slide takes.");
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

			PushItemWidth(260.0f);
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

			for (int i = 0; i < (int)slots.size(); ++i) {
				PushID(profile * 1000 + i);
				const std::string label = slots[i].Label();
				char              title[96];
				std::snprintf(title, sizeof(title), "Slot %d%s%s", i + 1, label.empty() ? "" : " - ", label.c_str());
				SeparatorText(title);
				if (EditSlot(slots[i])) changed = true;
				SameLine();
				if (Button("Remove this slot")) removeIndex = i;
				PopID();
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
			if (CollapsingHeader("Women (and everybody who is not a man)")) changed |= EditSlots(s.slots, 0);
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

		std::string FlagsText(std::uint32_t f)
		{
			static const struct { std::uint32_t bit; const char* name; } kFlags[] = {
				{ 1u << 0, "vaginal" }, { 1u << 1, "anal" }, { 1u << 2, "oral" }, { 1u << 3, "AGGRESSIVE" }, { 1u << 4, "femdom" },
				{ 1u << 5, "LOVING" }, { 1u << 6, "dirty" }, { 1u << 7, "boobjob" }, { 1u << 8, "handjob" }, { 1u << 9, "footjob" }, { 1u << 10, "masturbation" }
			};
			std::string out;
			for (const auto& k : kFlags) {
				if (f & k.bit) out += (out.empty() ? "" : ", ") + std::string(k.name);
			}
			return out.empty() ? "-" : out;
		}

		void PerfLine(const char* name, const Perf::Counter& c, double seconds)
		{
			const double calls = (double)c.calls.load();
			if (calls <= 0.0) {
				Text("%s: nothing so far", name);
				return;
			}
			const double avgUs = (double)c.nanos.load() / calls / 1000.0;
			const double maxUs = (double)c.maxNanos.load() / 1000.0;
			const double perSec = seconds > 0.0 ? calls / seconds : 0.0;
			Text("%s: %.1f per second, %.1f us each on average (worst %.0f us)", name, perSec, avgUs, maxUs);
		}

		void RenderPerformance()
		{
			const double seconds = Perf::SecondsSinceReset();
			const double mainMs = ((double)Perf::ppaCallback.nanos.load() + (double)Perf::slifWrites.nanos.load() + (double)Perf::tearCalls.nanos.load()) / 1.0e6;
			const double mainPerSecond = seconds > 0.0 ? mainMs / seconds : 0.0;
			const double workerMs = (double)Perf::worker.nanos.load() / 1.0e6;
			const double workerPerSecond = seconds > 0.0 ? workerMs / seconds : 0.0;

			Text("Measured for %.0f seconds.", seconds);
			Text("Game's main thread (what can cost frames): %.3f ms per second", mainPerSecond);
			Tip("A frame at 60 fps lasts 16.7 ms. Anything well under 1 ms per second is invisible.\nIf this number is tiny and the game is slow, the cause is another mod (PPA's fluids, Lacrima's tears, physics...).");
			PerfLine("   PPA reports", Perf::ppaCallback, seconds);
			PerfLine("   Values handed to SLIF NG", Perf::slifWrites, seconds);
			PerfLine("   Calls to Lacrima", Perf::tearCalls, seconds);
			Text("Our own thread (does not touch the frame rate): %.3f ms per second", workerPerSecond);
			PerfLine("   Updates", Perf::worker, seconds);
			if (Button("Reset the meter")) Perf::ResetAll();
		}

		// ======================= EFFECTS =======================
		void __stdcall RenderEffects()
		{
			Settings s = Config::Copy();
			Settings before = s;

			TextWrapped("Optional effects that use other mods. Each one does nothing when its mod is not installed (see the Debug page).");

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
			if (CollapsingHeader("PPA effects (Accurate Penetration)", ImGuiTreeNodeFlags_DefaultOpen)) {
				InstalledLine(PPA::Installed(), "PPA", PPA::DllFound() ? "found, but its interface is not the one we know" : "not installed (optional)");

				SeparatorText("1. A bigger partner inflates more");
				Checkbox("Partner size changes the amount", &s.ppaSizeScales);
				Tip("The amount of every orgasm is multiplied by how big the partner is compared to the reference length.");
				if (s.ppaSizeScales) {
					SliderFloat("Reference length", &s.ppaRefLength, 1.0f, 100.0f, "%.1f");
					Tip("The length PPA reports for a partner that should give the normal amount.\nLook at 'Live data' in the Debug page during a scene to see the real numbers.");
					SliderFloat("Strength (%)", &s.ppaSizeStrength, 0.0f, 300.0f, "%.0f%%");
					Tip("100% = twice the length, twice the amount. 0% = the size does not matter.\nThe result is always kept between x0.25 and x3.");
				}

				SeparatorText("2. The kind of scene changes the tears");
				Checkbox("Aggressive scenes cry harder, loving ones softer", &s.ppaContextTears);
				Tip("Needs Lacrima and 'Cries while inflated' above.");
				if (s.ppaContextTears) {
					SliderFloat("Aggressive: stronger by (%)", &s.ppaAggressiveBoost, 0.0f, 300.0f, "%.0f%%");
					SliderFloat("Loving: weaker by (%)", &s.ppaLovingReduction, 0.0f, 100.0f, "%.0f%%");
				}

				SeparatorText("3. Wash the cum off");
				Checkbox("Wash the skin when the body is back to normal", &s.ppaWash);
				Tip("Uses PPA's wash. Only works if the fluids of PPA are switched on in its own settings.");

				SeparatorText("4. Penetration bulge");
				Checkbox("The body bulges while something is deep inside", &s.bulgeEnabled);
				Tip("Changes the body about four times per second while somebody is penetrated.\nIf actors ever turn invisible, switch this off first.");
				if (s.bulgeEnabled) {
					PushID(7000);
					EditSlot(s.bulgeSlot);
					PopID();
					PushItemWidth(260.0f);
					SliderFloat("Starts at (% of the shaft inside)", &s.bulgeStartDepth, 0.0f, 90.0f, "%.0f%%");
					PopItemWidth();
					Tip("Below this depth nothing happens. The bulge reaches its maximum when the whole shaft is inside.");
				}
			}

			if (!(s.bulgeSlot == before.bulgeSlot)) Runtime::GetEngine().ClearBulgeRows();  // the old rows must go
			if (!(s == before)) Config::Replace(s);
		}

		// ======================= DEBUG =======================
		const char* AgoText(double seconds, char* buf, size_t size)
		{
			if (seconds < 90.0) std::snprintf(buf, size, "%.0f s ago", seconds);
			else std::snprintf(buf, size, "%.0f min ago", seconds / 60.0);
			return buf;
		}

		void __stdcall RenderDebug()
		{
			Settings s = Config::Copy();
			Settings before = s;

			// ---- emergency ----
			if (CollapsingHeader("Emergency tools", ImGuiTreeNodeFlags_DefaultOpen)) {
				if (Button("Remove all inflation now")) Runtime::GetEngine().RemoveAll();
				Tip("Removes everything OInflation put in SLIF NG, for every actor.\nIt cannot remove what other mods or physics do to the body.");
				SameLine();
				if (Button("Rebuild the player's body (3D)")) Runtime::ReloadActor3D(0x14);
				Tip("Like the console command qnnu on the player. Use it when the body looks wrong\nand removing the inflation does not fix it.");
			}

			// ---- traffic lights ----
			if (CollapsingHeader("Traffic lights", ImGuiTreeNodeFlags_DefaultOpen)) {
				TextWrapped("[ OK ] works   [ !! ] works with limits   [ XX ] missing and needed   [ -- ] not installed (optional)");

				if (!Runtime::SLIFInstalled()) TrafficLight(Light::Red, "SLIF NG", "NOT FOUND - nothing can inflate without it");
				else if (!Runtime::SlifQueryAvailable()) TrafficLight(Light::Yellow, "SLIF NG", "found, but 0.4.18 or newer is needed for the sync and the visible sizes");
				else TrafficLight(Light::Green, "SLIF NG", "found (sync on)");

				if (!Runtime::SLIFInstalled()) TrafficLight(Light::Gray, "SLIF NG smooth transitions", "SLIF NG is missing");
				else if (Runtime::SlifIncremental()) TrafficLight(Light::Green, "SLIF NG smooth transitions", "Incremental Inflation is on: sizes glide");
				else TrafficLight(Light::Yellow, "SLIF NG smooth transitions", "Incremental Inflation is off: changes are instant (turn it on in SLIF NG's MCM)");

				if (Runtime::OStimInstalled()) TrafficLight(Light::Green, "OStim Standalone", "found (orgasms and scenes are read)");
				else if (Runtime::OStimDllFound()) TrafficLight(Light::Yellow, "OStim Standalone", "found, but its API is too old or unknown: orgasms cannot be read");
				else TrafficLight(Light::Red, "OStim Standalone", "NOT FOUND - nothing can inflate without it");

				TrafficLight(Light::Green, "SKSE Menu Framework", "running (you are looking at it)");
				TrafficLight(Runtime::LacrimaInstalled() ? Light::Green : Light::Gray, "Lacrima (tears)", Runtime::LacrimaInstalled() ? "found" : "not installed (optional)");
				TrafficLight(Runtime::LactisInstalled() ? Light::Green : Light::Gray, "Lactis (milk)", Runtime::LactisInstalled() ? "found" : "not installed (optional)");

				PPA::KeepLive();
				const auto live = PPA::Snapshots();
				if (PPA::Installed()) TrafficLight(Light::Green, "PPA (Accurate Penetration)", live.empty() ? "found, no scene tracked right now" : "found, data is flowing");
				else if (PPA::DllFound()) TrafficLight(Light::Yellow, "PPA (Accurate Penetration)", "found, but its interface is not the one we know");
				else TrafficLight(Light::Gray, "PPA (Accurate Penetration)", "not installed (optional)");
			}

			// ---- log ----
			if (CollapsingHeader("Log", ImGuiTreeNodeFlags_DefaultOpen)) {
				Checkbox("Write what the plugin decides to the log", &s.debugLog);
				Tip("Every decision shown below is also written to this plugin's SKSE log:\nwho came, where the cum landed, how much it inflated, why something was ignored...\nLeave it off when you are not looking for a problem.");
			}

			// ---- decisions ----
			if (CollapsingHeader("What the plugin decided (newest first)", ImGuiTreeNodeFlags_DefaultOpen)) {
				const auto events = Runtime::GetEngine().RecentEvents();
				if (events.empty()) Text("Nothing yet. Play a scene.");
				const double now = Runtime::GameNow();
				char         ago[32];
				for (auto it = events.rbegin(); it != events.rend(); ++it) {
					if (it->actorID != 0) Text("%s: %s  (%s)", Runtime::ActorName(it->actorID).c_str(), it->text.c_str(), AgoText(now - it->time, ago, sizeof(ago)));
					else Text("%s  (%s)", it->text.c_str(), AgoText(now - it->time, ago, sizeof(ago)));
				}
			}

			// ---- inflated actors ----
			if (CollapsingHeader("Inflated actors", ImGuiTreeNodeFlags_DefaultOpen)) {
				auto list = Runtime::GetEngine().GetStatus(Runtime::GameNow());
				if (list.empty()) Text("Nobody is inflated right now.");
				for (auto& a : list) {
					SeparatorText(Runtime::ActorName(a.actorID).c_str());
					const auto& slots = s.SlotsFor(a.male);
					for (std::size_t i = 0; i < slots.size() && i < a.values.size(); ++i) {
						if (!slots[i].Active()) continue;
						const float maxV = slots[i].maxSize / 100.0f;
						const float ours = slots[i].negative ? -a.values[i] : a.values[i];
						Text("%s", slots[i].Label().c_str());
						SameLine();
						ProgressBar(maxV > 0.0f ? a.values[i] / maxV : 0.0f, ImVec2(160.0f, 0.0f));
						SameLine();
						float visible = 0.0f;
						if (Runtime::VisibleMorph(a.actorID, slots[i].Key(), visible)) Text("OInflation %.2f | visible %.2f", ours, visible);
						else Text("OInflation %.2f", ours);
					}
					if (a.inScene) Text("In a scene");
					else if (a.secondsLeft >= 0.0f) Text("%s - back to normal in %.0f s", a.deflating ? "Deflating" : "Waiting", a.secondsLeft);
					else Text("Out of the scene (automatic deflation is off)");
					PushID((int)a.actorID);
					if (Button("Remove")) Runtime::GetEngine().RemoveActor(a.actorID);
					SameLine();
					if (Button("Rebuild body (3D)")) Runtime::ReloadActor3D(a.actorID);
					PopID();
				}
			}

			// ---- PPA live data ----
			if (CollapsingHeader("Live data from PPA")) {
				PPA::KeepLive();  // (the data is only collected while an effect needs it or this page is open)
				const auto live = PPA::Snapshots();
				if (live.empty()) Text("No scene is being tracked right now.");
				for (const auto& r : live) {
					Text("%s  |  %s", Runtime::ActorName(r.receiverID).c_str(), FlagsText(r.context).c_str());
					static const char* kSites[] = { "-", "mouth", "anus", "vagina", "both", "left hand", "right hand", "hands" };
					for (const auto& p : r.partners) {
						const int   site = std::clamp((int)p.site, 0, 7);
						const float ratio = p.length > 0.0f ? p.depth / p.length : 0.0f;
						Text("   %s -> %s: depth %.1f of %.1f (%.0f%%), girth %.1f", Runtime::ActorName(p.actorID).c_str(), kSites[site], p.depth, p.length, ratio * 100.0f, p.girth);
					}
				}
			}

			// ---- cost ----
			if (CollapsingHeader("What this plugin costs")) RenderPerformance();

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
		SKSEMenuFramework::AddSectionItem("Debug", RenderDebug);
	}
}
