#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace ParaEngine
{
	namespace WindowsAdapterSelection
	{
		std::uint64_t DedicatedBytes(LUID luid, SIZE_T dxgiBytes);

		inline bool IsSoftware(unsigned vendor, unsigned device, bool softwareFlag)
		{
			return softwareFlag || (vendor == 0x1414 && device == 0x008c);
		}

		struct Candidate
		{
			unsigned index;
			std::uint64_t bytes;
			bool software;
		};

		// Preserve DXGI order on ties. The callback owns the full attempt,
		// including releasing a failed swap chain before trying the next card.
		template<class Try>
		bool TryHardware(std::vector<Candidate>& candidates, bool preferVRAM, Try attempt)
		{
			if (preferVRAM)
				std::stable_sort(candidates.begin(), candidates.end(),
					[](const Candidate& a, const Candidate& b) { return a.bytes > b.bytes; });
			for (const auto& item : candidates)
				if (!item.software && attempt(item.index))
					return true;
			return false;
		}
	}
}
