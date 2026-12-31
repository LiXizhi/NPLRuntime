#include "ParaEngine.h"
#include "BMaxModel/CharacterBatch.h"
#include "CharacterLod.h"
#include "RealWorldModels.h"
#include "VoxelSurfaceCage.h"
#include "AnimalSurface.h"
#include "VoxelBoundary.h"
#include "BMaxParser.h"
#include "3dengine/ParaXEntity.h"
#include "3dengine/BaseObject.h"
#include "3dengine/BipedObject.h"
#include "3dengine/SceneState.h"
#include "renderer/EffectManager.h"
#include "renderer/effect_file.h"
#include "BlockEngine/BlockWorldClient.h"
#include "ParaXModel/ParaXModel.h"
#include "ParaXModel/ParaXBone.h"
#include "ParaXModel/ParaVoxelModel.h"
#include "renderer/VertexFVF.h"
#include "renderer/ParaVertexBuffer.h"
#include "IO/AsyncLoader.h"
#include "ParaFile.h"
#include <atomic>

namespace ParaEngine { namespace RealWorld
{
    ModelCache* ModelCache::active = nullptr;
    unsigned ModelCache::characterRequests = 0;
    static std::atomic<int> outstanding{0};
    static std::atomic<int> refinedEffects{0};

    ModelLook::ModelLook(Appearance value,const char* text) : plan(std::move(value)),code(text)
    {
        if (plan.kind!=Appearance::Original && plan.finish!=Appearance::Plain) ++refinedEffects;
    }

    ModelLook::~ModelLook()
    {
        if (plan.kind!=Appearance::Original && plan.finish!=Appearance::Plain) --refinedEffects;
    }

    bool ModelLook::needsEffects() { return refinedEffects.load(std::memory_order_relaxed)>0; }

    // Only the distant, generated 18-bone rig uses these. Each actor keeps
    // its own clock. Share the bracketing poses, never the playback phase.
    struct CrowdPoses
    {
        static constexpr int Bones = CharacterBatch::Bones;
        static constexpr int Small = 4;
        struct Sample
        {
            int key = -1;
            Matrix4 transforms[Bones];
        };
        // One actor needs only its two neighbours. Use a direct lookup for
        // the whole clip only if multiple phases share this rig in a frame.
        std::vector<Sample> samples;
        CrowdPoses() : samples(Small) {}
        int frame = -1, previous = -1;
        const Sample& at(CParaXModel& source, AnimIndex anim, int key, int time)
        {
            auto& pose = samples[key % samples.size()];
            if (pose.key == key) return pose;
            pose.key = key;
            anim.nCurrentFrame = anim.nStartFrame + time;
            const AnimIndex none;
            source.calcBones(nullptr,anim,none,0,none,none,0);
            for (int i=0; i<Bones; ++i) pose.transforms[i] = source.bones[i].mat;
            return pose;
        }
    };

    // Plain, opaque LODs are drawn one at a time on the render thread.
    // They need no animation tracks of their own. posed() writes these
    // transforms immediately before drawing, and batches copy their palette.
    struct DistantPose
    {
        Bone bones[CrowdPoses::Bones];
    };

    struct ModelSlot
    {
        ModelCache* cache;
        uint64_t revision = 0;
        std::string code;
        CParaXModelPtr mesh;
        std::unique_ptr<CrowdPoses> poses;
        int lastBatchFrame = -1, groupIndex = -1;
        ParaVertexBuffer vertexBuffer;
        ParaIndexBuffer indexBuffer;
        int lastUse = 0, cost = 0, depth = 0;
        int deferredBytes = 0, lastAttempt = 0;
        bool loading = true;
        bool animal = false;
        int characterTier = -1;
        bool additive = false;
        std::shared_ptr<DistantPose> pose;

        ~ModelSlot()
        {
            // Only this slot exposes the derived model. Detach borrowed
            // storage before CParaXModel releases its own arrays.
            if (pose && mesh) mesh->bones=nullptr;
            indexBuffer.ReleaseBuffer();
            vertexBuffer.ReleaseBuffer();
        }

        template<typename Vertex>
        bool upload(const std::vector<Vertex>& vertices, const std::vector<uint16>& indices)
        {
            const uint32 vbBytes = uint32(vertices.size()*sizeof(Vertex));
            const uint32 ibBytes = uint32(indices.size()*sizeof(uint16));
            void* data = nullptr;
            if (vertexBuffer.CreateBuffer(vbBytes,0,D3DUSAGE_WRITEONLY) &&
                indexBuffer.CreateIndexBuffer(ibBytes,D3DFMT_INDEX16,D3DUSAGE_WRITEONLY) &&
                vertexBuffer.Lock(&data) && data)
            {
                std::memcpy(data,vertices.data(),vbBytes);
                vertexBuffer.Unlock();
                data = nullptr;
                if (indexBuffer.Lock(&data) && data)
                {
                    std::memcpy(data,indices.data(),ibBytes);
                    indexBuffer.Unlock();
                    return true;
                }
            }
            indexBuffer.ReleaseBuffer();
            vertexBuffer.ReleaseBuffer();
            return false;
        }
    };

    // The normal asset has already been resolved. Read only its local file
    // (including zip mounts). No manifest lookup or network request here.
    struct ModelLoader : IDataLoader
    {
        std::string path;
        CParaFile data;
        explicit ModelLoader(const char* file) : path(file ? file : "") {}
        const char* GetFileName() override { return path.empty() ? "RealWorld/voxel" : path.c_str(); }
        HRESULT Load() override
        {
            if (!path.empty()) data.OpenFile(path.c_str());
            return S_OK;
        }
        HRESULT Decompress(void** bytes, int* size) override
        {
            *bytes = path.empty() || data.isEof() ? nullptr : data.getBuffer();
            *size = *bytes ? (int)data.getSize() : 0;
            return S_OK;
        }
        HRESULT Destroy() override { return S_OK; }
    };

