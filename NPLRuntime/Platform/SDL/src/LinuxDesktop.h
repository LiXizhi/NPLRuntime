#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <istream>
#include <string>
#include <vector>

namespace ParaEngine
{
	// SDL can report WINDOWEVENT_CLOSE and QUIT in the same poll. A script
	// that vetoes native closing confirms via ExitApp or just keeps running.
	template<class Notify>
	bool LinuxCloseRequested(bool allowed, bool& notified, Notify notify)
	{
		if (notified)
			return false;
		if (allowed)
			return true;
		notified = true;
		notify();
		return false;
	}

	// Match the engine's key="value" grammar after POSIX argv splitting.
	inline std::string LinuxDesktopArgument(std::string token)
	{
		const auto scheme = token.find("://");
		if (scheme == std::string::npos && (token.find('=') == std::string::npos || token.find('/') < token.find('=')) &&
			token.size() >= 4 &&
			token.compare(token.size() - 4, 4, ".p3d") == 0)
			token.insert(0, "world=");
		if (token.find('"') == std::string::npos && (token.find_first_of(" \t") != std::string::npos ||
			((token.compare(0, 6, "world=") == 0 || scheme != std::string::npos) &&
				token.find_first_of(",;") != std::string::npos)))
		{
			const auto pos = token.find('=');
			token.insert(pos < scheme ? pos + 1 : 0, 1, '"');
			token.push_back('"');
		}
		return token;
	}

	// One EOF-delimited command per connection, as in the desktop launcher.
	// A peer that stays open cannot occupy the render thread or append forever.
	struct LinuxCommandReader
	{
		static constexpr std::size_t MaxBytes = 16 * 1024;
		static constexpr int MaxReads = 4;
		enum class Status { Pending, Complete, Rejected };
		int fd = -1;
		std::int64_t acceptedMs = 0;
		std::string command;

		template<class Read>
		Status Poll(std::int64_t nowMs, Read read)
		{
			char buffer[1024];
			for (int i = 0; i < MaxReads; ++i)
			{
				const auto bytes = read(buffer, sizeof(buffer));
				// Only expire a peer that still needs to send data. A long frame
				// must not discard bytes or EOF already waiting in the kernel.
				if (bytes == -1)
					return nowMs - acceptedMs >= 2000 ? Status::Rejected : Status::Pending;
				if (bytes == 0)
					return command.empty() ? Status::Rejected : Status::Complete;
				if (bytes < 0 || std::size_t(bytes) > sizeof(buffer) || std::size_t(bytes) > MaxBytes - command.size() ||
					std::memchr(buffer, 0, std::size_t(bytes)))
					return Status::Rejected;
				command.append(buffer, std::size_t(bytes));
			}
			return Status::Pending;
		}
	};

	// The desktop theme ships uncompressed, bottom-up BGR(A) TGA cursors.
	// SDL color cursors use top-down RGBA with a top-left hotspot.
	inline bool DecodeCursorTga(const unsigned char* data, size_t size,
		std::vector<unsigned char>& rgba, int& width, int& height)
	{
		if (!data || size < 18 || data[1] || data[2] != 2 ||
			(data[16] != 24 && data[16] != 32) || (data[17] & 0xc0))
			return false;
		const int w = data[12] | (data[13] << 8);
		const int h = data[14] | (data[15] << 8);
		const int stride = data[16] / 8;
		const size_t start = 18 + data[0];
		if (w < 1 || h < 1 || w > 256 || h > 256 || start + w * h * stride > size)
			return false;
		width = w;
		height = h;
		rgba.resize(w * h * 4);
		for (int y = 0; y < h; ++y)
		{
			const int row = (data[17] & 32) ? y : h - y - 1;
			for (int x = 0; x < w; ++x)
			{
				const int col = (data[17] & 16) ? w - x - 1 : x;
				const auto* pixel = data + start + (row * w + col) * stride;
				auto* out = rgba.data() + (y * w + x) * 4;
				out[0] = pixel[2];
				out[1] = pixel[1];
				out[2] = pixel[0];
				out[3] = stride == 4 ? pixel[3] : 255;
			}
		}
		return true;
	}

	// Read only the machine-readable ID. Never execute os-release as a script.
	inline std::string ReadDistributionID(std::istream& input)
	{
		std::string line;
		while (std::getline(input, line))
		{
			if (line.compare(0, 3, "ID=") != 0)
				continue;
			const auto start = line.find_first_not_of(" \t\"'", 3);
			if (start == std::string::npos)
				return {};
			return line.substr(start, line.find_first_of(" \t\r\"'", start) - start);
		}
		return {};
	}

