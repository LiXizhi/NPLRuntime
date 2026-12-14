#pragma once
#include "BlockConfig.h"
#include <array>
#include <bitset>
#include <cstdint>
#include <memory>
#include <vector>

namespace ParaEngine
{
class BlockRegion;
namespace DistantLOD
{
constexpr int RegionSize = 512, PatchSize = 64, MinCell = 4;
constexpr int NodeCount = 21845, Empty = BlockConfig::MinBlockY - 1;
enum Material : uint8_t
{
    Water = 1,
    Foliage = 2,
    Lava = 4,
    Detailed = 8
};
struct Cell
{
    int16_t height = Empty, water = Empty;
    uint16_t thickness = 0;
    uint8_t flags = 0, lightAO = 15;
    uint32_t color = 0, normalWaterCoverage = 0;
};
static_assert(sizeof(Cell) == 16);
struct Span
{
    uint16_t cell, mask; // 4x4 subcolumns, x varies first
    int16_t bottom, top;
    uint32_t color;
    uint8_t material, light;
};
struct RegionData
{
    struct Bounds
    {
        int minY = BlockConfig::MaxBlockY + 1, maxY = Empty;
    };
    std::vector<Cell> nodes = std::vector<Cell>(NodeCount);
    std::vector<Span> spans;
    std::array<uint64_t, 64> revisions{};
    uint64_t source = 0;
    // Runtime-only progress for incremental, immutable source snapshots.
    std::bitset<1024> sampled;
    std::array<uint64_t, 1024> stackRevision{};
    std::array<uint64_t, 64> meshRevision{};
    // Conservative bounds of every mesh resolution. Derived on the worker, never serialized.
    std::array<Bounds, 64> bounds{};
    void UpdateBounds();
    bool complete = true, legacy = false;
    size_t Bytes() const
    {
        return nodes.capacity() * sizeof(Cell) + spans.capacity() * sizeof(Span) + sizeof(RegionData);
    }
};
struct SurfaceMaterial
{
    uint32_t color;
    uint8_t flags, light;
    bool tinted = false; // Snapshot only. Do not infer block type from a map colour.
};
struct Section
{
    int16_t x, y, z;
    std::vector<int16_t> indices;
    std::vector<SurfaceMaterial> palette;
};
struct Snapshot
{
    uint64_t source = 0;
    std::array<uint64_t, 64> revisions{};
    std::array<bool, 64> changed{};
    std::vector<Section> sections;
    std::bitset<1024> selected, available;
    bool complete = true;
    size_t bytes = 0;
};
size_t Index(int x, int z, int step);
Snapshot Capture(BlockRegion &region, const RegionData *previous, bool remote);
std::shared_ptr<RegionData> Aggregate(const Snapshot &input, const RegionData *previous);
struct Vertex
{
    float x, y, z;
    uint32_t color, attributes;
};
static_assert(sizeof(Vertex) == 20, "position, map colour and packed material attributes");
struct Mesh
{
    std::vector<Vertex> vertices;
    int minY = 0, maxY = 0;
    int minEye = BlockConfig::MinBlockY - 1, maxEye = BlockConfig::MaxBlockY + 1;
};
// Local coordinates and outward winding. Quad planes are sorted for the current
// eye quadrant because the phase-one sky pass deliberately shares sky depth.
Mesh BuildMesh(const RegionData &region, int x, int z, int step, int quadrant, int eyeHeight,
               const std::array<std::shared_ptr<RegionData>, 4> &neighbors);
} // namespace DistantLOD
} // namespace ParaEngine
