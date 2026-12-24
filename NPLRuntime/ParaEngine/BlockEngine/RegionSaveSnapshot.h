#pragma once
#include <stdint.h>
#include <string>

namespace ParaEngine
{
	// Once captured, the worker owns only values and serialized bytes.
	// No region, block or scene pointers may cross the thread boundary.
	struct RegionSaveSnapshot
	{
		std::string filename;
		std::string bytes;
		bool extended = false;
		uint64_t generation = 0;
		// Changes on clear/replacement, unlike ordinary edits to the same region.
		uint64_t source = 0;

		// Compression and exclusive creation only. Publication belongs to
		// the main thread and its existing world save transaction.
		bool Write(const std::string& physicalTempPath) const;
	};
}
