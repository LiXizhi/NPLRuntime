#pragma once
#include "FileSearchResult.h"

namespace ParaEngine
{
	// NPL numbers preserve byte counts exactly up to 2^53. A negative
	// value means an incomplete scan or an unavailable space query.
	double WorldSizeBytes(const std::string& directory);
	double WorldFreeBytes(const std::string& directory);

	// Saving requires a complete list, unlike paged UI and asset queries.
	// The flat form is for the physical .lastsave folder only.
	bool ListWorldFiles(CSearchResult& result, const std::string& directory,
		bool recursive, int maxFiles = 1000000);
}
