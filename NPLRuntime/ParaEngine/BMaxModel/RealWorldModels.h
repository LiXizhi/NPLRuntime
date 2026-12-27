#pragma once
#include <memory>
#include <string>
#include <vector>
#include "ModelAppearance.h"

namespace ParaEngine
{
    class CParaXModel;
    class Matrix4;
    struct SceneState;
    class ParaVoxelModel;
    struct ParaXEntity;

    namespace RealWorld
    {
        struct ModelSlot;
        struct ModelJob;
        struct DistantPose;
        // Additional draw-only ParaX LODs. LOD 0 uses the usual RealWorld
        // binding. Each instance can request a different tier of this rig.
        struct CharacterProfiles
        {
            std::weak_ptr<const std::string> profiles[4];
            std::weak_ptr<ModelSlot> surfaces[4];
            int demand = 0;
            int failedAt[5] = {};
        };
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
            static unsigned characterRequests;
            static ModelCache* select(ModelLook* look);
            void configureRefined();
            ~ModelCache();
            void configure(int style, bool enabled, int cacheMB);
            static bool automatic();
            void clear(bool deviceLost = false);
            void configureDistantCharacters();
            void bind(ParaXEntity& asset, const char* profile, int tier = 0);
            static CParaXModel* character(ParaXEntity& asset, CParaXModel* source, int frame, int requested, int& rendered);
            static CParaXModel* readyCharacter(ParaXEntity& asset, int requested);
            static int crowdBias(SceneState& scene, int remaining);
            static void prepareCharacter(ParaXEntity& asset, CParaXModel* source, int frame, int requested);
            static bool queueCharacter(ParaXEntity& asset,int tier,SceneState& scene,const Matrix4& world);
            static bool sampleDistantPose(ParaXEntity& asset, CParaXModel& source, int tier, int frameNumber);
            CParaXModel* render(ParaXEntity& asset, CParaXModel* source, int frame, CParaXModel*& accents, ModelLook* look = nullptr);
            static void invalidate(std::weak_ptr<ModelSlot>& handle);
            bool drawVoxels(ParaVoxelModel& source, int frame, int depth, ModelLook* look = nullptr);
            int bytes() const { return used+profileBytes; }
            int ready() const;
            int pending() const;
            int builds() const { return completed; }
        private:
            friend struct ModelJob;
            static ModelSlot* requestCharacter(ParaXEntity& asset, CParaXModel* source, int frame, int tier);
            std::shared_ptr<DistantPose> distantPose;
            std::vector<std::shared_ptr<ModelSlot>> slots;
            std::vector<std::shared_ptr<const std::string>> profiles;
            int profileBytes = 0;
            bool refined = false, distant = false;
            int style = 0, used = 0, limit = 0, frame = 0, completed = 0;
            enum class Reservation { Bytes, Other, Character };
            bool trim(int required, Reservation reserve = Reservation::Bytes);
            void trimProfiles(int required);
            void resolve(ModelLook& look, uint64_t& revision);
            ModelSlot* request(std::weak_ptr<ModelSlot>& handle, const char* file, ParaVoxelModel* volume,
                CParaXModel* rig = nullptr, const std::string* profile = nullptr, const ModelLook* look = nullptr,
                int characterTier = -1);
        };
    }
}
