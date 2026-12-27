#include "ParaEngine.h"
#include "DistantTerrainCache.h"
#include "DistantTerrainData.h"
#include "BlockWorldClient.h"
#include "ChunkVertexBuilderManager.h"
#include "SceneObject.h"
#include "BaseCamera.h"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <thread>
#include "BlockRegion.h"
#include "BlockWorld.h"
#include "WorldInfo.h"
#include "ParaFile.h"
#include "FileUtils.h"
#include "util/ParaTime.h"
#include <zlib.h>

using namespace ParaEngine;

namespace
{
#ifndef EMSCRIPTEN_SINGLE_THREAD
std::atomic<size_t> drawingThread{0};
std::atomic<int> renderFileReads{0}, renderInflates{0}, workerFileReads{0}, workerInflates{0}, workerDeflates{0};
size_t CurrentThreadKey()
{
    return std::hash<std::thread::id>{}(std::this_thread::get_id());
}
int Inflate(Bytef *dest, uLongf *bytes, const Bytef *src, uLong len)
{
    (drawingThread == CurrentThreadKey() ? renderInflates : workerInflates).fetch_add(1, std::memory_order_relaxed);
    return uncompress(dest, bytes, src, len);
}
#else
constexpr auto Inflate = uncompress;
#endif
constexpr int RegionWidth = 512;
constexpr int FinestWidth = RegionWidth / DistantTerrainCache::MinCell;
constexpr int SampleCount = (4 * FinestWidth * FinestWidth - 1) / 3;
static_assert(sizeof(DistantSurface) == 8, "v1 surface encoding");
constexpr size_t TileBytes = SampleCount * sizeof(DistantSurface);
#ifdef EMSCRIPTEN_SINGLE_THREAD
bool ReadCompatibleSurface(const std::string &, const std::array<uint32_t, 5> &, std::vector<DistantSurface> &, std::vector<DistantUnderlay> * = nullptr);
#endif
using Header = std::array<uint32_t, 5>;

bool RegionInfo(const std::string &raw, CParaFileInfo &info)
{
#ifndef EMSCRIPTEN_SINGLE_THREAD
    (drawingThread == CurrentThreadKey() ? renderFileReads : workerFileReads).fetch_add(1, std::memory_order_relaxed);
#endif
    info = CParaFileInfo();
    return CParaFile::GetFileInfo(raw.c_str(), info, FILE_ON_DISK | FILE_ON_ZIP_ARCHIVE) &&
           (info.m_mode == CParaFileInfo::ModeFile || info.m_mode == CParaFileInfo::ModeFileInZip);
}

std::string RegionPath(CBlockWorld &world, int rx, int rz, CParaFileInfo &info)
{
    auto &names = world.GetWorldInfo();
    for (bool temporary : {true, false})
    {
        auto raw = names.GetBlockRegionFileName(rx, rz, temporary);
        if (RegionInfo(raw, info))
            return raw;
    }
    return {};
}

Header TileHeader(int key, const CParaFileInfo &info)
{
    uint64_t stamp = static_cast<uint64_t>(info.m_ftLastWriteTime);
    // Current compressed RAW files end in the zlib stream checksum. Reading
    // eight bytes also works after a directory copy changes the filesystem time.
    if (info.m_mode == CParaFileInfo::ModeFile && info.m_dwFileSize >= 8)
    {
        auto handle = CFileUtils::OpenFile(info.m_sFullpath.c_str(), true, false);
        if (handle.IsValid())
        {
            uint8_t prefix[14] = {};
            uint32_t format = 0, compressed = 0;
            const int count = CFileUtils::ReadBytes(handle, prefix, sizeof(prefix));
            memcpy(&format, prefix, 4);
            memcpy(&compressed, prefix + 10, 4);
            if (count == sizeof(prefix) && format == 0x626c6f64 && compressed == info.m_dwFileSize - sizeof(prefix))
            {
                uint64_t trailer;
                if (CFileUtils::SetFilePointer(handle, -8, 2) && CFileUtils::ReadBytes(handle, &trailer, 8) == 8)
                    stamp = trailer;
            }
            else if (info.m_dwFileSize <= 1040)
            {
                uint8_t raw[1040];
                if (CFileUtils::SetFilePointer(handle, 0, 0) &&
                    CFileUtils::ReadBytes(handle, raw, info.m_dwFileSize) == int(info.m_dwFileSize))
                    stamp = crc32(0, raw, info.m_dwFileSize);
            }
            CFileUtils::CloseFile(handle);
        }
    }
    return {{0x31444c50u, static_cast<uint32_t>(key), info.m_dwFileSize, static_cast<uint32_t>(stamp),
             static_cast<uint32_t>(stamp >> 32)}};
}

bool ReadTile(const std::string &path, const Header &expected, std::vector<DistantSurface> &samples)
{
    CParaFileInfo info;
    if (!RegionInfo(path, info) || info.m_dwFileSize <= sizeof(Header) ||
        info.m_dwFileSize > sizeof(Header) + compressBound(TileBytes))
        return false;
    CParaFile file;
    if (!file.OpenFile(path.c_str(), true, nullptr, false, FILE_ON_DISK | FILE_ON_ZIP_ARCHIVE) ||
        file.getSize() != info.m_dwFileSize || memcmp(file.getBuffer(), expected.data(), sizeof(Header)) != 0)
        return false;
    samples.resize(SampleCount);
    uLongf bytes = TileBytes;
    const auto *src = reinterpret_cast<const Bytef *>(file.getBuffer()) + sizeof(Header);
    if (Inflate(reinterpret_cast<Bytef *>(samples.data()), &bytes, src, info.m_dwFileSize - sizeof(Header)) == Z_OK &&
        bytes == TileBytes)
        return true;
    samples.clear();
    return false;
}
} // namespace

size_t DistantTerrainCache::CellIndex(int x, int z, int size)
{
    const int width = RegionWidth / size;
    return (width * width - 1) / 3 + ((z & 511) / size) * width + (x & 511) / size;
}

DistantSurface DistantTerrainCache::ReadSurface(BlockRegion &region, int x, int z)
{
    x &= 511;
    z &= 511;
    const auto *heights = region.GetHighestBlock(x, z);
    int y = heights->m_nMaxHeight;
    if (!BlockConfig::IsBlockY(y))
        return {};
    auto *block = region.GetBlock(x, y, z);
    if (block && block->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_invisible))
    {
        y = heights->m_nSolidHeight;
        block = BlockConfig::IsBlockY(y) ? region.GetBlock(x, y, z) : nullptr;
    }
    if (!block || block->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_invisible))
        return {};
    return {static_cast<int16_t>(y), 0, block->GetTemplate()->GetBlockColor(block->GetUserData())};
}

