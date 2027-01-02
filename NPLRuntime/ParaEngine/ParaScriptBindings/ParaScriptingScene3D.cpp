// Compact table batches shared by the Code Block, Mod, and ParacraftCLI adapters.
#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "NPLRuntime.h"
#include "ParaWorldAsset.h"
#include "TextureEntity.h"
#include "FileManager.h"
#include "3dengine/Scene3D/Runtime.h"
#ifdef SUPPORT_FBX_MODEL_FILE
#include <assimp/Importer.hpp>
#include <assimp/Exporter.hpp>
#include <assimp/IOSystem.hpp>
#include <assimp/IOStream.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/pbrmaterial.h>
#endif
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <unordered_map>
extern "C"
{
#include "lua.h"
#include "lauxlib.h"
}

namespace ParaEngine
{
namespace Scene3D
{
namespace
{
float number(lua_State *L, int i)
{
    if (!lua_isnumber(L, i))
        luaL_error(L, "Scene3D: number expected");
    float v = float(lua_tonumber(L, i));
    if (!std::isfinite(v) || std::abs(v) > 1e8f)
        luaL_error(L, "Scene3D: invalid number");
    return v;
}
float optNumber(lua_State *L, int i, float def)
{
    return lua_isnoneornil(L, i) ? def : number(L, i);
}
uint32_t optMask(lua_State *L, int i, uint32_t def)
{
    if (lua_isnoneornil(L, i))
        return def;
    if (!lua_isnumber(L, i))
        luaL_error(L, "Scene3D: bitmask number expected");
    double d = lua_tonumber(L, i);
    if (!std::isfinite(d) || d < 0.0)
        luaL_error(L, "Scene3D: invalid layer mask");
    if (d >= 4294967295.0)
        return 0xffffffffu;
    return uint32_t(d);
}
float field(lua_State *L, int i, int k)
{
    lua_rawgeti(L, i, k);
    float value = number(L, -1);
    lua_pop(L, 1);
    return value;
}
unsigned index(lua_State *L, float v, unsigned limit)
{
    if (v < 1 || v > limit || v != std::floor(v))
        luaL_error(L, "Scene3D: invalid index");
    return unsigned(v);
}
unsigned length(lua_State *L, int i)
{
    luaL_checktype(L, i, LUA_TTABLE);
    return unsigned(lua_objlen(L, i));
}
void result(lua_State *L, Vector3 v)
{
    lua_pushnumber(L, v.x);
    lua_pushnumber(L, v.y);
    lua_pushnumber(L, v.z);
}
double dnumber(lua_State *L, int i)
{
    if (!lua_isnumber(L, i))
        luaL_error(L, "Scene3D: number expected");
    double v = lua_tonumber(L, i);
    if (!std::isfinite(v) || std::abs(v) > 1e12)
        luaL_error(L, "Scene3D: invalid number");
    return v;
}
Vector3 vectorAt(lua_State *L, int i)
{
    return Vector3(number(L, i), number(L, i + 1), number(L, i + 2));
}
DVector3 dvectorAt(lua_State *L, int i)
{
    return DVector3(dnumber(L, i), dnumber(L, i + 1), dnumber(L, i + 2));
}

int geometry(lua_State *L, Scene &s)
{
    unsigned id = index(L, number(L, 3), 65536);
    unsigned nv = length(L, 4), ni = length(L, 5);
    // Support both 6-float (p,n) and 8-float (p,n,u,v) vertex strides, OR optional uvs table in arg 12.
    unsigned stride = 6;
    if (lua_isnumber(L, 12))
    {
        unsigned sArg = index(L, number(L, 12), 8);
        if (sArg != 6 && sArg != 8)
            return luaL_error(L, "Scene3D: vertex stride must be 6 or 8");
        stride = sArg;
    }
    uint8_t topology = TOPOLOGY_TRIANGLES;
    if (!lua_isnoneornil(L, 13))
    {
        int tArg = int(number(L, 13));
        if (tArg < 0 || tArg > 2)
            return luaL_error(L, "Scene3D: invalid topology");
        topology = uint8_t(tArg);
    }
    const unsigned minIdxDiv = topology == TOPOLOGY_TRIANGLES ? 3u : (topology == TOPOLOGY_LINES ? 2u : 1u);
    if (!nv || nv % stride || nv / stride > 65535 || !ni || ni % minIdxDiv || ni > 1000000 || s.shapes.count(id))
        return luaL_error(L, "Scene3D: invalid mesh size or duplicate geometry");
    const unsigned vCount = nv / stride;
    for (unsigned i = 1; i <= ni; ++i)
        index(L, field(L, 5, i), vCount);
    for (unsigned i = 1; i <= nv; ++i)
        field(L, 4, i);

    const bool hasUvTable = lua_istable(L, 12);
    if (hasUvTable && length(L, 12) != vCount * 2)
        return luaL_error(L, "Scene3D: uv table length must equal 2 * vertex count");

    const bool hasColorTable = lua_istable(L, 14);
    unsigned colorStride = 0;
    if (hasColorTable)
    {
        unsigned clen = length(L, 14);
        if (clen == vCount * 3)
            colorStride = 3;
        else if (clen == vCount * 4)
            colorStride = 4;
        else
            return luaL_error(L, "Scene3D: color table length must equal 3 or 4 * vertex count");
    }
    const bool isDynamic = !lua_isnoneornil(L, 15) && lua_toboolean(L, 15) != 0;

    unsigned segments = 0, rings = 0;
    Vector3 axes = Vector3::ZERO;
    if (!lua_isnoneornil(L, 7))
    {
        segments = index(L, number(L, 7), 128);
        rings = index(L, number(L, 8), 128);
        axes = vectorAt(L, 9);
        if (!lua_toboolean(L, 6) || segments < 3 || rings < 2 || axes.x <= 0 || axes.y <= 0 || axes.z <= 0 ||
            vCount != segments * (rings + 1) || ni != 6 * segments * (rings - 1))
            return luaL_error(L, "Scene3D: invalid ellipsoid detail");
    }

    Geometry &g = s.shapes[id];
    g.segments = segments;
    g.rings = rings;
    g.axes = axes;
    g.closed = lua_toboolean(L, 6) != 0;
    g.dynamic = isDynamic;
    g.hasVertexColor = hasColorTable;
    g.topology = topology;
    g.bounds.reset();
    g.vertices.reserve(vCount);
    auto toByte = [](float c) -> uint8_t {
        float clamped = (std::max)(0.f, (std::min)(1.f, c));
        return uint8_t(clamped * 255.f + 0.5f);
    };
    for (unsigned vi = 0; vi < vCount; ++vi)
    {
        unsigned base = vi * stride + 1;
        Vector2 uv(0.f, 0.f);
        if (stride == 8)
            uv = Vector2(field(L, 4, base + 6), field(L, 4, base + 7));
        else if (hasUvTable)
            uv = Vector2(field(L, 12, vi * 2 + 1), field(L, 12, vi * 2 + 2));
        uint8_t cr = 255, cg = 255, cb = 255, ca = 255;
        if (hasColorTable)
        {
            unsigned cBase = vi * colorStride + 1;
            cr = toByte(field(L, 14, cBase));
            cg = toByte(field(L, 14, cBase + 1));
            cb = toByte(field(L, 14, cBase + 2));
            if (colorStride == 4)
                ca = toByte(field(L, 14, cBase + 3));
        }
        Vertex v{{field(L, 4, base), field(L, 4, base + 1), field(L, 4, base + 2)},
                 {field(L, 4, base + 3), field(L, 4, base + 4), field(L, 4, base + 5)},
                 uv,
                 {cr, cg, cb, ca}};
        g.bounds.add(v.p);
        g.vertices.push_back(v);
    }
    g.indices.reserve(ni);
    for (unsigned i = 1; i <= ni; ++i)
        g.indices.push_back(uint16_t(field(L, 5, i) - 1));
    return 0;
}

int updateGeometry(lua_State *L, Scene &s)
{
    // updateGeometry(handle, geoId, positions [, normals, uvs, colors])
    unsigned id = index(L, number(L, 3), 65536);
    auto it = s.shapes.find(id);
    if (it == s.shapes.end())
        return luaL_error(L, "Scene3D: unknown geometry");
    Geometry &g = it->second;
    const size_t vCount = g.vertices.size();
    auto toByte = [](float c) -> uint8_t {
        float clamped = (std::max)(0.f, (std::min)(1.f, c));
        return uint8_t(clamped * 255.f + 0.5f);
    };
    if (lua_istable(L, 4))
    {
        unsigned np = length(L, 4);
        if (np != vCount * 3)
            return luaL_error(L, "Scene3D: positions length must equal 3 * vertex count");
        g.bounds.reset();
        for (size_t i = 0; i < vCount; ++i)
        {
            unsigned b = unsigned(i * 3 + 1);
            g.vertices[i].p = Vector3(field(L, 4, b), field(L, 4, b + 1), field(L, 4, b + 2));
            g.bounds.add(g.vertices[i].p);
        }
    }
    if (lua_istable(L, 5))
    {
        unsigned nn = length(L, 5);
        if (nn != vCount * 3)
            return luaL_error(L, "Scene3D: normals length must equal 3 * vertex count");
        for (size_t i = 0; i < vCount; ++i)
        {
            unsigned b = unsigned(i * 3 + 1);
            g.vertices[i].n = Vector3(field(L, 5, b), field(L, 5, b + 1), field(L, 5, b + 2));
        }
    }
    if (lua_istable(L, 6))
    {
        unsigned nu = length(L, 6);
        if (nu != vCount * 2)
            return luaL_error(L, "Scene3D: uvs length must equal 2 * vertex count");
        for (size_t i = 0; i < vCount; ++i)
        {
            unsigned b = unsigned(i * 2 + 1);
            g.vertices[i].uv = Vector2(field(L, 6, b), field(L, 6, b + 1));
        }
    }
    if (lua_istable(L, 7))
    {
        unsigned nc = length(L, 7);
        unsigned stride = nc == vCount * 4 ? 4u : (nc == vCount * 3 ? 3u : 0u);
        if (!stride)
            return luaL_error(L, "Scene3D: colors length must equal 3 or 4 * vertex count");
        for (size_t i = 0; i < vCount; ++i)
        {
            unsigned b = unsigned(i * stride + 1);
            g.vertices[i].color[0] = toByte(field(L, 7, b));
            g.vertices[i].color[1] = toByte(field(L, 7, b + 1));
            g.vertices[i].color[2] = toByte(field(L, 7, b + 2));
            if (stride == 4)
                g.vertices[i].color[3] = toByte(field(L, 7, b + 3));
        }
        g.hasVertexColor = true;
    }
    g.dynamic = true;
    g.changed = true;
    for (auto &n : s.nodes)
        if (n.geometry == id)
            n.dirty = true;
    return 0;
}

int setMorph(lua_State *L, Scene &s, Node &n)
{
    // morph(handle, nodeId, targetsTable)
    // Each target is {positions = {...}, normals? = {...}} containing deltas (or absolute if absolute=true).
    if (!n.geometry || !s.shapes.count(n.geometry))
        return luaL_error(L, "Scene3D: morph requires a mesh geometry");
    if (lua_isnoneornil(L, 4))
    {
        n.morph.reset();
        n.dirty = true;
        return 0;
    }
    const auto &base = s.shapes.at(n.geometry);
    const size_t vCount = base.vertices.size();
    unsigned tCount = length(L, 4);
    if (tCount == 0 || tCount > 8)
        return luaL_error(L, "Scene3D: morph supports 1..8 targets");
    if (!n.morph)
        n.morph.reset(new Morph);
    auto &m = *n.morph;
    m.targetsPos.assign(tCount, std::vector<Vector3>(vCount, Vector3::ZERO));
    m.targetsNorm.assign(tCount, std::vector<Vector3>());
    m.weights.assign(tCount, 0.f);
    for (unsigned t = 0; t < tCount; ++t)
    {
        lua_rawgeti(L, 4, t + 1);
        luaL_checktype(L, -1, LUA_TTABLE);
        lua_getfield(L, -1, "absolute");
        bool isAbs = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);

        lua_getfield(L, -1, "positions");
        if (lua_istable(L, -1))
        {
            unsigned np = length(L, -1);
            if (np != vCount * 3)
                return luaL_error(L, "Scene3D: morph positions length mismatch");
            for (size_t i = 0; i < vCount; ++i)
            {
                unsigned b = unsigned(i * 3 + 1);
                Vector3 p(field(L, -1, b), field(L, -1, b + 1), field(L, -1, b + 2));
                m.targetsPos[t][i] = isAbs ? (p - base.vertices[i].p) : p;
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "normals");
        if (lua_istable(L, -1))
        {
            unsigned nn = length(L, -1);
            if (nn != vCount * 3)
                return luaL_error(L, "Scene3D: morph normals length mismatch");
            m.targetsNorm[t].resize(vCount);
            for (size_t i = 0; i < vCount; ++i)
            {
                unsigned b = unsigned(i * 3 + 1);
                Vector3 nv(field(L, -1, b), field(L, -1, b + 1), field(L, -1, b + 2));
                m.targetsNorm[t][i] = isAbs ? (nv - base.vertices[i].n) : nv;
            }
        }
        lua_pop(L, 1);
        lua_pop(L, 1);
    }
    m.dirty = true;
    n.dirty = true;
    return 0;
}

int setMorphWeights(lua_State *L, Node &n)
{
    if (!n.morph)
        return luaL_error(L, "Scene3D: node has no morph targets");
    unsigned wCount = length(L, 4);
    for (unsigned i = 0; i < wCount && i < n.morph->weights.size(); ++i)
        n.morph->weights[i] = (std::max)(0.f, (std::min)(1.f, field(L, 4, i + 1)));
    n.morph->dirty = true;
    n.dirty = true;
    return 0;
}

int dataTexture(lua_State *L)
{
    // dataTexture(name, width, height, rawBytes [, channels=4, nearest=false])
    const char *name = luaL_checkstring(L, 2);
    int width = int(number(L, 3));
    int height = int(number(L, 4));
    size_t byteLen = 0;
    const char *bytes = luaL_checklstring(L, 5, &byteLen);
    int channels = int(optNumber(L, 6, 4.f));
    const bool nearest = !lua_isnoneornil(L, 7) && lua_toboolean(L, 7) != 0;
    if (!name || !*name || width < 1 || height < 1 || width > 2048 || height > 2048 ||
        (channels != 3 && channels != 4) || byteLen != size_t(width) * size_t(height) * size_t(channels))
        return luaL_error(L, "Scene3D: invalid dataTexture dimensions or byte length");
    auto *assets = CGlobals::GetAssetManager();
    if (!assets)
        return 0;
    TextureEntity *tex = assets->GetTexture(name);
    if (!tex)
        tex = assets->LoadTexture(name, name, TextureEntity::DynamicTexture);
    if (!tex)
        return 0;
    tex->SetSamplerStateBlocky(nearest);
    bool ok = tex->LoadUint8Buffer(reinterpret_cast<const uint8 *>(bytes), width, height, width * channels, channels) != nullptr;
    if (ok)
        tex->SetSamplerStateBlocky(nearest);
    lua_pushboolean(L, ok);
    return 1;
}

int sync(lua_State *L, Scene &s)
{
    const unsigned count = length(L, 3);
    for (unsigned row = 1; row <= count; ++row)
    {
        lua_rawgeti(L, 3, row);
        const unsigned width = length(L, 4);
        if (width != 27 && width != 34)
            return luaL_error(L, "Scene3D: malformed node");
        float v[35];
        for (unsigned k = 1; k <= width; ++k)
            v[k] = field(L, 4, k);
        Vector4 finish(0, 0, 0, 0);
        if (width == 34)
        {
            for (int k = 28; k <= 30; ++k)
                if (v[k] < 0 || v[k] > 1000)
                    return luaL_error(L, "Scene3D: invalid emissive radiance");
            unsigned packed = 0;
            for (int k = 31; k <= 34; ++k)
            {
                if (v[k] < 0 || v[k] > 1)
                    return luaL_error(L, "Scene3D: invalid physical finish");
                packed |= unsigned(v[k] * 31.f + .5f) << (5 * (k - 31));
            }
            finish = Vector4(v[28], v[29], v[30], float(packed + 1));
        }
        unsigned i = index(L, v[1], 500000);
        int parent = int(v[2]);
        unsigned geo = unsigned((std::max)(0.f, v[3]));
        if (parent > 500000 || parent < -2 || v[2] != parent || v[3] != geo || (geo && !s.shapes.count(geo)))
            return luaL_error(L, "Scene3D: invalid parent or mesh");
        if (i >= s.nodes.size())
            s.nodes.resize(i + 1);
        auto &n = s.nodes[i];
        if (parent == -2)
        {
            if (n.geometry)
                s.finishesDirty = true;
            if (n.skin)
                s.batches.clear();
            if (n.parent != -2)
                s.reorder = true;
            n.resetDisposed();
            lua_pop(L, 1);
            continue;
        }
        if (n.geometry != geo || (geo && (n.parent != parent || n.color.w != v[19] ||
            n.finish != finish || n.surface.x != v[20] || n.surface.y != v[21])))
            s.finishesDirty = true;
        if (n.parent != parent)
            s.reorder = true;
        if (n.skin && n.geometry != geo)
        {
            s.batches.clear();
            n.skin.reset();
        }
        n.parent = parent;
        if (n.geometry != geo)
            n.detail[0] = n.detail[1] = 0;
        n.geometry = geo;
        n.source = geo ? &s.shapes.at(geo) : nullptr;
        int poseFlags = int(v[27]);
        for (int k = 0; k < 9; ++k)
            if (poseFlags & (1 << (k / 3)))
                n.pose[k] = v[k + 4];
        if (poseFlags & 2)
            n.useQuaternion = false;
        n.pivot = Vector3(v[13], v[14], v[15]);
        n.color = {v[16], v[17], v[18], v[19]};
        n.surface = {v[20], v[21], 1, v[24]};
        n.finish = finish;
        if (width == 34)
        {
            float maxE = (std::max)(v[28], (std::max)(v[29], v[30]));
            n.emissiveIntensity = maxE > 0.f ? maxE : 1.f;
            n.emissiveBase = maxE > 0.f ? Vector3(v[28] / maxE, v[29] / maxE, v[30] / maxE) : Vector3::ZERO;
        }
        else
        {
            n.emissiveBase = Vector3::ZERO;
            n.emissiveIntensity = 1.f;
        }
        n.enabled = v[22] != 0;
        n.casts = v[23] != 0;
        n.emission = v[24];
        n.pickable = v[25] != 0;
        n.radius = v[26];
        n.dirty = true;
        lua_pop(L, 1);
    }
    return 0;
}

int nodeMeta(lua_State *L, Node &n)
{
    // nodeMeta(handle, nodeId, tbl)
    luaL_checktype(L, 4, LUA_TTABLE);
    auto getNum = [&](const char *k, float &dst) {
        lua_getfield(L, 4, k);
        if (lua_isnumber(L, -1))
            dst = number(L, -1);
        lua_pop(L, 1);
    };
    auto getBool = [&](const char *k, bool &dst) {
        lua_getfield(L, 4, k);
        if (!lua_isnil(L, -1))
            dst = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    };
    auto getStr = [&](const char *k, std::string &dst, bool &dirtyFlag) {
        lua_getfield(L, 4, k);
        if (lua_isstring(L, -1))
        {
            std::string val(lua_tostring(L, -1));
            if (val != dst)
            {
                dst = std::move(val);
                dirtyFlag = true;
            }
        }
        else if (lua_isboolean(L, -1) && !lua_toboolean(L, -1))
        {
            if (!dst.empty())
            {
                dst.clear();
                dirtyFlag = true;
            }
        }
        lua_pop(L, 1);
    };

    lua_getfield(L, 4, "quat");
    if (lua_istable(L, -1) && lua_objlen(L, -1) == 4)
    {
        n.quat = Quaternion(field(L, -1, 1), field(L, -1, 2), field(L, -1, 3), field(L, -1, 4));
        n.quat.normalise();
        n.useQuaternion = true;
        n.dirty = true;
    }
    lua_pop(L, 1);

    lua_getfield(L, 4, "uvTransform");
    if (lua_istable(L, -1) && lua_objlen(L, -1) == 4)
    {
        n.uvTransform = Vector4(field(L, -1, 1), field(L, -1, 2), field(L, -1, 3), field(L, -1, 4));
    }
    lua_pop(L, 1);

    float ior = n.extra.x, alphaTest = n.extra.y;
    getNum("ior", ior);
    getNum("alphaTest", alphaTest);
    n.extra.x = (std::max)(1.f, (std::min)(2.5f, ior));
    n.extra.y = (std::max)(0.f, (std::min)(1.f, alphaTest));

    unsigned packedExtra = unsigned((std::max)(0.f, n.extra.z) + 0.5f);
    float iridescence = float(packedExtra & 31u) / 31.f;
    float sheenRough = float((packedExtra >> 5) & 31u) / 31.f;
    float transmission = float((packedExtra >> 10) & 31u) / 31.f;
    float normalScale = float((packedExtra >> 15) & 31u) / 15.5f;
    if (packedExtra == 0)
    {
        sheenRough = 0.5f;
        normalScale = 1.f;
    }
    getNum("iridescence", iridescence);
    getNum("sheenRoughness", sheenRough);
    getNum("transmission", transmission);
    getNum("normalScale", normalScale);
    getBool("unlit", n.unlit);
    getBool("depthWrite", n.depthWrite);
    getBool("depthTest", n.depthTest);
    getBool("fog", n.useFog);
    getBool("useBlockLight", n.useBlockLight);
    getBool("wireframe", n.wireframe);
    getBool("clipping", n.clipping);

    float fVal = float(n.shaderMode);
    lua_getfield(L, 4, "shaderMode");
    if (lua_isnumber(L, -1))
    {
        fVal = number(L, -1);
        n.shaderMode = uint8_t((std::max)(0.f, (std::min)(7.f, fVal)));
    }
    else if (n.unlit && n.shaderMode == SHADER_DEFAULT)
    {
        n.shaderMode = SHADER_UNLIT;
    }
    else if (!n.unlit && n.shaderMode == SHADER_UNLIT)
    {
        n.shaderMode = SHADER_DEFAULT;
    }
    lua_pop(L, 1);

    fVal = float(n.billboard);
    getNum("billboard", fVal);
    n.billboard = uint8_t((std::max)(0.f, (std::min)(2.f, fVal)));

    fVal = float(n.side);
    getNum("side", fVal);
    n.side = uint8_t((std::max)(0.f, (std::min)(3.f, fVal)));

    fVal = float(n.blending);
    getNum("blending", fVal);
    n.blending = uint8_t((std::max)(0.f, (std::min)(3.f, fVal)));

    fVal = float(n.renderOrder);
    getNum("renderOrder", fVal);
    n.renderOrder = int16_t((std::max)(-32000.f, (std::min)(32000.f, fVal)));

    lua_getfield(L, 4, "layerMask");
    if (lua_isnumber(L, -1))
        n.layerMask = optMask(L, -1, n.layerMask);
    lua_pop(L, 1);

    unsigned effectiveMode = n.shaderMode != SHADER_DEFAULT ? unsigned(n.shaderMode) : (n.unlit ? 1u : 0u);
    const bool isDefaultExtra =
        iridescence <= 1e-4f &&
        std::abs(sheenRough - 0.5f) <= 1e-4f &&
        transmission <= 1e-4f &&
        std::abs(normalScale - 1.f) <= 1e-4f &&
        effectiveMode == 0u &&
        n.billboard == 0u;
    if (isDefaultExtra)
    {
        n.extra.z = 0.f;
    }
    else
    {
        // Pack extended shader modes 4..5 via unused billboard code 3 (keeps exact 24-bit float precision).
        unsigned packedMode = effectiveMode & 3u;
        unsigned packedBill = effectiveMode >= 4u ? 3u : (unsigned(n.billboard) & 3u);
        unsigned pNew =
            (unsigned((std::max)(0.f, (std::min)(1.f, iridescence)) * 31.f + 0.5f)) |
            (unsigned((std::max)(0.f, (std::min)(1.f, sheenRough)) * 31.f + 0.5f) << 5) |
            (unsigned((std::max)(0.f, (std::min)(1.f, transmission)) * 31.f + 0.5f) << 10) |
            (unsigned((std::max)(0.f, (std::min)(2.f, normalScale)) * 15.5f + 0.5f) << 15) |
            (packedMode << 20) |
            (packedBill << 22);
        n.extra.z = float(pNew);
    }

    lua_getfield(L, 4, "sheenColor");
    if (lua_istable(L, -1) && lua_objlen(L, -1) == 3)
    {
        unsigned sr = unsigned((std::max)(0.f, (std::min)(1.f, field(L, -1, 1))) * 31.f + 0.5f);
        unsigned sg = unsigned((std::max)(0.f, (std::min)(1.f, field(L, -1, 2))) * 31.f + 0.5f);
        unsigned sb = unsigned((std::max)(0.f, (std::min)(1.f, field(L, -1, 3))) * 31.f + 0.5f);
        n.extra.w = float((sr | (sg << 5) | (sb << 10)) + 1u);
    }
    else if (lua_isboolean(L, -1) && !lua_toboolean(L, -1))
    {
        n.extra.w = 0.f;
    }
    lua_pop(L, 1);

    getStr("colorMap", n.colorMapPath, n.texturesDirty);
    getStr("normalMap", n.normalMapPath, n.texturesDirty);
    getStr("ormMap", n.ormMapPath, n.texturesDirty);
    getStr("emissiveMap", n.emissiveMapPath, n.texturesDirty);
    getStr("customShader", n.customShaderKey, n.customShaderDirty);

    lua_getfield(L, 4, "uniformBlock");
    if (lua_isnumber(L, -1))
    {
        double ub = lua_tonumber(L, -1);
        n.customUniformBlock = (std::isfinite(ub) && ub >= 0.0) ? uint32_t(ub) : 0u;
    }
    else if (lua_isboolean(L, -1) && !lua_toboolean(L, -1))
    {
        n.customUniformBlock = 0u;
    }
    lua_pop(L, 1);

    n.dirty = true;
    return 0;
}

static bool parseLuaUniform(lua_State *L, int idx, CustomUniform &out)
{
    if (idx < 0)
        idx = lua_gettop(L) + idx + 1;
    int t = lua_type(L, idx);
    if (t == LUA_TNUMBER)
    {
        out.kind = CustomUniform::Float;
        out.data[0] = number(L, idx);
        return true;
    }
    if (t == LUA_TBOOLEAN)
    {
        out.kind = CustomUniform::Int;
        out.intVal = lua_toboolean(L, idx) ? 1 : 0;
        return true;
    }
    if (t == LUA_TSTRING)
    {
        out.kind = CustomUniform::Texture;
        std::string p(lua_tostring(L, idx));
        if (p != out.texPath || !out.tex)
        {
            out.texPath = std::move(p);
            out.tex = nullptr;
            out.texDirty = true;
        }
        return true;
    }
    if (t == LUA_TTABLE)
    {
        // Support Three.js `{ value = ..., type? = ... }` wrapper as well as flat numeric arrays.
        lua_getfield(L, idx, "value");
        const bool hasValue = !lua_isnil(L, -1);
        if (hasValue)
        {
            lua_getfield(L, idx, "type");
            const char *explicitType = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
            bool ok = false;
            if (explicitType && !strcmp(explicitType, "int") && lua_isnumber(L, -2))
            {
                out.kind = CustomUniform::Int;
                out.intVal = int(number(L, -2));
                ok = true;
            }
            else if (explicitType && !strcmp(explicitType, "texture") && lua_isstring(L, -2))
            {
                out.kind = CustomUniform::Texture;
                std::string p(lua_tostring(L, -2));
                if (p != out.texPath || !out.tex)
                {
                    out.texPath = std::move(p);
                    out.tex = nullptr;
                    out.texDirty = true;
                }
                ok = true;
            }
            else
            {
                ok = parseLuaUniform(L, -2, out);
            }
            lua_pop(L, 2);
            return ok;
        }
        lua_pop(L, 1);

        unsigned len = unsigned(lua_objlen(L, idx));
        if (len == 1)
        {
            out.kind = CustomUniform::Float;
            out.data[0] = field(L, idx, 1);
            return true;
        }
        if (len == 2)
        {
            out.kind = CustomUniform::Vec2;
            out.data[0] = field(L, idx, 1);
            out.data[1] = field(L, idx, 2);
            return true;
        }
        if (len == 3)
        {
            out.kind = CustomUniform::Vec3;
            out.data[0] = field(L, idx, 1);
            out.data[1] = field(L, idx, 2);
            out.data[2] = field(L, idx, 3);
            return true;
        }
        if (len == 4)
        {
            out.kind = CustomUniform::Vec4;
            for (unsigned k = 0; k < 4; ++k)
                out.data[k] = field(L, idx, k + 1);
            return true;
        }
        if (len == 16)
        {
            out.kind = CustomUniform::Mat4;
            for (unsigned k = 0; k < 16; ++k)
                out.data[k] = field(L, idx, k + 1);
            return true;
        }
    }
    return false;
}

int setUniformsOp(lua_State *L, Scene &s)
{
    // setUniforms(handle, blockId, tblOrNil)
    uint32_t blockId = uint32_t(index(L, number(L, 3), 10000000));
    if (lua_isnoneornil(L, 4))
    {
        s.uniformBlocks.erase(blockId);
        return 0;
    }
    luaL_checktype(L, 4, LUA_TTABLE);
    auto &block = s.uniformBlocks[blockId];
    block.values.clear();
    lua_pushnil(L);
    while (lua_next(L, 4) != 0)
    {
        if (lua_isstring(L, -2))
        {
            const char *name = lua_tostring(L, -2);
            CustomUniform u;
            if (parseLuaUniform(L, -1, u))
                block.values[name] = std::move(u);
        }
        lua_pop(L, 1);
    }
    return 0;
}

int setUniformOp(lua_State *L, Scene &s)
{
    // setUniform(handle, blockId, name, valueOrNil)
    uint32_t blockId = uint32_t(index(L, number(L, 3), 10000000));
    const char *name = luaL_checkstring(L, 4);
    auto &block = s.uniformBlocks[blockId];
    if (lua_isnoneornil(L, 5))
    {
        block.values.erase(name);
        return 0;
    }
    CustomUniform &u = block.values[name];
    if (!parseLuaUniform(L, 5, u))
        return luaL_error(L, "Scene3D: invalid uniform value for '%s'", name);
    return 0;
}

int setInstances(lua_State *L, Node &n)
{
    // instances(handle, nodeId, count, flatData)
    // flatData has count * 16 floats: 3x4 affine row-major (x4, y4, z4) + rgba (4)
    unsigned count = unsigned((std::max)(0.f, number(L, 4)));
    if (count == 0)
    {
        n.instanced.reset();
        n.dirty = true;
        return 0;
    }
    if (count > 65535)
        return luaL_error(L, "Scene3D: instanced count limit 65535");
    unsigned len = length(L, 5);
    if (len != count * 16)
        return luaL_error(L, "Scene3D: instances expects 16 floats per instance");
    if (!n.instanced)
        n.instanced.reset(new InstancedData);
    auto &rows = n.instanced->rows;
    rows.resize(count);
    for (unsigned i = 0; i < count; ++i)
    {
        unsigned b = i * 16 + 1;
        auto &r = rows[i];
        r.x = {field(L, 5, b), field(L, 5, b + 1), field(L, 5, b + 2), field(L, 5, b + 3)};
        r.y = {field(L, 5, b + 4), field(L, 5, b + 5), field(L, 5, b + 6), field(L, 5, b + 7)};
        r.z = {field(L, 5, b + 8), field(L, 5, b + 9), field(L, 5, b + 10), field(L, 5, b + 11)};
        r.tint = {field(L, 5, b + 12), field(L, 5, b + 13), field(L, 5, b + 14), field(L, 5, b + 15)};
    }
    n.instanced->boundsDirty = true;
    n.instanced->pickDirty = true;
    n.dirty = true;
    return 0;
}

int animate(lua_State *L, Node &n)
{
    auto count = length(L, 4);
    const int layer = int(optNumber(L, 10, 0.f));
    const bool clearAll = lua_isnoneornil(L, 10);
    if (count == 0)
    {
        if (clearAll)
            n.motions.clear();
        else
            n.motions.erase(std::remove_if(n.motions.begin(), n.motions.end(),
                                           [layer](const Motion &m) { return m.layer == layer; }),
                            n.motions.end());
        return 0;
    }
    const float duration = number(L, 5), speed = number(L, 6), phase = number(L, 7), fade = number(L, 8);
    if (duration <= 0 || speed <= 0 || phase < 0 || phase > 1 || fade < 0 || count > 24)
        return luaL_error(L, "Scene3D: invalid playback");

    uint8_t loopMode = LOOP_ONCE;
    if (lua_isboolean(L, 9))
        loopMode = lua_toboolean(L, 9) ? LOOP_REPEAT : LOOP_ONCE;
    else if (lua_isnumber(L, 9))
        loopMode = uint8_t((std::max)(0, (std::min)(2, int(lua_tonumber(L, 9)))));

    const bool additive = !lua_isnoneornil(L, 11) && lua_toboolean(L, 11) != 0;
    const uint32_t token = uint32_t((std::max)(0.f, optNumber(L, 12, 0.f)));

    Motion m;
    m.layer = layer;
    m.token = token;
    m.duration = duration;
    m.speed = speed;
    m.time = phase * duration;
    m.loopMode = loopMode;
    m.fade = fade;
    m.additive = additive;

    for (unsigned i = 1; i <= count; ++i)
    {
        lua_rawgeti(L, 4, i);
        unsigned size = length(L, -1);
        if (size < 3 || size > 65536)
            return luaL_error(L, "Scene3D: expected two or more keyframes");
        int channel = int(index(L, field(L, -1, 1), 27)) - 1;
        Track track;
        track.channel = channel;
        if (channel >= 0 && channel < 9)
            track.start = n.pose[channel];
        else if (channel == 9)
            track.startQuat = n.useQuaternion ? n.quat : Quaternion(n.local);
        else if (channel >= 13 && channel <= 16)
            track.start = n.color[channel - 13];
        else if (channel == 17)
            track.start = n.emissiveIntensity;
        else if (channel == 18)
            track.start = n.enabled ? 1.f : 0.f;
        else if (channel >= 19 && channel <= 26 && n.morph && size_t(channel - 19) < n.morph->weights.size())
            track.start = n.morph->weights[channel - 19];

        // Optional metadata on track table: track.interp, track.times
        lua_getfield(L, -1, "interp");
        if (lua_isnumber(L, -1))
            track.interp = uint8_t((std::max)(0, (std::min)(3, int(lua_tonumber(L, -1)))));
        lua_pop(L, 1);

        lua_getfield(L, -1, "times");
        if (lua_istable(L, -1))
        {
            unsigned tn = length(L, -1);
            track.times.reserve(tn);
            for (unsigned tk = 1; tk <= tn; ++tk)
                track.times.push_back(field(L, -1, tk));
        }
        lua_pop(L, 1);

        track.keys.reserve(size - 1);
        for (unsigned k = 2; k <= size; ++k)
            track.keys.push_back(field(L, -1, k));
        m.tracks.push_back(std::move(track));
        lua_pop(L, 1);
    }

    // Replace existing motion on same layer
    auto it = std::find_if(n.motions.begin(), n.motions.end(),
                           [layer](const Motion &existing) { return existing.layer == layer; });
    if (it != n.motions.end())
        *it = std::move(m);
    else
    {
        n.motions.push_back(std::move(m));
        std::stable_sort(n.motions.begin(), n.motions.end(),
                         [](const Motion &a, const Motion &b) { return a.layer < b.layer; });
    }
    n.dirty = true;
    return 0;
}

int skin(lua_State *L, Scene &s, unsigned id)
{
    auto &n = s.nodes[id];
    unsigned size = length(L, 4);
    if (!n.geometry || size != s.shapes[n.geometry].vertices.size())
        return luaL_error(L, "Scene3D: one set of weights per vertex required");
    for (unsigned i = 1; i <= size; ++i)
    {
        lua_rawgeti(L, 4, i);
        unsigned len = length(L, 5);
        if (len < 2 || len > 8 || len % 2)
            return luaL_error(L, "Scene3D: expected 1-4 joint/weight pairs");
        float sum = 0;
        for (unsigned k = 1; k < len; k += 2)
        {
            auto joint = index(L, field(L, 5, k), unsigned(s.nodes.size() - 1));
            float w = field(L, 5, k + 1);
            if (w < 0 || s.nodes[joint].parent < 0)
                return luaL_error(L, "Scene3D: bad weight or joint");
            sum += w;
        }
        if (std::abs(sum - 1) > .0001f)
            return luaL_error(L, "Scene3D: weights must sum to one");
        lua_pop(L, 1);
    }
    s.update(0, false);
    if (n.skin)
        s.batches.clear();
    n.skin.reset(new Skin);
    auto &weights = n.skin->weights;
    weights.resize(size);
    for (unsigned i = 1; i <= size; ++i)
    {
        lua_rawgeti(L, 4, i);
        unsigned len = length(L, 5);
        for (unsigned k = 1; k < len; k += 2)
            weights[i - 1].push_back({unsigned(field(L, 5, k)), field(L, 5, k + 1)});
        lua_pop(L, 1);
    }
    s.bind(id);
    return 0;
}

int dispatch(lua_State *L)
{
    if (ParaScripting::CNPLScriptingState::GetRuntimeStateFromLuaState(L) !=
        NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState())
        return luaL_error(L, "Scene3D: main runtime required");
    const char *op = luaL_checkstring(L, 1);
    auto &all = Scenes();
    if (!strcmp(op, "dataTexture"))
        return dataTexture(L);
    if (!strcmp(op, "getShaderSource"))
    {
        std::string src = GetBaseShaderSource();
        lua_pushlstring(L, src.data(), src.size());
        return 1;
    }
    if (!strcmp(op, "compileShader"))
    {
        const char *key = luaL_checkstring(L, 2);
        size_t srcLen = 0;
        const char *src = luaL_checklstring(L, 3, &srcLen);
        std::string err;
        bool ok = CompileCustomShader(key, std::string(src, srcLen), err);
        lua_pushboolean(L, ok);
        if (!ok)
        {
            lua_pushstring(L, err.c_str());
            return 2;
        }
        return 1;
    }
    if (!strcmp(op, "create"))
    {
        static unsigned sequence = 0;
        auto origin = dvectorAt(L, 2);
        float unit = number(L, 5);
        if (unit <= 0)
            return luaL_error(L, "Scene3D: positive unit required");
        auto &s = all[++sequence];
        s.origin = origin;
        s.unit = unit;
        s.geometryLOD = lua_isnoneornil(L, 6) || lua_toboolean(L, 6);
        lua_pushinteger(L, sequence);
        return 1;
    }
    auto it = all.find(index(L, number(L, 2), 10000000));
    if (!strcmp(op, "alive"))
    {
        lua_pushboolean(L, it != all.end());
        return 1;
    }
    if (it == all.end())
        return luaL_error(L, "Scene3D: disposed scene");
    Scene &s = it->second;
    if (!strcmp(op, "dispose"))
    {
        all.erase(it);
        return 0;
    }
    if (!strcmp(op, "geometry"))
        return geometry(L, s);
    if (!strcmp(op, "updateGeometry"))
        return updateGeometry(L, s);
    if (!strcmp(op, "disposeGeometry"))
    {
        s.disposeGeometry(index(L, number(L, 3), 65536));
        return 0;
    }
    if (!strcmp(op, "setUniforms"))
        return setUniformsOp(L, s);
    if (!strcmp(op, "setUniform"))
        return setUniformOp(L, s);
    if (!strcmp(op, "clipPlanes"))
    {
        if (lua_isnoneornil(L, 3))
        {
            s.activeClipPlanes = 0;
            s.clipIntersection = false;
            for (auto &pl : s.clipPlanes)
                pl = Vector4(0, 0, 0, 1);
            return 0;
        }
        unsigned count = length(L, 3);
        if (count > Scene::MAX_CLIP_PLANES)
            return luaL_error(L, "Scene3D: up to 4 clip planes supported");
        s.activeClipPlanes = uint8_t(count);
        s.clipIntersection = !lua_isnoneornil(L, 4) && lua_toboolean(L, 4) != 0;
        for (unsigned i = 0; i < Scene::MAX_CLIP_PLANES; ++i)
        {
            if (i < count)
            {
                lua_rawgeti(L, 3, i + 1);
                luaL_checktype(L, -1, LUA_TTABLE);
                Vector3 pn(field(L, -1, 1), field(L, -1, 2), field(L, -1, 3));
                float pd = field(L, -1, 4);
                float len = pn.length();
                if (len > 1e-6f)
                    s.clipPlanes[i] = Vector4(pn.x / len, pn.y / len, pn.z / len, pd / len);
                else
                    s.clipPlanes[i] = Vector4(0, 0, 0, 1);
                lua_pop(L, 1);
            }
            else
            {
                s.clipPlanes[i] = Vector4(0, 0, 0, 1);
            }
        }
        return 0;
    }
    if (!strcmp(op, "sync"))
        return sync(L, s);
    if (!strcmp(op, "setOrigin"))
    {
        s.origin = dvectorAt(L, 3);
        return 0;
    }
    if (!strcmp(op, "follow"))
    {
        if (lua_isnoneornil(L, 3) || (lua_isstring(L, 3) && !*lua_tostring(L, 3)))
        {
            s.followObject.clear();
            s.followOffset = Vector3::ZERO;
        }
        else
        {
            s.followObject = luaL_checkstring(L, 3);
            s.followOffset = Vector3(optNumber(L, 4, 0.f), optNumber(L, 5, 0.f), optNumber(L, 6, 0.f));
        }
        return 0;
    }
    if (!strcmp(op, "pause"))
    {
        s.paused = lua_toboolean(L, 3) != 0;
        return 0;
    }
    if (!strcmp(op, "step"))
    {
        float dt = number(L, 3);
        if (dt >= 0)
            s.update(dt, true);
        return 0;
    }
    if (!strcmp(op, "lamp"))
    {
        const unsigned slot = lua_gettop(L) >= 10 ? index(L, number(L, 10), Scene::MaxPointLights) : 1;
        const auto pos = vectorAt(L, 3), color = vectorAt(L, 6);
        const float radius = (std::max)(.001f, number(L, 9));
        if (slot > s.lamps.size())
            s.lamps.resize(slot);
        auto &lamp = s.lamps[slot - 1];
        lamp.radius = radius;
        lamp.position = pos;
        lamp.color = color;
        if (slot <= Scene::MAX_LIGHTS)
        {
            auto &lt = s.lights[slot - 1];
            lt.radius = radius;
            lt.position = pos;
            lt.color = color;
            lt.nodeId = 0;
            lt.type = (color.x + color.y + color.z) > 0.f ? 1 : 0;
        }
        return 0;
    }
    if (!strcmp(op, "lamps"))
    {
        // Flat [x,y,z,r,g,b,radius] tuples. Validate before replacing the live lights.
        unsigned fields = length(L, 3);
        if (fields % 7 || fields > Scene::MaxPointLights * 7)
            return luaL_error(L, "Scene3D: invalid point light array");
        s.pendingLamps.resize(fields / 7);
        for (unsigned i = 0; i < fields; i += 7)
        {
            auto &lamp = s.pendingLamps[i / 7];
            lamp.position = Vector3(field(L, 3, i + 1), field(L, 3, i + 2), field(L, 3, i + 3));
            lamp.color = Vector3(field(L, 3, i + 4), field(L, 3, i + 5), field(L, 3, i + 6));
            lamp.radius = field(L, 3, i + 7);
            if (lamp.radius <= 0 || lamp.color.x < 0 || lamp.color.y < 0 || lamp.color.z < 0)
                return luaL_error(L, "Scene3D: invalid point light");
        }
        if (s.pendingLamps.size() < 4)
            s.pendingLamps.resize(4);
        s.lamps.swap(s.pendingLamps);
        for (unsigned slot = 0; slot < Scene::MAX_LIGHTS; ++slot)
        {
            auto &lt = s.lights[slot];
            if (lt.type == 2 || lt.type == 3)
                continue;
            if (slot < s.lamps.size() && (s.lamps[slot].color.x + s.lamps[slot].color.y + s.lamps[slot].color.z) > 0.f)
            {
                lt.type = 1;
                lt.nodeId = 0;
                lt.position = s.lamps[slot].position;
                lt.color = s.lamps[slot].color;
                lt.radius = s.lamps[slot].radius;
            }
            else
            {
                lt.type = 0;
                lt.nodeId = 0;
                lt.color = Vector3::ZERO;
            }
        }
        return 0;
    }
    if (!strcmp(op, "light"))
    {
        // light(handle, slot, type, nodeId, px, py, pz, dx, dy, dz, r, g, b, radius, angle, penumbra)
        const unsigned slot = index(L, number(L, 3), Scene::MAX_LIGHTS);
        const int ltype = int(number(L, 4));
        if (ltype < 0 || ltype > 4)
            return luaL_error(L, "Scene3D: invalid light type");
        auto &lt = s.lights[slot - 1];
        lt.type = uint8_t(ltype);
        if (ltype == 0)
        {
            lt.color = Vector3::ZERO;
            lt.nodeId = 0;
            if (slot <= s.lamps.size())
                s.lamps[slot - 1].color = Vector3::ZERO;
            return 0;
        }
        const unsigned nodeId = unsigned((std::max)(0.f, optNumber(L, 5, 0.f)));
        lt.nodeId = nodeId;
        lt.position = Vector3(optNumber(L, 6, 0.f), optNumber(L, 7, 0.f), optNumber(L, 8, 0.f));
        lt.direction = Vector3(optNumber(L, 9, 0.f), optNumber(L, 10, -1.f), optNumber(L, 11, 0.f));
        lt.localDirection = lt.direction;
        if (lt.localDirection.normalise() < 1e-6f)
            lt.localDirection = Vector3(0, 0, -1);
        lt.color = Vector3(optNumber(L, 12, 1.f), optNumber(L, 13, 1.f), optNumber(L, 14, 1.f));
        lt.radius = (std::max)(.001f, optNumber(L, 15, 10.f));
        if (ltype == 4)
        {
            lt.angle = (std::max)(0.05f, (std::min)(100.f, optNumber(L, 16, 2.f)));
            lt.penumbra = (std::max)(0.05f, (std::min)(100.f, optNumber(L, 17, 2.f)));
        }
        else
        {
            lt.angle = (std::max)(.01f, (std::min)(1.56f, optNumber(L, 16, 0.785398f)));
            lt.penumbra = (std::max)(0.f, (std::min)(1.f, optNumber(L, 17, 0.25f)));
        }
        if (ltype == 1)
        {
            if (slot > s.lamps.size())
                s.lamps.resize(slot);
            s.lamps[slot - 1] = {lt.position, lt.color, lt.radius};
        }
        else if (slot <= s.lamps.size())
        {
            s.lamps[slot - 1].color = Vector3::ZERO;
        }
        return 0;
    }
    if (!strcmp(op, "environment"))
    {
        const auto sky = vectorAt(L, 3), ground = vectorAt(L, 6);
        s.skyColor = sky;
        s.groundColor = ground;
        return 0;
    }
    if (!strcmp(op, "capture"))
    {
        s.capture = index(L, number(L, 3), 60000);
        s.frameTimes.clear();
        s.frameTimes.reserve(s.capture);
        s.previousFrame = {};
        return 0;
    }
    if (!strcmp(op, "frames"))
    {
        lua_createtable(L, int(s.frameTimes.size()), 0);
        int i = 0;
        for (double ms : s.frameTimes)
        {
            lua_pushnumber(L, ms);
            lua_rawseti(L, -2, ++i);
        }
        return 1;
    }
    if (!strcmp(op, "events"))
    {
        lua_createtable(L, int(s.events.size()), 0);
        int i = 0;
        for (const auto &ev : s.events)
        {
            lua_createtable(L, 3, 0);
            lua_pushinteger(L, ev.nodeId);
            lua_rawseti(L, -2, 1);
            lua_pushinteger(L, ev.token);
            lua_rawseti(L, -2, 2);
            lua_pushinteger(L, ev.kind);
            lua_rawseti(L, -2, 3);
            lua_rawseti(L, -2, ++i);
        }
        s.events.clear();
        return 1;
    }
    if (!strcmp(op, "geometryLOD"))
    {
        s.geometryLOD = lua_toboolean(L, 3) != 0;
        return 0;
    }
#ifdef SUPPORT_FBX_MODEL_FILE
    if (!strcmp(op, "importModel"))
    {
        // importModel(handle, dataOrPath, hint, startGeoId, opts)
        size_t dataLen = 0;
        const char *dataPtr = luaL_checklstring(L, 3, &dataLen);
        std::string hint;
        if (lua_isstring(L, 4))
            hint = lua_tostring(L, 4);
        for (char &ch : hint)
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        unsigned nextGeoId = lua_isnumber(L, 5) ? index(L, number(L, 5), 65536) : 1u;

        bool fromFileSet = false, fromFile = false, flat = false;
        std::string mtlText;
        std::unordered_map<std::string, std::string> extraFiles;
        auto normKey = [](const std::string &raw) {
            std::string k = raw;
            for (char &c : k)
            {
                if (c == '\\')
                    c = '/';
                else
                    c = char(std::tolower(static_cast<unsigned char>(c)));
            }
            return k;
        };
        auto baseName = [](const std::string &k) {
            auto p = k.find_last_of('/');
            return p == std::string::npos ? k : k.substr(p + 1);
        };
        if (lua_istable(L, 6))
        {
            lua_getfield(L, 6, "fromFile");
            if (!lua_isnil(L, -1))
            {
                fromFileSet = true;
                fromFile = lua_toboolean(L, -1) != 0;
            }
            lua_pop(L, 1);

            lua_getfield(L, 6, "flat");
            flat = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);

            lua_getfield(L, 6, "mtl");
            if (lua_isstring(L, -1))
            {
                size_t ml = 0;
                const char *mp = lua_tolstring(L, -1, &ml);
                mtlText.assign(mp, ml);
            }
            lua_pop(L, 1);

            lua_getfield(L, 6, "files");
            if (lua_istable(L, -1))
            {
                lua_pushnil(L);
                while (lua_next(L, -2))
                {
                    if (lua_isstring(L, -2) && lua_isstring(L, -1))
                    {
                        size_t fl = 0;
                        const char *fp = lua_tolstring(L, -1, &fl);
                        extraFiles[normKey(lua_tostring(L, -2))] = std::string(fp, fl);
                    }
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }

        if (!fromFileSet)
        {
            bool looksLikePath = (dataLen > 0 && dataLen < 512 && std::memchr(dataPtr, '\0', dataLen) == nullptr &&
                                  std::memchr(dataPtr, '\n', dataLen) == nullptr && std::memchr(dataPtr, '\r', dataLen) == nullptr);
            if (looksLikePath)
            {
                std::string cand(dataPtr, dataLen);
                if (CParaFile::DoesFileExist(cand.c_str(), true, true))
                    fromFile = true;
            }
        }

        class BufferIOStream final : public Assimp::IOStream
        {
        public:
            std::string buf;
            size_t pos = 0;
            BufferIOStream(std::string b) : buf(std::move(b)) {}
            size_t Read(void *pvBuffer, size_t pSize, size_t pCount) override
            {
                if (!pSize || !pCount || pos >= buf.size())
                    return 0;
                size_t avail = (buf.size() - pos) / pSize;
                size_t cnt = (std::min)(pCount, avail);
                if (cnt > 0)
                {
                    std::memcpy(pvBuffer, buf.data() + pos, cnt * pSize);
                    pos += cnt * pSize;
                }
                return cnt;
            }
            size_t Write(const void *, size_t, size_t) override { return 0; }
            aiReturn Seek(size_t pOffset, aiOrigin pOrigin) override
            {
                size_t target = pos;
                if (pOrigin == aiOrigin_SET)
                    target = pOffset;
                else if (pOrigin == aiOrigin_CUR)
                    target = pos + pOffset;
                else if (pOrigin == aiOrigin_END)
                    target = buf.size() + pOffset;
                if (target > buf.size())
                    return aiReturn_FAILURE;
                pos = target;
                return aiReturn_SUCCESS;
            }
            size_t Tell() const override { return pos; }
            size_t FileSize() const override { return buf.size(); }
            void Flush() override {}
        };

        class Scene3DIOSystem final : public Assimp::IOSystem
        {
        public:
            std::unordered_map<std::string, std::string> mem;
            static std::string norm(const char *p)
            {
                std::string s = p ? p : "";
                for (char &c : s)
                {
                    if (c == '\\')
                        c = '/';
                    else
                        c = char(std::tolower(static_cast<unsigned char>(c)));
                }
                while (s.size() >= 2 && s[0] == '.' && s[1] == '/')
                    s.erase(0, 2);
                return s;
            }
            const std::string *findMem(const char *p) const
            {
                std::string k = norm(p);
                auto it = mem.find(k);
                if (it != mem.end())
                    return &it->second;
                auto slash = k.find_last_of('/');
                if (slash != std::string::npos)
                {
                    auto it2 = mem.find(k.substr(slash + 1));
                    if (it2 != mem.end())
                        return &it2->second;
                }
                return nullptr;
            }
            bool Exists(const char *pFile) const override
            {
                if (findMem(pFile))
                    return true;
                return pFile && CParaFile::DoesFileExist(pFile, true, true);
            }
            char getOsSeparator() const override { return '/'; }
            Assimp::IOStream *Open(const char *pFile, const char *) override
            {
                if (const std::string *m = findMem(pFile))
                    return new BufferIOStream(*m);
                if (!pFile)
                    return nullptr;
                CParaFile f(pFile);
                if (!f.isEof() && f.getSize() > 0 && f.getBuffer())
                    return new BufferIOStream(std::string(f.getBuffer(), size_t(f.getSize())));
                return nullptr;
            }
            void Close(Assimp::IOStream *pFile) override { delete pFile; }
        };

        Assimp::Importer importer;
        auto *ioSys = new Scene3DIOSystem();
        for (auto &kv : extraFiles)
        {
            ioSys->mem[kv.first] = kv.second;
            ioSys->mem[baseName(kv.first)] = kv.second;
        }
        if (!mtlText.empty())
            ioSys->mem["__scene3d_mem__.mtl"] = mtlText;

        std::string targetPath;
        if (fromFile)
        {
            targetPath.assign(dataPtr, dataLen);
        }
        else
        {
            if (hint.empty())
            {
                if (dataLen >= 4 && std::memcmp(dataPtr, "glTF", 4) == 0)
                    hint = "glb";
                else if (dataLen >= 3 && std::memcmp(dataPtr, "ply", 3) == 0)
                    hint = "ply";
                else if (dataLen >= 1 && dataPtr[0] == '{')
                    hint = "gltf";
                else if (dataLen >= 5 && std::memcmp(dataPtr, "solid", 5) == 0)
                    hint = "stl";
                else
                    hint = "obj";
            }
            std::string body(dataPtr, dataLen);
            if (hint == "obj" && !mtlText.empty())
            {
                // If OBJ already references `mtllib <name>`, map that name to mtlText too; otherwise prepend mtllib.
                size_t mtlPos = body.find("mtllib ");
                if (mtlPos != std::string::npos)
                {
                    size_t eol = body.find_first_of("\r\n", mtlPos + 7);
                    std::string ref = body.substr(mtlPos + 7, eol == std::string::npos ? std::string::npos : eol - (mtlPos + 7));
                    while (!ref.empty() && std::isspace(static_cast<unsigned char>(ref.back())))
                        ref.pop_back();
                    if (!ref.empty())
                        ioSys->mem[normKey(ref)] = mtlText;
                }
                else
                {
                    body = std::string("mtllib __scene3d_mem__.mtl\n") + body;
                }
            }
            targetPath = "__scene3d_mem__." + hint;
            ioSys->mem[normKey(targetPath)] = std::move(body);
        }

        importer.SetIOHandler(ioSys);
        importer.SetPropertyInteger(AI_CONFIG_PP_SLM_VERTEX_LIMIT, 65000);
        unsigned ppFlags = aiProcess_Triangulate | aiProcess_SortByPType | aiProcess_SplitLargeMeshes;
        if (flat)
        {
            importer.SetPropertyInteger(AI_CONFIG_PP_RVC_FLAGS, aiComponent_NORMALS);
            ppFlags |= aiProcess_RemoveComponent | aiProcess_GenNormals;
        }
        else
        {
            ppFlags |= aiProcess_JoinIdenticalVertices | aiProcess_GenSmoothNormals;
        }

        const aiScene *aiSc = importer.ReadFile(targetPath, ppFlags);
        if (!aiSc || !aiSc->mRootNode)
            return luaL_error(L, "Scene3D: Assimp import failed: %s", importer.GetErrorString());

        auto toByte = [](float c) -> uint8_t {
            float clamped = (std::max)(0.f, (std::min)(1.f, c));
            return uint8_t(clamped * 255.f + 0.5f);
        };

        lua_createtable(L, 0, 4);

        // 1. Upload every triangle mesh directly into native Scene3D::Scene::shapes (zero Lua vertex marshaling)
        lua_createtable(L, int(aiSc->mNumMeshes), 0);
        for (unsigned mi = 0; mi < aiSc->mNumMeshes; ++mi)
        {
            const aiMesh *m = aiSc->mMeshes[mi];
            if (!m || m->mNumVertices == 0 || m->mNumFaces == 0 || m->mNumVertices > 65535)
                continue;
            unsigned triCount = 0;
            for (unsigned fi = 0; fi < m->mNumFaces; ++fi)
                if (m->mFaces[fi].mNumIndices == 3)
                    ++triCount;
            if (!triCount)
                continue;

            while (nextGeoId <= 65536 && s.shapes.count(nextGeoId))
                ++nextGeoId;
            if (nextGeoId > 65536)
                return luaL_error(L, "Scene3D: geometry id limit exceeded");
            unsigned gid = nextGeoId++;

            Geometry &g = s.shapes[gid];
            g.topology = TOPOLOGY_TRIANGLES;
            g.closed = false;
            g.dynamic = false;
            g.hasVertexColor = m->HasVertexColors(0);
            g.bounds.reset();
            g.vertices.reserve(m->mNumVertices);
            const bool hasNormals = m->HasNormals();
            const bool hasUv = m->HasTextureCoords(0);
            const bool hasCol = m->HasVertexColors(0);
            for (unsigned vi = 0; vi < m->mNumVertices; ++vi)
            {
                const aiVector3D &p = m->mVertices[vi];
                Vector3 pos(p.x, p.y, p.z);
                Vector3 nrm(0.f, 1.f, 0.f);
                if (hasNormals)
                {
                    const aiVector3D &n = m->mNormals[vi];
                    nrm = Vector3(n.x, n.y, n.z);
                    if (nrm.normalise() < 1e-6f)
                        nrm = Vector3(0.f, 1.f, 0.f);
                }
                Vector2 uv(0.f, 0.f);
                if (hasUv)
                    uv = Vector2(m->mTextureCoords[0][vi].x, m->mTextureCoords[0][vi].y);
                Vertex vtx;
                vtx.p = pos;
                vtx.n = nrm;
                vtx.uv = uv;
                if (hasCol)
                {
                    const aiColor4D &c = m->mColors[0][vi];
                    vtx.color[0] = toByte(c.r);
                    vtx.color[1] = toByte(c.g);
                    vtx.color[2] = toByte(c.b);
                    vtx.color[3] = toByte(c.a);
                }
                g.vertices.push_back(vtx);
                g.bounds.add(pos);
            }
            g.indices.reserve(triCount * 3);
            for (unsigned fi = 0; fi < m->mNumFaces; ++fi)
            {
                const aiFace &f = m->mFaces[fi];
                if (f.mNumIndices == 3)
                {
                    g.indices.push_back(uint16_t(f.mIndices[0]));
                    g.indices.push_back(uint16_t(f.mIndices[1]));
                    g.indices.push_back(uint16_t(f.mIndices[2]));
                }
            }

            lua_createtable(L, 0, 5);
            lua_pushinteger(L, int(gid));
            lua_setfield(L, -2, "id");
            lua_pushinteger(L, int(triCount));
            lua_setfield(L, -2, "triangles");
            lua_pushinteger(L, int(m->mNumVertices));
            lua_setfield(L, -2, "vertexCount");
            lua_pushinteger(L, int(m->mMaterialIndex + 1));
            lua_setfield(L, -2, "materialIndex");
            lua_pushstring(L, m->mName.C_Str());
            lua_setfield(L, -2, "name");
            lua_rawseti(L, -2, int(mi + 1));
        }
        lua_setfield(L, -2, "meshes");

        // 2. Extract PBR / classic materials
        lua_createtable(L, int(aiSc->mNumMaterials), 0);
        for (unsigned mi = 0; mi < aiSc->mNumMaterials; ++mi)
        {
            const aiMaterial *mat = aiSc->mMaterials[mi];
            lua_createtable(L, 0, 10);
            aiString mname;
            if (mat->Get(AI_MATKEY_NAME, mname) == AI_SUCCESS)
            {
                lua_pushstring(L, mname.C_Str());
                lua_setfield(L, -2, "name");
            }
            aiColor4D baseCol(0.85f, 0.85f, 0.88f, 1.f);
            bool hasBase = (mat->Get(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_BASE_COLOR_FACTOR, baseCol) == AI_SUCCESS);
            if (!hasBase)
            {
                aiColor3D kd(0.85f, 0.85f, 0.88f);
                if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, kd) == AI_SUCCESS)
                    baseCol = aiColor4D(kd.r, kd.g, kd.b, 1.f);
            }
            lua_createtable(L, 3, 0);
            lua_pushnumber(L, (std::max)(0.f, (std::min)(1.f, baseCol.r))); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, (std::max)(0.f, (std::min)(1.f, baseCol.g))); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, (std::max)(0.f, (std::min)(1.f, baseCol.b))); lua_rawseti(L, -2, 3);
            lua_setfield(L, -2, "color");

