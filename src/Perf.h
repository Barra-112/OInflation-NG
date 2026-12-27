#pragma once
// A tiny meter for what THIS plugin costs, shown in the menu (Status page), so slowdowns can be traced to their real cause.
// Counting is a few atomic additions: it costs nothing you could measure.
#include <atomic>
#include <chrono>
#include <cstdint>

namespace OInf::Perf
{
	inline std::int64_t NowNs()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	struct Counter
	{
		std::atomic<std::uint64_t> calls{ 0 };
		std::atomic<std::uint64_t> nanos{ 0 };
		std::atomic<std::uint64_t> maxNanos{ 0 };

		void Add(std::uint64_t ns)
		{
			calls.fetch_add(1, std::memory_order_relaxed);
			nanos.fetch_add(ns, std::memory_order_relaxed);
			auto m = maxNanos.load(std::memory_order_relaxed);
			while (ns > m && !maxNanos.compare_exchange_weak(m, ns, std::memory_order_relaxed)) {}
		}
		void Reset()
		{
			calls = 0;
			nanos = 0;
			maxNanos = 0;
		}
	};

	// main thread (this is what can cost frames per second)
	inline Counter ppaCallback;  // PPA reporting a scene, once per frame per receiver
	inline Counter slifWrites;   // values handed to SLIF NG
	inline Counter tearCalls;    // calls to Lacrima
	inline Counter lactisCalls;  // calls to Lactis (milk)
	// our own worker thread
	inline Counter worker;       // scene events + one engine update

	inline std::atomic<std::int64_t> sinceNs{ 0 };

	inline void ResetAll()
	{
		ppaCallback.Reset();
		slifWrites.Reset();
		tearCalls.Reset();
		lactisCalls.Reset();
		worker.Reset();
		sinceNs = NowNs();
	}

	inline double SecondsSinceReset()
	{
		const auto s = sinceNs.load();
		return s == 0 ? 0.0 : (double)(NowNs() - s) / 1.0e9;
	}

	struct Scope
	{
		Counter&     counter;
		std::int64_t start;
		explicit Scope(Counter& c) : counter(c), start(NowNs()) {}
		~Scope() { counter.Add((std::uint64_t)(NowNs() - start)); }
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;
	};
}
