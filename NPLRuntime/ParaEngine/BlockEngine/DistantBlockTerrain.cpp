// World-aligned surface LOD for the interactive super render distance.
#include "ParaEngine.h"
#include "DistantTerrainData.h"
#include "DistantImpostorRenderer.h"
#include "ParaWorldAsset.h"
#include "TextureEntity.h"
#include "SunLight.h"
#include <chrono>
#include "BlockWorldClient.h"
#include "BlockRegion.h"
#include "EffectManager.h"
#include "SceneObject.h"
#include "MultiFrameBlockWorldRenderer.h"

using namespace ParaEngine;

#ifdef EMSCRIPTEN_SINGLE_THREAD
namespace ParaEngine
{
// View-independent geometry with bounded residency. Reproject and cull 128-block groups for
// the active camera; a turn or a render-origin shift does not require a vertex upload.
class ForwardTerrainSnapshot
{
    static constexpr unsigned MaxVertices = 4 * 1024 * 1024 / sizeof(LINEVERTEX);
    struct Group
    {
        unsigned first, count;
        int cell;
        Vector3 low, high;
    };
    struct RegionStamp
    {
        int x, z;
        uint64_t source;
        std::array<uint64_t, 64> revisions;
    };
    std::vector<Group> groups;
    std::vector<LINEVERTEX> vertices;
    std::vector<RegionStamp> regions;
    IRHIBuffer *vb = nullptr;
    unsigned uploadOffset = 0;
    Vector3 eye;
    uint64_t generation = 0;
    float offset = 0, scale = 0;
    int distance = -1, cell = -1;
    bool reduced = false;

  public:
    // Start a replacement at the original twelve-block movement threshold.
    // The additional coverage keeps its predecessor drawable during traversal and transfer.
    static constexpr int RefreshBlocks = 12;
    static constexpr int ReuseBlocks = RefreshBlocks + 12;
    static constexpr unsigned IndexVertices = 16384;
    static constexpr unsigned UploadSlice = 32 * 1024;
    struct Node { int x, z, size; };
    std::vector<Node> nodes;
    const Vector3 &BuildEye() const { return eye; }
    Vector3 origin;
    int uploaded = 0, gpuBytes = 0;
    bool overflow = false, ready = false, hasOverlap = false;
    ~ForwardTerrainSnapshot()
    {
        ReleaseRHIResource(vb);
    }
    static uint64_t Source(BlockRegion *region)
    {
        return region ? (region->DistantSource() << 1) | uint64_t(region->IsLocked()) : 0;
    }
    bool Covers(CBaseCamera &camera, int blocks) const
    {
        return (eye - camera.GetEyePosition()).squaredLength() <= blocks * blocks * scale * scale;
    }
    bool Matches(BlockWorldClient &world, int radius, bool lowDetail) const
    {
        if (distance != radius || reduced != lowDetail || scale != world.GetCoordinates().BlockSize() ||
            offset != world.GetVerticalOffset() || generation != world.GetDistantTerrainCache().ForwardGeneration())
            return false;
        for (const auto &stamp : regions)
        {
            auto *region = world.GetRegion(stamp.x, stamp.z);
            if (stamp.source != Source(region) ||
                (region && !region->IsLocked() && stamp.revisions != region->DistantRevisions()))
                return false;
        }
        return true;
    }
    void Begin(BlockWorldClient &world, CBaseCamera &camera, int radius, bool lowDetail)
    {
        ready = overflow = hasOverlap = false;
        uploaded = 0;
        uploadOffset = 0;
        nodes.assign(1, {0, 0, 64 * 512});
        regions.clear();
        groups.clear();
        vertices.clear();
        distance = radius;
        reduced = lowDetail;
        offset = world.GetVerticalOffset();
        scale = world.GetCoordinates().BlockSize();
        origin = CGlobals::GetScene()->GetRenderOrigin();
        eye = camera.GetEyePosition();
        generation = world.GetDistantTerrainCache().ForwardGeneration();
        world.GetDistantTerrainCache().Trim(int(eye.x / scale) >> 9, int(eye.z / scale) >> 9, radius);
        // Include neighboring samples used for sides at a LOD boundary.
        const int span = radius / 512 + 3;
        const int rx = int(eye.x / scale) >> 9, rz = int(eye.z / scale) >> 9;
        for (int z = (std::max)(0, rz - span); z <= (std::min)(63, rz + span); ++z)
            for (int x = (std::max)(0, rx - span); x <= (std::min)(63, rx + span); ++x)
            {
                auto *r = world.GetRegion(x, z);
                regions.push_back(
                    {x, z, Source(r), r && !r->IsLocked() ? r->DistantRevisions() : std::array<uint64_t, 64>{}});
            }
    }
    void BeginCell(int x, int z)
    {
        cell = (x >> 7) + (z >> 7) * 256;
    }
    void Add(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Vector3 &d, DWORD color)
    {
        if (vertices.size() + 4 > MaxVertices)
        {
            overflow = true;
            return;
        }
        if (groups.empty() || groups.back().cell != cell)
            groups.push_back({unsigned(vertices.size()), 0, cell, a, a});
        auto &g = groups.back();
        for (const auto &p : {a, b, c, d})
        {
            vertices.push_back({p, color});
            g.low.x = (std::min)(g.low.x, p.x);
            g.low.y = (std::min)(g.low.y, p.y);
            g.low.z = (std::min)(g.low.z, p.z);
            g.high.x = (std::max)(g.high.x, p.x);
            g.high.y = (std::max)(g.high.y, p.y);
            g.high.z = (std::max)(g.high.z, p.z);
        }
        g.count += 4;
    }
    void DiscardGeometry()
    {
        ReleaseRHIResource(vb);
        gpuBytes = 0;
        ready = hasOverlap = false;
        std::vector<LINEVERTEX>().swap(vertices);
        std::vector<Group>().swap(groups);
        nodes.clear();
    }
    void Upload(IRenderDevice &device, bool incremental)
    {
        const unsigned bytes = unsigned(vertices.size() * sizeof(LINEVERTEX));
        if (overflow) return;
        if (bytes && (!vb || vb->GetSize() < bytes))
        {
            ReleaseRHIResource(vb);
            const unsigned capacity = (bytes + UploadSlice - 1) / UploadSlice * UploadSlice;
            vb = device.CreateBuffer(capacity, false, ERHIBufferUsage::Static, nullptr);
            gpuBytes = vb ? capacity : 0;
        }
        if (uploadOffset < bytes)
        {
            const unsigned remaining = bytes - uploadOffset;
            const unsigned count = incremental ? (std::min)(remaining, UploadSlice) : remaining;
            if (!vb || !vb->UpdateData(uploadOffset, count, vertices.data() + uploadOffset / sizeof(LINEVERTEX)))
            {
                overflow = true; // Use the streaming path if the device cannot retain this mesh.
                return;
            }
            uploaded += count;
            uploadOffset += count;
        }
        ready = uploadOffset == bytes;
        if (ready) vertices.clear();
    }
    int Draw(IRenderDevice &device, IRHIBuffer *ib, CBaseCamera &camera, const Vector3 &renderOrigin, bool overlap, int nearBlocks)
    {
        if (!overlap)
            hasOverlap = false;
        if (!vb || groups.empty())
            return 0;
        const Vector3 shift = origin - renderOrigin, localEye = camera.GetEyePosition() - origin;
        const auto &frustum = *camera.GetFrustum();
        const Vector3 ahead = camera.GetWorldAhead();
        int draws = 0;
        unsigned first = 0, count = 0;
        device.SetIndices(ib);
        auto flush = [&]() {
            while (count)
            {
                unsigned n = (std::min)(count, IndexVertices);
                device.SetStreamSource(0, vb, first * sizeof(LINEVERTEX), sizeof(LINEVERTEX));
                if (device.DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, 0, n, 0, n / 2))
                    ++draws;
                first += n;
                count -= n;
            }
        };
        for (const auto &g : groups)
        {
            bool visible = true;
            for (int i = 0; i < 5 && visible; ++i)
            {
                const int m = frustum.nVertexLUT[i];
                Vector3 corner((m & 1) ? g.low.x : g.high.x, (m & 2) ? g.low.y : g.high.y,
                               (m & 4) ? g.low.z : g.high.z);
                visible = frustum.planeFrustum[i].PlaneDotCoord(corner + shift) >= 0;
            }
            if (visible)
            {
                const auto extent = (g.high - g.low) * .5f;
                const auto z = (g.low + extent - localEye).dotProduct(ahead);
                const auto dz =
                    std::abs(ahead.x) * extent.x + std::abs(ahead.y) * extent.y + std::abs(ahead.z) * extent.z;
                const bool inBand = z + dz >= (nearBlocks - 24) * scale && z - dz <= nearBlocks * scale;
                hasOverlap |= inBand;
                visible = !overlap || inBand;
            }
            if (!visible)
            {
                flush();
                continue;
            }
            if (!count)
                first = g.first;
            count += g.count;
        }
        flush();
        device.SetStreamSource(0, nullptr, 0, 0);
        device.SetIndices(nullptr);
        return draws;
    }
};