#ifdef EMSCRIPTEN_SINGLE_THREAD
void DistantTerrainCache::Save(CBlockWorld &world, BlockRegion &region, const std::string &rawPath)
{
    const int rx = region.GetRegionX(), rz = region.GetRegionZ(), key = rx + rz * 64;
    ++forwardGeneration;
    underlays.erase(key);
    tiles.erase(key); // A previously cached miss or an older surface may exist.
    if (world.IsRemote() || world.IsReadOnly() || region.IsLocked() || region.IsModified())
        return;

    CParaFileInfo info;
    std::string raw = rawPath;
    if (raw.empty())
        raw = RegionPath(world, rx, rz, info);
    else if (!RegionInfo(raw, info))
        return;
    if (raw.empty())
        return;

    auto header = TileHeader(key, info);
    const std::string path = raw + ".lod";
    std::vector<DistantSurface> samples;
    if (rawPath.empty() && ReadCompatibleSurface(path, header, samples))
        return;
    samples.resize(SampleCount);
    for (int size = RegionWidth; size >= MinCell; size /= 2)
    {
        for (int z = size / 2; z < RegionWidth; z += size)
            for (int x = size / 2; x < RegionWidth; x += size)
            {
                auto surface = ReadSurface(region, x, z);
                if (BlockConfig::IsBlockY(surface.height))
                {
                    // At a void edge the neighboring leaf can be one level coarser.
                    const int limit = (std::min)({256, size * 8, surface.height - BlockConfig::MinBlockY + 1});
                    surface.thickness = 1;
                    while (surface.thickness < limit && region.GetBlock(x, surface.height - surface.thickness, z))
                        ++surface.thickness;
                }
                samples[CellIndex(x, z, size)] = surface;
            }
    }

    uLongf bytes = compressBound(TileBytes);
    std::vector<Bytef> compressed(bytes);
    if (compress2(compressed.data(), &bytes, reinterpret_cast<const Bytef *>(samples.data()), TileBytes,
                  Z_BEST_SPEED) != Z_OK)
        return;
    const std::string staging = path + "." + GenerateUniqueIDByTime() + ".writing";
    CParaFile file;
    if (!file.CreateNewFile(staging.c_str(), true))
        return;
    const bool written =
        file.write(header.data(), sizeof(Header)) == sizeof(Header) && file.write(compressed.data(), bytes) == bytes;
    file.close();
    if (!written || !CParaFile::MoveFile(staging.c_str(), path.c_str()))
        CParaFile::DeleteFile(staging, false);
}

#endif

const std::vector<DistantSurface> &DistantTerrainCache::GetTile(CBlockWorld &world, int rx, int rz)
{
    const int key = rx + rz * 64;
    auto found = tiles.find(key);
    if (found != tiles.end())
        return found->second;
    auto &tile = tiles[key];
    if (!world.IsRemote())
    {
        CParaFileInfo info;
        const auto raw = RegionPath(world, rx, rz, info);
        if (!raw.empty())
        {
#ifdef EMSCRIPTEN_SINGLE_THREAD
            ReadCompatibleSurface(raw + ".lod", TileHeader(key, info), tile, &underlays[key]);
#else
            ReadTile(raw + ".lod", TileHeader(key, info), tile);
#endif
        }
    }
    return tile;
}

void DistantTerrainCache::Trim(int rx, int rz, int radius)
{
    // Keep one extra region for seam queries. Cache misses have the same lifetime.
    const int span = radius / RegionWidth + 2;
    for (auto it = tiles.begin(); it != tiles.end();)
    {
        if (std::abs((it->first & 63) - rx) > span || std::abs((it->first >> 6) - rz) > span)
        {
#ifdef EMSCRIPTEN_SINGLE_THREAD
            underlays.erase(it->first);
#endif
            it = tiles.erase(it);
        }
        else
            ++it;
    }
}

namespace
{
using namespace DistantLOD;
using DataPtr = std::shared_ptr<RegionData>;
constexpr uint32_t PLD2 = 0x32444c50, Format = 2, SamplingRevision = 1;
constexpr size_t HeaderBytes = 36, SpanBytes = 14, MaxSpans = 512 * 512 * 3;
constexpr size_t QueueBudget = 64u << 20, RegionBudget = 64u << 20, MeshBudget = 80u << 20;
struct Paths
{
    std::string temp, saved;
    bool readOnly = false;
};
Paths FilePaths(CBlockWorld &world, int rx, int rz)
{
    return {world.GetWorldInfo().GetBlockRegionFileName(rx, rz, true),
            world.GetWorldInfo().GetBlockRegionFileName(rx, rz, false), world.IsReadOnly()};
}
std::string SourcePath(const Paths &paths, CParaFileInfo &info)
{
    if (RegionInfo(paths.temp, info))
        return paths.temp;
    if (RegionInfo(paths.saved, info))
        return paths.saved;
    return {};
}
std::string UserTile(const std::string &path)
{
    const auto hash = crc32(0, reinterpret_cast<const Bytef *>(path.data()), (uInt)path.size());
    return CParaFile::GetWritablePath() + "temp/distant-terrain/" + std::to_string(hash) + ".lod";
}
void Put(std::vector<uint8_t> &bytes, uint32_t value, int n)
{
    for (int i = 0; i < n; ++i)
        bytes.push_back(uint8_t(value >> (i * 8)));
}
uint32_t Take(const uint8_t *&p, int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; ++i)
        v |= uint32_t(*p++) << (8 * i);
    return v;
}
DataPtr ReadV2(const std::string &path, const Header &stamp)
{
    CParaFileInfo fi;
    if (!RegionInfo(path, fi) || fi.m_dwFileSize <= HeaderBytes ||
        fi.m_dwFileSize > HeaderBytes + compressBound(NodeCount * 16 + MaxSpans * SpanBytes))
        return {};
    CParaFile file;
    if (!file.OpenFile(path.c_str(), true, nullptr, false, FILE_ON_DISK | FILE_ON_ZIP_ARCHIVE) ||
        file.getSize() != fi.m_dwFileSize)
        return {};
    auto p = reinterpret_cast<const uint8_t *>(file.getBuffer());
    if (Take(p, 4) != PLD2 || Take(p, 4) != Format || Take(p, 4) != SamplingRevision)
        return {};
    for (int i = 1; i < 5; ++i)
        if (Take(p, 4) != stamp[i])
            return {};
    if (Take(p, 4) != NodeCount)
        return {};
    const size_t spans = Take(p, 4);
    if (spans > MaxSpans)
        return {};
    uLongf size = uLongf(NodeCount * 16 + spans * SpanBytes);
    std::vector<uint8_t> payload(size);
    if (Inflate(payload.data(), &size, p, fi.m_dwFileSize - HeaderBytes) != Z_OK || size != payload.size())
        return {};
    DataPtr data = std::make_shared<RegionData>();
    p = payload.data();
    for (auto &c : data->nodes)
    {
        c.height = int16_t(Take(p, 2));
        c.water = int16_t(Take(p, 2));
        c.thickness = uint16_t(Take(p, 2));
        c.flags = *p++;
        c.lightAO = *p++;
        c.color = Take(p, 4);
        c.normalWaterCoverage = Take(p, 4);
        if (c.height < Empty || c.height > BlockConfig::MaxBlockY || c.water < Empty ||
            c.water > BlockConfig::MaxBlockY ||
            (c.height != Empty && c.thickness > c.height - BlockConfig::MinBlockY + 1))
            return {};
    }
    data->spans.reserve(spans);
    for (size_t i = 0; i < spans; ++i)
    {
        Span s;
        s.cell = uint16_t(Take(p, 2));
        s.mask = uint16_t(Take(p, 2));
        s.bottom = int16_t(Take(p, 2));
        s.top = int16_t(Take(p, 2));
        s.color = Take(p, 4);
        s.material = *p++;
        s.light = *p++;
        if (!s.mask || s.cell >= 16384 || !BlockConfig::IsBlockY(s.bottom) || !BlockConfig::IsBlockY(s.top) ||
            s.top < s.bottom || (!data->spans.empty() && data->spans.back().cell > s.cell))
            return {};
        data->spans.push_back(s);
    }
#ifndef EMSCRIPTEN_SINGLE_THREAD
    data->UpdateBounds();
#endif
    return data;
}

