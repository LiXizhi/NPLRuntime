#include "Core/FramePacing.h"
#include <cstdio>
#include <initializer_list>

#ifdef _WIN32
#include "../Platform/Windows/src/WindowsFramePacing.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

static char windowsTraceLine[1024];
#define OUTPUT_LOG(...) std::snprintf(windowsTraceLine, sizeof(windowsTraceLine), __VA_ARGS__)
#include "Core/FrameStageTrace.h"
#undef OUTPUT_LOG

namespace
{
    using namespace ParaEngine::WindowsFramePacing;
    using namespace std::chrono;

    struct InjectFailure : NativeTimer
    {
        enum class Fault { Create, Arm, Wait };
        static Fault fault;
        static unsigned attempts;
        static HANDLE Create(Mode mode)
        {
            ++attempts;
            if (fault == Fault::Create)
                return nullptr;
            return NativeTimer::Create(mode);
        }
        static BOOL Arm(HANDLE timer, LARGE_INTEGER due)
        {
            if (fault != Fault::Arm)
                return NativeTimer::Arm(timer, due);
            ::SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        static DWORD Wait(HANDLE, HANDLE)
        {
            ::SetLastError(ERROR_INVALID_HANDLE);
            return WAIT_FAILED;
        }
    };
    InjectFailure::Fault InjectFailure::fault = InjectFailure::Fault::Create;
    unsigned InjectFailure::attempts = 0;

    struct TestPriority
    {
        static DWORD value;
        static bool fail;
        static DWORD Get() { return value; }
        static bool Set(DWORD priority)
        {
            if (fail) return false;
            value = priority;
            return true;
        }
    };
    DWORD TestPriority::value = NORMAL_PRIORITY_CLASS;
    bool TestPriority::fail = false;

    bool TestWarpPriority()
    {
        WarpFramePriority<TestPriority> policy;
        auto tick = [&](int ms, bool active = true) {
            policy.Update(active, Clock::time_point{} + seconds(1) + milliseconds(ms));
            return policy.Raised();
        };
        // A lone stall, stable 30 FPS or time spent out of focus do not arm it.
        if (tick(0) || tick(471) || tick(504) || tick(1600) || tick(1670, false) || tick(3000)) return false;
        if (tick(3060) || !tick(3120) || TestPriority::value != ABOVE_NORMAL_PRIORITY_CLASS) return false;
        for (int ms = 3140; ms < 8120; ms += 20)
            if (!tick(ms)) return false;
        if (tick(8120) || TestPriority::value != NORMAL_PRIORITY_CLASS) return false;
        // Even a computer permanently below 20 FPS must yield to classroom software.
        for (int ms = 8220; ms <= 13120; ms += 100)
            if (tick(ms)) return false;
        if (tick(13220) || !tick(13320)) return false;
        for (int ms = 13420; ms < 18320; ms += 100)
            if (!tick(ms)) return false;
        if (tick(18320) || TestPriority::value != NORMAL_PRIORITY_CLASS) return false;
        for (int ms = 18420; ms <= 23320; ms += 100)
            if (tick(ms)) return false;
        if (tick(23420) || !tick(23520) || tick(23530, false) || TestPriority::value != NORMAL_PRIORITY_CLASS) return false;

        TestPriority::value = BELOW_NORMAL_PRIORITY_CLASS;
        if (tick(9000) || tick(9060) || tick(9130) || TestPriority::value != BELOW_NORMAL_PRIORITY_CLASS) return false;
        policy.Reset();
        TestPriority::value = NORMAL_PRIORITY_CLASS;
        TestPriority::fail = true;
        if (tick(10000) || tick(10060) || tick(10120)) return false;
        policy.Reset();
        TestPriority::fail = false;
        if (tick(11000) || tick(11060) || !tick(11120)) return false;
        TestPriority::value = IDLE_PRIORITY_CLASS;
        policy.Reset();
        if (policy.Raised() || TestPriority::value != IDLE_PRIORITY_CLASS) return false;
        TestPriority::value = NORMAL_PRIORITY_CLASS;
        if (tick(12000) || tick(12060) || !tick(12120)) return false;
        TestPriority::fail = true;
        policy.Reset();
        if (!policy.Raised()) return false;
        TestPriority::fail = false;
        policy.Reset();
        return !policy.Raised() && TestPriority::value == NORMAL_PRIORITY_CLASS;
    }

