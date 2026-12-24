#pragma once
#include <chrono>

namespace ParaEngine
{
	namespace ServiceTiming
	{
		using Clock = std::chrono::steady_clock;

		inline double Elapsed(Clock::time_point start, Clock::time_point now)
		{
			return std::chrono::duration<double>(now - start).count();
		}

		// A closed listener or cancellation is final. Only a successful accept
		// resets a run of transient errors such as descriptor exhaustion.
		class AcceptBackoff
		{
			unsigned delay = 10;
		public:
			void Reset() { delay = 10; }
			unsigned RetryMs(bool listening, bool cancelled)
			{
				if (!listening || cancelled)
					return 0;
				const unsigned retry = delay;
				delay = delay < 500 ? delay * 2 : 1000;
				return retry;
			}
		};
	}
}
