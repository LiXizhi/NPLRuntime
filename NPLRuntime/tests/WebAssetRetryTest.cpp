// Run with em++ WebAssetRetryTest.cpp -o retry-test.js && node retry-test.js.
#include "../ParaEngine/IO/WebAssetRetry.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <initializer_list>

int main()
{
	using ParaEngine::WebAssetRetryDelayMs;
	// Status 0 covers browser connection failures, reported as curl=7 http=0.
	for (long status : {0, 408, 429, 500, 502, 503, 504})
	{
		assert(WebAssetRetryDelayMs(status, 0, 0.f) == 300);
		assert(WebAssetRetryDelayMs(status, 0, 1.f) == 550);
		assert(WebAssetRetryDelayMs(status, 1, 0.f) == 1200);
		assert(WebAssetRetryDelayMs(status, 1, 1.f) == 1700);
		assert(WebAssetRetryDelayMs(status, 2, 0.5f) == 0);
		assert(WebAssetRetryDelayMs(status, 3, 0.5f) == 0);
	}
	for (long status : {200, 206, 301, 400, 401, 403, 404, 410, 501})
	{
		assert(WebAssetRetryDelayMs(status, 0, 0.5f) == 0);
		assert(WebAssetRetryDelayMs(status, 1, 0.5f) == 0);
	}
}
