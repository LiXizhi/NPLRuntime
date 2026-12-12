#pragma once
#include <memory>

namespace ParaEngine
{
	// Optional, render-thread only. Each session gets a new result object so a
	// late readback cannot be attributed to another view or profiling run.
	struct GPUPassTimes
	{
		static constexpr unsigned PassCount = 3;
		float ms[PassCount] = { -1.f, -1.f, -1.f };
		int sample = 0;
	};

	class IGPUPassTimer
	{
	public:
		virtual ~IGPUPassTimer() = default;
		// Collect a completed result and start a new group if a slot is free.
		// Mark each consecutive pass once. Incomplete groups are discarded.
		virtual bool BeginPassTiming(const std::shared_ptr<GPUPassTimes>& result) = 0;
		virtual void MarkPassEnd() = 0;
	};
}
