#include "ParaEngine.h"
#include "DistantTerrainCache.h"
#include "BlockRegion.h"
#include "BlockWorld.h"
#include "WorldInfo.h"
#include "ParaFile.h"
#include "FileUtils.h"
#include "util/ParaTime.h"
#include <zlib.h>

using namespace ParaEngine;

namespace
{
	constexpr int RegionWidth = 512;
	constexpr int FinestWidth = RegionWidth / DistantTerrainCache::MinCell;
	constexpr int SampleCount = (4 * FinestWidth * FinestWidth - 1) / 3;
	static_assert(sizeof(DistantSurface) == 8, "v1 surface encoding");
	constexpr size_t TileBytes = SampleCount * sizeof(DistantSurface);
	using Header = std::array<uint32_t, 5>;

	bool RegionInfo(const std::string& raw, CParaFileInfo& info)
	{
		info = CParaFileInfo();
		return CParaFile::GetFileInfo(raw.c_str(), info, FILE_ON_DISK | FILE_ON_ZIP_ARCHIVE)
			&& (info.m_mode == CParaFileInfo::ModeFile || info.m_mode == CParaFileInfo::ModeFileInZip);
	}

	std::string RegionPath(CBlockWorld& world, int rx, int rz, CParaFileInfo& info)
	{
		auto& names = world.GetWorldInfo();
		for (bool temporary : {true, false})
		{
			auto raw = names.GetBlockRegionFileName(rx, rz, temporary);
			if (RegionInfo(raw, info)) return raw;
		}
		return {};
	}

	Header TileHeader(int key, const CParaFileInfo& info)
	{
		uint64_t stamp = static_cast<uint64_t>(info.m_ftLastWriteTime);
		// Current compressed RAW files end in the zlib stream checksum. Reading
		// eight bytes also works after a directory copy changes the filesystem time.
		if (info.m_mode == CParaFileInfo::ModeFile && info.m_dwFileSize >= 8)
		{
			auto handle = CFileUtils::OpenFile(info.m_sFullpath.c_str(), true, false);
			if (handle.IsValid())
			{
				uint8_t prefix[14] = {};
				uint32_t format = 0, compressed = 0;
				const int count = CFileUtils::ReadBytes(handle, prefix, sizeof(prefix));
				memcpy(&format, prefix, 4);
				memcpy(&compressed, prefix + 10, 4);
				if (count == sizeof(prefix) && format == 0x626c6f64 && compressed == info.m_dwFileSize - sizeof(prefix))
				{
					uint64_t trailer;
					if (CFileUtils::SetFilePointer(handle, -8, 2) && CFileUtils::ReadBytes(handle, &trailer, 8) == 8)
						stamp = trailer;
				}
				else if (info.m_dwFileSize <= 1040)
				{
					uint8_t raw[1040];
					if (CFileUtils::SetFilePointer(handle, 0, 0) && CFileUtils::ReadBytes(handle, raw, info.m_dwFileSize) == int(info.m_dwFileSize))
						stamp = crc32(0, raw, info.m_dwFileSize);
				}
				CFileUtils::CloseFile(handle);
			}
		}
		return {{0x31444c50u, static_cast<uint32_t>(key), info.m_dwFileSize,
			static_cast<uint32_t>(stamp), static_cast<uint32_t>(stamp >> 32)}};
	}

	bool ReadTile(const std::string& path, const Header& expected, std::vector<DistantSurface>& samples)
	{
		CParaFileInfo info;
		if (!RegionInfo(path, info) || info.m_dwFileSize <= sizeof(Header) ||
			info.m_dwFileSize > sizeof(Header) + compressBound(TileBytes)) return false;
		CParaFile file;
		if (!file.OpenFile(path.c_str(), true, nullptr, false, FILE_ON_DISK | FILE_ON_ZIP_ARCHIVE) ||
			file.getSize() != info.m_dwFileSize || memcmp(file.getBuffer(), expected.data(), sizeof(Header)) != 0) return false;
		samples.resize(SampleCount);
		uLongf bytes = TileBytes;
		const auto* src = reinterpret_cast<const Bytef*>(file.getBuffer()) + sizeof(Header);
		if (uncompress(reinterpret_cast<Bytef*>(samples.data()), &bytes, src, info.m_dwFileSize - sizeof(Header)) == Z_OK && bytes == TileBytes)
			return true;
		samples.clear();
		return false;
	}
}

