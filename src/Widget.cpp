#include "PCH.h"

#include <algorithm>
#include <cstdio>
#include <thread>

#include "PrismaUI_API.h"
#include "Runtime.h"
#include "Settings.h"
#include "Widget.h"

namespace OInf::Widget
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		PRISMA_UI_API::IVPrismaUI1* g_api = nullptr;
		PrismaView                  g_view = 0;
		std::atomic<bool>           g_domReady{ false };
		std::atomic<bool>           g_queued{ false };
		std::atomic<std::int64_t>   g_previewUntil{ 0 };  // ms
		std::jthread                g_timer;

		struct Tracked
		{
			std::string name;
			ActorView   view;
		};

		// Everything below is touched on the main thread only
		std::vector<Tracked> g_tracked;  // last inflated actors, newest first
		double            g_showFor = 0.0;       // seconds left of the "after ejaculation" window
		bool              g_forced = false;      // shown with the hotkey
		bool              g_suppressed = false;  // hidden with the hotkey until the next ejaculation
		bool              g_visible = false;
		bool              g_edit = false;
		bool              g_editWanted = false;
		std::uint32_t     g_pulse = 0;
		std::string       g_lastJson;
		Clock::time_point g_last = Clock::now();
		Clock::time_point g_hideAt{};

		std::int64_t NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
		}

		template <class F>
		void OnMain(F&& fn)
		{
			if (auto* tasks = SKSE::GetTaskInterface()) tasks->AddTask(std::forward<F>(fn));
		}

		std::string Quote(const std::string& text)
		{
			std::string out = "\"";
			for (const char c : text) {
				if (c == '"' || c == '\\') out += '\\';
				if (static_cast<unsigned char>(c) >= 0x20) out += c;
			}
			return out + "\"";
		}

		bool Ready() { return g_api && g_domReady.load() && g_api->IsValid(g_view); }

		bool MenusBlockHud(bool hideWithHud)
		{
			auto* ui = RE::UI::GetSingleton();
			return !ui || ui->GameIsPaused() || (hideWithHud && !ui->IsShowingMenus()) ||
			       ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		// Remembers who was inflated, also after the engine has forgotten them (back to normal)
		void Track(const std::vector<ActorView>& actors)
		{
			for (auto& t : g_tracked) {  // not reported now = back to normal
				t.view.fill = 0.0f;
				t.view.inScene = false;
				t.view.secondsLeft = -1.0;
				for (auto& p : t.view.parts) p.fill = 0.0f;
			}
			for (const auto& a : actors) {
				auto it = std::find_if(g_tracked.begin(), g_tracked.end(), [&](const Tracked& t) { return t.view.actorID == a.actorID; });
				if (it == g_tracked.end()) it = g_tracked.insert(g_tracked.end(), Tracked{});
				it->view = a;
				if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(a.actorID)) {
					const char* name = actor->GetDisplayFullName();
					if (name) it->name = name;
				}
			}
			std::stable_sort(g_tracked.begin(), g_tracked.end(), [](const Tracked& l, const Tracked& r) { return l.view.order > r.view.order; });
			if (g_tracked.size() > 12) g_tracked.resize(12);
		}

		std::string ActorsJson(const WidgetSettings& w)
		{
			std::string out = "[";
			int         count = 0;
			for (const auto& t : g_tracked) {
				if (count >= w.maxActors) break;
				const auto& a = t.view;
				if (count++) out += ',';
				out += "{\"name\":" + Quote(t.name.empty() ? "?" : t.name) +
				       ",\"fill\":" + std::to_string(static_cast<int>(a.fill * 100.0f + 0.5f)) +
				       ",\"scene\":" + (a.inScene ? "true" : "false") +
				       ",\"left\":" + std::to_string(static_cast<int>(a.secondsLeft)) + ",\"parts\":[";
				for (std::size_t i = 0; i < a.parts.size() && (w.maxParts == 0 || i < static_cast<std::size_t>(w.maxParts)); ++i) {
					if (i) out += ',';
					out += "[" + Quote(a.parts[i].label) + "," + std::to_string(static_cast<int>(a.parts[i].fill * 100.0f + 0.5f)) + "]";
				}
				out += "]}";
			}
			return out + "]";
		}

		void StopEdit()
		{
			g_edit = g_editWanted = false;
			if (g_api && g_api->IsValid(g_view) && g_api->HasFocus(g_view)) g_api->Unfocus(g_view);
		}

		// The one place that decides what is on screen. Main thread.
		void Update()
		{
			const auto   now = Clock::now();
			const double dt = std::min(0.5, std::chrono::duration<double>(now - g_last).count());
			g_last = now;
			if (!Ready()) return;

			const auto     w = Config::Widget();  // the full settings are copied only when actors must be read
			const bool     inGame = Runtime::InGame();
			const bool     preview = NowMs() < g_previewUntil.load();
			const bool     blocked = MenusBlockHud(w.hideWithHud);

			const auto pulse = Runtime::GetEngine().OrgasmPulse();
			const bool newOrgasm = pulse != g_pulse;
			if (newOrgasm) {
				g_pulse = pulse;
				g_showFor = w.seconds;
				g_suppressed = false;
			} else if (!blocked) {
				g_showFor = std::max(0.0, g_showFor - dt);
			}

			if (g_editWanted && inGame && !blocked) {
				g_editWanted = false;
				g_api->Show(g_view);
				g_edit = g_api->Focus(g_view, false, false);
			}
			if (g_edit && (!inGame || !g_api->HasFocus(g_view))) StopEdit();

			auto       readActors = []() { Track(Runtime::GetEngine().Snapshot(Runtime::Now(), Config::Copy())); };
			// while hidden, actors are read only after an ejaculation (or once after loading a save)
			const bool mustRead = inGame && (newOrgasm || (g_tracked.empty() && Runtime::GetEngine().HasWork()));
			if (mustRead) readActors();

			bool visible = false;
			if (inGame && w.enabled && !blocked) {
				const bool automatic = w.mode == 1 || (w.mode == 0 && (g_showFor > 0.0 || (w.keepVisible && !g_tracked.empty())));
				visible = g_forced || (automatic && !g_suppressed);
			}
			visible = visible || g_edit || (inGame && preview);
			if (inGame && visible && !mustRead) readActors();

			if (visible && !g_visible) g_api->Show(g_view);
			if (!visible && g_visible) g_hideAt = now + std::chrono::milliseconds(static_cast<int>(w.fadeOut * 1000.0f) + 100);
			g_visible = visible;
			if (!visible && !g_api->IsHidden(g_view) && (now >= g_hideAt || blocked)) g_api->Hide(g_view);
			if (!visible && g_api->IsHidden(g_view) && g_lastJson.find("\"visible\":false") != std::string::npos) return;

			char head[512];
			std::snprintf(head, sizeof(head),
				"{\"visible\":%s,\"edit\":%s,\"sample\":%s,\"percent\":%s,\"parts\":%s,\"style\":%d,\"x\":%.2f,\"y\":%.2f,"
				"\"cards\":%d,\"scale\":%.2f,\"opacity\":%.2f,\"fadeIn\":%.2f,\"fadeOut\":%.2f,\"editKey\":%d,\"actors\":",
				visible ? "true" : "false", g_edit ? "true" : "false", (preview || g_edit) ? "true" : "false",
				w.percent ? "true" : "false", w.parts ? "true" : "false", w.style, w.x, w.y, w.maxActors, w.scale,
				w.opacity / 100.0f, w.fadeIn, w.fadeOut, w.editKey);
			std::string json = head + ActorsJson(w) + "}";
			if (json != g_lastJson) {
				g_lastJson = std::move(json);
				g_api->InteropCall(g_view, "oiState", g_lastJson.c_str());
			}
		}

		void QueueUpdate()
		{
			if (g_queued.exchange(true)) return;
			OnMain([]() {
				g_queued = false;
				Update();
			});
		}

		// Messages from the page: "x,y,scale,opacity,percent,parts,style,cards" or "done"
		void OnPageEvent(const char* argument)
		{
			const std::string text = argument ? argument : "";
			OnMain([text]() {
				if (text == "done") {
					StopEdit();
				} else {
					WidgetSettings w = Config::Widget();
					int            percent = 0, parts = 0;
					if (std::sscanf(text.c_str(), "%f,%f,%f,%f,%d,%d,%d,%d", &w.x, &w.y, &w.scale, &w.opacity, &percent, &parts, &w.style, &w.maxActors) != 8) return;
					w.percent = percent != 0;
					w.parts = parts != 0;
					Config::ReplaceWidget(w);
				}
				Update();
			});
		}

		class KeySink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* events, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!events || !Runtime::InGame()) return RE::BSEventNotifyControl::kContinue;
				for (auto* e = *events; e; e = e->next) {
					auto* button = e->AsButtonEvent();
					if (!button || !button->IsDown() || button->GetDevice() != RE::INPUT_DEVICE::kKeyboard) continue;
					auto* ui = RE::UI::GetSingleton();
					if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME)) continue;
					const auto w = Config::Widget();
					const int  code = static_cast<int>(button->GetIDCode());
					if (!w.enabled || code == 0) continue;
					if (code == w.toggleKey) ToggleVisible();
					else if (code == w.editKey) StartEdit();
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		KeySink g_keys;
	}

	void Init()
	{
		if (g_api) return;
		g_api = static_cast<PRISMA_UI_API::IVPrismaUI1*>(PRISMA_UI_API::RequestPluginAPI(PRISMA_UI_API::InterfaceVersion::V1));
		if (!g_api) {
			logger::info("OInflation: PrismaUI not found, the on-screen widget is off");
			return;
		}
		g_view = g_api->CreateView("OInflation/widget.html", [](PrismaView) { g_domReady = true; });
		g_api->RegisterJSListener(g_view, "oiEvent", OnPageEvent);
		g_api->Hide(g_view);
		if (auto* input = RE::BSInputDeviceManager::GetSingleton()) input->AddEventSink(&g_keys);

		g_timer = std::jthread([](std::stop_token stop) {
			while (!stop.stop_requested()) {
				std::this_thread::sleep_for(250ms);
				if (g_domReady.load()) QueueUpdate();
			}
		});
	}

	void Reset()
	{
		OnMain([]() {
			g_tracked.clear();
			g_showFor = 0.0;
			g_forced = g_suppressed = false;
			g_pulse = Runtime::GetEngine().OrgasmPulse();
			StopEdit();
			Update();
		});
	}

	bool Available() { return g_api != nullptr; }

	void ToggleVisible()
	{
		OnMain([]() {
			if (g_visible) {
				g_forced = false;
				g_suppressed = true;
				g_showFor = 0.0;
				StopEdit();
			} else {
				g_forced = true;
				g_suppressed = false;
			}
			Update();
		});
	}

	void StartEdit()
	{
		OnMain([]() { g_editWanted = true; });
	}

	void Preview() { g_previewUntil = NowMs() + 400; }
}