    bool TestClickPacing()
    {
        ClickPacing pacing;
        const auto start = Clock::time_point{};
        const auto deadline = start + milliseconds(16);
        const auto now = start + milliseconds(4);
        if (pacing.Adjust(deadline, now, false) != deadline ||
            Remaining(pacing.Adjust(deadline, now, true), now) != milliseconds(1))
            return false;
        // A stream of releases cannot bypass the configured rate. Recover
        // eleven ms without imposing one long wait after the click.
        pacing.Record(deadline, now + milliseconds(1));
        for (int extra : {2, 2, 2, 2, 2, 1})
        {
            const auto due = pacing.Adjust(deadline, now, true);
            if (due != deadline + milliseconds(extra))
                return false;
            pacing.Record(deadline, due);
        }
        if (pacing.Adjust(deadline, now, true) != now)
            return false;
        pacing.Record(deadline, now + milliseconds(1));
        pacing.Record(deadline, deadline + milliseconds(20));
        return pacing.Adjust(deadline, now, false) == deadline &&
            pacing.Adjust(deadline, now, true) == now &&
            pacing.Adjust(deadline, deadline + milliseconds(1), true) == deadline;
    }

    bool TestWindowsTimers()
    {
        const auto start = Clock::time_point{};
        for (int fps : {30, 60})
        {
            const float interval = 1.f / fps;
            for (int ms : {12, 16, 18, 20, 30})
            {
                const auto delay = Remaining(Deadline(start, interval), start + milliseconds(ms));
                const auto budget = duration_cast<Tick>(duration<double>(interval));
                const auto expected = (std::max)(Tick(milliseconds(1)), budget - Tick(milliseconds(ms)));
                if (delay != expected)
                    return false;
            }
        }
        struct Case { float interval; bool active, lower, unlimited; Path path; int delay; };
        const Case cases[] = {
            {1.f / 60, true,  true,  false, Path::Deadline, 0},
            {1.f / 60, false, true,  true,  Path::Background, 50},
            {1.f / 60, false, true,  false, Path::Background, 50},
            {1.f / 60, true,  true,  false, Path::Deadline, 0},
            {1.f / 60, false, false, false, Path::Deadline, 0},
            {0,        true,  true,  true,  Path::Unlimited, 0},
            {0,        true,  true,  false, Path::Yield, 1},
            {-0.1f,    true,  true,  false, Path::Yield, 1},
            {0.1f,     true,  true,  false, Path::Deadline, 0},
            {0.101f,   true,  true,  false, Path::Feedback, 0},
        };
        for (const auto& c : cases)
        {
            const auto plan = Choose(c.interval, c.active, c.lower, c.unlimited);
            if (plan.path != c.path || plan.delayMs != c.delay)
                return false;
        }

        using Fault = InjectFailure::Fault;
        for (auto fault : {Fault::Create, Fault::Arm, Fault::Wait})
        {
            Timer<InjectFailure> timer;
            InjectFailure::fault = fault;
            InjectFailure::attempts = 0;
            if (timer.Open(Mode::Feedback) || InjectFailure::attempts != 0 ||
                timer.Open(Mode::Normal) != (fault != Fault::Create))
                return false;
            const auto result = timer.WaitUntil(Clock::now());
            if ((fault == Fault::Create && result.wake != Wake::Disabled) ||
                (fault == Fault::Arm && (result.wake != Wake::ArmFailed || result.error != ERROR_INVALID_PARAMETER)) ||
                (fault == Fault::Wait && (result.wake != Wake::WaitFailed || result.error != ERROR_INVALID_HANDLE)) ||
                timer.WaitUntil(Clock::now()).wake != Wake::Disabled || InjectFailure::attempts != 1)
                return false;
        }
        // Exercise both live kernel paths. Older Windows versions can lack high-resolution timers.
        for (const auto mode : {Mode::Normal, Mode::HighResolution})
        {
            Timer<> timer;
            if (!timer.Open(mode))
            {
                if (mode == Mode::Normal)
                    return false;
                std::puts("High-resolution timer unavailable, verified ordinary timer and failure paths.");
                continue;
            }
            const auto overrun = timer.WaitUntil(Clock::now() - milliseconds(30));
            if (overrun.wake != Wake::Timer || overrun.requestedMs != 1.0)
                return false;
            std::thread shutdown([&timer] { ::Sleep(2); timer.Stop(); });
            const auto stopped = timer.WaitUntil(Clock::now() + seconds(2));
            shutdown.join();
            if (stopped.wake != Wake::Stop || timer.WaitUntil(Clock::now()).wake != Wake::Stop)
                return false;
        }
        return true;
    }