    struct ModelJob : IDataProcessor
    {
        std::weak_ptr<ModelSlot> destination;
        Surface::Style style;
        CParaXModelPtr mesh;
        int depth = 0;
        std::vector<bmax_vertex> vertices;
        std::vector<uint16> indices;
        std::vector<std::vector<VoxelOctreeNode>> chunks;
        std::vector<ModelVertex> rest;
        std::string profile;
        Appearance plan;
        bool refined = false;
        bool animal = false;
        bool additive = false;
        int bones = 0;

        ModelJob(std::shared_ptr<ModelSlot> slot, int mode, ParaVoxelModel* volume, CParaXModel* rig,
                 const std::string* recipe, const ModelLook* look)
            : destination(slot), style(static_cast<Surface::Style>(mode))
        {
            if (look)
            {
                plan=look->plan;
                refined=true;
            }
            if (volume)
            {
                // Only copy the octree. All expansion and meshing happen off
                // the render thread. Never read a live node from a worker.
                chunks.reserve(volume->m_chunks.size());
                for (auto* chunk : volume->m_chunks)
                    chunks.emplace_back(chunk->begin(),chunk->begin()+chunk->GetDiskSize());
            }
            if (rig)
            {
                bones = rig->GetObjectNum().nBones;
                if (recipe) profile = *recipe;
                else rest.assign(rig->m_origVertices,rig->m_origVertices+rig->GetObjectNum().nVertices);
            }
            ++outstanding;
        }
        ~ModelJob() override { --outstanding; }

        bool sparseBoundary(std::vector<Surface::Face>& faces)
        {
            using namespace Surface;
            struct Leaf { int x,y,z,level; uint32_t color; uint8_t shape; };
            std::vector<Leaf> leaves;
            int visited = 0;
            auto gather = [&](auto& visit, VoxelOctreeNode& node, int x, int y, int z, int level) -> bool {
                if (level > 8 || ++visited > 32768) return false;
                const uint32_t color = node.GetColor32() | 0xff000000u;
                // Editing a neighbour can clear the cached flag even when a
                // solid leaf's eight masks exactly tile its own faces. Do
                // not double the resolution of the entire drawing for it.
                if (node.IsSingleShape() || (node.IsSolid() && node.IsChildSameShapeAsParent()))
                {
                    if (node.GetVoxelShape()) leaves.push_back({x,y,z,level,color,node.GetVoxelShape()});
                    return true;
                }
                for (int k = 0; k < 8; ++k)
                {
                    int X = 2*x+(k&1), Y = 2*y+((k>>1)&1), Z = 2*z+(k>>2);
                    if (node.IsChildAt(k))
                    {
                        size_t c = node.GetBaseChunkOffset(), n = node.childOffsets[k];
                        if (c >= chunks.size() || n >= chunks[c].size() ||
                            !visit(visit,chunks[c][n],X,Y,Z,level+1)) return false;
                    }
                    else if (node.childVoxelShape[k])
                        leaves.push_back({X,Y,Z,level+1,color,node.childVoxelShape[k]});
                    if (leaves.size() > MaxFaces) return false;
                }
                return true;
            };
            if (chunks[0].empty() || !gather(gather,chunks[0][0],0,0,0,0)) return false;
            for (auto& leaf : leaves) depth = (std::max)(depth,leaf.level);
            if (depth > 8) return false;

            // Split the visible faces of coarse leaves onto the finest used
            // grid. A fine/coarse boundary now shares *all* its edge vertices.
            for (auto& leaf : leaves)
            {
                int w = 1 << (depth-leaf.level);
                for (int side = 0; side < 6; ++side)
                {
                    if (!(leaf.shape & (1<<side))) continue;
                    if (faces.size()+w*w > MaxFaces) return false;
                    int axis = side/2;
                    for (int u = 0; u < w; ++u) for (int v = 0; v < w; ++v)
                    {
                        Face f = {{leaf.x*w,leaf.y*w,leaf.z*w},leaf.color,(uint8_t)side,0,0};
                        if (side&1) f.cell[axis] += w-1;
                        f.cell[(axis+1)%3] += u;
                        f.cell[(axis+2)%3] += v;
                        faces.push_back(f);
                    }
                }
            }
            return true;
        }

        void buildVolume()
        {
            using namespace Surface;
            std::vector<Face> faces;
            if (!(style==Auto && voxelBoundary(chunks,faces,depth)) && !sparseBoundary(faces)) return;
            const float scale = 1.f/(1<<depth);
            VertexIndex corners;
            auto emit=[&](const Vertex& a, const Vertex& b, const Vertex& c, const Vertex& d, int) {
                uint16 quad[4];
                int corner = 0;
                for (const auto* v : {&a,&b,&c,&d})
                {
                    auto entry = corners.insert(*v);
                    quad[corner++] = entry.first;
                    if (!entry.second) continue;
                    vertices.push_back({{v->p.x*scale-.5f,v->p.y*scale,v->p.z*scale-.5f},
                        {v->n.x,v->n.y,v->n.z},v->color});
                }
                for (int k : {0,1,2,0,2,3}) indices.push_back(quad[k]);
            };
            const Appearance* custom=refined ? &plan : nullptr;
            if (refined && plan.kind==Appearance::Rigid) style=Hard;
            if (refined && plan.kind==Appearance::Smooth) style=Organic;
            const bool creature=refined && plan.kind==Appearance::Creature;
            if (creature) stitchLimbs(faces);
            // Even four unique vertices per quad must fit a 16-bit index.
            int budget=refined ? 15360 : 8192;
            animal=style==Auto && AnimalSurface::build(faces,creature ? AnimalSurface::Adaptive : AnimalSurface::Detect,
                emit,{},budget,custom);
            if (!animal) buildCage(faces,creature ? Organic : style,emit,budget,custom);
        }

