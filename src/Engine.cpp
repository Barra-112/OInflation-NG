#include "Engine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <unordered_map>

namespace OInf
{
	namespace
	{
		constexpr float         kEpsilon = 0.001f;        // floating point tolerance
		constexpr float         kSyncTolerance = 0.005f;  // difference to SLIF NG that counts as "changed from outside"
		constexpr double        kPollSeconds = 1.0;       // how often we ask OStim "is this actor still in a scene?"
		constexpr double        kSyncSeconds = 3.0;       // how often we compare with SLIF NG
		constexpr double        kCryRefreshSeconds = 10.0;  // while inflated, the tears are renewed this often
		constexpr double        kCryRenewSeconds = 25.0;    // ... for this long, so one missed renewal changes nothing
		constexpr std::size_t   kMaxEvents = 40;            // the Debug page keeps the last events
		constexpr double        kSyncQuietSeconds = 3.0;  // do not compare right after we wrote (the write is still travelling)
		constexpr double        kBulgeSeconds = 0.25;       // while somebody is penetrated: how often the bulge is updated
		constexpr double        kBulgeIdleSeconds = 1.0;    // otherwise: how often we look for a new penetration
		constexpr std::uint32_t kCtxAggressive = 1u << 3;   // PPA SceneContext bits
		constexpr std::uint32_t kCtxLoving = 1u << 5;
		constexpr std::uint32_t kPlayerThread = 0;        // OStim: the thread of the player is always 0
		constexpr std::uint32_t kPlayerID = 0x14;
	}

	namespace
	{
		// size of the slot (0 .. max) <-> the number SLIF NG stores in our row
		float ToRow(const MorphSlot& slot, float magnitude)
		{
			const float signedMag = slot.negative ? -magnitude : magnitude;
			return slot.IsNode() ? std::max(0.0f, 1.0f + signedMag) : signedMag;  // bones: 1.0 = neutral, sliders: 0.0 = neutral
		}
		float FromRow(bool node, bool negative, float row)
		{
			if (!node) return std::fabs(row);
			return std::max(0.0f, negative ? 1.0f - row : row - 1.0f);
		}
	}

	void Engine::Fit(ActorState& st, std::size_t n)
	{
		st.values.resize(n, 0.0f);
		st.sent.resize(n, -1.0f);
		st.startValues.resize(n, 0.0f);
	}

	Engine::Engine(IBodyWriter* writer, IGameQuery* query) : _writer(writer), _query(query), _rng(std::random_device{}()) {}

	void Engine::OnOrgasm(OrgasmInfo info)
	{
		std::lock_guard lk(_mutex);
		_pending.push_back(std::move(info));
	}

	bool Engine::HasWork() const
	{
		std::lock_guard lk(_mutex);
		return !_pending.empty() || !_steps.empty() || !_actors.empty() || _bulgeEnabled || !_bulge.empty() || !_bulgeToClear.empty();
	}

	double Engine::SecondsUntilNextWork(double now) const
	{
		std::lock_guard lk(_mutex);
		if (!_pending.empty() || !_bulgeToClear.empty()) return 0.0;

		double next = 1.0e9;
		for (const auto& step : _steps) next = std::min(next, step.due - now);
		if (_bulgeEnabled) next = std::min(next, _nextBulge - now);
		if (!_actors.empty()) {
			next = std::min(next, _nextPoll - now);
			if (_query->SlifAvailable()) next = std::min(next, _nextSync - now);
			for (const auto& [id, st] : _actors) {
				next = std::min(next, st.nextCry - now);
				if (st.phase == Phase::Hold) next = std::min(next, st.endTime - now);
				else if (st.phase == Phase::Deflate) {
					if (st.smooth) next = std::min(next, (st.stepsDone < st.stepsTotal ? st.phaseStart + (st.stepsDone + 1) * st.spacing - st.glide : st.endTime) - now);
					else if (st.stepsDone < st.stepsTotal) next = std::min(next, st.phaseStart + (st.stepsDone + 1) * st.spacing - now);
				}
			}
		}
		return std::max(0.0, next);
	}

	float Engine::PickFraction(const Settings& s)
	{
		if (s.amountMode == AmountMode::Fixed) return s.fixedAmount / 100.0f;
		std::uniform_real_distribution<float> d(s.randomMin, std::max(s.randomMin, s.randomMax));
		return d(_rng) / 100.0f;
	}

