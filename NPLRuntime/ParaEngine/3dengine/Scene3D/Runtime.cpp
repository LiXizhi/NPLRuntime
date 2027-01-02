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
    else if (channel >= 19 && channel <= 26 && n.morph)
    {
        size_t idx = size_t(channel - 19);
        if (idx < n.morph->weights.size())
        {
            float w = additive ? (n.morph->weights[idx] + blend * value) : (start + blend * (value - start));
            n.morph->weights[idx] = (std::max)(0.f, (std::min)(1.f, w));
            n.morph->dirty = true;
        }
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
            n.morph.reset();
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

static void deformMorph(Scene &scene, Node &n)
{
    auto &morph = *n.morph;
    if (!morph.dirty && !morph.mesh.vertices.empty())
        return;
    const auto &base = scene.shapes[n.geometry];
    auto &mesh = morph.mesh;
    if (mesh.indices.empty())
    {
        mesh.indices = base.indices;
        mesh.topology = base.topology;
        mesh.closed = base.closed;
        mesh.hasVertexColor = base.hasVertexColor;
        mesh.dynamic = true;
    }
    const size_t vCount = base.vertices.size();
    mesh.vertices.resize(vCount);
    mesh.bounds.reset();
    const size_t tCount = (std::min)(morph.targetsPos.size(), morph.weights.size());
    for (size_t i = 0; i < vCount; ++i)
    {
        Vertex v = base.vertices[i];
        bool hasNormDelta = false;
        for (size_t t = 0; t < tCount; ++t)
        {
            float w = morph.weights[t];
            if (std::abs(w) < 1e-6f)
                continue;
            if (i < morph.targetsPos[t].size())
                v.p += morph.targetsPos[t][i] * w;
            if (t < morph.targetsNorm.size() && i < morph.targetsNorm[t].size())
            {
                v.n += morph.targetsNorm[t][i] * w;
                hasNormDelta = true;
            }
        }
        if (hasNormDelta)
            v.n.normalise();
        mesh.vertices[i] = v;
        mesh.bounds.add(v.p);
    }
    mesh.changed = true;
    morph.dirty = false;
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
            origin = pos + DVector3(followOffset.x, followOffset.y, followOffset.z);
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
    const DVector3 eyeD = camera ? (camera->GetEyePosition() - origin) / double(unit) : DVector3(0.0, 0.0, 0.0);
    const Vector3 eye(float(eyeD.x), float(eyeD.y), float(eyeD.z));
    float projected = camera ? std::abs(camera->GetProjMatrix()->_22) : 1;
    auto &root = nodes[0];
    root.bounds.reset();
    hasAlpha = false;
    hasBackground = false;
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
        const Vector3 &ld = light.localDirection;
        Vector3 fwd(
            ld.x * ln.world._11 + ld.y * ln.world._21 + ld.z * ln.world._31,
            ld.x * ln.world._12 + ld.y * ln.world._22 + ld.z * ln.world._32,
            ld.x * ln.world._13 + ld.y * ln.world._23 + ld.z * ln.world._33);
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
        const bool isLine = (n.source && n.source->topology != TOPOLOGY_TRIANGLES) || n.wireframe;
        if (n.color.w > 0.f)
        {
            hasBackground |= n.isOpaqueBackground(isLine);
            hasAlpha |= n.isForwardTransparent(isLine);
        }
        if (n.morph)
            deformMorph(*this, n);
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
                n.instanced->pickDirty = true;
            }
            continue;
        }
        if (!n.moved)
        {
            n.bounds = n.localBounds;
            continue;
        }
        const auto &b = n.skin ? n.skin->mesh.bounds : (n.morph ? n.morph->mesh.bounds : n.source->bounds);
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

