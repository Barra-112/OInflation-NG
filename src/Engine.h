#pragma once
// The "brain" of OInflation: decides who gets inflated, by how much, and how it deflates again.
// Pure standard C++ - talks to the game only through IBodyWriter and IGameQuery.
#include <cstdint>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "SceneData.h"
#include "Settings.h"

namespace OInf
{
	struct MorphWrite
	{
		std::string name;               // slider name (morph) or SLIF NG node key ("slif_belly", ...)
		bool        node{ false };      // true: body part (SLIF_Main.inflate), false: BodySlide slider (SLIF_Morph.morph)
		float       value{ 0.0f };
		float       increment{ -1.0f };  // SLIF NG: step per quarter second while it slides; -1 = SLIF's default
	};
	using MorphValues = std::vector<MorphWrite>;

	// Writes into the game (implemented with SLIF NG)
	struct IBodyWriter
	{
		virtual ~IBodyWriter() = default;
		virtual void SetMorphs(std::uint32_t actorID, const MorphValues& morphs) = 0;  // all sliders of one actor at once
		virtual void RemoveActor(std::uint32_t actorID) = 0;
		virtual void Cry(std::uint32_t actorID, float intensity, float seconds, bool mascara) = 0;  // tears (Lacrima), if installed
		virtual void StopCry(std::uint32_t actorID) = 0;
		virtual void Wash(std::uint32_t actorID) = 0;                               // PPA: wash the cum off the skin
		virtual void Leak(std::uint32_t actorID, float intensity, float seconds) = 0;  // Lactis: milk leak (women)
		virtual void StopLeak(std::uint32_t actorID) = 0;
		virtual void Drip(std::uint32_t actorID) = 0;                                  // Lactis: one drop from both sides
	};

	// Questions the engine asks the game
	struct IGameQuery
	{
		virtual ~IGameQuery() = default;
		virtual bool IsInScene(std::uint32_t actorID) = 0;  // is the actor in any OStim scene right now?
		virtual bool SlifAvailable() = 0;
		virtual bool IsIncremental() = 0;  // is SLIF NG's incremental (smooth) inflation switched on?
		// What SLIF NG currently stores for our row of this target ("morph:<slider>" or a node key like "slif_belly").
		enum class Row { Unknown, Absent, Present };  // Unknown = we could not ask (actor not loaded, ...)
		virtual Row ReadMorph(std::uint32_t actorID, const std::string& target, float& value) = 0;
	};

	struct OrgasmInfo
	{
		std::uint32_t              threadID{ 0 };
		std::string                sceneID;
		std::uint32_t              orgasmerID{ 0 };
		int                        orgasmerPos{ -1 };
		bool                       orgasmerHasPenis{ false };
		std::vector<std::uint32_t> actorIDs;       // form ID of every actor of the thread, indexed by position
		std::vector<bool>          actorIsFemale;  // same order; missing = treated as female
	};

	struct SavedActor
	{
		std::uint32_t                 actorID{ 0 };
		bool                          male{ false };
		std::uint32_t                 sig{ 0 };  // SlotsSignature of the list that was in use (0 = unknown, old save)
		std::vector<float>            values;
	};

	// Read-only picture of one inflated actor, for the on-screen widget
	struct ActorView
	{
		struct Part
		{
			std::string label;
			float       fill{ 0.0f };  // 0 .. 1
		};
		std::uint32_t     actorID{ 0 };
		std::uint32_t     order{ 0 };  // higher = inflated more recently
		float             fill{ 0.0f };
		bool              inScene{ false };
		double            secondsLeft{ -1.0 };  // -1 = no deflation running
		std::vector<Part> parts;
	};

	class Engine
	{
	public:
		Engine(IBodyWriter* writer, IGameQuery* query);

		void OnOrgasm(OrgasmInfo info);

		// main-thread engine tick (the timer thread only checks these scheduling hints)
		bool   HasWork() const;                          // false = nothing to do, Tick() can be skipped
		double SecondsUntilNextWork(double now) const;   // how long the worker may sleep before the next Tick() is useful
		void Tick(double nowSeconds, const Settings& settings);