        HRESULT Process(void* data, int size) override
        {
            if (destination.expired()) return S_OK;
            try
            {
                if (!chunks.empty()) buildVolume();
                else if (!profile.empty())
                {
                    BMaxParser parser;
                    mesh = parser.ParseRealWorldProfile(profile,bones,additive);
                }
                else if (!rest.empty())
                {
                    BMaxParser parser;
                    mesh = parser.ParseRealWorldRig(rest,bones,style,refined ? &plan : nullptr);
                    animal = parser.HasAnimalSurface();
                }
                else if (data && size > 0)
                {
                    BMaxParser parser;
                    mesh = parser.ParseRealWorld(static_cast<const char*>(data),size,style,refined ? &plan : nullptr);
                    animal = parser.HasAnimalSurface();
                }
            }
            catch (...) { mesh.reset(); vertices.clear(); }
            return S_OK;
        }
        HRESULT LockDeviceObject() override { return S_OK; }
        HRESULT CopyToResource() override { return S_OK; }
        HRESULT UnLockDeviceObject() override
        {
            // A world change or eviction abandons the result. Edits detach
            // the old handle, so a late completion cannot replace a new edit.
            auto slot = destination.lock();
            if (!slot) return S_OK;
            int bytes = 0;
            bool sharePose = false;
            if (mesh)
            {
                const auto& obj = mesh->GetObjectNum();
                // Account for original vertices, skinning scratch and device
                // buffers, including the CPU and GPU index streams.
                bytes = int(obj.nVertices*144 + obj.nIndices*4 + obj.nBones*2048);
                if (slot->cache->distant && obj.nBones == CrowdPoses::Bones)
                {
                    sharePose = mesh->passes.size()==1 && mesh->passes[0].GetCategoryId()==0 &&
                        !mesh->passes[0].nozwrite && mesh->passes[0].blendmode!=BM_ALPHA_BLEND;
                    // Reserve the small pose cache. Different walk phases
                    // can expand it later, subject to the same byte limit.
                    bytes = int(obj.nVertices*144 + obj.nIndices*4 + (sharePose ? 0 : obj.nBones*sizeof(Bone))
                        + sizeof(CrowdPoses) + CrowdPoses::Small*sizeof(CrowdPoses::Sample)
                        + sizeof(CParaXModel) + sizeof(ModelSlot) + 1024);
                }
            }
            else if (!vertices.empty() && !indices.empty())
                bytes = int(vertices.size()*sizeof(bmax_vertex)+indices.size()*sizeof(uint16));
            auto& cache = *slot->cache;
            // Keep this slot pinned through eviction. A delayed job can be
            // older than the last visible frame and must not evict itself.
            const int extra = sharePose && !cache.distantPose ? int(sizeof(DistantPose)) : 0;
            if (bytes && cache.trim(bytes+extra))
            {
                if (mesh) mesh->InitDeviceObjects();
                else if (!slot->upload(vertices,indices))
                {
                    slot->loading = false;
                    return S_OK;
                }
                slot->mesh = mesh;
                if (sharePose)
                {
                    if (!cache.distantPose)
                    {
                        cache.distantPose=std::make_shared<DistantPose>();
                        cache.used+=extra;
                    }
                    slot->pose=cache.distantPose;
                    delete[] mesh->bones;
                    mesh->bones=slot->pose->bones;
                }
                slot->animal = animal;
                slot->additive = additive;
                slot->depth = depth;
                slot->cost = bytes;
                cache.used += bytes;
                ++cache.completed;
            }
            else if (bytes)
            {
                // While every victim is currently visible, keep the original
                // model and retry only once a future eviction can make room.
                slot->deferredBytes = bytes+extra;
                slot->lastAttempt = cache.frame;
            }
            slot->loading = false;
            return S_OK;
        }
        void SetResourceError() override { if (auto slot = destination.lock()) slot->loading = false; }
        HRESULT Destroy() override { return S_OK; }
    };

    ModelCache::~ModelCache()
    {
        if (active == this) active = nullptr;
    }

    void ModelCache::clear(bool deviceLost)
    {
        if (deviceLost)
            for (auto& slot : slots)
            {
                if (slot->mesh) slot->mesh->RendererRecreated();
                slot->vertexBuffer.RendererRecreated();
                slot->indexBuffer.RendererRecreated();
            }
        slots.clear();
        distantPose.reset();
        used = 0;
    }

    ModelCache* ModelCache::select(ModelLook* look)
    {
        if (!look) return active;
        if (look->plan.kind==Appearance::Original) return nullptr;
        auto* world=BlockWorldClient::GetInstance();
        return world && world->IsInBlockWorld() ? world->GetRefinedModels() : nullptr;
    }

    void ModelCache::configureRefined()
    {
        refined=true;
        style=Surface::Auto;
        limit=24*1024*1024;
    }

    void ModelCache::configureDistantCharacters()
    {
        // Independent of the graphics preset, including ordinary block mode.
        distant=true;
        style=Surface::Auto;
        limit=24*1024*1024;
    }

    void ModelCache::configure(int mode, bool enabled, int cacheMB)
    {
        if (mode && style != mode) clear();
        if (mode) style = mode;
        active = enabled && mode ? this : nullptr;
        limit = (active ? 32 : (std::min)(12,cacheMB/2))*1024*1024;
        trimProfiles(0);
        if (!limit) clear();
        else trim(0);
    }

    // Weak asset bindings cannot keep a world, a recipe, or its buffers
    // alive. Even a long sequence of unique presets stays inside the cap.
    void ModelCache::trimProfiles(int required)
    {
        int budget = (std::min)(3*1024*1024,limit/4);
        while (!profiles.empty() && (profileBytes+required>budget || (required && profiles.size()>=(distant ? 512u : 128u))))
        {
            profileBytes -= int(profiles.front()->size());
            profiles.erase(profiles.begin());
        }
    }