            float opacity = baseCol.a;
            float matOp = 1.f;
            if (mat->Get(AI_MATKEY_OPACITY, matOp) == AI_SUCCESS)
                opacity = (std::min)(opacity, matOp);
            lua_pushnumber(L, (std::max)(0.f, (std::min)(1.f, opacity)));
            lua_setfield(L, -2, "opacity");

            float metal = 0.1f, rough = 0.52f;
            bool hasPbrM = (mat->Get(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_METALLIC_FACTOR, metal) == AI_SUCCESS);
            bool hasPbrR = (mat->Get(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_ROUGHNESS_FACTOR, rough) == AI_SUCCESS);
            if (!hasPbrR)
            {
                float shininess = 0.f;
                if (mat->Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS && shininess > 0.f)
                    rough = (std::max)(0.06f, (std::min)(0.95f, 1.f - std::sqrt((std::min)(1000.f, shininess) / 1000.f) * 0.88f));
            }
            if (!hasPbrM)
            {
                aiColor3D ks(0.f, 0.f, 0.f);
                if (mat->Get(AI_MATKEY_COLOR_SPECULAR, ks) == AI_SUCCESS)
                {
                    float spec = (ks.r + ks.g + ks.b) / 3.f;
                    if (spec > 0.55f)
                    {
                        lua_pushnumber(L, (std::min)(1.f, (spec - 0.5f) * 1.6f));
                        lua_setfield(L, -2, "clearcoat");
                    }
                }
            }
            lua_pushnumber(L, (std::max)(0.f, (std::min)(1.f, metal)));
            lua_setfield(L, -2, "metalness");
            lua_pushnumber(L, (std::max)(0.f, (std::min)(1.f, rough)));
            lua_setfield(L, -2, "roughness");

