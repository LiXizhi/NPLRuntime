#include "Core/ServiceTiming.h"
#include <cmath>
#include <initializer_list>
#include <cstdio>
#include <cstdlib>

using namespace ParaEngine::ServiceTiming;
static void check(bool condition)
{
	if (!condition) std::abort();
}

int main()
{
	AcceptBackoff backoff;
	for (unsigned expected : {10u, 20u, 40u, 80u, 160u, 320u, 640u, 1000u, 1000u})
		check(backoff.RetryMs(true, false) == expected);
	check(!backoff.RetryMs(false, false));
	check(!backoff.RetryMs(true, true));
	backoff.Reset();
	check(backoff.RetryMs(true, false) == 10);
	auto start = Clock::now();
	auto late = start + std::chrono::hours(24 * 365);
	auto delta = Elapsed(start, late + std::chrono::milliseconds(100)) - Elapsed(start, late);
	check(std::fabs(delta - 0.1) < 1e-7);
	check(Elapsed(start, start + std::chrono::milliseconds(780)) == 0.780);
	std::puts("PASS accept backoff, stop, recovery, elapsed time after one year and delayed tick");
}