    void ModelCache::bind(ParaXEntity& asset, const char* text, int tier)
    {
        if (!text || style!=Surface::Auto || tier<0 || tier>4) return;
        const size_t length = std::strlen(text);
        if (length>98304 || (tier && !length && !asset.m_characterProfiles)) return;
        if (tier && !asset.m_characterProfiles)
            asset.m_characterProfiles.reset(new CharacterProfiles());
        auto& profile=tier ? asset.m_characterProfiles->profiles[tier-1] : asset.m_realWorldProfile;
        auto& surface=tier ? asset.m_characterProfiles->surfaces[tier-1] : asset.m_realWorldSurface;
        int size=int(length);
        if (auto bound=profile.lock())
        {
            if (*bound==text) return;
            auto old=std::find(profiles.begin(),profiles.end(),bound);
            if (old!=profiles.end())
            {
                profileBytes -= int(bound->size());
                profiles.erase(old);
            }
            profile.reset();
        }
        invalidate(surface);
        if (!size) return;
        trimProfiles(size);
        if (!trim(size))
        {
            // If every eviction candidate is visible, drop the pending bit
            // and let a future draw ask again. Do not repeatedly encode a
            // large profile every frame or retry an off-screen asset.
            if (asset.m_characterProfiles)
            {
                asset.m_characterProfiles->demand &= ~(1<<tier);
                asset.m_characterProfiles->failedAt[tier]=frame;
            }
            return;
        }
        profiles.push_back(std::make_shared<const std::string>(text,size));
        profileBytes+=size;
        profile=profiles.back();
        if (asset.m_characterProfiles)
        {
            asset.m_characterProfiles->demand &= ~(1<<tier);
            asset.m_characterProfiles->failedAt[tier]=0;
        }
    }

    bool ModelCache::trim(int required, Reservation reserve)
    {
        if (required+profileBytes > limit) return false;
        // Leave the general pool at 32 props/animals. Allow extra slots for
        // small character meshes without changing either cache's byte cap.
        // A visible outfit can have both a distance mesh and a fallback.
        const size_t slotLimit = distant ? 512u : 64u;
        bool replaceOther = reserve==Reservation::Other && slots.size()>=32 &&
            std::count_if(slots.begin(),slots.end(),[](const std::shared_ptr<ModelSlot>& slot) {
                return slot->characterTier<0;
            }) >= 32;
        while (bytes()+required > limit || replaceOther ||
               (reserve!=Reservation::Bytes && slots.size()>=slotLimit))
        {
            auto oldest = slots.end();
            for (auto it = slots.begin(); it != slots.end(); ++it)
            {
                const auto& slot = **it;
                if (replaceOther && slot.characterTier>=0) continue;
                if (slot.loading || ((distant || refined || active) && (unsigned(frame)-unsigned(slot.lastUse)) < 3u)) continue;
                // A sudden budget cut can need every recent crowd mesh in
                // the same frame. Prefer dropping superseded distance tiers.
                auto priority=[this](const ModelSlot& s) {
                    return s.characterTier==4 && unsigned(frame)-unsigned(s.lastUse)<600u;
                };
                if (oldest == slots.end() || (priority(slot)!=priority(**oldest)
                    ? !priority(slot) : slot.lastUse < (*oldest)->lastUse)) oldest = it;
            }
            if (oldest == slots.end()) return false;
            used -= (*oldest)->cost;
            slots.erase(oldest);
            replaceOther = false;
        }
        return true;
    }

    void ModelCache::invalidate(std::weak_ptr<ModelSlot>& handle)
    {
        if (auto slot = handle.lock())
        {
            auto& cache = *slot->cache;
            cache.used -= slot->cost;
            cache.slots.erase(std::remove(cache.slots.begin(),cache.slots.end(),slot),cache.slots.end());
            handle.reset();
        }
    }

    // Allocate an identity only on first manual use. Edits, asset reloads
    // and octree replacements reset it. Never use a recycled object address
    // or a filename as the identity of live geometry.
    void ModelCache::resolve(ModelLook& look, uint64_t& revision)
    {
        static uint64_t next=0; // render thread
        if (!revision) revision=++next;
        if (look.revision==revision && !look.surface.expired()) return;
        look.surface.reset();
        look.revision=revision;
        for (auto& slot : slots)
            if (slot->revision==revision && slot->code==look.code)
            {
                look.surface=slot;
                break;
            }
    }

    ModelSlot* ModelCache::request(std::weak_ptr<ModelSlot>& handle, const char* file, ParaVoxelModel* volume,
        CParaXModel* rig, const std::string* profile, const ModelLook* look, int characterTier)
    {
        if (auto slot = handle.lock())
        {
            slot->lastUse = frame;
            if (slot->deferredBytes && unsigned(frame)-unsigned(slot->lastAttempt)>=30u)
            {
                slot->lastAttempt = frame;
                if (trim(slot->deferredBytes))
                {
                    invalidate(handle);
                    return nullptr; // next call takes a fresh source snapshot
                }
            }
            return slot.get();
        }
        // Smaller crowd meshes can share the same byte limit in more slots.
        if (outstanding.load() >= 2 || !trim(0, characterTier>=0 ? Reservation::Character : Reservation::Other)) return nullptr;
        auto slot = std::make_shared<ModelSlot>();
        slot->cache = this;
        slot->characterTier = characterTier;
        if (look)
        {
            slot->revision=look->revision;
            slot->code=look->code;
        }
        slot->lastUse = frame;
        slots.push_back(slot);
        handle = slot;
        CAsyncLoader::GetSingleton().AddWorkItem(new ModelLoader(file),new ModelJob(slot,style,volume,rig,profile,look),nullptr,nullptr);
        return slot.get();
    }

    static CParaXModel* posed(CParaXModel* source,CParaXModel* mesh)
    {
        if (!mesh || mesh->GetObjectNum().nBones != source->GetObjectNum().nBones ||
            (source->GetObjectNum().nBones && (!source->bones || !mesh->bones))) return source;
        for (size_t i = 0; source->showGeosets && i < source->geosets.size(); ++i)
            if (!source->showGeosets[i]) return source;
        // Attachment transforms, animation time, IK and physics have already
        // been evaluated on the authoritative model for this instance.
        for (unsigned i = 0; i < source->GetObjectNum().nBones; ++i)
        {
            mesh->bones[i].mat = source->bones[i].mat;
            mesh->bones[i].mrot = source->bones[i].mrot;
        }
        if (source->GetObjectNum().nBones)
            mesh->m_nCurrentFrameNumber = mesh->m_nCurrentFrameNumber == INT_MAX ? 1 : mesh->m_nCurrentFrameNumber+1;
        return mesh;
    }