class ForwardTerrainMesh
{
  public:
    std::unique_ptr<ForwardTerrainSnapshot> active{new ForwardTerrainSnapshot};
    std::unique_ptr<ForwardTerrainSnapshot> next{new ForwardTerrainSnapshot};
    bool building = false;
    int uploaded = 0;
    IRHIBuffer *indices = nullptr;

    ~ForwardTerrainMesh() { ReleaseRHIResource(indices); }
    bool EnsureIndices(IRenderDevice &device)
    {
        if (indices) return true;
        std::vector<uint16_t> data;
        data.reserve(ForwardTerrainSnapshot::IndexVertices / 4 * 6);
        for (unsigned i = 0; i < ForwardTerrainSnapshot::IndexVertices; i += 4)
        {
            const uint16_t quad[] = {uint16_t(i), uint16_t(i+1), uint16_t(i+2), uint16_t(i), uint16_t(i+2), uint16_t(i+3)};
            data.insert(data.end(), quad, quad + 6);
        }
        const unsigned bytes = unsigned(data.size() * sizeof(uint16_t));
        indices = device.CreateBuffer(bytes, true, ERHIBufferUsage::Static, data.data());
        if (indices) uploaded += bytes;
        return indices != nullptr;
    }
    unsigned ResidentBytes() const
    {
        return active->gpuBytes + next->gpuBytes + (indices ? indices->GetSize() : 0);
    }
};
} // namespace ParaEngine
#endif

namespace
{
	// Region indices are six bits, each region is 512 blocks wide.
	constexpr int WorldWidth = 64 * 512;
	constexpr int MinCell = DistantTerrainCache::MinCell;
	constexpr int CellsPerViewRadius = 24;
	constexpr int BatchQuads = 256;
	constexpr int Empty = BlockConfig::MinBlockY - 1;

#ifdef EMSCRIPTEN_SINGLE_THREAD
	class TerrainPass
	{
	public:
		TerrainPass(BlockWorldClient& world, CBaseCamera& camera, int distance, bool hasRetainedHeights, bool shaderShading, std::vector<LINEVERTEX>* overlap, ForwardTerrainSnapshot* snapshot = nullptr)
			: retained(snapshot), world(world), camera(camera), radius(distance), hasRetainedHeights(hasRetainedHeights), origin(snapshot ? snapshot->origin : CGlobals::GetScene()->GetRenderOrigin()),
			eye(snapshot ? snapshot->BuildEye() : camera.GetEyePosition()), ahead(camera.GetWorldAhead()), perspective(camera.IsPerspectiveView()),
			fog(CGlobals::GetScene()->GetFogColor()), fogEnabled(CGlobals::GetScene()->IsFogEnabled()), shaderShading(shaderShading), overlap(overlap),
			light(0.25f + 0.75f * Math::Clamp(world.GetSunIntensity(), 0.f, 1.f))
		{
			eye.y -= world.GetVerticalOffset();
			eye *= float(world.GetCoordinates().inverse);
			// Overlap one chunk at the handoff. The detailed terrain already owns the depth buffer.
			nearRadius = shaderShading ? 0 : (std::max)(0, world.GetRenderDist() - 16);
			if (shaderShading) { light = 1; fogEnabled = false; }
			if (!snapshot) world.GetDistantTerrainCache().Trim(static_cast<int>(eye.x) >> 9, static_cast<int>(eye.z) >> 9, distance);
		}