            aiColor3D ke(0.f, 0.f, 0.f);
            if (mat->Get(AI_MATKEY_COLOR_EMISSIVE, ke) == AI_SUCCESS && (ke.r + ke.g + ke.b) > 0.001f)
            {
                float peak = (std::max)(1.f, (std::max)(ke.r, (std::max)(ke.g, ke.b)));
                lua_createtable(L, 3, 0);
                lua_pushnumber(L, (std::min)(1.f, ke.r / peak)); lua_rawseti(L, -2, 1);
                lua_pushnumber(L, (std::min)(1.f, ke.g / peak)); lua_rawseti(L, -2, 2);
                lua_pushnumber(L, (std::min)(1.f, ke.b / peak)); lua_rawseti(L, -2, 3);
                lua_setfield(L, -2, "emissive");
                lua_pushnumber(L, peak > 1.001f ? peak : 1.6f);
                lua_setfield(L, -2, "emissiveIntensity");
            }
            int twoSided = 0;
            if (mat->Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS && twoSided)
            {
                lua_pushstring(L, "double");
                lua_setfield(L, -2, "side");
            }
            lua_rawseti(L, -2, int(mi + 1));
        }
        lua_setfield(L, -2, "materials");

        // 3. Extract hierarchical node tree with decomposed TRS transforms
        std::function<void(const aiNode *)> pushNode = [&](const aiNode *an) {
            lua_createtable(L, 0, 6);
            lua_pushstring(L, an->mName.C_Str());
            lua_setfield(L, -2, "name");
            aiVector3D sc, pos;
            aiQuaternion rot;
            an->mTransformation.Decompose(sc, rot, pos);
            lua_createtable(L, 3, 0);
            lua_pushnumber(L, pos.x); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, pos.y); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, pos.z); lua_rawseti(L, -2, 3);
            lua_setfield(L, -2, "translation");
            lua_createtable(L, 4, 0);
            lua_pushnumber(L, rot.x); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, rot.y); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, rot.z); lua_rawseti(L, -2, 3);
            lua_pushnumber(L, rot.w); lua_rawseti(L, -2, 4);
            lua_setfield(L, -2, "rotation");
            lua_createtable(L, 3, 0);
            lua_pushnumber(L, sc.x); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, sc.y); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, sc.z); lua_rawseti(L, -2, 3);
            lua_setfield(L, -2, "scale");

            lua_createtable(L, int(an->mNumMeshes), 0);
            for (unsigned i = 0; i < an->mNumMeshes; ++i)
            {
                lua_pushinteger(L, int(an->mMeshes[i] + 1));
                lua_rawseti(L, -2, int(i + 1));
            }
            lua_setfield(L, -2, "meshes");

            lua_createtable(L, int(an->mNumChildren), 0);
            for (unsigned i = 0; i < an->mNumChildren; ++i)
            {
                pushNode(an->mChildren[i]);
                lua_rawseti(L, -2, int(i + 1));
            }
            lua_setfield(L, -2, "children");
        };
        pushNode(aiSc->mRootNode);
        lua_setfield(L, -2, "root");

        lua_pushinteger(L, int(nextGeoId));
        lua_setfield(L, -2, "nextGeoId");
        return 1;
    }

    if (!strcmp(op, "exportModel"))
    {
        // exportModel(handle, formatId, itemsTable) -> exported bytes string
        // formatId: "stl", "stlb", "obj", "ply", "gltf2", "glb2" (aliases: "glb"->"glb2", "gltf"->"gltf2")
        // itemsTable: array of {geoId = id, nodeId = optionalNodeId, name = optionalName}
        const char *rawFmt = luaL_checkstring(L, 3);
        std::string fmt(rawFmt);
        for (char &c : fmt)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        if (fmt == "glb")
            fmt = "glb2";
        else if (fmt == "gltf")
            fmt = "gltf2";

        luaL_checktype(L, 4, LUA_TTABLE);
        unsigned itemCount = unsigned(lua_objlen(L, 4));
        if (!itemCount)
            return luaL_error(L, "Scene3D: exportModel requires at least one geometry/node item");

        s.update(0, false);

        aiScene outScene;
        outScene.mNumMaterials = 1;
        outScene.mMaterials = new aiMaterial *[1];
        outScene.mMaterials[0] = new aiMaterial();
        aiString defMatName("scene3d_default");
        outScene.mMaterials[0]->AddProperty(&defMatName, AI_MATKEY_NAME);

        std::vector<aiMesh *> builtMeshes;
        builtMeshes.reserve(itemCount);
        for (unsigned k = 1; k <= itemCount; ++k)
        {
            lua_rawgeti(L, 4, int(k));
            if (!lua_istable(L, -1))
            {
                lua_pop(L, 1);
                continue;
            }
            lua_getfield(L, -1, "geoId");
            unsigned gid = lua_isnumber(L, -1) ? unsigned(lua_tonumber(L, -1)) : 0u;
            lua_pop(L, 1);

            lua_getfield(L, -1, "nodeId");
            unsigned nid = lua_isnumber(L, -1) ? unsigned(lua_tonumber(L, -1)) : 0u;
            lua_pop(L, 1);

            std::string mname = "mesh_" + std::to_string(k);
            lua_getfield(L, -1, "name");
            if (lua_isstring(L, -1))
                mname = lua_tostring(L, -1);
            lua_pop(L, 1);
            lua_pop(L, 1);

            if (!gid && nid > 0 && nid < s.nodes.size())
                gid = s.nodes[nid].geometry;
            auto git = s.shapes.find(gid);
            if (git == s.shapes.end() || git->second.topology != TOPOLOGY_TRIANGLES || git->second.indices.size() < 3)
                continue;
            const Geometry &g = git->second;
            Matrix4 worldM = Matrix4::IDENTITY;
            bool hasWorld = (nid > 0 && nid < s.nodes.size() && s.nodes[nid].parent >= 0);
            if (hasWorld)
                worldM = s.nodes[nid].world;

            auto *am = new aiMesh();
            am->mName = aiString(mname.c_str());
            am->mPrimitiveTypes = aiPrimitiveType_TRIANGLE;
            am->mMaterialIndex = 0;
            am->mNumVertices = unsigned(g.vertices.size());
            am->mVertices = new aiVector3D[am->mNumVertices];
            am->mNormals = new aiVector3D[am->mNumVertices];
            am->mTextureCoords[0] = new aiVector3D[am->mNumVertices];
            am->mNumUVComponents[0] = 2;
            if (g.hasVertexColor)
                am->mColors[0] = new aiColor4D[am->mNumVertices];
            for (unsigned vi = 0; vi < am->mNumVertices; ++vi)
            {
                Vector3 p = g.vertices[vi].p;
                Vector3 n = g.vertices[vi].n;
                if (hasWorld)
                {
                    p = p * worldM;
                    Vector3 n0 = Vector3(0.f, 0.f, 0.f) * worldM;
                    n = (n * worldM) - n0;
                    if (n.normalise() < 1e-6f)
                        n = Vector3(0.f, 1.f, 0.f);
                }
                am->mVertices[vi] = aiVector3D(p.x, p.y, p.z);
                am->mNormals[vi] = aiVector3D(n.x, n.y, n.z);
                am->mTextureCoords[0][vi] = aiVector3D(g.vertices[vi].uv.x, g.vertices[vi].uv.y, 0.f);
                if (g.hasVertexColor)
                {
                    const uint8_t *c = g.vertices[vi].color;
                    am->mColors[0][vi] = aiColor4D(
                        float(c[0]) / 255.f, float(c[1]) / 255.f,
                        float(c[2]) / 255.f, float(c[3]) / 255.f);
                }
            }
            unsigned triCount = unsigned(g.indices.size() / 3);
            am->mNumFaces = triCount;
            am->mFaces = new aiFace[triCount];
            for (unsigned fi = 0; fi < triCount; ++fi)
            {
                am->mFaces[fi].mNumIndices = 3;
                am->mFaces[fi].mIndices = new unsigned int[3];
                am->mFaces[fi].mIndices[0] = g.indices[fi * 3 + 0];
                am->mFaces[fi].mIndices[1] = g.indices[fi * 3 + 1];
                am->mFaces[fi].mIndices[2] = g.indices[fi * 3 + 2];
            }
            builtMeshes.push_back(am);
        }
        if (builtMeshes.empty())
            return luaL_error(L, "Scene3D: exportModel found no triangle meshes");

        outScene.mNumMeshes = unsigned(builtMeshes.size());
        outScene.mMeshes = new aiMesh *[outScene.mNumMeshes];
        for (unsigned i = 0; i < outScene.mNumMeshes; ++i)
            outScene.mMeshes[i] = builtMeshes[i];

        outScene.mRootNode = new aiNode("scene3d_root");
        outScene.mRootNode->mNumMeshes = outScene.mNumMeshes;
        outScene.mRootNode->mMeshes = new unsigned int[outScene.mNumMeshes];
        for (unsigned i = 0; i < outScene.mNumMeshes; ++i)
            outScene.mRootNode->mMeshes[i] = i;

        Assimp::Exporter exporter;
        const aiExportDataBlob *blob = exporter.ExportToBlob(&outScene, fmt.c_str());
        if (!blob || !blob->data || !blob->size)
            return luaL_error(L, "Scene3D: Assimp export (%s) failed: %s", fmt.c_str(), exporter.GetErrorString());
        lua_pushlstring(L, static_cast<const char *>(blob->data), blob->size);
        return 1;
    }
