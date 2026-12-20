#pragma once
#include <memory>
#include <string>
#include <vector>
#include "ModelAppearance.h"

namespace ParaEngine
{
    class CParaXModel;
    class ParaVoxelModel;
    struct ParaXEntity;

    namespace RealWorld
    {
        struct ModelSlot;
        struct ModelJob;
        struct ModelLook
        {
            ModelLook(Appearance value, const char* text);
            ~ModelLook();
            ModelLook(const ModelLook&)=delete;
            ModelLook& operator=(const ModelLook&)=delete;
            static bool needsEffects();
            Appearance plan;
            std::string code;
            uint64_t revision = 0;
            std::weak_ptr<ModelSlot> surface;
        };

        // Owned by the client world. All cache operations, including publication
        // of completed jobs, run on the render thread. Source assets hold weak
        // handles only, so eviction never pins a game asset or a world.
        class ModelCache
        {
        public:
            static ModelCache* active;
            static ModelCache* select(ModelLook* look);
            void configureRefined();
            ~ModelCache();
            void configure(int style, bool enabled, int cacheMB);
            void clear(bool deviceLost = false);
            void bind(ParaXEntity& asset, const char* profile);
            CParaXModel* render(ParaXEntity& asset, CParaXModel* source, int frame, CParaXModel*& accents, ModelLook* look = nullptr);
            static void invalidate(std::weak_ptr<ModelSlot>& handle);
            bool drawVoxels(ParaVoxelModel& source, int frame, int depth, ModelLook* look = nullptr);
            int bytes() const { return used+profileBytes; }
            int ready() const;
            int pending() const;
            int builds() const { return completed; }
        private:
            friend struct ModelJob;
            std::vector<std::shared_ptr<ModelSlot>> slots;
            std::vector<std::shared_ptr<const std::string>> profiles;
            int profileBytes = 0;
            bool refined = false;
            int style = 0, used = 0, limit = 0, frame = 0, completed = 0;
            bool trim(int required, bool newSlot = false);
            void trimProfiles(int required);
            void resolve(ModelLook& look, uint64_t& revision);
            ModelSlot* request(std::weak_ptr<ModelSlot>& handle, const char* file, ParaVoxelModel* volume,
                CParaXModel* rig = nullptr, const std::string* profile = nullptr, const ModelLook* look = nullptr);
        };
    }
}
