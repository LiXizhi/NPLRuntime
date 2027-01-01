#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "Runtime.h"
#include "SceneObject.h"
#include "BaseCamera.h"
#include "BaseObject.h"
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
void Advance(double dt, bool primaryViewport)
{
    for (auto &pair : Scenes())
    {
        auto &scene = pair.second;
        if (!primaryViewport)
        {
            scene.update(0, false);
            continue;
        }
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
        scene.update(scene.paused ? 0 : dt, true);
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
    Matrix4 m = Matrix4::IDENTITY;
    if (n.useQuaternion)
    {
        Quaternion q = n.quat;
        q.normalise();
        q.ToRotationMatrix(m, Vector3::ZERO);
    }
    else
    {
        ParaMatrixRotationRollPitchYaw(&m, v[5], v[3], v[4]);
    }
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

static float evalScalarTrack(const Track &track, float progress)
{
    const auto &keys = track.keys;
    const size_t count = keys.size();
    if (count == 0)
        return 0.f;
    if (count == 1)
        return keys[0];

    size_t i = 0;
    float f = 0.f;
    if (track.times.size() == count)
    {
        if (progress <= track.times.front())
            return keys.front();
        if (progress >= track.times.back())
            return keys.back();
        auto it = std::upper_bound(track.times.begin(), track.times.end(), progress);
        i = it == track.times.begin() ? 0 : size_t(it - track.times.begin()) - 1;
        if (i >= count - 1)
            return keys.back();
        float span = track.times[i + 1] - track.times[i];
        f = span > 1e-6f ? (progress - track.times[i]) / span : 0.f;
    }
    else
    {
        const float t = progress * float(count - 1);
        i = (std::min)(size_t(t), count - 2);
        f = t - float(i);
    }

    if (track.interp == INTERP_STEP)
        return keys[i];
    if (track.interp == INTERP_EASE_IN_OUT)
    {
        float u = f * f * (3.f - 2.f * f);
        return keys[i] + (keys[i + 1] - keys[i]) * u;
    }
    if (track.interp == INTERP_SMOOTH)
    {
        // Catmull-Rom spline with clamped endpoints
        float p0 = keys[i > 0 ? i - 1 : 0];
        float p1 = keys[i];
        float p2 = keys[i + 1];
        float p3 = keys[i + 2 < count ? i + 2 : count - 1];
        float f2 = f * f, f3 = f2 * f;
        return 0.5f * ((2.f * p1) + (-p0 + p2) * f +
                       (2.f * p0 - 5.f * p1 + 4.f * p2 - p3) * f2 +
                       (-p0 + 3.f * p1 - 3.f * p2 + p3) * f3);
    }
    return keys[i] + (keys[i + 1] - keys[i]) * f;
}

static Quaternion evalQuatTrack(const Track &track, float progress)
{
    const size_t count = track.keys.size() / 4;
    if (count == 0)
        return Quaternion::IDENTITY;
    auto quatAt = [&](size_t idx) {
        Quaternion q(track.keys[idx * 4], track.keys[idx * 4 + 1], track.keys[idx * 4 + 2], track.keys[idx * 4 + 3]);
        q.normalise();
        return q;
    };
    if (count == 1)
        return quatAt(0);

    size_t i = 0;
    float f = 0.f;
    if (track.times.size() == count)
    {
        if (progress <= track.times.front())
            return quatAt(0);
        if (progress >= track.times.back())
            return quatAt(count - 1);
        auto it = std::upper_bound(track.times.begin(), track.times.end(), progress);
        i = it == track.times.begin() ? 0 : size_t(it - track.times.begin()) - 1;
        if (i >= count - 1)
            return quatAt(count - 1);
        float span = track.times[i + 1] - track.times[i];
        f = span > 1e-6f ? (progress - track.times[i]) / span : 0.f;
    }
    else
    {
        const float t = progress * float(count - 1);
        i = (std::min)(size_t(t), count - 2);
        f = t - float(i);
    }
    if (track.interp == INTERP_STEP)
        return quatAt(i);
    if (track.interp == INTERP_EASE_IN_OUT || track.interp == INTERP_SMOOTH)
        f = f * f * (3.f - 2.f * f);
    Quaternion a = quatAt(i), b = quatAt(i + 1);
    if (a.Dot(b) < 0.f)
        b = -b;
    Quaternion out = Quaternion::Slerp(f, a, b, true);
    out.normalise();
    return out;
}

static void applyChannelValue(Node &n, int channel, float value, float blend, float start, bool additive)
{
    if (channel >= 0 && channel < 9)
    {
        if (additive)
            n.pose[channel] += blend * value;
        else
            n.pose[channel] = start + blend * (value - start);
        if (channel >= 3 && channel <= 5)
            n.useQuaternion = false;
    }
    else if (channel == 13)
        n.color.x = (std::max)(0.f, (std::min)(1.f, additive ? n.color.x + blend * value : start + blend * (value - start)));
    else if (channel == 14)
        n.color.y = (std::max)(0.f, (std::min)(1.f, additive ? n.color.y + blend * value : start + blend * (value - start)));
    else if (channel == 15)
        n.color.z = (std::max)(0.f, (std::min)(1.f, additive ? n.color.z + blend * value : start + blend * (value - start)));
    else if (channel == 16)
        n.color.w = (std::max)(0.f, (std::min)(1.f, additive ? n.color.w + blend * value : start + blend * (value - start)));
    else if (channel == 17)
    {
        float ei = (std::max)(0.f, (std::min)(1000.f, additive ? n.emissiveIntensity + blend * value : start + blend * (value - start)));
        n.emissiveIntensity = ei;
        if (n.finish.w > 0.5f)
        {
            n.finish.x = n.emissiveBase.x * ei;
            n.finish.y = n.emissiveBase.y * ei;
            n.finish.z = n.emissiveBase.z * ei;
        }
    }
    else if (channel == 18)
    {
        float v = additive ? ((n.enabled ? 1.f : 0.f) + blend * value) : (start + blend * (value - start));
        n.enabled = v >= 0.5f;
    }
}

static bool sampleMotions(Scene &scene, unsigned nodeId, Node &n, double clock, double dt)
{
    if (n.motions.empty())
        return false;
    bool anyFinished = false;
    for (auto &c : n.motions)
    {
        c.age += float(dt);
        c.time += dt * c.speed;
        if (c.loopMode == LOOP_REPEAT && c.duration > 0)
        {
            int newLoops = int(std::floor(c.time / c.duration));
            if (newLoops > c.loopCount)
            {
                c.loopCount = newLoops;
                if (c.token)
                    scene.events.push_back({nodeId, c.token, 2});
            }
            c.time = std::fmod(c.time, c.duration);
            if (c.time < 0)
                c.time += c.duration;
        }
        else if (c.loopMode == LOOP_PINGPONG && c.duration > 0)
        {
            double span = c.duration * 2.0;
            int newLoops = int(std::floor(c.time / span));
            if (newLoops > c.loopCount)
            {
                c.loopCount = newLoops;
                if (c.token)
                    scene.events.push_back({nodeId, c.token, 2});
            }
        }
        else if (c.loopMode == LOOP_ONCE && c.time >= c.duration)
        {
            anyFinished = true;
        }
    }
    if (!anyFinished && n.sampleAt > clock && !n.dirty && n.interval > 0)
        return false;
    n.sampleAt = clock + n.interval;

    for (auto it = n.motions.begin(); it != n.motions.end();)
    {
        auto &c = *it;
        bool end = (c.loopMode == LOOP_ONCE) && (c.time >= c.duration);
        float progress = 0.f;
        if (c.loopMode == LOOP_PINGPONG && c.duration > 0)
        {
            double p = std::fmod(c.time, c.duration * 2.0);
            if (p < 0)
                p += c.duration * 2.0;
            progress = float(p <= c.duration ? (p / c.duration) : (2.0 - p / c.duration));
        }
        else
        {
            progress = float((std::max)(0.0, (std::min)(1.0, c.time / c.duration)));
        }
        float blend = c.fade > 0 ? (std::min)(1.f, c.age / c.fade) : 1.f;
        for (auto &track : c.tracks)
        {
            if (track.channel == 9)
            {
                Quaternion target = evalQuatTrack(track, progress);
                Quaternion blended = blend < 1.f ? Quaternion::Slerp(blend, track.startQuat, target, true) : target;
                blended.normalise();
                n.quat = c.additive ? (n.quat * blended) : blended;
                n.quat.normalise();
                n.useQuaternion = true;
            }
            else
            {
                float value = evalScalarTrack(track, progress);
                applyChannelValue(n, track.channel, value, blend, track.start, c.additive);
            }
        }
        if (end)
        {
            if (c.token)
                scene.events.push_back({nodeId, c.token, 1});
            it = n.motions.erase(it);
        }
        else
        {
            ++it;
        }
    }
    n.dirty = true;
    return true;
}

void Scene::bind(unsigned id)
{
    auto &n = nodes[id];
    auto &s = *n.skin;
    s.mesh.indices = shapes[n.geometry].indices;
    s.mesh.topology = shapes[n.geometry].topology;
    for (const auto &weights : s.weights)
        for (const auto &w : weights)
            if (!s.inverseBind.count(w.bone))
                s.inverseBind.emplace(w.bone, n.world * nodes[w.bone].world.inverse());
    n.dirty = true;
}

void Scene::disposeGeometry(unsigned id)
{
    auto it = shapes.find(id);
    if (it == shapes.end())
        return;
    Geometry *ptr = &it->second;
    for (auto bit = batches.begin(); bit != batches.end();)
    {
        if (bit->first.mesh == ptr)
            bit = batches.erase(bit);
        else
            ++bit;
    }
    for (auto &n : nodes)
    {
        if (n.geometry == id)
        {
            n.geometry = 0;
            n.source = nullptr;
            n.skin.reset();
        }
    }
    shapes.erase(it);
    if (id < byGeometry.size())
        byGeometry[id] = nullptr;
}

static Vector3 transformNormalCofactor(const Vector3 &n, const Matrix4 &m)
{
    // Cofactor of upper-left 3x3 (row-vector convention: p' = p * m)
    const Vector3 r0(m._11, m._12, m._13);
    const Vector3 r1(m._21, m._22, m._23);
    const Vector3 r2(m._31, m._32, m._33);
    const Vector3 c0 = r1.crossProduct(r2);
    const Vector3 c1 = r2.crossProduct(r0);
    const Vector3 c2 = r0.crossProduct(r1);
    float det = r0.dotProduct(c0);
    Vector3 out = c0 * n.x + c1 * n.y + c2 * n.z;
    if (det < 0.f)
        out = -out;
    return out;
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
        Vertex v{Vector3::ZERO, Vector3::ZERO, vertices[i].uv};
        for (const auto &w : skin.weights[i])
        {
            auto &m = poses.at(w.bone);
            v.p += vertices[i].p * m * w.value;
            v.n += transformNormalCofactor(vertices[i].n, m) * w.value;
        }
        v.n.normalise();
        mesh.vertices[i] = v;
        mesh.bounds.add(v.p);
    }
    mesh.changed = true;
    n.moved = true;
    ++scene.deformed;
}

void Scene::update(double dt, bool primary)
{
    if (primary)
        clock += dt;

    if (!followObject.empty())
    {
        if (auto *obj = CGlobals::GetScene()->GetGlobalObject(followObject))
        {
            DVector3 pos = obj->GetPosition();
            origin = Vector3(float(pos.x), float(pos.y), float(pos.z)) + followOffset;
        }
    }

    if (reorder)
    {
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
        if (primary)
        {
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
                if (size < (n.interval > .06f ? .043f : .035f))
                    n.interval = 1.f / 15;
                else if (size < (n.interval > 0 ? .115f : .09f))
                    n.interval = 1.f / 30;
                else
                    n.interval = 0;
            }
            else
                n.interval = parent.interval;

            if (!n.motions.empty() && (dt > 0 || n.dirty))
            {
                if (sampleMotions(*this, i, n, clock, dt))
                    ++sampled;
            }
        }
        n.visible = n.enabled && parent.visible;
        n.moved = n.dirty || parent.moved;
        if (n.dirty)
            n.local = transform(n);
        if (n.moved)
        {
            n.world = n.local.Multiply4x3(parent.world);
            n.positiveWinding = n.world.determinant() > 0;
        }
        n.dirty = false;
    }

    // Update scene-graph attached lights from their node world transforms
    for (unsigned slot = 0; slot < MAX_LIGHTS; ++slot)
    {
        auto &light = lights[slot];
        if (light.type == 0 || light.nodeId == 0 || light.nodeId >= nodes.size())
            continue;
        const auto &ln = nodes[light.nodeId];
        if (ln.parent < 0 || !ln.visible)
        {
            if (light.type == 1 && slot < lamps.size())
                lamps[slot].color = Vector3::ZERO;
            continue;
        }
        light.position = Vector3(ln.world._41, ln.world._42, ln.world._43);
        // Forward direction defaults to local -Z (Three.js convention), or local -Y if pointing down
        Vector3 fwd(-ln.world._31, -ln.world._32, -ln.world._33);
        if (fwd.normalise() > 1e-6f)
            light.direction = fwd;
        if (light.type == 1)
        {
            if (slot >= lamps.size())
                lamps.resize(slot + 1);
            lamps[slot].position = light.position;
            lamps[slot].color = light.color;
            lamps[slot].radius = light.radius;
        }
    }

    for (unsigned i : order)
    {
        auto &n = nodes[i];
        if (!n.visible || !n.geometry)
        {
            n.bounds.reset();
            continue;
        }
        const bool isLine = n.source && n.source->topology != TOPOLOGY_TRIANGLES;
        const bool isForwardAlpha =
            (n.color.w < 1.f && n.color.w > 0.f) || n.blending != BLEND_NORMAL || !n.depthWrite ||
            n.extra.z > 0.f && ((unsigned(n.extra.z + 0.5f) >> 10) & 31u) > 0u || isLine;
        hasAlpha |= isForwardAlpha;
        if (n.skin)
            deform(*this, n);
        if (n.instanced)
        {
            if (n.instanced->boundsDirty || n.moved)
            {
                const auto &sb = n.source->bounds;
                n.bounds.reset();
                for (const auto &inst : n.instanced->rows)
                {
                    // Reconstruct approximate center + extent in node local space then world
                    Vector3 p(inst.x.w, inst.y.w, inst.z.w);
                    Vector3 wp = p * n.world;
                    float ex = std::abs(inst.x.x) + std::abs(inst.x.y) + std::abs(inst.x.z);
                    float ey = std::abs(inst.y.x) + std::abs(inst.y.y) + std::abs(inst.y.z);
                    float ez = std::abs(inst.z.x) + std::abs(inst.z.y) + std::abs(inst.z.z);
                    Vector3 half = (sb.hi - sb.lo) * 0.5f;
                    float r = (std::max)(half.x, (std::max)(half.y, half.z)) * (std::max)(ex, (std::max)(ey, ez));
                    n.bounds.add(wp - Vector3(r, r, r));
                    n.bounds.add(wp + Vector3(r, r, r));
                }
                n.localBounds = n.bounds;
                n.instanced->boundsDirty = false;
            }
            continue;
        }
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

static bool isDescendantOrSelf(const std::vector<Node> &nodes, unsigned id, unsigned root)
{
    if (root == 0)
        return true;
    int cur = int(id);
    while (cur > 0 && size_t(cur) < nodes.size())
    {
        if (unsigned(cur) == root)
            return true;
        cur = nodes[cur].parent;
    }
    return false;
}

int Scene::ray(Vector3 start, Vector3 dir, float &distance, Vector3 &normal,
               uint32_t layerMask, unsigned subtreeRoot)
{
    int id = 0;
    for (unsigned i : order)
    {
        auto &n = nodes[i];
        if (!n.visible || !n.geometry || !n.pickable || n.color.w <= 0 ||
            !(n.layerMask & layerMask) || !n.source || n.source->topology != TOPOLOGY_TRIANGLES ||
            !isDescendantOrSelf(nodes, i, subtreeRoot) || !n.bounds.hit(start, dir, distance))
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

std::vector<RayHit> Scene::rayAll(Vector3 start, Vector3 dir, float maxDistance,
                                  uint32_t layerMask, unsigned subtreeRoot)
{
    std::vector<RayHit> hits;
    for (unsigned i : order)
    {
        auto &n = nodes[i];
        if (!n.visible || !n.geometry || !n.pickable || n.color.w <= 0 ||
            !(n.layerMask & layerMask) || !n.source || n.source->topology != TOPOLOGY_TRIANGLES ||
            !isDescendantOrSelf(nodes, i, subtreeRoot) || !n.bounds.hit(start, dir, maxDistance))
            continue;
        auto &g = n.skin ? n.skin->mesh : shapes[n.geometry];
        float best = maxDistance;
        Vector3 bestN = Vector3::UNIT_Y;
        bool found = false;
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
            if (t >= 0 && t < best)
            {
                best = t;
                bestN = e.crossProduct(f);
                bestN.normalise();
                if (bestN.dotProduct(dir) > 0)
                    bestN = -bestN;
                found = true;
            }
        }
        if (found)
            hits.push_back({int(i), best, start + dir * best, bestN});
    }
    std::sort(hits.begin(), hits.end(), [](const RayHit &a, const RayHit &b) { return a.distance < b.distance; });
    return hits;
}
} // namespace Scene3D
} // namespace ParaEngine
#endif