#ifdef EMSCRIPTEN_SINGLE_THREAD
bool ReadCompatibleSurface(const std::string &path, const Header &signature, std::vector<DistantSurface> &out, std::vector<DistantUnderlay> *under)
{
    if (ReadTile(path, signature, out))
        return true;
    auto data = ReadV2(path, signature);
    if (!data)
        return false;
    if (under) {
        auto append = [&](const Span &s) {
            if (!s.mask || (s.material & (Water|Lava))) return;
            const int cx=(s.cell % 128)*4, cz=(s.cell/128)*4;
            const auto &top = data->nodes[DistantTerrainCache::CellIndex(cx,cz,4)];
            if (s.top >= (std::max)(top.height,top.water)) return;
            const uint32_t color=(s.color & 0xffffffu) | (uint32_t(s.light*17) << 24);
            under->push_back({s.cell,s.mask,{s.top,uint16_t(s.top-s.bottom+1),color}});
        };
        // The forward renderer has room for three physical layers. Rejoin a
        // cap and its solid support at each of the two sampled offsets.
        Span last[2]{};
        for (const auto &s : data->spans) {
            for (int i=0; i<2; ++i) {
                const uint16_t bit = i ? 0x400u : 1u; // (2,2) at size four, (0,0) otherwise
                if (!(s.mask & bit)) continue;
                auto &prior = last[i];
                if (prior.mask && prior.cell == s.cell && prior.top + 1 == s.bottom &&
                    !prior.material && !prior.light && !s.material) {
                    prior.top = s.top;
                    prior.color = s.color;
                    prior.light = s.light;
                } else {
                    append(prior);
                    prior = s;
                    prior.mask = bit;
                }
            }
        }
        for (const auto &s : last) append(s);
        std::sort(under->begin(),under->end(),[](const DistantUnderlay &a,const DistantUnderlay &b) {
            return a.cell!=b.cell ? a.cell<b.cell : a.surface.height>b.surface.height;
        });
    }
    out.resize(data->nodes.size());
    for (size_t i = 0; i < out.size(); ++i)
    {
        const auto &c = data->nodes[i];
        bool water = c.water != Empty && c.water > c.height;
        out[i] = {water ? c.water : c.height, c.thickness, water ? 0xff6666ccu : c.color};
    }
    return true;
}
}
struct DistantTerrainCache::Impl
{
    struct Column {
        uint64_t region = 0, revision = 0;
        uint32_t position = 0;
        DistantLayers layers;
    };
    // One bounded cache per Web world. Source generation protects reused region slots.
    std::array<Column,8192> columns{};
};

const DistantLayers &DistantTerrainCache::ForwardSurfaces(BlockRegion &region, int x, int z)
{
    const uint32_t key=uint32_t(x)|(uint32_t(z)<<16);
    const uint32_t hash=(uint32_t(x>>1)*0x9e3779b9u)^(uint32_t(z>>1)*0x85ebca6bu);
    auto &cached=state->columns[hash>>19];
    const auto source=region.DistantSource(), revision=region.DistantRevision(x,z);
    if (cached.region==source && cached.revision==revision && cached.position==key)
        return cached.layers;
    cached={source,revision,key,{}};
    const int lx=x&511, lz=z&511, top=region.GetHighestBlock(lx,lz)->m_nMaxHeight;
    if (!BlockConfig::IsBlockY(top)) return cached.layers;
    const auto sections=region.GetColumnSections(lx>>4,lz>>4);
    int last=BlockConfig::MaxBlockY+2, index=-1;
    for (auto it=sections.rbegin(); it!=sections.rend(); ++it) {
        const int bottom=int(*it)*16;
        for (int y=(std::min)(bottom+15,top); y>=bottom; --y) {
            auto *block=region.GetBlock(lx,y,lz);
            if (!block) continue;
            auto *material=block->GetTemplate();
            if (material->GetRenderPass()!=BlockRenderPass_Opaque || material->IsMatchAttribute(BlockTemplate::batt_invisible)) continue;
            if (y!=last-1) {
                if (++index==int(cached.layers.size())) return cached.layers;
                const uint32_t color=(material->GetBlockColor(block->GetUserData())&0xffffffu) |
                    (uint32_t(material->GetTorchLight()*17)<<24);
                cached.layers[index]={int16_t(y),0,color};
            }
            ++cached.layers[index].thickness;
            last=y;
        }
    }
    return cached.layers;
}

void DistantTerrainCache::DiskUnderlays(int x,int z,DistantLayers &layers) const
{
    auto tile=underlays.find((x>>9)+(z>>9)*64);
    if (tile==underlays.end()) return;
    const auto &spans=tile->second;
    const uint16_t cell=uint16_t(((z&511)>>2)*128+((x&511)>>2));
    const uint16_t bit=uint16_t(1u<<((x&3)+4*(z&3)));
    const auto first=std::lower_bound(spans.begin(),spans.end(),cell,[](const DistantUnderlay &s,uint16_t id) {return s.cell<id;});
    size_t layer=1;
    for (auto s=first; s!=spans.end() && s->cell==cell && layer<layers.size(); ++s) {
        if ((s->mask & bit) && s->surface.height<layers[layer-1].height)
            layers[layer++]=s->surface;
    }
}

