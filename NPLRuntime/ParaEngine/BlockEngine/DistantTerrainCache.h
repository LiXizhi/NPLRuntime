#pragma once
#include "BlockConfig.h"
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ParaEngine
{
class BlockRegion;
class CBlockWorld;
class BlockWorldClient;
class CBaseCamera;
class IRHIBuffer;
struct DistantSurface
{
    int16_t height = BlockConfig::MinBlockY - 1;
    uint16_t thickness = 0;
    uint32_t color = 0;
};
#ifdef EMSCRIPTEN_SINGLE_THREAD
struct DistantUnderlay {
    uint16_t cell, mask;
    DistantSurface surface;
};
using DistantLayers = std::array<DistantSurface,3>;
#endif
class DistantTerrainCache
{
  public:
    static constexpr int MinCell = 4;
    DistantTerrainCache();
    ~DistantTerrainCache();
    static size_t CellIndex(int x, int z, int size);
    static DistantSurface ReadSurface(BlockRegion &region, int x, int z);
    const std::vector<DistantSurface> &GetTile(CBlockWorld &world, int rx, int rz);
    void Save(CBlockWorld &world, BlockRegion &region, const std::string &rawPath);
    void Trim(int rx, int rz, int radius);
    void Clear();
    void ReleaseGraphics();
    static std::string PublishedSummary(CBlockWorld& world, int rx, int rz);
    void SetRemoteSummary(CBlockWorld& world, int rx, int rz, const std::string& path);
#ifdef EMSCRIPTEN_SINGLE_THREAD
    const DistantLayers &ForwardSurfaces(BlockRegion &region, int x, int z);
    void DiskUnderlays(int x, int z, DistantLayers &layers) const;
    void RecordForwardDraws(int draws, int upload, int gpu = 0);
    void InvalidateForwardMesh() { ++forwardGeneration; }
    uint64_t ForwardGeneration() const { return forwardGeneration; }
#endif

    static float OverlapWidth(float radius) { return radius < 96.f ? radius * 0.25f : 24.f; }
    struct Draw
    {
        IRHIBuffer *buffer;
        int vertices, x, z;
        uint16_t nearCoverage;
    };
    std::vector<Draw> Prepare(BlockWorldClient &world, CBaseCamera &camera, int radius, bool shadeInShader = false, bool reducedDetail = false);
    struct Stats
    {
        int upload = 0, gpu = 0, regions = 0, draws = 0, completed = 0, legacy = 0, fileReads = 0, inflates = 0,
            workerReads = 0, workerInflates = 0, workerDeflates = 0;
    };
    const Stats &GetStats() const
    {
        return stats;
    }

  private:
    struct Impl;
    std::unique_ptr<Impl> state;
    Stats stats;
#ifdef EMSCRIPTEN_SINGLE_THREAD
    uint64_t forwardGeneration = 0;
    std::unordered_map<int,std::vector<DistantUnderlay>> underlays;
#endif
    // PLD1 reader used by the original single-thread Web rendering path.
    std::unordered_map<int, std::vector<DistantSurface>> tiles;
};
} // namespace ParaEngine