		// widget
		std::vector<ActorView> Snapshot(double now, const Settings& settings) const;
		std::uint32_t          OrgasmPulse() const;  // grows with every ejaculation that inflates somebody

		// menu / save game
		void                     RemoveAll();
		void                     RemoveActor(std::uint32_t actorID);
		std::vector<SavedActor>  Export() const;
		void                     Import(const std::vector<SavedActor>& actors);
		void                     Clear();  // forget everything without touching the game

	private:
		// InScene: in an OStim scene, nothing shrinks.  Idle: out of the scene, automatic deflation is off.
		// Hold: out of the scene, waiting to remove everything at once.  Deflate: shrinking step by step.
		enum class Phase { InScene, Idle, Hold, Deflate };

		struct ActorState
		{
			std::vector<float>            values;         // one size per slot of the list that applies to this actor
			bool                          male{ false };  // which slot list applies to this actor
			std::uint32_t                 sig{ 0 };       // signature of that list when the actor was loaded from a save (0 = no check needed)
			bool                          needsCheck{ false };
			Phase                         phase{ Phase::InScene };
			double                        lastPush{ -1.0e9 };  // when we last wrote to SLIF NG
			double                        nextCry{ 0.0 };      // when the tears are renewed next
			bool                          cried{ false };      // we made her cry (so we may stop it)
			bool                          leaking{ false };    // we made her leak milk (so we may stop it)
			std::uint32_t                 order{ 0 };          // pulse number of the last ejaculation received
			bool                          dripPending{ false };  // an orgasm inflated her: one drop is due
			std::vector<float>            sent;                // last value sent per slot (-1 = never)
			// deflation timeline (valid in Hold / Deflate)
			double                        phaseStart{ 0.0 };
			double                        endTime{ 0.0 };      // the body is back to normal at this moment
			double                        spacing{ 0.0 };      // seconds between two shrink steps
			int                           stepsTotal{ 0 };
			int                           stepsDone{ 0 };
			bool                          smooth{ false };     // deflating through SLIF NG's own slide
			double                        glide{ 0.0 };        // seconds SLIF NG glides for every step (smooth mode)
			std::vector<float>            startValues;         // sizes when the deflation began
		};
		struct Step
		{
			double                        due{ 0.0 };
			std::uint32_t                 actorID{ 0 };
			std::vector<float>            delta;
			double                        rampSeconds{ 0.0 };  // > 0: let SLIF NG slide to the new value over this time
		};
		struct SyncRequest
		{
			std::uint32_t                    actorID{ 0 };
			struct Slot
			{
				int         idx;
				std::string key;  // target as SLIF NG spells it
				bool        node;
				bool        negative;
			};
			std::vector<Slot> slots;
		};
		struct SyncResult
		{
			std::uint32_t                  actorID{ 0 };
			std::vector<std::pair<int, float>> rows;   // slot index + SLIF value
			std::vector<int>               missing;    // slots SLIF has no row for
			bool                           unknown{ false };  // we could not ask: ignore this result
		};

		void  ApplyOrgasm(const OrgasmInfo& info, const std::vector<SceneData::CumTarget>& targets, double now, const Settings& s, bool smooth);
		float PickFraction(const Settings& s);
		static void Fit(ActorState& st, std::size_t slotCount);  // makes the per-slot lists of an actor exactly that long
		void  PushValues(std::uint32_t actorID, ActorState& st, double now, const Settings& s, double rampSeconds);
		void  UpdateLactis(std::uint32_t actorID, ActorState& st, const Settings& s, bool afterOrgasm);
		float FillOf(const ActorState& st, const Settings& s) const;
		void  UpdateTears(std::uint32_t actorID, ActorState& st, double now, const Settings& s, bool afterOrgasm);
		void  BeginDeflation(ActorState& st, double now, const Settings& s, bool smooth);

		IBodyWriter*                        _writer;
		IGameQuery*                         _query;
		mutable std::mutex                  _mutex;
		std::map<std::uint32_t, ActorState> _actors;
		std::vector<OrgasmInfo>             _pending;
		std::vector<Step>                   _steps;
		std::uint32_t                       _pulse{ 0 };
		double                              _nextPoll{ 0.0 };
		double                              _nextSync{ 0.0 };

		std::mt19937                        _rng;
	};
}