size_t DistantTerrainCache::CellIndex(int x, int z, int size)
{
	const int width = RegionWidth / size;
	return (width * width - 1) / 3 + ((z & 511) / size) * width + (x & 511) / size;
}

DistantSurface DistantTerrainCache::ReadSurface(BlockRegion& region, int x, int z)
{
	x &= 511;
	z &= 511;
	const auto* heights = region.GetHighestBlock(x, z);
	int y = heights->m_nMaxHeight;
	if (!BlockConfig::IsBlockY(y)) return {};
	auto* block = region.GetBlock(x, y, z);
	if (block && block->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_invisible))
	{
		y = heights->m_nSolidHeight;
		block = BlockConfig::IsBlockY(y) ? region.GetBlock(x, y, z) : nullptr;
	}
	if (!block || block->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_invisible)) return {};
	return {static_cast<int16_t>(y), 0, block->GetTemplate()->GetBlockColor(block->GetUserData())};
}

void DistantTerrainCache::Save(CBlockWorld& world, BlockRegion& region, const std::string& rawPath)
{
	const int rx = region.GetRegionX(), rz = region.GetRegionZ(), key = rx + rz * 64;
	tiles.erase(key); // A previously cached miss or an older surface may exist.
	if (world.IsRemote() || world.IsReadOnly() || region.IsLocked() || region.IsModified()) return;

	CParaFileInfo info;
	std::string raw = rawPath;
	if (raw.empty()) raw = RegionPath(world, rx, rz, info);
	else if (!RegionInfo(raw, info)) return;
	if (raw.empty()) return;

	auto header = TileHeader(key, info);
	const std::string path = raw + ".lod";
	std::vector<DistantSurface> samples;
	if (rawPath.empty() && ReadTile(path, header, samples)) return;
	samples.resize(SampleCount);
	for (int size = RegionWidth; size >= MinCell; size /= 2)
	{
		for (int z = size / 2; z < RegionWidth; z += size)
			for (int x = size / 2; x < RegionWidth; x += size)
			{
				auto surface = ReadSurface(region, x, z);
				if (BlockConfig::IsBlockY(surface.height))
				{
					// At a void edge the neighboring leaf can be one level coarser.
					const int limit = (std::min)({256, size * 8, surface.height - BlockConfig::MinBlockY + 1});
					surface.thickness = 1;
					while (surface.thickness < limit && region.GetBlock(x, surface.height - surface.thickness, z))
						++surface.thickness;
				}
				samples[CellIndex(x, z, size)] = surface;
			}
	}

	uLongf bytes = compressBound(TileBytes);
	std::vector<Bytef> compressed(bytes);
	if (compress2(compressed.data(), &bytes, reinterpret_cast<const Bytef*>(samples.data()), TileBytes, Z_BEST_SPEED) != Z_OK) return;
	const std::string staging = path + "." + GenerateUniqueIDByTime() + ".writing";
	CParaFile file;
	if (!file.CreateNewFile(staging.c_str(), true)) return;
	const bool written = file.write(header.data(), sizeof(Header)) == sizeof(Header) && file.write(compressed.data(), bytes) == bytes;
	file.close();
	if (!written || !CParaFile::MoveFile(staging.c_str(), path.c_str()))
		CParaFile::DeleteFile(staging, false);
}

const std::vector<DistantSurface>& DistantTerrainCache::GetTile(CBlockWorld& world, int rx, int rz)
{
	const int key = rx + rz * 64;
	auto found = tiles.find(key);
	if (found != tiles.end()) return found->second;
	auto& tile = tiles[key];
	if (!world.IsRemote())
	{
		CParaFileInfo info;
		const auto raw = RegionPath(world, rx, rz, info);
		if (!raw.empty()) ReadTile(raw + ".lod", TileHeader(key, info), tile);
	}
	return tile;
}

void DistantTerrainCache::Trim(int rx, int rz, int radius)
{
	// Keep one extra region for seam queries. Cache misses have the same lifetime.
	const int span = radius / RegionWidth + 2;
	for (auto it = tiles.begin(); it != tiles.end(); )
	{
		if (std::abs((it->first & 63) - rx) > span || std::abs((it->first >> 6) - rz) > span)
			it = tiles.erase(it);
		else ++it;
	}
}
