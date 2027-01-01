#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "Runtime.h"
#include "SceneObject.h"
#include "BaseCamera.h"
#include "math/ParaMathMatrix.h"
#include <algorithm>
#include <cmath>

namespace ParaEngine
{
namespace Scene3D
{
Registry &Scenes()
{
    static Registry registry;
    return registry;
}
void Clear()
{
    Invalidate();
    Scenes().clear();
}
void Advance(double dt)
{
    for (auto &pair : Scenes())
    {
        auto &scene = pair.second;
        if (scene.capture)
        {
            auto now = std::chrono::steady_clock::now();
            if (scene.previousFrame.time_since_epoch().count())
            {
                scene.frameTimes.push_back(
                    std::chrono::duration<double, std::milli>(now - scene.previousFrame).count());
                --scene.capture;
            }
            scene.previousFrame = now;
        }
        scene.draws = scene.instances = scene.uploads = scene.sampled = scene.deformed = 0;
        scene.triangles = scene.shadowTriangles = 0;
        scene.reduced = scene.shadowReduced = 0;
        scene.update(scene.paused ? 0 : dt);
    }
}

void Bounds::reset()
{
    lo = Vector3(1e30f, 1e30f, 1e30f);
    hi = -lo;
}
void Bounds::add(Vector3 p)
{
    lo.makeFloor(p);
    hi.makeCeil(p);
}
void Bounds::merge(const Bounds &b)
{
    if (b.hi.x >= b.lo.x)
    {
        add(b.lo);
        add(b.hi);
    }
}
bool Bounds::hit(Vector3 p, Vector3 d, float t) const
{
    float nearT = 0;
    if (lo.x > hi.x)
        return false;
    for (int k = 0; k < 3; ++k)
    {
        if (std::abs(d[k]) < 1e-8f)
        {
            if (p[k] < lo[k] || p[k] > hi[k])
                return false;
        }
        else
        {
            float a = (lo[k] - p[k]) / d[k], b = (hi[k] - p[k]) / d[k];
            if (a > b)
                std::swap(a, b);
            nearT = (std::max)(nearT, a);
            t = (std::min)(t, b);
            if (nearT > t)
                return false;
        }
    }
    return true;
}

static Matrix4 transform(const Node &n)
{
    const auto &v = n.pose;
    Matrix4 m;
    ParaMatrixRotationRollPitchYaw(&m, v[5], v[3], v[4]);
    for (int k = 0; k < 3; ++k)
        for (int j = 0; j < 3; ++j)
            m.m[k][j] *= v[6 + k];
    // The local origin stays at position when rotating about a nonzero pivot.
    Vector3 delta = n.pivot - n.pivot * m;
    m._41 = v[0] + delta.x;
    m._42 = v[1] + delta.y;
    m._43 = v[2] + delta.z;
    return m;
}

static void sample(Node &n, double clock, double dt)
{
    auto &c = *n.motion;
    c.age += float(dt);
    c.time += dt * c.speed;
    if (c.loop)
        c.time = std::fmod(c.time, c.duration);
    bool end = !c.loop && c.time >= c.duration;
    if (!end && n.sampleAt > clock && !n.dirty && n.interval > 0)
        return;
    n.sampleAt = clock + n.interval;
    const float progress = float((std::min)(1.0, c.time / c.duration));
    float blend = c.fade > 0 ? (std::min)(1.f, c.age / c.fade) : 1.f;
    for (auto &track : c.tracks)
    {
        auto &keys = track.keys;
        const float t = progress * (keys.size() - 1);
        const size_t i = (std::min)(size_t(t), keys.size() - 2);
        float value = keys[i] + (keys[i + 1] - keys[i]) * (t - i);
        n.pose[track.channel] = track.start + blend * (value - track.start);
    }
    n.dirty = true;
    if (end)
        n.motion.reset();
}

void Scene::bind(unsigned id)
{
    auto &n = nodes[id];
    auto &s = *n.skin;
    s.mesh.indices = shapes[n.geometry].indices;
    for (const auto &weights : s.weights)
        for (const auto &w : weights)
            if (!s.inverseBind.count(w.bone))
                s.inverseBind.emplace(w.bone, n.world * nodes[w.bone].world.inverse());
    n.dirty = true;
}

static void deform(Scene &scene, Node &n)
{
    auto &skin = *n.skin;
    auto &mesh = skin.mesh;
    bool changed = n.moved || mesh.vertices.empty();
    for (const auto &pair : skin.inverseBind)
        changed |= scene.nodes[pair.first].moved;
    if (!changed)
        return;
    auto inverse = n.world.inverse();
    std::map<unsigned, Matrix4> poses;
    for (auto &pair : skin.inverseBind)
        poses.emplace(pair.first, pair.second * scene.nodes[pair.first].world * inverse);
    auto &vertices = scene.shapes[n.geometry].vertices;
    mesh.vertices.resize(vertices.size());
    mesh.bounds.reset();
    for (size_t i = 0; i < vertices.size(); ++i)
    {
        Vertex v{Vector3::ZERO, Vector3::ZERO};
        for (const auto &w : skin.weights[i])
        {
            auto &m = poses.at(w.bone);
            v.p += vertices[i].p * m * w.value;
            v.n += vertices[i].n.TransformNormal(m) * w.value;
        }
        v.n.normalise();
        mesh.vertices[i] = v;
        mesh.bounds.add(v.p);
    }
    mesh.changed = true;
    n.moved = true;
    ++scene.deformed;
}

void Scene::update(double dt)
{
    clock += dt;
    if (reorder)
    {
        // Walk parents first, even after reparenting. The NPL adapter rejects cycles.
        order.clear();
        std::vector<char> state(nodes.size());
        std::vector<unsigned> path;
        for (unsigned i = 1; i < nodes.size(); ++i)
        {
            int k = int(i);
            path.clear();
            while (k > 0 && size_t(k) < nodes.size() && !state[k])
            {
                path.push_back(k);
                state[k] = 1;
                k = nodes[k].parent;
            }
            if (k == 0 || (k > 0 && size_t(k) < state.size() && state[k] == 2))
                for (auto it = path.rbegin(); it != path.rend(); ++it)
                {
                    state[*it] = 2;
                    order.push_back(*it);
                    nodes[*it].dirty = true;
                }
        }
        reorder = false;
    }
    auto *camera = CGlobals::GetScene()->GetCurrentCamera();
    const Vector3 eye = camera ? (camera->GetEyePosition() - origin) / unit : Vector3::ZERO;
    float projected = camera ? std::abs(camera->GetProjMatrix()->_22) : 1;
    auto &root = nodes[0];
    root.bounds.reset();
    hasAlpha = false;
    for (unsigned i : order)
    {
        auto &n = nodes[i];
        auto &parent = nodes[n.parent];
        if (n.radius != 0)
        {
            Vector3 center(n.world._41, n.world._42, n.world._43);
            float radius = n.radius;
            if (radius < 0)
            {
                if (n.bounds.hi.x >= n.bounds.lo.x)
                {
                    center = (n.bounds.hi + n.bounds.lo) * .5f;
                    radius = (n.bounds.hi - n.bounds.lo).length() * .5f;
                }
                else
                    radius = 1;
            }
            float size = radius * projected / (.01f + (center - eye).length());
            if (!n.enabled || !parent.visible)
                size = 0;
            // Separate enter/leave thresholds to avoid oscillating at the boundary.
            if (size < (n.interval > .06f ? .043f : .035f))
                n.interval = 1.f / 15;
            else if (size < (n.interval > 0 ? .115f : .09f))
                n.interval = 1.f / 30;
            else
                n.interval = 0;
        }
        else
            n.interval = parent.interval;
        if (n.motion && (dt > 0 || n.dirty))
        {
            sample(n, clock, dt);
            if (n.dirty)
                ++sampled;
        }
        n.visible = n.enabled && parent.visible;
        n.moved = n.dirty || parent.moved;
        // A moving parent changes world space, but rigid children keep their
        // local pivot, rotation and scale until their own pose changes.
        if (n.dirty)
            n.local = transform(n);
        if (n.moved)
        {
            n.world = n.local.Multiply4x3(parent.world);
            n.positiveWinding = n.world.determinant() > 0;
        }
        n.dirty = false;
    }
    for (unsigned i : order)
    {
        auto &n = nodes[i];
        if (!n.visible || !n.geometry)
        {
            n.bounds.reset();
            continue;
        }
        hasAlpha |= n.color.w < 1 && n.color.w > 0;
        if (n.skin)
            deform(*this, n);
        if (!n.moved)
        {
            n.bounds = n.localBounds;
            continue;
        }
        const auto &b = n.skin ? n.skin->mesh.bounds : n.source->bounds;
        const auto center = ((b.hi + b.lo) * .5f) * n.world;
        const auto h = (b.hi - b.lo) * .5f;
        Vector3 extent;
        for (int k = 0; k < 3; ++k)
            extent[k] = std::abs(n.world.m[0][k]) * h.x + std::abs(n.world.m[1][k]) * h.y +
                        std::abs(n.world.m[2][k]) * h.z;
        n.bounds.lo = center - extent;
        n.bounds.hi = center + extent;
        n.localBounds = n.bounds;
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it)
    {
        auto &n = nodes[*it];
        if (n.visible)
            nodes[n.parent].bounds.merge(n.bounds);
    }
}

int Scene::ray(Vector3 start, Vector3 dir, float &distance, Vector3 &normal)
{
    int id = 0;
    for (unsigned i : order)
    {
        auto &n = nodes[i];
        if (!n.visible || !n.geometry || !n.pickable || n.color.w <= 0 || !n.bounds.hit(start, dir, distance))
            continue;
        auto &g = n.skin ? n.skin->mesh : shapes[n.geometry];
        for (size_t j = 0; j < g.indices.size(); j += 3)
        {
            Vector3 a = g.vertices[g.indices[j]].p * n.world;
            Vector3 e = g.vertices[g.indices[j + 1]].p * n.world - a;
            Vector3 f = g.vertices[g.indices[j + 2]].p * n.world - a;
            Vector3 h = dir.crossProduct(f);
            float det = e.dotProduct(h);
            if (std::abs(det) < 1e-9f)
                continue;
            Vector3 s = start - a;
            float u = s.dotProduct(h) / det;
            if (u < 0 || u > 1)
                continue;
            Vector3 q = s.crossProduct(e);
            float v = dir.dotProduct(q) / det;
            if (v < 0 || u + v > 1)
                continue;
            float t = f.dotProduct(q) / det;
            if (t >= 0 && t < distance)
            {
                id = int(i);
                distance = t;
                normal = e.crossProduct(f);
                normal.normalise();
                if (normal.dotProduct(dir) > 0)
                    normal = -normal;
            }
        }
    }
    return id;
}
} // namespace Scene3D
} // namespace ParaEngine
#endif
