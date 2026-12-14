#include "ParaEngine.h"
#include "DistantTerrainData.h"
#include "BlockRegion.h"
#include "BlockChunk.h"
#include "BlockIndex.h"
#include <algorithm>
#include <cmath>

namespace ParaEngine
{
namespace DistantLOD
{
size_t Index(int x, int z, int step)
{
    const int w = RegionSize / step;
    return (w * w - 1) / 3 + ((z & 511) / step) * w + (x & 511) / step;
}

void RegionData::UpdateBounds()
{
    bounds.fill({});
    auto include = [&](int x, int z, int bottom, int top) {
        auto &b = bounds[x / PatchSize + z / PatchSize * (RegionSize / PatchSize)];
        b.minY = (std::min)(b.minY, bottom);
        b.maxY = (std::max)(b.maxY, top);
    };
    // Coarser cells average thickness independently of the height quantile.
    // Bound them too, plus sparse geometry such as towers above that quantile.
    for (int step = MinCell; step < PatchSize; step *= 2)
        for (int z = 0; z < RegionSize; z += step)
            for (int x = 0; x < RegionSize; x += step)
            {
                const auto &c = nodes[Index(x, z, step)];
                if (c.height != Empty)
                    include(x, z, c.height + 1 - (std::max)(1, int(c.thickness)), c.height + 1);
                if (c.water != Empty)
                    include(x, z, c.water, c.water + 1);
            }
    for (const auto &span : spans)
        include((span.cell % 128) * 4, (span.cell / 128) * 4, span.bottom, span.top + 1);
}

Snapshot Capture(BlockRegion &region, const RegionData *previous, bool remote)
{
    Snapshot result;
    result.source = region.DistantSource();
    result.revisions = region.DistantRevisions();
    const int rx = region.GetRegionX() * 32, rz = region.GetRegionZ() * 32;
    // At most one 16x16 stack may exceed this slice; even a fully populated
    // stack spanning every supported Y fits within the background queue budget.
    constexpr size_t sliceBytes = 2u << 20;
    const bool same = previous && previous->source == result.source;
    for (int p = 0; p < 64; ++p)
    {
        if (same && previous->complete && previous->revisions[p] == result.revisions[p])
            continue;
        int x = rx + (p % 8) * 4, z = rz + (p / 8) * 4;
        std::vector<Uint16x3> occupied;
        region.GetOccupiedSections(x, BlockConfig::MinSectionY, z, x + 3, BlockConfig::MaxSectionY, z + 3, occupied);
        std::array<std::vector<Uint16x3>, 16> stacks;
        for (const auto &pos : occupied)
            stacks[(pos.z - z) * 4 + (pos.x - x)].push_back(pos);
        for (int i = 0; i < 16; ++i)
        {
            int sx = (x + i % 4) & 31, sz = (z + i / 4) & 31, stack = sz * 32 + sx;
            if (same && previous->sampled[stack] && previous->stackRevision[stack] == result.revisions[p])
                continue;
            if (result.bytes >= sliceBytes)
            {
                result.complete = false;
                continue;
            }
            result.selected.set(stack);
            if (!remote || !stacks[i].empty() ||
                region.GetChunkColumnTimeStamp(sx * 16, sz * 16) > 0)
                result.available.set(stack);
            result.changed[p] = true;
            for (const auto &pos : stacks[i])
            {
                auto *chunk = region.GetChunk(PackChunkIndex(pos.x & 31, pos.y, pos.z & 31), false);
                if (!chunk || !chunk->HasBlocks())
                    continue;
                Section section{int16_t(pos.x & 31), pos.y, int16_t(pos.z & 31)};
                section.indices = chunk->m_blockIndices;
                section.palette.resize(chunk->GetBlockCount());
                for (size_t i = 0; i < section.palette.size(); ++i)
                {
                    auto &block = chunk->GetBlockByIndex((uint16_t)i);
                    auto *t = block.GetTemplate();
                    if (!t || t->IsMatchAttribute(BlockTemplate::batt_invisible))
                        continue;
                    const uint8_t light = t->GetTorchLight();
                    uint8_t flags = 0;
                    if (t->IsMatchAttribute(BlockTemplate::batt_liquid))
                        flags = light ? Lava : Water;
                    else if (t->IsMatchAttribute(BlockTemplate::batt_alphaTestTexture))
                        flags = Foliage;
                    section.palette[i] = {0xff000000u | t->GetBlockColor(block.GetUserData()), flags, light,
                                          t->HasColorData()};
                }
                result.bytes += section.indices.size() * 2 + section.palette.size() * sizeof(SurfaceMaterial);
                result.sections.push_back(std::move(section));
            }
        }
    }
    return result;
}

namespace
{
struct Run
{
    int16_t bottom, top;
    SurfaceMaterial surface;
    // A lamp or thin roof can sit on a long opaque support. Defer splitting until the
    // cell is encoded so extra detail cannot displace a physical layer such as water.
    int16_t supportTop = 0;
    SurfaceMaterial support{};
    bool Split() const { return support.color && (surface.light || supportTop - bottom >= 3); }
};
using Column = std::vector<Run>;

// Convert sRGB map colours to linear light before area averaging.
uint32_t MeanColor(const uint32_t *colors, const int *weights, int count)
{
    if (!count)
        return 0;
    uint32_t result = 0xff000000u;
    for (int shift : {0, 8, 16})
    {
        float sum = 0;
        int weight = 0;
        static const auto linear = [] {
            std::array<float, 256> table{};
            for (int i = 0; i < 256; ++i)
            {
                const float s = i / 255.f;
                table[i] = s <= .04045f ? s / 12.92f : std::pow((s + .055f) / 1.055f, 2.4f);
            }
            return table;
        }();
        for (int i = 0; i < count; ++i)
        {
            unsigned channel = (colors[i] >> shift) & 255;
            sum += linear[channel] * weights[i];
            weight += weights[i];
        }
        float mean = sum / weight;
        float srgb = mean <= .0031308f ? 12.92f * mean : 1.055f * std::pow(mean, 1.f / 2.4f) - .055f;
        result |= uint32_t(srgb * 255.f + .5f) << shift;
    }
    return result;
}

Cell Combine(const Cell *children, int count)
{
    Cell result;
    std::pair<int, int> heights[16];
    int valid = 0, coverage = 0, solids = 0, emission = 0, waterWeight = 0;
    for (int i = 0; i < count; ++i)
    {
        const auto &c = children[i];
        int weight = c.normalWaterCoverage >> 24;
        if (c.height != Empty)
        {
            weight = (std::max)(1, weight);
            heights[valid++] = {c.height, weight};
            solids += weight;
        }
        emission += (c.lightAO >> 4) * weight;
        if (c.water != Empty)
            waterWeight += weight;
        coverage += c.normalWaterCoverage >> 24;
        result.flags |= c.flags;
        result.water = (std::max)(result.water, c.water);
    }
    result.normalWaterCoverage =
        (uint32_t((coverage + count / 2) / count) << 24) | (waterWeight ? 0x00018080u : 0x00008080u);
    result.lightAO = uint8_t(((emission + count * 127) / (count * 255)) * 16 + 15);
    if (!valid)
        return result;
    std::sort(heights, heights + valid);
    int quantile = (solids * 3 + 3) / 4;
    for (int i = 0; i < valid; ++i)
    {
        result.height = int16_t(heights[i].first);
        if ((quantile -= heights[i].second) <= 0)
            break;
    }
    uint32_t colors[16];
    int weights[16], n = 0, thickness = 0, totalWeight = 0;
    for (int i = 0; i < count; ++i)
    {
        if (children[i].height != Empty && std::abs(children[i].height - result.height) <= 2)
        {
            int weight = (std::max)(1, int(children[i].normalWaterCoverage >> 24));
            colors[n] = children[i].color;
            weights[n++] = weight;
            thickness += children[i].thickness * weight;
            totalWeight += weight;
        }
    }
    result.color = MeanColor(colors, weights, n);
    result.thickness = uint16_t((std::min)(thickness / totalWeight, result.height - BlockConfig::MinBlockY + 1));
    if (heights[valid - 1].first - heights[0].first > 3 || valid < count)
        result.flags |= Detailed;
    return result;
}

void StoreCell(RegionData &out, const Column *columns, int x, int z)
{
    Cell samples[16];
    bool detailed = false;
    for (int dz = 0; dz < 4; ++dz)
        for (int dx = 0; dx < 4; ++dx)
        {
            const auto &col = columns[dz * 16 + dx];
            auto &c = samples[dz * 4 + dx];
            if (col.empty())
                continue;
            c.normalWaterCoverage = 0xff008080u;
            const Run *solid = nullptr;
            for (const auto &run : col)
            {
                c.flags |= run.surface.flags;
                if (run.surface.flags & Water)
                    c.water = (std::max)(c.water, run.top);
                else if (!solid)
                    solid = &run;
            }
            const auto &top = solid ? *solid : col.front();
            if (solid)
                c.height = top.top;
            c.thickness = uint16_t(top.top - top.bottom + 1);
            c.color = top.surface.color;
            c.lightAO = (uint8_t)((top.surface.light & 15) * 16 + 15);
            detailed |= col.size() > 1 || (c.flags & Water) || top.Split();
        }
    auto cell = Combine(samples, 16);
    if (detailed || (cell.flags & Detailed))
    {
        cell.flags |= Detailed;
        const auto first = out.spans.size();
        const auto cellID = uint16_t((z / 4) * 128 + x / 4);
        auto append = [&](uint16_t bit, int16_t bottom, int16_t top, const SurfaceMaterial &surface) {
            auto same = [&](const Span &a) {
                return a.top == top && a.bottom == bottom && a.color == surface.color &&
                       a.material == surface.flags && a.light == surface.light;
            };
            auto it = std::find_if(out.spans.begin() + first, out.spans.end(), same);
            if (it != out.spans.end())
                it->mask |= bit;
            else
                out.spans.push_back({cellID, bit, bottom, top, surface.color, surface.flags, surface.light});
        };
        auto emit = [&](bool splitLights, bool splitWalls) {
            for (int dz = 0; dz < 4; ++dz)
                for (int dx = 0; dx < 4; ++dx)
                {
                    const uint16_t bit = uint16_t(1u << (dz * 4 + dx));
                    for (const auto &run : columns[dz * 16 + dx])
                    {
                        if (run.Split() && (run.surface.light ? splitLights : splitWalls))
                        {
                            append(bit, run.supportTop + 1, run.top, run.surface);
                            append(bit, run.bottom, run.supportTop, run.support);
                        }
                        else
                            append(bit, run.bottom, run.top, run.surface);
                    }
                }
        };
        emit(true, true);
        // Keep the PLD2 bound. Prefer lamp caps over wall colour in very busy cells.
        if (out.spans.size() - first > 16 * 3)
        {
            out.spans.resize(first);
            emit(true, false);
            if (out.spans.size() - first > 16 * 3)
            {
                out.spans.resize(first);
                emit(false, false);
            }
        }
    }
    out.nodes[Index(x, z, 4)] = cell;
}
} // namespace

std::shared_ptr<RegionData> Aggregate(const Snapshot &input, const RegionData *previous)
{
    auto out = previous ? std::make_shared<RegionData>(*previous) : std::make_shared<RegionData>();
    if (out->source != input.source)
        out->sampled.reset();
    out->source = input.source;
    out->revisions = input.revisions;
    out->legacy = false;
    out->complete = input.complete;
    for (int p = 0; p < 64; ++p)
        if (input.changed[p])
            ++out->meshRevision[p];
    for (int stack = 0; stack < 1024; ++stack)
        if (input.selected[stack])
        {
            out->sampled.set(stack);
            out->stackRevision[stack] = input.revisions[(stack % 32) / 4 + ((stack / 32) / 4) * 8];
        }
    auto stackOfCell = [](int cell) { return ((cell % 128) / 4) + ((cell / 128) / 4) * 32; };
    out->spans.erase(std::remove_if(out->spans.begin(), out->spans.end(),
                                    [&](const Span &s) { return input.available[stackOfCell(s.cell)]; }),
                     out->spans.end());
    for (int p = 0; p < 1024; ++p)
        if (input.available[p])
            for (int z = (p / 32) * 16; z < (p / 32 + 1) * 16; z += 4)
                for (int x = (p % 32) * 16; x < (p % 32 + 1) * 16; x += 4)
                    out->nodes[Index(x, z, 4)] = {};
    std::array<std::vector<const Section *>, 1024> stacks;
    for (const auto &section : input.sections)
        stacks[section.z * 32 + section.x].push_back(&section);
    for (auto &stack : stacks)
    {
        if (stack.empty())
            continue;
        std::sort(stack.begin(), stack.end(), [](auto a, auto b) { return a->y > b->y; });
        std::array<Column, 256> cols;
        for (auto section : stack)
        {
            for (int y = 15; y >= 0; --y)
                for (int c = 0; c < 256; ++c)
                {
                    const int index = section->indices[y * 256 + c];
                    if (index < 0)
                        continue;
                    const auto &material = section->palette[index];
                    if (!material.color)
                        continue;
                    auto &col = cols[c];
                    const int16_t height = int16_t(section->y * 16 + y);
                    if (!col.empty() && col.back().bottom == height + 1 && col.back().surface.flags == material.flags)
                    {
                        auto &run = col.back();
                        // Only user-coloured blocks qualify for a wall. Grass over stone,
                        // tree crowns and liquids retain their original sampling rules.
                        const bool roof = run.surface.tinted && material.tinted && run.top - height <= 2 &&
                                          run.surface.color != material.color;
                        if (!run.surface.flags && (run.surface.light || roof) && !material.light && !run.support.color)
                        {
                            run.supportTop = height;
                            run.support = material;
                        }
                        run.bottom = height;
                    }
                    else if (col.size() < 3)
                        col.push_back({height, height, material});
                }
        }
        for (int z = 0; z < 16; z += 4)
            for (int x = 0; x < 16; x += 4)
                StoreCell(*out, &cols[z * 16 + x], stack.front()->x * 16 + x, stack.front()->z * 16 + z);
    }
    std::sort(out->spans.begin(), out->spans.end(),
              [](auto &a, auto &b) { return a.cell != b.cell ? a.cell < b.cell : a.top < b.top; });
    for (int step = 8; step <= 512; step *= 2)
        for (int z = 0; z < 512; z += step)
            for (int x = 0; x < 512; x += step)
            {
                int h = step / 2;
                Cell c[] = {out->nodes[Index(x, z, h)], out->nodes[Index(x + h, z, h)], out->nodes[Index(x, z + h, h)],
                            out->nodes[Index(x + h, z + h, h)]};
                out->nodes[Index(x, z, step)] = Combine(c, 4);
            }
    for (int size = 4; size <= 512; size *= 2)
        for (int z = 0; z < 512; z += size)
            for (int x = 0; x < 512; x += size)
            {
                Cell &c = out->nodes[Index(x, z, size)];
                if (c.height == Empty)
                    continue;
                auto height = [&](int xx, int zz) {
                    if (xx < 0 || xx >= 512 || zz < 0 || zz >= 512)
                        return int(c.height);
                    int h = out->nodes[Index(xx, zz, size)].height;
                    return h == Empty ? int(c.height) : h;
                };
                int west = height(x - size, z), east = height(x + size, z), north = height(x, z - size),
                    south = height(x, z + size);
                float nx = float(west - east) / (2 * size), nz = float(north - south) / (2 * size);
                float length = std::sqrt(nx * nx + nz * nz + 1);
                c.normalWaterCoverage = (c.normalWaterCoverage & 0xffff0000u) | uint32_t(128 + 127 * nx / length) |
                                        (uint32_t(128 + 127 * nz / length) << 8);
                int shadow = 0;
                for (int h : {west, east, north, south})
                    shadow += (std::min)(size, (std::max)(0, h - c.height));
                c.lightAO = uint8_t((c.lightAO & 0xf0) | (15 - shadow * 7 / (4 * size)));
            }
    out->UpdateBounds();
    return out;
}
} // namespace DistantLOD
} // namespace ParaEngine