		bool reducedDetail = false;
        ForwardTerrainSnapshot* retained;
        void BuildSlice(bool incremental)
        {
            using Clock = std::chrono::steady_clock;
            const auto deadline = Clock::now() + std::chrono::microseconds(320);
            unsigned visited = 0;
            while (!retained->nodes.empty() && !retained->overflow)
            {
                const auto node = retained->nodes.back();
                retained->nodes.pop_back();
                Visit(node.x, node.z, node.size);
                if (incremental && (++visited % 8 == 0) && (visited >= 384 || Clock::now() >= deadline))
                    break;
            }
        }
		void Draw()
		{
			Visit(0, 0, WorldWidth);
			Flush();
			if (!retained) world.GetDistantTerrainCache().RecordForwardDraws(draws, uploaded);
		}

	private:
		float DistanceXZ(int x, int z, int size) const
		{
			return (std::max)(std::abs(eye.x - (x + size * 0.5f)),
				std::abs(eye.z - (z + size * 0.5f))) - size * 0.5f;
		}

		bool Split(int x, int z, int size) const
		{
			if (size <= MinCell) return false;
            const float distance = DistanceXZ(x,z,size);
            // Preserve the nearby handoff and landmarks. Halve far-field tessellation density on the low-memory path.
            const int cells = shaderShading && distance > 224.f ? CellsPerViewRadius/2 : CellsPerViewRadius;
            return distance < size*(reducedDetail && distance>224.f ? cells/2 : cells);
		}

		bool Visible(int x, int z, int size) const
		{
			const auto& frustum = *camera.GetFrustum();
			const float scale = world.GetCoordinates().BlockSize();
			// Keep the scene's near and side planes. Its far plane belongs to the detailed renderer.
			for (int i = 0; i < 5; ++i)
			{
				const int mask = frustum.nVertexLUT[i];
				Vector3 corner(((mask & 1) ? x : x + size) * scale,
					world.GetVerticalOffset() + ((mask & 2) ? BlockConfig::MinBlockY : BlockConfig::MaxBlockY + 1) * scale,
					((mask & 4) ? z : z + size) * scale);
				if (frustum.planeFrustum[i].PlaneDotCoord(corner - origin) < 0)
					return false;
			}
			return true;
		}

		DistantSurface Sample(int x, int z, int size, DistantLayers *layers=nullptr) const
		{
			if (x < 0 || z < 0 || x >= WorldWidth || z >= WorldWidth) return {};
			auto* region = world.GetRegion(x >> 9, z >> 9);
			if (region && !region->IsLocked()) {
                if (!shaderShading) return DistantTerrainCache::ReadSurface(*region,x,z);
                const auto &stack=world.GetDistantTerrainCache().ForwardSurfaces(*region,x,z);
                if (layers) *layers=stack;
                return stack[0];
            }
			if (size <= 512)
			{
				const auto& tile = world.GetDistantTerrainCache().GetTile(world, x >> 9, z >> 9);
				if (!tile.empty()) {
                    auto sample = tile[DistantTerrainCache::CellIndex(x, z, size)];
                    // PLD1 has no emissive channel.
                    if (shaderShading) sample.color &= 0xffffffu;
                    if (layers) { (*layers)[0]=sample; world.GetDistantTerrainCache().DiskUnderlays(x,z,*layers); }
                    return sample;
                }
			}
			// Network worlds and regions without a saved surface can still have session heights.
			auto* height = world.GetHighestBlock(x, z);
			return height ? DistantSurface{height->m_nMaxHeight, 0, 0x00858677} : DistantSurface{};
		}

