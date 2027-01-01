// Compact table batches shared by the Code Block, Mod, and ParacraftCLI adapters.
#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "NPLRuntime.h"
#include "ParaWorldAsset.h"
#include "TextureEntity.h"
#include "3dengine/Scene3D/Runtime.h"
#include <algorithm>
#include <cmath>
#include <cstring>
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
Vector3 vectorAt(lua_State *L, int i)
{
    return Vector3(number(L, i), number(L, i + 1), number(L, i + 2));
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

    float fVal = float(n.shaderMode);
    lua_getfield(L, 4, "shaderMode");
    if (lua_isnumber(L, -1))
    {
        fVal = number(L, -1);
        n.shaderMode = uint8_t((std::max)(0.f, (std::min)(5.f, fVal)));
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

    n.dirty = true;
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
    if (!strcmp(op, "create"))
    {
        static unsigned sequence = 0;
        auto origin = vectorAt(L, 2);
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
        s.origin = vectorAt(L, 3);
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
        int hit = s.ray(p, d, distance, normal, layerMask, subtree, &instId);
        if (!hit)
            return 0;
        lua_pushinteger(L, hit);
        lua_pushnumber(L, distance);
        result(L, p + d * distance);
        result(L, normal);
        if (instId > 0)
        {
            lua_pushinteger(L, instId);
            return 9;
        }
        return 8;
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
            lua_createtable(L, h.instanceId > 0 ? 9 : 8, 0);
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