    // Whether RealWorld replaces models on its own, without a style override.
    bool ModelCache::automatic() { return active && active->style==Surface::Auto; }

    // -1 denotes the unmodified, animated source. Every tier past the close
    // range works in ordinary worlds too. Only automatic models replace the
    // close mesh.
    static int characterTier(int requested, bool automatic)
    {
        if (requested>=1) return requested;
        return automatic ? requested : -1;
    }

    // Keep the previous cheaper surface visible during an upgrade. A close
    // actor may only borrow the medium mesh while its full profile loads.
    static std::shared_ptr<ModelSlot> fallbackCharacter(CharacterProfiles& profiles, int& tier)
    {
        const int last = tier==0 ? 1 : 4;
        for (int i=tier+1; i<=last; ++i)
        {
            auto slot=profiles.surfaces[i-1].lock();
            if (slot && slot->mesh)
            {
                tier=i;
                return slot;
            }
        }
        return {};
    }

    CParaXModel* ModelCache::readyCharacter(ParaXEntity& asset,int requested)
    {
        int tier=characterTier(requested,automatic());
        if (tier<0 || tier>4 || !asset.m_characterProfiles) return nullptr;
        auto slot=(tier ? asset.m_characterProfiles->surfaces[tier-1] : asset.m_realWorldSurface).lock();
        if (!slot || !slot->mesh) slot=fallbackCharacter(*asset.m_characterProfiles,tier);
        return slot ? slot->mesh.get() : nullptr;
    }

    bool ModelCache::sampleDistantPose(ParaXEntity& asset, CParaXModel& source, int tier, int frameNumber)
    {
        const auto& a = source.m_CurrentAnim;
        const auto& num = source.GetObjectNum();
        if (tier < 2 || tier > 4 || !asset.m_characterProfiles || num.nBones != CrowdPoses::Bones ||
            !source.bones || !source.animBones || num.nGlobalSequences || num.nParticleEmitters ||
            num.nRibbonEmitters || num.nLights || num.nTexAnims || num.nAttachments ||
            !a.IsValid() || !a.IsLooping() || a.Provider || source.blendingFactor > 0 || source.mUpperAnim.IsValid() ||
            source.mUpperBlendingFactor > 0) return false;
        CharacterPoseWindow window;
        if (!window.set(tier,a.nAnimID,a.nCurrentFrame-a.nStartFrame,a.nEndFrame-a.nStartFrame)) return false;
        auto slot = asset.m_characterProfiles->surfaces[tier-1].lock();
        if (!slot || !slot->mesh || slot->mesh->GetObjectNum().nBones != CrowdPoses::Bones) return false;
        if (!slot->poses) slot->poses.reset(new CrowdPoses());
        auto& poses = *slot->poses;
        if (poses.samples.size()==CrowdPoses::Small && poses.frame==frameNumber && poses.previous!=window.first)
        {
            constexpr int extra = (CharacterPoseWindow::KeyCount-CrowdPoses::Small)*sizeof(CrowdPoses::Sample);
            if (slot->cache->bytes()+extra <= slot->cache->limit)
            {
                poses.samples = std::vector<CrowdPoses::Sample>(CharacterPoseWindow::KeyCount);
                slot->cost += extra;
                slot->cache->used += extra;
            }
        }
        poses.frame = frameNumber;
        poses.previous = window.first;
        const auto& first = poses.at(source,a,window.first,window.firstTime);
        const auto& last = poses.at(source,a,window.second,window.secondTime);
        const float t = window.weight;
        for (int i=0; i<CrowdPoses::Bones; ++i)
        {
            auto& bone = source.bones[i];
            const auto& p = first.transforms[i];
            const auto& q = last.transforms[i];
            for (int row=0; row<4; ++row)
                for (int col=0; col<4; ++col)
                    bone.mat.m[row][col] = p.m[row][col] + t*(q.m[row][col]-p.m[row][col]);
            bone.mrot = bone.mat.RemoveTranslation();
        }
        return true;
    }

    int ModelCache::crowdBias(SceneState& scene, int remaining)
    {
        const bool ordinary = !automatic();
        const size_t crowd = ordinary ? 8 : 24;
        scene.characterBatch.ordinary = ordinary;
        if (!scene.IsGlobalLODEnabled() ||
            scene.listPRBiped.size()+scene.listPRTransparentBiped.size()<crowd || scene.IsShadowPass()) return 0;
        const int previous = scene.characterBatch.bias;
        scene.characterBatch.bias = 0;
        CrowdBudget budget;
        size_t generated = 0;
        auto collect = [&](SceneState::List_PostRenderObject_Type& list) {
            for (auto& item : list)
            {
                auto* actor = static_cast<CBipedObject*>(item.m_pRenderObject);
                if (!actor || item.IsOccluded() || actor->GetOpacity()==0.f) continue;
                auto* asset = actor->GetPrimaryAsset();
                auto* rig = asset && asset->GetType()==AssetEntity::parax ? static_cast<ParaXEntity*>(asset) : nullptr;
                const float distance = item.m_fObjectToCameraDistance;
                if (!rig || !rig->HasCharacterProfiles() || !actor->IsLODEnabled() || actor->GetModelLook())
                {
                    remaining -= actor->EstimateDrawTriangles(scene,distance);
                    continue;
                }
                ++generated;
                int preferred = actor->SelectCharacterLod(distance,true);
                // Cold estimates only decide which tier to prepare. The
                // regular draw plan still charges the mesh actually ready.
                int costs[] = {12800,4100,414,200,96};
                if (ordinary)
                {
                    if (auto* source=rig->TryGetModel(0)) costs[0]=source->GetPolyCount();
                    costs[1]=2500;
                }
                for (int tier=preferred ? preferred : ordinary ? 1 : 0; tier<=(preferred || ordinary ? 4 : 0); ++tier)
                {
                    // Estimate the finished tier, never its temporary fallback.
                    auto slot=(tier ? rig->m_characterProfiles->surfaces[tier-1] : rig->m_realWorldSurface).lock();
                    if (slot && slot->mesh) costs[tier]=slot->mesh->GetPolyCount();
                }
                if (ordinary) budget.addOrdinary(preferred,distance,costs);
                else budget.add(preferred,costs);
            }
        };
        collect(scene.listPRBiped);
        collect(scene.listPRTransparentBiped);
        // The close mesh is several times heavier than its replacements. Step
        // down early in ordinary worlds, which also run on slow devices.
        if (ordinary) remaining = remaining/3*2;
        return generated>=crowd ? budget.choose(remaining,previous) : 0;
    }

