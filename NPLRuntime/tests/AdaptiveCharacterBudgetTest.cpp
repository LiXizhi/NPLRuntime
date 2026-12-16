#include "3dengine/AdaptiveCharacterBudget.h"
#include "3dengine/CharacterDrawPlan.h"
#include <cstdio>
#include <limits>

using ParaEngine::AdaptiveCharacterBudget;
using ParaEngine::CharacterDrawPlan;
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

static void Run(AdaptiveCharacterBudget& budget, double fps, int frames,
    bool exceeded = true, bool active = true, double delta = 1.0 / 60.0,
    double targetInterval = 0)
{
    for (int i = 0; i < frames; ++i)
    {
        if (exceeded) budget.ReportExceeded();
        budget.Update(fps, delta, active, targetInterval);
    }
}

static int CheckDrawPlan()
{
    const auto allow = [](int) { return true; };
    int objects[5] = {};
    bool opaque, farAlpha, midAlpha, nearAlpha;
    CharacterDrawPlan crowd;
    // Opaque first, then transparent in draw order. Nearer characters in the
    // second queue must be able to displace distant entries from either queue.
    crowd.Add(&objects[0], nullptr, false, -1, 12, 10, opaque);
    crowd.Add(&objects[1], nullptr, false, -1, 20, 10, farAlpha);
    crowd.Add(&objects[2], nullptr, false, -1,  7, 10, midAlpha);
    crowd.Add(&objects[3], nullptr, false, -1,  3, 10, nearAlpha);
    CHECK(crowd.Select(25, 5, allow) == 2);
    CHECK(!opaque && !farAlpha && midAlpha && nearAlpha);
    CHECK(crowd.Select(16, 5, allow) == 2); // one triangle left admits a whole draw
    CHECK(crowd.Select(10, 5, allow) == 3);
    CHECK(!opaque && !farAlpha && !midAlpha && nearAlpha);
    CHECK(crowd.Select(5, 5, allow) == 4);
    CHECK(!opaque && !farAlpha && !midAlpha && !nearAlpha);
    CHECK(crowd.Select(0, 0, allow) == 4);
    CHECK(crowd.Select(-1, 0, allow) == 4);
    CHECK(crowd.Select(45, 5, allow, false) == 0);
    CHECK(opaque && farAlpha && midAlpha && nearAlpha);
    CHECK(crowd.Select(25, 5, allow, false) == 2);
    CHECK(!opaque && !farAlpha && midAlpha && nearAlpha);

    bool rider, mount, other;
    CharacterDrawPlan mounted;
    mounted.Add(&objects[0], nullptr, false, 50, 1, 10, other);
    mounted.Add(&objects[1], &objects[2], true, -1, 8, 20, rider);
    mounted.Add(&objects[2], nullptr, false, -1, 9, 20, mount);
    CHECK(mounted.Select(1, 0, allow) == 1);
    CHECK(mount && rider && !other); // player and mount finish together
    CHECK(mounted.Select(10, 11, allow) == 1);
    CHECK(mount && rider && !other); // an earlier render pass exhausted a positive budget
    CHECK(mounted.Select(0, 0, allow) == 3);
    CHECK(!mount && !rider && !other);
    int checks = 0;
    CHECK(mounted.Select(100, 0, [&](int) { return ++checks == 1; }) == 0);
    CHECK(checks == 3 && mount && !rider && !other); // quota protects mount first

    CharacterDrawPlan pair;
    pair.Add(&objects[0], nullptr, false, 3, 6, 10, other);
    pair.Add(&objects[1], nullptr, false, 3, 9, 10, mount);
    pair.Add(&objects[2], &objects[1], false, -1, 3, 10, rider);
    CHECK(pair.Select(10, 0, allow) == 1);
    CHECK(!other && mount && rider); // best importance and nearest distance of pair
    CHECK(pair.Select(10, 0, [](int importance) { return importance != 3; }) == 0);
    CHECK(!mount && !rider && !other); // denied mount cannot leave a floating rider

    CharacterDrawPlan missing;
    missing.Add(&objects[0], nullptr, false, -1, 1, 10, other);
    missing.Add(&objects[1], &objects[4], false, 1, 10, 10, rider);
    missing.Add(&objects[2], nullptr, false, 1, 10, 10, mount);
    CHECK(missing.Select(10, 0, allow) == 2);
    CHECK(!other && rider && !mount); // absent target, importance and stable tie
    return 0;
}

