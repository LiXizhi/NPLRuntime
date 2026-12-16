#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ParaEngine
{
    // Allocate one budget across opaque and transparent characters without
    // reordering either render queue. The output flags must live through Select.
    class CharacterDrawPlan
    {
    public:
        explicit CharacterDrawPlan(std::size_t capacity = 0) { m_items.reserve(capacity); }

        void Add(const void* object, const void* mount, bool prioritize, int importance,
            float distance, int triangles, bool& selected)
        {
            triangles = (std::max)(triangles, 0);
            m_totalTriangles += triangles;
            m_items.push_back({object, mount, prioritize, importance, (std::max)(0.f, distance),
                triangles, &selected, nullptr});
            m_hasMounts = m_hasMounts || mount != nullptr;
        }

        template<class CheckCount>
        int Select(int limit, int alreadyDrawn, CheckCount checkCount, bool hasCountLimits = true)
        {
            std::int64_t remaining = std::int64_t(limit) - (std::max)(alreadyDrawn, 0);
            // Most frames fit. Avoid grouping and sorting the two queues again.
            if (!hasCountLimits && remaining > 0 && m_totalTriangles <= remaining)
            {
                for (const auto& item : m_items) *item.selected = true;
                return 0;
            }

            std::vector<Group> groups;
            groups.reserve(m_items.size());
            for (std::size_t i = 0; i < m_items.size(); ++i)
            {
                auto& item = m_items[i];
                *item.selected = false;
                item.nextRider = nullptr;
                groups.push_back({i, item.prioritize, item.importance, item.distance, nullptr});
            }
            if (m_hasMounts)
                GroupRiders(groups);

            std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) -> bool {
                if (a.prioritize != b.prioritize) return a.prioritize;
                if (a.importance != b.importance) return a.importance > b.importance;
                if (a.distance != b.distance) return a.distance < b.distance;
                return a.root < b.root;
            });

            int culled = 0;
            for (const auto& group : groups)
            {
                // As before, the last draw may cross the limit. Finish its riders
                // too, checking each object's own count quota only once.
                // A shadow pass can already have spent the budget. Retain the
                // player and highlighted objects unless characters are disabled.
                const bool fits = remaining > 0 || (group.prioritize && limit > 0);
                auto select = [&](const Item& item) -> bool {
                    if (!checkCount(item.importance)) return false;
                    if (fits)
                    {
                        *item.selected = true;
                        remaining -= item.triangles;
                    }
                    else
                        ++culled;
                    return true;
                };
                if (select(m_items[group.root]))
                    for (auto* rider = group.firstRider; rider; rider = rider->nextRider)
                        select(*rider);
            }
            return culled;
        }

    private:
        struct Item
        {
            const void* object;
            const void* mount;
            bool prioritize;
            int importance;
            float distance;
            int triangles;
            bool* selected;
            Item* nextRider;
        };

        struct Group
        {
            std::size_t root;
            bool prioritize;
            int importance;
            float distance;
            Item* firstRider;
        };

        void GroupRiders(std::vector<Group>& groups)
        {
            std::unordered_map<const void*, std::size_t> index;
            index.reserve(m_items.size());
            for (std::size_t i = 0; i < m_items.size(); ++i)
                index.emplace(m_items[i].object, i);

            // Link visible pairs only. Never pull a hidden mount into the scene.
            auto root = [&](std::size_t i) -> std::size_t {
                while (groups[i].root != i) i = groups[i].root;
                return i;
            };
            for (std::size_t i = 0; i < m_items.size(); ++i)
            {
                if (!m_items[i].mount) continue;
                auto target = index.find(m_items[i].mount);
                if (target != index.end())
                    groups[i].root = root(target->second);
            }

            // Link riders inside the completed items array to avoid allocating
            // a separate container for every mount in a crowd.
            for (std::size_t i = m_items.size(); i-- > 0;)
            {
                const auto base = root(i);
                if (base == i) continue;
                auto& group = groups[base];
                auto& rider = m_items[i];
                group.prioritize = group.prioritize || rider.prioritize;
                group.importance = (std::max)(group.importance, rider.importance);
                group.distance = (std::min)(group.distance, rider.distance);
                rider.nextRider = group.firstRider;
                group.firstRider = &rider;
            }
            // Keep just the roots now that their riders have been collected.
            std::size_t count = 0;
            for (std::size_t i = 0; i < groups.size(); ++i)
            {
                if (groups[i].root != i) continue;
                if (i != count) groups[count] = groups[i];
                ++count;
            }
            groups.resize(count);
        }

        std::vector<Item> m_items;
        std::int64_t m_totalTriangles = 0;
        bool m_hasMounts = false;
    };
}