    ModelSlot* ModelCache::requestCharacter(ParaXEntity& asset, CParaXModel* source, int frameNumber, int tier)
    {
        auto& lods=*asset.m_characterProfiles;
        ModelCache* cache=active;
        if (tier>=2 || (tier==1 && !automatic()))
        {
            auto* world=BlockWorldClient::GetInstance();
            if (!world || !world->IsInBlockWorld()) return nullptr;
            cache=world->GetDistantCharacters();
        }
        cache->frame=frameNumber;
        auto& handle=tier ? lods.surfaces[tier-1] : asset.m_realWorldSurface;
        ModelSlot* slot=nullptr;
        if (!handle.expired())
            slot=cache->request(handle,nullptr,nullptr,source,nullptr,nullptr,tier);
        else if (auto profile=(tier ? lods.profiles[tier-1] : asset.m_realWorldProfile).lock())
        {
            slot=cache->request(handle,nullptr,nullptr,source,profile.get(),nullptr,tier);
        }
        else if (!(lods.demand & (1<<tier)) &&
            (!lods.failedAt[tier] || unsigned(frameNumber)-unsigned(lods.failedAt[tier])>=60u))
        {
            // Only ask NPL for tiers that actually come into view.
            lods.demand |= 1<<tier;
            ++characterRequests;
        }
        return slot;
    }

    void ModelCache::prepareCharacter(ParaXEntity& asset, CParaXModel* source, int frame, int tier)
    {
        // Reserve one worker slot for visible close actors during a cold spawn.
        if (tier>=(automatic() ? 2 : 1) && tier<=4 && asset.m_characterProfiles && source->IsBmaxModel() && !source->m_pVoxelModel &&
            (outstanding.load()==0 || asset.m_characterProfiles->profiles[tier-1].expired()))
            requestCharacter(asset,source,frame,tier);
    }

    CParaXModel* ModelCache::character(ParaXEntity& asset,CParaXModel* source,int frameNumber,int requested,int& rendered)
    {
        int tier=characterTier(requested,automatic());
        rendered=tier < 0 ? requested : -1; // original mesh while a requested surface loads
        if (tier<0 || tier>4 || !asset.m_characterProfiles) return source;
        auto* slot=requestCharacter(asset,source,frameNumber,tier);
        auto* mesh=slot ? slot->mesh.get() : nullptr;
        if (!mesh)
        {
            if (auto other=fallbackCharacter(*asset.m_characterProfiles,tier))
            {
                other->lastUse=frameNumber;
                mesh=other->mesh.get();
            }
        }
        auto* result=posed(source,mesh);
        if (result!=source) rendered=tier;
        return result;
    }

    CParaXModel* ModelCache::render(ParaXEntity& asset, CParaXModel* source, int currentFrame, CParaXModel*& accents, ModelLook* look)
    {
        frame = currentFrame;
        CParaXModel* rig = nullptr;
        std::shared_ptr<const std::string> profile;
        if (look) resolve(*look,asset.m_appearanceRevision);
        auto& handle=look ? look->surface : asset.m_realWorldSurface;
        if (handle.expired())
        {
            const auto& key = asset.GetKey();
            const auto& path = asset.GetFileName();
            if (path.empty() || path.find("://") != std::string::npos ||
                GetBMaxRenderMode(key) != BMaxRenderMode::FileDefault) return source;
            if (!look && style == Surface::Auto) profile=asset.m_realWorldProfile.lock();
            if (profile) rig = source;
            else if (!IsBMaxPath(key,key.size()) && !IsBMaxPath(path,path.size()))
            {
                const auto& n = source->GetObjectNum();
                if (!n.nBones || !source->bones || !source->m_origVertices || n.nVertices > 24576 ||
                    n.nVertices%4 || n.nIndices != n.nVertices/4*6 || source->passes.size() != 1 ||
                    source->passes[0].GetCategoryId() != 0) return source;
                rig = source;
            }
        }
        auto* slot = request(handle,rig ? nullptr : asset.GetFileName().c_str(),nullptr,rig,profile.get(),look);
        auto* mesh = slot ? slot->mesh.get() : nullptr;
        if (posed(source,mesh)==source) return source;
        if (slot->additive)
        {
            accents = mesh;
            return source;
        }
        return mesh;
    }

