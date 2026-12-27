#include "SceneData.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "Json.h"

namespace OInf::SceneData
{
	namespace fs = std::filesystem;

	namespace
	{
		struct ActionDef
		{
			std::vector<std::string> actorCum;   // cum slots of the "actor" side (e.g. blowjob -> mouth)
			std::vector<std::string> targetCum;  // cum slots of the "target" side (e.g. vaginalsex -> vagina)
		};

		struct SceneAction
		{
			std::string type;
			int         actor{ -1 };
			int         target{ -1 };
		};

		using ActionMap = std::unordered_map<std::string, ActionDef>;
		using PathMap = std::unordered_map<std::string, std::string>;

		std::mutex                                                g_mutex;
		std::string                                               g_root{ "Data/SKSE/Plugins/OStim" };
		bool                                                      g_indexed{ false };
		PathMap                                                   g_scenePaths;  // lowercase scene id -> file
		ActionMap                                                 g_actions;     // lowercase action name/alias -> def
		std::unordered_map<std::string, std::vector<SceneAction>> g_sceneCache;  // parsed scenes

		std::string Lower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
			return s;
		}

		bool ReadFile(const fs::path& p, std::string& out)
		{
			std::ifstream f(p, std::ios::binary);
			if (!f) return false;
			std::stringstream ss;
			ss << f.rdbuf();
			out = ss.str();
			return true;
		}

		void ReadCumSlots(const Json::Value* side, std::vector<std::string>& out)
		{
			if (!side) return;
			auto* lists = side->Find("stringLists");
			if (!lists) return;
			auto* cum = lists->Find("cum");
			if (!cum || !cum->IsArray()) return;
			for (auto& e : cum->a) {
				if (e.IsString()) out.push_back(Lower(e.s));
			}
		}

		void LoadActionFile(const fs::path& p, ActionMap& actions)
		{
			std::string text;
			if (!ReadFile(p, text)) return;
			Json::Value root;
			if (!Json::Parse(text, root) || !root.IsObject()) return;

			ActionDef def;
			ReadCumSlots(root.Find("actor"), def.actorCum);
			ReadCumSlots(root.Find("target"), def.targetCum);

			actions[Lower(p.stem().string())] = def;
			if (auto* al = root.Find("aliases"); al && al->IsArray()) {
				for (auto& a : al->a) {
					if (a.IsString()) actions.emplace(Lower(a.s), def);  // never overrides a real action name
				}
			}
		}

		bool IsJson(const fs::path& p)
		{
			return Lower(p.extension().string()) == ".json";
		}

		// returns nullptr when the scene is unknown; g_mutex must be held
		const std::vector<SceneAction>* LoadScene(const std::string& idLower)
		{
			if (auto it = g_sceneCache.find(idLower); it != g_sceneCache.end()) return &it->second;

			auto pit = g_scenePaths.find(idLower);
			if (pit == g_scenePaths.end()) return nullptr;

			std::vector<SceneAction> actions;
			std::string              text;
			Json::Value              root;
			if (ReadFile(pit->second, text) && Json::Parse(text, root) && root.IsObject()) {
				if (auto* arr = root.Find("actions"); arr && arr->IsArray()) {
					for (auto& a : arr->a) {
						if (!a.IsObject()) continue;
						SceneAction sa;
						if (auto* t = a.Find("type"); t && t->IsString()) sa.type = Lower(t->s);
						if (auto* x = a.Find("actor"); x && x->IsNumber()) sa.actor = (int)x->n;
						if (auto* x = a.Find("target"); x && x->IsNumber()) sa.target = (int)x->n;
						else sa.target = sa.actor;  // OStim: no target means "same as actor"
						actions.push_back(std::move(sa));
					}
				}
			}
			return &(g_sceneCache[idLower] = std::move(actions));
		}
	}

	void SetRoot(const std::string& root)
	{
		std::lock_guard lk(g_mutex);
		g_root = root;
		g_indexed = false;
	}

	void BuildIndex()
	{
		// The slow disk scan happens WITHOUT holding the lock; only the final swap is locked.
		std::string root;
		{
			std::lock_guard lk(g_mutex);
			root = g_root;
		}

		ActionMap          actions;
		PathMap            scenes;
		std::error_code    ec;
		const fs::path     base(root);
		const auto         opts = fs::directory_options::skip_permission_denied;

		for (fs::recursive_directory_iterator it(base / "actions", opts, ec), end; !ec && it != end; it.increment(ec)) {
			if (it->is_regular_file(ec) && IsJson(it->path())) LoadActionFile(it->path(), actions);
		}
		ec.clear();
		for (fs::recursive_directory_iterator it(base / "scenes", opts, ec), end; !ec && it != end; it.increment(ec)) {
			if (it->is_regular_file(ec) && IsJson(it->path())) scenes[Lower(it->path().stem().string())] = it->path().string();
		}

		std::lock_guard lk(g_mutex);
		g_actions = std::move(actions);
		g_scenePaths = std::move(scenes);
		g_sceneCache.clear();
		g_indexed = true;
	}

	std::vector<CumTarget> GetCumTargets(const std::string& sceneID, int orgasmerPos)
	{
		bool needIndex;
		{
			std::lock_guard lk(g_mutex);
			needIndex = !g_indexed;
		}
		if (needIndex) BuildIndex();

		std::vector<CumTarget> result;
		std::lock_guard        lk(g_mutex);

		auto* actions = LoadScene(Lower(sceneID));
		if (!actions) return result;

		for (size_t i = 0; i < actions->size(); ++i) {
			const auto& a = (*actions)[i];
			auto        dit = g_actions.find(a.type);
			if (dit == g_actions.end()) continue;

			// the cumming actor is the "actor" of the action -> cum lands on the target side's slots
			if (a.actor == orgasmerPos && a.target != orgasmerPos) {
				for (auto& slot : dit->second.targetCum) result.push_back({ a.target, slot, (int)i });
			}
			// the cumming actor is the "target" of the action -> cum lands on the actor side's slots
			if (a.target == orgasmerPos && a.actor != orgasmerPos) {
				for (auto& slot : dit->second.actorCum) result.push_back({ a.actor, slot, (int)i });
			}
		}
		return result;
	}

	size_t SceneCount()
	{
		std::lock_guard lk(g_mutex);
		return g_scenePaths.size();
	}

	size_t ActionCount()
	{
		std::lock_guard lk(g_mutex);
		return g_actions.size();
	}
}
