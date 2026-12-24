#pragma once
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace ParaEngine
{
namespace DeviceWork
{
	using Time = std::int64_t;

	inline Time NowUs()
	{
		return std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	inline bool TraceEnabled()
	{
		static const bool enabled = [] {
			const char* value = std::getenv("PE_ASYNC_LOADER_TRACE");
			return value && value[0] == '1' && !value[1];
		}();
		return enabled;
	}

	inline int ParseBudgetMs(const char* value)
	{
		if (value && value[0] && !value[1])
		{
			switch (value[0])
			{
			case '0': case '2': case '4': case '8': return value[0] - '0';
			}
		}
		// Explicit zero and invalid overrides retain the count-only policy.
		return 0;
	}

	inline int FrameBudgetMs()
	{
		static const int ms = ParseBudgetMs(std::getenv("PE_ASYNC_DEVICE_BUDGET_MS"));
		return ms;
	}

	// In the default x64 client, bound bursts of already decoded textures.
	// An explicit frame budget (including zero) always takes precedence.
	inline bool GuardPreparedUploads(const char* overrideValue, bool preparing)
	{
		return preparing && !overrideValue;
	}

	constexpr int PreparedBudgetMs = 2;

	struct Sample
	{
		int count = 0;
		int effectiveBudgetMs = 0;
		Time headWaitUs = 0;
		Time elapsedUs = 0;
		Time slowestUs = 0;
		bool hitBudget = false;
	};

	// A single upload is indivisible. Check between jobs, before popping
	// another item, so even an over-budget upload makes FIFO progress.
	template<class Pointer, class Queue, class Process, class Clock>
	Sample Drain(Queue& queue, int limit, int budgetMs, bool trace, Process process, Clock now,
		bool (*isPrepared)(const Pointer&) = nullptr)
	{
		Sample sample;
		Pointer request;
		sample.effectiveBudgetMs = budgetMs;
		Time start = 0;
		while (sample.count < limit && queue.try_pop(request))
		{
			// Start timing at the first pop. The processor is destroyed by
			// process(), so classify it while the request is still owned here.
			if (!sample.count && (trace || budgetMs > 0 || isPrepared))
				start = now();
			if (!sample.effectiveBudgetMs && isPrepared && isPrepared(request))
				sample.effectiveBudgetMs = PreparedBudgetMs;
			const Time before = trace ? now() : 0;
			if (trace && sample.count == 0)
				sample.headWaitUs = before - request->m_deviceQueuedUs;
			process(request);
			++sample.count;
			if (trace || sample.effectiveBudgetMs > 0)
			{
				const Time end = now();
				sample.elapsedUs = end - start;
				if (trace && end - before > sample.slowestUs)
					sample.slowestUs = end - before;
				if (sample.effectiveBudgetMs > 0 && sample.elapsedUs >= Time(sample.effectiveBudgetMs) * 1000)
				{
					sample.hitBudget = true;
					break;
				}
			}
		}
		return sample;
	}
}
}