void DistantTerrainCache::RecordForwardDraws(int draws, int upload, int gpu)
{
    stats.gpu = gpu;
    stats.draws = draws;
    stats.upload = upload;
    stats.regions = sizeof(Impl);
    for (const auto &entry : underlays) stats.regions += int(entry.second.capacity()*sizeof(DistantUnderlay));
    for (const auto &entry : tiles) stats.regions += int(entry.second.capacity() * sizeof(DistantSurface));
}
#else
// Older PLD2 summaries carry the colour and light of the top block down
// the entire solid run. Keep those summaries drawable
// and resample only the affected local stacks when their source is resident.
// This scan runs on the disk worker, never for network summaries.
DataPtr PrepareLocalSummary(DataPtr data)
{
    auto candidate = [](int height, uint32_t color, uint8_t flags, uint8_t light) {
        if (flags || height <= 1)
            return false;
        // Color::convert16_32 repeats each RGB nibble. This is only a hint
        // for scheduling, the live template must confirm HasColorData().
        return light || (height >= 5 && !((color ^ (color >> 4)) & 0x000f0f0fu));
    };
    data->sampled.set();
    for (const auto &span : data->spans)
        if (candidate(span.top - span.bottom + 1, span.color, span.material, span.light))
            data->sampled.reset((span.cell % 128) / 4 + (span.cell / 128) / 4 * 32);
    for (int z = 0; z < RegionSize; z += MinCell)
        for (int x = 0; x < RegionSize; x += MinCell)
        {
            const auto &c = data->nodes[Index(x, z, MinCell)];
            if (candidate(c.thickness, c.color, c.flags, c.lightAO >> 4))
                data->sampled.reset(x / 16 + z / 16 * 32);
        }
    data->complete = data->sampled.all();
    return data;
}
DataPtr ReadRegion(const Paths &paths, int key)
{
    CParaFileInfo info;
    const auto raw = SourcePath(paths, info);
    if (raw.empty())
        return {};
    auto signature = TileHeader(key, info);
    if (paths.readOnly || info.m_mode == CParaFileInfo::ModeFileInZip)
        if (auto data = ReadV2(UserTile(raw), signature))
            return PrepareLocalSummary(data);
    if (auto data = ReadV2(raw + ".lod", signature))
        return PrepareLocalSummary(data);
    std::vector<DistantSurface> old;
    if (!ReadTile(raw + ".lod", signature, old))
        return {};
    auto data = std::make_shared<RegionData>();
    data->legacy = true;
    for (size_t i = 0; i < old.size(); ++i)
    {
        auto &c = data->nodes[i];
        c.height = old[i].height;
        c.color = old[i].color;
        c.thickness = old[i].thickness;
        if (c.height != Empty && !BlockConfig::IsBlockY(c.height))
            return {};
    }
    data->UpdateBounds();
    return data;
}
struct Ticket
{
    std::atomic<bool> valid{true};
};
void WriteRegion(const std::string &raw, bool userCache, const Header &signature, const RegionData &data,
                 const Ticket &ticket)
{
    std::vector<uint8_t> payload;
    payload.reserve(data.nodes.size() * 16 + data.spans.size() * SpanBytes);
    for (const auto &c : data.nodes)
    {
        Put(payload, c.height, 2);
        Put(payload, c.water, 2);
        Put(payload, c.thickness, 2);
        Put(payload, c.flags, 1);
        Put(payload, c.lightAO, 1);
        Put(payload, c.color, 4);
        Put(payload, c.normalWaterCoverage, 4);
    }
    for (const auto &s : data.spans)
    {
        Put(payload, s.cell, 2);
        Put(payload, s.mask, 2);
        Put(payload, s.bottom, 2);
        Put(payload, s.top, 2);
        Put(payload, s.color, 4);
        Put(payload, s.material, 1);
        Put(payload, s.light, 1);
    }
    std::vector<uint8_t> header;
    for (auto v : {PLD2, Format, SamplingRevision, signature[1], signature[2], signature[3], signature[4],
                   uint32_t(NodeCount), uint32_t(data.spans.size())})
        Put(header, v, 4);
    uLongf bytes = compressBound((uLong)payload.size());
    std::vector<uint8_t> compressed(bytes);
    if (!ticket.valid)
        return;
    ++workerDeflates;
    if (compress2(compressed.data(), &bytes, payload.data(), (uLong)payload.size(), Z_BEST_SPEED) != Z_OK)
        return;
    const std::string path = userCache ? UserTile(raw) : raw + ".lod";
    auto staging = path + "." + GenerateUniqueIDByTime() + ".writing";
    if (userCache)
        CParaFile::CreateDirectory(path.c_str());
    CParaFile file;
    if (!file.CreateNewFile(staging.c_str(), true))
        return;
    bool ok =
        file.write(header.data(), header.size()) == header.size() && file.write(compressed.data(), bytes) == bytes;
    file.close();
    // A brief sharing violation on Windows can block the rename after a successful save.
    // Retry only on the disk worker. A newer save or changed RAW invalidates this staging file.
#ifdef _WIN32
    constexpr int delays[] = {0, 4, 12, 28, 56};
#else
    constexpr int delays[] = {0};
#endif
    for (int delay : delays)
    {
        if (!ok || !ticket.valid)
            break;
        if (delay)
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        CParaFileInfo info;
        if (!RegionInfo(raw, info) || signature != TileHeader(signature[1], info) || !ticket.valid)
            break;
        if (CParaFile::MoveFile(staging.c_str(), path.c_str()))
            return;
    }
    CParaFile::DeleteFile(staging, false);
}
struct Worker
{
    struct Job
    {
        size_t bytes;
        std::function<void()> run;
    };
    std::mutex jobMutex;
    std::condition_variable ready;
    std::deque<Job> queue;
    std::thread thread;
    size_t pendingBytes = 0;
    bool stopping = false;
    void DiscardQueued()
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        for (const auto &job : queue)
            pendingBytes -= job.bytes;
        queue.clear();
    }
    ~Worker()
    {
        {
            std::lock_guard<std::mutex> l(this->jobMutex);
            stopping = true;
            queue.clear();
        }
        ready.notify_all();
        if (thread.joinable())
            thread.join();
    }
    template <class F> auto Push(size_t bytes, F fn, bool front = false) -> std::future<decltype(fn())>
    {
        using Task = std::packaged_task<decltype(fn())()>;
        auto task = std::make_shared<Task>(std::move(fn));
        std::lock_guard<std::mutex> l(this->jobMutex);
        if (queue.size() >= 192 || pendingBytes + bytes > QueueBudget)
            return {};
        if (!thread.joinable())
            thread = std::thread([this] {
                for (;;)
                {
                    Job job;
                    {
                        std::unique_lock<std::mutex> lock(this->jobMutex);
                        ready.wait(lock, [&] { return stopping || !queue.empty(); });
                        if (stopping)
                            return;
                        job = std::move(this->queue.front());
                        this->queue.pop_front();
                    }
                    job.run();
                    {
                        std::lock_guard<std::mutex> lock(this->jobMutex);
                        pendingBytes -= job.bytes;
                    }
                }
            });
        Job job{bytes, [task] { (*task)(); }};
        if (front)
            queue.push_front(std::move(job));
        else
            queue.push_back(std::move(job));
        pendingBytes += bytes;
        ready.notify_one();
        return task->get_future();
    }
};
template <class T> bool Ready(std::future<T> &f)
{
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
struct RegionSlot
{
    DataPtr data;
    std::future<DataPtr> disk, live;
    std::shared_ptr<Ticket> ticket;
    bool requested = false, replacingSummary = false, refiningMaterials = false;
    uint64_t last = 0;
};
struct TerrainCandidate
{
    int x, z;
    float distance;
};
constexpr int RegionsPerAxis = 64;
struct GpuBuffer
{
    IRHIBuffer *handle = nullptr;
    ~GpuBuffer()
    {
        if (handle)
            handle->ReleaseRHIResource();
    }
};
using Buffers = std::vector<std::shared_ptr<GpuBuffer>>;
size_t BufferBytes(const Buffers &buffers)
{
    size_t bytes = 0;
    for (const auto &b : buffers)
        bytes += b->handle->GetSize();
    return bytes;
}
struct ResidentMesh
{
    uint64_t key = 0;
    int minY = 0, maxY = 0, minEye = 0, maxEye = -1;
    Buffers buffers;
    bool Matches(uint64_t wanted, int eye) const
    {
        return key == wanted && eye >= minEye && eye <= maxEye;
    }
};
struct Patch
{
    uint64_t last = 0, target = 0;
    uint64_t residentSource = 0, targetSource = 0;
    std::future<Mesh> building;
    Mesh pending;
    Buffers uploading;
    ResidentMesh current;
    std::deque<ResidentMesh> history;
    uint32_t offset = 0;
    void Publish(size_t &gpu)
    {
        // A new region snapshot (including border samples) invalidates all old
        // view variants. Keep the previous mesh drawable until its replacement
        // is complete, then retire it instead of retaining it for a camera turn.
        if (residentSource != targetSource)
        {
            for (const auto &old : history)
                gpu -= BufferBytes(old.buffers);
            history.clear();
        }
        if (residentSource == targetSource && !current.buffers.empty() && !pending.vertices.empty())
            history.push_front(std::move(current));
        else
            gpu -= BufferBytes(current.buffers);
        if (history.size() > 7)
        {
            gpu -= BufferBytes(history.back().buffers);
            history.pop_back();
        }
        current = {target, pending.minY, pending.maxY, pending.minEye, pending.maxEye, std::move(uploading)};
        residentSource = targetSource;
        pending = {};
        offset = 0;
    }
    size_t Bytes() const
    {
        size_t bytes = BufferBytes(current.buffers) + BufferBytes(uploading);
        for (const auto &old : history)
            bytes += BufferBytes(old.buffers);
        return bytes;
    }
};
}