    bool TestWindowsTrace()
    {
        // Two dispatches between presents, with enough boundaries to overflow the slow-stage buffer.
        ::SetEnvironmentVariableA("PE_D3D12_FRAME_TRACE", nullptr);
        ::SetEnvironmentVariableA("PE_WINDOWS_FRAME_TRACE", "1");
        using Trace = ParaEngine::FrameStageTrace;
        Trace::Mark("postUI");
        Trace::Presented();
        if (*windowsTraceLine)
            return false;
        Trace::AwaitDispatch(3, "feedback");
        Trace::Mark("dispatch");
        for (int i = 0; i < 40; ++i)
            Trace::Mark("work");
        Trace::Mark("afterPresent");
        Trace::Mark("timer", 1.0);
        Trace::Mark("dispatch");
        Trace::Mark("scene3D");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        Trace::Mark("gui");
        Trace::Mark("postUI");
        Trace::Presented();
        if (!std::strstr(windowsTraceLine, "WindowsFrame ") ||
            !std::strstr(windowsTraceLine, "policy=deadline waits=2 requestedMs=4.000") ||
            !std::strstr(windowsTraceLine, "wakeErrorMs=") ||
            !std::strstr(windowsTraceLine, "sceneMs=") || !std::strstr(windowsTraceLine, "guiMs=") ||
            std::strstr(windowsTraceLine, "guiMs=0.000"))
            return false;
        Trace::AwaitDispatch(50, "background");
        Trace::Mark("dispatch");
        Trace::Mark("postUI");
        Trace::Presented();
        return std::strstr(windowsTraceLine, "policy=background waits=1 requestedMs=50.000") != nullptr &&
            std::strstr(windowsTraceLine, "sceneMs=0.000 guiMs=0.000") != nullptr;
    }

    double Percentile(std::vector<double> values, size_t percent)
    {
        std::sort(values.begin(), values.end());
        return values[(values.size() * percent + 99) / 100 - 1];
    }

