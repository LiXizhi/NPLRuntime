#pragma once
#include "Scene3D.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include "math/ParaDVector3.h"
#include "math/ParaQuaternion.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ParaEngine
{
class TextureEntity;
class CEffectFile;
namespace Scene3D
{
struct CustomUniform
{
    enum Kind : uint8_t
    {
        Float = 0,
        Vec2 = 1,
        Vec3 = 2,
        Vec4 = 3,
        Mat4 = 4,
        Int = 5,
        Texture = 6
    };
    Kind kind = Float;
    float data[16] = {};
    int intVal = 0;
    std::string texPath;
    TextureEntity *tex = nullptr;
    bool texDirty = false;
};

struct CustomUniformBlock
{
    std::unordered_map<std::string, CustomUniform> values;
};

bool CompileCustomShader(const std::string &key, const std::string &source, std::string &outError);
CEffectFile *GetCustomShader(const std::string &key);
void InvalidateCustomShaders();
std::string GetBaseShaderSource();
struct Vertex
{
    Vector3 p, n;
    Vector2 uv;
    uint8_t color[4] = {255, 255, 255, 255};
};
struct Instance
{
    Vector4 x, y, z, tint, surface, finish, uvTransform, extra;
};
static_assert(sizeof(Vertex) == 36, "Scene3D vertex layout");
static_assert(sizeof(Instance) == 128, "Scene3D instance layout");

struct Bounds
{
    Vector3 lo, hi;
    Bounds()
    {
        reset();
    }
    void reset();
    void add(Vector3 p);
    void merge(const Bounds &b);
    bool hit(Vector3 p, Vector3 d, float distance) const;
};

enum Topology : uint8_t
{
    TOPOLOGY_TRIANGLES = 0,
    TOPOLOGY_LINES = 1,
    TOPOLOGY_LINE_STRIP = 2
};

struct Geometry
{
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    Bounds bounds;
    IRHIBuffer *vb = nullptr, *ib = nullptr, *wireIb = nullptr;
    unsigned wireIndexCount = 0;
    bool changed = true, closed = false, dynamic = false, hasVertexColor = false;
    uint8_t topology = TOPOLOGY_TRIANGLES;
    // Only the built-in smooth ellipsoid builder supplies these parameters.
    Vector3 axes = Vector3::ZERO;
    unsigned segments = 0, rings = 0;
    void invalidate();
    ~Geometry()
    {
        invalidate();
    }
};

struct Morph
{
    std::vector<std::vector<Vector3>> targetsPos;
    std::vector<std::vector<Vector3>> targetsNorm;
    std::vector<float> weights;
    Geometry mesh;
    bool dirty = true;
};

struct Weight
{
    unsigned bone;
    float value;
};
struct Skin
{
    std::vector<std::vector<Weight>> weights;
    std::map<unsigned, Matrix4> inverseBind;
    Geometry mesh;
};

enum InterpMode : uint8_t
{
    INTERP_LINEAR = 0,
    INTERP_STEP = 1,
    INTERP_SMOOTH = 2,
    INTERP_EASE_IN_OUT = 3
};

enum LoopMode : uint8_t
{
    LOOP_ONCE = 0,
    LOOP_REPEAT = 1,
    LOOP_PINGPONG = 2
};

struct Track
{
    // 0..8: tx,ty,tz,rx,ry,rz,sx,sy,sz
    // 9..12: qx,qy,qz,qw (slerped as unit quaternion when channel == 9 and keys hold 4 floats/key)
    // 13..18: r,g,b,opacity,emissiveIntensity,visible
    // 19..26: morph0..morph7 weights
    int channel = 0;
    uint8_t interp = INTERP_LINEAR;
    std::vector<float> times; // optional normalized [0..1] key times
    std::vector<float> keys;
    float start = 0;
    Quaternion startQuat = Quaternion::IDENTITY;
};

struct Motion
{
    int layer = 0;
    uint32_t token = 0;
    std::vector<Track> tracks;
    double time = 0;
    float duration = 1, speed = 1, fade = 0, age = 0;
    uint8_t loopMode = LOOP_ONCE;
    bool additive = false;
    bool clamp = true;
    int loopCount = 0;
};

struct AnimEvent
{
    unsigned nodeId = 0;
    uint32_t token = 0;
    uint8_t kind = 0; // 1 = complete, 2 = loop
};

struct InstancedData
{
    std::vector<Instance> rows;
    Bounds localBounds;
    bool boundsDirty = true;
    std::vector<Matrix4> localMatrices;
    std::vector<Matrix4> invMatrices;
    std::vector<Vector3> worldCenters;
    std::vector<float> worldRadii;
    bool pickDirty = true;
};

enum SideMode : uint8_t
{
    SIDE_AUTO = 0,
    SIDE_FRONT = 1,
    SIDE_BACK = 2,
    SIDE_DOUBLE = 3
};

enum BlendMode : uint8_t
{
    BLEND_NORMAL = 0,
    BLEND_ADDITIVE = 1,
    BLEND_MULTIPLY = 2,
    BLEND_SUBTRACTIVE = 3
};

enum ShaderMode : uint8_t
{
    SHADER_DEFAULT = 0,
    SHADER_UNLIT = 1,
    SHADER_NORMAL = 2,
    SHADER_TOON = 3,
    SHADER_MATCAP = 4,
    SHADER_DEPTH = 5,
    SHADER_SKY = 6,
    SHADER_WATER = 7
};

struct BatchKey
{
    Geometry *mesh = nullptr;
    int pass = 0;
    TextureEntity *colorTex = nullptr;
    TextureEntity *normalTex = nullptr;
    TextureEntity *ormTex = nullptr;
    TextureEntity *emissiveTex = nullptr;
    uint8_t side = SIDE_AUTO;
    uint8_t blending = BLEND_NORMAL;
    uint8_t flags = 0; // bit0: depthWrite, bit1: depthTest, bit2: alphaTest, bit3: unlit, bit4: fog, bit5: line, bit6: wireframe, bit7: clipping
    int16_t renderOrder = 0;
    CEffectFile *customEffect = nullptr;
    uint32_t customUniformBlock = 0;

    bool operator<(const BatchKey &o) const
    {
        if (renderOrder != o.renderOrder) return renderOrder < o.renderOrder;
        if (customEffect != o.customEffect) return customEffect < o.customEffect;
        if (pass != o.pass) return pass < o.pass;
        if (mesh != o.mesh) return mesh < o.mesh;
        if (customUniformBlock != o.customUniformBlock) return customUniformBlock < o.customUniformBlock;
        if (blending != o.blending) return blending < o.blending;
        if (side != o.side) return side < o.side;
        if (flags != o.flags) return flags < o.flags;
        if (colorTex != o.colorTex) return colorTex < o.colorTex;
        if (normalTex != o.normalTex) return normalTex < o.normalTex;
        if (ormTex != o.ormTex) return ormTex < o.ormTex;
        return emissiveTex < o.emissiveTex;
    }
};

struct Node
{
    int parent = -1;
    unsigned geometry = 0;
    Geometry *source = nullptr; // stable scene-owned shape, also used by picking
    unsigned char detail[2] = {}; // last reduced level + 1, color and shadow
    // tx, ty, tz, rx, ry, rz, sx, sy, sz
    std::array<float, 9> pose = {0, 0, 0, 0, 0, 0, 1, 1, 1};
    Quaternion quat = Quaternion::IDENTITY;
    bool useQuaternion = false;
    Vector3 pivot = Vector3::ZERO;
    Vector4 color{1, 1, 1, 1}, surface{.72f, 0, 1, 0}, finish{0, 0, 0, 0};
    Vector4 uvTransform{1, 1, 0, 0};
    Vector4 extra{1.5f, 0, 0, 0}; // ior, alphaTest, packedExtra, packedSheenRGB
    Vector3 emissiveBase{0, 0, 0};
    float emissiveIntensity = 1.f;
    unsigned materialSlot = 0;
    Matrix4 local = Matrix4::IDENTITY, world = Matrix4::IDENTITY;
    Bounds bounds, localBounds;
    bool dirty = true, moved = false, enabled = true, visible = true;
    bool casts = true, pickable = true, positiveWinding = true;
    bool depthWrite = true, depthTest = true, unlit = false, useFog = true, useBlockLight = true, wireframe = false, clipping = true;
    uint8_t side = SIDE_AUTO, blending = BLEND_NORMAL, billboard = 0, shaderMode = SHADER_DEFAULT;
    int16_t renderOrder = 0;
    uint32_t layerMask = 1u;
    float radius = 0, emission = 0, interval = 0;
    double sampleAt = 0;
    std::string colorMapPath, normalMapPath, ormMapPath, emissiveMapPath;
    TextureEntity *colorTex = nullptr, *normalTex = nullptr, *ormTex = nullptr, *emissiveTex = nullptr;
    bool texturesDirty = false;
    std::string customShaderKey;
    CEffectFile *customEffect = nullptr;
    bool customShaderDirty = false;
    uint32_t customUniformBlock = 0;
    std::vector<Motion> motions;
    std::unique_ptr<Skin> skin;
    std::unique_ptr<Morph> morph;
    std::unique_ptr<InstancedData> instanced;

    bool hasTextures() const
    {
        return !colorMapPath.empty() || !normalMapPath.empty() || !ormMapPath.empty() || !emissiveMapPath.empty();
    }
    bool usesExtendedPBR() const
    {
        return hasTextures() || unlit || shaderMode != SHADER_DEFAULT || wireframe ||
               !customShaderKey.empty() || customUniformBlock != 0 ||
               std::abs(extra.x - 1.5f) > 1e-4f || extra.y > 0.f ||
               extra.z > 0.5f || extra.w > 0.5f;
    }
    bool isTransmission() const
    {
        return extra.z > 0.f && ((unsigned(extra.z + 0.5f) >> 10) & 31u) > 0u;
    }
    bool isOpaqueBackground(bool isLine) const
    {
        if (color.w < 1.f || blending != BLEND_NORMAL || isTransmission() || isLine)
            return false;
        if (depthWrite || !depthTest || billboard != 0)
            return false;
        return shaderMode == SHADER_SKY || side == SIDE_BACK || renderOrder < 0;
    }
    bool isForwardTransparent(bool isLine) const
    {
        return (color.w < 1.f) || blending != BLEND_NORMAL || isTransmission() || isLine ||
               (!depthWrite && !isOpaqueBackground(isLine));
    }
    bool isSpecialState() const
    {
        return hasTextures() || side != SIDE_AUTO || blending != BLEND_NORMAL || !depthWrite || !depthTest ||
               unlit || shaderMode != SHADER_DEFAULT || wireframe || !useFog || !clipping || renderOrder != 0 ||
               !customShaderKey.empty() || customUniformBlock != 0 ||
               extra.y > 0.f || billboard != 0 || morph != nullptr ||
               (source && (source->topology != TOPOLOGY_TRIANGLES || source->hasVertexColor));
    }
    void resetDisposed()
    {
        parent = -2;
        geometry = 0;
        source = nullptr;
        detail[0] = detail[1] = 0;
        pose = {0, 0, 0, 0, 0, 0, 1, 1, 1};
        quat = Quaternion::IDENTITY;
        useQuaternion = false;
        pivot = Vector3::ZERO;
        color = {1, 1, 1, 1};
        surface = {.72f, 0, 1, 0};
        finish = {0, 0, 0, 0};
        uvTransform = {1, 1, 0, 0};
        extra = {1.5f, 0, 0, 0};
        emissiveBase = Vector3::ZERO;
        emissiveIntensity = 1.f;
        materialSlot = 0;
        dirty = true;
        moved = false;
        enabled = false;
        visible = false;
        casts = true;
        pickable = true;
        depthWrite = true;
        depthTest = true;
        unlit = false;
        useFog = true;
        useBlockLight = true;
        wireframe = false;
        clipping = true;
        side = SIDE_AUTO;
        blending = BLEND_NORMAL;
        billboard = 0;
        shaderMode = SHADER_DEFAULT;
        renderOrder = 0;
        layerMask = 1u;
        radius = 0;
        emission = 0;
        interval = 0;
        sampleAt = 0;
        colorMapPath.clear();
        normalMapPath.clear();
        ormMapPath.clear();
        emissiveMapPath.clear();
        colorTex = normalTex = ormTex = emissiveTex = nullptr;
        texturesDirty = false;
        customShaderKey.clear();
        customEffect = nullptr;
        customShaderDirty = false;
        customUniformBlock = 0;
        motions.clear();
        skin.reset();
        morph.reset();
        instanced.reset();
    }
};

struct RayHit
{
    int id = 0;
    float distance = 0;
    Vector3 point = Vector3::ZERO;
    Vector3 normal = Vector3::UNIT_Y;
    int instanceId = 0;
    Vector2 uv = Vector2::ZERO;
    int faceIndex = 0;
};

struct Scene
{
    static constexpr unsigned MaxPointLights = 4096;
    struct PointLight
    {
        Vector3 position = Vector3::ZERO, color = Vector3::ZERO;
        float radius = 1;
    };
    std::vector<PointLight> lamps{4}, pendingLamps;
    // Four model finish codes times one 8-bit color alpha channel (slot 1023 reserved for pre-lit DeferredPS).
    static constexpr unsigned MaxLayeredMaterials = 1023;
    // Base color and scene lighting vary independently of a layered finish.
    using Finish = std::array<float, 6>;
    std::vector<Finish> finishes;
    bool finishesDirty = true;
    unsigned materialOffset = 0;
    void prepareFinishes();

    static constexpr unsigned MAX_LIGHTS = 8;
    struct Light
    {
        uint8_t type = 0; // 0 = off, 1 = point, 2 = spot, 3 = directional, 4 = rectArea (angle=width, penumbra=height)
        unsigned nodeId = 0; // > 0 attaches to node world transform
        Vector3 position = Vector3::ZERO;
        Vector3 direction{0, -1, 0};
        Vector3 localDirection{0, 0, -1};
        Vector3 color = Vector3::ZERO;
        float radius = 1.f;
        float angle = 0.785398f; // radians half-cone (spot) or width (rectArea)
        float penumbra = 0.25f;  // 0..1 (spot) or height (rectArea)
    };
    std::array<Light, MAX_LIGHTS> lights;
    static constexpr unsigned MAX_CLIP_PLANES = 4;
    std::array<Vector4, MAX_CLIP_PLANES> clipPlanes = {
        Vector4(0, 0, 0, 1), Vector4(0, 0, 0, 1), Vector4(0, 0, 0, 1), Vector4(0, 0, 0, 1)};
    uint8_t activeClipPlanes = 0;
    bool clipIntersection = false;
    DVector3 origin{0.0, 0.0, 0.0};
    std::string followObject;
    Vector3 followOffset = Vector3::ZERO;
    Vector3 skyColor{.57f, .64f, .82f}, groundColor{.33f, .23f, .22f};
    bool fogOverride = false;
    Vector3 fogColorOverride{.72f, .80f, .88f};
    float fogStartOverride = 8.f, fogEndOverride = 40.f;
    float unit = 1;
    std::vector<Node> nodes{1};
    std::map<unsigned, Geometry> shapes;
    // A single unit sphere at each resolution serves every untextured ellipsoid.
    std::map<unsigned, Geometry> sphereLevels;
    bool geometryLOD = true;
    unsigned reduced = 0, shadowReduced = 0;
    uint64_t triangles = 0, shadowTriangles = 0;
    std::vector<unsigned> order;
    bool reorder = true, paused = false, hasAlpha = false, hasBackground = false;
    double clock = 0;
    std::vector<double> frameTimes;
    std::chrono::steady_clock::time_point previousFrame;
    unsigned capture = 0;
    unsigned draws = 0, instances = 0, uploads = 0, sampled = 0, deformed = 0;
    std::vector<AnimEvent> events;

    void update(double dt, bool primary = true);
    void bind(unsigned id);
    void disposeGeometry(unsigned id);
    int ray(Vector3 start, Vector3 dir, float &distance, Vector3 &normal,
            uint32_t layerMask = 0xffffffffu, unsigned subtreeRoot = 0, int *outInstanceId = nullptr,
            Vector2 *outUV = nullptr, int *outFaceIndex = nullptr);
    std::vector<RayHit> rayAll(Vector3 start, Vector3 dir, float maxDistance,
                               uint32_t layerMask = 0xffffffffu, unsigned subtreeRoot = 0);
    void invalidate();
    void draw(bool shadow, bool transparent, bool primary = true, bool background = false);

    struct Batch
    {
        std::vector<Instance> rows;
        Batch *unitSphere = nullptr;
        IRHIBuffer *buffer = nullptr;
        unsigned capacity = 0;
        bool cullBack = false;
        bool cullFront = false;
        std::vector<Instance> previous;
        void reset();
        ~Batch()
        {
            reset();
        }
    };
    std::map<BatchKey, Batch> batches;
    std::vector<Batch *> byGeometry;
    std::unordered_map<uint32_t, CustomUniformBlock> uniformBlocks;
};

using Registry = std::map<unsigned, Scene>;
Registry &Scenes();
} // namespace Scene3D
} // namespace ParaEngine
