#pragma once
#include "ParaFile.h"
#include "ParaXModel/ParaXModel.h"
#include "util/ParaTime.h"
#include <cmath>
#include <zlib.h>

namespace ParaEngine
{
namespace DistantAtlas
{
// Store only mip levels whose frame still has its own sampling border.
constexpr int Levels = 4;
#ifdef EMSCRIPTEN_SINGLE_THREAD
constexpr int AtlasSize = 512, Grid = 6, PoolLimit = 10 << 20;
#else
constexpr int AtlasSize = 1024, Grid = 8, PoolLimit = 96 << 20;
#endif
constexpr int Views = Grid * Grid;
constexpr int Pixels = AtlasSize * AtlasSize * 85 / 64;
constexpr int Bytes = Pixels * 8;
constexpr int UploadBudget = 1 << 20;
inline int Offset(int mip)
{
    int offset = 0;
    for (int i = 0; i < mip; ++i)
        offset += (AtlasSize >> i) * (AtlasSize >> i);
    return offset;
}
inline Vector3 Unit(Vector3 v)
{
    return v * (1.f / std::sqrt((std::max)(1.e-12f, v.squaredLength())));
}
inline Vector3 Direction(int index)
{
    const float u = 2.f * ((index % Grid + .5f) / Grid) - 1;
    const float v = 2.f * ((index / Grid + .5f) / Grid) - 1;
    const float x = (u - v) * .5f, z = (u + v) * .5f;
    return Unit(Vector3(x, 1.f - std::abs(x) - std::abs(z), z));
}
inline Vector3 Right(const Vector3 &towardEye)
{
    return towardEye.x * towardEye.x + towardEye.z * towardEye.z < 1.e-8f ? Vector3(1, 0, 0)
                                                                          : Unit(Vector3(-towardEye.z, 0, towardEye.x));
}
inline uint32_t Normal(Vector3 n, bool emissive)
{
    n = Unit(n);
    const float inverse = 1.f / (std::max)(1.e-12f, std::abs(n.x) + std::abs(n.y) + std::abs(n.z));
    float x = n.x * inverse, y = n.y * inverse;
    if (n.z < 0)
    {
        const float old = x;
        x = (1 - std::abs(y)) * (x < 0 ? -1 : 1);
        y = (1 - std::abs(old)) * (y < 0 ? -1 : 1);
    }
    return uint32_t((x * .5f + .5f) * 255 + .5f) | (uint32_t((y * .5f + .5f) * 255 + .5f) << 8) | (255u << 16) |
           (emissive ? 0xff000000u : 0u);
}
struct Images
{
    std::vector<uint32_t> maps[2];
    void Allocate()
    {
        for (auto &m : maps)
            m.resize(Pixels);
    }
    bool Read(const std::string &path)
    {
        CParaFile f(path.c_str());
        return !f.isEof() && Decode(f.getBuffer(), f.getSize());
    }
    bool Decode(const char *src, size_t size)
    {
        if (!src || size != Bytes + 8)
            return false;
        uint32_t sum;
        memcpy(&sum, src + 4, 4);
        if (memcmp(src, "DAT1", 4) || crc32(0, (const Bytef *)src + 8, Bytes) != sum)
            return false;
        Allocate();
        for (int i = 0; i < 2; ++i)
            memcpy(maps[i].data(), src + 8 + i * Pixels * 4, Pixels * 4);
        return true;
    }
    void Write(const std::string &path) const
    {
        const auto tmp = path + "." + GenerateUniqueIDByTime() + ".writing";
        CParaFile f;
        if (!f.CreateNewFile(tmp.c_str(), true))
            return;
        uint32_t sum = 0;
        for (auto &m : maps)
            sum = crc32(sum, (const Bytef *)m.data(), Pixels * 4);
        bool ok = f.write("DAT1", 4) == 4 && f.write(&sum, 4) == 4;
        for (auto &m : maps)
            ok = ok && f.write(m.data(), Pixels * 4) == Pixels * 4;
        f.close();
        if (!ok || !CParaFile::MoveFile(tmp.c_str(), path.c_str()))
            CParaFile::DeleteFile(tmp, false);
    }
    void Bake(CParaXModel &model, int index)
    {
        const auto &h = model.GetHeader();
        Vector3 center = (h.minExtent + h.maxExtent) * .5f;
        const float radius = (h.maxExtent - center).length();
        const int x0 = (index % Grid) * AtlasSize / Grid, y0 = (index / Grid) * AtlasSize / Grid;
        const int w = (index % Grid + 1) * AtlasSize / Grid - x0, height = (index / Grid + 1) * AtlasSize / Grid - y0;
        const auto dir = Direction(index), right = Right(dir), up = right.crossProduct(dir);
        struct Point
        {
            float x, y, z;
        };
        std::vector<Point> vertices(model.m_objNum.nVertices);
        for (size_t i = 0; i < vertices.size(); ++i)
        {
            const Vector3 v = (model.m_origVertices[i].pos - center) / radius;
            vertices[i] = {(v.dotProduct(right) * .5f + .5f) * (w - 4) + 2,
                           (.5f - v.dotProduct(up) * .5f) * (height - 4) + 2, v.dotProduct(dir)};
        }
        std::vector<float> depth(w * height, -2.f);
        for (auto &pass : model.passes)
        {
            const int base = pass.GetVertexStart(&model);
            auto *indices = model.m_indices + pass.GetStartIndex();
            for (int k = 0; k + 2 < pass.indexCount; k += 3)
            {
                const int ia = base + indices[k], ib = base + indices[k + 1], ic = base + indices[k + 2];
                const Point a = vertices[ia], b = vertices[ib], c = vertices[ic];
                const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                if (std::abs(area) < 1.e-8f)
                    continue;
                const auto &vert = model.m_origVertices[ia];
                const auto rgb = vert.color0;
                const uint32_t albedo = 0xff000000u | ((rgb >> 16) & 255) | (rgb & 0xff00) | ((rgb & 255) << 16);
                const auto normal = Normal(vert.normal, pass.unlit);
                for (int y = (std::max)(0, int(std::floor((std::min)({a.y, b.y, c.y}))));
                     y < (std::min)(height, int(std::ceil((std::max)({a.y, b.y, c.y})))); ++y)
                    for (int x = (std::max)(0, int(std::floor((std::min)({a.x, b.x, c.x}))));
                         x < (std::min)(w, int(std::ceil((std::max)({a.x, b.x, c.x})))); ++x)
                    {
                        const float dx = x + .5f - a.x, dy = y + .5f - a.y;
                        const float u = (dx * (c.y - a.y) - dy * (c.x - a.x)) / area;
                        const float v = ((b.x - a.x) * dy - (b.y - a.y) * dx) / area;
                        if (u < 0 || v < 0 || u + v > 1)
                            continue;
                        const float z = a.z + u * (b.z - a.z) + v * (c.z - a.z);
                        if (z <= depth[y * w + x])
                            continue;
                        depth[y * w + x] = z;
                        auto i = (y + y0) * AtlasSize + x + x0;
                        maps[0][i] = albedo;
                        maps[1][i] = normal;
                    }
            }
        }
        for (int mip = 0; mip < Levels; ++mip)
        {
            const int size = AtlasSize >> mip, ox = index % Grid * size / Grid, oy = index / Grid * size / Grid;
            const int endX = (index % Grid + 1) * size / Grid, endY = (index / Grid + 1) * size / Grid;
            const int off = Offset(mip), prev = Offset((std::max)(0, mip - 1));
            for (int y = oy; y < endY; ++y)
                for (int x = ox; x < endX; ++x)
                {
                    const int i = off + y * size + x;
                    if (mip)
                    {
                        int best = -1, alpha = 0;
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx)
                            {
                                const int sx =
                                    (std::max)(index % Grid * (2 * size) / Grid,
                                               (std::min)((index % Grid + 1) * (2 * size) / Grid - 1, 2 * x + dx));
                                const int sy =
                                    (std::max)(index / Grid * (2 * size) / Grid,
                                               (std::min)((index / Grid + 1) * (2 * size) / Grid - 1, 2 * y + dy));
                                const int j = prev + sy * 2 * size + sx;
                                if (maps[0][j] >> 24)
                                {
                                    best = j;
                                    alpha += maps[0][j] >> 24;
                                }
                            }
                        if (best >= 0)
                        {
                            maps[0][i] =
                                (maps[0][best] & 0xffffff) | (uint32_t((std::min)(255, (alpha + 2) / 3)) << 24);
                            maps[1][i] = maps[1][best];
                        }
                    }
                }
            // Extend the nearest covered color one texel without changing coverage.
            for (int y = oy + 1; y < endY - 1; ++y)
                for (int x = ox + 1; x < endX - 1; ++x)
                {
                    const int i = off + y * size + x;
                    if (maps[0][i] >> 24)
                        continue;
                    for (const int d : {-1, 1, -size, size})
                        if (maps[0][i + d] >> 24)
                        {
                            maps[0][i] = maps[0][i + d] & 0xffffff;
                            maps[1][i] = maps[1][i + d];
                            break;
                        }
                }
        }
    }
};
} // namespace DistantAtlas
} // namespace ParaEngine
