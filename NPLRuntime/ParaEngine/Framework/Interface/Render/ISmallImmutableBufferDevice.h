#pragma once
#include <cstdint>

namespace ParaEngine
{
	class IRHIBuffer;

	// Render-thread fast path for small, fixed geometry. A null result requests normal allocation.
	class ISmallImmutableBufferDevice
	{
	public:
		virtual ~ISmallImmutableBufferDevice() = default;
		virtual IRHIBuffer* TryCreateImmutableBuffer(uint32_t bytes, bool index, const void* data) = 0;
	};
}
