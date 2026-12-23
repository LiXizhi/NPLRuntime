#pragma once

#include <cmath>

namespace ParaEngine { namespace RealWorld {
    // Navigation publishes positions at the simulation rate. Consume that
    // movement at the same speed as the planted foot, once per animation
    // frame. Never extrapolate past the last collision-checked position.
    struct CharacterWalk
    {
        explicit CharacterWalk(float metersPerSecond) : speed(metersPerSecond) {}

        float speed;
        float offsetX = 0, offsetZ = 0;
        double x = 0, z = 0;
        int frame = -1, phase = -1;

        void reset()
        {
            offsetX = offsetZ = 0;
            phase = frame = -1;
        }

        void advance(int number, double px, double pz, int elapsed, int period, double seconds)
        {
            const bool walking = period>0;
            const double dx=px-x, dz=pz-z, distance=std::sqrt(dx*dx+dz*dz);
            const bool adjacent = number>0 && frame==number-1;
            // Changing clip, leaving view, scrubbing, a teleport or a long
            // stall invalidates the old position. Never drag it into view.
            if (!adjacent || phase<0 || seconds<=0 || seconds>.15 || distance>speed*.15)
            {
                x=px;
                z=pz;
                offsetX=offsetZ=0;
            }
            else
            {
                // Use the exact millisecond increment, even across heel strike.
                // On arrival, finish the remaining fraction of a step at the
                // old speed while the animation blends back to standing.
                int ms = elapsed-phase;
                if (ms<0) ms+=period;
                double step = speed*(walking ? ms*.001 : seconds);
                if (distance<=step || (walking && (ms<0 || ms>150)))
                {
                    x=px;
                    z=pz;
                    offsetX=offsetZ=0;
                }
                else if (distance>0)
                {
                    x+=dx*(step/distance);
                    z+=dz*(step/distance);
                    offsetX=float(x-px);
                    offsetZ=float(z-pz);
                }
            }
            frame=number;
            phase=walking ? elapsed : (offsetX || offsetZ ? 0 : -1);
        }
    };
}}