static int CheckHaqiBudget()
{
    using Profile = AdaptiveCharacterBudget::Profile;
    AdaptiveCharacterBudget budget;
    const struct { Profile profile; int initial, minimum, maximum; } presets[] = {
        {Profile::Low,      120000,  60000, 200000},
        {Profile::Standard, 200000, 100000, 400000},
        {Profile::High,     300000, 150000, 800000},
    };
    for (const auto& preset : presets)
    {
        budget.Reset(150000, preset.profile);
        CHECK(budget.GetConfigured() == 150000);
        CHECK(budget.GetEffective() == preset.initial);
        CHECK(budget.UsesHaqiPreset() && budget.GetShadowAllowance() == preset.initial / 3);
        Run(budget, 60, 1210, false);
        CHECK(budget.GetEffective() == preset.initial); // no growth without omissions
        Run(budget, 60, 1210);
        CHECK(budget.GetEffective() == preset.maximum);
        Run(budget, 15, 1210, false);
        CHECK(budget.GetEffective() == preset.minimum);
        CHECK(budget.GetShadowAllowance() == preset.minimum / 3);
    }

    // Start each boundary case with an empty two-second measurement window.
    const struct { int fps, expected; } bands[] = {
        {19, 140000}, {20, 170000}, {29, 170000}, {30, 200000},
        {39, 200000}, {40, 220000}, {49, 220000}, {50, 240000},
    };
    for (const auto& band : bands)
    {
        budget.Reset(150000, Profile::Standard);
        Run(budget, band.fps, 121);
        CHECK(budget.GetEffective() == band.expected);
    }
    budget.Reset(150000, Profile::Standard);
    Run(budget, 45, 121, false);
    CHECK(budget.GetEffective() == 200000);

    // A float frame delta can put a steady 30 FPS just below the exact boundary.
    budget.Reset(150000, Profile::Standard);
    Run(budget, 30, 61, true, true, 1.0f / 30);
    CHECK(budget.GetEffective() == 200000);
    budget.Reset(150000, Profile::Standard);
    Run(budget, 27, 55, true, true, 1.0 / 27, 1.0 / 30);
    CHECK(budget.GetEffective() == 200000); // 90% of the requested frame cap
    budget.Reset(150000, Profile::Standard);
    Run(budget, 26, 53, true, true, 1.0 / 26, 1.0 / 30);
    CHECK(budget.GetEffective() == 170000);

    budget.Reset(150000, Profile::Standard);
    Run(budget, 25, 121, false);
    CHECK(budget.GetEffective() == 170000);
    Run(budget, 60, 121);
    CHECK(budget.GetEffective() == 170000); // observe one window after a decrease
    Run(budget, 60, 121);
    CHECK(budget.GetEffective() == 204000);

    budget.Reset(150000, Profile::Low);
    Run(budget, 60, 90);
    Run(budget, 60, 150, true, false);
    Run(budget, 60, 60);
    CHECK(budget.GetEffective() == 120000); // foreground must start a fresh window
    Run(budget, 60, 1, true, true, 1.0);
    Run(budget, 60, 90);
    CHECK(budget.GetEffective() == 120000); // loading stall discarded
    budget.Reset(150000, Profile::High);
    Run(budget, 60, 60);
    CHECK(budget.GetEffective() == 300000); // changing quality also resets the window
    budget.SetEnabled(false);
    CHECK(!budget.UsesHaqiPreset());
    Run(budget, 60, 250);
    CHECK(budget.GetEffective() == 150000);
    budget.SetEnabled(true);
    CHECK(budget.GetEffective() == 300000);

    budget.Reset(50000, Profile::Fixed);
    CHECK(!budget.UsesHaqiPreset());
    Run(budget, 60, 250);
    CHECK(budget.GetEffective() == 50000 && budget.GetCulled() == 1);
    Run(budget, 15, 250, false);
    CHECK(budget.GetEffective() == 50000 && budget.GetCulled() == 0);
    budget.Reset(0, Profile::High);
    Run(budget, 60, 250);
    CHECK(budget.GetEffective() == 0);
    budget.Reset(150000, Profile::Legacy);
    CHECK(!budget.UsesHaqiPreset());
    Run(budget, 60, 121);
    CHECK(budget.GetEffective() == 187500);
    return 0;
}