static void prepareInstancedPick(Node &n)
{
    auto &inst = *n.instanced;
    if (!inst.pickDirty)
        return;
    const size_t count = inst.rows.size();
    inst.localMatrices.resize(count);
    inst.invMatrices.resize(count);
    inst.worldCenters.resize(count);
    inst.worldRadii.resize(count);
    const auto &sb = n.source->bounds;
    const Vector3 localCenter = (sb.hi + sb.lo) * 0.5f;
    const float localRad = (sb.hi - sb.lo).length() * 0.5f;
    for (size_t k = 0; k < count; ++k)
    {
        const auto &r = inst.rows[k];
        Matrix4 im = Matrix4::IDENTITY;
        im._11 = r.x.x; im._21 = r.x.y; im._31 = r.x.z; im._41 = r.x.w;
        im._12 = r.y.x; im._22 = r.y.y; im._32 = r.y.z; im._42 = r.y.w;
        im._13 = r.z.x; im._23 = r.z.y; im._33 = r.z.z; im._43 = r.z.w;
        Matrix4 combined = im.Multiply4x3(n.world);
        inst.localMatrices[k] = combined;
        inst.invMatrices[k] = combined.inverse();
        inst.worldCenters[k] = localCenter * combined;
        float sx = Vector3(combined._11, combined._12, combined._13).length();
        float sy = Vector3(combined._21, combined._22, combined._23).length();
        float sz = Vector3(combined._31, combined._32, combined._33).length();
        inst.worldRadii[k] = localRad * (std::max)(sx, (std::max)(sy, sz)) + 1e-4f;
    }
    inst.pickDirty = false;
}

static bool rayHitsSphere(const Vector3 &o, const Vector3 &d, const Vector3 &c, float r, float maxDist)
{
    Vector3 m = o - c;
    float b = m.dotProduct(d);
    float cVal = m.dotProduct(m) - r * r;
    if (cVal > 0.f && b > 0.f)
        return false;
    float disc = b * b - cVal;
    if (disc < 0.f)
        return false;
    float t = -b - std::sqrt(disc);
    return t <= maxDist;
}

static bool intersectMeshInMatrix(const Geometry &g, const Matrix4 &world, const Matrix4 &invWorld,
                                  const Vector3 &start, const Vector3 &dir, float &bestDist, Vector3 &bestNormal,
                                  Vector2 *bestUV = nullptr, int *bestFace = nullptr)
{
    Vector3 ls = start * invWorld;
    Vector3 ld(
        dir.x * invWorld._11 + dir.y * invWorld._21 + dir.z * invWorld._31,
        dir.x * invWorld._12 + dir.y * invWorld._22 + dir.z * invWorld._32,
        dir.x * invWorld._13 + dir.y * invWorld._23 + dir.z * invWorld._33);
    bool hit = false;
    for (size_t j = 0; j < g.indices.size(); j += 3)
    {
        const auto &v0 = g.vertices[g.indices[j]];
        const auto &v1 = g.vertices[g.indices[j + 1]];
        const auto &v2 = g.vertices[g.indices[j + 2]];
        const Vector3 &a = v0.p;
        Vector3 e = v1.p - a;
        Vector3 f = v2.p - a;
        Vector3 h = ld.crossProduct(f);
        float det = e.dotProduct(h);
        if (std::abs(det) < 1e-9f)
            continue;
        Vector3 s = ls - a;
        float u = s.dotProduct(h) / det;
        if (u < 0.f || u > 1.f)
            continue;
        Vector3 q = s.crossProduct(e);
        float v = ld.dotProduct(q) / det;
        if (v < 0.f || u + v > 1.f)
            continue;
        float t = f.dotProduct(q) / det;
        if (t >= 0.f && t < bestDist)
        {
            bestDist = t;
            Vector3 ln = e.crossProduct(f);
            Vector3 wn = transformNormalCofactor(ln, world);
            wn.normalise();
            if (wn.dotProduct(dir) > 0.f)
                wn = -wn;
            bestNormal = wn;
            if (bestUV)
            {
                const float w = 1.f - u - v;
                *bestUV = v0.uv * w + v1.uv * u + v2.uv * v;
            }
            if (bestFace)
                *bestFace = int(j / 3) + 1;
            hit = true;
        }
    }
    return hit;
}