		void Visit(int x, int z, int size)
		{
			if (retained && retained->overflow) return;
            const float reach = radius + (retained ? ForwardTerrainSnapshot::ReuseBlocks : 0);
            if (DistanceXZ(x, z, size) > reach || (!retained && !Visible(x, z, size))) return;
			if (size == BlockConfig::g_regionBlockDimX && !hasRetainedHeights && !world.GetRegion(x >> 9, z >> 9) &&
				world.GetDistantTerrainCache().GetTile(world, x >> 9, z >> 9).empty())
				return;
			const int half = size / 2;
			const bool fromLeft = perspective ? eye.x < x + half : ahead.x > 0;
			const bool fromFront = perspective ? eye.z < z + half : ahead.z > 0;
			if (Split(x, z, size))
			{
				// Each split plane separates the nearer pair of children from the farther pair.
				// Painter order lets all far geometry share the sky depth, with no extra depth target.
				const int farX = fromLeft ? x + half : x, nearX = fromLeft ? x : x + half;
				const int farZ = fromFront ? z + half : z, nearZ = fromFront ? z : z + half;
                if (retained)
                {
                    auto &nodes = retained->nodes;
                    nodes.push_back({nearX, nearZ, half});
                    nodes.push_back({farX, nearZ, half});
                    nodes.push_back({nearX, farZ, half});
                    nodes.push_back({farX, farZ, half});
                    return;
                }
				Visit(farX, farZ, half);
				Visit(nearX, farZ, half);
				Visit(farX, nearZ, half);
				Visit(nearX, nearZ, half);
				return;
			}

			DistantLayers stack{};
			const auto sample = Sample(x + half, z + half, size, shaderShading ? &stack : nullptr);
			const int height = sample.height;
			if (height == Empty) return;
			const int top = height + 1;
			const Vector3 offset(x + half - eye.x, top - eye.y, z + half - eye.z);
			const float distance = offset.length();
			if (distance + size < nearRadius || distance - size > reach) return;
            if (retained) retained->BeginCell(x,z);

			const float haze = fogEnabled ? Math::Clamp((distance / radius - 0.5f) * 1.8f, 0.f, 1.f) : 0.f;
			LinearColor tint(sample.color);
			auto shade = [&](float brightness) -> DWORD {
				if (shaderShading) return sample.color;
                return (tint * (light * brightness * (1 - haze)) + fog * haze).CopyWithNewOpacity(1.f);
			};
			const Vector3 a = BlockCommon::ConvertToRealPosition(x, top, z, 7) - origin;
			const float blockSize = world.GetCoordinates().BlockSize();
			const float width = size * blockSize;
			const Vector3 b(a.x + width, a.y, a.z), c(b.x, a.y, a.z + width), d(a.x, a.y, c.z);
            if (overlap) {
                const float zView = offset.dotProduct(ahead);
                // Bound top and side faces conservatively before the per-fragment depth test.
                const float margin = 2.f*size + std::abs(ahead.y)*sample.thickness;
                inBand = zView + margin >= world.GetRenderDist()-24 && zView-margin <= world.GetRenderDist();
            }
			const bool above = perspective ? eye.y >= top : ahead.y <= 0;
			Quad(a, b, c, d, shade(above ? 1.f : 0.76f));
            // A bridge deck and the ground under it are two independent visible surfaces.
            // Emit the observed lower runs even when no adjacent column extends down to them.
            for (size_t layer=1; layer<stack.size() && stack[layer].height!=Empty; ++layer) {
                const float dy=(height-stack[layer].height)*blockSize;
                const Vector3 down(0,dy,0);
                Quad(a-down,b-down,c-down,d-down,stack[layer].color);
            }
			const Uint16x3 surface(x + half, height, z + half);

            if (retained) {
                // The same buffers serve both directions, including orthographic and underside views.
                Side(x-size,z,size,true,true,surface,sample.thickness,a,d,sample.color);
                Side(x+size,z,size,true,false,surface,sample.thickness,b,c,sample.color);
                Side(x,z-size,size,false,true,surface,sample.thickness,a,b,sample.color);
                Side(x,z+size,size,false,false,surface,sample.thickness,d,c,sample.color);
                return;
            }
			if (!perspective || eye.x <= x || eye.x >= x + size)
				Side(x + (fromLeft ? -size : size), z, size, true, fromLeft, surface, sample.thickness,
					fromLeft ? a : b, fromLeft ? d : c, shade(0.76f));
			if (!perspective || eye.z <= z || eye.z >= z + size)
				Side(x, z + (fromFront ? -size : size), size, false, fromFront, surface, sample.thickness,
					fromFront ? a : d, fromFront ? b : c, shade(0.88f));
		}

		void Side(int x, int z, int size, bool alongZ, bool negativeSide, const Uint16x3& surface, int thickness,
			const Vector3& a, const Vector3& b, DWORD color)
		{
			// Look up the actual neighboring leaf. At a transition its edge is two half-edges.
			if (Split(x, z, size))
			{
				const int half = size / 2;
				if (negativeSide)
				{
					if (alongZ) x += half;
					else z += half;
				}
				const Vector3 mid = (a + b) * 0.5f;
				Side(x, z, half, alongZ, negativeSide, surface, thickness, a, mid, color);
				Side(x + (alongZ ? 0 : half), z + (alongZ ? half : 0), half, alongZ, negativeSide, surface, thickness, mid, b, color);
				return;
			}
			while (size < WorldWidth && x >= 0 && z >= 0 && x < WorldWidth && z < WorldWidth)
			{
				const int parent = size * 2;
				const int px = x & -parent, pz = z & -parent;
				if (Split(px, pz, parent)) break;
				x = px;
				z = pz;
				size = parent;
			}
			const int neighbor = Sample(x + size / 2, z + size / 2, size).height;
			const int top = surface.y + 1;
			int bottom = neighbor + 1;
			if (shaderShading && thickness) bottom = (std::max)(bottom, top - thickness);
			if (neighbor == Empty)
			{
				// At a void edge show the measured side of the column. Limit probes to the
				// current detail level so even very tall or suspended structures are cheap.
				bottom = top - (thickness ? (std::min)(thickness, size * 4) : 1);
				auto* region = world.GetRegion(surface.x >> 9, surface.z >> 9);
				if ((!shaderShading || !thickness) && region && !region->IsLocked())
				{
					const int limit = (std::min)(top - BlockConfig::MinBlockY, (std::min)(256, size * 4));
					const int air = world.FindFirstBlock(surface.x, surface.y, surface.z, 5, limit, 0);
					bottom = top - (air < 0 ? limit : air);
				}
			}
			if (bottom >= top) return;
			const Vector3 drop(0, (top - bottom) * world.GetCoordinates().BlockSize(), 0);
			Quad(a, b, b - drop, a - drop, color);
		}

		void Quad(const Vector3& a, const Vector3& b, const Vector3& c, const Vector3& d, DWORD color)
		{
            if (retained) {
                retained->Add(a,b,c,d,color);
                return;
            }
			vertices[count++] = {a, color};
			vertices[count++] = {b, color};
			vertices[count++] = {c, color};
			vertices[count++] = {d, color};
            if (inBand && overlap->size() < 8192)
                overlap->insert(overlap->end(), vertices.begin()+count-4, vertices.begin()+count);
			if (count == vertices.size()) Flush();
		}

		void Flush()
		{
			if (!count) return;
			++draws;
			uploaded += count * sizeof(LINEVERTEX) + (count / 4) * 6 * sizeof(uint16_t);
            Submit(vertices.data(),count);
            count=0;
        }

