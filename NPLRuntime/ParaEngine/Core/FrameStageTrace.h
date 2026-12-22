#pragma once

#ifdef _WIN64
#include <cstdio>
#elif defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
#include <chrono>
#include <cstdio>
#include <cstdlib>
#endif

namespace ParaEngine
{
// The Windows host, simulation and renderer run on the same thread. Keep
// consecutive QPC boundaries, then format slow frames only after Present.
class FrameStageTrace
{
public:
#ifdef _WIN64
    static void Mark(const char* stage, double requestedWaitMs = 0)
    {
        if (Enabled())
            Current().Record(stage, requestedWaitMs);
    }

    static void Presented()
    {
        if (Enabled())
            Current().Finish();
    }

private:
    struct Stamp
    {
        const char* stage;
        LARGE_INTEGER qpc;
        ULONG64 cycles;
    };
    Stamp points[32] = {};
    unsigned count = 0;
    bool overflow = false;
    LARGE_INTEGER frequency = {};
    double requestedMs = 0;

    // The collector can interrupt GUI drawing as well as the NPL update.
    // These boundaries are nested in the enclosing stage, never added to it.
    struct AtomicSample
    {
        LARGE_INTEGER ticks[6];
        unsigned stage, heapKB;
        LONGLONG Duration() const { return ticks[5].QuadPart - ticks[0].QuadPart; }
    };
    AtomicSample active = {}, longest = {};
    unsigned atomicCount = 0;

    FrameStageTrace()
    {
        ::QueryPerformanceFrequency(&frequency);
        // Keep clients compatible with older or alternative NPL runtimes.
        using Register = void (*)(void (*)(unsigned, unsigned));
        HMODULE module = ::GetModuleHandleW(L"lua.dll");
        if (!module)
            module = ::GetModuleHandleW(L"lua_d.dll");
        if (module)
        {
            auto hook = reinterpret_cast<Register>(::GetProcAddress(module, "npl_set_atomic_trace"));
            if (hook)
                hook(AtomicMark);
        }
    }

    static void AtomicMark(unsigned part, unsigned heapKB)
    {
        auto& trace = Current();
        if (part >= 6)
            return;
        ::QueryPerformanceCounter(&trace.active.ticks[part]);
        if (part == 0)
        {
            trace.active.stage = trace.count;
            trace.active.heapKB = heapKB;
        }
        else if (part == 5)
        {
            if (++trace.atomicCount == 1 || trace.active.Duration() > trace.longest.Duration())
                trace.longest = trace.active;
        }
    }
    void LogAtomic() const
    {
        if (!atomicCount || overflow || !longest.stage || longest.stage >= count)
            return;
        const auto* t = longest.ticks;
        const double ms = 1000.0 / frequency.QuadPart;
        auto duration = [&](unsigned i) { return (t[i+1].QuadPart - t[i].QuadPart) * ms; };
        OUTPUT_LOG("FrameGC tid=%lu hz=%lld prev=%lld end=%lld start=%lld finish=%lld stage=%s atomicMs=%.3f "
                   "rootsMs=%.3f rescanMs=%.3f separateMs=%.3f markMs=%.3f weakMs=%.3f heapKB=%u count=%u\n",
            ::GetCurrentThreadId(), frequency.QuadPart, points[0].qpc.QuadPart, points[count-1].qpc.QuadPart,
            t[0].QuadPart, t[5].QuadPart, points[longest.stage].stage, longest.Duration() * ms,
            duration(0), duration(1), duration(2), duration(3), duration(4), longest.heapKB, atomicCount);
    }

