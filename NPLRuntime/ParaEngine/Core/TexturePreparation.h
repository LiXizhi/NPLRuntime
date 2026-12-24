#pragma once
#include <atomic>
#include <mutex>
#ifndef EMSCRIPTEN_SINGLE_THREAD
#include <condition_variable>
#include <chrono>
#include <thread>
#endif
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>

namespace ParaEngine
{
namespace TexturePreparation
{
	// Leave room for rendering and I/O on small Windows clients.
	constexpr bool DefaultEnabled(unsigned logicalProcessors)
	{
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
		return logicalProcessors >= 4;
#else
		return false;
#endif
	}

	inline bool Enabled()
	{
#if defined(EMSCRIPTEN_SINGLE_THREAD) || defined(USE_NULL_RENDERER) || defined(PARAENGINE_MOBILE) || CC_USE_WIC
		return false;
#else
		static const bool enabled = [] {
			const char* value = std::getenv("PE_ASYNC_TEXTURE_PREPARE");
			if (value && *value)
				return value[0] == '1' && !value[1];
			return DefaultEnabled(std::thread::hardware_concurrency());
		}();
		return enabled;
#endif
	}

	// Reserve before decoding, including a lossless copy for device/format
	// fallback (RGBA8) and a possible DXT5 copy. Skip small GUI images.
	constexpr std::size_t MaxBytes = 64u * 1024 * 1024;
	// On 32-bit Windows, allow two 2048x2048 RGBA + BC3 jobs. A larger
	// image within the existing single-image limit can run alone. Keep
	// the same PNG classifier for the synchronous upload budget.
#if defined(_WIN32) && !defined(_WIN64)
	constexpr std::size_t ConcurrentBytes = 40u * 1024 * 1024;
#else
	constexpr std::size_t ConcurrentBytes = MaxBytes;
#endif
	constexpr std::size_t MinPixels = 512u * 512;
	constexpr unsigned MaxWorkers = 2;

	inline std::size_t PngReservation(const unsigned char* data, std::size_t size)
	{
		static const unsigned char header[] = {
			137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'
		};
		if (!data || size < 33 || std::memcmp(data, header, sizeof(header)))
			return 0;
		auto dimension = [](const unsigned char* p) {
			return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
				(std::uint32_t(p[2]) << 8) | p[3];
		};
		const auto w = dimension(data + 16), h = dimension(data + 20);
		if (!w || !h || w > 8192 || h > 8192)
			return 0;
		const std::size_t pixels = std::size_t(w) * h;
		return pixels >= MinPixels && pixels <= MaxBytes / 5 ? pixels * 5 : 0;
	}

	// Only the dedicated texture workers can wait for space. Caller-driven
	// work stays non-blocking, including explicit, synchronous asset loads.
	class Reservation
	{
	public:
		Reservation() = default;
		Reservation(const Reservation&) = delete;
		Reservation& operator=(const Reservation&) = delete;
		~Reservation() { EndProcessing(0); }

		bool Begin(std::size_t requested)
		{
			std::lock_guard<std::mutex> lock(Pool().mutex);
			return Reserve(requested);
		}

#ifndef EMSCRIPTEN_SINGLE_THREAD
		template<class Cancel>
		bool WaitForSpace(std::size_t requested, Cancel cancelled)
		{
			if (!requested || requested > MaxBytes || bytes)
				return false;
			auto& pool = Pool();
			std::unique_lock<std::mutex> lock(pool.mutex);
			while (!cancelled())
			{
				if (Reserve(requested))
					return true;
				// Generation changes and loader interruption do not need the
				// budget lock. Recheck both even if rendering has stopped.
				pool.changed.wait_for(lock, std::chrono::milliseconds(16));
			}
			return false;
		}
#endif

		void EndProcessing() { EndProcessing(bytes); }
		void EndProcessing(std::size_t retained)
		{
			if (!bytes || (!processing && retained >= bytes))
				return;
			auto& pool = Pool();
			{
				std::lock_guard<std::mutex> lock(pool.mutex);
				if (processing)
					--pool.active;
				processing = false;
				if (retained < bytes)
				{
					pool.pending -= bytes - retained;
					bytes = retained;
				}
			}
#ifndef EMSCRIPTEN_SINGLE_THREAD
			pool.changed.notify_all();
#endif
		}
		static std::size_t PendingBytes() { return Pool().pending.load(); }

	private:
		struct Budget
		{
			std::mutex mutex;
#ifndef EMSCRIPTEN_SINGLE_THREAD
			std::condition_variable changed;
#endif
			unsigned active = 0;
			std::atomic<std::size_t> pending{0};
		};
		static Budget& Pool()
		{
			static Budget budget;
			return budget;
		}
		bool Reserve(std::size_t requested)
		{
			auto& pool = Pool();
			const auto pending = pool.pending.load();
			const auto limit = pending ? ConcurrentBytes : MaxBytes;
			if (!requested || requested > limit || bytes ||
				pool.active >= MaxWorkers || pending > limit - requested)
				return false;
			++pool.active;
			pool.pending += requested;
			processing = true;
			bytes = requested;
			return true;
		}
		bool processing = false;
		std::size_t bytes = 0;
	};
}
}