#endif
    if (!strcmp(op, "fog"))
    {
        // fog(handle, nil) clears override; fog(handle, r, g, b, near, far) sets per-scene fog
        if (lua_isnoneornil(L, 3) || (lua_isboolean(L, 3) && !lua_toboolean(L, 3)))
        {
            s.fogOverride = false;
            return 0;
        }
        s.fogColorOverride = Vector3(
            (std::max)(0.f, (std::min)(1.f, number(L, 3))),
            (std::max)(0.f, (std::min)(1.f, number(L, 4))),
            (std::max)(0.f, (std::min)(1.f, number(L, 5))));
        float nearD = (std::max)(0.f, number(L, 6));
        float farD = (std::max)(nearD + 0.01f, number(L, 7));
        s.fogStartOverride = nearD;
        s.fogEndOverride = farD;
        s.fogOverride = true;
        return 0;
    }
    if (!strcmp(op, "stats"))
    {
        lua_pushinteger(L, s.draws);
        lua_pushinteger(L, s.instances);
        lua_pushinteger(L, s.uploads);
        lua_pushinteger(L, s.sampled);
        lua_pushinteger(L, s.deformed);
        lua_pushnumber(L, s.clock);
        lua_pushnumber(L, double(s.triangles));
        lua_pushnumber(L, double(s.shadowTriangles));
        lua_pushinteger(L, s.reduced);
        lua_pushinteger(L, s.shadowReduced);
        lua_pushboolean(L, s.geometryLOD);
        return 11;
    }
    if (!strcmp(op, "ray"))
    {
        auto p = vectorAt(L, 3), d = vectorAt(L, 6);
        float distance = number(L, 9);
        uint32_t layerMask = optMask(L, 10, 0xffffffffu);
        unsigned subtree = unsigned((std::max)(0.f, optNumber(L, 11, 0.f)));
        if (d.normalise() < 1e-8f)
            return 0;
        s.update(0, false);
        Vector3 normal;
        int instId = 0;
        Vector2 uv = Vector2::ZERO;
        int faceIdx = 0;
        int hit = s.ray(p, d, distance, normal, layerMask, subtree, &instId, &uv, &faceIdx);
        if (!hit)
            return 0;
        lua_pushinteger(L, hit);
        lua_pushnumber(L, distance);
        result(L, p + d * distance);
        result(L, normal);
        if (instId > 0)
            lua_pushinteger(L, instId);
        else
            lua_pushnil(L);
        lua_pushnumber(L, uv.x);
        lua_pushnumber(L, uv.y);
        lua_pushinteger(L, faceIdx);
        return 12;
    }
    if (!strcmp(op, "rayAll"))
    {
        auto p = vectorAt(L, 3), d = vectorAt(L, 6);
        float distance = number(L, 9);
        uint32_t layerMask = optMask(L, 10, 0xffffffffu);
        unsigned subtree = unsigned((std::max)(0.f, optNumber(L, 11, 0.f)));
        lua_createtable(L, 0, 0);
        if (d.normalise() < 1e-8f)
            return 1;
        s.update(0, false);
        auto hits = s.rayAll(p, d, distance, layerMask, subtree);
        int idx = 0;
        for (const auto &h : hits)
        {
            lua_createtable(L, 12, 0);
            lua_pushinteger(L, h.id); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, h.distance); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, h.point.x); lua_rawseti(L, -2, 3);
            lua_pushnumber(L, h.point.y); lua_rawseti(L, -2, 4);
            lua_pushnumber(L, h.point.z); lua_rawseti(L, -2, 5);
            lua_pushnumber(L, h.normal.x); lua_rawseti(L, -2, 6);
            lua_pushnumber(L, h.normal.y); lua_rawseti(L, -2, 7);
            lua_pushnumber(L, h.normal.z); lua_rawseti(L, -2, 8);
            if (h.instanceId > 0)
            {
                lua_pushinteger(L, h.instanceId); lua_rawseti(L, -2, 9);
            }
            lua_pushnumber(L, h.uv.x); lua_rawseti(L, -2, 10);
            lua_pushnumber(L, h.uv.y); lua_rawseti(L, -2, 11);
            lua_pushinteger(L, h.faceIndex); lua_rawseti(L, -2, 12);
            lua_rawseti(L, -2, ++idx);
        }
        return 1;
    }
    auto id = index(L, number(L, 3), unsigned(s.nodes.size() - 1));
    if (s.nodes[id].parent == -2)
        return luaL_error(L, "Scene3D: disposed node");
    auto &n = s.nodes[id];
    if (!strcmp(op, "meta"))
    {
        s.finishesDirty = true;
        return nodeMeta(L, n);
    }
    if (!strcmp(op, "instances"))
        return setInstances(L, n);
    if (!strcmp(op, "morph"))
        return setMorph(L, s, n);
    if (!strcmp(op, "morphWeights"))
        return setMorphWeights(L, n);
    if (!strcmp(op, "animate"))
        return animate(L, n);
    if (!strcmp(op, "seek"))
    {
        float seconds = (std::max)(0.f, number(L, 4));
        const bool allLayers = lua_isnoneornil(L, 5);
        const int layer = int(optNumber(L, 5, 0.f));
        for (auto &m : n.motions)
            if (allLayers || m.layer == layer)
                m.time = seconds;
        n.dirty = true;
        s.update(0, false);
        return 0;
    }
    if (!strcmp(op, "playing"))
    {
        if (lua_isnoneornil(L, 4))
            lua_pushboolean(L, !n.motions.empty());
        else
        {
            int layer = int(number(L, 4));
            bool found = false;
            for (const auto &m : n.motions)
                if (m.layer == layer)
                    found = true;
            lua_pushboolean(L, found);
        }
        return 1;
    }
    if (!strcmp(op, "skin"))
        return skin(L, s, id);
    if (!strcmp(op, "pose"))
    {
        for (float v : n.pose)
            lua_pushnumber(L, v);
        if (n.useQuaternion)
        {
            lua_pushnumber(L, n.quat.x);
            lua_pushnumber(L, n.quat.y);
            lua_pushnumber(L, n.quat.z);
            lua_pushnumber(L, n.quat.w);
        }
        else
        {
            Matrix4 rot;
            ParaMatrixRotationRollPitchYaw(&rot, n.pose[5], n.pose[3], n.pose[4]);
            Quaternion q(rot);
            q.normalise();
            lua_pushnumber(L, q.x);
            lua_pushnumber(L, q.y);
            lua_pushnumber(L, q.z);
            lua_pushnumber(L, q.w);
        }
        return 13;
    }
    if (!strcmp(op, "bounds"))
    {
        s.update(0, false);
        result(L, n.bounds.lo);
        result(L, n.bounds.hi);
        return 6;
    }
    if (!strcmp(op, "world"))
    {
        s.update(0, false);
        result(L, vectorAt(L, 4) * n.world);
        return 3;
    }
    if (!strcmp(op, "worldToLocal"))
    {
        s.update(0, false);
        Matrix4 inv = n.world.inverse();
        result(L, vectorAt(L, 4) * inv);
        return 3;
    }
    return luaL_error(L, "Scene3D: unknown operation");
}
} // namespace
void Register(lua_State *L)
{
    lua_register(L, "ParaScene3D", dispatch);
}
} // namespace Scene3D
} // namespace ParaEngine
#endif
