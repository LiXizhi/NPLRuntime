#include "ParaEngine.h"
#ifndef NPLRUNTIME_SERVER
#include "Runtime.h"
#include "SceneObject.h"
#include "BaseCamera.h"
#include "SunLight.h"
#include "EffectManager.h"
#include "ParaWorldAsset.h"
#include "TextureEntity.h"
#include "VertexDeclaration.h"
#include "BlockEngine/BlockWorldClient.h"
#include "BlockEngine/BlockCommon.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace ParaEngine
{
namespace Scene3D
{
namespace
{
struct CustomShaderEntry
{
    std::string source;
    std::unique_ptr<CEffectFile> effect;
    bool compiled = false;
    bool failed = false;
    std::string error;
};

std::unordered_map<std::string, CustomShaderEntry> &CustomShaders()
{
    static std::unordered_map<std::string, CustomShaderEntry> s_shaders;
    return s_shaders;
}
} // namespace

std::string GetBaseShaderSource()
{
    CParaFile file(":IDR_FX_SCENE3D");
    if (!file.isEof() && file.getBuffer() && file.getSize() > 0)
        return std::string(file.getBuffer(), static_cast<size_t>(file.getSize()));
    CParaFile disk("shaders/fx/scene3d.fx");
    if (!disk.isEof() && disk.getBuffer() && disk.getSize() > 0)
        return std::string(disk.getBuffer(), static_cast<size_t>(disk.getSize()));
    return std::string();
}

bool CompileCustomShader(const std::string &key, const std::string &source, std::string &outError)
{
    outError.clear();
    if (key.empty() || source.empty())
    {
        outError = "Scene3D: custom shader key and source required";
        return false;
    }
    auto &table = CustomShaders();
    auto it = table.find(key);
    if (it != table.end() && it->second.source == source)
    {
        auto &entry = it->second;
        if (entry.compiled && entry.effect && entry.effect->IsValid())
            return true;
        if (entry.failed)
        {
            outError = entry.error;
            return false;
        }
        if (CGlobals::GetRenderDevice() && entry.effect)
        {
            HRESULT hr = entry.effect->InitDeviceObjects();
            entry.compiled = SUCCEEDED(hr) && entry.effect->IsValid();
            entry.failed = !entry.compiled;
            entry.error = entry.failed ? entry.effect->GetLastCompileError() : std::string();
            outError = entry.error;
            return entry.compiled;
        }
        return true;
    }

    CustomShaderEntry entry;
    entry.source = source;
    std::string effectName = "scene3d_custom_" + key;
    entry.effect = std::unique_ptr<CEffectFile>(new CEffectFile(effectName.c_str()));
    entry.effect->SetSourceCode(source);
    if (CGlobals::GetRenderDevice())
    {
        HRESULT hr = entry.effect->InitDeviceObjects();
        entry.compiled = SUCCEEDED(hr) && entry.effect->IsValid();
        entry.failed = !entry.compiled;
        if (entry.failed)
        {
            entry.error = entry.effect->GetLastCompileError();
            if (entry.error.empty())
                entry.error = "Scene3D: custom shader compilation failed";
            outError = entry.error;
        }
    }
    const bool ok = !entry.failed;
    table[key] = std::move(entry);
    return ok;
}

CEffectFile *GetCustomShader(const std::string &key)
{
    if (key.empty())
        return nullptr;
    auto &table = CustomShaders();
    auto it = table.find(key);
    if (it == table.end())
        return nullptr;
    auto &entry = it->second;
    if (entry.failed)
        return nullptr;
    if (!entry.compiled && entry.effect && CGlobals::GetRenderDevice())
    {
        HRESULT hr = entry.effect->InitDeviceObjects();
        entry.compiled = SUCCEEDED(hr) && entry.effect->IsValid();
        entry.failed = !entry.compiled;
        if (entry.failed)
            entry.error = entry.effect->GetLastCompileError();
    }
    return (entry.compiled && entry.effect && entry.effect->IsValid()) ? entry.effect.get() : nullptr;
}

void InvalidateCustomShaders()
{
    for (auto &pair : CustomShaders())
    {
        if (pair.second.effect)
            pair.second.effect->DeleteDeviceObjects();
        pair.second.compiled = false;
    }
}
static constexpr uint32_t kBlendOpAdd = 1u;
static constexpr uint32_t kBlendOpRevSubtract = 3u;
static VertexDeclarationPtr declaration = nullptr;
static VertexElement layout[] = {
    {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
    {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
    {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
    {0, 32, D3DDECLTYPE_UBYTE4N, 0, D3DDECLUSAGE_BINORMAL, 0},
    {1, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 1},
    {1, 16, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 2},
    {1, 32, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 3},
    {1, 48, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 4},
    // Keep raw float channels. The GL translator swizzles COLOR inputs from BGRA.
    {1, 64, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_BLENDWEIGHT, 0},
    {1, 80, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_BLENDINDICES, 0},
    {1, 96, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 5},
    {1, 112, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TANGENT, 0},
    D3DDECL_END()};

void Geometry::invalidate()
{
    ReleaseRHIResource(vb);
    ReleaseRHIResource(ib);
    ReleaseRHIResource(wireIb);
    wireIndexCount = 0;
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
    {
        if (n.skin)
            n.skin->mesh.invalidate();
        if (n.morph)
            n.morph->mesh.invalidate();
        n.customEffect = nullptr;
        if (!n.customShaderKey.empty())
            n.customShaderDirty = true;
    }
}
void Invalidate()
{
    for (auto &pair : Scenes())
        pair.second.invalidate();
    InvalidateCustomShaders();
    SAFE_RELEASE(declaration);
}
void Draw(bool shadow, bool transparent, bool primaryViewport)
{
    for (auto &pair : Scenes())
        pair.second.draw(shadow, transparent, primaryViewport, false);
}
void DrawBackground(bool primaryViewport)
{
    for (auto &pair : Scenes())
        pair.second.draw(false, false, primaryViewport, true);
}

struct SavedState
{
    IRenderDevice *d;
    ERenderState keys[12] = {
        ERenderState::ZENABLE,  ERenderState::ZWRITEENABLE, ERenderState::CULLMODE, ERenderState::ALPHABLENDENABLE,
        ERenderState::SRCBLEND, ERenderState::DESTBLEND,    ERenderState::BLENDOP,  ERenderState::ZFUNC,
        ERenderState::SEPARATEALPHABLENDENABLE, ERenderState::SRCBLENDALPHA, ERenderState::DESTBLENDALPHA, ERenderState::BLENDOPALPHA};
    uint32_t values[12];
    explicit SavedState(IRenderDevice *d) : d(d)
    {
        for (int i = 0; i < 12; i++)
            values[i] = d->GetRenderState(keys[i]);
    }
    ~SavedState()
    {
        for (int i = 0; i < 12; i++)
            d->SetRenderState(keys[i], values[i]);
        for (int stream = 0; stream < 2; ++stream)
        {
            d->SetStreamSourceFreq(stream, 1);
            d->SetStreamSource(stream, nullptr, 0, 0);
        }
        d->SetIndices(nullptr);
    }
};

static TextureEntity *resolveTexture(const std::string &path)
{
    if (path.empty())
        return nullptr;
    auto *assets = CGlobals::GetAssetManager();
    if (!assets)
        return nullptr;
    if (TextureEntity *existing = assets->GetTexture(path))
        return existing;
    return assets->LoadTexture("", path, TextureEntity::StaticTexture);
}

static bool upload(IRenderDevice *d, Geometry &g, Scene::Batch &b, unsigned &bytes, bool wantWire)
{
    auto vs = unsigned(g.vertices.size() * sizeof(Vertex));
    if (!g.vb)
    {
        g.vb = d->CreateBuffer(vs, false, g.dynamic ? ERHIBufferUsage::Dynamic : ERHIBufferUsage::Static, g.vertices.data());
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
    if (wantWire && !g.wireIb && g.topology == TOPOLOGY_TRIANGLES && g.indices.size() >= 3)
    {
        std::vector<uint16_t> edges;
        edges.reserve(g.indices.size() * 2);
        std::unordered_set<uint32_t> seen;
        seen.reserve(g.indices.size());
        auto addEdge = [&](uint16_t a, uint16_t b) {
            if (a == b) return;
            uint32_t lo = a < b ? a : b;
            uint32_t hi = a < b ? b : a;
            uint32_t key = (lo << 16) | hi;
            if (seen.insert(key).second)
            {
                edges.push_back(a);
                edges.push_back(b);
            }
        };
        for (size_t i = 0; i + 2 < g.indices.size(); i += 3)
        {
            uint16_t a = g.indices[i], b = g.indices[i + 1], c = g.indices[i + 2];
            addEdge(a, b);
            addEdge(b, c);
            addEdge(c, a);
        }
        if (!edges.empty())
        {
            auto size = unsigned(edges.size() * sizeof(uint16_t));
            g.wireIb = d->CreateBuffer(size, true, ERHIBufferUsage::Static, edges.data());
            if (g.wireIb)
            {
                g.wireIndexCount = unsigned(edges.size());
                bytes += size;
            }
        }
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
// Collapse each pole to a single vertex for untextured LOD sharing.
static void buildSphere(Geometry &g, unsigned sides, unsigned rings)
{
    const double pi = 3.14159265358979323846;
    const uint16_t north = uint16_t(1 + sides * (rings - 1));
    g.vertices.reserve(north + 1);
    g.indices.reserve(6 * sides * (rings - 1));
    g.vertices.push_back({{0, -1, 0}, {0, -1, 0}, {0.5f, 1.f}, {255, 255, 255, 255}});
    for (unsigned j = 1; j < rings; ++j)
    {
        const double v = 1.0 - double(j) / rings;
        const double angle = pi * (double(j) / rings - .5);
        const double radius = std::cos(angle), y = std::sin(angle);
        for (unsigned i = 0; i < sides; ++i)
        {
            const double u = double(i) / sides;
            const double a = 2 * pi * u;
            const Vector3 p(float(radius * std::cos(a)), float(y), float(radius * std::sin(a)));
            g.vertices.push_back({p, p, {float(u), float(v)}, {255, 255, 255, 255}});
            const uint16_t first = uint16_t(1 + (j - 1) * sides);
            const uint16_t idxU = first + i, idxW = first + (i + 1) % sides;
            if (j == 1)
                g.indices.insert(g.indices.end(), {0, idxU, idxW});
            if (j + 1 == rings)
                g.indices.insert(g.indices.end(), {idxU, north, idxW});
            else
                g.indices.insert(g.indices.end(), {idxU, uint16_t(idxU + sides), uint16_t(idxW + sides),
                                                  idxU, uint16_t(idxW + sides), idxW});
        }
    }
    g.vertices.push_back({{0, 1, 0}, {0, 1, 0}, {0.5f, 0.f}, {255, 255, 255, 255}});
    g.closed = true;
}

struct SphereLevel
{
    unsigned sides, rings;
    float radius;
};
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

static uint8_t makeBatchFlags(const Node &n, bool isLine)
{
    uint8_t f = 0;
    if (n.depthWrite) f |= 1u;
    if (n.depthTest) f |= 2u;
    if (n.extra.y > 0.f) f |= 4u;
    if (n.unlit) f |= 8u;
    if (n.useFog) f |= 16u;
    if (isLine) f |= 32u;
    if (n.wireframe) f |= 64u;
    if (n.clipping) f |= 128u;
    return f;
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
        if (!n.geometry || n.parent == -2 || n.finish.w < .5f || n.color.w < 1.f || n.usesExtendedPBR())
            continue;
        Finish f{n.surface.x, n.surface.y, n.finish.x, n.finish.y, n.finish.z, n.finish.w};
        auto added = slots.emplace(f, unsigned(finishes.size()) + 1);
        if (added.second)
            finishes.push_back(f);
        n.materialSlot = added.first->second;
    }
}

void Scene::draw(bool shadow, bool transparent, bool primary, bool background)
{
    if (order.empty() || (transparent && !hasAlpha) || (background && !hasBackground))
        return;
    auto *d = CGlobals::GetRenderDevice();
    auto *scene = CGlobals::GetScene();
    auto *effects = CGlobals::GetEffectManager();
    auto *blocks = BlockWorldClient::GetInstance();
    if (!d || !d->GetCaps().supportsInstancing || !scene->GetCurrentCamera())
        return;

    const DVector3 eyeD = scene->GetCurrentCamera()->GetEyePosition();
    const Vector3 renderOrigin = scene->GetRenderOrigin();
    const DVector3 baseD = origin - DVector3(renderOrigin.x, renderOrigin.y, renderOrigin.z);
    const Vector3 base(float(baseD.x), float(baseD.y), float(baseD.z));
    const auto view = effects->GetViewTransform(), proj = effects->GetProjTransform();
    const auto renderVP = view * proj;
    // Fold (origin - renderOrigin) into shapesView / shapesVP in double precision so all
    // shader-visible positions (x.w/y.w/z.w, wp, i.worldU.xyz, shapesEye, lights, clip planes)
    // stay in Scene3D's fixed Three.js-style origin-relative space. Internally, built-in vertex
    // shaders also receive shapesRenderShift / shapesRenderView / shapesRenderVP so vertex
    // projection retains full camera floating-origin precision even 100+ km from scene origin.
    double svD[4][4];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            svD[r][c] = double(view.m[r][c]);
    for (int c = 0; c < 4; ++c)
        svD[3][c] = baseD.x * double(view.m[0][c])
                  + baseD.y * double(view.m[1][c])
                  + baseD.z * double(view.m[2][c])
                  + double(view.m[3][c]);
    Matrix4 sceneView, sceneVP;
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            sceneView.m[r][c] = float(svD[r][c]);
            double s = 0.0;
            for (int k = 0; k < 4; ++k)
                s += svD[r][k] * double(proj.m[k][c]);
            sceneVP.m[r][c] = float(s);
        }
    }
    const float nearZ = proj._33 != 0 ? std::abs(proj._43 / proj._33) : 0.f;
    const bool deferred = !transparent && blocks && blocks->GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER;
    bool hasNonPointLight = false;
    for (unsigned slot = 0; slot < MAX_LIGHTS; ++slot)
    {
        if (lights[slot].type == 2 || lights[slot].type == 3 || lights[slot].type == 4)
        {
            hasNonPointLight = true;
            break;
        }
    }
    const bool hasClip = activeClipPlanes > 0;
    const bool sharedPoints = deferred && !shadow && blocks->UsesDeferredPoints() && !hasNonPointLight && !hasClip && !fogOverride;
    const int basePass = shadow ? 2 : (deferred ? 1 : 0);

    struct AlphaItem
    {
        BatchKey key;
        float depth;
        Instance row;
    };
    std::vector<AlphaItem> alpha;
    struct Range
    {
        BatchKey key;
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
    const bool useLOD = geometryLOD && !transparent && viewport.Width && viewport.Height && scale > 0 &&
                        proj._14 == 0 && proj._24 == 0 &&
                        (perspective ? std::abs(proj._34) == 1 && proj._44 == 0 : proj._44 == 1);
    Batch *levelBatches[levelCount] = {};
    const bool forwardView = view.determinant() > 0 && proj._11 * proj._22 > 0;
    auto defaultKey = [&](Geometry *mesh, int pass) {
        BatchKey k;
        k.mesh = mesh;
        k.pass = pass;
        k.flags = 1u | 2u | 16u | 128u; // depthWrite | depthTest | useFog | clipping
        return k;
    };
    auto sphereBatch = [&](unsigned sides, unsigned rings) {
        auto &mesh = sphereLevels[(sides << 16) | rings];
        if (mesh.vertices.empty())
            buildSphere(mesh, sides, rings);
        return &batches[defaultKey(&mesh, basePass)];
    };
    if (!transparent && !background && !shapes.empty())
    {
        byGeometry.resize(shapes.rbegin()->first + 1, nullptr);
        for (auto &shape : shapes)
        {
            if (shape.second.topology != TOPOLOGY_TRIANGLES)
            {
                byGeometry[shape.first] = nullptr;
                continue;
            }
            auto &batch = batches[defaultKey(&shape.second, basePass)];
            batch.cullBack = shape.second.closed && forwardView;
            batch.cullFront = false;
            byGeometry[shape.first] = &batch;
        }
    }

    const bool useCells = !shadow && blocks && blocks->IsInBlockWorld();
    struct CellLight
    {
        uint64_t key = 0;
        float sky, torch;
        bool valid;
    };
    CellLight lightsCache[64];

    for (unsigned id : order)
    {
        auto &n = nodes[id];
        if (!n.visible || !n.geometry || !n.source || n.color.w <= 0.f)
            continue;
        const bool isLine = n.source->topology != TOPOLOGY_TRIANGLES || n.wireframe;
        const bool isBg = n.isOpaqueBackground(isLine);
        if (shadow && (!n.casts || isLine || n.blending != BLEND_NORMAL || isBg))
            continue;
        const bool isForwardTrans = n.isForwardTransparent(isLine);
        if (background)
        {
            if (!isBg)
                continue;
        }
        else if (transparent)
        {
            if (!isForwardTrans)
                continue;
        }
        else if (isForwardTrans || isBg)
        {
            continue;
        }

        if (n.texturesDirty)
        {
            n.colorTex = resolveTexture(n.colorMapPath);
            n.normalTex = resolveTexture(n.normalMapPath);
            n.ormTex = resolveTexture(n.ormMapPath);
            n.emissiveTex = resolveTexture(n.emissiveMapPath);
            n.texturesDirty = false;
        }
        if (n.customShaderDirty || (!n.customShaderKey.empty() && !n.customEffect))
        {
            n.customEffect = n.customShaderKey.empty() ? nullptr : GetCustomShader(n.customShaderKey);
            n.customShaderDirty = false;
        }

        const auto &w = n.world;
        Vector3 p(w._41, w._42, w._43);
        const auto r = p * unit + base;

        const bool special = n.isSpecialState() || n.instanced != nullptr;
        auto *solid = (!transparent && !background && !n.skin && !n.morph && !special) ? byGeometry[n.geometry] : nullptr;
        const bool eligible = useLOD && solid && n.source->segments && n.positiveWinding && !n.hasTextures() && !n.source->hasVertexColor;

        bool nearPlane = false;
        float depth = 1.f;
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
            const Vector3 size = n.localBounds.hi - n.localBounds.lo;
            const float radius = .5f * unit * (std::max)(size.x, (std::max)(size.y, size.z));
            if (shadow && perspective)
                depth = (r * view).z;
            const float projected = perspective ? scale * radius / (std::max)(.0001f, depth - radius)
                                                : scale * radius;
            unsigned char prev = n.detail[shadow ? 1 : 0];
            unsigned char chosen = static_cast<unsigned char>(chooseLevel(*n.source, projected, prev));
            if (primary)
                n.detail[shadow ? 1 : 0] = chosen;
            if (chosen)
            {
                const unsigned i = chosen - 1;
                if (!levelBatches[i])
                    levelBatches[i] = sphereBatch(levels[i].sides, levels[i].rings);
                solid = levelBatches[i];
                if (primary)
                    ++(shadow ? shadowReduced : reduced);
            }
            else
            {
                if (!solid->unitSphere)
                    solid->unitSphere = sphereBatch(n.source->segments, n.source->rings);
                solid = solid->unitSphere;
            }
            solid->cullBack = forwardView;
            axes = &n.source->axes;
        }

        auto finishSurface = n.surface;
        if (useCells && n.useBlockLight)
        {
            const DVector3 pos(double(p.x) * unit + origin.x, double(p.y) * unit + origin.y, double(p.z) * unit + origin.z);
            Uint16x3 cell;
            BlockCommon::ConvertToBlockIndex(float(pos.x), float(pos.y), float(pos.z), cell.x, cell.y, cell.z);
            const uint64_t key = 1 + (uint64_t(cell.x) | (uint64_t(cell.y) << 16) | (uint64_t(cell.z) << 32));
            auto &entry = lightsCache[(cell.x + cell.y * 7u + cell.z * 19u) & 63u];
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
                finishSurface.z = entry.sky;
                finishSurface.w = (std::max)(n.emission, entry.torch);
            }
        }

        auto buildRow = [&](const Matrix4 &mat, const Vector4 &tint, const Vector4 &surf,
                            const Vector4 &fin, const Vector4 &uvt, const Vector4 &ext) -> Instance {
            Vector3 rp = Vector3(mat._41, mat._42, mat._43) * unit;
            Instance row{{mat._11 * unit, mat._21 * unit, mat._31 * unit, rp.x},
                         {mat._12 * unit, mat._22 * unit, mat._32 * unit, rp.y},
                         {mat._13 * unit, mat._23 * unit, mat._33 * unit, rp.z},
                         tint,
                         surf,
                         fin,
                         uvt,
                         ext};
            // Alpha is otherwise unused for opaque draws. 1 is the legacy/extended PBR path,
            // 2 selects the common deferred finish, 3..1026 select shared layered finishes.
            if (sharedPoints && !n.usesExtendedPBR() && !n.source->hasVertexColor && tint.w >= 1.f)
            {
                unsigned slot = materialOffset + n.materialSlot;
                row.tint.w = (n.materialSlot && slot <= MaxLayeredMaterials) ? float(2 + slot) : 2.f;
            }
            if (axes)
            {
                for (Vector4 *axis : {&row.x, &row.y, &row.z})
                {
                    axis->x *= axes->x;
                    axis->y *= axes->y;
                    axis->z *= axes->z;
                }
            }
            return row;
        };

        auto nodeBatchKey = [&](Geometry *mesh, int pass) {
            BatchKey k;
            k.mesh = mesh;
            k.pass = pass;
            if (!shadow || n.extra.y > 0.f)
                k.colorTex = n.colorTex;
            if (!shadow)
            {
                k.normalTex = n.normalTex;
                k.ormTex = n.ormTex;
                k.emissiveTex = n.emissiveTex;
            }
            k.side = n.side;
            k.blending = n.blending;
            k.flags = makeBatchFlags(n, isLine);
            k.renderOrder = n.renderOrder;
            k.customEffect = (n.customEffect && n.customEffect->IsValid() && n.customEffect->totalPasses() > pass)
                ? n.customEffect
                : nullptr;
            k.customUniformBlock = k.customEffect ? n.customUniformBlock : 0u;
            return k;
        };

        const int effectivePass = shadow ? ((n.extra.y > 0.f && n.colorTex) ? 3 : 2)
                                         : (isLine ? 4 : (transparent ? 0 : basePass));

        if (n.instanced)
        {
            Geometry *mesh = n.source;
            BatchKey k = nodeBatchKey(mesh, effectivePass);
            auto &b = batches[k];
            bool closed = mesh->closed && !isLine;
            b.cullBack = ((n.side == SIDE_FRONT && (!nearPlane || background)) || (n.side == SIDE_AUTO && closed && !nearPlane)) && forwardView && n.positiveWinding;
            b.cullFront = (n.side == SIDE_BACK) && forwardView && n.positiveWinding && (!nearPlane || background);
            for (const auto &inst : n.instanced->rows)
            {
                Matrix4 im = Matrix4::IDENTITY;
                im._11 = inst.x.x; im._21 = inst.x.y; im._31 = inst.x.z; im._41 = inst.x.w;
                im._12 = inst.y.x; im._22 = inst.y.y; im._32 = inst.y.z; im._42 = inst.y.w;
                im._13 = inst.z.x; im._23 = inst.z.y; im._33 = inst.z.z; im._43 = inst.z.w;
                Matrix4 combined = im.Multiply4x3(w);
                Vector4 c = {inst.tint.x * n.color.x, inst.tint.y * n.color.y, inst.tint.z * n.color.z, inst.tint.w * n.color.w};
                Instance row = buildRow(combined, c, finishSurface, n.finish, n.uvTransform, n.extra);
                if (transparent)
                {
                    Vector3 wp(row.x.w, row.y.w, row.z.w);
                    alpha.push_back({k, ((wp + base) * view).z, row});
                }
                else
                    b.rows.push_back(row);
            }
            continue;
        }

        Instance row = buildRow(w, n.color, finishSurface, n.finish, n.uvTransform, n.extra);
        Geometry *activeMesh = n.skin ? &n.skin->mesh : (n.morph ? &n.morph->mesh : n.source);
        if (transparent)
        {
            BatchKey k = nodeBatchKey(activeMesh, effectivePass);
            alpha.push_back({k, (r * view).z, row});
        }
        else if (n.skin || n.morph || special)
        {
            BatchKey k = nodeBatchKey(activeMesh, effectivePass);
            auto &b = batches[k];
            bool closed = activeMesh->closed && !isLine;
            b.cullBack = ((n.side == SIDE_FRONT && (!nearPlane || background)) || (n.side == SIDE_AUTO && closed && !nearPlane)) && forwardView && n.positiveWinding;
            b.cullFront = (n.side == SIDE_BACK) && forwardView && n.positiveWinding && (!nearPlane || background);
            b.rows.push_back(row);
        }
        else
        {
            solid->rows.push_back(row);
        }
    }

    if (transparent)
    {
        std::stable_sort(alpha.begin(), alpha.end(), [](const AlphaItem &a, const AlphaItem &b) {
            if (a.key.renderOrder != b.key.renderOrder)
                return a.key.renderOrder < b.key.renderOrder;
            return a.depth > b.depth;
        });
        for (auto &item : alpha)
        {
            BatchKey k = item.key;
            k.pass = item.key.pass == 4 ? 4 : 0;
            auto &b = batches[k];
            b.cullBack = (k.side == SIDE_FRONT) && forwardView;
            b.cullFront = (k.side == SIDE_BACK) && forwardView;
            if (ranges.empty() || ranges.back().batch != &b)
                ranges.push_back({k, &b, unsigned(b.rows.size()), 0});
            ++ranges.back().count;
            b.rows.push_back(item.row);
        }
    }
    else
    {
        for (auto &pair : batches)
            if (!pair.second.rows.empty())
                ranges.push_back({pair.first, &pair.second, 0, unsigned(pair.second.rows.size())});
    }
    if (ranges.empty())
        return;

    if (!declaration && !d->CreateVertexDeclaration(layout, &declaration))
        return;
    effects->EndEffect();
    auto *defaultFx = CGlobals::GetAssetManager()->LoadEffectFile("scene3d", ":IDR_FX_SCENE3D");
    if (!defaultFx)
        return;
    defaultFx->LoadAsset();
    SavedState saved(d);
    if (!defaultFx->IsValid())
        return;

    auto sun = -scene->GetSunLight().GetSunDirection();
    const DVector3 eyeRelD = eyeD - origin;
    const Vector3 e(float(eyeRelD.x), float(eyeRelD.y), float(eyeRelD.z));
    const bool fogOn = fogOverride ? true : scene->IsFogEnabled();
    const float fogModeFlag = fogOverride ? 2.f : (fogOn ? 1.f : 0.f);
    const LinearColor fogCol = fogOverride
        ? LinearColor(fogColorOverride.x, fogColorOverride.y, fogColorOverride.z, 1.f)
        : scene->GetFogColor();
    const float fogStart = fogOverride ? (fogStartOverride * unit) : scene->GetFogStart();
    const float fogEnd = fogOverride ? (fogEndOverride * unit) : scene->GetFogEnd();
    TextureEntity *whiteTex = CGlobals::GetAssetManager()->GetDefaultTexture(0);

    bool currentClipEnabled = true;
    auto setClipUniforms = [&](CEffectFile *targetFx, bool enableClip) {
        static const char *clipNames[MAX_CLIP_PLANES] = {
            "shapesClipPlane0", "shapesClipPlane1", "shapesClipPlane2", "shapesClipPlane3"};
        const bool useIntersect = enableClip && activeClipPlanes > 0 && clipIntersection;
        for (unsigned cp = 0; cp < MAX_CLIP_PLANES; ++cp)
        {
            if (enableClip && cp < activeClipPlanes)
            {
                const auto &pl = clipPlanes[cp];
                float dWorld = pl.w * unit;
                targetFx->SetVector4(clipNames[cp], {pl.x, pl.y, pl.z, dWorld});
            }
            else
            {
                targetFx->SetVector4(clipNames[cp], {0.f, 0.f, 0.f, useIntersect ? -1e6f : 1.f});
            }
        }
        targetFx->SetVector4("shapesFogColor", {fogCol.r, fogCol.g, fogCol.b, useIntersect ? -1.f : 1.f});
        currentClipEnabled = enableClip;
    };

    auto setCommonUniforms = [&](CEffectFile *targetFx) {
        targetFx->SetMatrix("shapesVP", sceneVP);
        targetFx->SetMatrix("shapesView", sceneView);
        targetFx->SetMatrix("shapesRenderVP", renderVP);
        targetFx->SetMatrix("shapesRenderView", view);
        targetFx->SetVector4("shapesRenderShift", {float(-baseD.x), float(-baseD.y), float(-baseD.z), 0.f});
        targetFx->SetVector4("shapesEye", {e.x, e.y, e.z, fogEnd});
        targetFx->SetVector4("shapesSun", {sun.x, sun.y, sun.z, blocks ? blocks->GetSunIntensity() : 1.f});
        const float tSec = float(clock);
        targetFx->SetVector4("shapesTime", {tSec, std::sin(tSec), std::cos(tSec), unit});
        targetFx->SetVector4("shapesOrigin", {float(origin.x), float(origin.y), float(origin.z), unit > 1e-6f ? (1.f / unit) : 1.f});
        setClipUniforms(targetFx, true);
        if (!shadow)
        {
            static const char *posNames[MAX_LIGHTS] = {
                "shapesLightPos0", "shapesLightPos1", "shapesLightPos2", "shapesLightPos3",
                "shapesLightPos4", "shapesLightPos5", "shapesLightPos6", "shapesLightPos7"};
            static const char *colNames[MAX_LIGHTS] = {
                "shapesLightColor0", "shapesLightColor1", "shapesLightColor2", "shapesLightColor3",
                "shapesLightColor4", "shapesLightColor5", "shapesLightColor6", "shapesLightColor7"};
            static const char *dirNames[MAX_LIGHTS] = {
                "shapesLightDir0", "shapesLightDir1", "shapesLightDir2", "shapesLightDir3",
                "shapesLightDir4", "shapesLightDir5", "shapesLightDir6", "shapesLightDir7"};
            for (unsigned slot = 0; slot < MAX_LIGHTS; ++slot)
            {
                const auto &lt = lights[slot];
                bool enabled = lt.type != 0;
                if (enabled && lt.nodeId > 0)
                {
                    if (lt.nodeId >= nodes.size() || nodes[lt.nodeId].parent < 0 || !nodes[lt.nodeId].visible)
                        enabled = false;
                }
                if (!enabled)
                {
                    targetFx->SetVector4(posNames[slot], {0, 0, 0, 1});
                    targetFx->SetVector4(colNames[slot], {0, 0, 0, 0});
                    targetFx->SetVector4(dirNames[slot], {0, 0, 0, -2});
                    continue;
                }
                const auto &c = lt.color;
                if (lt.type == 3)
                {
                    // Directional light: position stores incoming direction toward light, w = -1
                    Vector3 dvec = -lt.direction;
                    if (dvec.normalise() < 1e-6f)
                        dvec = Vector3(0, 1, 0);
                    targetFx->SetVector4(posNames[slot], {dvec.x, dvec.y, dvec.z, -1.f});
                    targetFx->SetVector4(colNames[slot], {c.x, c.y, c.z, c.x + c.y + c.z});
                    targetFx->SetVector4(dirNames[slot], {0, 0, 0, -2.f});
                }
                else if (lt.type == 4)
                {
                    // RectAreaLight: pos.w = -2 - halfW, dir.xyz = normal * halfH, dir.w = invRadius
                    const auto l = lt.position * unit;
                    const float halfW = (std::max)(0.05f, lt.angle * 0.5f * unit);
                    const float halfH = (std::max)(0.05f, lt.penumbra * 0.5f * unit);
                    Vector3 rn = lt.direction;
                    if (rn.normalise() < 1e-6f)
                        rn = Vector3(0, 0, 1);
                    targetFx->SetVector4(posNames[slot], {l.x, l.y, l.z, -2.f - halfW});
                    targetFx->SetVector4(colNames[slot], {c.x, c.y, c.z, c.x + c.y + c.z});
                    targetFx->SetVector4(dirNames[slot], {rn.x * halfH, rn.y * halfH, rn.z * halfH, 1.f / (std::max)(.001f, lt.radius * unit)});
                }
                else
                {
                    const auto l = lt.position * unit;
                    targetFx->SetVector4(posNames[slot], {l.x, l.y, l.z, 1.f / (std::max)(.001f, lt.radius * unit)});
                    targetFx->SetVector4(colNames[slot], {c.x, c.y, c.z, c.x + c.y + c.z});
                    if (lt.type == 2)
                    {
                        Vector3 sd = lt.direction;
                        if (sd.normalise() < 1e-6f)
                            sd = Vector3(0, -1, 0);
                        float outerCos = std::cos(lt.angle);
                        float innerCos = std::cos(lt.angle * (1.f - lt.penumbra));
                        float invDelta = 1.f / (std::max)(0.001f, innerCos - outerCos);
                        targetFx->SetVector4(dirNames[slot], {sd.x * invDelta, sd.y * invDelta, sd.z * invDelta, outerCos});
                    }
                    else
                    {
                        targetFx->SetVector4(dirNames[slot], {0, 0, 0, -2.f});
                    }
                }
            }
            targetFx->SetVector4("shapesSky", {skyColor.x, skyColor.y, skyColor.z, fogStart});
            targetFx->SetVector4("shapesGround", {groundColor.x, groundColor.y, groundColor.z, fogModeFlag});
        }
    };

    auto applyCustomUniforms = [&](CEffectFile *targetFx, uint32_t blockId) {
        if (blockId == 0)
            return;
        auto it = uniformBlocks.find(blockId);
        if (it == uniformBlocks.end())
            return;
        for (auto &kv : it->second.values)
        {
            const char *uname = kv.first.c_str();
            auto &u = kv.second;
            switch (u.kind)
            {
            case CustomUniform::Float:
                targetFx->SetFloat(uname, u.data[0]);
                break;
            case CustomUniform::Int:
                targetFx->SetInt(uname, u.intVal);
                break;
            case CustomUniform::Vec2:
                targetFx->SetVector2(uname, Vector2(u.data[0], u.data[1]));
                break;
            case CustomUniform::Vec3:
                targetFx->SetVector3(uname, Vector3(u.data[0], u.data[1], u.data[2]));
                break;
            case CustomUniform::Vec4:
                targetFx->SetVector4(uname, Vector4(u.data[0], u.data[1], u.data[2], u.data[3]));
                break;
            case CustomUniform::Mat4:
            {
                Matrix4 m;
                std::memcpy(&m, u.data, sizeof(Matrix4));
                targetFx->SetMatrix(uname, m);
                break;
            }
            case CustomUniform::Texture:
            {
                if (u.texDirty)
                {
                    u.tex = resolveTexture(u.texPath);
                    u.texDirty = false;
                }
                if (u.tex)
                {
                    u.tex->LoadAsset();
                    targetFx->SetTextureByName(uname, u.tex->GetTexture() ? u.tex : whiteTex);
                }
                else if (whiteTex)
                {
                    targetFx->SetTextureByName(uname, whiteTex);
                }
                break;
            }
            }
        }
    };

    CEffectFile *activeFx = nullptr;
    int activePass = -1;
    uint32_t currentCull = RSV_CULL_NONE;
    bool currentZWrite = !transparent;
    bool currentZTest = true;
    uint8_t currentBlend = BLEND_NORMAL;
    bool currentAlphaEnable = transparent;
    bool currentBlocky = false;

    auto applyAlphaBlend = [&](bool enable, uint8_t blend) {
        d->SetRenderState(ERenderState::ALPHABLENDENABLE, enable ? TRUE : FALSE);
        if (!enable)
        {
            d->SetRenderState(ERenderState::SEPARATEALPHABLENDENABLE, FALSE);
            return;
        }
        d->SetRenderState(ERenderState::SEPARATEALPHABLENDENABLE, TRUE);
        d->SetRenderState(ERenderState::BLENDOPALPHA, kBlendOpAdd);
        if (blend == BLEND_ADDITIVE)
        {
            d->SetRenderState(ERenderState::BLENDOP, kBlendOpAdd);
            d->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_SRCALPHA);
            d->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_ONE);
            d->SetRenderState(ERenderState::SRCBLENDALPHA, RSV_BLEND_ZERO);
            d->SetRenderState(ERenderState::DESTBLENDALPHA, RSV_BLEND_ONE);
        }
        else if (blend == BLEND_MULTIPLY)
        {
            d->SetRenderState(ERenderState::BLENDOP, kBlendOpAdd);
            d->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_DESTCOLOR);
            d->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_ZERO);
            d->SetRenderState(ERenderState::SRCBLENDALPHA, RSV_BLEND_ZERO);
            d->SetRenderState(ERenderState::DESTBLENDALPHA, RSV_BLEND_ONE);
        }
        else if (blend == BLEND_SUBTRACTIVE)
        {
            d->SetRenderState(ERenderState::BLENDOP, kBlendOpRevSubtract);
            d->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_SRCALPHA);
            d->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_ONE);
            d->SetRenderState(ERenderState::SRCBLENDALPHA, RSV_BLEND_ZERO);
            d->SetRenderState(ERenderState::DESTBLENDALPHA, RSV_BLEND_ONE);
        }
        else
        {
            d->SetRenderState(ERenderState::BLENDOP, kBlendOpAdd);
            d->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_SRCALPHA);
            d->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_INVSRCALPHA);
            d->SetRenderState(ERenderState::SRCBLENDALPHA, RSV_BLEND_ONE);
            d->SetRenderState(ERenderState::DESTBLENDALPHA, RSV_BLEND_INVSRCALPHA);
        }
    };

    auto ensureEffectAndPass = [&](CEffectFile *wantFx, int wantPass) -> bool {
        if (!wantFx || !wantFx->IsValid())
            wantFx = defaultFx;
        if (activeFx == wantFx && activePass == wantPass)
            return true;
        if (activePass >= 0 && activeFx)
        {
            activeFx->EndPass();
            activePass = -1;
        }
        if (activeFx != wantFx)
        {
            if (activeFx)
            {
                activeFx->end();
                activeFx = nullptr;
            }
            if (!wantFx->begin(false, 0))
                return false;
            activeFx = wantFx;
        }
        if (!activeFx->BeginPass(wantPass))
            return false;
        activePass = wantPass;
        d->SetVertexDeclaration(declaration);
        d->SetRenderState(ERenderState::ZENABLE, currentZTest ? TRUE : FALSE);
        d->SetRenderState(ERenderState::ZWRITEENABLE, currentZWrite ? TRUE : FALSE);
        d->SetRenderState(ERenderState::ZFUNC, RSV_CMP_LESSEQUAL);
        d->SetRenderState(ERenderState::CULLMODE, currentCull);
        applyAlphaBlend(currentAlphaEnable, currentBlend);
        setCommonUniforms(activeFx);
        return true;
    };

    for (auto &range : ranges)
    {
        auto &b = *range.batch;
        auto &g = *range.key.mesh;
        const bool wantWire = (range.key.flags & 64u) != 0;
        unsigned dummyUploads = 0;
        if (range.first == 0 && !upload(d, g, b, primary ? uploads : dummyUploads, wantWire))
        {
            b.reset();
            continue;
        }
        if (!b.buffer)
            continue;

        const bool wantZWrite = shadow ? true : ((range.key.flags & 1u) != 0 && !transparent);
        const bool wantZTest = shadow ? true : ((range.key.flags & 2u) != 0);
        const uint32_t wantCull = b.cullFront ? RSV_CULL_CW : (b.cullBack ? RSV_CULL_CCW : RSV_CULL_NONE);
        const uint8_t wantBlend = range.key.blending;
        const bool wantAlpha = transparent;
        const bool useFog = (range.key.flags & 16u) != 0;

        CEffectFile *wantFx = range.key.customEffect ? range.key.customEffect : defaultFx;
        if (!ensureEffectAndPass(wantFx, range.key.pass))
            continue;

        if (currentCull != wantCull)
        {
            currentCull = wantCull;
            d->SetRenderState(ERenderState::CULLMODE, currentCull);
        }
        if (currentZWrite != wantZWrite)
        {
            currentZWrite = wantZWrite;
            d->SetRenderState(ERenderState::ZWRITEENABLE, currentZWrite ? TRUE : FALSE);
        }
        if (currentZTest != wantZTest)
        {
            currentZTest = wantZTest;
            d->SetRenderState(ERenderState::ZENABLE, currentZTest ? TRUE : FALSE);
        }
        if (currentAlphaEnable != wantAlpha || currentBlend != wantBlend)
        {
            currentAlphaEnable = wantAlpha;
            currentBlend = wantBlend;
            applyAlphaBlend(currentAlphaEnable, currentBlend);
        }

        if (!shadow || range.key.pass == 3)
        {
            const bool wantBlocky = range.key.colorTex && range.key.colorTex->IsSamplerStateBlocky();
            if (wantBlocky || currentBlocky)
            {
                const uint32_t filt = wantBlocky ? D3DTEXF_POINT : D3DTEXF_LINEAR;
                if (auto *em = CGlobals::GetEffectManager())
                {
                    em->SetSamplerState(0, ESamplerStateType::MINFILTER, filt, true);
                    em->SetSamplerState(0, ESamplerStateType::MAGFILTER, filt, true);
                }
                else
                {
                    d->SetSamplerState(0, ESamplerStateType::MINFILTER, filt);
                    d->SetSamplerState(0, ESamplerStateType::MAGFILTER, filt);
                }
                currentBlocky = wantBlocky;
            }
            auto bindTex = [&](int slot, TextureEntity *t) -> float {
                if (t)
                {
                    t->LoadAsset();
                    if (t->GetTexture())
                    {
                        activeFx->setTexture(slot, t);
                        return 1.f;
                    }
                }
                if (whiteTex)
                    activeFx->setTexture(slot, whiteTex);
                return 0.f;
            };
            float hasC = bindTex(0, range.key.colorTex);
            float hasN = shadow ? 0.f : bindTex(1, range.key.normalTex);
            float hasO = shadow ? 0.f : bindTex(2, range.key.ormTex);
            float hasE = shadow ? 0.f : bindTex(3, range.key.emissiveTex);
            activeFx->SetVector4("shapesTexFlags", {hasC, hasN, hasO, hasE});
            if (!shadow)
                activeFx->SetVector4("shapesGround", {groundColor.x, groundColor.y, groundColor.z, useFog ? fogModeFlag : 0.f});
        }
        if (range.key.customUniformBlock != 0)
            applyCustomUniforms(activeFx, range.key.customUniformBlock);
        if (activeClipPlanes > 0)
        {
            const bool wantClip = (range.key.flags & 128u) != 0;
            if (currentClipEnabled != wantClip)
                setClipUniforms(activeFx, wantClip);
        }
        activeFx->CommitChanges();

        d->SetStreamSource(0, g.vb, 0, sizeof(Vertex));
        d->SetIndices((wantWire && g.wireIb) ? g.wireIb : g.ib);
        d->SetStreamSource(1, b.buffer, range.first * sizeof(Instance), sizeof(Instance));
        d->SetStreamSourceFreq(1, 0x80000001u);
        d->SetStreamSourceFreq(0, 0x40000000u | range.count);

        EPrimitiveType primType = EPrimitiveType::TRIANGLELIST;
        unsigned primCount = unsigned(g.indices.size() / 3);
        if (wantWire && g.wireIb)
        {
            primType = EPrimitiveType::LINELIST;
            primCount = g.wireIndexCount / 2;
        }
        else if (g.topology == TOPOLOGY_LINES)
        {
            primType = EPrimitiveType::LINELIST;
            primCount = unsigned(g.indices.size() / 2);
        }
        else if (g.topology == TOPOLOGY_LINE_STRIP)
        {
            primType = EPrimitiveType::LINESTRIP;
            primCount = g.indices.size() > 1 ? unsigned(g.indices.size() - 1) : 0;
        }
        if (primCount > 0 && d->DrawIndexedInstanced(primType, 0, 0, primCount, range.count))
        {
            if (primary)
            {
                ++draws;
                if (primType == EPrimitiveType::TRIANGLELIST)
                    (shadow ? shadowTriangles : triangles) += uint64_t(primCount) * range.count;
                if (!shadow)
                    instances += range.count;
            }
        }
    }
    if (currentBlocky)
    {
        if (auto *em = CGlobals::GetEffectManager())
        {
            em->SetSamplerState(0, ESamplerStateType::MINFILTER, D3DTEXF_LINEAR, true);
            em->SetSamplerState(0, ESamplerStateType::MAGFILTER, D3DTEXF_LINEAR, true);
        }
        else
        {
            d->SetSamplerState(0, ESamplerStateType::MINFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(0, ESamplerStateType::MAGFILTER, D3DTEXF_LINEAR);
        }
    }
    if (activePass >= 0 && activeFx)
        activeFx->EndPass();
    if (activeFx)
        activeFx->end();
}
} // namespace Scene3D
} // namespace ParaEngine
#endif
