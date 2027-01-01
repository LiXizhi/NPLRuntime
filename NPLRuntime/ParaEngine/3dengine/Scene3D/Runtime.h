#pragma once
#include "Scene3D.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include <array>
#include <chrono>
#include <map>
#include <vector>
#include <memory>

namespace ParaEngine
{
namespace Scene3D
{
struct Vertex
{
    Vector3 p, n;
};
struct Instance
{
    Vector4 x, y, z, tint, surface, finish;
};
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
struct Geometry
{
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    Bounds bounds;
    IRHIBuffer *vb = nullptr, *ib = nullptr;
    bool changed = true, closed = false;
    // Only the built-in smooth ellipsoid builder supplies these parameters.
    Vector3 axes = Vector3::ZERO;
    unsigned segments = 0, rings = 0;
    void invalidate();
    ~Geometry()
    {
        invalidate();
    }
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
struct Track
{
    int channel;
    std::vector<float> keys;
    float start;
};
struct Motion
{
    std::vector<Track> tracks;
    double time = 0;
    float duration = 1, speed = 1, fade = 0, age = 0;
    bool loop = false;
};
struct Node
{
    int parent = -1;
    unsigned geometry = 0;
    Geometry *source = nullptr; // stable scene-owned shape, also used by picking
    unsigned char detail[2] = {}; // last reduced level + 1, color and shadow
    // tx, ty, tz, rx, ry, rz, sx, sy, sz
    std::array<float, 9> pose = {0, 0, 0, 0, 0, 0, 1, 1, 1};
    Vector3 pivot = Vector3::ZERO;
    Vector4 color, surface, finish{0, 0, 0, 0};
    unsigned materialSlot = 0;
    Matrix4 local = Matrix4::IDENTITY, world = Matrix4::IDENTITY;
    Bounds bounds, localBounds;
    bool dirty = true, moved = false, enabled = true, visible = true;
    bool casts = true, pickable = true, positiveWinding = true;
    float radius = 0, emission = 0, interval = 0;
    double sampleAt = 0;
    std::unique_ptr<Motion> motion;
    std::unique_ptr<Skin> skin;
};
struct Scene
{
    struct PointLight
    {
        Vector3 position = Vector3::ZERO, color = Vector3::ZERO;
        float radius = 1;
    };
    static constexpr unsigned MaxPointLights = 4096;
    std::vector<PointLight> lamps{4}, pendingLamps;
    // Four model finish codes times one 8-bit color alpha channel.
    static constexpr unsigned MaxLayeredMaterials = 1024;
    // Base color and scene lighting vary independently of a layered finish.
    using Finish = std::array<float, 6>;
    std::vector<Finish> finishes;
    bool finishesDirty = true;
    unsigned materialOffset = 0;
    void prepareFinishes();
    Vector3 origin;
    Vector3 skyColor{.57f, .64f, .82f}, groundColor{.33f, .23f, .22f};
    float unit = 1;
    std::vector<Node> nodes{1};
    std::map<unsigned, Geometry> shapes;
    // A single unit sphere at each resolution serves every ellipsoid, with
    // the axes folded into the per-instance transform.
    std::map<unsigned, Geometry> sphereLevels;
    bool geometryLOD = true;
    unsigned reduced = 0, shadowReduced = 0;
    uint64_t triangles = 0, shadowTriangles = 0;
    // Shapes have stable addresses for the lifetime of the scene.
    std::vector<unsigned> order;
    bool reorder = true, paused = false, hasAlpha = false;
    double clock = 0;
    std::vector<double> frameTimes;
    std::chrono::steady_clock::time_point previousFrame;
    unsigned capture = 0;
    unsigned draws = 0, instances = 0, uploads = 0, sampled = 0, deformed = 0;
    void update(double dt);
    void bind(unsigned id);
    int ray(Vector3 start, Vector3 dir, float &distance, Vector3 &normal);
    void invalidate();
    void draw(bool shadow, bool transparent);
    struct Batch
    {
        std::vector<Instance> rows;
        // Pass-specific shared batch with the source's exact segment/ring counts.
        // Both entries live in batches and are invalidated together.
        Batch *unitSphere = nullptr;
        IRHIBuffer *buffer = nullptr;
        unsigned capacity = 0;
        bool cullBack = false;
        std::vector<Instance> previous;
        void reset();
        ~Batch()
        {
            reset();
        }
    };
    std::map<std::pair<Geometry *, int>, Batch> batches;
    std::vector<Batch *> byGeometry;
};
using Registry = std::map<unsigned, Scene>;
Registry &Scenes();
} // namespace Scene3D
} // namespace ParaEngine
