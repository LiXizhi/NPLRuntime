#pragma once

#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER) && !defined(EMSCRIPTEN_SINGLE_THREAD)
#include <string>

namespace ParaEngine
{
namespace WorldSavePreview
{
	// Start and poll on the world thread. The worker owns only the captured
	// pixels and a resolved path. Consume the result before another capture.
	bool Start(const std::string& filename, int width, int height);
	int Poll(bool wait); // 0 pending, 1 published or already present, -1 failed
}
}
#endif
