#pragma once
#include "BlockConfig.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ParaEngine
{
	class BlockRegion;
	class CBlockWorld;

	struct DistantSurface
	{
		int16_t height = BlockConfig::MinBlockY - 1;
		uint16_t thickness = 0;
		uint32_t color = 0;
	};

	// Render-only surface tiles. Each level stores the centers of exactly the cells
	// visited by the live quadtree. No cache value is used for physics or lighting.
	class DistantTerrainCache
	{
	public:
		static constexpr int MinCell = 4;
		static DistantSurface ReadSurface(BlockRegion& region, int x, int z);
		void Save(CBlockWorld& world, BlockRegion& region, const std::string& rawPath);
		const std::vector<DistantSurface>& GetTile(CBlockWorld& world, int rx, int rz);
		static size_t CellIndex(int x, int z, int size);
		void Trim(int rx, int rz, int radius);
		void Clear() { tiles.clear(); }

	private:
		std::unordered_map<int, std::vector<DistantSurface>> tiles;
	};
}
