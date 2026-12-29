#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <limits>
#include <mutex>
#include <sstream>

namespace OInf::Config
{
	namespace
	{
		std::mutex  g_mutex;
		Settings    g_settings;
		std::string g_path{ "Data/SKSE/Plugins/OInflation.ini" };
		bool        g_dirty{ false };
		std::filesystem::file_time_type g_fileTime{};     // modification time of the .ini as we last saw/wrote it
		bool                            g_haveFileTime{ false };
		std::filesystem::file_time_type g_pendingTime{};  // a newer file time that must stay the same one more check
		bool                            g_havePending{ false };

		bool StatFile(std::filesystem::file_time_type& t)
		{
			std::error_code ec;
			const auto      x = std::filesystem::last_write_time(g_path, ec);
			if (ec) return false;
			t = x;
			return true;
		}

		std::string Trim(const std::string& s)
		{
			size_t b = s.find_first_not_of(" \t\r\n");
			if (b == std::string::npos) return {};
			size_t e = s.find_last_not_of(" \t\r\n");
			return s.substr(b, e - b + 1);
		}

		bool ToBool(const std::string& v, bool def)
		{
			std::string l = v;
			std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return (char)std::tolower(c); });
			if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
			if (l == "0" || l == "false" || l == "no" || l == "off") return false;
			return def;
		}

		float ToFloat(const std::string& v, float def)
		{
			if (v.empty()) return def;
			char* end = nullptr;
			float f = std::strtof(v.c_str(), &end);
			return (end == v.c_str() || !std::isfinite(f)) ? def : f;
		}

		int ToInt(const std::string& v, int def)
		{
			const float f = ToFloat(v, (float)def);
			if (!std::isfinite(f) || (double)f < (double)std::numeric_limits<int>::min() || (double)f > (double)std::numeric_limits<int>::max()) return def;
			return (int)std::lround(f);
		}

		float ClampFinite(float value, float minimum, float maximum, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		void Sanitize(Settings& s)
		{
			s.fixedAmount = ClampFinite(s.fixedAmount, 0.0f, 100.0f, 20.0f);
			s.randomMin = ClampFinite(s.randomMin, 0.0f, 100.0f, 10.0f);
			s.randomMax = ClampFinite(s.randomMax, 0.0f, 100.0f, 50.0f);
			if (s.randomMax < s.randomMin) std::swap(s.randomMin, s.randomMax);
			s.cumSpurts = std::clamp(s.cumSpurts, 1, 10);
			s.spurtInterval = ClampFinite(s.spurtInterval, 0.1f, 5.0f, 0.5f);
			s.cleanupMinutes = ClampFinite(s.cleanupMinutes, 0.0f, 600.0f, 5.0f);
			s.deflateInterval = ClampFinite(s.deflateInterval, 1.0f, 300.0f, 10.0f);
			s.lactisStartFill = ClampFinite(s.lactisStartFill, 0.0f, 100.0f, 30.0f);
			s.lactisMaxIntensity = ClampFinite(s.lactisMaxIntensity, 0.0f, 100.0f, 70.0f);
			s.slifGlideSeconds = ClampFinite(s.slifGlideSeconds, 0.25f, 10.0f, 1.0f);
			s.cryStartFill = ClampFinite(s.cryStartFill, 0.0f, 100.0f, 30.0f);
			s.cryMaxIntensity = ClampFinite(s.cryMaxIntensity, 0.0f, 100.0f, 80.0f);
			s.crySeconds = ClampFinite(s.crySeconds, 1.0f, 600.0f, 30.0f);
			auto& w = s.widget;
			w.mode = std::clamp(w.mode, 0, 2);
			w.style = std::clamp(w.style, 0, 1);
			w.maxActors = std::clamp(w.maxActors, 1, 6);
			w.maxParts = std::clamp(w.maxParts, 0, 64);
			w.seconds = ClampFinite(w.seconds, 1.0f, 120.0f, 8.0f);
			w.x = ClampFinite(w.x, 0.0f, 100.0f, 3.0f);
			w.y = ClampFinite(w.y, 0.0f, 100.0f, 40.0f);
			w.scale = ClampFinite(w.scale, 0.5f, 2.5f, 1.0f);
			w.opacity = ClampFinite(w.opacity, 20.0f, 100.0f, 90.0f);
			w.fadeIn = ClampFinite(w.fadeIn, 0.0f, 5.0f, 0.4f);
			w.fadeOut = ClampFinite(w.fadeOut, 0.0f, 5.0f, 0.8f);
			w.toggleKey = std::clamp(w.toggleKey, 0, 255);
			w.editKey = std::clamp(w.editKey, 0, 255);
			int mode = std::clamp((int)s.amountMode, 0, 1);  // old value 2 (OCum) becomes Random
			s.amountMode = (AmountMode)mode;
			auto fix = [](MorphSlot& m) {
				m.maxSize = ClampFinite(m.maxSize, 0.0f, 500.0f, 0.0f);
				m.name = Trim(m.name);
				if (m.name.size() > 63) m.name.resize(63);
				m.target = (Target)std::clamp((int)m.target, 0, 4);
			};
			if ((int)s.slots.size() > kMaxSlots) s.slots.resize(kMaxSlots);
			if ((int)s.maleSlots.size() > kMaxSlots) s.maleSlots.resize(kMaxSlots);
			for (auto& m : s.slots) fix(m);
			for (auto& m : s.maleSlots) fix(m);
		}
	}

	std::string ToIni(const Settings& s)
	{
		std::ostringstream o;
		o << "; OInflation settings. You can edit this file, but the in-game menu (SKSE Menu Framework) is easier.\n";
		o << "[General]\n";
		o << "Enabled=" << s.enabled << "\n";
		o << "NpcScenes=" << s.npcScenes << "\n";
		o << "AlwaysFillToMax=" << s.alwaysFillToMax << "\n";
		o << "AlwaysInflate=" << s.alwaysInflate << "\n";
		o << "Vagina=" << s.vagina << "\n";
		o << "Rectum=" << s.rectum << "\n";
		o << "Throat=" << s.throat << "\n";
		o << "; AmountMode: 0 = fixed percent, 1 = random percent between RandomMin and RandomMax\n";
		o << "AmountMode=" << (int)s.amountMode << "\n";
		o << "FixedAmount=" << s.fixedAmount << "\n";
		o << "RandomMin=" << s.randomMin << "\n";
		o << "RandomMax=" << s.randomMax << "\n";
		o << "CumSpurts=" << s.cumSpurts << "\n";
		o << "SpurtInterval=" << s.spurtInterval << "\n";
		o << "AutoCleanup=" << s.autoCleanup << "\n";
		o << "; CleanupMinutes = time (after the scene ends) the body needs to return to normal\n";
		o << "CleanupMinutes=" << s.cleanupMinutes << "\n";
		o << "ProgressiveDeflation=" << s.progressiveDeflate << "\n";
		o << "DeflateInterval=" << s.deflateInterval << "\n";
		o << "; Tears through Lacrima (optional mod): CryStartFill = % filled that starts the crying\n";
		o << "CryEnabled=" << s.cryEnabled << "\n";
		o << "CryStartFill=" << s.cryStartFill << "\n";
		o << "CryMaxIntensity=" << s.cryMaxIntensity << "\n";
		o << "CryWhileInflated=" << s.cryWhileInflated << "\n";
		o << "CrySeconds=" << s.crySeconds << "\n";
		o << "CryMascara=" << s.cryMascara << "\n";
		o << "CryMales=" << s.cryMales << "\n";
		o << "; Milk leak through Lactis (optional mod, women only)\n";
		o << "LactisEnabled=" << s.lactisEnabled << "\n";
		o << "LactisStartFill=" << s.lactisStartFill << "\n";
		o << "LactisMaxIntensity=" << s.lactisMaxIntensity << "\n";
		o << "LactisDrip=" << s.lactisDrip << "\n";
		o << "\n; PPA native wash integration\n";
		o << "PpaWash=" << s.ppaWash << "\n";
		o << "\n; UseSlifRamp: smooth transitions through SLIF NG (needs Incremental Inflation ON in SLIF NG)\n";
		o << "UseSlifRamp=" << s.useSlifRamp << "\n";
		o << "SlifGlideSeconds=" << s.slifGlideSeconds << "\n";
		const auto& w = s.widget;
		o << "\n[Widget]\n; Mode: 0 = after ejaculation, 1 = always, 2 = hotkey only. Keys are keyboard scan codes (0 = none)\n";
		o << "Enabled=" << w.enabled << "\nMode=" << w.mode << "\nKeepVisible=" << w.keepVisible << "\nHideWithHud=" << w.hideWithHud
		  << "\nSeconds=" << w.seconds << "\nPercent=" << w.percent << "\nParts=" << w.parts << "\nStyle=" << w.style
		  << "\nMaxActors=" << w.maxActors << "\nMaxSliders=" << w.maxParts << "\nX=" << w.x << "\nY=" << w.y << "\nScale=" << w.scale
		  << "\nOpacity=" << w.opacity << "\nFadeIn=" << w.fadeIn << "\nFadeOut=" << w.fadeOut
		  << "\nToggleKey=" << w.toggleKey << "\nEditKey=" << w.editKey << "\n";
		o << "\n[Lists]\n; How many slots each list has. Target: 0 = slider by name, 1 = belly, 2 = breasts, 3 = butt, 4 = scrotum\n";
		o << "WomenCount=" << s.slots.size() << "\n";
		o << "MenCount=" << s.maleSlots.size() << "\n";
		auto writeSlots = [&](const char* prefix, const std::vector<MorphSlot>& slots) {
			for (size_t i = 0; i < slots.size(); ++i) {
				o << "\n[" << prefix << (i + 1) << "]\n";
				o << "Target=" << (int)slots[i].target << "\n";
				o << "Name=" << slots[i].name << "\n";
				o << "MaxSize=" << slots[i].maxSize << "\n";
				o << "Negative=" << slots[i].negative << "\n";
			}
		};
		o << "\n; Women (and everybody who is not a man):\n";
		writeSlots("Morph", s.slots);
		o << "\n; Men:\n";
		writeSlots("MaleMorph", s.maleSlots);
		return o.str();
	}

	Settings FromIni(const std::string& text)
	{
		std::map<std::string, std::map<std::string, std::string>> ini;
		std::string section;
		std::istringstream in(text);
		std::string line;
		while (std::getline(in, line)) {
			line = Trim(line);
			if (line.empty() || line[0] == ';' || line[0] == '#') continue;
			if (line.front() == '[' && line.back() == ']') {
				section = Trim(line.substr(1, line.size() - 2));
				continue;
			}
			auto eq = line.find('=');
			if (eq == std::string::npos) continue;
			ini[section][Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
		}

		Settings s;  // defaults for everything that is missing
		auto get = [&](const std::string& sec, const std::string& key) -> const std::string* {
			auto a = ini.find(sec);
			if (a == ini.end()) return nullptr;
			auto b = a->second.find(key);
			return b == a->second.end() ? nullptr : &b->second;
		};
		auto B = [&](const char* k, bool& v) { if (auto p = get("General", k)) v = ToBool(*p, v); };
		auto F = [&](const char* k, float& v) { if (auto p = get("General", k)) v = ToFloat(*p, v); };

		B("Enabled", s.enabled);
		B("NpcScenes", s.npcScenes);
		B("AlwaysFillToMax", s.alwaysFillToMax);
		B("AlwaysInflate", s.alwaysInflate);
		B("Vagina", s.vagina);
		B("Rectum", s.rectum);
		B("Throat", s.throat);
		if (auto p = get("General", "AmountMode")) s.amountMode = (AmountMode)ToInt(*p, (int)s.amountMode);
		F("FixedAmount", s.fixedAmount);
		F("RandomMin", s.randomMin);
		F("RandomMax", s.randomMax);
		if (auto p = get("General", "CumSpurts")) s.cumSpurts = ToInt(*p, s.cumSpurts);
		F("SpurtInterval", s.spurtInterval);
		B("AutoCleanup", s.autoCleanup);
		F("CleanupMinutes", s.cleanupMinutes);
		B("ProgressiveDeflation", s.progressiveDeflate);
		F("DeflateInterval", s.deflateInterval);
		B("UseSlifRamp", s.useSlifRamp);
		F("SlifGlideSeconds", s.slifGlideSeconds);
		B("PpaWash", s.ppaWash);
		B("CryEnabled", s.cryEnabled);
		F("CryStartFill", s.cryStartFill);
		F("CryMaxIntensity", s.cryMaxIntensity);
		B("CryWhileInflated", s.cryWhileInflated);
		F("CrySeconds", s.crySeconds);
		B("CryMascara", s.cryMascara);
		B("CryMales", s.cryMales);
		B("LactisEnabled", s.lactisEnabled);
		F("LactisStartFill", s.lactisStartFill);
		F("LactisMaxIntensity", s.lactisMaxIntensity);
		B("LactisDrip", s.lactisDrip);

		auto WB = [&](const char* k, bool& v) { if (auto p = get("Widget", k)) v = ToBool(*p, v); };
		auto WF = [&](const char* k, float& v) { if (auto p = get("Widget", k)) v = ToFloat(*p, v); };
		auto WI = [&](const char* k, int& v) { if (auto p = get("Widget", k)) v = ToInt(*p, v); };
		auto& w = s.widget;
		WB("Enabled", w.enabled); WI("Mode", w.mode); WB("KeepVisible", w.keepVisible); WB("HideWithHud", w.hideWithHud);
		WF("Seconds", w.seconds); WB("Percent", w.percent); WB("Parts", w.parts); WI("Style", w.style);
		WI("MaxActors", w.maxActors); WI("MaxSliders", w.maxParts); WF("X", w.x); WF("Y", w.y); WF("Scale", w.scale); WF("Opacity", w.opacity);
		WF("FadeIn", w.fadeIn); WF("FadeOut", w.fadeOut); WI("ToggleKey", w.toggleKey); WI("EditKey", w.editKey);

		auto readSlot = [&](const std::string& sec) {
			MorphSlot m;  // empty unless the file says otherwise
			if (auto p = get(sec, "Target")) m.target = (Target)ToInt(*p, 0);
			if (auto p = get(sec, "Name")) m.name = *p;
			if (auto p = get(sec, "MaxSize")) m.maxSize = ToFloat(*p, 0.0f);
			if (auto p = get(sec, "Negative")) m.negative = ToBool(*p, false);
			return m;
		};
		auto readList = [&](const char* prefix, const char* countKey, std::vector<MorphSlot>& out) {
			if (auto p = get("Lists", countKey)) {
				// current format: the file says how many slots there are
				const int n = std::clamp(ToInt(*p, 0), 0, kMaxSlots);
				out.clear();
				for (int i = 1; i <= n; ++i) out.push_back(readSlot(prefix + std::to_string(i)));
				return;
			}
			// older files: [Morph1] ... [Morph10]. Keep the order (so saved games still match), drop the empty tail.
			int last = 0;
			for (int i = 1; i <= kMaxSlots; ++i) {
				if (ini.count(prefix + std::to_string(i))) last = i;
			}
			if (last == 0) return;  // nothing in the file: keep the defaults
			out.clear();
			for (int i = 1; i <= last; ++i) out.push_back(readSlot(prefix + std::to_string(i)));
			while (!out.empty() && !out.back().Active()) out.pop_back();
		};
		readList("Morph", "WomenCount", s.slots);
		readList("MaleMorph", "MenCount", s.maleSlots);
		Sanitize(s);
		return s;
	}

	Settings Copy()
	{
		std::lock_guard lk(g_mutex);
		return g_settings;
	}

	void Replace(const Settings& s)
	{
		std::lock_guard lk(g_mutex);
		g_settings = s;
		Sanitize(g_settings);
		g_dirty = true;
	}

	WidgetSettings Widget()
	{
		std::lock_guard lk(g_mutex);
		return g_settings.widget;
	}

	void ReplaceWidget(const WidgetSettings& w)
	{
		std::lock_guard lk(g_mutex);
		if (g_settings.widget == w) return;
		g_settings.widget = w;
		Sanitize(g_settings);
		g_dirty = true;
	}

	void Load(const std::string& path)
	{
		std::lock_guard lk(g_mutex);
		g_path = path;
		std::ifstream f(path);
		if (f) {
			std::stringstream ss;
			ss << f.rdbuf();
			g_settings = FromIni(ss.str());
			g_dirty = false;
			g_haveFileTime = StatFile(g_fileTime);
		} else {
			g_settings = Settings{};
			g_dirty = true;  // create the file with defaults
		}
	}

	static void WriteLocked()
	{
		// write to a temporary file first, so a crash can never leave a half-written .ini behind
		namespace fs = std::filesystem;
		std::error_code ec;
		fs::path        p(g_path);
		if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
		const fs::path tmp = p.string() + ".tmp";
		{
			std::ofstream f(tmp, std::ios::trunc);
			if (!f) return;
			f << ToIni(g_settings);
			if (!f.good()) return;
		}
		fs::rename(tmp, p, ec);
		if (ec) {  // rename can fail on some setups: fall back to a direct write
			std::ofstream f(p, std::ios::trunc);
			if (!f) return;
			f << ToIni(g_settings);
			fs::remove(tmp, ec);
		}
		g_dirty = false;
		g_haveFileTime = StatFile(g_fileTime);  // our own write must not look like an outside edit
	}

	void SaveIfDirty()
	{
		std::lock_guard lk(g_mutex);
		if (g_dirty) WriteLocked();
	}

	ReloadResult ReloadIfChangedOnDisk()
	{
		std::lock_guard lk(g_mutex);
		if (g_dirty) return {};  // changes made in the menu are waiting to be saved: they win

		std::filesystem::file_time_type t;
		if (!StatFile(t)) return {};
		if (g_haveFileTime && t == g_fileTime) {
			g_havePending = false;
			return {};
		}
		// the file changed: wait until it stays the same for one more check (an editor may still be writing)
		if (!g_havePending || g_pendingTime != t) {
			g_pendingTime = t;
			g_havePending = true;
			return {};
		}
		g_havePending = false;
		g_fileTime = t;
		g_haveFileTime = true;

		std::ifstream f(g_path);
		if (!f) return {};
		std::stringstream ss;
		ss << f.rdbuf();
		const std::string text = ss.str();
		if (text.find_first_not_of(" \t\r\n") == std::string::npos) return {};  // empty file: ignore it

		const Settings parsed = FromIni(text);
		if (parsed == g_settings) return {};

		ReloadResult r;
		r.applied = true;
		r.slotsChanged = !(parsed.slots == g_settings.slots) || !(parsed.maleSlots == g_settings.maleSlots);
		g_settings = parsed;
		return r;
	}

	void ResetDefaults()
	{
		std::lock_guard lk(g_mutex);
		g_settings = Settings{};
		g_dirty = true;
	}

}