	void Engine::ApplyOrgasm(const OrgasmInfo& info, const std::vector<SceneData::CumTarget>& targets, double now, const Settings& s, bool smooth, float amountScale)
	{
		// one inflation per (receiver, action); an action may list several slots (e.g. "back" + "butt")
		std::set<std::pair<int, int>> done;
		std::set<std::string>         rejected;  // areas that were off (one note each)

		for (const auto& t : targets) {
			if (t.receiverPos < 0 || t.receiverPos >= (int)info.actorIDs.size()) continue;
			if (done.count({ t.receiverPos, t.actionIndex })) continue;

			const bool allowed = s.alwaysInflate || (t.area == "vagina" && s.vagina) || (t.area == "rectum" && s.rectum) || (t.area == "throat" && s.throat);
			if (!allowed) {
				if (rejected.insert(t.area).second) Note(now, info.orgasmerID, "cum landed in '" + t.area + "' but that area is off (General > Where the cum has to land)");
				continue;
			}
			done.insert({ t.receiverPos, t.actionIndex });

			const std::uint32_t receiver = info.actorIDs[t.receiverPos];
			if (receiver == 0 || receiver == info.orgasmerID) continue;

			auto& st = _actors[receiver];
			st.male = t.receiverPos < (int)info.actorIsFemale.size() && !info.actorIsFemale[t.receiverPos];
			const auto& slots = s.SlotsFor(st.male);
			Fit(st, slots.size());
			st.sig = SlotsSignature(slots);

			const float        fraction = PickFraction(s) * amountScale;
			bool               room = false;
			std::vector<float> delta(slots.size(), 0.0f);
			for (std::size_t i = 0; i < slots.size(); ++i) {
				const auto& slot = slots[i];
				if (!slot.Active()) continue;
				const float maxV = slot.maxSize / 100.0f;
				const float cur = st.values[i];
				if (cur + kEpsilon < maxV) room = true;
				const float want = s.alwaysFillToMax ? (maxV - cur) : (maxV * fraction);
				delta[i] = std::clamp(want, 0.0f, std::max(0.0f, maxV - cur));
			}

			if (!room) {
				// already at the maximum: nothing to add, but the actor is in a scene again (stops any deflation)
				const bool hasAny = std::any_of(st.values.begin(), st.values.end(), [](float v) { return v > 0.0f; });
				if (hasAny) {
					st.phase = Phase::InScene;
					st.dripPending = true;
					Note(now, receiver, "already at the maximum: nothing added");
				} else {
					Note(now, receiver, "nothing to inflate: this group has no active slot (Morphs)");
					_actors.erase(receiver);
				}
				continue;
			}

			st.phase = Phase::InScene;
			st.dripPending = true;
			{
				char buf[160];
				if (s.alwaysFillToMax) std::snprintf(buf, sizeof(buf), "inflated to the maximum (%s) in scene '%s'", t.area.c_str(), info.sceneID.c_str());
				else std::snprintf(buf, sizeof(buf), "inflated by %.0f%% (%s) in scene '%s'%s", fraction * 100.0f, t.area.c_str(), info.sceneID.c_str(), amountScale != 1.0f ? " [partner size applied]" : "");
				Note(now, receiver, buf);
			}

			if (smooth) {
				// SLIF NG slides to the new size by itself: send the final value once. The "spurts" become the length of the slide.
				Step step;
				step.due = now;
				step.actorID = receiver;
				step.delta = delta;
				step.rampSeconds = std::max(0.25, std::max(1, s.cumSpurts) * (double)s.spurtInterval);
				_steps.push_back(step);
				continue;
			}

			const int n = std::max(1, s.cumSpurts);
			for (int k = 0; k < n; ++k) {
				Step step;
				step.due = now + k * (double)s.spurtInterval;
				step.actorID = receiver;
				step.delta.resize(delta.size());
				for (std::size_t i = 0; i < delta.size(); ++i) step.delta[i] = delta[i] / (float)n;
				_steps.push_back(step);
			}
		}
	}