struct DistantTerrainCache::Impl
{
    Worker worker;

    std::unordered_map<int, RegionSlot> regions;
    std::unordered_map<int, Patch> patches;
    // Each region appears at most once per view, so the region scan never needs to grow its storage.
    std::array<TerrainCandidate, RegionsPerAxis * RegionsPerAxis> regionCandidates;
    std::vector<TerrainCandidate> patchCandidates;
    uint64_t frame = 0;
    int engineFrame = -1;
    uint64_t diskSequence = 0;
    void Build(CBlockWorld &world, BlockRegion &region, const std::string &explicitRaw, bool persist)
    {
        const int rx = region.GetRegionX(), rz = region.GetRegionZ(), key = rz * 64 + rx;
        auto &slot = regions[key];
        if (slot.ticket)
            slot.ticket->valid = false;
        auto ticket = std::make_shared<Ticket>();
        auto prior = slot.data;
        auto snapshot = Capture(region, prior.get(), world.IsRemote());
        auto paths = FilePaths(world, rx, rz);
        const size_t cost = snapshot.bytes + sizeof(Snapshot);
        slot.ticket = ticket;
        slot.live = worker.Push(
            cost,
            [prior, ticket, snapshot = std::move(snapshot), paths, explicitRaw, persist, key]() -> DataPtr {
                if (!ticket->valid)
                    return {};
                CParaFileInfo info;
                std::string raw;
                Header signature{};
                // External snapshots can roll back while this job runs. Keep their
                // RAW files and sidecars out of the worker's disk I/O.
                if (persist && (explicitRaw.empty() || explicitRaw == paths.temp || explicitRaw == paths.saved))
                {
                    raw = explicitRaw.empty() ? SourcePath(paths, info) : explicitRaw;
                    if (!raw.empty() && RegionInfo(raw, info))
                        signature = TileHeader(key, info);
                    else
                        raw.clear();
                }
                auto data = Aggregate(snapshot, prior.get());
                if (!raw.empty() && data->complete && ticket->valid)
                    WriteRegion(raw, paths.readOnly || info.m_mode == CParaFileInfo::ModeFileInZip, signature, *data,
                                *ticket);
                return data;
            },
            !explicitRaw.empty());
    }
};
#endif

DistantTerrainCache::DistantTerrainCache() : state(new Impl)
{
}
DistantTerrainCache::~DistantTerrainCache() = default;
void DistantTerrainCache::Clear()
{
#ifndef EMSCRIPTEN_SINGLE_THREAD
    for (auto &entry : state->regions)
        if (entry.second.ticket)
            entry.second.ticket->valid = false;
    state->worker.DiscardQueued();
    state->regions.clear();
    state->patches.clear();
    std::vector<TerrainCandidate>().swap(state->patchCandidates);
#endif
#ifdef EMSCRIPTEN_SINGLE_THREAD
    ++forwardGeneration;
    underlays.clear();
#endif
    tiles.clear();
    stats = {};
}
namespace {
bool SummaryStamp(const std::string& path,int key,Header& result)
{
    CParaFile file;
    if (!file.OpenFile(path.c_str(),true,nullptr,false,FILE_ON_DISK | FILE_ON_ZIP_ARCHIVE) ||
        file.getSize()<HeaderBytes || file.getSize()>HeaderBytes+compressBound(NodeCount*16+MaxSpans*SpanBytes))
        return false;
    const auto* p=reinterpret_cast<const uint8_t*>(file.getBuffer());
    if (Take(p,4)!=PLD2 || Take(p,4)!=Format || Take(p,4)!=SamplingRevision) return false;
    result[0]=0x31444c50u;
    for(int i=1;i<5;++i) result[i]=Take(p,4);
    return result[1]==unsigned(key) && Take(p,4)==NodeCount && Take(p,4)<=MaxSpans;
}
}
std::string DistantTerrainCache::PublishedSummary(CBlockWorld& world,int rx,int rz)
{
    if (world.IsRemote() || rx<0 || rx>=64 || rz<0 || rz>=64) return {};
    auto* region=world.GetRegion(rx,rz);
    if (region && (region->IsLocked() || region->IsModified())) return {};
    CParaFileInfo info;
    const auto raw=RegionPath(world,rx,rz,info);
    if (raw.empty()) return {};
    const int key=rx+rz*64;
    Header actual;
    const auto expected=TileHeader(key,info);
    for (const auto& path : {raw+".lod",UserTile(raw)})
        if (SummaryStamp(path,key,actual) && actual==expected) return path;
    return {};
}
void DistantTerrainCache::SetRemoteSummary(CBlockWorld& world,int rx,int rz,const std::string& path)
{
    if (!world.IsRemote() || rx<0 || rx>=64 || rz<0 || rz>=64) return;
    const int key=rx+rz*64;
    if(path.empty()) {
#ifdef EMSCRIPTEN_SINGLE_THREAD
        ++forwardGeneration;
        tiles.erase(key);underlays.erase(key);
#else
        state->regions.erase(key);
        for(int z=rz*8;z<(rz+1)*8;++z) for(int x=rx*8;x<(rx+1)*8;++x) state->patches.erase(x+z*512);
#endif
        return;
    }
    Header stamp;
    if (!SummaryStamp(path,key,stamp)) return;
#ifdef EMSCRIPTEN_SINGLE_THREAD
    std::vector<DistantSurface> result;
    std::vector<DistantUnderlay> under;
    if (ReadCompatibleSurface(path,stamp,result,&under)) {
        ++forwardGeneration;
        tiles[key]=std::move(result); underlays[key]=std::move(under);
    }
#else
    auto& slot=state->regions[key];
    if(slot.ticket) slot.ticket->valid=false;
    slot.live={};
    slot.disk=state->worker.Push(0,[path,stamp]{return ReadV2(path,stamp);});
    slot.replacingSummary=slot.disk.valid();
    slot.requested=slot.replacingSummary;
#endif
}

