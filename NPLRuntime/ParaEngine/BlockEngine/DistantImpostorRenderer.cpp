#include "ParaEngine.h"

#include "DistantImpostorRenderer.h"
#include "BMaxModel/BMaxObject.h"
#include "BlockWorldClient.h"
#include "DistantImpostorAtlas.h"
#include "EffectManager.h"
#include "MultiFrameBlockWorldRenderer.h"
#include "ParaWorldAsset.h"
#include "SceneObject.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#ifndef EMSCRIPTEN_SINGLE_THREAD
#include "FileUtils.h"
#include "Framework/Interface/Render/IBackgroundTextureDevice.h"
#include "Framework/Interface/Render/ISmallImmutableBufferDevice.h"
#include <future>
#endif
#include <map>
#include <set>
#include <sstream>
using namespace ParaEngine;
using namespace DistantAtlas;

namespace
{
struct Vertex
{
    Vector3 pos, normal;
    Vector2 uv;
};
struct Instance
{
    Vector4 position, rotation, color;
};
constexpr unsigned MaxInstances = 65536;
struct InstanceBatch
{
    std::vector<Instance> rows;
    unsigned offset = 0, capacity = 0, used = 0;
    bool Fits(size_t resident) const
    {
        return rows.size() <= capacity && offset + capacity <= resident;
    }
    void Pack(unsigned &next)
    {
        offset = next;
        capacity = (std::min)(unsigned(rows.size()), MaxInstances - next);
        next += capacity;
    }
};
struct Mesh
{
    IRHIBuffer *vertices = nullptr, *indices = nullptr;
    unsigned triangles = 0;
#ifndef EMSCRIPTEN_SINGLE_THREAD
    float bufferMs = 0;
    unsigned smallBufferCount = 0;
#endif
    ~Mesh()
    {
        Clear();
    }
    void Clear()
    {
        ReleaseRHIResource(vertices);
        ReleaseRHIResource(indices);
        triangles = 0;
    }
    bool Create(IRenderDevice *d, const std::vector<Vertex> &v, const std::vector<uint16_t> &i)
    {
        Clear();
#ifndef EMSCRIPTEN_SINGLE_THREAD
        const auto start = std::chrono::steady_clock::now();
        const auto vertexBytes = unsigned(v.size() * sizeof(Vertex)), indexBytes = unsigned(i.size() * sizeof(uint16_t));
        smallBufferCount = 0;
        if (auto *small = dynamic_cast<ISmallImmutableBufferDevice *>(d))
        {
            vertices = small->TryCreateImmutableBuffer(vertexBytes, false, v.data());
            indices = small->TryCreateImmutableBuffer(indexBytes, true, i.data());
            smallBufferCount = unsigned(vertices != nullptr) + unsigned(indices != nullptr);
        }
        if (!vertices)
            vertices = d->CreateBuffer(vertexBytes, false, ERHIBufferUsage::Static, v.data());
        if (!indices)
            indices = d->CreateBuffer(indexBytes, true, ERHIBufferUsage::Static, i.data());
        bufferMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
#else
        vertices = d->CreateBuffer(unsigned(v.size() * sizeof(Vertex)), false, ERHIBufferUsage::Static, v.data());
        indices = d->CreateBuffer(unsigned(i.size() * 2), true, ERHIBufferUsage::Static, i.data());
#endif
        triangles = unsigned(i.size() / 3);
        if (!vertices || !indices)
            Clear();
        return triangles > 0;
    }
};
struct Asset
{
    std::string path, key;
    asset_ptr<ParaXEntity> entity;
    CParaXModel *Model() const
    {
        return entity ? entity->TryGetModel() : nullptr;
    }
    Vector3 center;
    bool invalid = false, wasReady = false, hadMesh = false, wanted = false;
    bool reserved = false;
    int frame = -1, uploadRow = 0, uploadMip = 0, uploadMap = 0, lastUsed = 0;
#ifndef EMSCRIPTEN_SINGLE_THREAD
    uint64_t loadGeneration = 0;
#endif
    Images images;
    Mesh mesh;
    IRHITexture *textures[2] = {};
    InstanceBatch cards, geometry;
    bool Ready() const
    {
        return textures[0] && uploadMap == 2;
    }
    void Release()
    {
        reserved = false;
        for (auto &texture : textures)
            ReleaseRHIResource(texture);
#ifndef EMSCRIPTEN_SINGLE_THREAD
        ++loadGeneration;
#endif
        images = Images();
        frame = -1;
        uploadMap = uploadMip = uploadRow = 0;
    }
    ~Asset()
    {
        Release();
    }
    std::string CacheName() const
    {
        return key + ".v1-" + std::to_string(AtlasSize) + "x" + std::to_string(Grid) + ".dat";
    }
    bool PrepareMesh(IRenderDevice *d)
    {
        if (mesh.vertices)
            return true;
        auto *model = Model();
        if (!model)
            return false;
        if (!DistantImpostorRenderer::Supports(model))
        {
            invalid = true;
            return false;
        }
        center = (model->GetHeader().minExtent + model->GetHeader().maxExtent) * .5f;
        std::vector<Vertex> vertices;
        std::vector<uint16_t> indices;
        for (unsigned i = 0; i < model->m_objNum.nVertices; ++i)
        {
            const auto &v = model->m_origVertices[i];
            vertices.push_back({v.pos - center, v.normal, Vector2(float(v.color0 & 65535), float(v.color0 >> 16))});
        }
        for (auto &p : model->passes)
        {
            const auto start = p.GetStartIndex(), base = p.GetVertexStart(model);
            for (unsigned i = 0; i < p.indexCount; ++i)
                indices.push_back(uint16_t(base + model->m_indices[start + i]));
        }
        return mesh.Create(d, vertices, indices);
    }
};
using PositionKey = std::array<int, 3>;
using NearModels = std::set<std::pair<AssetEntity *, PositionKey>>;

struct Placed
{
    Vector3 center;
    float radius, yaw, scale, sine, cosine;
    uint32_t tint;
    std::shared_ptr<Asset> asset;
    bool card = false;
    unsigned slot = ~0u;
};
// PIMP v1 uses little-endian 32-bit floats and unsigned integers, with no alignment padding.
constexpr size_t RecordBytes = 32;
uint16_t ReadU16(const unsigned char *p)
{
    return uint16_t(p[0] | (uint16_t(p[1]) << 8));
}
uint32_t ReadU32(const unsigned char *p)
{
    return ReadU16(p) | (uint32_t(ReadU16(p + 2)) << 16);
}
float ReadFloat(const unsigned char *p)
{
    uint32_t bits = ReadU32(p);
    float value;
    static_assert(sizeof(value) == sizeof(bits), "PIMP v1 requires 32-bit floats");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
bool ReadPackedRow(const unsigned char *p, Placed &v, int &asset)
{
    v.center.x = ReadFloat(p);
    v.center.y = ReadFloat(p + 4);
    v.center.z = ReadFloat(p + 8);
    v.radius = ReadFloat(p + 12);
    asset = ReadU16(p + 16);
    v.yaw = float(ReadU16(p + 18) * (6.283185307179586 / 65536.0));
    v.scale = float(ReadU16(p + 20) / 100.0);
    v.tint = ReadU32(p + 24);
    return ReadU16(p + 22) == 0 && ReadU32(p + 28) == 0 && v.radius < 1e8f &&
           std::abs(v.center.x) < 1e9f && std::abs(v.center.y) < 1e9f && std::abs(v.center.z) < 1e9f;
}
using Clock = std::chrono::steady_clock;
using Renderer = CMultiFrameBlockWorldRenderer;
#ifndef EMSCRIPTEN_SINGLE_THREAD
float Elapsed(Clock::time_point start)
{
    return std::chrono::duration<float, std::milli>(Clock::now() - start).count();
}

using PreparedMaps = std::array<std::unique_ptr<IPreparedTexture>, 2>;
struct AtlasLoad
{
    Images images;
    bool hit = false;
    float packagedMs = 0, cachedMs = 0, cacheDecodeMs = 0;
    float allocationMs = 0;
    PreparedMaps maps;
};

bool ReadDiskAtlas(Images &images, const std::string &path, float *decodeMs = nullptr)
{
    CParaFileInfo info;
    if (path.empty() || !CFileUtils::GetFileInfo(path.c_str(), info) || info.m_dwFileSize != Bytes + 8)
        return false;
    auto file = CFileUtils::GetDataFromFile(path.c_str());
    const auto start = Clock::now();
    const bool ok = images.Decode(reinterpret_cast<const char *>(file.GetBytes()), file.GetSize());
    if (decodeMs)
        *decodeMs = Elapsed(start);
    return ok;
}

// Keep at most one lookup and staging allocation in flight. A world reset drops the weak
// destination without waiting for disk. The worker never dereferences an engine asset.
struct AtlasReader
{
    std::weak_ptr<Asset> owner;
    uint64_t generation = 0;
    std::future<AtlasLoad> job;

    void Start(const std::shared_ptr<Asset> &asset, const std::string &sidecar, const std::string &cache,
               PreparedMaps maps)
    {
        owner = asset;
        generation = asset->loadGeneration;
        std::string disk;
        std::shared_ptr<CParaFile> packed;
        CParaFileInfo info;
        const auto start = Clock::now();
        if (CParaFile::GetFileInfo(sidecar.c_str(), info) && info.m_dwFileSize == Bytes + 8)
        {
            if (info.m_mode == CParaFileInfo::ModeFileInZip)
            {
                // Snapshot the compressed member while the current world archive is mounted.
                packed = std::make_shared<CParaFile>();
                packed->OpenFile(sidecar.c_str(), true, nullptr, true, FILE_ON_ZIP_ARCHIVE);
            }
            else if (info.m_mode == CParaFileInfo::ModeFile)
                disk = info.m_sFullpath;
        }
        const float resolveMs = Elapsed(start);
        job = std::async(std::launch::async, [disk, packed, cache, resolveMs, maps = std::move(maps)]() mutable {
            AtlasLoad result;
            if (maps[0])
            {
                const auto start = Clock::now();
                for (auto &map : maps)
                    map->Allocate();
                result.allocationMs = Elapsed(start);
                result.maps = std::move(maps);
            }
            auto started = Clock::now();
            if (packed && !packed->isEof() && (!packed->IsCompressed() || packed->Decompress()))
                result.hit = result.images.Decode(packed->getBuffer(), packed->getSize());
            else if (!disk.empty())
                result.hit = ReadDiskAtlas(result.images, disk);
            result.packagedMs = resolveMs + Elapsed(started);
            if (!result.hit)
            {
                started = Clock::now();
                result.hit = ReadDiskAtlas(result.images, cache, &result.cacheDecodeMs);
                result.cachedMs = Elapsed(started);
            }
            if (!result.hit)
                result.images.Allocate();
            return result;
        });
    }
};
#endif
} // namespace
struct DistantImpostorRenderer::State
{
    std::string summaryPath, downloadingAtlas;
    Clock::time_point atlasDeadline;
    std::map<int, std::vector<Placed>> regions, pendingRegions;
    std::map<std::string, std::shared_ptr<Asset>> assets;
    IRHIBuffer *stream = nullptr;
    struct CameraPose
    {
        Vector3 eye, ahead, right, up;
        bool operator==(const CameraPose &other) const
        {
            return eye == other.eye && ahead == other.ahead && right == other.right && up == other.up;
        }
    } pendingPose{};
    unsigned pendingSamples = 0;
    struct ViewKey
    {
        CameraPose pose;
        Matrix4 proj;
        Vector3 origin;
        float radius, nearFar, pixels;
        int quality;
        bool perspective;
    } previous{};
    NearModels previousNear;
    bool rebuild = true;
    unsigned uploadedInstances = 0;
    std::vector<Instance> streamContents;
    // Keep physical ranges when culling shrinks an earlier batch. Only reuse
    // a packed layout once every slot in it has actually been written.
    void LayoutBatches()
    {
        uploadedInstances = 0;
        if (!rebuild && std::all_of(assets.begin(), assets.end(), [&](const auto &entry) {
                return entry.second->geometry.Fits(streamContents.size()) &&
                       entry.second->cards.Fits(streamContents.size());
            }))
            return;
        unsigned next = 0;
        for (auto &entry : assets)
            entry.second->geometry.Pack(next);
        for (auto &entry : assets)
            entry.second->cards.Pack(next);
    }
    // Progress is a logical prefix across draws. The mirror is indexed by
    // physical slot and must only change after a successful GPU update.
    void UploadBatch(const InstanceBatch &batch, unsigned start, unsigned count)
    {
        if (uploadedInstances < start || uploadedInstances >= start + count)
            return;
        unsigned first = uploadedInstances - start, end = count;
        const unsigned known = batch.offset < streamContents.size()
            ? (std::min)(count, unsigned(streamContents.size()) - batch.offset) : 0;
        const auto *source = batch.rows.data();
        if (first < known)
        {
            const auto *resident = streamContents.data() + batch.offset;
            if (!memcmp(resident + first, source + first, (known - first) * sizeof(Instance)))
                first = known;
            else
            {
                while (first < known && !memcmp(resident + first, source + first, sizeof(Instance)))
                    ++first;
                if (known == end)
                    while (end > first && !memcmp(resident + end - 1, source + end - 1, sizeof(Instance)))
                        --end;
            }
        }
        uploadedInstances = start + first;
        // One contiguous update per batch, even if there are holes inside.
        const unsigned n = (std::min)(end - first, unsigned((UploadBudget - upload) / sizeof(Instance)));
        const unsigned slot = batch.offset + first, bytes = n * sizeof(Instance);
        if (!n || !stream->UpdateData(slot * sizeof(Instance), bytes, source + first))
            return;
        upload += bytes;
        if (streamContents.size() < slot + n)
            streamContents.resize(slot + n);
        memcpy(streamContents.data() + slot, source + first, bytes);
        uploadedInstances = start + (first + n == end ? count : first + n);
    }
    Mesh quad;
    int atlasUpload = 0;
    int clock = 0, frames = 0, slow = 0, fast = 0, quality = 0, changes = 0, views = 0, visible = 0, draws = 0,
        upload = 0, hits = 0, baked = 0, memory = 0;
    int cardsDrawn = 0, meshesDrawn = 0;
#ifndef EMSCRIPTEN_SINGLE_THREAD
    // Last atlas update, in milliseconds. File probes include DAT validation and staging.
    float prepareMs = 0, textureMs = 0, packagedMs = 0, cachedMs = 0, uploadMs = 0, tickMs = 0, cacheDecodeMs = 0;
    float launchMs = 0, modelMs = 0, workerAllocationMs = 0;
    float meshBufferMs = 0;
    unsigned smallMeshBuffers = 0;
    std::shared_ptr<AtlasReader> reader;
#endif
    float budget = 0;
    ~State()
    {
        ReleaseRHIResource(stream);
    }
    bool Publish(const char *message, const std::string *records = nullptr)
    {
        if (!message)
            return false;
        std::istringstream in(message);
        int rx, rz, na, n;
        if (!(in >> rx >> rz >> na >> n) || rx < 0 || rx >= 64 || rz < 0 || rz >= 64 || na < 0 || na > 4096 || n < 0 ||
            n > 65536)
            return false;
        std::string line;
        if (records && records->size() != size_t(n) * RecordBytes)
            return false;
        std::getline(in, line);
        std::vector<std::shared_ptr<Asset>> refs;
        std::vector<std::string> paths;
        for (int i = 0; i < na; ++i)
        {
            if (!std::getline(in, line) || line.size() < 34 || line[32] != ' ' || line.size() > 1100)
                return false;
            const auto hash = line.substr(0, 32), path = line.substr(33);
            if (hash.find_first_not_of("0123456789abcdef") != std::string::npos)
                return false;
            auto it = assets.find(hash);
            auto a = it != assets.end() ? it->second : std::make_shared<Asset>();
            a->key = hash;
            refs.push_back(a);
            paths.push_back(path);
        }
        std::vector<Placed> rows;
        rows.reserve(n);
        for (int i = 0; i < n; ++i)
        {
            Placed v;
            int asset;
            if (records)
            {
                const auto *p = reinterpret_cast<const unsigned char *>(records->data()) + size_t(i) * RecordBytes;
                if (!ReadPackedRow(p, v, asset))
                    return false;
            }
            else if (!(in >> asset >> v.center.x >> v.center.y >> v.center.z >> v.radius >> v.yaw >> v.scale >> v.tint))
                return false;
            if (asset < 0 || asset >= na || !(v.radius > 0 && v.scale > 0) ||
                !std::isfinite(v.center.squaredLength() + v.radius + v.scale + v.yaw))
                return false;
            v.asset = refs[asset];
            v.sine = std::sin(v.yaw);
            v.cosine = std::cos(v.yaw);
            rows.push_back(v);
        }
        for (size_t i = 0; i < refs.size(); ++i)
        {
            auto &a = refs[i];
            a->path = std::move(paths[i]);
            assets[a->key] = a;
        }
        rebuild = true;
        const int key = rx * 64 + rz;
        pendingRegions.erase(key);
        const bool wait = regions.count(key) && std::any_of(refs.begin(), refs.end(), [](const auto &a) {
                              return !a->mesh.vertices && !a->invalid;
                          });
        if (wait)
            pendingRegions[key] = std::move(rows);
        else if (n)
            regions[key] = std::move(rows);
        else
            regions.erase(key);
        for (auto it = assets.begin(); it != assets.end();)
        {
            if (it->second.use_count() == 1)
            {
                if (it->second->reserved)
                    memory -= Bytes;
                it = assets.erase(it);
            }
            else
                ++it;
        }
        return true;
    }
    bool Reserve(Asset &a)
    {
        if (a.reserved)
            return true;
        if (memory + Bytes > PoolLimit)
        {
            Asset *oldest = nullptr;
            for (auto &pair : assets)
            {
                Asset &other = *pair.second;
                if (other.textures[0] && other.lastUsed + 30 < clock && (!oldest || other.lastUsed < oldest->lastUsed))
                    oldest = &other;
            }
            if (!oldest)
                return false;
            oldest->Release();
            memory -= Bytes;
        }
        memory += Bytes;
        a.reserved = true;
        return true;
    }
    bool CreateMaps(Asset &a, IRenderDevice *d)
    {
        for (auto &t : a.textures)
        {
            t = d->CreateTexture(AtlasSize, AtlasSize, PixelFormat::A8B8G8R8, Levels);
            if (!t)
            {
                a.Release();
                memory -= Bytes;
                return false;
            }
        }
        return true;
    }
    // Called by the world update timer. Drawing never opens an atlas file or bakes a view.
    void Tick()
    {
        views = 0;
        auto *d = CGlobals::GetRenderDevice();
        if (!d)
            return;
#ifndef EMSCRIPTEN_SINGLE_THREAD
        prepareMs = textureMs = uploadMs = launchMs = modelMs = 0;
        meshBufferMs = 0;
        smallMeshBuffers = 0;
        if (reader && reader->job.valid() && reader->job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            AtlasLoad result = reader->job.get();
            auto asset = reader->owner.lock();
            if (asset && asset->loadGeneration == reader->generation)
            {
                if (result.maps[0])
                {
                    const auto start = Clock::now();
                    for (size_t i = 0; i < result.maps.size(); ++i)
                        asset->textures[i] = result.maps[i]->Finish(*d);
                    textureMs = Elapsed(start);
                    workerAllocationMs = result.allocationMs;
                    if (!asset->textures[0] || !asset->textures[1])
                    {
                        asset->Release();
                        memory -= Bytes;
                        return;
                    }
                }
                asset->images = std::move(result.images);
                asset->frame = result.hit ? Views : 0;
                hits += result.hit;
                packagedMs = result.packagedMs;
                cachedMs = result.cachedMs;
                cacheDecodeMs = result.cacheDecodeMs;
            }
        }
#endif
        for (auto it = pendingRegions.begin(); it != pendingRegions.end();)
        {
            bool ready = true;
            for (auto &p : it->second)
                if (!p.asset->mesh.vertices && !p.asset->invalid)
                {
                    p.asset->lastUsed = clock;
                    ready = false;
                    break;
                }
            if (ready)
            {
                rebuild = true;
                regions[it->first] = std::move(it->second);
                it = pendingRegions.erase(it);
            }
            else
                ++it;
        }
        for (auto &entry : assets)
        {
            auto &a = *entry.second;
            if (a.invalid || a.Ready() || a.lastUsed + 30 < clock)
                continue;
#ifndef EMSCRIPTEN_SINGLE_THREAD
            auto start = Clock::now();
#endif
            if (!a.entity)
                a.entity = CGlobals::GetAssetManager()->LoadParaX("", a.path);
            if (!a.Model())
            {
                if (a.entity)
                    a.entity->LoadAsset();
#ifndef EMSCRIPTEN_SINGLE_THREAD
                modelMs += Elapsed(start);
#endif
                continue;
            }
#ifndef EMSCRIPTEN_SINGLE_THREAD
            modelMs += Elapsed(start);
            start = Clock::now();
            const bool needsMesh = !a.mesh.vertices;
#endif
            const bool hasMesh = a.PrepareMesh(d);
#ifndef EMSCRIPTEN_SINGLE_THREAD
            prepareMs += Elapsed(start);
            if (needsMesh && hasMesh)
            {
                meshBufferMs += a.mesh.bufferMs;
                smallMeshBuffers += a.mesh.smallBufferCount;
            }
#endif
            if (!hasMesh)
                continue;
            if (a.key == downloadingAtlas && Clock::now() < atlasDeadline)
                continue;
#ifndef EMSCRIPTEN_SINGLE_THREAD
            if (a.frame < 0 && reader && reader->job.valid())
                continue;
            start = Clock::now();
#endif
            if (!Reserve(a))
                continue;
#ifndef EMSCRIPTEN_SINGLE_THREAD
            PreparedMaps maps;
            if (!a.textures[0] && a.frame < 0)
            {
                if (auto *factory = dynamic_cast<IBackgroundTextureDevice *>(d))
                {
                    for (auto &map : maps)
                        map = factory->PrepareSampledTexture(AtlasSize, AtlasSize, PixelFormat::A8B8G8R8, Levels);
                    if (!maps[1])
                        maps[0].reset();
                }
            }
            if (!maps[0])
#endif
            {
                if (!a.textures[0] && !CreateMaps(a, d))
                    continue;
            }
#ifndef EMSCRIPTEN_SINGLE_THREAD
            textureMs += Elapsed(start);
            start = Clock::now();
#endif
            const std::string name = a.CacheName();
            const std::string disk = CParaFile::GetWritablePath() + "temp/distant-impostors/" + name;
            if (a.frame < 0)
            {
#ifndef EMSCRIPTEN_SINGLE_THREAD
                if (!reader)
                    reader = std::make_shared<AtlasReader>();
                reader->Start(entry.second, a.path + "." + name, disk, std::move(maps));
                launchMs += Elapsed(start);
                continue;
#else
                if (a.images.Read(a.path + "." + name) || a.images.Read(disk))
                {
                    ++hits;
                    a.frame = Views;
                }
                else
                {
                    a.images.Allocate();
                    a.frame = 0;
                }
#endif
            }
            if (a.frame < Views)
            {
                a.images.Bake(*a.Model(), a.frame++);
                ++views;
                ++baked;
                if (a.frame == Views)
                    a.images.Write(disk);
                return;
            }
            const int size = AtlasSize >> a.uploadMip;
            const int rows = (std::min)(size - a.uploadRow, (UploadBudget / 2 - atlasUpload) / (size * 4));
            if (rows <= 0)
                return;
            auto *src = a.images.maps[a.uploadMap].data() + Offset(a.uploadMip) + a.uploadRow * size;
#ifndef EMSCRIPTEN_SINGLE_THREAD
            start = Clock::now();
#endif
            if (!a.textures[a.uploadMap]->UpdateSubresource(a.uploadMip, 0, 0, a.uploadRow, size, rows, src, size * 4))
            {
                a.Release();
                memory -= Bytes;
                return;
            }
#ifndef EMSCRIPTEN_SINGLE_THREAD
            uploadMs += Elapsed(start);
#endif
            atlasUpload += size * rows * 4;
            a.uploadRow += rows;
            if (a.uploadRow == size)
            {
                a.uploadRow = 0;
                if (++a.uploadMip == Levels)
                {
                    a.uploadMip = 0;
                    if (++a.uploadMap == 2)
                        a.images = Images();
                }
            }
            return;
        }
    }
    void Sample(float ms)
    {
        if (budget <= 0)
        {
            quality = frames = slow = fast = 0;
            return;
        }
        ++frames;
        slow += ms > budget;
        fast += ms < budget * .8f;
        if (frames < 30)
            return;
        const int next = slow >= 24 ? (std::min)(3, quality + 1) : fast >= 27 ? (std::max)(0, quality - 1) : quality;
        changes += next != quality;
        quality = next;
        frames = slow = fast = 0;
    }
};
bool DistantImpostorRenderer::Supports(CParaXModel *m)
{
    if (!m || !m->IsBmaxModel() || m->HasAnimation() || !m->m_origVertices || !m->m_indices || !m->m_objNum.nVertices ||
        m->m_objNum.nVertices > 65535 || m->passes.empty())
        return false;
    for (auto &p : m->passes)
    {
        if (p.IsAlphaBlended() || p.IsBMaxGlass() || p.trans || p.useenvmap || p.geoset < 0 ||
            size_t(p.geoset) >= m->geosets.size() || !m->showGeosets || !m->showGeosets[p.geoset])
            return false;
        const unsigned start = p.GetStartIndex(), base = p.GetVertexStart(m);
        if (start > m->m_objNum.nIndices || p.indexCount > m->m_objNum.nIndices - start || p.indexCount % 3)
            return false;
        for (unsigned i = 0; i < p.indexCount; ++i)
            if (base + m->m_indices[start + i] >= m->m_objNum.nVertices)
                return false;
    }
    return (m->GetHeader().maxExtent - m->GetHeader().minExtent).squaredLength() > 0;
}
DistantImpostorRenderer::DistantImpostorRenderer() : state(new State)
{
}
DistantImpostorRenderer::~DistantImpostorRenderer() = default;
bool DistantImpostorRenderer::PublishPackedRegion(const char *header, const std::string &records)
{
    auto *world = BlockWorldClient::GetInstance();
    auto *renderer = world ? world->GetMultiFrameRenderer() : nullptr;
    return renderer && renderer->m_impostors && renderer->m_impostors->state->Publish(header, &records);
}
void DistantImpostorRenderer::Reset()
{
    std::unique_ptr<State> next(new State);
#ifndef EMSCRIPTEN_SINGLE_THREAD
    next->reader = std::move(state->reader);
#endif
    state.swap(next);
}
void DistantImpostorRenderer::ReleaseTextures()
{
    state->memory = 0;
    state->rebuild = true;
    state->uploadedInstances = 0;
    state->streamContents.clear();
    for (auto &a : state->assets)
    {
        a.second->Release();
        a.second->mesh.Clear();
    }
    state->quad.Clear();
    ReleaseRHIResource(state->stream);
}
int DistantImpostorRenderer::EffectiveDistance(int requested) const
{
    return state->quality >= 3 ? requested * 3 / 4 : requested;
}
bool DistantImpostorRenderer::ReducedDetail() const
{
    return state->quality > 0;
}
namespace
{
HRESULT Publish(Renderer *r, const char *p)
{
    return r->m_impostors->state->Publish(p) ? S_OK : E_FAIL;
}
HRESULT TerrainSummary(Renderer *r, const char *request)
{
    int x, z;
    std::string op, path;
    std::istringstream in(request ? request : "");
    if (!(in >> op >> x >> z))
        return E_FAIL;
    auto &world = *BlockWorldClient::GetInstance();
    if (op == "find")
        r->m_impostors->state->summaryPath = DistantTerrainCache::PublishedSummary(world, x, z);
    else if (op == "receive")
    {
        in >> path;
        world.GetDistantTerrainCache().SetRemoteSummary(world, x, z, path);
    }
    return S_OK;
}
HRESULT SummaryPath(Renderer *r, const char **p)
{
    *p = r->m_impostors->state->summaryPath.c_str();
    return S_OK;
}
HRESULT NetworkAtlas(Renderer *r, const char *value)
{
    std::istringstream request(value ? value : "");
    std::string event, hash;
    if (!(request >> event >> hash) || hash.size() != 32 ||
        hash.find_first_not_of("0123456789abcdef") != std::string::npos)
        return E_FAIL;
    auto &state = *r->m_impostors->state;
    if (event == "wait")
    {
        state.downloadingAtlas = hash;
        state.atlasDeadline = Clock::now() + std::chrono::seconds(5);
    }
    else if (event == "ready")
    {
        if (state.downloadingAtlas == hash)
            state.downloadingAtlas.clear();
        auto asset = state.assets.find(hash);
        if (asset != state.assets.end() && asset->second->frame < Views)
        {
#ifndef EMSCRIPTEN_SINGLE_THREAD
            ++asset->second->loadGeneration;
#endif
            asset->second->frame = -1;
        }
    }
    else
        return E_FAIL;
    return S_OK;
}
HRESULT Tick(Renderer *r)
{
#ifndef EMSCRIPTEN_SINGLE_THREAD
    const auto start = Clock::now();
#endif
    r->m_impostors->state->Tick();
#ifndef EMSCRIPTEN_SINGLE_THREAD
    r->m_impostors->state->tickMs = Elapsed(start);
#endif
    return S_OK;
}
HRESULT Budget(Renderer *r, float p)
{
    r->m_impostors->state->budget = (std::max)(0.f, p);
    return S_OK;
}
HRESULT GetBudget(Renderer *r, float *p)
{
    *p = r->m_impostors->state->budget;
    return S_OK;
}
#ifndef EMSCRIPTEN_SINGLE_THREAD
HRESULT AtlasTimings(Renderer *r, const char **p)
{
    const auto &s = *r->m_impostors->state;
    static std::string timings;
    std::ostringstream out;
    out << s.prepareMs << " " << s.textureMs << " " << s.packagedMs << " " << s.cachedMs << " "
        << s.uploadMs << " " << s.tickMs << " " << s.cacheDecodeMs << " " << s.modelMs << " " << s.launchMs
        << " " << s.workerAllocationMs << " " << s.meshBufferMs << " " << s.smallMeshBuffers;
    timings = out.str();
    *p = timings.c_str();
    return S_OK;
}
#endif
HRESULT Stats(Renderer *r, const char **p)
{
    const auto &s = *r->m_impostors->state;
    static std::string stats;
    std::ostringstream out;
    out << s.regions.size() << " " << s.assets.size() << " " << s.visible << " " << s.draws << " " << s.views << " "
        << s.baked << " " << s.hits << " " << s.memory << " " << s.upload << " " << s.quality << " " << s.changes << " "
        << r->m_impostors->EffectiveDistance(r->GetRenderDistance());
    out << " " << s.cardsDrawn << " " << s.meshesDrawn;
    stats = out.str();
    *p = stats.c_str();
    return S_OK;
}
} // namespace
void DistantImpostorRenderer::InstallFields(CAttributeClass *f, bool over)
{
    f->AddField("DistantImpostorAtlasEvent", FieldType_String, (void *)NetworkAtlas, nullptr, nullptr, nullptr, over);
    f->AddField("DistantTerrainSummary", FieldType_String, (void *)TerrainSummary, (void *)SummaryPath, nullptr,
                nullptr, over);
    f->AddField("DistantImpostorRegion", FieldType_String, (void *)Publish, nullptr, nullptr, nullptr, over);
    f->AddField("DistantImpostorTick", FieldType_void, (void *)Tick, nullptr, nullptr, nullptr, over);
#ifndef EMSCRIPTEN_SINGLE_THREAD
    f->AddField("DistantAtlasTimings", FieldType_String, nullptr, (void *)AtlasTimings, nullptr,
                "Mesh, render-thread texture setup, packaged lookup, cache lookup, upload, update, cache decode, "
                "model lookup, reader launch, last worker texture allocation, mesh buffer creation (ms), "
                "and number of small immutable mesh buffers", over);
#endif
    f->AddField("DistantImpostorStats", FieldType_String, nullptr, (void *)Stats, nullptr, nullptr, over);
    f->AddField("AutoQualityBudgetMs", FieldType_Float, (void *)Budget, (void *)GetBudget, nullptr, nullptr, over);
}

void DistantImpostorRenderer::Draw(CBaseCamera &camera, CEffectFile &fx, const Matrix4 &view, const Matrix4 &proj,
                                   float radius, bool layered)
{
    auto &s = *state;
    auto scene = CGlobals::GetScene();
    auto *d = CGlobals::GetRenderDevice();
    const int atlasUpload = s.atlasUpload;
    s.atlasUpload = 0;
    s.upload = atlasUpload;
    s.visible = s.draws = s.cardsDrawn = s.meshesDrawn = 0;
    ++s.clock;
    s.Sample(scene->GetSceneState()->dTimeDelta * 1000.f);
    if (s.assets.empty() || !d->GetCaps().supportsInstancing)
        return;
    const Vector3 eye = camera.GetEyePosition(), origin = scene->GetRenderOrigin();
    const auto ahead = camera.GetWorldAhead(), right = camera.GetWorldRight(), up = camera.GetWorldUp();
    const bool perspective = camera.IsPerspectiveView();
    const float pixels = float(d->GetViewport().Height) * std::abs(proj._22);
    // Honor the actual near render lists, including the small-object queue.
    using Key = PositionKey;
    auto posKey = [](const auto &v) {
        return Key{int(std::round(v.x * 32)), int(std::round(v.y * 32)), int(std::round(v.z * 32))};
    };
    NearModels nearModels;
    auto collect = [&](const auto &list) {
        for (auto &item : list)
        {
            auto *obj = dynamic_cast<BMaxObject *>(item.m_pRenderObject);
            if (obj && obj->GetPrimaryAsset() && obj->GetPrimaryAsset()->IsLoaded())
                nearModels.emplace(obj->GetPrimaryAsset(), posKey(obj->GetPosition()));
        }
    };
    collect(scene->GetSceneState()->listPRSolidObject);
    collect(scene->GetSceneState()->listPRSmallObject);
    State::ViewKey key{{eye, ahead, right, up}, proj, origin, radius, camera.GetFarPlane(), pixels,
                       s.quality, perspective};
    const auto &prev = s.previous;
    // The conservative sphere margin covers sub-pixel camera jitter. Accumulate movement
    // from the last cull, and always update the actual shader matrices for this frame.
    const bool changedView = s.rebuild ||
        (eye - prev.pose.eye).squaredLength() > .0004f || (ahead - prev.pose.ahead).squaredLength() > 1.e-8f ||
        (right - prev.pose.right).squaredLength() > 1.e-8f || (up - prev.pose.up).squaredLength() > 1.e-8f ||
        origin != prev.origin || proj != prev.proj ||
        radius != prev.radius || pixels != prev.pixels || perspective != prev.perspective ||
        s.quality != prev.quality || key.nearFar != prev.nearFar;
    bool changed = changedView || nearModels != s.previousNear;
    for (auto &entry : s.assets)
    {
        auto &a = *entry.second;
        const bool mesh = a.mesh.vertices != nullptr;
        const bool ready = a.Ready();
        changed |= mesh != a.hadMesh || ready != a.wasReady;
        a.hadMesh = mesh;
        a.wasReady = ready;
        if (a.wanted)
            a.lastUsed = s.clock;
    }
    // A turn can end just inside the jitter tolerance with one sphere across a frustum edge.
    // Wait for three identical samples before resolving that last motion, then reuse the exact cull.
    if (changed || key.pose == prev.pose)
        s.pendingSamples = 0;
    else if (!s.pendingSamples || !(key.pose == s.pendingPose))
    {
        s.pendingPose = key.pose;
        s.pendingSamples = 1;
    }
    else if (++s.pendingSamples >= 3)
    {
        s.pendingSamples = 0;
        changed = true;
    }
    if (changed)
    {
        for (auto &entry : s.assets)
        {
            entry.second->wanted = false;
            entry.second->cards.used = entry.second->geometry.used = 0;
        }
        // Rows depend only on immutable placement data and the render origin.
        // Visibility, near-model suppression and card hysteresis still run each cull.
        const bool reuse = !s.rebuild && origin == prev.origin;
        bool rowsChanged = !reuse;
        s.previous = key;
        for (auto &region : s.regions)
            for (auto &i : region.second)
            {
                auto &a = *i.asset;
                const unsigned oldSlot = i.slot;
                i.slot = ~0u; // A culled placement must not reclaim another row on re-entry.
                const Vector3 delta = i.center - eye;
                const float z = delta.dotProduct(ahead), depth = perspective ? (std::max)(.01f, z) : 1.f;
                if (z + i.radius <= 0 || delta.squaredLength() > (radius + i.radius) * (radius + i.radius) ||
                    std::abs(delta.dotProduct(right)) > depth / std::abs(proj._11) + 2 * i.radius ||
                    std::abs(delta.dotProduct(up)) > depth / std::abs(proj._22) + 2 * i.radius)
                    continue;
                a.lastUsed = s.clock;
                a.wanted = true;
                if (!a.mesh.vertices)
                    continue;
                const float si = i.sine, co = i.cosine;
                if (!nearModels.empty() && z + i.radius < key.nearFar)
                {
                    const auto c = a.center;
                    const Vector3 pivot = i.center - Vector3(c.x * co + c.z * si, c.y, c.z * co - c.x * si) * i.scale;
                    if (nearModels.count({a.entity.get(), posKey(pivot)}))
                        continue;
                }
                const float diameter = pixels * i.radius / depth;
                if (s.quality >= 2 && diameter < .75f)
                    continue;
                const bool oldCard = i.card;
                i.card = a.wasReady && (perspective ? delta.y <= 0 : ahead.y <= 0) && diameter < (oldCard ? 88.f : 64.f);
                auto &batch = i.card ? a.cards : a.geometry;
                i.slot = batch.used++;
                if (reuse && oldCard == i.card && oldSlot == i.slot)
                    continue;
                rowsChanged = true;
                const auto p = i.center - origin;
                const Instance row{Vector4(p.x, p.y, p.z, i.radius), Vector4(si, co, i.scale, 0),
                                   Vector4(float((i.tint >> 16) & 255) / 255, float((i.tint >> 8) & 255) / 255,
                                           float(i.tint & 255) / 255, 1)};
                if (i.slot < batch.rows.size())
                    batch.rows[i.slot] = row;
                else
                    batch.rows.push_back(row);
            }
        s.previousNear = std::move(nearModels);
        for (auto &entry : s.assets)
            for (auto *batch : {&entry.second->geometry, &entry.second->cards})
                if (batch->rows.size() != batch->used)
                {
                    batch->rows.resize(batch->used);
                    rowsChanged = true;
                }
        if (rowsChanged)
            s.LayoutBatches();
        s.rebuild = false;
    }
    // A stable view reuses the already uploaded instance ranges. Every draw has a distinct
    // stream offset, even on drivers that submit both assets after the frame ends.
    if (!s.stream)
    {
        // This resident stream is updated by range, never mapped. Dynamic would
        // discard and copy 3 MiB per write on D3D11 and retain a second copy on D3D12.
        const auto backend = d->GetBackendType();
        const auto usage = backend == ERHIBackend::D3D11 || backend == ERHIBackend::D3D12
            ? ERHIBufferUsage::WriteOnly : ERHIBufferUsage::Dynamic;
        s.stream = d->CreateBuffer(MaxInstances * sizeof(Instance), false, usage);
    }
    if (!s.quad.vertices)
        s.quad.Create(d,
                      {{{-1, 1, 0}, {0, 0, 1}, {0, 0}},
                       {{1, 1, 0}, {0, 0, 1}, {1, 0}},
                       {{-1, -1, 0}, {0, 0, 1}, {0, 1}},
                       {{1, -1, 0}, {0, 0, 1}, {1, 1}}},
                      {0, 1, 2, 1, 3, 2});
    if (!s.stream || !s.quad.vertices)
        return;
    unsigned batchStart = 0;
    for (int cards = 0; cards < 2; ++cards)
    {
        // A warm atlas often leaves the entire fallback pass empty.
        if (std::none_of(s.assets.begin(), s.assets.end(), [cards](const auto &entry) {
                return !(cards ? entry.second->cards : entry.second->geometry).rows.empty();
            }))
            continue;
        if (!fx.BeginPass(4 + cards * 2 + int(layered)))
            break; // A skipped pass would invalidate the logical upload prefix.
        auto effects = CGlobals::GetEffectManager();
        effects->SetVertexDeclaration(EffectManager::S0_POS_NORM_TEX0_INSTANCED);
        fx.SetMatrix("farWVP", view * proj);
        fx.SetMatrix("farWV", view);
        const auto pos = eye - origin;
        fx.SetVector4("proxyEye", Vector4(pos.x, pos.y, pos.z, perspective ? 1.f : 0.f));
        fx.SetVector4("proxyAhead", Vector4(ahead.x, ahead.y, ahead.z, 0));
        fx.SetVector4("proxyLayout", Vector4(float(AtlasSize), float(Grid), origin.y, 0));
        for (auto &pair : s.assets)
        {
            auto &a = *pair.second;
            auto &batch = cards ? a.cards : a.geometry;
            if (batch.rows.empty())
                continue;
            auto &mesh = cards ? s.quad : a.mesh;
            if (cards)
            {
                fx.setTexture(3, a.textures[0]);
                fx.setTexture(4, a.textures[1]);
            }
            fx.CommitChanges();
            d->SetStreamSource(0, mesh.vertices, 0, sizeof(Vertex));
            d->SetIndices(mesh.indices);
            const unsigned count = (std::min)(unsigned(batch.rows.size()), batch.capacity);
            s.UploadBatch(batch, batchStart, count);
            const unsigned n =
                s.uploadedInstances > batchStart ? (std::min)(count, s.uploadedInstances - batchStart) : 0;
            if (n)
            {
                d->SetStreamSource(1, s.stream, batch.offset * sizeof(Instance), sizeof(Instance));
                d->SetStreamSourceFreq(1, 0x80000001u);
                d->SetStreamSourceFreq(0, 0x40000000u | n);
                if (d->DrawIndexedInstanced(EPrimitiveType::TRIANGLELIST, 0, 0, mesh.triangles, n))
                {
                    ++s.draws;
                    s.visible += n;
                    if (cards)
                        s.cardsDrawn += n;
                    else
                        s.meshesDrawn += n;
                }
            }
            batchStart += count;
        }
        if (cards)
        {
            fx.setTexture(3, (DeviceTexturePtr_type) nullptr);
            fx.setTexture(4, (DeviceTexturePtr_type) nullptr);
        }
        fx.EndPass();
    }
    d->SetStreamSourceFreq(0, 1);
    d->SetStreamSourceFreq(1, 1);
    d->SetStreamSource(0, nullptr, 0, 0);
    d->SetStreamSource(1, nullptr, 0, 0);
    d->SetIndices(nullptr);
}