    public:
        static void Submit(const LINEVERTEX* data, unsigned count)
        {
			static const auto indices = [] {
				std::array<uint16_t, 6 * BatchQuads> buffer;
				for (int i = 0; i < BatchQuads; ++i)
				{
					const uint16_t base = i * 4;
					const uint16_t quad[] = {base, uint16_t(base + 1), uint16_t(base + 2),
						base, uint16_t(base + 2), uint16_t(base + 3)};
					std::copy(quad, quad + 6, buffer.begin() + i * 6);
				}
				return buffer;
			}();
			CGlobals::GetRenderDevice()->DrawIndexedPrimitiveUP(EPrimitiveType::TRIANGLELIST, 0,
				count, count / 2, indices.data(), PixelFormat::INDEX16, data, sizeof(LINEVERTEX));
		}

    private:
		BlockWorldClient& world;
		CBaseCamera& camera;
		float radius, nearRadius;
		bool hasRetainedHeights;
		Vector3 origin, eye, ahead;
		bool perspective;
		LinearColor fog;
		bool fogEnabled, shaderShading;
		std::vector<LINEVERTEX>* overlap;
		bool inBand = false;
		float light;
		std::array<LINEVERTEX, 4 * BatchQuads> vertices;
		unsigned count = 0;
		int draws = 0, uploaded = 0;
	};
    void UpdateForwardTerrain(ForwardTerrainMesh &mesh, BlockWorldClient &world, CBaseCamera &camera,
                              IRenderDevice &device, int distance, bool reduced, bool hasHeights)
    {
        using Snapshot = ForwardTerrainSnapshot;
        mesh.uploaded = 0;
        auto &active = *mesh.active;
        auto &next = *mesh.next;
        const bool valid = active.Matches(world, distance, reduced) && active.Covers(camera, Snapshot::ReuseBlocks);
        if (valid && (!active.ready || (!mesh.building && active.Covers(camera, Snapshot::RefreshBlocks))))
            return;
        if (!mesh.building || !next.Matches(world, distance, reduced) || !next.Covers(camera, Snapshot::ReuseBlocks))
        {
            next.Begin(world, camera, distance, reduced);
            mesh.building = true;
        }
        next.uploaded = 0;
        if (!next.nodes.empty() && !next.overflow)
        {
            TerrainPass pass(world, camera, distance, hasHeights, true, nullptr, &next);
            pass.reducedDetail = reduced;
            pass.BuildSlice(valid);
            // Leave the upload for a fresh time slice during continuous movement.
            if (valid && !next.overflow) return;
        }
        if (mesh.EnsureIndices(device)) next.Upload(device, valid);
        else next.overflow = true;
        mesh.uploaded += next.uploaded;
        if (next.overflow)
        {
            // Release retained storage before falling back to streaming for this snapshot.
            active.DiscardGeometry();
            next.DiscardGeometry();
            ReleaseRHIResource(mesh.indices);
        }
        if (next.ready || next.overflow)
        {
            mesh.active.swap(mesh.next);
            mesh.building = false;
        }
    }

#endif
}

namespace
{
	CEffectFile* DistantEffect()
	{
		auto* fx = CGlobals::GetAssetManager()->LoadEffectFile("distant_terrain", ":IDR_FX_DISTANT_TERRAIN");
		if (fx) fx->LoadAsset();
		return fx && fx->IsValid() ? fx : nullptr;
	}
	// Only replace the depth coefficients. Stereo projection offsets, FOV and ortho size belong to the viewport.
	Matrix4 FarProjection(CBaseCamera& camera, const Matrix4& active, float farDistance)
	{
		Matrix4 p = active, depth;
		const float nearZ = (std::max)(0.05f, camera.GetNearPlane());
		const float farZ = (std::max)(nearZ + 1.f, farDistance);
		if (camera.IsPerspectiveView()) ParaMatrixPerspectiveFovLH(&depth, 1.f, 1.f, nearZ, farZ);
		else ParaMatrixOrthoLH(&depth, 1.f, 1.f, nearZ, farZ);
		p._33 = depth._33; p._43 = depth._43;
		return p;
	}

	struct DistantPipelineState
	{
		IRenderDevice* device;
		ERenderState states[5] = { ERenderState::ZENABLE, ERenderState::ZWRITEENABLE, ERenderState::ZFUNC,
			ERenderState::CULLMODE, ERenderState::ALPHABLENDENABLE };
		uint32_t saved[5];
		explicit DistantPipelineState(IRenderDevice* d) : device(d) {
			for (int i = 0; i < 5; ++i) saved[i] = device->GetRenderState(states[i]);
		}
		~DistantPipelineState() {
			for (int i = 0; i < 5; ++i) device->SetRenderState(states[i], saved[i]);
		}
	};
}

static Vector4 LayerHandoff(BlockWorldClient& world, float scale)
{
    const float radius = float(world.GetRenderDist());
    // Standard blocks have only hardware Z. A wide overlap there would compare nearly coplanar faces.
    const float width = world.GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER
        ? DistantTerrainCache::OverlapWidth(radius) : 0.01f;
    return Vector4(radius * scale, width * scale, 1.5f * scale, scale);
}