int main()
{
    CHECK(CheckDrawPlan() == 0);
    CHECK(CheckHaqiBudget() == 0);
    AdaptiveCharacterBudget budget;
    budget.Reset(150000);
    Run(budget, 60, 600, false);
    CHECK(budget.GetEffective() == 150000); // no growth without omitted characters
    budget.Reset(150000);
    Run(budget, 60, 60);
    CHECK(budget.GetEffective() == 150000); // one second is insufficient
    Run(budget, 60, 65);
    CHECK(budget.GetEffective() == 187500);
    CHECK(budget.GetConfigured() == 150000);
    Run(budget, 42, 600);
    CHECK(budget.GetEffective() == 187500); // stable hysteresis band
    Run(budget, 25, 30);
    CHECK(budget.GetEffective() == 187500); // brief dip doesn't hide characters
    Run(budget, 25, 100);
    CHECK(budget.GetEffective() == 150000);
    Run(budget, 25, 600);
    CHECK(budget.GetEffective() == 150000); // configured limit remains the floor

    Run(budget, 60, 600, true, false);
    Run(budget, 0, 600);
    Run(budget, std::numeric_limits<double>::quiet_NaN(), 600);
    Run(budget, 60, 600, true, true, 0);
    Run(budget, 60, 30, true, true, 3.0);
    CHECK(budget.GetEffective() == 150000); // background/loading/invalid samples
    // Regression: a brief dip every second used to reset growth forever.
    for (int i = 0; i < 6; ++i) { Run(budget, 60, 59); Run(budget, 40, 1); }
    CHECK(budget.GetEffective() >= 234375); // continues beyond the first increase
    budget.Reset(150000);
    for (int i = 0; i < 6; ++i) { Run(budget, 60, 59); Run(budget, 60, 1, true, true, 0.12); }
    CHECK(budget.GetEffective() >= 234375); // periodic 120ms stalls don't starve growth
    budget.Reset(150000);
    for (int i = 0; i < 250; ++i) Run(budget, 60, 1, i % 2 == 0);
    CHECK(budget.GetEffective() >= 234375); // intermittent budget pressure still counts
    budget.Reset(150000);
    for (int i = 0; i < 10; ++i) { Run(budget, 60, 30); Run(budget, 30, 30); }
    CHECK(budget.GetEffective() == 150000); // fast spikes cannot hide a mediocre average
    budget.ReportExceeded();
    budget.ReportExceeded();
    budget.Update(60, 1.0 / 60, true);
    CHECK(budget.GetCulled() == 2);
    budget.Update(60, 1.0 / 60, true);
    CHECK(budget.GetCulled() == 0); // diagnostic reflects the previous frame only

    Run(budget, 60, 250);
    CHECK(budget.GetEffective() > 150000);
    budget.SetEnabled(false);
    Run(budget, 60, 600);
    CHECK(budget.GetEffective() == 150000);
    budget.SetEnabled(true);
    budget.Reset(0);
    Run(budget, 60, 600);
    CHECK(budget.GetEffective() == 0);
    budget.Reset(-1);
    Run(budget, 60, 600);
    CHECK(budget.GetEffective() == -1);
    budget.Reset((std::numeric_limits<int>::max)() - 1);
    Run(budget, 60, 250);
    CHECK(budget.GetEffective() == (std::numeric_limits<int>::max)());
    budget.Reset(50000);
    CHECK(budget.GetEffective() == 50000);
    std::puts("Adaptive character budget checks passed");
    return 0;
}