    int Benchmark(Mode mode)
    {
        Timer<> timer;
        if (!timer.Open(mode))
        {
            std::fprintf(stderr, "Requested timer unavailable. No substitution was made.\n");
            return 1;
        }
        constexpr int warmup = 3, samples = 50;
        std::printf("Windows %u-bit timer=%s warmup=%d samples=%d longFrame=1.5xTarget\n",
            unsigned(sizeof(void*) * 8), mode == Mode::Normal ? "normal" : "high-resolution", warmup, samples);
        for (int fps : {30, 60})
        {
            for (int work : {12, 16, 18, 20, 30})
            {
                std::vector<double> frameTimes, errors;
                int longFrames = 0;
                double total = 0, workTotal = 0, waitTotal = 0, requested = 0;
                for (int i = -warmup; i < samples; ++i)
                {
                    const auto start = Clock::now();
                    const auto workEnd = start + milliseconds(work);
                    // Only the benchmark spins. The client uses a kernel wait and never polls the deadline.
                    while (Clock::now() < workEnd)
                        YieldProcessor();
                    const auto before = Clock::now();
                    const auto result = timer.WaitUntil(Deadline(start, 1.f / fps));
                    const auto end = Clock::now();
                    if (result.wake != Wake::Timer)
                        return 1;
                    if (i < 0)
                        continue;
                    const double frameMs = duration<double, std::milli>(end - start).count();
                    const double waitMs = duration<double, std::milli>(end - before).count();
                    total += frameMs;
                    workTotal += frameMs - waitMs;
                    waitTotal += waitMs;
                    requested += result.requestedMs;
                    longFrames += frameMs > 1500.0 / fps;
                    frameTimes.push_back(frameMs);
                    errors.push_back(waitMs - result.requestedMs);
                }
                std::printf("target=%d work=%d workMs=%.3f requestedMs=%.3f waitMs=%.3f fps=%.2f "
                            "p95Ms=%.3f p99Ms=%.3f wakeErrorP95Ms=%.3f longFrames=%d/%d\n",
                    fps, work, workTotal / samples, requested / samples, waitTotal / samples, samples * 1000.0 / total,
                    Percentile(frameTimes, 95), Percentile(frameTimes, 99), Percentile(errors, 95), longFrames, samples);
            }
        }
        return 0;
    }
}
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    if (argc == 2 && std::strcmp(argv[1], "--benchmark") == 0)
        return Benchmark(Mode::HighResolution);
    if (argc == 2 && std::strcmp(argv[1], "--benchmark-normal") == 0)
        return Benchmark(Mode::Normal);
    if (!TestWarpPriority() || !TestClickPacing() || !TestWindowsTimers() || !TestWindowsTrace())
    {
        std::fprintf(stderr, "Windows deadline, timer failure, stop or presentation trace check failed.\n");
        return 1;
    }
#else
    (void)argc;
    (void)argv;
#endif
    struct Case { double interval, work; int expected; };
    const Case cases[] = {
        {1.0 / 60.0, 0.004, 12},
        {1.0 / 30.0, 0.004, 29},
        {1.0 / 120.0, 0.004, 4},
        {1.0 / 60.0, 0.016, 1},
        {1.0 / 60.0, 0.040, 1},
        {0.0, 0.004, 1},
        {-1.0, 0.004, 1},
    };
    for (const auto& c : cases)
    {
        const int delay = ParaEngine::GetRemainingFrameDelayMs(c.interval, c.work);
        if (delay != c.expected)
        {
            std::fprintf(stderr, "interval=%g work=%g: expected %d ms, got %d\n",
                c.interval, c.work, c.expected, delay);
            return 1;
        }
    }
    // Across a range of frame costs, pacing should consume the remaining
    // budget, rather than adding a constant sleep to each frame's work.
    for (int fps : {30, 60, 120})
    {
        const double budgetMs = 1000.0 / fps;
        for (int workMs = 0; workMs < 50; ++workMs)
        {
            const int delay = ParaEngine::GetRemainingFrameDelayMs(1.0 / fps, workMs / 1000.0);
            const double totalMs = workMs + delay;
            if ((workMs < budgetMs - 1 && (totalMs > budgetMs || totalMs < budgetMs - 1)) ||
                (workMs >= budgetMs && delay != 1))
                return 1;
        }
    }
    // A 30 Hz request remains in force on either side of a profiling run.
    for (bool profiling : {false, true, false})
    {
        if (ParaEngine::GetRemainingFrameDelayMs(1.0 / 30.0, 0.004, profiling) != (profiling ? 0 : 29) ||
            ParaEngine::ShouldRunFrame(0, profiling, 1.0, 1.004, false) != profiling ||
            !ParaEngine::ShouldRunFrame(0.033, profiling, 1.0, 1.033, false) ||
            ParaEngine::ShouldRunFrame(0, profiling, 1.0, 1.0, false) ||
            ParaEngine::ShouldRunFrame(0, profiling, 1.0, 1.004, true))
            return 1;
    }
    return 0;
}
