#pragma once

#include <chrono>
#include <cstdlib>

namespace ParaEngine
{
	// One render-thread batch. The per-buffer counters are nested in workUs.
	struct ChunkUploadTrace
	{
		using Clock = std::chrono::steady_clock;
		using Stamp = Clock::time_point;
		static long long Us(Stamp from, Stamp to)
		{
			return std::chrono::duration_cast<std::chrono::microseconds>(to - from).count();
		}
		static ChunkUploadTrace* Current()
		{
			static const bool enabled = [] {
				const char* value = std::getenv("PE_CHUNK_UPLOAD_TRACE");
				return value && value[0] == '1';
			}();
			if (!enabled) return nullptr;
			static thread_local ChunkUploadTrace trace;
			return &trace;
		}
		Stamp start, mark;
		long long lockUs = 0, pickUs = 0, workUs = 0, peakUs = 0;
		long long allocUs = 0, copyUs = 0;
		int buffers = 0, edits = 0, pending = 0;
		bool yielded = false;

		void Begin()
		{
			*this = ChunkUploadTrace{};
			start = mark = Clock::now();
		}
		long long Lap()
		{
			const auto now = Clock::now();
			const auto us = Us(mark, now);
			mark = now;
			return us;
		}
		void Finish(int count, int bytes)
		{
			const auto end = Clock::now();
			const auto total = Us(start, end);
			if (!count && !pending && total < 1000) return;
			OUTPUT_LOG("ChunkUpload endUs=%lld totalUs=%lld count=%d bytes=%d buffers=%d edits=%d pending=%d "
				"lockUs=%lld pickUs=%lld workUs=%lld peakUs=%lld allocUs=%lld copyUs=%lld yield=%d\n",
				Us(Stamp{}, end), total, count, bytes, buffers, edits, pending,
				lockUs, pickUs, workUs, peakUs, allocUs, copyUs, int(yielded));
		}
	};
}