    static bool Enabled()
    {
        static const bool enabled = [] {
            char value[2] = {};
            return ::GetEnvironmentVariableA("PE_D3D12_FRAME_TRACE", value, sizeof(value)) == 1 && value[0] == '1';
        }();
        return enabled;
    }
    static FrameStageTrace& Current()
    {
        static thread_local FrameStageTrace trace;
        return trace;
    }
    void Record(const char* stage, double wait)
    {
        // Preserve both endpoints even when the host skips several renders.
        if (count == sizeof(points) / sizeof(points[0]))
        {
            overflow = true;
            --count;
        }
        auto& point = points[count++];
        point.stage = stage;
        ::QueryPerformanceCounter(&point.qpc);
        ::QueryThreadCycleTime(::GetCurrentThread(), &point.cycles);
        requestedMs += wait;
    }
    double Ms(unsigned first, unsigned last) const
    {
        return (points[last].qpc.QuadPart - points[first].qpc.QuadPart) * 1000.0 / frequency.QuadPart;
    }
    void Finish()
    {
        Record("presentCall", 0);
        const auto& last = points[count - 1];
        if (points[0].stage == nullptr && Ms(0, count - 1) >= 24.0)
        {
            // Include raw boundaries for joining a callback or a lock wait to
            // the containing stage. A planned wait is not application work.
            char stages[1536];
            size_t pos = 0;
            for (unsigned i = 1; i < count; ++i)
            {
                const int n = std::snprintf(stages + pos, sizeof(stages) - pos, " %s=%.3f/%llu",
                    points[i].stage, Ms(i - 1, i), points[i].cycles - points[i - 1].cycles);
                if (n < 0 || size_t(n) >= sizeof(stages) - pos)
                {
                    overflow = true;
                    break;
                }
                pos += n;
            }
            stages[pos] = 0;
            OUTPUT_LOG("FrameStages tid=%lu hz=%lld prev=%lld end=%lld gap=%.3f requestedMs=%.3f overflow=%u%s\n",
                ::GetCurrentThreadId(), frequency.QuadPart, points[0].qpc.QuadPart, last.qpc.QuadPart,
                Ms(0, count - 1), requestedMs, unsigned(overflow), stages);
            LogAtomic();
        }
        points[0] = last;
        points[0].stage = nullptr;
        count = 1;
        atomicCount = 0;
        overflow = false;
        requestedMs = 0;
    }
#elif defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
    // Aggregate on the render thread. Avoid per-frame logging on slow machines.
    static void Mark(const char* stage, double = 0)
    {
        if (Enabled()) Current().Record(stage);
    }

    static void Presented()
    {
        if (!Enabled()) return;
        auto& t = Current();
        t.Record("swap");
        if (++t.frames == 120)
        {
            char line[1536] = {};
            size_t length = 0;
            for (int i = 0; i < t.used; ++i)
            {
                auto& s = t.stages[i];
                int n = std::snprintf(line + length, sizeof(line) - length, " %s=%.2f/%.2f",
                    s.name, s.total / t.frames, s.peak);
                if (n <= 0 || size_t(n) >= sizeof(line) - length) break;
                length += n;
            }
            OUTPUT_LOG("LinuxFrameStages mean/peakMs%s\n", line);
            t.used = t.frames = 0;
        }
    }
private:
    using Clock = std::chrono::steady_clock;
    struct Stage { const char* name; double total, peak; };
    Stage stages[32];
    int used = 0, frames = 0;
    Clock::time_point previous = Clock::now();
    static bool Enabled()
    {
        static const bool enabled = [] {
            const char* env = std::getenv("PE_LINUX_FRAME_TRACE");
            return env && env[0] == '1';
        }();
        return enabled;
    }
    static FrameStageTrace& Current()
    {
        static thread_local FrameStageTrace trace;
        return trace;
    }
    void Record(const char* label)
    {
        auto now = Clock::now();
        double ms = std::chrono::duration<double, std::milli>(now - previous).count();
        previous = now;
        Add(label, ms);
    }
    void Add(const char* label, double ms)
    {
        int i = 0;
        while (i < used && stages[i].name != label) ++i;
        if (i == 32) return;
        if (i == used) stages[used++] = { label, 0, 0 };
        stages[i].total += ms;
        if (ms > stages[i].peak) stages[i].peak = ms;
    }
public:
    // Subtotals preserve the outer NPL and scene boundaries, even on early returns.
    class Breakdown
    {
        Clock::time_point start;
    public:
        Breakdown() { if (Enabled()) start = Clock::now(); }
        void Lap(const char* name)
        {
            if (!Enabled()) return;
            const auto now = Clock::now();
            Current().Add(name, std::chrono::duration<double, std::milli>(now - start).count());
            start = now;
        }
    };
#else
    static void Mark(const char*, double = 0) {}
    static void Presented() {}
#endif
#if !defined(__linux__) || defined(ANDROID) || defined(__EMSCRIPTEN__)
    struct Breakdown { void Lap(const char*) {} };
#endif
};
}