bool CMultiFrameBlockWorldRenderer::DrawLiveTerrain(bool realDepth, bool separateTarget, bool overlapOnly, IGPUPassTimer* timer)
{
	auto* scene = CGlobals::GetScene();
	auto* camera = scene->GetCurrentCamera();
	auto* effects = CGlobals::GetEffectManager();
	auto* device = CGlobals::GetRenderDevice();
	CEffectFile* effect = nullptr;
	if (!camera || !device) return false;
	DistantPipelineState saved(device);
	if (realDepth) {
		effects->EndEffect();
		effect = DistantEffect();
		if (!effect) return false;
	} else if (!effects->BeginEffect(TECH_SINGLE_COLOR, &effect) || !effect) return false;
	if (!effect->begin(false, 0))
	{
		effects->EndEffect();
		return false;
	}
	const bool ready = effect->BeginPass(overlapOnly ? 3 : (separateTarget ? 1 : 0));
	if (ready)
	{
		const auto view = effects->GetViewTransform();
		const auto proj = effects->GetProjTransform();
		const int distance = m_impostors->EffectiveDistance(m_nRenderDistance);
		const float blockSize = m_pWorld->GetCoordinates().BlockSize();
		const float radius = distance * blockSize;
		const float farDistance = radius + 64.f * blockSize;
		auto matrix = view * (realDepth && !overlapOnly ? FarProjection(*camera, proj, farDistance) : proj);
#ifdef EMSCRIPTEN_SINGLE_THREAD
        bool useMesh = false;
        if (realDepth)
        {
            if (!m_forwardMesh)
                m_forwardMesh = std::make_shared<ForwardTerrainMesh>();
            if (!overlapOnly)
            {
                m_forwardOverlap.clear();
                Scoped_ReadLock<BlockReadWriteLock> lock(m_pWorld->GetReadWriteLock());
                UpdateForwardTerrain(*m_forwardMesh, *m_pWorld, *camera, *device, distance,
                                     m_impostors->ReducedDetail(), !m_pWorld->m_unloadedColumnHeights.empty());
            }
            auto &mesh = *m_forwardMesh->active;
            useMesh = mesh.ready;
            if (useMesh)
            {
                Matrix4 local = Matrix4::IDENTITY;
                const auto delta = mesh.origin - scene->GetRenderOrigin();
                local._41 = delta.x;
                local._42 = delta.y;
                local._43 = delta.z;
                matrix = local * matrix;
                effect->SetMatrix("farWV", local * view);
            }
        }
#endif
		if (realDepth) {
			effects->SetVertexDeclaration(EffectManager::S0_POS_COLOR);
			effect->SetMatrix("farWVP", matrix);
#ifdef EMSCRIPTEN_SINGLE_THREAD
            if (!useMesh)
#endif
                effect->SetMatrix("farWV", view);
            if (overlapOnly) {
                const auto vp = device->GetViewport();
                effect->SetVector4("sampleParams",Vector4(float(vp.Width),float(vp.Height),0,0));
                effect->SetVector4("handoff",Vector4(m_pWorld->GetRenderDist()*blockSize,24.f*blockSize,0,0));
            }
			if (separateTarget)
				effect->SetVector4("handoff", LayerHandoff(*m_pWorld, blockSize));
			auto sun = -scene->GetSunLight().GetSunDirection();
			auto fog = scene->GetFogColor();
            const auto& direct = scene->GetSunLight().GetSunDiffuse();
            const auto& ambient = scene->GetSunLight().GetSunAmbient();
            // Custom sky settings can leave ambient, diffuse and SunIntensity constant all night.
            // Use the same normalized clock as FancyPostProcessing for the native layered pass.
            const float midnight = separateTarget && m_pWorld->GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER
                ? Math::Clamp((std::abs(scene->GetSunLight().GetTimeOfDaySTD()) - 0.5f) * 2.f, 0.f, 1.f) : 0.f;
            const float t = Math::Clamp((midnight - 0.08f) / (0.55f - 0.08f), 0.f, 1.f);
            const float night = t*t*(3.f - 2.f*t);
            effect->SetVector4("sunColor",Vector4(direct.r,direct.g,direct.b,night));
            fog.r *= 1.f - 0.95f*night;
            fog.g *= 1.f - 0.90f*night;
            fog.b *= 1.f - 0.81f*night;
            effect->SetVector4("skyAmbient",Vector4(ambient.r,ambient.g,ambient.b,1.f/blockSize));
			effect->SetVector4("terrainSun", Vector4(sun.x,sun.y,sun.z,Math::Clamp(m_pWorld->GetSunIntensity(),0.f,1.f)));
			effect->SetVector4("terrainFog", Vector4(fog.r,fog.g,fog.b,scene->IsFogEnabled() ? 1.f/radius : 0.f));
#ifdef EMSCRIPTEN_SINGLE_THREAD
			effect->SetVector4("heightParams", Vector4(1,useMesh ? m_forwardMesh->active->origin.y : scene->GetRenderOrigin().y,camera->GetEyePosition().y,m_pWorld->GetVerticalOffset()));
#else
			effect->SetVector4("heightParams", Vector4(blockSize,m_pWorld->GetVerticalOffset(),camera->GetEyePosition().y,m_pWorld->GetVerticalOffset()));
#endif
		} else {
			matrix._13=matrix._14; matrix._23=matrix._24; matrix._33=matrix._34; matrix._43=matrix._44;
			effect->setMatrix(CEffectFileBase::k_worldViewProjMatrix, &matrix);
		}
		effect->CommitChanges();
		device->SetRenderState(ERenderState::ZENABLE, TRUE);
		device->SetRenderState(ERenderState::CULLMODE, RSV_CULL_NONE);
		device->SetRenderState(ERenderState::ZFUNC, overlapOnly ? RSV_CMP_EQUAL : RSV_CMP_LESSEQUAL);
		device->SetRenderState(ERenderState::ZWRITEENABLE, realDepth && !overlapOnly);
		device->SetRenderState(ERenderState::ALPHABLENDENABLE, FALSE);
#ifdef EMSCRIPTEN_SINGLE_THREAD
        if (useMesh) {
            auto& mesh=*m_forwardMesh;
            int draws=mesh.active->Draw(*device,mesh.indices,*camera,scene->GetRenderOrigin(),overlapOnly,m_pWorld->GetRenderDist());
            auto& cache=m_pWorld->GetDistantTerrainCache();
            cache.RecordForwardDraws(draws+(overlapOnly ? cache.GetStats().draws : 0),mesh.uploaded,mesh.ResidentBytes());
        } else if (overlapOnly) {
            // Near depth now contains only real, submitted surfaces. EQUAL cannot punch a hole in a silhouette.
            for (size_t i=0; i<m_forwardOverlap.size(); i+=4*BatchQuads) {
                const size_t count=(std::min)(size_t(4*BatchQuads),m_forwardOverlap.size()-i);
                TerrainPass::Submit(m_forwardOverlap.data()+i, unsigned(count));
            }
        } else {
            m_forwardOverlap.clear();
			Scoped_ReadLock<BlockReadWriteLock> lock(m_pWorld->GetReadWriteLock());
			TerrainPass pass(*m_pWorld, *camera, distance, !m_pWorld->m_unloadedColumnHeights.empty(), realDepth, realDepth ? &m_forwardOverlap : nullptr);
			pass.reducedDetail = m_impostors->ReducedDetail();
			pass.Draw();
		}
#else
		auto draws = m_pWorld->GetDistantTerrainCache().Prepare(*m_pWorld, *camera, distance, realDepth, m_impostors->ReducedDetail());
		const Vector3 origin = scene->GetRenderOrigin();
		const auto eye = camera->GetEyePosition();
		const auto ahead = camera->GetWorldAhead();
		int lastX = -1, lastZ = -1;
		for (const auto& draw : draws)
		{
			if (draw.x != lastX || draw.z != lastZ)
			{
				Matrix4 local = Matrix4::IDENTITY;
				local._11 = local._22 = local._33 = blockSize;
				local._41 = draw.x * blockSize - origin.x;
				local._42 = m_pWorld->GetVerticalOffset() - origin.y;
				local._43 = draw.z * blockSize - origin.z;
				const Matrix4 transform = local * matrix;
				if (realDepth) {
					effect->SetMatrix("farWVP", transform);
					effect->SetMatrix("farWV", local * view);
					if (separateTarget)
					{
						const bool lowX = camera->IsPerspectiveView() ? eye.x < (draw.x + 32) * blockSize : ahead.x > 0;
						const bool lowZ = camera->IsPerspectiveView() ? eye.z < (draw.z + 32) * blockSize : ahead.z > 0;
						effect->SetVector4("nearCoverage", Vector4(float(draw.nearCoverage), 0.f,
							lowX ? 0.001f : -0.001f, lowZ ? 0.001f : -0.001f));
					}
				} else effect->setMatrix(CEffectFileBase::k_worldViewProjMatrix, &transform);
				effect->CommitChanges();
				lastX = draw.x; lastZ = draw.z;
			}
			device->SetStreamSource(0, draw.buffer, 0, sizeof(DistantLOD::Vertex));
			device->DrawPrimitive(EPrimitiveType::TRIANGLELIST, 0, draw.vertices / 3);
		}
		device->SetStreamSource(0, nullptr, 0, 0);
#endif
		effect->EndPass();
		if (timer) timer->MarkPassEnd();
		if (realDepth && !overlapOnly)
			m_impostors->Draw(*camera, *effect, view, FarProjection(*camera, proj, farDistance), radius, separateTarget);
		if (timer) timer->MarkPassEnd();
	}
	effect->end();
	effects->EndEffect();
	return ready;
}