	// Tears (Lacrima): the fuller she is, the harder she cries.
	// While inflated she keeps crying, also outside the scene: the tears are renewed every few seconds with the
	// intensity of her CURRENT size, so they fade as she deflates and dry up when she is back to normal.
	void Engine::Note(double now, std::uint32_t actorID, std::string text)
	{
		if (_debugLog && _logSink) _logSink(text);
		_events.push_back({ now, actorID, std::move(text) });
		while (_events.size() > kMaxEvents) _events.pop_front();
	}

	std::vector<EngineEvent> Engine::RecentEvents() const
	{
		std::lock_guard lk(_mutex);
		return { _events.begin(), _events.end() };
	}

	void Engine::SetLogSink(std::function<void(const std::string&)> sink)
	{
		std::lock_guard lk(_mutex);
		_logSink = std::move(sink);
	}

	// how full the body is: the average of the active slots, 0 .. 1
	float Engine::FillOf(const ActorState& st, const Settings& s) const
	{
		const auto& slots = s.SlotsFor(st.male);
		float       sum = 0.0f;
		int         count = 0;
		for (std::size_t i = 0; i < slots.size() && i < st.values.size(); ++i) {
			if (!slots[i].Active()) continue;
			sum += std::clamp(st.values[i] / (slots[i].maxSize / 100.0f), 0.0f, 1.0f);
			++count;
		}
		return count > 0 ? sum / (float)count : 0.0f;
	}

	// Milk leak (Lactis), women only: the fuller she is, the more she leaks. Renewed like the tears.
	void Engine::UpdateLactis(std::uint32_t actorID, ActorState& st, const Settings& s, bool afterOrgasm)
	{
		if (!s.lactisEnabled || st.male) {
			if (st.leaking && !afterOrgasm) {  // switched off in the menu: stop what we started
				_writer->StopLeak(actorID);
				st.leaking = false;
			}
			return;
		}
		const float fill = FillOf(st, s);
		const float intensity = std::clamp(fill * s.lactisMaxIntensity / 100.0f, 0.0f, 1.0f);
		if (fill * 100.0f < s.lactisStartFill || intensity <= 0.0f) {
			if (st.leaking && !afterOrgasm) {  // she shrank below the limit: the leak stops
				_writer->StopLeak(actorID);
				st.leaking = false;
			}
			return;
		}
		_writer->Leak(actorID, intensity, (float)kCryRenewSeconds);
		st.leaking = true;
	}

	// Tears (Lacrima): the fuller she is, the harder she cries.
	// While inflated she keeps crying, also outside the scene: the tears are renewed every few seconds with the
	// intensity of her CURRENT size, so they fade as she deflates and dry up when she is back to normal.
	void Engine::UpdateTears(std::uint32_t actorID, ActorState& st, double now, const Settings& s, bool afterOrgasm)
	{
		(void)now;
		if (!s.cryEnabled || (st.male && !s.cryMales)) return;
		if (!afterOrgasm && !s.cryWhileInflated) return;

		const float fill = FillOf(st, s);
		float       factor = 1.0f;  // PPA: aggressive scenes make her cry harder, loving ones softer
		if (s.ppaContextTears) {
			const std::uint32_t flags = _query->SceneFlags(actorID);
			if (flags & kCtxAggressive) factor += s.ppaAggressiveBoost / 100.0f;
			if (flags & kCtxLoving) factor -= s.ppaLovingReduction / 100.0f;
			factor = std::max(0.0f, factor);
		}
		const float intensity = std::clamp(fill * s.cryMaxIntensity / 100.0f * factor, 0.0f, 1.0f);

		if (fill * 100.0f < s.cryStartFill || intensity <= 0.0f) {
			if (st.cried && !afterOrgasm) {  // she shrank below the limit: the tears dry up
				_writer->StopCry(actorID);
				st.cried = false;
			}
			return;
		}
		const float seconds = s.cryWhileInflated ? (float)kCryRenewSeconds : s.crySeconds;
		_writer->Cry(actorID, intensity, seconds, s.cryMascara);
		st.cried = true;
	}