    bool ModelCache::drawVoxels(ParaVoxelModel& source, int currentFrame, int depth, ModelLook* look)
    {
        frame = currentFrame;
        if (source.m_chunks.empty() || source.m_chunks.size() > 96) return false;
        if (look) resolve(*look,source.m_appearanceRevision);
        auto* slot = request(look ? look->surface : source.m_realWorldSurface,nullptr,&source,nullptr,nullptr,look);
        if (!slot || !slot->vertexBuffer.IsValid() || !slot->indexBuffer.IsValid() || depth < slot->depth) return false;
        // The existing voxel effect is already active. Reuse its declaration
        // and material, with one static indexed draw until the next paint.
        auto device = CGlobals::GetRenderDevice();
        device->SetStreamSource(0,slot->vertexBuffer.GetDevicePointer(),0,sizeof(bmax_vertex));
        device->SetIndices(slot->indexBuffer.GetDevicePointer());
        RenderDevice::DrawIndexedPrimitive(device,RenderDevice::DRAW_PERF_TRIANGLES_CHARACTER,
            EPrimitiveType::TRIANGLELIST,0,0,slot->vertexBuffer.GetBufferSize()/sizeof(bmax_vertex),0,
            slot->indexBuffer.GetBufferSize()/(3*sizeof(uint16)));
        device->SetIndices(0);
        return true;
    }

    int ModelCache::ready() const
    {
        int n = 0;
        for (auto& slot : slots) n += slot->cost != 0;
        return n;
    }

    int ModelCache::pending() const
    {
        int n = 0;
        for (auto& slot : slots) n += slot->loading;
        return n;
    }
}}

bool ParaEngine::CBaseObject::SetRealWorldAppearance(const char* value)
{
    if (!value || !value[0]) { m_modelLook.reset(); return true; }
    if (m_modelLook && m_modelLook->code==value) return true;
    if (std::strlen(value)>1536) return false;
    RealWorld::Appearance plan;
    if (!RealWorld::Appearance::parse(value,plan)) return false;
    m_modelLook.reset(new RealWorld::ModelLook(std::move(plan),value));
    return true;
}

const char* ParaEngine::CBaseObject::GetRealWorldAppearance() const
{
    return m_modelLook ? m_modelLook->code.c_str() : "";
}

int ParaEngine::CBaseObject::GetAppearanceStat(bool triangles) const
{
    if (!m_modelLook) return 0;
    if (m_modelLook->plan.kind==RealWorld::Appearance::Original) return triangles ? 0 : 1;
    auto slot=m_modelLook->surface.lock();
    if (!slot || slot->loading || slot->deferredBytes) return triangles ? 0 : 2;
    if (!slot->cost) return triangles ? 0 : 5;
    if (!triangles) return slot->animal ? 4 : 3;
    return slot->mesh ? int(slot->mesh->GetObjectNum().nIndices/3) :
        int(slot->indexBuffer.GetBufferSize()/(3*sizeof(uint16)));
}

void ParaEngine::ParaXEntity::SetCharacterProfile(int tier,const char* text)
{
    const auto& key=GetKey();
    if (GetBMaxRenderMode(key) != BMaxRenderMode::FileDefault || key.find("://")!=std::string::npos) return;
    if (tier==1 && RealWorld::ModelCache::automatic())
    {
        RealWorld::ModelCache::active->bind(*this,text,tier);
    }
    else if (tier>=1 && tier<=4)
    {
        auto* world=BlockWorldClient::GetInstance();
        if (world && world->IsInBlockWorld()) world->GetDistantCharacters()->bind(*this,text,tier);
    }
}

void ParaEngine::ParaXEntity::RegisterCharacterProfiles()
{
    const auto& key=GetKey();
    if (!m_characterProfiles && GetBMaxRenderMode(key)==BMaxRenderMode::FileDefault && key.find("://")==std::string::npos)
        m_characterProfiles.reset(new RealWorld::CharacterProfiles());
}

int ParaEngine::ParaXEntity::CharacterProfileDemand() const
{
    return m_characterProfiles ? m_characterProfiles->demand : 0;
}

int ParaEngine::ParaXEntity::CharacterProfileMask() const
{
    int mask=m_realWorldProfile.expired() ? 0 : 1;
    if (m_characterProfiles)
        for (int i=0;i<4;++i)
            if (!m_characterProfiles->profiles[i].expired()) mask|=2<<i;
    return mask;
}

void ParaEngine::ParaXEntity::SetRealWorldProfile(const char* text)
{
    if (RealWorld::ModelCache::active)
        RealWorld::ModelCache::active->bind(*this,text);
}

bool ParaEngine::ParaVoxelModel::HasRealWorldAnimal() const
{
    auto slot=m_realWorldSurface.lock();
    return slot && slot->animal && slot->vertexBuffer.IsValid();
}

bool ParaEngine::ParaXEntity::HasRealWorldAnimal() const
{
    auto slot=m_realWorldSurface.lock();
    return slot && slot->animal && slot->mesh;
}

int ParaEngine::ParaXEntity::GetRealWorldTriangles() const
{
    if (auto slot = m_realWorldSurface.lock())
        if (slot->mesh) return int(slot->mesh->GetObjectNum().nIndices/3);
    return 0;
}

namespace ParaEngine { namespace RealWorld
{
    // The vertex/index data are immutable. Each copy indexes a disjoint
    // range of the existing skinning palette, so the shader and its vertex
    // declaration work unchanged on all supported rendering backends.
    static bool buildCrowdBuffers(ModelSlot& slot)
    {
        auto& mesh=*slot.mesh;
        const auto& n=mesh.GetObjectNum();
        std::vector<bmax_vertex_skinned> vertices(n.nVertices*CharacterBatch::Copies);
        std::vector<uint16> indices(n.nIndices*CharacterBatch::Copies);
        for (unsigned copy=0;copy<CharacterBatch::Copies;++copy)
        {
            for (unsigned i=0;i<n.nVertices;++i)
            {
                auto& v=mesh.m_origVertices[i];
                auto& dst=vertices[copy*n.nVertices+i];
                dst.p=v.pos;
                dst.n=v.normal;
                dst.color=v.color0;
                for (int j=0;j<4;++j)
                {
                    if (v.bones[j]>=CrowdPoses::Bones) return false;
                    dst.weights[j]=v.weights[j];
                    dst.bones[j]=uint8(v.bones[j]+copy*CrowdPoses::Bones);
                }
            }
            for (unsigned i=0;i<n.nIndices;++i)
                indices[copy*n.nIndices+i]=uint16(mesh.m_indices[i]+copy*n.nVertices);
        }
        return slot.upload(vertices,indices);
    }

