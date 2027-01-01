#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "Runtime.h"
#include "SceneObject.h"
#include "BaseCamera.h"
#include "SunLight.h"
#include "EffectManager.h"
#include "ParaWorldAsset.h"
#include "VertexDeclaration.h"
#include "BlockEngine/BlockWorldClient.h"
#include "BlockEngine/BlockCommon.h"
#include <algorithm>
#include <cstring>
#include <cmath>

namespace ParaEngine
{
namespace Scene3D
{
static VertexDeclarationPtr declaration = nullptr;
static VertexElement layout[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
                                 {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
                                 {1, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 0},
                                 {1, 16, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 1},
                                 {1, 32, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 2},
                                 {1, 48, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 3},
                                 // Keep raw float channels. The GL translator swizzles COLOR inputs from BGRA.
                                 {1, 64, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_BLENDWEIGHT, 0},
                                 {1, 80, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_BLENDINDICES, 0},
                                 D3DDECL_END()};
static_assert(sizeof(Instance) == 96, "Scene3D instance layout");
void Geometry::invalidate()
{
    ReleaseRHIResource(vb);
    ReleaseRHIResource(ib);
    changed = true;
}
void Scene::Batch::reset()
{
    ReleaseRHIResource(buffer);
    capacity = 0;
    previous.clear();
}
void Scene::invalidate()
{
    batches.clear();
    for (auto &pair : shapes)
        pair.second.invalidate();
    for (auto &pair : sphereLevels)
        pair.second.invalidate();
    for (auto &n : nodes)
        if (n.skin)
            n.skin->mesh.invalidate();
}
void Invalidate()
{
    for (auto &pair : Scenes())
        pair.second.invalidate();
    SAFE_RELEASE(declaration);
}
void Draw(bool shadow, bool transparent)
{
    for (auto &pair : Scenes())
        pair.second.draw(shadow, transparent);
}

struct SavedState
{
    IRenderDevice *d;
    ERenderState keys[7] = {
        ERenderState::ZENABLE,  ERenderState::ZWRITEENABLE, ERenderState::CULLMODE, ERenderState::ALPHABLENDENABLE,
        ERenderState::SRCBLEND, ERenderState::DESTBLEND,    ERenderState::ZFUNC};
    uint32_t values[7];
    explicit SavedState(IRenderDevice *d) : d(d)
    {
        for (int i = 0; i < 7; i++)
            values[i] = d->GetRenderState(keys[i]);
    }
    ~SavedState()
    {
        for (int i = 0; i < 7; i++)
            d->SetRenderState(keys[i], values[i]);
        for (int stream = 0; stream < 2; ++stream)
        {
            d->SetStreamSourceFreq(stream, 1);
            d->SetStreamSource(stream, nullptr, 0, 0);
        }
        d->SetIndices(nullptr);
    }
};

static bool upload(IRenderDevice *d, Geometry &g, Scene::Batch &b, unsigned &bytes)
{
    auto vs = unsigned(g.vertices.size() * sizeof(Vertex));
    if (!g.vb)
    {
        g.vb = d->CreateBuffer(vs, false, ERHIBufferUsage::Static, g.vertices.data());
        if (!g.vb)
            return false;
        g.changed = false;
        bytes += vs;
    }
    else if (g.changed)
    {
        if (!g.vb->UpdateData(0, vs, g.vertices.data()))
            return false;
        g.changed = false;
        bytes += vs;
    }
    if (!g.ib)
    {
        auto size = unsigned(g.indices.size() * sizeof(uint16_t));
        g.ib = d->CreateBuffer(size, true, ERHIBufferUsage::Static, g.indices.data());
        if (!g.ib)
            return false;
        bytes += size;
    }
    const auto count = unsigned(b.rows.size());
    if (count > b.capacity)
    {
        b.reset();
        unsigned cap = 1;
        while (cap < count)
            cap *= 2;
        b.buffer = d->CreateBuffer(cap * sizeof(Instance), false, ERHIBufferUsage::Dynamic);
        if (!b.buffer)
            return false;
        b.capacity = cap;
    }
    unsigned first = 0, last = count;
    auto same = [&](unsigned i) {
        return i < b.previous.size() && !memcmp(&b.previous[i], &b.rows[i], sizeof(Instance));
    };
    while (first < last && same(first))
        ++first;
    while (last > first && same(last - 1))
        --last;
    if (first < last)
    {
        auto size = unsigned((last - first) * sizeof(Instance));
        if (!b.buffer->UpdateData(first * sizeof(Instance), size, b.rows.data() + first))
            return false;
        bytes += size;
    }
    b.rows.swap(b.previous);
    return true;
}

// Unit spheres use the same winding and analytic normals as Geometry.lua.
// Collapse each pole to a single vertex. There is no UV seam to preserve.
static void buildSphere(Geometry &g, unsigned sides, unsigned rings)
{
    const double pi = 3.14159265358979323846;
    const uint16_t north = uint16_t(1 + sides * (rings - 1));
    g.vertices.reserve(north + 1);
    g.indices.reserve(6 * sides * (rings - 1));
    g.vertices.push_back({{0, -1, 0}, {0, -1, 0}});
    for (unsigned j = 1; j < rings; ++j)
    {
        const double angle = pi * (double(j) / rings - .5);
        const double radius = std::cos(angle), y = std::sin(angle);
        for (unsigned i = 0; i < sides; ++i)
        {
            const double a = 2 * pi * i / sides;
            const Vector3 p(float(radius * std::cos(a)), float(y), float(radius * std::sin(a)));
            g.vertices.push_back({p, p});
            const uint16_t first = uint16_t(1 + (j - 1) * sides);
            const uint16_t u = first + i, w = first + (i + 1) % sides;
            if (j == 1)
                g.indices.insert(g.indices.end(), {0, u, w});
            if (j + 1 == rings)
                g.indices.insert(g.indices.end(), {u, north, w});
            else
                g.indices.insert(g.indices.end(), {u, uint16_t(u + sides), uint16_t(w + sides),
                                                  u, uint16_t(w + sides), w});
        }
    }
    g.vertices.push_back({{0, 1, 0}, {0, 1, 0}});
    g.closed = true;
}

struct SphereLevel
{
    unsigned sides, rings;
    float radius;
};
// Approximate screen-space chord error of 0.25 px at each switch.
// Keep the current coarser mesh for another 12% on approach. A new
// level must never exceed either dimension of the authored mesh.
static constexpr SphereLevel levels[] = {
    {6, 4, 1.5f}, {8, 4, 3.2f}, {12, 6, 7.3f}, {16, 8, 13},
    {24, 12, 29}, {32, 16, 52}, {48, 24, 116}, {64, 32, 207}, {96, 48, 466}};
static constexpr unsigned levelCount = sizeof(levels) / sizeof(levels[0]);

static unsigned chooseLevel(const Geometry &g, float pixels, unsigned previous)
{
    for (unsigned i = 0; i < levelCount; ++i)
    {
        const auto &level = levels[i];
        if (level.sides > g.segments || level.rings > g.rings ||
            (level.sides == g.segments && level.rings == g.rings))
            break;
        if (pixels <= level.radius * (previous == i + 1 ? 1.12f : 1.f))
            return i + 1;
    }
    return 0;
}

void Scene::prepareFinishes()
{
    if (!finishesDirty)
        return;
    finishesDirty = false;
    finishes.clear();
    std::map<Finish, unsigned> slots;
    for (auto &n : nodes)
    {
        n.materialSlot = 0;
        if (!n.geometry || n.parent == -2 || n.finish.w < .5f || n.color.w < 1.f)
            continue;
        Finish f{n.surface.x, n.surface.y, n.finish.x, n.finish.y, n.finish.z, n.finish.w};
        auto added = slots.emplace(f, unsigned(finishes.size()) + 1);
        if (added.second)
            finishes.push_back(f);
        n.materialSlot = added.first->second;
    }
}

void Scene::draw(bool shadow, bool transparent)
{
    if (order.empty() || (transparent && !hasAlpha))
        return;
    auto *d = CGlobals::GetRenderDevice();
    auto *scene = CGlobals::GetScene();
    auto *effects = CGlobals::GetEffectManager();
    auto *blocks = BlockWorldClient::GetInstance();
    if (!d || !d->GetCaps().supportsInstancing || !scene->GetCurrentCamera())
        return;
    const Vector3 eye = scene->GetCurrentCamera()->GetEyePosition();
    const auto base = origin - scene->GetRenderOrigin();
    const auto view = effects->GetViewTransform(), proj = effects->GetProjTransform();
    const auto vp = view * proj;
    const float nearZ = proj._33 != 0 ? std::abs(proj._43 / proj._33) : 0.f;
    const bool deferred = !transparent && blocks && blocks->GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER;
    const bool sharedPoints = deferred && !shadow && blocks->UsesDeferredPoints();
    const int pass = shadow ? 2 : (deferred ? 1 : 0);
    struct Item
    {
        Geometry *mesh;
        float depth;
        Instance row;
    };
    std::vector<Item> alpha;
    struct Range
    {
        Geometry *mesh;
        Batch *batch;
        unsigned first, count;
    };
    std::vector<Range> ranges;
    for (auto &b : batches)
        b.second.rows.clear();
    const auto viewport = d->GetViewport();
    const bool perspective = proj._34 != 0;
    const float scale = .5f * (std::max)(std::abs(proj._11) * viewport.Width,
                                         std::abs(proj._22) * viewport.Height);
    // Stay at full detail for unknown projections, such as warped shadow maps.
    const bool useLOD = geometryLOD && !transparent && viewport.Width && viewport.Height && scale > 0 &&
                        proj._14 == 0 && proj._24 == 0 &&
                        (perspective ? std::abs(proj._34) == 1 && proj._44 == 0 : proj._44 == 1);
    Batch *levelBatches[levelCount] = {};
    const bool forwardView = view.determinant() > 0 && proj._11 * proj._22 > 0;
    auto sphereBatch = [&](unsigned sides, unsigned rings) {
        auto &mesh = sphereLevels[(sides << 16) | rings];
        if (mesh.vertices.empty())
            buildSphere(mesh, sides, rings);
        return &batches[{&mesh, pass}];
    };
    if (!transparent && !shapes.empty())
    {
        byGeometry.resize(shapes.rbegin()->first + 1);
        for (auto &shape : shapes)
        {
            auto &batch = batches[{&shape.second, pass}];
            batch.cullBack = shape.second.closed && forwardView;
            byGeometry[shape.first] = &batch;
        }
    }
    const bool useCells = !shadow && blocks && blocks->IsInBlockWorld();
    // Adjacent parts often alternate between the same few block cells.
    // Cache within this pass only so world light edits take effect immediately.
    struct CellLight
    {
        uint64_t key = 0;
        float sky, torch;
        bool valid;
    };
    CellLight lights[64];
    for (unsigned id : order)
    {
        auto &n = nodes[id];
        if (!n.visible || !n.geometry || n.color.w <= 0 || (n.color.w < 1) != transparent || (shadow && !n.casts))
            continue;
        const auto &w = n.world;
        Vector3 p(w._41, w._42, w._43);
        const auto r = p * unit + base;
        // Keep the whole batch two-sided if any instance reverses winding
        // or crosses the near plane (including cameras inside a solid).
        auto *solid = (!transparent && !n.skin) ? byGeometry[n.geometry] : nullptr;
        const bool eligible = useLOD && solid && n.source->segments && n.positiveWinding;
        bool nearPlane = false;
        float depth = 1;
        if (!shadow)
        {
            const Vector3 center = (n.bounds.hi + n.bounds.lo) * (.5f * unit) + base;
            const float radius = (n.bounds.hi - n.bounds.lo).length() * .5f * unit;
            const auto v = center * view;
            const float z = proj._34 != 0 ? v.z : 1.f;
            if (v.z + radius < 0 || (std::abs(v.x) - radius) * std::abs(proj._11) > z + radius ||
                (std::abs(v.y) - radius) * std::abs(proj._22) > z + radius)
                continue;
            nearPlane = v.z - radius <= nearZ;
            depth = v.z;
        }
        if (solid && (!n.positiveWinding || nearPlane))
            solid->cullBack = false;
        const Vector3 *axes = nullptr;
        if (eligible && !nearPlane)
        {
            // Use this pass's viewport and projection, including orthographic
            // shadow maps. Parent bounds can include unrelated child geometry.
            const Vector3 size = n.localBounds.hi - n.localBounds.lo;
            const float radius = .5f * unit * (std::max)(size.x, (std::max)(size.y, size.z));
            if (shadow && perspective)
                depth = (r * view).z;
            const float projected = perspective ? scale * radius / (std::max)(.0001f, depth - radius)
                                                : scale * radius;
            auto &last = n.detail[shadow ? 1 : 0];
            last = static_cast<unsigned char>(chooseLevel(*n.source, projected, last));
            if (last)
            {
                const unsigned i = last - 1;
                if (!levelBatches[i])
                    levelBatches[i] = sphereBatch(levels[i].sides, levels[i].rings);
                solid = levelBatches[i];
                ++(shadow ? shadowReduced : reduced);
            }
            else
            {
                // At full detail keep the authored tessellation, but instance
                // different radii and materials together at that resolution.
                if (!solid->unitSphere)
                    solid->unitSphere = sphereBatch(n.source->segments, n.source->rings);
                solid = solid->unitSphere;
            }
            solid->cullBack = forwardView;
            axes = &n.source->axes;
        }
        auto finish = n.surface;
        if (useCells)
        {
            const auto pos = p * unit + origin;
            Uint16x3 cell;
            BlockCommon::ConvertToBlockIndex(pos.x, pos.y, pos.z, cell.x, cell.y, cell.z);
            const uint64_t key = 1 + (uint64_t(cell.x) | (uint64_t(cell.y) << 16) | (uint64_t(cell.z) << 32));
            auto &entry = lights[(cell.x + cell.y * 7u + cell.z * 19u) & 63u];
            if (entry.key != key)
            {
                uint8_t light[2] = {};
                entry.key = key;
                entry.valid = blocks->GetBlockMeshBrightness(cell, light);
                entry.sky = (std::max)(.1f, blocks->GetLightBrightnessFloat(light[1]));
                entry.torch = blocks->GetLightBrightnessFloat(light[0]);
            }
            if (entry.valid)
            {
                finish.z = entry.sky;
                finish.w = (std::max)(n.emission, entry.torch);
            }
        }
        Instance row{{w._11 * unit, w._21 * unit, w._31 * unit, r.x},
                     {w._12 * unit, w._22 * unit, w._32 * unit, r.y},
                     {w._13 * unit, w._23 * unit, w._33 * unit, r.z},
                     n.color,
                     finish,
                     n.finish};
        // Alpha is otherwise unused for opaque draws. 1 is the legacy shader,
        // 2 selects the common finish, 3..1026 select layered material entries.
        if (sharedPoints)
        {
            unsigned slot = materialOffset + n.materialSlot;
            row.tint.w = (n.materialSlot && slot <= MaxLayeredMaterials) ? float(2 + slot) : 2.f;
        }
        if (axes)
        {
            // The shader uses inverse-transpose normals, including parent shear.
            for (Vector4 *axis : {&row.x, &row.y, &row.z})
            {
                axis->x *= axes->x;
                axis->y *= axes->y;
                axis->z *= axes->z;
            }
        }
        if (transparent)
            alpha.push_back({n.skin ? &n.skin->mesh : n.source, (r * view).z, row});
        else if (n.skin)
            batches[{&n.skin->mesh, pass}].rows.push_back(row);
        else
            solid->rows.push_back(row);
    }
    if (transparent)
    {
        std::stable_sort(alpha.begin(), alpha.end(),
                         [](const Item &a, const Item &b) { return a.depth > b.depth; });
        for (auto &item : alpha)
        {
            auto &b = batches[{item.mesh, 3}];
            if (ranges.empty() || ranges.back().batch != &b)
                ranges.push_back({item.mesh, &b, unsigned(b.rows.size()), 0});
            ++ranges.back().count;
            b.rows.push_back(item.row);
        }
    }
    else
    {
        for (auto &pair : batches)
            if (!pair.second.rows.empty())
                ranges.push_back({pair.first.first, &pair.second, 0, unsigned(pair.second.rows.size())});
    }
    if (ranges.empty())
        return;
    if (!declaration && !d->CreateVertexDeclaration(layout, &declaration))
        return;
    effects->EndEffect();
    auto *fx = CGlobals::GetAssetManager()->LoadEffectFile("scene3d", ":IDR_FX_SCENE3D");
    if (!fx)
        return;
    fx->LoadAsset();
    SavedState saved(d);
    if (!fx->IsValid() || !fx->begin(false, 0))
        return;
    if (fx->BeginPass(pass))
    {
        d->SetVertexDeclaration(declaration);
        d->SetRenderState(ERenderState::ZENABLE, TRUE);
        d->SetRenderState(ERenderState::ZWRITEENABLE, !transparent);
        d->SetRenderState(ERenderState::ZFUNC, RSV_CMP_LESSEQUAL);
        d->SetRenderState(ERenderState::CULLMODE, RSV_CULL_NONE);
        d->SetRenderState(ERenderState::ALPHABLENDENABLE, transparent);
        if (transparent)
        {
            d->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_SRCALPHA);
            d->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_INVSRCALPHA);
        }
        auto sun = -scene->GetSunLight().GetSunDirection();
        const auto e = eye - scene->GetRenderOrigin();
        fx->SetMatrix("shapesVP", vp);
        fx->SetMatrix("shapesView", view);
        fx->SetVector4("shapesEye", {e.x, e.y, e.z, 1});
        fx->SetVector4("shapesSun", {sun.x, sun.y, sun.z, blocks ? blocks->GetSunIntensity() : 1.f});
        if (!shadow)
        {
            const char *positions[] = {"shapesLamp", "shapesLamp2", "shapesLamp3", "shapesLamp4"};
            const char *colors[] = {"shapesLampColor", "shapesLampColor2", "shapesLampColor3", "shapesLampColor4"};
            for (unsigned slot = 0; !sharedPoints && slot < 4; ++slot)
            {
                const auto &lamp = lamps[slot];
                const auto l = base + lamp.position * unit;
                const auto &c = lamp.color;
                fx->SetVector4(positions[slot], {l.x, l.y, l.z, 1.f / (lamp.radius * unit)});
                fx->SetVector4(colors[slot], {c.x, c.y, c.z, c.x + c.y + c.z});
            }
            fx->SetVector4("shapesSky", {skyColor.x, skyColor.y, skyColor.z, 1});
            fx->SetVector4("shapesGround", {groundColor.x, groundColor.y, groundColor.z, 1});
        }
        fx->CommitChanges();
        bool culling = false;
        for (auto &range : ranges)
        {
            auto &b = *range.batch;
            auto &g = *range.mesh;
            if (range.first == 0 && !upload(d, g, b, uploads))
            {
                b.reset();
                continue;
            }
            if (!b.buffer)
                continue;
            if (culling != b.cullBack)
            {
                culling = b.cullBack;
                d->SetRenderState(ERenderState::CULLMODE, culling ? RSV_CULL_CCW : RSV_CULL_NONE);
            }
            d->SetStreamSource(0, g.vb, 0, sizeof(Vertex));
            d->SetIndices(g.ib);
            d->SetStreamSource(1, b.buffer, range.first * sizeof(Instance), sizeof(Instance));
            d->SetStreamSourceFreq(1, 0x80000001u);
            d->SetStreamSourceFreq(0, 0x40000000u | range.count);
            if (d->DrawIndexedInstanced(EPrimitiveType::TRIANGLELIST, 0, 0, unsigned(g.indices.size() / 3),
                                        range.count))
            {
                ++draws;
                (shadow ? shadowTriangles : triangles) += uint64_t(g.indices.size() / 3) * range.count;
                if (!shadow)
                    instances += range.count;
            }
        }
        fx->EndPass();
    }
    fx->end();
}
} // namespace Scene3D
} // namespace ParaEngine
#endif