	void Engine::BeginDeflation(ActorState& st, double now, const Settings& s, bool smooth)
	{
		const double total = (double)s.cleanupMinutes * 60.0;
		st.phaseStart = now;
		st.endTime = now + total;
		st.startValues = st.values;
		st.stepsDone = 0;
		st.smooth = false;
		if (!s.progressiveDeflate || total <= 0.0) {
			st.phase = Phase::Hold;  // everything goes away at once when the time is over
			return;
		}
		// N steps spread evenly over the total time, as close as possible to the interval the user asked for
		st.stepsTotal = std::max(1, (int)std::lround(total / (double)s.deflateInterval));
		st.spacing = total / (double)st.stepsTotal;
		st.smooth = smooth;
		st.glide = std::min(st.spacing, (double)s.slifGlideSeconds);  // SLIF NG's ramp timer only runs this long per step
		st.phase = Phase::Deflate;
	}

	void Engine::PushValues(std::uint32_t actorID, ActorState& st, double now, const Settings& s, double rampSeconds)
	{
		MorphValues morphs;
		const auto& slots = s.SlotsFor(st.male);
		Fit(st, slots.size());
		for (std::size_t i = 0; i < slots.size(); ++i) {
			const auto& slot = slots[i];
			if (!slot.Active()) continue;
			const float v = std::clamp(st.values[i], 0.0f, slot.maxSize / 100.0f);
			if (std::fabs(st.sent[i] - v) < 1.0e-5f) continue;  // SLIF NG already has this value

			// the increment makes SLIF NG arrive at the new value exactly when the slide time is over (it counts per quarter second)
			float increment = -1.0f;
			if (rampSeconds > 0.0) {
				const float from = std::max(st.sent[i], 0.0f);
				increment = std::max(1.0e-4f, (float)(std::fabs(v - from) / (rampSeconds * 4.0)));
			}
			st.sent[i] = v;
			morphs.push_back({ slot.IsNode() ? slot.Key() : slot.name, slot.IsNode(), ToRow(slot, v), increment });
		}
		if (morphs.empty()) return;
		_writer->SetMorphs(actorID, morphs);
		st.lastPush = now;

		if (_debugLog) {  // exactly what SLIF NG receives: the first values, then "and N more"
			std::string text = "wrote to SLIF NG:";
			for (std::size_t i = 0; i < morphs.size() && i < 4; ++i) {
				char buf[96];
				std::snprintf(buf, sizeof(buf), " %s=%.3f", morphs[i].name.c_str(), morphs[i].value);
				text += buf;
			}
			if (morphs.size() > 4) text += " and " + std::to_string(morphs.size() - 4) + " more";
			Note(now, actorID, text);
		}
	}

	// The belly (or any slot) bulges while something is deep inside, and goes back when it comes out.
	// It lives under its own SLIF NG mod name, so it adds to the inflation instead of fighting it.
	void Engine::SendBulge(std::uint32_t actorID, float magnitude, double now, const Settings& s)
	{
		(void)now;
		auto&       bs = _bulge[actorID];
		const auto& slot = s.bulgeSlot;
		const float delta = std::fabs(magnitude - bs.sent);

		MorphWrite w;
		w.node = slot.IsNode();
		w.name = slot.IsNode() ? slot.Key() : slot.name;
		w.value = ToRow(slot, magnitude);
		w.increment = std::max(1.0e-4f, (float)(delta / (kBulgeSeconds * 4.0)));  // SLIF NG arrives exactly at the next update
		_writer->SetBulge(actorID, w);
		bs.sent = magnitude;
	}

	void Engine::ProcessBulge(const std::vector<BulgeInput>& inputs, double now, const Settings& s)
	{
		const float maxV = s.bulgeSlot.maxSize / 100.0f;
		const float start = s.bulgeStartDepth / 100.0f;
		const float minStep = std::max(0.002f, 0.02f * maxV);  // changes smaller than this are not worth a call

		std::set<std::uint32_t> seen;
		for (const auto& in : inputs) {
			seen.insert(in.actorID);
			const float fill = std::clamp((in.depthRatio - start) / std::max(0.05f, 1.0f - start), 0.0f, 1.0f);
			const float magnitude = fill * maxV;

			auto it = _bulge.find(in.actorID);
			if (it == _bulge.end()) {
				if (magnitude < minStep) continue;  // nothing to show yet: do not even track the actor
				it = _bulge.emplace(in.actorID, BulgeState{}).first;
			}
			it->second.zeroSince = -1.0;
			if (std::fabs(magnitude - it->second.sent) >= minStep) SendBulge(in.actorID, magnitude, now, s);
		}

		// nobody inside any more: slide back to zero, then remove the row a moment later
		std::vector<std::uint32_t> gone;
		for (auto& [id, bs] : _bulge) {
			if (seen.count(id)) continue;
			if (bs.sent > 1.0e-4f) {
				SendBulge(id, 0.0f, now, s);
				bs.zeroSince = now;
			} else if (bs.zeroSince < 0.0) {
				bs.zeroSince = now;
			} else if (now - bs.zeroSince > 1.5) {
				gone.push_back(id);
			}
		}
		for (auto id : gone) {
			_writer->ClearBulge(id);
			_bulge.erase(id);
		}
	}

