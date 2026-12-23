#pragma once
#include <algorithm>
#include <cmath>
#include <limits>

namespace ParaEngine
{
    // Adapt from a time window, not an uninterrupted streak of fast frames:
    // periodic brief stalls must not permanently starve a crowded scene.
    class AdaptiveCharacterBudget
    {
    public:
        enum class Profile { Legacy, Fixed, Low, Standard, High };

        // Keep the NPL setting separate from the working limit. Disabling
        // adaptation must always restore the exact value requested by the script.
        void Reset(int triangles, Profile profile = Profile::Legacy)
        {
            m_profile = profile;
            m_configured = triangles;
            m_effective = triangles;
            if (m_enabled && triangles > 0)
            {
                switch (profile)
                {
                case Profile::Low:      SetRange(60000, 120000, 200000); break;
                case Profile::Standard: SetRange(100000, 200000, 400000); break;
                case Profile::High:     SetRange(150000, 300000, 800000); break;
                default: break;
                }
            }
            ResetWindow();
            m_culled = m_lastCulled = 0;
            m_recovering = false;
        }
        Profile GetProfile() const { return m_profile; }
        int GetConfigured() const { return m_configured; }
        int GetEffective() const { return m_effective; }
        int GetCulled() const { return m_lastCulled; }
        bool IsEnabled() const { return m_enabled; }
        bool UsesHaqiPreset() const { return m_enabled && m_profile != Profile::Legacy && m_profile != Profile::Fixed; }
        int GetShadowAllowance() const { return m_effective / 3; }
        void SetEnabled(bool enabled) { m_enabled = enabled; Reset(m_configured, m_profile); }
        void ReportExceeded() { ++m_culled; }
        // Reducing generated crowd detail is also pressure on the budget,
        // but does not count as a hidden character.
        void ReportReducedDetail() { m_windowExceeded = true; }

        // Called once per main scene frame, before any reflection/shadow passes.
        void Update(double fps, double seconds, bool active, double targetInterval = 0)
        {
            m_lastCulled = m_culled;
            m_culled = 0;
            if (!m_enabled || m_profile == Profile::Fixed || m_configured <= 0 || !active ||
                !std::isfinite(fps) || fps <= 0 || !std::isfinite(seconds) || seconds <= 0 || seconds > 0.5)
            {
                // Discard background/loading intervals and stale FPS samples.
                ResetWindow();
                return;
            }
            m_windowSeconds += seconds;
            // Include brief stalls, conservatively accounting for the current
            // frame when the application's once-per-second FPS is still stale.
            m_weightedFPS += (std::min)(fps, 1.0 / seconds) * seconds;
            m_windowExceeded = m_windowExceeded || m_lastCulled > 0;
            if (m_windowSeconds >= 2.0)
            {
                const double averageFPS = m_weightedFPS / m_windowSeconds;
                if (m_profile != Profile::Legacy)
                    AdjustHaqi(averageFPS, targetInterval);
                else if (averageFPS >= 50 && m_windowExceeded)
                {
                    const int room = (std::numeric_limits<int>::max)() - m_effective;
                    m_effective += (std::min)(room, (std::max)(1, m_effective / 4));
                }
                else if (averageFPS < 35)
                {
                    m_effective = (std::max)(m_configured,
                        m_effective - (std::max)(1, m_effective / 5));
                }
                ResetWindow();
            }
        }

    private:
        void SetRange(int minimum, int initial, int maximum)
        {
            m_minimum = minimum;
            m_effective = initial;
            m_maximum = maximum;
        }

        void AdjustHaqi(double fps, double targetInterval)
        {
            // Frame intervals arrive as floats. Avoid treating e.g. 1/30f
            // as a sustained dip below 30 FPS.
            fps += 0.0001;
            const bool nearCap = targetInterval > 0 && fps * targetInterval >= 0.9;
            if (fps < 30 && !nearCap)
            {
                const int reduction = fps < 20 ? 30 : 15;
                m_effective = (std::max)(m_minimum, m_effective - m_effective * reduction / 100);
                m_recovering = true;
            }
            else
            {
                // Require a stable window after a drop before adding detail.
                if (m_windowExceeded && !m_recovering && fps >= 40)
                {
                    const int growth = fps >= 50 ? 20 : 10;
                    m_effective = (std::min)(m_maximum, m_effective + m_effective * growth / 100);
                }
                m_recovering = false;
            }
        }

        void ResetWindow()
        {
            m_windowSeconds = m_weightedFPS = 0;
            m_windowExceeded = false;
        }
        int m_configured = 50000;
        int m_effective = 50000;
        int m_minimum = 0;
        int m_maximum = 0;
        Profile m_profile = Profile::Legacy;
        bool m_enabled = true;
        bool m_recovering = false;
        int m_culled = 0;
        int m_lastCulled = 0;
        double m_windowSeconds = 0;
        double m_weightedFPS = 0;
        bool m_windowExceeded = false;
    };
}
