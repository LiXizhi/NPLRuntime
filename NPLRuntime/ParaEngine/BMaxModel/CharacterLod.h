#pragma once

namespace ParaEngine { namespace RealWorld {
    // Per viewer/actor, never per shared asset. Use the nominal thresholds
    // on first sight and a dead band on subsequent approaches/departures.
    inline int characterLod(float distance, float scale, int previous, bool enabled)
    {
        if (!enabled) return 0;
        constexpr float ranges[] = {8.f,20.f,40.f};
        int level=0;
        for (float edge : ranges)
        {
            float factor=previous<0 ? 1.f : previous>level ? .85f : 1.15f;
            if (distance < edge * (scale>0.f ? scale : 1.f) * factor) break;
            ++level;
        }
        return level;
    }

    // Spend a constrained character budget on the nearest faces first.
    // Distance hysteresis is independent of this per-view adjustment.
    inline int crowdTier(int preferred, int bias)
    {
        if (preferred<=0) return preferred;
        return preferred+bias>4 ? 4 : preferred+bias;
    }

    // Ordinary worlds have no lighter close mesh. Under pressure, anyone
    // past conversation range steps down instead of being hidden.
    inline int ordinaryCrowdTier(int preferred, int bias, float distance)
    {
        // Close crowds give way before the middle distance loses its shape.
        constexpr int ladder[4][4] = {{0,1,2,3},{1,2,3,3},{2,2,3,4},{2,3,4,4}};
        if (preferred<0 || preferred>3) return preferred;
        if (preferred==0 && distance<4.f) return bias>=2 && distance>=3.f ? 1 : 0;
        return ladder[bias<0 ? 0 : bias>3 ? 3 : bias][preferred];
    }

    struct CrowdBudget
    {
        long long totals[4] = {};
        void add(int preferred, const int costs[5])
        {
            for (int i=0; i<4; ++i) totals[i]+=costs[crowdTier(preferred,i)];
        }

        void addOrdinary(int preferred, float distance, const int costs[5])
        {
            for (int i=0; i<4; ++i) totals[i]+=costs[ordinaryCrowdTier(preferred,i,distance)];
        }

        int choose(int available, int previous) const
        {
            // Leave headroom before increasing detail again. A shadow
            // pass and a few moving people can change the bill each frame.
            for (int i=0; i<3; ++i)
            {
                const int reserve = i<previous ? available/20 : 0;
                if (totals[i]<=available-reserve) return i;
            }
            return 3;
        }
    };

    // A loop has one key at the seam. Pick two adjacent poses and blend at
    // the actual actor time, including the last interval back to key zero.
    struct CharacterPoseWindow
    {
        static constexpr int KeyCount = 20 + 28 + 20;
        int first, second, firstTime, secondTime;
        float weight;

        bool set(int tier, int clip, int elapsed, int length)
        {
            if (tier < 2 || tier > 4 || length <= 0 || elapsed < 0 || elapsed > length) return false;
            int base, steps;
            switch (clip)
            {
            case 0: base = 0;  steps = tier==2 ? 20 : 12; break; // idle
            case 4: base = 20; steps = tier==2 ? 28 : 20; break; // walk
            case 5: base = 48; steps = tier==2 ? 20 : 14; break; // run
            default: return false;
            }
            const double position = double(elapsed)*steps/length;
            const int i = int(position) % steps;
            const int j = (i+1) % steps;
            first = base+i;
            second = base+j;
            firstTime = int(double(i)*length/steps + .5);
            secondTime = int(double(j)*length/steps + .5);
            weight = float(position - int(position));
            return true;
        }
    };
}}
