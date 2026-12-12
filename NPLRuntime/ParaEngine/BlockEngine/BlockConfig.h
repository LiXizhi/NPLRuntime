

#pragma once
#include <stdint.h>

namespace ParaEngine
{
	// One coordinate context per block world. Grid storage always uses 512 blocks per region.
	struct BlockCoordinates
	{
		float regionWidth = 533.3333f;
		double blockSize = double(533.3333f) / 512;
		double inverse = 1 / blockSize;
		float offsetY = 0;
		int version = 0;

		float BlockSize() const { return float(blockSize); }
		float HalfSize() const { return BlockSize() * 0.5f; }
		float ChunkSize() const { return regionWidth / 32; }
		bool IsUnit() const { return blockSize == 1 && offsetY == 0; }
		static bool IsValidWidth(float width);
		static const BlockCoordinates& Scene();
	};

	struct BlockConfig
	{
		enum : int { MinBlockY = -256, MaxBlockY = 9000, MinSectionY = MinBlockY / 16, MaxSectionY = MaxBlockY / 16 };
		static bool IsBlockY(int y) { return y >= MinBlockY && y <= MaxBlockY; }
		static bool IsSectionY(int y) { return y >= MinSectionY && y <= MaxSectionY; }
		static int SectionY(int y) { return y >= 0 ? y / 16 : -1 - (-(y + 1) / 16); }

		static const int16_t g_regionBlockDimX;
		static const int16_t g_regionBlockDimY;
		static const int16_t g_regionBlockDimZ;

		static const int16_t g_chunkBlockDim;
		static const int16_t g_chunkBlockCount;

		static const int16_t g_regionChunkDimX;
		static const int16_t g_regionChunkDimY;
		static const int16_t g_regionChunkDimZ;
		static const int16_t g_regionChunkCount;

		static const int32_t g_maxFaceCountPerBatch;

		static const float g_regionSize;
		static const float g_blockSize;
		static const float g_half_blockSize;
		static const double g_dBlockSize;
		static const double g_dBlockSizeInverse;
		static const float g_chunkSize;
		

		static const uint8_t g_maxValidLightValue;
		static const uint8_t g_sunLightValue;
		static const uint8_t g_maxLightValue;
	};
}