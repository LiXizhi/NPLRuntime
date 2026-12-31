#pragma once

#include "CharacterLod.h"
#include "math/ParaColor.h"
#include "math/ParaVector4.h"
#include <memory>
#include <vector>

namespace ParaEngine {
    struct SceneState;
    namespace RealWorld {
        struct ModelSlot;

        // A batch lives on one scene and is emptied at the end of its opaque
        // character pass. It never stores a pointer to an individual actor.
        struct CharacterBatch
        {
            // The standard skinned effect has room for 58 bone matrices.
            static constexpr int Bones = 18;
            static constexpr int Copies = 3;
            static constexpr int Rows = Bones*3;
            static constexpr int MaxGroups = 128;

            struct Group
            {
                std::shared_ptr<ModelSlot> slot;
                Vector4 palette[Copies*Rows];
                Vector3 light;
                LinearColor diffuse;
                int count = 0;
            };

            int bias = 0, previousLimit = 0;
            bool ordinary = false;
            int tier(int preferred, float distance) const
            {
                return ordinary ? ordinaryCrowdTier(preferred,bias,distance) : crowdTier(preferred,bias);
            }
            bool collecting = false;
            std::vector<Group> groups;
            void flush(SceneState& scene);
        };
    }
}
