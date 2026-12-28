#include "PCH.h"
#include "WidgetModule.h"
#include "PrismaUI_API.h"

#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>

namespace OInf::Widget
{
    namespace
    {
        PRISMA_UI_API::IVPrismaUI1* g_api = nullptr;
        PrismaView g_view = 0;
        bool g_domReady = false;
        bool g_enabled = true;
        bool g_autoShow = true;
        std::string g_lastPayload;
        std::string g_lastConfig = R"({"showPercent":true,"compact":false,"scale":1.0})";

        std::string EscapeJson(const char* value)
        {
            std::string out;
            if (!value) return out;
            for (const unsigned char c : std::string_view(value)) {
                switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default: if (c >= 0x20) out += static_cast<char>(c); break;
                }
            }
            return out;
        }

        std::string BuildPayload(const WidgetSnapshot& snapshot)
        {
            std::ostringstream out;
            out.setf(std::ios::fixed);
            out.precision(1);
            out << "{\"actors\":[";
            bool first = true;
            for (const auto& entry : snapshot.actors) {
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(entry.actorID);
                if (!actor) continue;
                const char* rawName = actor->GetName();
                if (!first) out << ',';
                first = false;
                out << "{\"id\":" << entry.actorID
                    << ",\"name\":\"" << EscapeJson(rawName ? rawName : "Unknown")
                    << "\",\"fill\":" << std::clamp(entry.fillPercent, 0.0f, 100.0f)
                    << ",\"phase\":\"" << EscapeJson(entry.phase.c_str()) << "\"}";
            }
            out << "]}";
            return out.str();
        }

        void Call(const char* function, const char* payload = "{}")
        {
            if (g_domReady && g_api && g_view && g_api->IsValid(g_view))
                g_api->InteropCall(g_view, function, payload);
        }

        void OnDomReady(PrismaView view)
        {
            g_domReady = true;
            Call("setWidgetConfig", g_lastConfig.c_str());
            if (!g_lastPayload.empty()) Call("setActors", g_lastPayload.c_str());
        }
    }

    bool Available() { return g_api != nullptr && g_view != 0 && g_api->IsValid(g_view); }

    void Initialize()
    {
        if (g_api) return;
        g_api = PRISMA_UI_API::RequestPluginAPI();
        if (!g_api) {
            logger::info("OInflation: PrismaUI not found; inflation HUD disabled");
            return;
        }
        g_view = g_api->CreateView("OInflationNG/index.html", OnDomReady);
        if (!g_view) {
            logger::warn("OInflation: PrismaUI could not create the inflation HUD view");
            g_api = nullptr;
            return;
        }
        g_api->SetOrder(g_view, 100);
        g_api->Hide(g_view);
        logger::info("OInflation: PrismaUI HUD initialized");
    }

    void ApplySettings(const Settings& settings)
    {
        g_enabled = settings.widgetEnabled;
        g_autoShow = settings.widgetAutoShow;
        std::ostringstream json;
        json.setf(std::ios::fixed);
        json.precision(2);
        json << "{\"showPercent\":" << (settings.widgetShowPercent ? "true" : "false")
             << ",\"compact\":" << (settings.widgetCompact ? "true" : "false")
             << ",\"scale\":" << settings.widgetScale << "}";
        g_lastConfig = json.str();
        if (!Available()) return;
        Call("setWidgetConfig", g_lastConfig.c_str());
        if (g_enabled) g_api->Show(g_view);
        else g_api->Hide(g_view);
    }

    void Show() { if (Available() && g_enabled) g_api->Show(g_view); }
    void Hide() { if (Available()) g_api->Hide(g_view); }
    void ShowAll() { Show(); Call("showAllActors"); }
    void HideAll() { Show(); Call("hideAllActors"); }
    void ResetPosition() { Call("resetWidgetPosition"); }

    void Update(const WidgetSnapshot& snapshot)
    {
        if (!g_enabled || !Available()) return;
        const std::string payload = BuildPayload(snapshot);
        if (payload == g_lastPayload) return;

        bool newActor = false;
        if (g_autoShow) {
            static std::unordered_set<std::uint32_t> previousActors;
            std::unordered_set<std::uint32_t> currentActors;
            currentActors.reserve(snapshot.actors.size());
            for (const auto& actor : snapshot.actors) {
                currentActors.insert(actor.actorID);
                if (!previousActors.contains(actor.actorID) && actor.fillPercent > 0.01f) newActor = true;
            }
            previousActors.swap(currentActors);
        }
        g_lastPayload = payload;
        Call("setActors", g_lastPayload.c_str());
        if (newActor && g_api->IsHidden(g_view)) g_api->Show(g_view);
    }
}
