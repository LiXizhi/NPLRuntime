#include "ParaEngine.h"
#include "DistantTerrainData.h"
#include <algorithm>
namespace ParaEngine
{
namespace DistantLOD
{
namespace
{
struct Builder
{
    const RegionData &data;
    int patchX, patchZ, step, view, eyeHeight;
    const std::array<std::shared_ptr<RegionData>, 4> &neighbors;
    Mesh mesh;
    uint32_t attributes = 0;
    uint32_t Shade(uint32_t c, int scale) const
    {
        return 0xff000000u | ((((c >> 16) & 255) * scale / 256) << 16) | ((((c >> 8) & 255) * scale / 256) << 8) |
               ((c & 255) * scale / 256);
    }
    void Quad(const Vertex &a, const Vertex &b, const Vertex &c, const Vertex &d)
    {
        const size_t offset = mesh.vertices.size();
        mesh.vertices.insert(mesh.vertices.end(), {a, b, c, a, c, d});
        for (size_t i = offset; i < offset + 6; ++i)
            mesh.vertices[i].attributes = attributes;
    }
    void Box(int x, int z, int w, int d, int bottom, int top, uint32_t color, int wallX, int wallZ)
    {
        mesh.minY = (std::min)(mesh.minY, bottom);
        mesh.maxY = (std::max)(mesh.maxY, top);
        float x0 = float(x - patchX), x1 = x0 + w, z0 = float(z - patchZ), z1 = z0 + d, y = float(top);
        float sx = (view & 1) ? x0 : x1, sz = (view & 2) ? z0 : z1;
        if (wallX < top)
        {
            auto c = Shade(color, 194);
            float low = float(wallX);
            Quad({sx, y, z0, c}, {sx, y, z1, c}, {sx, low, z1, c}, {sx, low, z0, c});
        }
        if (wallZ < top)
        {
            auto c = Shade(color, 224);
            float low = float(wallZ);
            Quad({x0, y, sz, c}, {x1, y, sz, c}, {x1, low, sz, c}, {x0, low, sz, c});
        }
        // Retain this mesh throughout the interval in which every horizontal
        // face keeps the same side and the vertical spans keep their paint order.
        if (eyeHeight < bottom)
        {
            mesh.maxEye = (std::min)(mesh.maxEye, bottom - 1);
            y = float(bottom);
            color = Shade(color, 184);
        }
        else if (eyeHeight < top)
        {
            mesh.minEye = (std::max)(mesh.minEye, bottom);
            mesh.maxEye = (std::min)(mesh.maxEye, top - 1);
            return;
        }
        else
        {
            mesh.minEye = (std::max)(mesh.minEye, top);
        }
        Quad({x0, y, z0, color}, {x1, y, z0, color}, {x1, y, z1, color}, {x0, y, z1, color});
    }
    void Detail(const Span &span, int x, int z)
    {
        attributes = (attributes & 0xfffffu) | (uint32_t(span.light & 15) << 20) | (uint32_t(span.material) << 24);
        uint16_t mask = span.mask;
        while (mask)
        {
            int first = 0;
            while (!(mask & (1u << first)))
                ++first;
            int dx = first % 4, dz = first / 4, w = 1, h = 1;
            while (dx + w < 4 && (mask & (1u << (first + w))))
                ++w;
            unsigned row = ((1u << w) - 1) << first;
            while (dz + h < 4 && (mask & (row << (h * 4))) == (row << (h * 4)))
                ++h;
            for (int i = 0; i < h; ++i)
                mask &= ~(row << (i * 4));
            Box(x + dx, z + dz, w, h, span.bottom, span.top + 1, span.color, span.bottom, span.bottom);
        }
    }
    void Visit(int x, int z, int size)
    {
        const auto &cell = data.nodes[Index(x, z, size)];
        if (cell.height == Empty && cell.water == Empty)
            return;
        // Both sides of a patch boundary converge to the common 4-block samples.
        bool edge = x == patchX || z == patchZ || x + size == patchX + 64 || z + size == patchZ + 64;
        if (size > 4 && (size > step || edge || (cell.flags & Detailed)))
        {
            int half = size / 2;
            int nx = (view & 1) ? x : x + half, fx = (view & 1) ? x + half : x;
            int nz = (view & 2) ? z : z + half, fz = (view & 2) ? z + half : z;
            Visit(fx, fz, half);
            Visit(nx, fz, half);
            Visit(fx, nz, half);
            Visit(nx, nz, half);
            return;
        }
        attributes =
            (cell.normalWaterCoverage & 0xffffu) | (uint32_t(cell.lightAO) << 16) | (uint32_t(cell.flags) << 24);
        if (size == 4 && (cell.flags & Detailed))
        {
            uint16_t id = uint16_t((z / 4) * 128 + x / 4);
            auto begin = std::lower_bound(data.spans.begin(), data.spans.end(), id,
                                          [](const Span &s, uint16_t key) { return s.cell < key; });
            auto end = begin;
            while (end != data.spans.end() && end->cell == id)
                ++end;
            if (begin != end)
            {
                // The sky-depth pass uses painter order: high spans first above the
                // eye, low spans first below it. Keep the empty intervals intact.
                auto middle =
                    std::lower_bound(begin, end, eyeHeight, [](const Span &s, int eye) { return s.top < eye; });
                for (auto it = end; it != middle;)
                    Detail(*--it, x, z);
                for (auto it = begin; it != middle; ++it)
                    Detail(*it, x, z);
                return;
            }
        }
        int top = cell.height + 1, bottom = top - (std::max)(1, int(cell.thickness));
        auto side = [&](int xx, int zz) {
            const RegionData *source = &data;
            int edgeIndex = xx < 0 ? 0 : xx >= 512 ? 1 : zz < 0 ? 2 : zz >= 512 ? 3 : -1;
            if (edgeIndex >= 0)
                source = neighbors[edgeIndex].get();
            if (!source)
                return (std::max)(bottom, top - size);
            const Cell &neighbor = source->nodes[Index(xx, zz, size)];
            if (neighbor.height == Empty || (neighbor.flags & Detailed))
                return bottom;
            return (std::max)(bottom, int(neighbor.height) + 1);
        };
        Box(x, z, size, size, bottom, top, cell.color, side(x + ((view & 1) ? -size : size), z),
            side(x, z + ((view & 2) ? -size : size)));
    }
};
} // namespace
Mesh BuildMesh(const RegionData &region, int x, int z, int step, int quadrant, int eyeHeight,
               const std::array<std::shared_ptr<RegionData>, 4> &neighbors)
{
    Builder builder{region, x, z, step, quadrant, eyeHeight, neighbors};
    builder.mesh.minY = BlockConfig::MaxBlockY + 1;
    builder.mesh.maxY = Empty;
    builder.Visit(x, z, PatchSize);
    return std::move(builder.mesh);
}
} // namespace DistantLOD
} // namespace ParaEngine