	void Engine::ClearBulgeRows()
	{
		std::lock_guard lk(_mutex);
		for (auto& [id, bs] : _bulge) _writer->ClearBulge(id);
		_bulge.clear();
	}

	std::vector<std::uint32_t> Engine::ExportBulge() const
	{
		std::lock_guard            lk(_mutex);
		std::vector<std::uint32_t> out;
		for (const auto& [id, bs] : _bulge) out.push_back(id);
		return out;
	}

	void Engine::ImportBulge(const std::vector<std::uint32_t>& actors)
	{
		std::lock_guard lk(_mutex);
		_bulgeToClear.insert(_bulgeToClear.end(), actors.begin(), actors.end());
	}

	void Engine::Tick(double now, const Settings& s)
	{
		{
			std::lock_guard lk(_mutex);
			_clock = now;
		}
		// SLIF NG can slide between values by itself when its incremental inflation is on
		const bool smooth = s.useSlifRamp && _query->IsIncremental();

		// ---- 1) read the scene files of the queued orgasms (disk access: no lock held) ----
		std::vector<OrgasmInfo> queued;
		{
			std::lock_guard lk(_mutex);
			queued.swap(_pending);
		}
		struct Ready
		{
			OrgasmInfo                        info;
			std::vector<SceneData::CumTarget> targets;
			float                             amountScale{ 1.0f };  // PPA: a bigger partner inflates more
		};
		std::vector<Ready>                                       ready;
		std::vector<std::pair<std::uint32_t, std::string>>      early;  // why some orgasms are ignored (for the Debug page)
		for (auto& info : queued) {
			if (!s.enabled) {
				early.emplace_back(info.orgasmerID, "ignored: OInflation is switched off");
				continue;
			}
			if (!info.orgasmerHasPenis) {
				early.emplace_back(info.orgasmerID, "ignored: the one who came has no penis");
				continue;
			}
			if (info.threadID != kPlayerThread && !s.npcScenes) {
				early.emplace_back(info.orgasmerID, "ignored: a scene without the player (NPC scenes are off)");
				continue;
			}
			auto targets = SceneData::GetCumTargets(info.sceneID, info.orgasmerPos);
			if (targets.empty()) {
				early.emplace_back(info.orgasmerID, "ignored: no cum area found for the actions of scene '" + info.sceneID + "'");
				continue;
			}
			float scale = 1.0f;
			if (s.ppaSizeScales) {
				float length = 0.0f, girth = 0.0f;
				if (_query->PartnerPenis(info.orgasmerID, length, girth) && length > 0.0f) {
					scale = std::clamp(1.0f + s.ppaSizeStrength / 100.0f * (length / s.ppaRefLength - 1.0f), 0.25f, 3.0f);
				}
			}
			ready.push_back({ std::move(info), std::move(targets), scale });
		}

		// ---- 2) apply them, and decide what we need to ask the game ----
		std::vector<std::uint32_t> pollIds;
		std::vector<SyncRequest>   syncRequests;
		bool                       doBulge = false;
		{
			std::lock_guard lk(_mutex);
			_debugLog = s.debugLog;  // (before the first note, so the log gets all of them)
			for (auto& [id, text] : early) Note(now, id, std::move(text));
			for (auto& r : ready) ApplyOrgasm(r.info, r.targets, now, s, smooth, r.amountScale);

			_bulgeEnabled = s.bulgeEnabled;
			if (s.bulgeEnabled && s.bulgeSlot.Active() && now >= _nextBulge) {
				doBulge = true;
				_nextBulge = now + (_bulge.empty() ? kBulgeIdleSeconds : kBulgeSeconds);
			}

			if (now >= _nextPoll) {
				_nextPoll = now + kPollSeconds;
				for (auto& [id, st] : _actors) pollIds.push_back(id);
			}
			if (now >= _nextSync && _query->SlifAvailable()) {
				_nextSync = now + kSyncSeconds;
				for (auto& [id, st] : _actors) {
					if (now - st.lastPush < kSyncQuietSeconds) continue;
					SyncRequest req;
					req.actorID = id;
					const auto& slots = s.SlotsFor(st.male);
					for (std::size_t i = 0; i < slots.size(); ++i) {
						if (slots[i].Active()) req.slots.push_back({ (int)i, slots[i].Key(), slots[i].IsNode(), slots[i].negative });
					}
					if (!req.slots.empty()) syncRequests.push_back(std::move(req));
				}
			}
		}

		// ---- 3) ask the game (no lock held) ----
		std::vector<BulgeInput> bulgeInputs;
		if (doBulge) _query->BulgeInputs(bulgeInputs);

		std::unordered_map<std::uint32_t, bool> inScene;
		for (auto id : pollIds) inScene[id] = _query->IsInScene(id);

		std::vector<SyncResult> syncResults;
		for (auto& req : syncRequests) {
			SyncResult res;
			res.actorID = req.actorID;
			for (auto& slot : req.slots) {
				float      v = 0.0f;
				const auto row = _query->ReadMorph(req.actorID, slot.key, v);
				if (row == IGameQuery::Row::Present) res.rows.emplace_back(slot.idx, FromRow(slot.node, slot.negative, v));
				else if (row == IGameQuery::Row::Absent) res.missing.push_back(slot.idx);
				else res.unknown = true;
			}
			syncResults.push_back(std::move(res));
		}

		// ---- 4) update everything ----
		std::lock_guard lk(_mutex);

		// 4-pre) actors that came from a save game: was the slot list the same? (if not, their old sizes mean nothing)
		{
			std::vector<std::uint32_t> stale;
			for (auto& [id, st] : _actors) {
				if (!st.needsCheck) continue;
				const auto&         slots = s.SlotsFor(st.male);
				const std::uint32_t current = SlotsSignature(slots);
				if (st.sig != 0 && st.sig != current) {
					stale.push_back(id);
				} else {
					Fit(st, slots.size());  // old saves (no signature): keep the sizes by position
					st.sig = current;
					st.sent = st.values;    // SLIF NG restored the same values from its own save data
					st.needsCheck = false;
				}
			}
			for (auto id : stale) {
				_writer->RemoveActor(id);  // the old rows would stay in SLIF NG for ever: clear them
				_actors.erase(id);
			}
		}

		// 4a) inflation steps that are due
		std::map<std::uint32_t, double> touched;  // actor -> longest slide time wanted
		_steps.erase(std::remove_if(_steps.begin(), _steps.end(), [&](const Step& step) {
			if (now < step.due) return false;
			auto it = _actors.find(step.actorID);
			if (it != _actors.end()) {
				const auto& slots = s.SlotsFor(it->second.male);
				Fit(it->second, slots.size());
				for (std::size_t i = 0; i < slots.size() && i < step.delta.size(); ++i) {
					if (slots[i].Active()) it->second.values[i] = std::clamp(it->second.values[i] + step.delta[i], 0.0f, slots[i].maxSize / 100.0f);
				}
				touched[step.actorID] = std::max(touched[step.actorID], step.rampSeconds);
			}
			return true;
		}), _steps.end());
		for (auto& [id, ramp] : touched) {
			auto it = _actors.find(id);
			if (it == _actors.end()) continue;
			auto& st = it->second;
			PushValues(id, st, now, s, ramp);

			st.nextCry = now + kCryRefreshSeconds;
			if (st.dripPending) {  // one drop from both sides, because she just took an orgasm
				st.dripPending = false;
				if (s.lactisEnabled && s.lactisDrip && !st.male) _writer->Drip(id);
			}
			UpdateLactis(id, st, s, true);
			UpdateTears(id, st, now, s, true);
		}

		// 4b) what SLIF NG really holds (somebody may have reset or edited it from outside)
		for (auto& res : syncResults) {
			if (res.unknown) continue;
			auto it = _actors.find(res.actorID);
			if (it == _actors.end() || now - it->second.lastPush < kSyncQuietSeconds) continue;
			auto& st = it->second;
			Fit(st, s.SlotsFor(st.male).size());

			// we are sending zeros on purpose (last stretch of a smooth deflation): nothing to compare, the cleanup comes at the end
			if (std::all_of(st.values.begin(), st.values.end(), [](float v) { return v < kEpsilon; })) continue;

			const bool allZero = std::all_of(res.rows.begin(), res.rows.end(), [](const auto& r) { return r.second < kEpsilon; });
			if (res.rows.empty() || allZero) {
				// SLIF NG holds nothing of ours any more: forget this actor
				if (st.cried) _writer->StopCry(res.actorID);
				if (st.leaking) _writer->StopLeak(res.actorID);
				_steps.erase(std::remove_if(_steps.begin(), _steps.end(), [&](const Step& x) { return x.actorID == res.actorID; }), _steps.end());
				_actors.erase(it);
				continue;
			}
			for (auto& [idx, v] : res.rows) {
				if (std::fabs(st.values[idx] - v) > kSyncTolerance) {
					st.values[idx] = std::clamp(v, 0.0f, s.SlotsFor(st.male)[idx].maxSize / 100.0f);
					st.sent[idx] = st.values[idx];
				}
			}
			for (int idx : res.missing) {
				st.values[idx] = 0.0f;
				st.sent[idx] = 0.0f;
			}
		}

		// 4c) scene state and deflation
		std::vector<std::uint32_t> finished;
		for (auto& [id, st] : _actors) {
			auto       pit = inScene.find(id);
			const bool inNow = (pit != inScene.end()) ? pit->second : (st.phase == Phase::InScene);

			if (inNow) {
				st.phase = Phase::InScene;  // back in a scene: whatever was running stops, it starts over after the scene
				continue;
			}
			if (!s.autoCleanup) {
				st.phase = Phase::Idle;
				continue;
			}
			// the scene is over (or automatic deflation was just switched on): the timeline starts NOW
			if (st.phase == Phase::InScene || st.phase == Phase::Idle) {
				BeginDeflation(st, now, s, smooth);
				char buf[96];
				std::snprintf(buf, sizeof(buf), "scene over: back to normal in %.0f s%s", (double)s.cleanupMinutes * 60.0, st.phase == Phase::Deflate ? (st.smooth ? " (gliding)" : " (steps)") : " (all at once)");
				Note(now, id, buf);
			}

			if (st.phase == Phase::Hold) {
				if (now >= st.endTime) finished.push_back(id);
			} else if (st.phase == Phase::Deflate) {
				if (st.smooth) {
					// SLIF NG glides: every step is sent a little BEFORE its moment, so the body arrives exactly on time.
					// The glide is short (one second by default) so SLIF NG's ramp timer is idle most of the time.
					bool pushed = false;
					while (st.stepsDone < st.stepsTotal && now >= st.phaseStart + (st.stepsDone + 1) * st.spacing - st.glide) {
						++st.stepsDone;
						const float remaining = 1.0f - (float)st.stepsDone / (float)st.stepsTotal;
						for (std::size_t i = 0; i < st.values.size() && i < st.startValues.size(); ++i) st.values[i] = st.startValues[i] * remaining;
						pushed = true;
					}
					if (pushed) PushValues(id, st, now, s, st.glide);
					if (now >= st.endTime) finished.push_back(id);
				} else {
					bool changed = false;
					while (st.stepsDone < st.stepsTotal && now >= st.phaseStart + (st.stepsDone + 1) * st.spacing) {
						++st.stepsDone;
						changed = true;
					}
					if (!changed) continue;
					if (st.stepsDone >= st.stepsTotal) {
						finished.push_back(id);
						continue;
					}
					// linear: after k of N steps the body is at (1 - k/N) of the size it had when the scene ended
					const float remaining = 1.0f - (float)st.stepsDone / (float)st.stepsTotal;
					for (std::size_t i = 0; i < st.values.size() && i < st.startValues.size(); ++i) st.values[i] = st.startValues[i] * remaining;
					PushValues(id, st, now, s, 0.0);
				}
			}
		}
		// 4d) renew the tears of everybody who is still inflated
		for (auto& [id, st] : _actors) {
			if (now < st.nextCry) continue;
			st.nextCry = now + kCryRefreshSeconds;
			UpdateTears(id, st, now, s, false);
			UpdateLactis(id, st, s, false);
		}

		for (auto id : finished) {
			auto it = _actors.find(id);
			if (it != _actors.end() && it->second.cried) _writer->StopCry(id);  // back to normal: the tears dry up
			if (it != _actors.end() && it->second.leaking) _writer->StopLeak(id);  // ... and so does the milk
			Note(now, id, "back to normal: everything removed");
			if (s.ppaWash) _writer->Wash(id);                                    // ... and so does the cum on the skin (PPA)
			_writer->RemoveActor(id);
			_actors.erase(id);
		}

		// 4e) penetration bulge (PPA)
		if (!s.bulgeEnabled || !s.bulgeSlot.Active()) {
			for (auto& [id, bs] : _bulge) _writer->ClearBulge(id);
			_bulge.clear();
		} else if (doBulge) {
			ProcessBulge(bulgeInputs, now, s);
		}
		for (auto id : _bulgeToClear) _writer->ClearBulge(id);  // rows left in SLIF NG by a save game
		_bulgeToClear.clear();
	}