int Scene::ray(Vector3 start, Vector3 dir, float &distance, Vector3 &normal,
               uint32_t layerMask, unsigned subtreeRoot, int *outInstanceId,
               Vector2 *outUV, int *outFaceIndex)
{
    int id = 0;
    int instId = 0;
    Vector2 hitUV = Vector2::ZERO;
    int faceIdx = 0;
    for (unsigned i : order)
    {
        auto &n = nodes[i];
        if (!n.visible || !n.geometry || !n.pickable || n.color.w <= 0 ||
            !(n.layerMask & layerMask) || !n.source || n.source->topology != TOPOLOGY_TRIANGLES ||
            !isDescendantOrSelf(nodes, i, subtreeRoot) || !n.bounds.hit(start, dir, distance))
            continue;
        auto &g = n.skin ? n.skin->mesh : (n.morph ? n.morph->mesh : shapes[n.geometry]);
        if (n.instanced)
        {
            prepareInstancedPick(n);
            const auto &inst = *n.instanced;
            for (size_t k = 0; k < inst.rows.size(); ++k)
            {
                if (inst.rows[k].tint.w <= 0.f)
                    continue;
                if (!rayHitsSphere(start, dir, inst.worldCenters[k], inst.worldRadii[k], distance))
                    continue;
                if (intersectMeshInMatrix(g, inst.localMatrices[k], inst.invMatrices[k], start, dir, distance, normal, &hitUV, &faceIdx))
                {
                    id = int(i);
                    instId = int(k) + 1;
                }
            }
            continue;
        }
        for (size_t j = 0; j < g.indices.size(); j += 3)
        {
            const auto &v0 = g.vertices[g.indices[j]];
            const auto &v1 = g.vertices[g.indices[j + 1]];
            const auto &v2 = g.vertices[g.indices[j + 2]];
            Vector3 a = v0.p * n.world;
            Vector3 e = v1.p * n.world - a;
            Vector3 f = v2.p * n.world - a;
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
                instId = 0;
                distance = t;
                normal = e.crossProduct(f);
                normal.normalise();
                if (normal.dotProduct(dir) > 0)
                    normal = -normal;
                const float w = 1.f - u - v;
                hitUV = v0.uv * w + v1.uv * u + v2.uv * v;
                faceIdx = int(j / 3) + 1;
            }
        }
    }
    if (outInstanceId)
        *outInstanceId = instId;
    if (outUV)
        *outUV = hitUV;
    if (outFaceIndex)
        *outFaceIndex = faceIdx;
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
        auto &g = n.skin ? n.skin->mesh : (n.morph ? n.morph->mesh : shapes[n.geometry]);
        if (n.instanced)
        {
            prepareInstancedPick(n);
            const auto &inst = *n.instanced;
            for (size_t k = 0; k < inst.rows.size(); ++k)
            {
                if (inst.rows[k].tint.w <= 0.f)
                    continue;
                if (!rayHitsSphere(start, dir, inst.worldCenters[k], inst.worldRadii[k], maxDistance))
                    continue;
                float best = maxDistance;
                Vector3 bestN = Vector3::UNIT_Y;
                Vector2 bestUV = Vector2::ZERO;
                int bestFace = 0;
                if (intersectMeshInMatrix(g, inst.localMatrices[k], inst.invMatrices[k], start, dir, best, bestN, &bestUV, &bestFace))
                    hits.push_back({int(i), best, start + dir * best, bestN, int(k) + 1, bestUV, bestFace});
            }
            continue;
        }
        float best = maxDistance;
        Vector3 bestN = Vector3::UNIT_Y;
        Vector2 bestUV = Vector2::ZERO;
        int bestFace = 0;
        bool found = false;
        for (size_t j = 0; j < g.indices.size(); j += 3)
        {
            const auto &v0 = g.vertices[g.indices[j]];
            const auto &v1 = g.vertices[g.indices[j + 1]];
            const auto &v2 = g.vertices[g.indices[j + 2]];
            Vector3 a = v0.p * n.world;
            Vector3 e = v1.p * n.world - a;
            Vector3 f = v2.p * n.world - a;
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
                const float w = 1.f - u - v;
                bestUV = v0.uv * w + v1.uv * u + v2.uv * v;
                bestFace = int(j / 3) + 1;
                found = true;
            }
        }
        if (found)
            hits.push_back({int(i), best, start + dir * best, bestN, 0, bestUV, bestFace});
    }
    std::sort(hits.begin(), hits.end(), [](const RayHit &a, const RayHit &b) { return a.distance < b.distance; });
    return hits;
}
} // namespace Scene3D
} // namespace ParaEngine
#endif