	// Do not mutate the foreground timer or speed up clients with a lower cap.
	inline double LinuxFrameInterval(double foreground, bool focused, bool hidden)
	{
		const double minimum = hidden ? 1.0 / 5.0 : (focused ? 0.0 : 1.0 / 15.0);
		return foreground < minimum ? minimum : foreground;
	}

	// Keep fractional milliseconds and timer wakeup error across short frames.
	// Reset after a stall or cap change so we never chase a long backlog.
	class LinuxFramePacer
	{
	public:
		int DelayMs(double startMs, double endMs, double intervalMs, bool unlimited = false, bool rendered = true)
		{
			if (unlimited || intervalMs <= 0)
			{
				m_interval = 0;
				return unlimited ? 0 : 1;
			}
			if (m_interval != intervalMs || startMs - m_deadline > intervalMs * 0.5)
				m_deadline = startMs;
			m_interval = intervalMs;
			m_deadline += intervalMs;
			const double remainingMs = m_deadline - endMs;
			// A completed over-budget frame needs no extra sleep. Keep the
			// minimum timer delay when rendering is disabled or skipped.
			if (rendered && intervalMs >= 1 && endMs - startMs >= intervalMs && remainingMs <= 0)
				return 0;
			return remainingMs > 1 ? static_cast<int>(remainingMs) : 1;
		}

	private:
		double m_deadline = 0, m_interval = 0;
	};

	// Schedule the swap itself. Sleeping after a fast frame makes the next
	// interval include both that sleep and the next (possibly slow) render.
	class LinuxSwapPacer
	{
	public:
		static LinuxSwapPacer& Current()
		{
			static thread_local LinuxSwapPacer clock;
			return clock;
		}

		void Begin(double intervalMs, bool foreground, bool unlimited)
		{
			swapped = false;
			interval = foreground && !unlimited && intervalMs >= 33 && intervalMs <= 34 ? intervalMs : 0;
			if (!interval)
			{
				next = guard = 0;
				late = 0;
			}
		}

		double BeforeSwap(double readyMs)
		{
			if (!interval || swapped) return 0;
			swapped = true;
			if (!next || readyMs - next > interval)
				next = readyMs;
			const double wait = next - readyMs;
			next += interval;
			return wait > 0 ? wait : 0;
		}

		bool Enabled() const { return interval > 0; }
		bool Swapped() const { return swapped; }

		// Some virtual timers repeatedly wake a full tick late. Only reserve
		// a short yield phase after multiple late sleeps, and periodically
		// return to an ordinary sleep when the timer recovers.
		double YieldBudgetMs() const { return guard; }
		void ObserveSleep(double overshootMs)
		{
			if (overshootMs > 4)
			{
				if (++late >= 2)
				{
					guard = std::min(8.0, std::max(guard, overshootMs));
					late = 2;
				}
			}
			else
			{
				if (late) --late;
				guard = std::max(0.0, guard - 0.5);
			}
		}
		void SkippedSleep() { guard = std::max(0.0, guard - 0.125); }

	private:
		double next = 0, interval = 0, guard = 0;
		int late = 0;
		bool swapped = false;
	};

	// Measure wall time between completed frames, including presentation and pacing.
	class LinuxFrameStats
	{
	public:
		static constexpr int Window = 120;
		struct Report
		{
			double fps, medianMs, p95Ms, draws, triangles;
			int over40Ms;
		};

		void Reset()
		{
			m_previous = -1;
			m_count = 0;
			m_elapsed = m_draws = m_triangles = 0;
		}

		bool Record(double nowMs, int draws, int triangles, Report& report)
		{
			const double previous = m_previous;
			m_previous = nowMs;
			if (previous < 0)
				return false;
			const double interval = nowMs - previous;
			m_intervals[m_count++] = interval;
			m_elapsed += interval;
			m_draws += draws;
			m_triangles += triangles;
			if (m_count < Window)
				return false;
			std::sort(m_intervals.begin(), m_intervals.end());
			report = {m_elapsed > 0 ? 1000.0 * Window / m_elapsed : 0,
				(m_intervals[Window / 2 - 1] + m_intervals[Window / 2]) / 2,
				m_intervals[Window * 95 / 100 - 1], m_draws / Window, m_triangles / Window,
				static_cast<int>(m_intervals.end() - std::upper_bound(m_intervals.begin(), m_intervals.end(), 40.0))};
			Reset();
			m_previous = nowMs;
			return true;
		}

	private:
		std::array<double, Window> m_intervals;
		int m_count = 0;
		double m_previous = -1, m_elapsed = 0, m_draws = 0, m_triangles = 0;
	};
}