void DistantTerrainCache::ReleaseGraphics()
{
#ifndef EMSCRIPTEN_SINGLE_THREAD
    state->patches.clear();
#endif
}
#ifndef EMSCRIPTEN_SINGLE_THREAD
void DistantTerrainCache::Save(CBlockWorld &world, BlockRegion &region, const std::string &rawPath)
{
    if (region.IsLocked() || region.IsModified() || world.IsRemote())
        return;
    // On load let a valid PLD1/PLD2 become visible first; build live pixels on demand.
    if (rawPath.empty())
        return;
    state->Build(world, region, rawPath, true);
}
#endif

#ifndef EMSCRIPTEN_SINGLE_THREAD
std::vector<DistantTerrainCache::Draw> DistantTerrainCache::Prepare(BlockWorldClient &world, CBaseCamera &camera,
                                                                    int radius, bool shadeInShader, bool reducedDetail)
{
    drawingThread.store(CurrentThreadKey(), std::memory_order_relaxed);
    auto &s = *state;
    const int renderFrame = CGlobals::GetSceneState()->GetRenderFrameCount();
    bool first = s.engineFrame != renderFrame;
    if (first)
    {
        ++s.frame;
        s.engineFrame = renderFrame;
        stats.upload = 0;
    }
    Vector3 eye = camera.GetEyePosition();
    eye.y -= world.GetVerticalOffset();
    eye *= float(world.GetCoordinates().inverse);
    auto *scene = CGlobals::GetScene();
    auto origin = scene->GetRenderOrigin();
    const float scale = world.GetCoordinates().BlockSize();
    auto visible = [&](int x, int z, int size, int minY, int maxY) {
        const auto &f = *camera.GetFrustum();
        for (int i = 0; i < 5; ++i)
        {
            int m = f.nVertexLUT[i];
            Vector3 corner(((m & 1) ? x : x + size) * scale,
                           world.GetVerticalOffset() + ((m & 2) ? minY : maxY) * scale,
                           ((m & 4) ? z : z + size) * scale);
            if (f.planeFrustum[i].PlaneDotCoord(corner - origin) < 0)
                return false;
        }
        return true;
    };
    auto byDistance = [](const TerrainCandidate &a, const TerrainCandidate &b) { return a.distance < b.distance; };
    auto distance = [&](int x, int z, int size) {
        float dx = (std::max)(std::abs(float(x) + size * 0.5f - eye.x) - size * 0.5f, 0.f);
        float dz = (std::max)(std::abs(float(z) + size * 0.5f - eye.z) - size * 0.5f, 0.f);
        return std::sqrt(dx * dx + dz * dz);
    };
    auto &regions = s.regionCandidates;
    auto regionsEnd = regions.begin();
    auto &patches = s.patchCandidates;
    patches.clear();
    const int lastZ = (std::min)(RegionsPerAxis - 1, (int(eye.z) + radius) >> 9);
    const int lastX = (std::min)(RegionsPerAxis - 1, (int(eye.x) + radius) >> 9);
    for (int rz = (std::max)(0, (int(eye.z) - radius) >> 9); rz <= lastZ; ++rz)
        for (int rx = (std::max)(0, (int(eye.x) - radius) >> 9); rx <= lastX; ++rx)
        {
            int x = rx * 512, z = rz * 512;
            float d = distance(x, z, 512);
            if (d <= radius && visible(x, z, 512, BlockConfig::MinBlockY, BlockConfig::MaxBlockY + 1))
                *regionsEnd++ = {x, z, d};
        }
    std::sort(regions.begin(), regionsEnd, byDistance);
    std::unordered_map<int, DataPtr> visibleData;
    size_t regionBytes = 0;
    {
        Scoped_ReadLock<BlockReadWriteLock> worldLock(world.GetReadWriteLock());
        // Retire completed work even for regions that left the frustum during I/O.
        for (auto &e : s.regions)
        {
            auto &slot = e.second;
            auto *region = world.GetRegion(e.first & 63, e.first >> 6);
            if (Ready(slot.disk))
            {
                auto value = slot.disk.get();
                if (value && (!slot.data || slot.replacingSummary))
                {
                    if (!value->legacy && region && !region->IsLocked() && !region->IsModified())
                    {
                        value->source = region->DistantSource();
                        value->revisions = region->DistantRevisions();
                        slot.refiningMaterials = !value->complete;
                        if (value->complete)
                            value->sampled.set();
                        for (int i = 0; i < 1024; ++i)
                            value->stackRevision[i] = value->revisions[(i % 32) / 4 + ((i / 32) / 4) * 8];
                    }
                    if (!value->source)
                        value->source = (uint64_t(1) << 63) | ++s.diskSequence;
                    slot.data = value;
                    if (value->legacy)
                        ++stats.legacy;
                }
            }
            if (!slot.disk.valid()) slot.replacingSummary = false;
            if (Ready(slot.live))
            {
                auto value = slot.live.get();
                if (value && slot.ticket && slot.ticket->valid &&
                    (!region || (!region->IsLocked() && value->source == region->DistantSource() &&
                                 value->revisions == region->DistantRevisions())))
                {
                    slot.data = value;
                    if (value->complete)
                        slot.refiningMaterials = false;
                    ++stats.completed;
                }
            }
            if (slot.data)
                regionBytes += slot.data->Bytes();
        }
        int reads = 0, captures = 0;
        size_t reserved = 0;

        for (auto it = regions.begin(); it != regionsEnd; ++it)
        {
            const auto &area = *it;
            const int rx = area.x >> 9, rz = area.z >> 9, key = rx + rz * 64;
            auto &slot = s.regions[key];
            slot.last = s.frame;
            const size_t cost = slot.data ? slot.data->Bytes() : NodeCount * sizeof(Cell);
            if (reserved + cost > RegionBudget)
            {
                slot.last = 0;
                continue;
            }
            reserved += cost;
            if (!slot.requested && reads < 8 && first)
            {
                if (!world.IsRemote())
                {
                    auto paths = FilePaths(world, rx, rz);
                    slot.disk = s.worker.Push(0, [paths, key] { return ReadRegion(paths, key); });
                }
                slot.requested = world.IsRemote() || slot.disk.valid();
                ++reads;
            }
            auto *region = world.GetRegion(rx, rz);
            if (first && captures < 1 && slot.requested && !slot.disk.valid() && !slot.live.valid() && region &&
                !region->IsLocked())
            {
                bool need = !slot.data || slot.data->legacy || !slot.data->complete;
                if (!need)
                    need = slot.data->source != region->DistantSource() ||
                           slot.data->revisions != region->DistantRevisions();
                if (need)
                {
                    // Reading a valid old cache must not rewrite it just to improve its shading.
                    if (slot.refiningMaterials && (slot.data->source != region->DistantSource() ||
                                                  slot.data->revisions != region->DistantRevisions()))
                        slot.refiningMaterials = false;
                    s.Build(world, *region, {}, !world.IsRemote() && !region->IsModified() && !slot.refiningMaterials);
                    ++captures;
                }
            }
            if (!slot.data)
                continue;
            for (int p = 0; p < 64; ++p)
            {
                int x = area.x + (p % 8) * 64, z = area.z + (p / 8) * 64;
                auto &c = slot.data->nodes[Index(x, z, 64)];
                if (c.height == Empty && c.water == Empty)
                {
                    // An edit can remove the last cell in a previously resident patch.
                    s.patches.erase((x >> 6) + (z >> 6) * 512);
                    continue;
                }
                float d = distance(x, z, 64);
                const auto &bounds = slot.data->bounds[p];
                if (d <= radius && bounds.minY < bounds.maxY && visible(x, z, 64, bounds.minY, bounds.maxY))
                    patches.push_back({x, z, d});
            }
        }
        for (auto it = s.regions.begin(); it != s.regions.end();)
        {
            auto &slot = it->second;
            if (slot.last != s.frame && ((!slot.data && slot.last + 1800 < s.frame) || regionBytes > RegionBudget))
            {
                if (slot.ticket)
                    slot.ticket->valid = false;
                if (slot.data)
                    regionBytes -= slot.data->Bytes();
                it = s.regions.erase(it);
            }
            else
                ++it;
        }
        // Snapshot each retained region just once, including borders outside the frustum.
        visibleData.reserve(s.regions.size());
        for (const auto &e : s.regions)
            if (e.second.data)
                visibleData.emplace(e.first, e.second.data);
    } // The worker, allocator, graphics device and mesh upload use no world lock.
    std::sort(patches.begin(), patches.end(), byDistance);
    const float nearRadius = float(world.GetRenderDist());
    const float cut = nearRadius - (shadeInShader ? OverlapWidth(nearRadius) : 0.f);
    // Prime just two jobs at the visible edge on an empty layered view. Moving
    // the whole ring ahead of nearby tiles delays completion of the new view.
    if (shadeInShader && !world.IsRemote() && !stats.draws && cut > PatchSize)
    {
        const auto edge = std::lower_bound(patches.begin(), patches.end(), cut - PatchSize * 0.5f,
                                           [](const TerrainCandidate &c, float d) { return c.distance < d; });
        if (edge != patches.end() && edge->distance < nearRadius + PatchSize)
            std::rotate(patches.begin(), edge, edge + (std::min)(2, int(patches.end() - edge)));
    }
    std::vector<Uint16x3> occupied;
    auto &nearBuilder = ChunkVertexBuilderManager::GetInstance();
    int bytesLeft = first ? (std::max)(0, (std::min)(524288, nearBuilder.GetMaxBytesToUploadPerTick() -
                                                                 nearBuilder.LastUploadBytes()))
                          : 0;
    int uploads =
        first ? (std::max)(0, (std::min)(4, nearBuilder.GetMaxChunksToUploadPerTick() - nearBuilder.LastUploadCount()))
              : 0;
    size_t gpu = 0;
    int inFlight = 0;
    constexpr int maxJobs = 12;
    auto releasePending = [&](Patch &p) {
        gpu -= BufferBytes(p.uploading);
        p.uploading.clear();
        p.pending = {};
        p.offset = 0;
        p.building = {};
    };
    for (auto &pair : s.patches)
    {
        auto &p = pair.second;
        gpu += p.Bytes();
        inFlight += p.building.valid() || !p.pending.vertices.empty();
    }
    // A sudden turn can put every finished job behind the camera. Free slots
    // before scheduling the new view, without discarding the resident mesh.
    if (first && inFlight >= maxJobs)
        for (auto &entry : s.patches)
        {
            auto &p = entry.second;
            if (p.pending.vertices.empty() && !Ready(p.building))
                continue;
            const int x = (entry.first % 512) * PatchSize, z = (entry.first / 512) * PatchSize;
            auto region = visibleData.find((x >> 9) + (z >> 9) * 64);
            if (region != visibleData.end())
            {
                const auto &b = region->second->bounds[((x & 511) >> 6) + ((z & 511) >> 6) * 8];
                if (distance(x, z, PatchSize) <= radius && visible(x, z, PatchSize, b.minY, b.maxY))
                    continue;
            }
            releasePending(p);
            if (--inFlight <= maxJobs - 4)
                break;
        }
    std::vector<Draw> draws;
    const auto fog = scene->GetFogColor();
    const float light = 0.25f + 0.75f * Math::Clamp(world.GetSunIntensity(), 0.f, 1.f);
    const auto ahead = camera.GetWorldAhead();
    for (const auto &c : patches)
    {
        int regionKey = (c.x >> 9) + (c.z >> 9) * 64, patchKey = (c.x >> 6) + (c.z >> 6) * 512;
        const auto &data = visibleData.at(regionKey);
        int px = c.x & 511, pz = c.z & 511, pi = px / 64 + (pz / 64) * 8;
        const auto &bounds = data->bounds[pi];
        auto farthestDepth = [&](int minY, int maxY) {
            const Vector3 corner(float(ahead.x > 0 ? c.x + 64 : c.x), float(ahead.y > 0 ? maxY : minY),
                                 float(ahead.z > 0 ? c.z + 64 : c.z));
            return (corner - eye).dotProduct(ahead);
        };
        // Leave one column of prefetch margin when moving. Hidden patches should
        // not consume the first mesh jobs and uploads needed at the visible edge.
        if (shadeInShader && !world.IsRemote() && c.distance < nearRadius &&
            farthestDepth(bounds.minY, bounds.maxY) < cut - 16.f &&
            world.GetDistantPatchCoverage(camera, c.x, c.z, bounds.minY, bounds.maxY, occupied) == 0xffff)
            continue;
        auto &p = s.patches[patchKey];
        p.last = s.frame;
        // Query the matching four-block boundary samples, even across a Region.
        std::array<DataPtr, 4> neighbors{};
        int rx = c.x >> 9, rz = c.z >> 9;
        int ids[] = {px == 0 && rx > 0 ? regionKey - 1 : -1, px == 448 && rx < 63 ? regionKey + 1 : -1,
                     pz == 0 && rz > 0 ? regionKey - 64 : -1, pz == 448 && rz < 63 ? regionKey + 64 : -1};
        for (int i = 0; i < 4; ++i)
        {
            if (ids[i] < 0) continue;
            auto found = visibleData.find(ids[i]);
            if (found != visibleData.end())
                neighbors[i] = found->second;
        }
        const auto &node = data->nodes[Index(px, pz, 64)];
        float midY = (std::max)(node.height, node.water);
        int q = (camera.IsPerspectiveView() ? (eye.x < c.x + 32) : (ahead.x > 0)) ? 1 : 0;
        if (camera.IsPerspectiveView() ? (eye.z < c.z + 32) : (ahead.z > 0))
            q |= 2;
        if (camera.IsPerspectiveView() ? eye.y < midY : ahead.y > 0)
            q |= 4;
        int eyeHeight = camera.IsPerspectiveView()
                            ? int(std::floor(eye.y / 4.f)) * 4
                            : ((q & 4) ? BlockConfig::MinBlockY - 1 : BlockConfig::MaxBlockY + 1);

        int step = c.distance < 384 ? 4 : c.distance < 896 ? 8 : c.distance < 2048 ? 16 : 32;
        if (reducedDetail && c.distance > 224) step = (std::min)(32, step * 2);
        float haze = !shadeInShader && scene->IsFogEnabled() ? Math::Clamp((c.distance / radius - 0.5f) * 1.8f, 0.f, 1.f) : 0.f;
        int lightBin = shadeInShader ? 16 : int(light * 16 + .5f), hazeBin = int(haze * 16 + .5f);
        uint64_t target = 1469598103934665603ull;
        auto mix = [&](uint64_t v) { target = (target ^ v) * 1099511628211ull; };
        mix(data->source);
        mix(data->legacy);
        mix(data->revisions[pi]);
        mix(data->meshRevision[pi]);
        const int adjacent[] = {px ? pi - 1 : pi + 7, px < 448 ? pi + 1 : pi - 7, pz ? pi - 8 : pi + 56,
                                pz < 448 ? pi + 8 : pi - 56};
        const bool local[] = {px != 0, px != 448, pz != 0, pz != 448};
        for (int i = 0; i < 4; ++i)
        {
            const auto &other = local[i] ? data : neighbors[i];
            if (other)
            {
                mix(other->source);
                mix(other->revisions[adjacent[i]]);
                mix(other->meshRevision[adjacent[i]]);
            }
        }
        const uint64_t sourceKey = target;
        mix(step);
        mix(q & 3);
        mix(lightBin);
        mix(shadeInShader);
        mix(hazeBin);
        if (hazeBin)
            mix((uint32_t)fog & 0x00f8f8f8u);
        if (!p.current.Matches(target, eyeHeight))
        {
            auto hit = std::find_if(p.history.begin(), p.history.end(),
                                    [&](const ResidentMesh &m) { return m.Matches(target, eyeHeight); });
            if (hit != p.history.end())
                std::swap(*hit, p.current);
        }
        bool resident = p.current.Matches(target, eyeHeight);
        if (Ready(p.building))
        {
            Mesh next = p.building.get();
            --inFlight;
            if (!resident && (p.current.buffers.empty() ||
                              (p.target == target && eyeHeight >= next.minEye && eyeHeight <= next.maxEye)))
            {
                p.pending = std::move(next);
                if (p.pending.vertices.empty())
                {
                    p.Publish(gpu);
                    resident = p.current.Matches(target, eyeHeight);
                }
                else
                    ++inFlight;
            }
        }
        if (resident && !p.pending.vertices.empty())
        {
            --inFlight;
            releasePending(p);
        }
        if (first && !resident && !p.building.valid() && p.pending.vertices.empty() && inFlight < maxJobs)
        {
            p.building = s.worker.Push(0, [data, neighbors, px, pz, step, q, eyeHeight, lightBin, hazeBin, fog, shadeInShader] {
                auto mesh = BuildMesh(*data, px, pz, step, q, eyeHeight, neighbors);
                float haze = hazeBin / 16.f, bright = lightBin / 16.f;
                for (auto &v : mesh.vertices)
                {
                    float emission = float((v.attributes >> 20) & 15) / 15.f;
                    float ao = 0.75f + 0.25f * float((v.attributes >> 16) & 15) / 15.f;
                    // S0_POS_COLOR has one free byte: low four bits are light, 16 water, 32 foliage.
                    const unsigned flags = v.attributes >> 24;
                    const unsigned material = ((v.attributes >> 20) & 15) | (flags & Water ? 16 : flags & Foliage ? 32 : 0);
                    v.color = (LinearColor(v.color) * ((std::max)(emission, bright * ao) * (1 - haze)) + fog * haze)
                                  .CopyWithNewOpacity(shadeInShader ? float(material) / 255.f : 1.f);
                }
                return mesh;
            });
            p.target = target;
            p.targetSource = sourceKey;
            if (p.building.valid())
                ++inFlight;
        }
        if (!p.pending.vertices.empty() && bytesLeft >= int(sizeof(Vertex) * 3) && uploads > 0)
        {
            auto &v = p.pending.vertices;
            unsigned count = (std::min)({unsigned(v.size() - p.offset), unsigned(bytesLeft / sizeof(Vertex)),
                                         unsigned(65536 / sizeof(Vertex))});
            count -= count % 3;
            const unsigned bytes = count * sizeof(Vertex);
            if (bytes && gpu + bytes <= MeshBudget)
            {
                auto *handle = CGlobals::GetRenderDevice()->CreateBuffer(
                    bytes, false, ERHIBufferUsage::Static | ERHIBufferUsage::WriteOnly, v.data() + p.offset);
                if (handle)
                {
                    auto b = std::make_shared<GpuBuffer>();
                    b->handle = handle;
                    p.uploading.push_back(b);
                    bytesLeft -= bytes;
                    gpu += bytes;
                    stats.upload += bytes;
                    --uploads;
                    p.offset += count;
                    if (p.offset == v.size())
                    {
                        --inFlight;
                        p.Publish(gpu);
                    }
                }
            }
        }
        if (p.current.buffers.empty() || !visible(c.x, c.z, 64, p.current.minY, p.current.maxY))
            continue;
        const float dy = (std::max)({float(p.current.minY) - eye.y, eye.y - float(p.current.maxY), 0.f});
        if (c.distance * c.distance + dy * dy > float(radius) * radius)
            continue;
        uint16_t coverage = 0;
        if (c.distance < nearRadius)
        {
            coverage = world.GetDistantPatchCoverage(camera, c.x, c.z, p.current.minY, p.current.maxY, occupied);
            // c.distance is the nearest point. A patch can straddle the handoff even when the eye is inside it.
            if (coverage == 0xffff && farthestDepth(p.current.minY, p.current.maxY) < cut)
                continue;
        }
        // Reverse the traversal after collection so more distant patches paint first.
        for (auto it = p.current.buffers.rbegin(); it != p.current.buffers.rend(); ++it)
            draws.push_back({(*it)->handle, int((*it)->handle->GetSize() / sizeof(Vertex)), c.x, c.z, coverage});
    }
    std::reverse(draws.begin(), draws.end());
    // Evict for memory pressure rather than invalidating static buffers on every turn.
    if (gpu > MeshBudget * 3 / 4)
    {
        for (auto &entry : s.patches)
        {
            auto &history = entry.second.history;
            while (!history.empty() && gpu > MeshBudget * 3 / 4)
            {
                gpu -= BufferBytes(history.back().buffers);
                history.pop_back();
            }
        }
    }
    for (auto it = s.patches.begin(); it != s.patches.end();)
    {
        auto &p = it->second;
        // After a turn, reclaim finished off-screen work only under queue pressure.
        // Keep resident meshes for a quick return and leave running jobs alone.
        const bool reclaim = inFlight >= maxJobs && p.last + 2 < s.frame &&
                             (!p.pending.vertices.empty() || Ready(p.building));
        if ((p.last + 90 < s.frame || reclaim) && (!p.pending.vertices.empty() || p.building.valid()))
            releasePending(p);
        if (p.last != s.frame && (gpu > MeshBudget * 3 / 4 || (p.current.buffers.empty() && p.last + 120 < s.frame)))
        {
            gpu -= p.Bytes();
            it = s.patches.erase(it);
        }
        else
            ++it;
    }

    stats.gpu = int(gpu);
    stats.regions = int(regionBytes);
    stats.draws = int(draws.size());
    stats.fileReads = renderFileReads;
    stats.inflates = renderInflates;
    stats.workerReads = workerFileReads;
    stats.workerInflates = workerInflates;
    stats.workerDeflates = workerDeflates;
    return draws;
}
#endif
