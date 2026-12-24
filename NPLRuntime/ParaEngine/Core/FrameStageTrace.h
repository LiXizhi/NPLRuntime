#pragma once

#ifdef _WIN32
#include <cstdio>
#include <cstring>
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
#ifndef _WIN32
    struct RenderBreakdown { void Lap(const char*, int = -1) {} };
#endif
#ifdef _WIN32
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

    static void AwaitDispatch(double delayMs, const char* policy)
    {
        if (!Enabled())
            return;
        auto& trace = Current();
        trace.Record(policy, delayMs);
        trace.pendingAsync = true;
        trace.waitPolicy = policy;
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
    double actualWaitMs = 0;
    const char* waitPolicy = "none";
    bool pendingAsync = false;
    unsigned waits = 0;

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
    struct Detail { const char* name; LONGLONG ticks; bool render; };
    Detail details[48] = {};
    double sceneMs = 0, guiMs = 0;
    LONGLONG maxChildTicks = 0;
    int maxChildId = -1;
    unsigned detailCount = 0;

public:
    // Nested measurements are reported alongside the enclosing stage. They
    // must not split scene3D or move the attribution of a GC interruption.
    class Breakdown
    {
        LARGE_INTEGER start{};
    public:
        Breakdown() { if (SlowStagesEnabled()) ::QueryPerformanceCounter(&start); }
        void Lap(const char* name, int childId = -1, bool render = false)
        {
            if (!SlowStagesEnabled()) return;
            LARGE_INTEGER now;
            ::QueryPerformanceCounter(&now);
            auto& t = Current();
            unsigned i = 0;
            while (i < t.detailCount && t.details[i].name != name) ++i;
            if (i < sizeof(t.details) / sizeof(t.details[0]))
            {
                if (i == t.detailCount) t.details[t.detailCount++] = { name, 0, render };
                t.details[i].ticks += now.QuadPart - start.QuadPart;
            }
            else
                t.overflow = true;
            if (childId >= 0 && now.QuadPart - start.QuadPart > t.maxChildTicks)
            {
                t.maxChildTicks = now.QuadPart - start.QuadPart;
                t.maxChildId = childId;
            }
            start = now;
        }
    };
    struct RenderBreakdown : Breakdown
    {
        void Lap(const char* name, int childId = -1) { Breakdown::Lap(name, childId, true); }
    };
private:

    FrameStageTrace()
    {
        ::QueryPerformanceFrequency(&frequency);
        if (!SlowStagesEnabled())
            return;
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

    static bool SlowStagesEnabled()
    {
        static const bool enabled = [] {
            char value[2] = {};
            return ::GetEnvironmentVariableA("PE_D3D12_FRAME_TRACE", value, sizeof(value)) == 1 && value[0] == '1';
        }();
        return enabled;
    }
    static bool AllFramesEnabled()
    {
        static const bool enabled = [] {
            char value[2] = {};
            return ::GetEnvironmentVariableA("PE_WINDOWS_FRAME_TRACE", value, sizeof(value)) == 1 && value[0] == '1';
        }();
        return enabled;
    }
    static bool Enabled() { return AllFramesEnabled() || SlowStagesEnabled(); }
    static FrameStageTrace& Current()
    {
        static thread_local FrameStageTrace trace;
        return trace;
    }
    double Record(const char* stage, double wait)
    {
        const auto previous = count ? points[count - 1].qpc.QuadPart : 0;
        // Preserve both endpoints even when the host skips several renders.
        if (count == sizeof(points) / sizeof(points[0]))
        {
            overflow = true;
            --count;
        }
        auto& point = points[count++];
        point.stage = stage;
        ::QueryPerformanceCounter(&point.qpc);
        if (SlowStagesEnabled())
            ::QueryThreadCycleTime(::GetCurrentThread(), &point.cycles);
        const double elapsed = (point.qpc.QuadPart - previous) * 1000.0 / frequency.QuadPart;
        // A Present interval can include multiple dispatches if the FRC skips rendering.
        if (std::strcmp(stage, "timer") == 0 || (pendingAsync && std::strcmp(stage, "dispatch") == 0))
        {
            if (!pendingAsync)
                waitPolicy = "deadline";
            pendingAsync = false;
            actualWaitMs += elapsed;
            ++waits;
        }
        if (std::strcmp(stage, "scene3D") == 0) sceneMs += elapsed;
        if (std::strcmp(stage, "gui") == 0) guiMs += elapsed;
        requestedMs += wait;
        return elapsed;
    }
    double Ms(unsigned first, unsigned last) const
    {
        return (points[last].qpc.QuadPart - points[first].qpc.QuadPart) * 1000.0 / frequency.QuadPart;
    }
    void Finish()
    {
        // postUI is the last boundary before IRenderDevice::Present.
        const double presentMs = Record("presentCall", 0);
        const auto& last = points[count - 1];
        if (AllFramesEnabled() && points[0].stage == nullptr)
        {
            const double gap = Ms(0, count - 1);
            OUTPUT_LOG("WindowsFrame tid=%lu hz=%lld end=%lld gapMs=%.3f workMs=%.3f presentMs=%.3f "
                       "policy=%s waits=%u requestedMs=%.3f waitMs=%.3f wakeErrorMs=%.3f sceneMs=%.3f guiMs=%.3f\n",
                ::GetCurrentThreadId(), frequency.QuadPart, last.qpc.QuadPart, gap,
                gap - presentMs - actualWaitMs, presentMs, waitPolicy, waits, requestedMs, actualWaitMs,
                actualWaitMs - requestedMs, sceneMs, guiMs);
        }
        if (SlowStagesEnabled() && points[0].stage == nullptr && Ms(0, count - 1) >= 24.0)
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
            // Keep the original stage line within the logger's line limit.
            // Match the render subtotals by the same thread and QPC endpoint.
            char render[800] = {};
            size_t used = 0;
            for (unsigned i = 0; i < detailCount; ++i)
            {
                const bool extra = details[i].render;
                size_t& length = extra ? used : pos;
                const size_t remaining = (extra ? sizeof(render) : sizeof(stages)) - length;
                const int n = std::snprintf((extra ? render : stages) + length, remaining, " sub_%s=%.3f",
                    details[i].name, details[i].ticks * 1000.0 / frequency.QuadPart);
                if (n < 0 || size_t(n) >= remaining)
                {
                    overflow = true;
                    break;
                }
                length += n;
            }
            stages[pos] = 0;
            OUTPUT_LOG("FrameStages tid=%lu hz=%lld prev=%lld end=%lld gap=%.3f requestedMs=%.3f overflow=%u%s\n",
                ::GetCurrentThreadId(), frequency.QuadPart, points[0].qpc.QuadPart, last.qpc.QuadPart,
                Ms(0, count - 1), requestedMs, unsigned(overflow), stages);
            if (used)
                OUTPUT_LOG("FrameRenderDetail tid=%lu end=%lld guiChildId=%d guiChildMs=%.3f%s\n",
                    ::GetCurrentThreadId(), last.qpc.QuadPart, maxChildId, maxChildTicks * 1000.0 / frequency.QuadPart, render);
            LogAtomic();
        }
        points[0] = last;
        points[0].stage = nullptr;
        count = 1;
        atomicCount = 0;
        detailCount = 0;
        sceneMs = guiMs = 0;
        maxChildTicks = 0;
        maxChildId = -1;
        overflow = false;
        requestedMs = 0;
        actualWaitMs = 0;
        waitPolicy = "none";
        waits = 0;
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
    struct Breakdown { void Lap(const char*) {} };
#endif
};
}