bool CMultiFrameBlockWorldRenderer::CanDrawForwardTerrain() const
{
#ifdef EMSCRIPTEN_SINGLE_THREAD
	auto* device = CGlobals::GetRenderDevice();
	if (!m_bEnabled || !UsesLiveTerrain() || m_nRenderDistance <= 0 || !m_pWorld->IsInBlockWorld() ||
		!device || device->GetBackendType() != ERHIBackend::OpenGL || device->GetCaps().featureLevel < 300 ||
		m_pWorld->GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER) return false;
	const auto vp = device->GetViewport();
	auto* rt = device->GetCurrentRenderTargetBinding().targets[0];
	// A framebuffer depth clear also affects sibling viewports. Use the sky path for a subrectangle.
	return vp.X == 0 && vp.Y == 0 && vp.Width == (rt ? rt->GetWidth() : device->GetBackBufferWidth()) &&
		vp.Height == (rt ? rt->GetHeight() : device->GetBackBufferHeight()) && DistantEffect();
#else
	return false;
#endif
}

bool CMultiFrameBlockWorldRenderer::DrawForwardTerrain()
{
	const auto start = std::chrono::steady_clock::now();
	auto* device = CGlobals::GetRenderDevice();
	if (!DrawLiveTerrain(true)) return false;
	// The sky and far color survive. Subsequent near draws keep the original camera projection.
	DistantPipelineState saved(device);
	device->SetRenderState(ERenderState::ZWRITEENABLE, TRUE);
	device->SetClearDepth(1.f);
	if (!device->Clear(false, true, false)) return false;
	m_terrainPath = 3;
	SetDirty(false);
	SetFinished(true);
	m_terrainCPUms = std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-start).count();
	return true;
}

void CMultiFrameBlockWorldRenderer::ResolveForwardHandoff()
{
#ifdef EMSCRIPTEN_SINGLE_THREAD
    if (m_terrainPath == 3 && ((m_forwardMesh && m_forwardMesh->active->hasOverlap) || !m_forwardOverlap.empty())) {
        const auto start = std::chrono::steady_clock::now();
        if (DrawLiveTerrain(true,false,true) && !m_forwardOverlap.empty()) {
            const unsigned n = unsigned(m_forwardOverlap.size());
            auto &cache = m_pWorld->GetDistantTerrainCache();
            const auto &stats = cache.GetStats();
            cache.RecordForwardDraws(stats.draws + (n+4*BatchQuads-1)/(4*BatchQuads),
                stats.upload + n*sizeof(LINEVERTEX) + (n/4)*6*sizeof(uint16_t));
        }
        m_terrainCPUms += std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-start).count();
    }
#endif
}

