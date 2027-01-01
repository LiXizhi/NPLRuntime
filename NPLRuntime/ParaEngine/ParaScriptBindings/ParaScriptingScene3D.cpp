// Compact table batches shared by the Code Block and Mod adapters.
#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "NPLRuntime.h"
#include "3dengine/Scene3D/Runtime.h"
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
    if (!nv || nv % 6 || nv / 6 > 65535 || !ni || ni % 3 || ni > 1000000 || s.shapes.count(id))
        return luaL_error(L, "Scene3D: invalid mesh size or duplicate geometry");
    for (unsigned i = 1; i <= ni; ++i)
        index(L, field(L, 5, i), nv / 6);
    for (unsigned i = 1; i <= nv; ++i)
        field(L, 4, i);
    unsigned segments = 0, rings = 0;
    Vector3 axes = Vector3::ZERO;
    if (!lua_isnoneornil(L, 7))
    {
        segments = index(L, number(L, 7), 128);
        rings = index(L, number(L, 8), 128);
        axes = vectorAt(L, 9);
        if (!lua_toboolean(L, 6) || segments < 3 || rings < 2 || axes.x <= 0 || axes.y <= 0 || axes.z <= 0 ||
            nv != 6 * segments * (rings + 1) || ni != 6 * segments * (rings - 1))
            return luaL_error(L, "Scene3D: invalid ellipsoid detail");
    }
    Geometry &g = s.shapes[id];
    g.segments = segments;
    g.rings = rings;
    g.axes = axes;
    g.closed = lua_toboolean(L, 6) != 0;
    g.bounds.reset();
    for (unsigned i = 1; i <= nv; i += 6)
    {
        Vertex v{{field(L, 4, i), field(L, 4, i + 1), field(L, 4, i + 2)},
                 {field(L, 4, i + 3), field(L, 4, i + 4), field(L, 4, i + 5)}};
        g.bounds.add(v.p);
        g.vertices.push_back(v);
    }
    for (unsigned i = 1; i <= ni; ++i)
        g.indices.push_back(uint16_t(field(L, 5, i) - 1));
    return 0;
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
            // The three emissive channels stay linear and independent of paint.
            for (int k = 28; k <= 30; ++k)
                if (v[k] < 0 || v[k] > 1000)
                    return luaL_error(L, "Scene3D: invalid emissive radiance");
            // Four 5-bit controls fit losslessly in one float vertex attribute.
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
        if (n.parent != parent)
            s.reorder = true;
        if (n.skin && (n.geometry != geo || parent == -2))
        {
            s.batches.clear();
            n.skin.reset();
        }
        if (parent == -2)
            n.motion.reset();
        if (n.geometry != geo || (geo && (n.parent != parent || n.color.w != v[19] ||
            n.finish != finish || n.surface.x != v[20] || n.surface.y != v[21])))
            s.finishesDirty = true;
        n.parent = parent;
        if (n.geometry != geo)
            n.detail[0] = n.detail[1] = 0;
        n.geometry = geo;
        n.source = geo ? &s.shapes.at(geo) : nullptr;
        for (int k = 0; k < 9; ++k)
            if (int(v[27]) & (1 << (k / 3)))
                n.pose[k] = v[k + 4];
        n.pivot = Vector3(v[13], v[14], v[15]);
        n.color = {v[16], v[17], v[18], v[19]};
        n.surface = {v[20], v[21], 1, v[24]};
        n.finish = finish;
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

int animate(lua_State *L, Node &n)
{
    auto count = length(L, 4);
    if (count == 0)
    {
        n.motion.reset();
        return 0;
    }
    const float duration = number(L, 5), speed = number(L, 6), phase = number(L, 7), fade = number(L, 8);
    if (duration <= 0 || speed <= 0 || phase < 0 || phase > 1 || fade < 0 || count > 9)
        return luaL_error(L, "Scene3D: invalid playback");
    for (unsigned i = 1; i <= count; ++i)
    {
        lua_rawgeti(L, 4, i);
        unsigned size = length(L, -1);
        if (size < 3 || size > 65536)
            return luaL_error(L, "Scene3D: expected two or more keyframes");
        index(L, field(L, -1, 1), 9);
        for (unsigned k = 2; k <= size; ++k)
            field(L, -1, k);
        lua_pop(L, 1);
    }
    n.motion.reset(new Motion);
    auto &m = *n.motion;
    m.duration = duration;
    m.speed = speed;
    m.time = phase * duration;
    m.loop = lua_toboolean(L, 9) != 0;
    m.fade = fade;
    for (unsigned i = 1; i <= count; ++i)
    {
        lua_rawgeti(L, 4, i);
        int channel = int(field(L, -1, 1)) - 1;
        Track track;
        track.channel = channel;
        track.start = n.pose[channel];
        unsigned size = length(L, -1);
        for (unsigned k = 2; k <= size; ++k)
            track.keys.push_back(field(L, -1, k));
        m.tracks.push_back(std::move(track));
        lua_pop(L, 1);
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
            auto joint = index(L, field(L, 5, k), s.nodes.size() - 1);
            float w = field(L, 5, k + 1);
            if (w < 0 || s.nodes[joint].parent < 0)
                return luaL_error(L, "Scene3D: bad weight or joint");
            sum += w;
        }
        if (std::abs(sum - 1) > .0001f)
            return luaL_error(L, "Scene3D: weights must sum to one");
        lua_pop(L, 1);
    }
    s.update(0);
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
    if (!strcmp(op, "sync"))
        return sync(L, s);
    if (!strcmp(op, "pause"))
    {
        s.paused = lua_toboolean(L, 3) != 0;
        return 0;
    }
    if (!strcmp(op, "step"))
    {
        float dt = number(L, 3);
        if (dt >= 0)
            s.update(dt);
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
        return 0;
    }
    if (!strcmp(op, "lamps"))
    {
        // Flat [x,y,z,r,g,b,radius] tuples. Validate before replacing the live lights.
        unsigned fields = length(L, 3);
        if (fields % 7 || fields > Scene::MaxPointLights * 7)
            return luaL_error(L, "Scene3D: invalid point light array");
        // Reuse both vectors. A binding error leaves the active lights intact.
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
        if (d.normalise() < 1e-8f)
            return 0;
        s.update(0);
        Vector3 normal;
        int hit = s.ray(p, d, distance, normal);
        if (!hit)
            return 0;
        lua_pushinteger(L, hit);
        lua_pushnumber(L, distance);
        result(L, p + d * distance);
        result(L, normal);
        return 8;
    }
    auto id = index(L, number(L, 3), s.nodes.size() - 1);
    if (s.nodes[id].parent == -2)
        return luaL_error(L, "Scene3D: disposed node");
    auto &n = s.nodes[id];
    if (!strcmp(op, "animate"))
        return animate(L, n);
    if (!strcmp(op, "skin"))
        return skin(L, s, id);
    if (!strcmp(op, "pose"))
    {
        for (float v : n.pose)
            lua_pushnumber(L, v);
        return 9;
    }
    if (!strcmp(op, "bounds"))
    {
        s.update(0);
        result(L, n.bounds.lo);
        result(L, n.bounds.hi);
        return 6;
    }
    if (!strcmp(op, "world"))
    {
        s.update(0);
        result(L, vectorAt(L, 4) * n.world);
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