	void Engine::RemoveAll()
	{
		std::lock_guard lk(_mutex);
		for (auto& [id, st] : _actors) {
			if (st.cried) _writer->StopCry(id);
			if (st.leaking) _writer->StopLeak(id);
			_writer->RemoveActor(id);
		}
		_writer->RemoveActor(kPlayerID);  // "just in case", like the Papyrus version did
		Note(_clock, 0, "everything removed from SLIF NG (button, settings change or reset)");
		for (auto& [id, bs] : _bulge) _writer->ClearBulge(id);
		_bulge.clear();
		_actors.clear();
		_steps.clear();
		_pending.clear();
	}

	void Engine::RemoveActor(std::uint32_t actorID)
	{
		std::lock_guard lk(_mutex);
		if (auto it = _actors.find(actorID); it != _actors.end()) {
			if (it->second.cried) _writer->StopCry(actorID);
			if (it->second.leaking) _writer->StopLeak(actorID);
		}
		_writer->RemoveActor(actorID);
		_actors.erase(actorID);
		_steps.erase(std::remove_if(_steps.begin(), _steps.end(), [&](const Step& st) { return st.actorID == actorID; }), _steps.end());
	}

	std::vector<ActorStatus> Engine::GetStatus(double now) const
	{
		std::lock_guard          lk(_mutex);
		std::vector<ActorStatus> out;
		out.reserve(_actors.size());
		for (auto& [id, st] : _actors) {
			ActorStatus a;
			a.actorID = id;
			a.values = st.values;
			a.male = st.male;
			a.inScene = st.phase == Phase::InScene;
			a.deflating = st.phase == Phase::Deflate;
			if (st.phase == Phase::Hold || st.phase == Phase::Deflate) a.secondsLeft = (float)std::max(0.0, st.endTime - now);
			out.push_back(a);
		}
		return out;
	}

	std::vector<SavedActor> Engine::Export() const
	{
		std::lock_guard         lk(_mutex);
		std::vector<SavedActor> out;
		for (auto& [id, st] : _actors) out.push_back({ id, st.male, st.sig, st.values });
		return out;
	}

	void Engine::Import(const std::vector<SavedActor>& actors)
	{
		std::lock_guard lk(_mutex);
		for (auto& a : actors) {
			ActorState st;
			st.values = a.values;
			st.male = a.male;
			st.sig = a.sig;
			st.needsCheck = true;       // compared with the current slot list on the first Tick
			st.sent = a.values;         // SLIF NG restored the same values from its own save data
			st.phase = Phase::InScene;  // the first scene check after loading starts the waiting time if nobody is in a scene
			_actors[a.actorID] = st;
		}
	}

	void Engine::Clear()
	{
		std::lock_guard lk(_mutex);
		_bulge.clear();
		_bulgeToClear.clear();
		_actors.clear();
		_steps.clear();
		_pending.clear();
	}
}