    bool ModelCache::queueCharacter(ParaXEntity& asset,int tier,SceneState& state,const Matrix4& world)
    {
        if (tier<2 || tier>4 || !asset.m_characterProfiles) return false;
        auto* effects=CGlobals::GetEffectManager();
        if (effects->GetCurrentTechHandle()!=TECH_BMAX_SKINNED || !effects->GetCurrentEffectFile() ||
            CGlobals::GetRenderDevice()->GetCaps().GetMaxGpuSkinningBones()<CrowdPoses::Bones*CharacterBatch::Copies)
            return false;
        auto slot=asset.m_characterProfiles->surfaces[tier-1].lock();
        if (!slot || !slot->mesh) return false;
        auto& mesh=*slot->mesh;
        const auto& num=mesh.GetObjectNum();
        if (!slot->vertexBuffer.IsValid())
        {
            // Only allocate a combined buffer if the same asset actually
            // appears more than once in this view.
            if (slot->lastBatchFrame!=state.GetRenderFrameCount())
            {
                slot->lastBatchFrame=state.GetRenderFrameCount();
                return false;
            }
            if (!mesh.m_origVertices || !mesh.m_indices || !mesh.bones || num.nBones!=CrowdPoses::Bones ||
                !num.nVertices || num.nVertices>720 || mesh.passes.size()!=1) return false;
            auto& pass=mesh.passes[0];
            if (pass.GetCategoryId()!=0 || pass.indexCount!=num.nIndices || !pass.cull || pass.nozwrite ||
                pass.blendmode==BM_ALPHA_BLEND || pass.geoset!=0 || !mesh.showGeosets[0]) return false;
            const int bytes=int(CharacterBatch::Copies*(num.nVertices*sizeof(bmax_vertex_skinned)+num.nIndices*sizeof(uint16)));
            if (slot->cache->bytes()+bytes>slot->cache->limit || !buildCrowdBuffers(*slot)) return false;
            slot->cost+=bytes;
            slot->cache->used+=bytes;
        }
        auto& groups = state.characterBatch.groups;
        const auto light = state.HasLocalMaterial() ? state.GetCurrentLightStrength() : Vector3(1,0,0);
        const auto color = state.HasLocalMaterial() ? state.GetCurrentMaterial().Diffuse : LinearColor::White;
        if (size_t(slot->groupIndex)>=groups.size() || groups[slot->groupIndex].slot!=slot ||
            groups[slot->groupIndex].count==CharacterBatch::Copies)
        {
            if (groups.size()>=CharacterBatch::MaxGroups) return false;
            slot->groupIndex = int(groups.size());
            groups.emplace_back();
            auto& group = groups.back();
            group.slot = slot;
            group.light = light;
            group.diffuse = color;
        }
        auto& group = groups[slot->groupIndex];
        if (group.light!=light || group.diffuse!=color) return false;

        // Fold each actor's transform into its palette. All the groups can
        // then share the identity world matrix and the same opaque pass.
        auto* palette = group.palette + group.count*CharacterBatch::Rows;
        for (int i=0; i<CharacterBatch::Bones; ++i)
        {
            Matrix4 m = mesh.bones[i].mat*world;
            palette[i*3]   = Vector4(m._11,m._21,m._31,m._41);
            palette[i*3+1] = Vector4(m._12,m._22,m._32,m._42);
            palette[i*3+2] = Vector4(m._13,m._23,m._33,m._43);
        }
        ++group.count;
        return true;
    }

    void CharacterBatch::flush(SceneState& scene)
    {
        if (groups.empty()) return;
        auto* effects = CGlobals::GetEffectManager();
        if (effects->GetCurrentTechHandle()!=TECH_BMAX_SKINNED)
            effects->BeginEffect(TECH_BMAX_SKINNED,&scene.m_pCurrentEffect);
        auto* effect = effects->GetCurrentEffectFile();
        const auto light = scene.GetCurrentLightStrength();
        const auto color = scene.GetLocalMaterial().Diffuse;
        const bool local = scene.HasLocalMaterial();
        scene.EnableLocalMaterial(true);
        CGlobals::GetWorldMatrixStack().push(Matrix4::IDENTITY);
        if (effect && effect->begin())
        {
            if (effect->BeginPass(0))
            {
                auto* device = CGlobals::GetRenderDevice();
                Vector4 category(0,0,0,0);
                effect->setParameter(CEffectFile::k_ConstVector1,&category);
                effect->setFloat(CEffectFile::k_opacity,1.f);
                for (auto& group : groups)
                {
                    auto& slot = *group.slot;
                    const auto& n = slot.mesh->GetObjectNum();
                    scene.GetCurrentLightStrength() = group.light;
                    scene.GetLocalMaterial().Diffuse = group.diffuse;
                    effect->applySurfaceMaterial(&scene.GetCurrentMaterial());
                    device->SetStreamSource(0,slot.vertexBuffer.GetDevicePointer(),0,sizeof(bmax_vertex_skinned));
                    device->SetIndices(slot.indexBuffer.GetDevicePointer());
                    effect->setVectorArray(CEffectFile::k_worldMatrixArray,group.palette,group.count*Rows);
                    effect->CommitChanges();
                    RenderDevice::DrawIndexedPrimitive(device,RenderDevice::DRAW_PERF_TRIANGLES_CHARACTER,
                        EPrimitiveType::TRIANGLELIST,0,0,n.nVertices*group.count,0,n.nIndices*group.count/3);
                }
                device->SetIndices(nullptr);
                effect->EndPass();
            }
            effect->end();
        }
        CGlobals::GetWorldMatrixStack().pop();
        scene.EnableLocalMaterial(local);
        scene.GetLocalMaterial().Diffuse = color;
        scene.GetCurrentLightStrength() = light;
        for (auto& group : groups) group.slot->groupIndex = -1;
        groups.clear();
    }
}}
