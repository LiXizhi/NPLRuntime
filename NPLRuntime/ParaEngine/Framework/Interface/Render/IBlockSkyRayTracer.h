#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace ParaEngine
{
	class IRHITexture;

	// One contiguous row of opaque cubes in volume-local block coordinates.
	struct BlockSkySpan
	{
		uint8_t x, y, z, length;
		uint32_t material; // Low 24 bits: map or authored RGB. High byte: emitted block light (0..15).
		bool operator==(const BlockSkySpan& rhs) const
		{
			return x == rhs.x && y == rhs.y && z == rhs.z && length == rhs.length && material == rhs.material;
		}
	};

	// Opaque reconstructed faces share one acceleration structure. The two
	// consecutive triangles of a quad use the same entry in the hit buffer.
	struct BlockRayQuad
	{
		float xyz[12]; // Four corners relative to the probe volume.
		uint32_t surface; // Low 24 bits are RGB, high byte is the dominant face.
		static constexpr unsigned VertexCount = 6;
		static constexpr unsigned VertexBytes = VertexCount * 3 * sizeof(float);
		static constexpr unsigned InstanceTag = 16; // Cube spans use 0..15 for light.

		bool operator==(const BlockRayQuad& rhs) const
		{
			return surface == rhs.surface && std::equal(xyz, xyz + 12, rhs.xyz);
		}

		static void WriteTriangles(const std::vector<BlockRayQuad>& quads, void* vertices, void* surfaces)
		{
			auto* pos = static_cast<float*>(vertices);
			auto* hit = static_cast<uint32_t*>(surfaces);
			for (const auto& q : quads)
			{
				*hit++ = q.surface;
				for (int i : {0, 1, 3, 1, 2, 3})
					pos = std::copy_n(q.xyz + 3 * i, 3, pos);
			}
		}
	};

	// Posed player geometry in the same render space as inverseView.
	struct ReflectionVertex
	{
		float x, y, z;
		uint32_t color;
		float u, v;
	};
	struct PlayerReflectionMesh
	{
		std::vector<ReflectionVertex> vertices;
		std::vector<uint32_t> indices;
		// One texture slot per triangle, with the high bit set for cutout passes.
		std::vector<uint32_t> materials;
		static constexpr uint32_t MaxTextures = 16;
		std::vector<IRHITexture*> textures;
	};

	struct BlockReflectionView
	{
		float inverseView[16];
		float volume[4];   // render-space corner and inverse block size
		float viewport[4]; // normalized scale, offset
		float lens[2];     // horizontal, vertical tangent of half FOV
		float daylight;
		uint32_t materialByteOffset;
		float sun[3];      // direction toward the celestial light
		float hasPlayer;
	};

	class IBlockSkyRayTracer
	{
	public:
		static constexpr int Side = 32;
		static constexpr int AtlasWidth = 256;
		static constexpr int AtlasHeight = Side * Side * Side / AtlasWidth;
		// Sky-only backends can opt into diffuse probes independently.
		virtual bool SupportsBlockIrradiance() { return false; }
		virtual bool TraceBlockIrradiance(IRHITexture*, const float*, unsigned) { return false; }
		virtual void ReleaseBlockIrradiance() {}
		virtual bool SupportsBlockSkyTracing() = 0;
		virtual bool TraceBlockSky(const std::vector<BlockSkySpan>& spans, IRHITexture* atlas, const std::vector<BlockRayQuad>& quads = {}) = 0;
		virtual bool TraceBlockReflections(const BlockReflectionView& view, IRHITexture* depth, IRHITexture* normal,
			IRHITexture* material, IRHITexture* sceneColor, IRHITexture* output, const PlayerReflectionMesh* player = nullptr) = 0;
	protected:
		virtual ~IBlockSkyRayTracer() = default;
	};
}
