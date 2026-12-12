#pragma once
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
		virtual bool TraceBlockSky(const std::vector<BlockSkySpan>& spans, IRHITexture* atlas) = 0;
		virtual bool TraceBlockReflections(const BlockReflectionView& view, IRHITexture* depth, IRHITexture* normal,
			IRHITexture* material, IRHITexture* sceneColor, IRHITexture* output, const PlayerReflectionMesh* player = nullptr) = 0;
	protected:
		virtual ~IBlockSkyRayTracer() = default;
	};
}
