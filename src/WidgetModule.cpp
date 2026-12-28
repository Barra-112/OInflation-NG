#include "PCH.h"
#include "WidgetModule.h"
#include "PrismaUI_API.h"

#include <cmath>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace OInf::Widget
{
    namespace
    {
        PRISMA_UI_API::IVPrismaUI1* g_api = nullptr;
        PrismaView g_view = 0;
        bool g_domReady = false;
        std::string g_lastPayload;
        std::unordered_map<std::uint32_t, float> g_lastValues;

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

        void OnDomReady(PrismaView view)
        {
            g_domReady = true;
            if (!g_lastPayload.empty() && g_api && g_api->IsValid(view))
                g_api->InteropCall(view, "setActors", g_lastPayload.c_str());
        }
    }

    bool Available() { return g_api != nullptr && g_view != 0; }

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
        g_api->Hide(g_view); // HUD stays hidden until the first new inflation event
        logger::info("OInflation: PrismaUI HUD initialized");
    }

    void Update(const WidgetSnapshot& snapshot)
    {
        if (!Available() || !g_api->IsValid(g_view)) return;
        const std::string payload = BuildPayload(snapshot);
        if (payload == g_lastPayload) return;

        bool newActor = false;
        std::unordered_map<std::uint32_t, float> current;
        current.reserve(snapshot.actors.size());
        for (const auto& actor : snapshot.actors) {
            current.emplace(actor.actorID, actor.fillPercent);
            if (!g_lastValues.contains(actor.actorID) && actor.fillPercent > 0.01f) newActor = true;
        }
        g_lastValues.swap(current);
        g_lastPayload = payload;

        if (g_domReady) g_api->InteropCall(g_view, "setActors", g_lastPayload.c_str());
        if (newActor && g_api->IsHidden(g_view)) g_api->Show(g_view);
    }
}
