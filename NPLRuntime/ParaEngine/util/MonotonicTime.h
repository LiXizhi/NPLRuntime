#pragma once
#include <chrono>
#include <cstdint>

namespace ParaEngine
{
	template<class Clock = std::chrono::steady_clock>
	inline std::int64_t MonotonicTimeUs()
	{
		static_assert(Clock::is_steady, "The application clock must be monotonic");
		static const auto origin = Clock::now();
		return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - origin).count();
	}
}
