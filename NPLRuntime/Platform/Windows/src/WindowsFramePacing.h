#pragma once

#include <windows.h>
#include <chrono>
#include <algorithm>
#include <memory>

namespace ParaEngine
{
namespace WindowsFramePacing
{
	using Clock = std::chrono::steady_clock;
	using Tick = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;

	enum class Path { Background, Unlimited, Yield, Deadline, Feedback };
	struct Plan
	{
		Path path;
		int delayMs;
	};

	inline Plan Choose(float interval, bool active, bool lowerInBackground, bool unlimited)
	{
		if (!active && lowerInBackground)
			return { Path::Background, 50 };
		if (unlimited)
			return { Path::Unlimited, 0 };
		if (interval <= 0.f)
			return { Path::Yield, 1 };
		// Keep polling for events at least every 100 ms during very low frame rates.
		return { interval <= 0.1f ? Path::Deadline : Path::Feedback, 0 };
	}

	inline Clock::time_point Deadline(Clock::time_point start, float interval)
	{
		return start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(interval));
	}

	// GUI release callbacks are queued after the NPL tick. Bring the next
	// dispatch forward once, then recover the actual advance over several
	// frames. Long draws consume the advance without any extra delay.
	class ClickPacing
	{
		Clock::duration advance{};
	public:
		Clock::time_point Adjust(Clock::time_point deadline, Clock::time_point now, bool pending) const
		{
			if (advance > Clock::duration::zero())
				return deadline + (std::min)(advance, Clock::duration(std::chrono::milliseconds(2)));
			return pending && deadline > now ? now : deadline;
		}

		void Record(Clock::time_point deadline, Clock::time_point wake)
		{
			advance = (std::max)(Clock::duration::zero(), advance + (deadline - wake));
		}
	};

	inline Tick Remaining(Clock::time_point deadline, Clock::time_point now)
	{
		// Preserve the ordinary one-millisecond yield even on an over-budget frame.
		const auto remaining = std::chrono::duration_cast<Tick>(deadline - now);
		return remaining > std::chrono::milliseconds(1) ? remaining : Tick(std::chrono::milliseconds(1));
	}

	struct ProcessPriority
	{
		static DWORD Get() { return ::GetPriorityClass(::GetCurrentProcess()); }
		static bool Set(DWORD value) { return ::SetPriorityClass(::GetCurrentProcess(), value) != FALSE; }
	};

	// Win32 WARP rasterizes on CPU workers. Raising just the main thread can
	// leave it blocked in Present, or move the stall to the next frame's wake.
	// Two slow frames in a second allow one five-second boost. A slow CPU
	// may never meet its frame budget, so give other applications at least
	// five seconds at normal priority before measuring another burst.
	template<class Priority = ProcessPriority>
	class WarpFramePriority
	{
		Clock::time_point previous{}, firstSlow{}, until{};
		bool raised = false;
		bool optedOut = false;

		void Restore()
		{
			if (!raised) return;
			const DWORD current = Priority::Get();
			if (!current) return;
			if (current != ABOVE_NORMAL_PRIORITY_CLASS || Priority::Set(NORMAL_PRIORITY_CLASS))
				raised = false;
		}
	public:
		~WarpFramePriority() { Restore(); }
		bool Raised() const { return raised; }

		void Reset()
		{
			Restore();
			previous = firstSlow = until = {};
			optedOut = false;
		}

		void Update(bool eligible, Clock::time_point now)
		{
			if (!eligible) { Reset(); return; }
			if (optedOut || now < until) return;
			if (raised)
			{
				Restore();
				if (!raised)
				{
					previous = firstSlow = {};
					until = now + std::chrono::seconds(5);
				}
				return;
			}
			const bool slow = previous != Clock::time_point{} && now - previous >= std::chrono::milliseconds(50);
			previous = now;
			if (slow)
			{
				if (firstSlow == Clock::time_point{} || now - firstSlow > std::chrono::seconds(1))
					firstSlow = now;
				else
				{
					firstSlow = {};
					raised = Priority::Get() == NORMAL_PRIORITY_CLASS && Priority::Set(ABOVE_NORMAL_PRIORITY_CLASS);
					optedOut = !raised;
					if (raised) until = now + std::chrono::seconds(5);
				}
			}
		}
	};

	enum class Mode { HighResolution, Normal, Feedback };
	enum class Wake { Timer, Stop, Disabled, ArmFailed, WaitFailed };
	struct Result
	{
		Wake wake;
		double requestedMs;
		DWORD error;
	};

	struct NativeTimer
	{
		static HANDLE Create(Mode mode)
		{
			return ::CreateWaitableTimerExW(nullptr, nullptr,
				mode == Mode::HighResolution ? CREATE_WAITABLE_TIMER_HIGH_RESOLUTION : 0,
				TIMER_MODIFY_STATE | SYNCHRONIZE);
		}
		static BOOL Arm(HANDLE timer, LARGE_INTEGER due)
		{
			return ::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
		}
		static DWORD Wait(HANDLE stop, HANDLE timer)
		{
			HANDLE events[] = { stop, timer };
			return ::WaitForMultipleObjects(2, events, FALSE, INFINITE);
		}
	};

	// Only the frame thread owns the timer. Exit can signal the separate stop
	// handle from another thread even if the timer has already been disabled.
	template<class Calls = NativeTimer>
	class Timer
	{
		using Handle = std::unique_ptr<void, decltype(&::CloseHandle)>;
		Handle stop{ ::CreateEventW(nullptr, TRUE, FALSE, nullptr), &::CloseHandle };
		Handle timer{ nullptr, &::CloseHandle };
	public:
		bool Open(Mode mode)
		{
			timer.reset(stop && mode != Mode::Feedback ? Calls::Create(mode) : nullptr);
			return timer != nullptr;
		}

		void Stop() const
		{
			if (stop)
				::SetEvent(stop.get());
		}

		Result WaitUntil(Clock::time_point deadline)
		{
			if (!timer)
				return { Wake::Disabled, 0, 0 };
			const auto remaining = Remaining(deadline, Clock::now());
			const double requestedMs = remaining.count() / 10000.0;
			LARGE_INTEGER due;
			due.QuadPart = -remaining.count();
			if (!Calls::Arm(timer.get(), due))
				return Disable(Wake::ArmFailed, requestedMs);
			const DWORD wake = Calls::Wait(stop.get(), timer.get());
			if (wake == WAIT_OBJECT_0)
				return { Wake::Stop, requestedMs, 0 };
			if (wake == WAIT_OBJECT_0 + 1)
				return { Wake::Timer, requestedMs, 0 };
			return Disable(Wake::WaitFailed, requestedMs);
		}

	private:
		Result Disable(Wake reason, double requestedMs)
		{
			const DWORD error = ::GetLastError();
			timer.reset();
			return { reason, requestedMs, error };
		}
	};
}
}