bool CMultiFrameBlockWorldRenderer::DrawLayeredTerrain()
{
#ifdef EMSCRIPTEN_SINGLE_THREAD
	return false;
#else
	auto* device = CGlobals::GetRenderDevice();
	if (!device || !device->GetCaps().supportsFloatRenderTargets || device->GetCaps().maxSimultaneousRTs < 2)
		return false;
	auto* fx = DistantEffect();
	if (!fx) return false;
	const auto binding = device->GetCurrentRenderTargetBinding();
	const auto vp = device->GetViewport();
	auto* sceneColor = binding.targets[0];
	const uint32_t w = sceneColor ? sceneColor->GetWidth() : device->GetBackBufferWidth();
	const uint32_t h = sceneColor ? sceneColor->GetHeight() : device->GetBackBufferHeight();
	if (!w || !h || !vp.Width || !vp.Height || vp.X+vp.Width>w || vp.Y+vp.Height>h) return false;
	if (!m_farColor || m_farColor->GetWidth()!=w || m_farColor->GetHeight()!=h) {
		auto* replacement=device->CreateRenderTarget(w,h,PixelFormat::A8R8G8B8,PixelFormat::D24S8);
		if (!replacement) return false;
		ReleaseRHIResource(m_farColor);
		m_farColor=replacement;
	}
	if (!m_farDepth) m_farDepth=CGlobals::GetAssetManager()->LoadTexture("_FarDepth_R32F","_FarDepth_R32F",TextureEntity::RenderTarget);
	if (!m_farDepth) return false;
	m_farDepth->SetTextureInfo(TextureEntity::TextureInfo(w,h,TextureEntity::TextureInfo::FMT_A8R8G8B8,TextureEntity::TextureInfo::TYPE_UNKNOWN));
	m_farDepth->LoadAsset();
	auto* depth=m_farDepth->GetRHIRenderTarget();
	if (!depth || depth->GetFormat()!=PixelFormat::R32F || !depth->GetColorTexture() || !m_farColor->GetColorTexture()) return false;
	DistantPipelineState saved(device);
	IRHIRenderTarget* layers[]={m_farColor,depth};
	auto* timer = m_gpuTimes ? dynamic_cast<IGPUPassTimer*>(device) : nullptr;
	if (timer && !timer->BeginPassTiming(m_gpuTimes)) timer = nullptr;
	device->SetTexture(9,nullptr);
	bool ok=device->PushRenderTargets(2,layers,m_farColor);
	if (ok) {
		device->SetViewport(vp);
		device->SetClearColor(Color4f(0,0,0,0));
		device->SetClearDepth(1.f);
		ok=device->Clear(true,true,false) && DrawLiveTerrain(true,true,false,timer);
	}
	device->PopRenderTarget();
	device->SetViewport(vp);
	if (!ok) return false;

	// Sample the separate linear depth. The original hardware depth still rejects entities and opaque near terrain.
	auto* effects=CGlobals::GetEffectManager();
	IRHIRenderTarget* nearDepth=nullptr;
	if (m_pWorld->GetBlockRenderMethod()==BLOCK_RENDER_FANCY_SHADER) {
		auto* tex=CGlobals::GetAssetManager()->LoadTexture("_DepthTexRT_R32F","_DepthTexRT_R32F",TextureEntity::RenderTarget);
		if (tex) nearDepth=tex->GetRHIRenderTarget();
	}
	ok=device->PushRenderTarget(sceneColor,binding.depthStencilOverride);
	device->SetViewport(vp);
	if (ok && fx->begin(false,0)) {
		ok=fx->BeginPass(2);
		if (ok) {
			effects->SetVertexDeclaration(EffectManager::S0_POS_TEX0);
			auto p=effects->GetProjTransform();
			if (!device->GetCaps().clipSpaceZeroToOne) {p._33=(p._33+p._34)*0.5f;p._43=(p._43+p._44)*0.5f;}
			fx->SetVector4("projectionZ",Vector4(p._33,p._43,p._34,p._44));
			// Screen-space reflections can only use the current full perspective layer.
			// Smaller viewports, the fast path and reduced detail retain the sky reflection.
			auto* camera = CGlobals::GetScene()->GetCurrentCamera();
			const bool reflections = nearDepth && camera && camera->IsPerspectiveView() &&
				!m_impostors->ReducedDetail() && device->GetCaps().topLeftScreenOrigin &&
				vp.X == 0 && vp.Y == 0 && vp.Width == w && vp.Height == h;
			const auto view = effects->GetViewTransform();
			fx->SetVector4("waterViewUp",Vector4(view._21,view._22,view._23,reflections ? 1.f : 0.f));
			fx->SetVector4("waterProjection",Vector4(p._11*.5f,-p._22*.5f,.5f+p._31*.5f,.5f-p._32*.5f));
			fx->SetVector4("sampleParams",Vector4(float(w),float(h),float(m_depthView),nearDepth ? 1.f : 0.f));
			const float scale=m_pWorld->GetCoordinates().BlockSize();
			fx->SetVector4("handoff",LayerHandoff(*m_pWorld, scale));
			fx->setTexture(0,m_farColor->GetColorTexture());
			fx->setTexture(1,depth->GetColorTexture());
			fx->setTexture(2,nearDepth ? nearDepth->GetColorTexture() : depth->GetColorTexture());
			fx->CommitChanges();
			float u0=float(vp.X)/w,u1=float(vp.X+vp.Width)/w,v0=float(vp.Y)/h,v1=float(vp.Y+vp.Height)/h;
			if (!device->GetCaps().topLeftScreenOrigin) {v0=1-v0;v1=1-v1;}
			const mesh_vertex_plain quad[]={{{-1,1,0},{u0,v0}},{{-1,-1,0},{u0,v1}},{{1,1,0},{u1,v0}},{{1,-1,0},{u1,v1}}};
			ok=device->DrawPrimitiveUP(EPrimitiveType::TRIANGLESTRIP,2,quad,sizeof(mesh_vertex_plain));
			for (int stage=0;stage<3;++stage) fx->setTexture(stage,(DeviceTexturePtr_type)nullptr);
			fx->EndPass();
		}
		fx->end();
	} else ok=false;
	device->PopRenderTarget();
	device->SetViewport(vp);
	if (ok && timer) timer->MarkPassEnd();
	return ok;
#endif
}
