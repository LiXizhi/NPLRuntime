#include "ParaEngine.h"
#include "RealWorldModels.h"
#include "VoxelSurfaceCage.h"
#include "AnimalSurface.h"
#include "VoxelBoundary.h"
#include "BMaxParser.h"
#include "3dengine/ParaXEntity.h"
#include "3dengine/BaseObject.h"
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

    struct ModelSlot
    {
        ModelCache* cache;
        uint64_t revision = 0;
        std::string code;
        CParaXModelPtr mesh;
        ParaVertexBuffer voxelVB;
        ParaIndexBuffer voxelIB;
        int lastUse = 0, cost = 0, depth = 0;
        int deferredBytes = 0, lastAttempt = 0;
        bool loading = true;
        bool animal = false;
        bool additive = false;

        ~ModelSlot()
        {
            voxelIB.ReleaseBuffer();
            voxelVB.ReleaseBuffer();
        }

        bool upload(const std::vector<bmax_vertex>& vertices, const std::vector<uint16>& indices)
        {
            const uint32 vbBytes = uint32(vertices.size()*sizeof(bmax_vertex));
            const uint32 ibBytes = uint32(indices.size()*sizeof(uint16));
            void* data = nullptr;
            if (voxelVB.CreateBuffer(vbBytes,0,D3DUSAGE_WRITEONLY) &&
                voxelIB.CreateIndexBuffer(ibBytes,D3DFMT_INDEX16,D3DUSAGE_WRITEONLY) &&
                voxelVB.Lock(&data) && data)
            {
                std::memcpy(data,vertices.data(),vbBytes);
                voxelVB.Unlock();
                data = nullptr;
                if (voxelIB.Lock(&data) && data)
                {
                    std::memcpy(data,indices.data(),ibBytes);
                    voxelIB.Unlock();
                    return true;
                }
            }
            voxelIB.ReleaseBuffer();
            voxelVB.ReleaseBuffer();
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
            if (mesh)
            {
                const auto& obj = mesh->GetObjectNum();
                // Account for original vertices, skinning scratch and device
                // buffers, including the CPU and GPU index streams.
                bytes = int(obj.nVertices*144 + obj.nIndices*4 + obj.nBones*2048);
            }
            else if (!vertices.empty() && !indices.empty())
                bytes = int(vertices.size()*sizeof(bmax_vertex)+indices.size()*sizeof(uint16));
            auto& cache = *slot->cache;
            // Keep this slot pinned through eviction. A delayed job can be
            // older than the last visible frame and must not evict itself.
            if (bytes && cache.trim(bytes))
            {
                if (mesh) mesh->InitDeviceObjects();
                else if (!slot->upload(vertices,indices))
                {
                    slot->loading = false;
                    return S_OK;
                }
                slot->mesh = mesh;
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
                slot->deferredBytes = bytes;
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
                slot->voxelVB.RendererRecreated();
                slot->voxelIB.RendererRecreated();
            }
        slots.clear();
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
        while (!profiles.empty() && (profileBytes+required>budget || (required && profiles.size()>=128)))
        {
            profileBytes -= int(profiles.front()->size());
            profiles.erase(profiles.begin());
        }
    }

    void ModelCache::bind(ParaXEntity& asset, const char* text)
    {
        if (!text || style!=Surface::Auto) return;
        const size_t length = std::strlen(text);
        if (length>98304) return;
        int size=int(length);
        if (auto bound=asset.m_realWorldProfile.lock())
        {
            if (*bound==text) return;
            auto old=std::find(profiles.begin(),profiles.end(),bound);
            if (old!=profiles.end())
            {
                profileBytes -= int(bound->size());
                profiles.erase(old);
            }
            asset.m_realWorldProfile.reset();
        }
        invalidate(asset.m_realWorldSurface);
        if (!size) return;
        trimProfiles(size);
        if (!trim(size)) return;
        profiles.push_back(std::make_shared<const std::string>(text,size));
        profileBytes+=size;
        asset.m_realWorldProfile=profiles.back();
    }

    bool ModelCache::trim(int required, bool newSlot)
    {
        if (required+profileBytes > limit) return false;
        while (bytes()+required > limit || (newSlot && slots.size() >= 32))
        {
            auto oldest = slots.end();
            for (auto it = slots.begin(); it != slots.end(); ++it)
            {
                const auto& slot = **it;
                if (slot.loading || ((refined || active) && (unsigned(frame)-unsigned(slot.lastUse)) < 3u)) continue;
                if (oldest == slots.end() || slot.lastUse < (*oldest)->lastUse) oldest = it;
            }
            if (oldest == slots.end()) return false;
            used -= (*oldest)->cost;
            slots.erase(oldest);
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
        CParaXModel* rig, const std::string* profile, const ModelLook* look)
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
        if (outstanding.load() >= 2 || !trim(0,true)) return nullptr;
        auto slot = std::make_shared<ModelSlot>();
        slot->cache = this;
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
        if (!mesh || mesh->GetObjectNum().nBones != source->GetObjectNum().nBones) return source;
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
        if (!slot || !slot->voxelVB.IsValid() || !slot->voxelIB.IsValid() || depth < slot->depth) return false;
        // The existing voxel effect is already active. Reuse its declaration
        // and material, with one static indexed draw until the next paint.
        auto device = CGlobals::GetRenderDevice();
        device->SetStreamSource(0,slot->voxelVB.GetDevicePointer(),0,sizeof(bmax_vertex));
        device->SetIndices(slot->voxelIB.GetDevicePointer());
        RenderDevice::DrawIndexedPrimitive(device,RenderDevice::DRAW_PERF_TRIANGLES_CHARACTER,
            EPrimitiveType::TRIANGLELIST,0,0,slot->voxelVB.GetBufferSize()/sizeof(bmax_vertex),0,
            slot->voxelIB.GetBufferSize()/(3*sizeof(uint16)));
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
        int(slot->voxelIB.GetBufferSize()/(3*sizeof(uint16)));
}

void ParaEngine::ParaXEntity::SetRealWorldProfile(const char* text)
{
    if (RealWorld::ModelCache::active)
        RealWorld::ModelCache::active->bind(*this,text);
}

bool ParaEngine::ParaVoxelModel::HasRealWorldAnimal() const
{
    auto slot=m_realWorldSurface.lock();
    return slot && slot->animal && slot->voxelVB.IsValid();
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
