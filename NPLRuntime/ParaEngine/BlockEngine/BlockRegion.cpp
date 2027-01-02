//-----------------------------------------------------------------------------
// Class:	BlockRegion
// Authors:	Li,Xizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2013.10
// desc	: 
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "BlockRegion.h"
#include "NPL/NPLHelper.h"
#include "util/StringHelper.h"
#include <cctype>
#include <cmath>
#include "RegionSaveSnapshot.h"
#include "IO/FileUtils.h"
#include "IO/ZipArchive.h"
#ifdef USE_TINYXML2
#include <tinyxml2.h>
#else
#include <tinyxml.h>
#endif
#include <climits>
#include <cstring>
#include <new>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#include <atomic>
#include "BlockWorld.h"
#include "util/StringBuilder.h"
#include "BlockLightGridBase.h"
#include "BlockCommon.h"
#include "BlockDataCodec.h"
#include "NPLRuntime.h"
#include "WorldInfo.h"

#include <zlib.h>
#include <unordered_map>
#include <unordered_set>

namespace ParaEngine
{
	/**	we will not use custom data for blocks that has very few instances(less than this value),
	since custom data has 64bits overhead.
	*/
	const int SKIP_CUSTOM_BLOCK_COUNT = 4;

	//////////////////////////////////////////////////////////////////////////
	//BlockRegion
	//////////////////////////////////////////////////////////////////////////
	// A cached miss lasts until a section is published. Positive entries keep
	// their region lifetime so unrelated insertions do not flush hot meshes.
	static std::atomic<uint64_t> sectionInsertions{0};

	static uint64_t NextSectionCacheGeneration()
	{
		static std::atomic<uint64_t> generation{1};
		return generation.fetch_add(1, std::memory_order_relaxed);
	}

	static uint64_t NextSaveGeneration()
	{
		static std::atomic<uint64_t> generation{1};
		return generation.fetch_add(1, std::memory_order_relaxed);
	}

	BlockRegion::BlockRegion(int16_t regionX, int16_t regionZ, CBlockWorld* pBlockWorld)
		:m_bIsModified(false), m_saveGeneration(NextSaveGeneration()), m_pBlockWorld(pBlockWorld), m_bIsLocked(false), m_nChunksLoaded(0), m_nTotalBytes(0)
	{
		m_sectionCacheGeneration = NextSectionCacheGeneration();
		m_regionX = regionX;
		m_regionZ = regionZ;

		m_minChunkId_ws.x = m_regionX * BlockConfig::g_regionChunkDimX;
		m_minChunkId_ws.y = BlockConfig::MinSectionY;
		m_minChunkId_ws.z = m_regionZ * BlockConfig::g_regionChunkDimZ;

		m_maxChunkId_ws.x = m_minChunkId_ws.x + BlockConfig::g_regionChunkDimX;
		m_maxChunkId_ws.y = BlockConfig::MaxSectionY + 1;
		m_maxChunkId_ws.z = m_minChunkId_ws.z + BlockConfig::g_regionChunkDimX;

		m_minBlockId_ws.x = m_regionX * BlockConfig::g_regionBlockDimX;
		m_minBlockId_ws.y = BlockConfig::MinBlockY;
		m_minBlockId_ws.z = m_regionZ * BlockConfig::g_regionBlockDimZ;

		m_maxBlockId_ws.x = m_minBlockId_ws.x + BlockConfig::g_regionBlockDimX;
		m_maxBlockId_ws.y = BlockConfig::MaxBlockY + 1;
		m_maxBlockId_ws.z = m_minBlockId_ws.z + BlockConfig::g_regionBlockDimZ;


		// TODO:
		// m_biomes.resize(BlockConfig::g_regionBlockDimX * BlockConfig::g_regionBlockDimZ, 0);

		m_chunkTimestamp.resize(BlockConfig::g_regionChunkDimX * BlockConfig::g_regionChunkDimZ, 0);
	}


	BlockRegion::~BlockRegion()
	{
		if (m_thread.joinable())
			m_thread.join();

		for (auto& entry : m_chunks)
		{
			delete entry.second;
		}

	}

	void BlockRegion::SetSectionOccupied(const Uint16x3& local, bool occupied)
	{
		std::lock_guard<std::mutex> guard(m_sectionsMutex);
		auto& rows = m_occupiedRows[local.y];
		const uint32_t bit = 1u << local.x;
		if (occupied) rows[local.z] |= bit;
		else
		{
			rows[local.z] &= ~bit;
			if (std::none_of(rows.begin(), rows.end(), [](uint32_t row) { return row != 0; }))
				m_occupiedRows.erase(local.y);
		}
	}

	void BlockRegion::GetOccupiedSections(int minX, int minY, int minZ, int maxX, int maxY, int maxZ, std::vector<Uint16x3>& out) const
	{
		const int x0 = m_regionX * 32, z0 = m_regionZ * 32;
		minX = (std::max)(0, minX - x0); maxX = (std::min)(31, maxX - x0);
		minZ = (std::max)(0, minZ - z0); maxZ = (std::min)(31, maxZ - z0);
		if (minX > maxX || minZ > maxZ) return;
		const uint32_t mask = (~0u << minX) & (~0u >> (31 - maxX));
		std::lock_guard<std::mutex> guard(m_sectionsMutex);
		for (auto layer = m_occupiedRows.lower_bound(minY); layer != m_occupiedRows.end() && layer->first <= maxY; ++layer)
			for (int z = minZ; z <= maxZ; ++z)
			{
				uint32_t row = layer->second[z] & mask;
				for (int x = minX; row && x <= maxX; ++x)
					if (row & (1u << x))
					{
						out.emplace_back(x0 + x, layer->first, z0 + z);
						row &= ~(1u << x);
					}
			}
	}

	BlockChunk* BlockRegion::CreateNewChunk(int32_t chunkID)
	{
		auto* chunk = new BlockChunk(chunkID, this);
		if (!IsLocked() && m_pBlockWorld->GetLightGrid().CalculatesLight() && m_pBlockWorld->GetLightGrid().IsChunkColumnLoaded(
			m_regionX * 32 + chunk->m_chunkId_rs.x, m_regionZ * 32 + chunk->m_chunkId_rs.z))
			chunk->SetLightingInitialized(true);
		m_chunks.emplace(chunkID, chunk);
		sectionInsertions.fetch_add(1, std::memory_order_release);
		auto& sections = m_columnSections[chunkID & 1023];
		const int16_t section = static_cast<int16_t>(chunkID >> 10);
		sections.insert(std::lower_bound(sections.begin(), sections.end(), section), section);
		return chunk;
	}

	BlockChunk* BlockRegion::GetChunk(int32_t packedChunkID, bool createIfNotExist)
	{
		// Tessellation and lighting repeatedly sample the same neighboring sections.
		// Published section pointers live until region unload or DeleteAllBlocks,
		// both under the world writer lock. Misses must observe concurrent insertions.
		struct Entry { uint64_t generation; int32_t key; BlockChunk* chunk; uint64_t insertions; };
		static thread_local std::array<Entry, 64> cache{};
		const uint32_t key = static_cast<uint32_t>(packedChunkID);
		auto& cached = cache[(key ^ (key >> 5) ^ ((key >> 10) * 7u)) & 63];
		if (cached.generation == m_sectionCacheGeneration && cached.key == packedChunkID)
		{
			if (cached.chunk) return cached.chunk;
			if (!createIfNotExist && cached.insertions == sectionInsertions.load(std::memory_order_acquire)) return nullptr;
		}
		std::lock_guard<std::mutex> guard(m_sectionsMutex);
		auto it = m_chunks.find(packedChunkID);
		BlockChunk* chunk;
		if (it != m_chunks.end()) chunk = it->second;
		else if (createIfNotExist && BlockConfig::IsSectionY(static_cast<int16_t>(packedChunkID >> 10)))
			chunk = CreateNewChunk(packedChunkID);
		else
		{
			cached = {m_sectionCacheGeneration, packedChunkID, nullptr, sectionInsertions.load(std::memory_order_relaxed)};
			return nullptr;
		}
		cached = {m_sectionCacheGeneration, packedChunkID, chunk, 0};
		return chunk;
	}

	void BlockRegion::SetChunkDirty(int32_t packedChunkID, bool isDirty)
	{
		if (!IsLocked())
		{
			if (isDirty) ++m_distantRevisions[((packedChunkID & 31) >> 2) + (((packedChunkID >> 5) & 31) >> 2) * 8];
			BlockChunk* pChunk = GetChunk(packedChunkID, false);
			if (pChunk)
				pChunk->SetDirty(isDirty);
		}
	}

	void BlockRegion::SetChunkDirtyByNeighbor(int32_t packedChunkID)
	{
		if (!IsLocked())
		{
			BlockChunk* pChunk = GetChunk(packedChunkID, false);
			if (pChunk)
				pChunk->SetDirtyByNeighbor();
		}
	}

	void BlockRegion::SetChunkLightDirty(int32_t packedChunkID)
	{
		if (!IsLocked())
		{
			BlockChunk* pChunk = GetChunk(packedChunkID, false);
			if (pChunk)
			{
				pChunk->SetLightDirty();
				if (m_pBlockWorld->IsSaveLightMap()) SetModified(true, false);
			}
		}
	}

	Block* BlockRegion::GetBlock(int32_t chunkId, Uint16x3& blockID_r)
	{
		BlockChunk * pChunk = GetChunk(chunkId, false);
		return (pChunk) ? pChunk->GetBlock(CalcPackedBlockID(blockID_r)) : NULL;
	}

	Block* BlockRegion::GetBlock(uint16_t x_rs, int32_t y_rs, uint16_t z_rs)
	{
		if (!m_pBlockWorld->IsBuildableY(y_rs)) return nullptr;
		Uint16x3 blockId_rs(x_rs, y_rs, z_rs);
		int32_t packedChunkId_rs = CalcPackedChunkID(x_rs, y_rs, z_rs);
		return GetBlock(packedChunkId_rs, blockId_rs);
	}

	bool BlockRegion::SetBlockToAir(int32_t packedChunkId_rs, Uint16x3& blockId_r)
	{
		BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
		if (pChunk)
		{
			return pChunk->SetBlockToAir(blockId_r);
		}
		return false;
	}

	void BlockRegion::SetChunksDirtyByBlockTemplate(uint16_t templateId)
	{
        for(auto& revision:m_distantRevisions) ++revision;
		for (auto& entry : m_chunks)
		{
			BlockChunk* pChunk = entry.second;
			if (pChunk)
			{
				pChunk->refreshBlockVisible(templateId);
			}
		}
	}

	void BlockRegion::LoadBlockAsync(uint16_t x_rs, int32_t y_rs, uint16_t z_rs, uint16_t blockId, uint32_t userData)
	{
		if (!m_pBlockWorld->IsBuildableY(y_rs)) return;
		if (IsRegionWriteOwner() && !m_loadFailed && !m_loading && !m_nEventAsyncLoadWorldFinished)
		{
			auto chunkId = CalcPackedChunkID(x_rs, y_rs, z_rs);
			BlockChunk* pChunk = GetChunk(chunkId, true);
			if (pChunk)
			{
				BlockTemplate* pTemplate = GetBlockWorld()->GetBlockTemplate(blockId);
				if (pTemplate)
				{
					auto nIndex = CalcPackedBlockID(x_rs, y_rs, z_rs);
					pChunk->LoadBlock(nIndex, pTemplate);
					pChunk->SetBlockData(nIndex, userData);
				}
				else
				{
					Uint16x3 blockId_rs(x_rs, y_rs, z_rs);
					pChunk->SetBlockToAir(blockId_rs);
				}
				pChunk->SetDirty(true);
                ++m_distantRevisions[(x_rs >> 6) + (z_rs >> 6)*8];
			}
		}
	}

	void BlockRegion::SetBlockTemplateByIndex(uint16_t blockX_rs, int32_t blockY_rs, uint16_t blockZ_rs, BlockTemplate* pTemplate)
	{
		if (IsLocked())
			return;
#ifdef _DEBUG
		/*if (! m_pBlockWorld->GetReadWriteLock().HasWriterLock())
		{
			OUTPUT_LOG("error: writer lock is not acquired when calling block writing functions\n");
			return;
		}*/
#endif
		if (!m_pBlockWorld->IsBuildableY(blockY_rs))
		{
			OUTPUT_LOG("warn: SetBlockTemplateByIndex y is %d which is too big.\n", blockY_rs);
			return;
		}

		bool bLightSuspended = m_pBlockWorld->IsLightUpdateSuspended();

		int32_t packedChunkId_rs = CalcPackedChunkID(blockX_rs, blockY_rs, blockZ_rs);
		Uint16x3 blockId_rs(blockX_rs, blockY_rs, blockZ_rs);
		if (pTemplate == nullptr)
		{
			if (SetBlockToAir(packedChunkId_rs, blockId_rs))
			{
				//if(!bLightSuspended)
				{
					SetModified();
					SetChunkDirty(packedChunkId_rs, true);
					CheckNeighborChunkDirty(blockId_rs);
					UpdateBlockHeightMap(blockId_rs, true, false);

					blockId_rs.x += m_minBlockId_ws.x;
					blockId_rs.z += m_minBlockId_ws.z;

					m_pBlockWorld->SetLightBlockDirty(blockId_rs, false);
					m_pBlockWorld->SetLightBlockDirty(blockId_rs, true);
					m_pBlockWorld->DeselectBlock(blockId_rs.x, blockId_rs.y, blockId_rs.z);
				}
			}
		}
		else
		{
			bool createIfNotExist = (pTemplate != nullptr);
			BlockChunk* pChunk = GetChunk(packedChunkId_rs, createIfNotExist);
			if (pChunk)
			{
				uint16 nBlockIndex = CalcPackedBlockID(blockId_rs);
				BlockTemplate* pPrevBlockTemplate = pChunk->GetBlockTemplate(nBlockIndex);
				if (pPrevBlockTemplate != pTemplate)
				{
					bool prevIsLight = false;
					if (pPrevBlockTemplate)
						prevIsLight = pPrevBlockTemplate->IsMatchAttribute(BlockTemplate::batt_light);
					bool curIsLight = pTemplate->IsMatchAttribute(BlockTemplate::batt_light);

					pChunk->SetBlock(nBlockIndex, pTemplate, 0);
					SetModified();
					SetChunkDirty(packedChunkId_rs, true);
					CheckNeighborChunkDirty(blockId_rs);
					UpdateBlockHeightMap(blockId_rs, pPrevBlockTemplate && !pPrevBlockTemplate->IsTransparent() && pTemplate->IsTransparent(), pTemplate->IsTransparent());

					//add/remove to/from light table.
					if (prevIsLight && !curIsLight)
					{
						pChunk->RemoveLight(blockId_rs);
					}
					else if (!prevIsLight && curIsLight)
					{
						pChunk->AddLight(blockId_rs);
					}

					blockId_rs.x += m_minBlockId_ws.x;
					blockId_rs.z += m_minBlockId_ws.z;

					if (!bLightSuspended)
					{
						if (curIsLight)
						{
							m_pBlockWorld->SetLightBlockDirty(blockId_rs, false);
						}
						else
						{
							m_pBlockWorld->SetLightBlockDirty(blockId_rs, false);
							if (!(pPrevBlockTemplate && pPrevBlockTemplate->IsMatchAttribute(BlockTemplate::batt_solid) && pTemplate->IsMatchAttribute(BlockTemplate::batt_solid)))
							{
								// update sun light 
								m_pBlockWorld->SetLightBlockDirty(blockId_rs, true);
							}
						}
					}
				}
			}
		}
	}

	void BlockRegion::RefreshBlockTemplateByIndex(uint16_t blockX_rs, int32_t blockY_rs, uint16_t blockZ_rs, BlockTemplate* pTemplate)
	{
		if (IsLocked())
			return;

		if (!m_pBlockWorld->IsBuildableY(blockY_rs))
		{
			OUTPUT_LOG("warn: SetBlockTemplateByIndex y is %d which is too big.\n", blockY_rs);
			return;
		}

		bool bLightSuspended = m_pBlockWorld->IsLightUpdateSuspended();

		int32_t packedChunkId_rs = CalcPackedChunkID(blockX_rs, blockY_rs, blockZ_rs);
		Uint16x3 blockId_rs(blockX_rs, blockY_rs, blockZ_rs);

		//on remove
		SetModified();
		SetChunkDirty(packedChunkId_rs, true);
		CheckNeighborChunkDirty(blockId_rs);
		UpdateBlockHeightMap(blockId_rs, true, false);

		blockId_rs.x += m_minBlockId_ws.x;
		blockId_rs.z += m_minBlockId_ws.z;

		m_pBlockWorld->SetLightBlockDirty(blockId_rs, false);
		m_pBlockWorld->SetLightBlockDirty(blockId_rs, true);
		m_pBlockWorld->DeselectBlock(blockId_rs.x, blockId_rs.y, blockId_rs.z);

		//reset blockId_rs
		blockId_rs.x -= m_minBlockId_ws.x;
		blockId_rs.z -= m_minBlockId_ws.z;

		//on add
		BlockChunk* pChunk = GetChunk(packedChunkId_rs, false);
		if (pChunk)
		{
			uint16 nBlockIndex = CalcPackedBlockID(blockId_rs);
			BlockTemplate* pPrevBlockTemplate = pChunk->GetBlockTemplate(nBlockIndex);
			bool prevIsLight = false;
			if (pPrevBlockTemplate)
				prevIsLight = pPrevBlockTemplate->IsMatchAttribute(BlockTemplate::batt_light);
			bool curIsLight = pTemplate->IsMatchAttribute(BlockTemplate::batt_light);


			SetModified();
			SetChunkDirty(packedChunkId_rs, true);
			CheckNeighborChunkDirty(blockId_rs);
			UpdateBlockHeightMap(blockId_rs, pPrevBlockTemplate && !pPrevBlockTemplate->IsTransparent() && pTemplate->IsTransparent(), pTemplate->IsTransparent());

			//add/remove to/from light table.
			if (prevIsLight && !curIsLight)
			{
				pChunk->RemoveLight(blockId_rs);
			}
			else if (!prevIsLight && curIsLight)
			{
				pChunk->AddLight(blockId_rs);
			}

			blockId_rs.x += m_minBlockId_ws.x;
			blockId_rs.z += m_minBlockId_ws.z;

			if (!bLightSuspended)
			{
				if (curIsLight)
				{
					m_pBlockWorld->SetLightBlockDirty(blockId_rs, false);
				}
				else
				{
					m_pBlockWorld->SetLightBlockDirty(blockId_rs, false);
					if (!(pPrevBlockTemplate && pPrevBlockTemplate->IsMatchAttribute(BlockTemplate::batt_solid) && pTemplate->IsMatchAttribute(BlockTemplate::batt_solid)))
					{
						// update sun light 
						m_pBlockWorld->SetLightBlockDirty(blockId_rs, true);
					}
				}
			}
		}
	}

	bool BlockRegion::IntersectBlock(int16_t x, int32_t y, int16_t z, uint32_t filter)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return false;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			Block* pBlock = GetBlock(chunkId, blockId);

			if (pBlock)
			{
				uint16_t templateId = pBlock->GetTemplateId();
				templateId &= 0xffff;

				const BlockTemplate* temp = m_pBlockWorld->GetBlockTemplate(templateId);
				if (temp && (temp->GetAttFlag() & filter) > 0)
					return true;
			}
		}
		return false;
	}

	uint32_t BlockRegion::GetBlockTemplateIdByIndex(int16_t x, int32_t y, int16_t z)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return 0;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			Block* pBlock = GetBlock(chunkId, blockId);
			return (pBlock == nullptr) ? 0 : pBlock->GetTemplate()->GetID();
		}
		else
		{

			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			Block* pBlock = GetBlock(chunkId, blockId);
			Block* pBlock1 = GetBlock(chunkId, blockId);
			// This is safe in 99.99% times, we will fetch 2 times, just in case the other thread is assigning the integer
			if (pBlock1 == pBlock)
				return (pBlock == nullptr) ? 0 : pBlock->GetTemplate()->GetID();
		}
		return 0;
	}

	BlockTemplate* BlockRegion::GetBlockTemplateByIndex(int16_t x, int32_t y, int16_t z)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return nullptr;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			Block* pBlock = GetBlock(chunkId, blockId);
			if (pBlock)
				return pBlock->GetTemplate();
		}
		else
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			// This is safe in 99.99% times, we will fetch 2 times, just in case the other thread is assigning the integer
			Block* pBlock = GetBlock(chunkId, blockId);
			Block* pBlock1 = GetBlock(chunkId, blockId);
			if (pBlock1 == pBlock && pBlock)
				return pBlock->GetTemplate();
		}
		return nullptr;
	}

	void BlockRegion::SetBlockUserDataByIndex(int16_t x, int32_t y, int16_t z, uint32_t data)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			BlockChunk* pChunk = GetChunk(chunkId, false);
			if (pChunk)
			{
				uint16 nBlockIndex = CalcPackedBlockID(x, y, z);
				pChunk->SetBlockData(nBlockIndex, data);
				++m_distantRevisions[(x >> 6) + (z >> 6) * 8];
				if (data > UINT16_MAX) m_extendedFormat = true;
				SetModified();
				BlockTemplate* pTemplate = pChunk->GetBlockTemplate(nBlockIndex);
				if (pTemplate && pTemplate->IsMatchAttribute(BlockTemplate::batt_cubeModel))
					SetChunkDirty(chunkId, true);
			}
		}
	}

	uint32_t BlockRegion::GetBlockUserDataByIndex(int16_t x, int32_t y, int16_t z)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return 0;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			Block* pBlock = GetBlock(chunkId, blockId);
			if (pBlock != nullptr)
				return pBlock->GetUserData();
		}
		return 0;
	}

	bool BlockRegion::SetBlockMaterial(uint16_t x, int32_t y, uint16_t z, int16_t nFaceId, int32_t nMaterial)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return false;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			BlockChunk* pChunk = GetChunk(chunkId, false);
			if (pChunk)
			{
				uint16 nBlockIndex = CalcPackedBlockID(x, y, z);
				pChunk->ApplyBlockMaterial(nBlockIndex, nFaceId, nMaterial);
				SetModified();
				SetChunkDirty(chunkId, true);
			}
		}
		return false;
	}


	int32_t BlockRegion::GetBlockMaterial(uint16_t x, int32_t y, uint16_t z, int16_t nFaceId)
	{
		if (!m_pBlockWorld->IsBuildableY(y)) return -1;
		if (!IsLocked())
		{
			Uint16x3 blockId(x, y, z);
			int32_t chunkId = CalcPackedChunkID(x, y, z);
			BlockChunk* pChunk = GetChunk(chunkId, false);
			if (pChunk)
			{
				uint16 nBlockIndex = CalcPackedBlockID(x, y, z);
				return pChunk->GetBlockFaceMaterial(nBlockIndex, nFaceId);
			}
		}
		return -1;
	}

	const ChunkMaxHeight* BlockRegion::GetHighestBlock(uint16_t x, uint16_t z) const
	{
		static const ChunkMaxHeight empty;
		const auto& column = m_heightColumns[PackChunkColumnIndex(x >> 4, z >> 4)];
		return column ? &(*column)[(z & 15) * 16 + (x & 15)] : &empty;
	}

	ChunkMaxHeight& BlockRegion::WritableHeight(uint16_t x, uint16_t z)
	{
		auto& column = m_heightColumns[PackChunkColumnIndex(x >> 4, z >> 4)];
		if (!column)
		{
			column.reset(new HeightColumn());
			m_nTotalBytes = 0;
		}
		return (*column)[(z & 15) * 16 + (x & 15)];
	}

	void BlockRegion::SetColumnHeight(uint16_t x, uint16_t z, const ChunkMaxHeight& height)
	{
		auto previous = *GetHighestBlock(x, z);
		if (previous.m_nSolidHeight == height.m_nSolidHeight && previous.m_nMaxHeight == height.m_nMaxHeight) return;
		WritableHeight(x, z) = height;
		if (previous.m_nSolidHeight != height.m_nSolidHeight)
			m_pBlockWorld->NotifyBlockHeightMapChanged(m_minBlockId_ws.x + x, m_minBlockId_ws.z + z, previous);
	}


	void BlockRegion::GetBlocksInChunk(uint16_t chunkX_ws, uint16_t chunkZ_ws, uint32_t verticalSectionFilter, uint32_t matchtype, const luabind::adl::object& luaTable, int32_t& blockCount)
	{
		if (IsLocked())
			return;
		luabind::adl::object xTable = luaTable["x"];
		luabind::adl::object yTable = luaTable["y"];
		luabind::adl::object zTable = luaTable["z"];
		luabind::adl::object templateTable = luaTable["tempId"];
		luabind::adl::object dataTable = luaTable["data"];

		uint16_t chunkX_rs = chunkX_ws & 0x1f;
		uint16_t chunkZ_rs = chunkZ_ws & 0x1f;

		uint16_t startBlockIdX_ws = chunkX_ws << 4;
		uint16_t startBlockIdZ_ws = chunkZ_ws << 4;

		for (uint16_t y = 0; y < 16; y++)
		{
			if ((verticalSectionFilter & (1 << y)) != 0)
			{
				uint16_t startBlockIdY_ws = y << 4;
				int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, y, chunkZ_rs);
				BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
				if (pChunk)
				{
					uint32_t nCount = pChunk->m_blockIndices.size();
					for (uint32_t i = 0; i < nCount; i++)
					{
						int32_t blockIdx = pChunk->m_blockIndices[i];
						if (blockIdx >= 0)
						{
							Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
							if (curBlock.GetTemplate() && curBlock.GetTemplate()->IsMatchAttribute(matchtype))
							{
								uint16_t rx, ry, rz;
								UnpackBlockIndex(i, rx, ry, rz);
								blockCount++;
								xTable[blockCount] = (int32_t)rx + startBlockIdX_ws;
								yTable[blockCount] = (int32_t)ry + startBlockIdY_ws;
								zTable[blockCount] = (int32_t)rz + startBlockIdZ_ws;
								templateTable[blockCount] = curBlock.GetTemplateId();
								dataTable[blockCount] = curBlock.GetUserData();
							}
						}
					}
				}
			}
		}
	}

	void BlockRegion::GetBlocksInChunk(uint16_t chunkX_ws, uint16_t chunkZ_ws, int16_t startChunkY, int16_t endChunkY,
		uint32_t matchtype, const luabind::adl::object& luaTable, int32_t& blockCount)
	{
		if (IsLocked())
			return;
		luabind::adl::object xTable = luaTable["x"];
		luabind::adl::object yTable = luaTable["y"];
		luabind::adl::object zTable = luaTable["z"];
		luabind::adl::object templateTable = luaTable["tempId"];
		luabind::adl::object dataTable = luaTable["data"];

		uint16_t chunkX_rs = chunkX_ws & 0x1f;
		uint16_t chunkZ_rs = chunkZ_ws & 0x1f;

		uint16_t startBlockIdX_ws = chunkX_ws << 4;
		uint16_t startBlockIdZ_ws = chunkZ_ws << 4;

		for (int y : GetColumnSections(chunkX_rs, chunkZ_rs))
		{
			if (y < startChunkY || y > endChunkY) continue;
			int startBlockIdY_ws = y * 16;
			int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, y, chunkZ_rs);
			BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
			if (pChunk)
			{
				uint32_t nCount = pChunk->m_blockIndices.size();
				for (uint32_t i = 0; i < nCount; i++)
				{
					int32_t blockIdx = pChunk->m_blockIndices[i];
					if (blockIdx >= 0)
					{
						Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
						if (curBlock.GetTemplate() && curBlock.GetTemplate()->IsMatchAttribute(matchtype))
						{
							uint16_t rx, ry, rz;
							UnpackBlockIndex(i, rx, ry, rz);
							blockCount++;
							xTable[blockCount] = (int32_t)rx + startBlockIdX_ws;
							yTable[blockCount] = (int32_t)ry + startBlockIdY_ws;
							zTable[blockCount] = (int32_t)rz + startBlockIdZ_ws;
							templateTable[blockCount] = curBlock.GetTemplateId();
							dataTable[blockCount] = curBlock.GetUserData();
						}
					}
				}
			}
		}
	}


	bool BlockRegion::RefreshAllLightsInColumn(uint16_t chunkX_ws, uint16_t chunkZ_ws)
	{
		if (IsLocked())
			return false;
		uint16_t chunkX_rs = chunkX_ws - m_minChunkId_ws.x;
		uint16_t chunkZ_rs = chunkZ_ws - m_minChunkId_ws.z;

		bool needsLighting = false;
		LightInputs inputs;
		Uint16x3 curBlock;
		for (int y : GetColumnSections(chunkX_rs, chunkZ_rs))
		{
			int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, y, chunkZ_rs);
			BlockChunk* pChunk = GetChunk(packedChunkId_rs, false);
			auto saved = m_savedLightInputs.find(packedChunkId_rs);
			if (saved != m_savedLightInputs.end() && m_pBlockWorld->GetLightGrid().CalculatesLight())
			{
				// The scheduler has now loaded the neighboring columns needed to
				// verify the border section, independent of region arrival order.
				if (pChunk && GetLightInputHash(*pChunk, inputs) != saved->second)
					pChunk->ClearAllLight();
				m_savedLightInputs.erase(saved);
			}
			if (pChunk && !pChunk->IsLightingInitialized())
			{
				needsLighting = true;
				uint16_t cx_min = chunkX_rs << 4;
				int cy_min = y * 16;
				uint16_t cz_min = chunkZ_rs << 4;

				std::set<uint16_t>::iterator itCur, itEnd = pChunk->m_lightBlockIndices.end();
				for (itCur = pChunk->m_lightBlockIndices.begin(); itCur != itEnd; itCur++)
				{
					uint16_t nLightIndex = (*itCur);
					uint16_t cx, cy, cz;
					UnpackBlockIndex(nLightIndex, cx, cy, cz);

					cx += cx_min;
					cy += cy_min;
					cz += cz_min;
					curBlock.x = cx + m_minBlockId_ws.x;
					curBlock.y = cy;
					curBlock.z = cz + m_minBlockId_ws.z;

					m_pBlockWorld->SetLightBlockDirty(curBlock, false);
				}
			}
		}
		return needsLighting;
	}

	void BlockRegion::CheckNeighborChunkDirty(Uint16x3& blockId_rs)
	{
#ifdef USE_STRICT_CHECKING
		int16_t blockX_cs = blockId_rs.x & 0xf;
		int16_t blockY_cs = blockId_rs.y & 0xf;
		int16_t blockZ_cs = blockId_rs.z & 0xf;

		uint16_t maxChunkBlockId = BlockConfig::g_chunkBlockDim - 1;
		uint16_t maxRegionBlockId = BlockConfig::g_regionBlockDimX - 1;

		//non-boundary block
		if (blockX_cs != 0 && blockX_cs != maxChunkBlockId && blockY_cs != 0 && blockY_cs != maxChunkBlockId
			&& blockZ_cs != 0 && blockZ_cs != maxChunkBlockId)
			return;
		int32_t BlockX_ws = blockId_rs.x + m_minBlockId_ws.x;
		int32_t BlockY_ws = blockId_rs.y;
		int32_t BlockZ_ws = blockId_rs.z + m_minBlockId_ws.z;
		Uint16x3 ChunkId_ws(BlockX_ws >> 4, BlockY_ws >> 4, BlockZ_ws >> 4);

		Uint16x3 dirtyChunks[8];
		int nDirtyCount = 0;
		const Int16x3* neighborOfsTable = BlockCommon::NeighborOfsTable;
		for (int i = 1; i <= 26; ++i)
		{
			const Int16x3& vDelta = neighborOfsTable[i];
			Uint16x3 curBlockId_ws(BlockX_ws + vDelta.x, BlockY_ws + vDelta.y, BlockZ_ws + vDelta.z);
			Uint16x3 curChunkId_ws(curBlockId_ws.x >> 4, curBlockId_ws.y >> 4, curBlockId_ws.z >> 4);
			if (curChunkId_ws != ChunkId_ws)
			{
				bool bHasUpdated = false;
				for (int nCount = 0; nCount < nDirtyCount; ++nCount)
				{
					if (dirtyChunks[nCount] == curChunkId_ws)
					{
						bHasUpdated = true;
						break;
					}
				}
				if (!bHasUpdated)
				{
					if (nDirtyCount < 8) {
						dirtyChunks[nDirtyCount] = curBlockId_ws;
						nDirtyCount++;
					}
					SetNeighborChunkDirty(curChunkId_ws);
				}
			}
		}
#else
		uint16_t blockX_cs = blockId_rs.x & 0xf;
		uint16_t blockY_cs = blockId_rs.y & 0xf;
		uint16_t blockZ_cs = blockId_rs.z & 0xf;

		uint16_t maxChunkBlockId = BlockConfig::g_chunkBlockDim - 1;
		uint16_t maxRegionBlockId = BlockConfig::g_regionBlockDimX - 1;

		//non-boundary block
		if (blockX_cs != 0 && blockX_cs != maxChunkBlockId && blockY_cs != 0 && blockY_cs != maxChunkBlockId
			&& blockZ_cs != 0 && blockZ_cs != maxChunkBlockId)
			return;

		int32_t chunkIdX_ws = (blockId_rs.x >> 4) + m_minChunkId_ws.x;
		int32_t chunkIdY_ws = (blockId_rs.y >> 4);
		int32_t chunkIdZ_ws = (blockId_rs.z >> 4) + m_minChunkId_ws.z;

		int32_t neighborChunkX_ws = chunkIdX_ws;
		if (blockX_cs == 0)
			neighborChunkX_ws -= 1;
		else if (blockX_cs == maxChunkBlockId)
			neighborChunkX_ws += 1;

		if (neighborChunkX_ws < 0)
			neighborChunkX_ws = 0;
		if (neighborChunkX_ws > 0xfffe)
			neighborChunkX_ws = 0xfffe;

		int32_t neighborChunkZ_ws = chunkIdZ_ws;
		if (blockZ_cs == 0)
			neighborChunkZ_ws -= 1;
		else if (blockZ_cs == maxChunkBlockId)
			neighborChunkZ_ws += 1;

		if (neighborChunkZ_ws < 0)
			neighborChunkZ_ws = 0;
		if (neighborChunkZ_ws > 0xfffe)
			neighborChunkZ_ws = 0xfffe;

		int32_t neighborChunkY_ws = chunkIdY_ws;
		if (blockY_cs == 0)
			neighborChunkY_ws -= 1;
		if (blockY_cs == maxChunkBlockId)
			neighborChunkY_ws += 1;

		if (neighborChunkY_ws < BlockConfig::MinSectionY)
			neighborChunkY_ws = BlockConfig::MinSectionY;
		if (neighborChunkY_ws > BlockConfig::MaxSectionY)
			neighborChunkY_ws = BlockConfig::MaxSectionY;

		Uint16x3 curNeighbor_ws;

		if (neighborChunkX_ws != chunkIdX_ws)
		{
			if (neighborChunkY_ws != chunkIdY_ws)
			{
				if (neighborChunkZ_ws != chunkIdZ_ws)
				{
					// xyz
					curNeighbor_ws.x = (uint16_t)neighborChunkX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)neighborChunkY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)neighborChunkZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
				else
				{
					//xy
					curNeighbor_ws.x = (uint16_t)neighborChunkX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)neighborChunkY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)neighborChunkX_ws;
					curNeighbor_ws.y = (uint16_t)neighborChunkY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
			}
			else
			{
				if (neighborChunkZ_ws != chunkIdZ_ws)
				{
					//xz
					curNeighbor_ws.x = (uint16_t)neighborChunkX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)neighborChunkZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)neighborChunkX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)neighborChunkZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
				else
				{
					//x
					curNeighbor_ws.x = (uint16_t)neighborChunkX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
			}

		}
		else
		{
			if (neighborChunkY_ws != chunkIdY_ws)
			{
				if (neighborChunkZ_ws != chunkIdZ_ws)
				{
					// yz
					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)neighborChunkY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)neighborChunkZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);

					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)neighborChunkY_ws;
					curNeighbor_ws.z = (uint16_t)neighborChunkZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
				else
				{
					//y
					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)neighborChunkY_ws;
					curNeighbor_ws.z = (uint16_t)chunkIdZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
			}
			else
			{
				if (neighborChunkZ_ws != chunkIdZ_ws)
				{
					//z
					curNeighbor_ws.x = (uint16_t)chunkIdX_ws;
					curNeighbor_ws.y = (uint16_t)chunkIdY_ws;
					curNeighbor_ws.z = (uint16_t)neighborChunkZ_ws;
					SetNeighborChunkDirty(curNeighbor_ws);
				}
			}
		}
#endif
	}

	void BlockRegion::SetNeighborChunkDirty(Uint16x3& neighborChunkId_ws)
	{
		if (neighborChunkId_ws.x >= m_minChunkId_ws.x
			&& neighborChunkId_ws.x < (m_minChunkId_ws.x + BlockConfig::g_regionChunkDimX)
			&& neighborChunkId_ws.z >= m_minChunkId_ws.z
			&& neighborChunkId_ws.z < (m_minChunkId_ws.z + BlockConfig::g_regionChunkDimZ))
		{
			Uint16x3 chunkId_rs;
			chunkId_rs.x = neighborChunkId_ws.x & 0x1f;
			chunkId_rs.y = neighborChunkId_ws.y;
			chunkId_rs.z = neighborChunkId_ws.z & 0x1f;

			int32_t packChunkId_rs = PackChunkIndex(chunkId_rs);
			SetChunkDirtyByNeighbor(packChunkId_rs);
		}
		else
		{
			m_pBlockWorld->SetChunkDirty(neighborChunkId_ws, true);
		}
	}

	void BlockRegion::UpdateBlockHeightMap(Uint16x3& blockId_rs, bool isRemove, bool isTransparent)
	{
		ChunkMaxHeight& blockHeight = WritableHeight(blockId_rs.x, blockId_rs.z);
		ChunkMaxHeight prevHeight = blockHeight;

		if (isRemove)
		{
			if (blockId_rs.y >= blockHeight.GetMaxSolidHeight())
			{
				uint16_t chunkX_rs = blockId_rs.x >> 4;
				const auto& sections = GetColumnSections(chunkX_rs, blockId_rs.z >> 4);
				uint16_t chunkZ_rs = blockId_rs.z >> 4;

				Uint16x3 curBlockId_cs;
				curBlockId_cs.x = blockId_rs.x & 0xf;
				curBlockId_cs.z = blockId_rs.z & 0xf;

				blockHeight.ClearHeight();
				//find highest block below current block
				for (auto it = sections.rbegin(); it != sections.rend(); ++it)
				{
					const int y = *it;
					int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, y, chunkZ_rs);
					BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
					if (pChunk)
					{
						for (int cy = BlockConfig::g_chunkBlockDim - 1; cy >= 0; cy--)
						{
							curBlockId_cs.y = cy;
							uint16_t packedBlockId_cs = PackBlockId(curBlockId_cs.x, curBlockId_cs.y, curBlockId_cs.z);
							int32_t blockIdx = pChunk->m_blockIndices[packedBlockId_cs];
							if (blockIdx >= 0)
							{
								Block& block = pChunk->GetBlockByIndex(blockIdx);
								int16_t wy = y * BlockConfig::g_chunkBlockDim + cy;
								if (!(block.GetTemplate()->IsTransparent()))
								{
									blockHeight.AddBlockHeight(wy, false);
									m_pBlockWorld->NotifyBlockHeightMapChanged(blockId_rs.x + m_minBlockId_ws.x, blockId_rs.z + m_minBlockId_ws.z, prevHeight);
									return;
								}
								else
								{
									blockHeight.AddBlockHeight(wy, true);
								}
							}
						}
					}
				}
				m_pBlockWorld->NotifyBlockHeightMapChanged(blockId_rs.x + m_minBlockId_ws.x, blockId_rs.z + m_minBlockId_ws.z, prevHeight);
			}
		}
		else
		{
			if (BlockConfig::IsBlockY(blockId_rs.y))
			{
				blockHeight.AddBlockHeight(blockId_rs.y, isTransparent);
				m_pBlockWorld->NotifyBlockHeightMapChanged(blockId_rs.x + m_minBlockId_ws.x, blockId_rs.z + m_minBlockId_ws.z, prevHeight);
			}
		}
	}


	uint64_t BlockRegion::GetLightInputHash(BlockChunk& section, LightInputs& inputs)
	{
		constexpr uint64_t seed = 14695981039346656037ull;
		auto mix = [](uint64_t hash, uint64_t value) { return (hash ^ value) * 1099511628211ull; };
		uint64_t hash = mix(seed, m_pBlockWorld->GetLightGrid().GetSkyHeight());
		const int sectionY = section.m_chunkId_rs.y;
		for (int dz = -1; dz <= 1; ++dz)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int x = m_regionX * 32 + section.m_chunkId_rs.x + dx;
				const int z = m_regionZ * 32 + section.m_chunkId_rs.z + dz;
				BlockRegion* region = x < 0 || z < 0 ? nullptr : ((x >> 5) == m_regionX && (z >> 5) == m_regionZ
					? this : m_pBlockWorld->GetRegion(x >> 5, z >> 5));
				if (!region || (region != this && region->IsLocked())) { hash = mix(hash, 0); continue; }
				const uint64_t key = (uint64_t(uint16_t(sectionY)) << 32) | (uint32_t(x) << 16) | z;
				auto sky = inputs.sky.emplace(key, seed);
				if (sky.second)
					for (int bz = 0; bz < 16; ++bz)
						for (int bx = 0; bx < 16; ++bx)
						{
							const int top = region->GetHighestBlock((x & 31) * 16 + bx, (z & 31) * 16 + bz)->GetMaxSolidHeight();
							// Heights outside the light's reach cast exactly the same shadow here.
							sky.first->second = mix(sky.first->second, uint16_t((std::max)(sectionY * 16 - 16, (std::min)(sectionY * 16 + 30, top))));
						}
				hash = mix(hash, sky.first->second);
				for (int y = sectionY - 1; y <= sectionY + 1; ++y)
				{
					auto* neighbor = region->GetChunk(PackChunkIndex(x & 31, y, z & 31), false);
					if (!neighbor || !neighbor->HasBlocks()) { hash = mix(hash, 0); continue; }
					auto geo = inputs.geometry.emplace(neighbor, seed);
					if (geo.second)
						for (int cell = 0; cell < 4096; ++cell)
						{
							auto* block = neighbor->GetBlockTemplate(cell);
							if (block) geo.first->second = mix(geo.first->second, (uint64_t(cell) << 16) | (block->GetLightOpacity() << 8) | block->GetLightValue());
						}
					hash = mix(hash, geo.first->second);
				}
			}
		return hash;
	}

	void BlockRegion::ValidateSavedLighting()
	{
		LightInputs inputs;
		const bool calculates = m_pBlockWorld->GetLightGrid().CalculatesLight();
		for (auto it = m_savedLightInputs.begin(); it != m_savedLightInputs.end();)
		{
			auto* chunk = GetChunk(it->first, false);
			if (chunk)
			{
				const auto pos = chunk->m_chunkId_rs;
				if (calculates && (pos.x == 0 || pos.x == 31 || pos.z == 0 || pos.z == 31)
					&& !m_pBlockWorld->DoChunksNearChunkExist((m_regionX * 32 + pos.x) * 16 + 8, 0, (m_regionZ * 32 + pos.z) * 16 + 8, 16))
				{
					++it;
					continue;
				}
				if (GetLightInputHash(*chunk, inputs) != it->second) chunk->ClearAllLight();
			}
			if (calculates) it = m_savedLightInputs.erase(it);
			else ++it;
		}
		if (!calculates)
		{
			// Headless worlds do not run a solver. Keep the original inputs so a
			// later edit cannot certify stale values when the server saves again.
			for (const auto& entry : m_chunks)
				if (entry.second->IsLightingInitialized() && !m_savedLightInputs.count(entry.first))
					m_savedLightInputs[entry.first] = GetLightInputHash(*entry.second, inputs);
		}
	}

	// Both paths write identical RAW headers and payloads. Every write
	// must be checked, including the header of an uncompressed region.
	template<class Sink>
	static bool WriteRegionData(const char* bytes, size_t size, bool extended, const Sink& write)
	{
		if (!bytes || !size || size > INT_MAX) return false;
		const uint32_t magic = 0x626c6f64;
		const uint16_t version = extended ? 0x0101 : 0x0100;
		const auto rawSize = static_cast<uint32_t>(size);
		std::unique_ptr<Bytef[]> compressed;
		uint32_t compressedSize = 0;
		if (size > 1024)
		{
			uLongf capacity = compressBound(rawSize);
			if (capacity > INT_MAX) return false;
			compressed.reset(new (std::nothrow) Bytef[capacity]);
			if (!compressed || compress2(compressed.get(), &capacity, reinterpret_cast<const Bytef*>(bytes),
				rawSize, Z_DEFAULT_COMPRESSION) != Z_OK) return false;
			compressedSize = static_cast<uint32_t>(capacity);
		}
		return write(&magic, sizeof(magic)) && write(&version, sizeof(version)) &&
			write(&rawSize, sizeof(rawSize)) && write(&compressedSize, sizeof(compressedSize)) &&
			(compressedSize ? write(compressed.get(), compressedSize) : write(bytes, rawSize));
	}

	bool RegionSaveSnapshot::Write(const std::string& physicalTempPath) const
	{
		// No engine file manager, live scene, or main-thread transaction
		// on this worker. The private file is published only after close.
		if (physicalTempPath.empty() || bytes.empty()) return false;
#ifdef _WIN32
#ifdef DEFAULT_FILE_ENCODING
		const auto* path = StringHelper::MultiByteToWideChar(physicalTempPath.c_str(), DEFAULT_FILE_ENCODING);
		HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
		HANDLE file = CreateFileA(physicalTempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
#endif
		if (file == INVALID_HANDLE_VALUE) return false;
		const bool written = WriteRegionData(bytes.data(), bytes.size(), extended, [file](const void* data, uint32_t n) {
			DWORD count = 0;
			return ::WriteFile(file, data, n, &count, nullptr) && count == n;
		});
		return CloseHandle(file) && written;
#else
		const int fd = ::open(physicalTempPath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd < 0) return false;
		const bool written = WriteRegionData(bytes.data(), bytes.size(), extended, [fd](const void* data, uint32_t n) {
			return ::write(fd, data, n) == static_cast<ssize_t>(n);
		});
		return ::close(fd) == 0 && written;
#endif
	}

	// No region or chunk pointers survive across frames. Even if the dirty
	// generation is unchanged, the underlying chunk map may have rehashed.
	struct RegionSaveCursor
	{
		using Clock = std::chrono::steady_clock;
		Clock::time_point deadline = (Clock::time_point::max)();
		CParaFile memFile;
		std::vector<uint32_t> keys;
		std::vector<std::pair<uint32_t, uint64_t>> lightRecords;
		std::unordered_map<uint32_t, std::unordered_map<uint32_t, std::vector<uint16_t>>> materials;
		size_t nextMaterial = 0, nextLight = 0, nextChunk = 0;
		uint32_t materialBytes = 0;
		bool extended = false, header = false, materialSizeWritten = false, chunks = false, done = false;

		bool BudgetExpired() const
		{
			return deadline != (Clock::time_point::max)() && Clock::now() >= deadline;
		}
	};

	bool BlockRegion::CaptureSaveSnapshot(RegionSaveSnapshot& out, std::shared_ptr<RegionSaveCursor>& cursor,
		std::chrono::steady_clock::time_point deadline)
	{
		if (IsLocked()) return false;
		Scoped_WriteLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
		if (IsLocked() || !IsModified()) return false;
		if (!cursor)
		{
			cursor = std::make_shared<RegionSaveCursor>();
			out.generation = GetSaveGeneration();
			out.source = DistantSource();
		}
		if (out.generation != GetSaveGeneration() || out.source != DistantSource()) return false;
		cursor->deadline = deadline;
		if (!SerializeForSave(*cursor)) return false;
		if (!cursor->done) return true;
		const auto* builder = static_cast<StringBuilder*>(cursor->memFile.GetHandlePtr());
		if (!builder || builder->empty() || builder->size() > INT_MAX) return false;
		// A memory file uses the NPL pool, so detach its bytes on this thread.
		out.bytes.reserve(builder->size());
		while (out.bytes.size() < builder->size())
		{
			const size_t pos = out.bytes.size();
			out.bytes.append(builder->c_str() + pos, (std::min)(builder->size() - pos, size_t(256 * 1024)));
			if (cursor->BudgetExpired()) return true;
		}
		out.filename = m_pBlockWorld->GetWorldInfo().GetBlockRegionFileName(m_regionX, m_regionZ, true);
		out.extended = cursor->extended;
		cursor.reset();
		return true;
	}

	bool BlockRegion::SavePrepared(const RegionSaveSnapshot& snapshot, const std::string& physicalTempPath)
	{
		if (IsLocked()) return false;
		Scoped_WriteLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
		if (IsLocked() || !IsModified() || snapshot.generation != GetSaveGeneration() ||
			snapshot.filename != m_pBlockWorld->GetWorldInfo().GetBlockRegionFileName(m_regionX, m_regionZ, true))
			return false;
		if (!CParaFile::MakeDirectoryFromFilePath(snapshot.filename.c_str())) return false;
		return PublishSave(physicalTempPath, snapshot.filename, snapshot.extended);
	}

	bool BlockRegion::PublishSave(const std::string& staging, const std::string& filename, bool extended)
	{
		if (!CParaFile::MoveFile(staging.c_str(), filename.c_str())) return false;
		CompleteSave(filename, extended);
		return true;
	}

	bool BlockRegion::AcceptPublishedSave(const RegionSaveSnapshot& snapshot)
	{
		Scoped_WriteLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
		if (IsLocked() || !IsModified() || snapshot.source != DistantSource() ||
			snapshot.filename != m_pBlockWorld->GetWorldInfo().GetBlockRegionFileName(m_regionX, m_regionZ, true))
			return false;
		// A later edit belongs to the next save. Never clear it or cache the
		// live surface under the older RAW's filename.
		if (snapshot.generation == GetSaveGeneration())
			CompleteSave(snapshot.filename, snapshot.extended);
		else
			GetBlockWorld()->OnSaveBlockRegion(m_regionX, m_regionZ);
		return true;
	}

	void BlockRegion::CompleteSave(const std::string& filename, bool extended)
	{
		m_extendedFormat = extended;
		SetModified(false);
		m_pBlockWorld->CacheDistantRegion(*this, filename);
		GetBlockWorld()->OnSaveBlockRegion(m_regionX, m_regionZ);
	}

	void BlockRegion::SaveToFile(const char* sFilename)
	{
		if (IsLocked()) return;
		Scoped_WriteLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
		if (IsLocked() || !IsModified()) return;
		const std::string filename = sFilename ? sFilename :
			m_pBlockWorld->GetWorldInfo().GetBlockRegionFileName(m_regionX, m_regionZ, true);
		const std::string staging = filename + ".writing";
		CParaFile file;
		RegionSaveCursor cursor;
		if (!file.CreateNewFile(staging.c_str(), true) || !SerializeForSave(cursor)) return;
		const auto* builder = static_cast<StringBuilder*>(cursor.memFile.GetHandlePtr());
		const bool written = WriteRegionData(builder->c_str(), builder->size(), cursor.extended, [&file](const void* data, uint32_t n) {
			return file.write(data, static_cast<int>(n)) == static_cast<int>(n);
		});
		cursor.memFile.close();
		if (file.CloseChecked() && written) PublishSave(staging, filename, cursor.extended);
	}

	bool BlockRegion::SerializeForSave(RegionSaveCursor& cursor)
	{
		if (cursor.done) return true;
		auto& memFile = cursor.memFile;
		auto& extended = cursor.extended;
		const uint32_t dataItemSize = sizeof(std::pair<uint16_t, uint16_t>);
		StringBuilder strBuilder(1024);
		if (!cursor.header)
		{
			if (!memFile.OpenFile("<memory>", false)) return false;
			cursor.keys.reserve(m_chunks.size());
			extended = m_extendedFormat;
			for (const auto& entry : m_chunks)
			{
				cursor.keys.push_back(entry.first);
				extended |= entry.first >= (16u << 10);
			}
			uint32_t regionId = (m_regionX << 16) + m_regionZ;
			memFile.WriteDWORD(regionId);

			DWORD data_mask = 0;
			data_mask |= ChunkDataMask_HasCustomData;
			memFile.WriteDWORD(dataItemSize | data_mask);

			{
				strBuilder.clear();
				if (CIntegerEncoder::IsSameIntegerBetter(m_chunkTimestamp))
				{
					memFile.WriteEncodedUInt(ChunkCustomDataType_TimeStamp_SameInteger);
					CIntegerEncoder::EncodeSameInteger(strBuilder, m_chunkTimestamp);
				}
				else
				{
					memFile.WriteEncodedUInt(ChunkCustomDataType_TimeStamp);
					CIntegerEncoder::EncodeIntArray(strBuilder, m_chunkTimestamp);
				}
				memFile.WriteEncodedUInt(strBuilder.size());
				memFile.write(&(strBuilder[0]), strBuilder.size());
			}
			{
				// TODO: biomes of each 512*512 chunk column. 
			}
			{
				// TODO: heightmap of each 512*512 chunk column. 
			}
			if(!GetTag().empty())
			{
				memFile.WriteEncodedUInt(ChunkCustomDataType_Tag);
				memFile.WriteEncodedUInt((int)GetTag().size());
				memFile.write(GetTag().c_str(), (int)GetTag().size());
			}
			memFile.WriteEncodedUInt(extended ? ChunkCustomDataType_ExtendedMaterials : ChunkCustomDataType_Materials);
			cursor.header = true;
		}
		// The length precedes the material records in both RAW formats.
		// Group by section across ticks, then emit and release one at a time.
		if (!cursor.materialSizeWritten)
		{
			const size_t indexBytes = extended ? sizeof(uint32_t) : sizeof(uint16_t);
			while (cursor.nextMaterial < cursor.keys.size())
			{
				if (cursor.BudgetExpired()) return true;
				const auto key = cursor.keys[cursor.nextMaterial++];
				auto it = m_chunks.find(key);
				if (it == m_chunks.end()) return false;
				const auto& materials = it->second->m_materialsKeyIdMap;
				if (materials.empty()) continue;
				auto& grouped = cursor.materials[key];
				cursor.materialBytes += indexBytes + sizeof(uint32_t);
				for (const auto& material : materials)
				{
					auto& keys = grouped[static_cast<uint32_t>(material.second)];
					if (keys.empty()) cursor.materialBytes += 2 * sizeof(uint32_t);
					keys.push_back(static_cast<uint16_t>(material.first));
					cursor.materialBytes += sizeof(uint16_t);
				}
			}
			memFile.WriteEncodedUInt(cursor.materialBytes);
			cursor.materialSizeWritten = true;
		}
		while (!cursor.materials.empty())
		{
			if (cursor.BudgetExpired()) return true;
			auto section = cursor.materials.begin();
			if (extended) memFile.WriteDWORD(section->first);
			else memFile.WriteWORD(static_cast<uint16_t>(section->first));
			memFile.WriteDWORD(static_cast<uint32_t>(section->second.size()));
			for (const auto& material : section->second)
			{
				memFile.WriteDWORD(material.first);
				memFile.WriteDWORD(static_cast<uint32_t>(material.second.size()));
				memFile.write(material.second.data(), material.second.size() * sizeof(uint16_t));
			}
			cursor.materials.erase(section);
		}

		// Geometry cache entries hold chunk pointers. Limit their lifetime
		// to one locked slice even when a neighboring region is unloaded.
		LightInputs lightInputs;
		if (!cursor.chunks)
		{
			if (!extended && m_pBlockWorld->IsSaveLightMap())
			{
				// Legacy readers skip length-prefixed region records. Keep their
				// original voxel and per-section lightmap representation intact.
				auto& records = cursor.lightRecords;
				while (cursor.nextLight < cursor.keys.size())
				{
					if (cursor.BudgetExpired()) return true;
					const auto key = cursor.keys[cursor.nextLight++];
					auto it = m_chunks.find(key);
					if (it == m_chunks.end()) return false;
					if (it->second->IsLightingInitialized())
						records.emplace_back(key, GetLightInputHash(*it->second, lightInputs));
				}
				memFile.WriteEncodedUInt(ChunkCustomDataType_LightInputs);
				memFile.WriteEncodedUInt(records.size() * 12);
				for (const auto& record : records)
				{
					memFile.WriteDWORD(record.first);
					memFile.WriteDWORD(static_cast<uint32_t>(record.second));
					memFile.WriteDWORD(static_cast<uint32_t>(record.second >> 32));
				}
			}
			memFile.WriteEncodedUInt(ChunkCustomDataType_ChunksData);
			cursor.chunks = true;
		}
		{
			std::vector<std::pair<uint16_t, uint16_t>> blockData;
			std::vector<std::pair<uint16_t, uint16_t>> blockMetaData;
			std::vector<uint8_t> blockLightMapData;
			std::map<uint16_t, std::vector<uint16_t> > blockIDToIndex;
			while (cursor.nextChunk < cursor.keys.size())
			{
				if (cursor.BudgetExpired()) return true;
				// first 32bits stores chunkid and data mask
				DWORD dwChunkID = cursor.keys[cursor.nextChunk++];
				auto it = m_chunks.find(dwChunkID);
				if (it == m_chunks.end()) return false;
				BlockChunk* pChunk = it->second;
				if (!pChunk) continue;
				// any bitwise field of ChunkDataMask
				DWORD dwChunkDataMask = 0;

				blockIDToIndex.clear();
				blockData.clear();
				std::vector<std::pair<uint16_t, uint32_t>> wideData;
				blockMetaData.clear();
				blockLightMapData.clear();

				// prepare and pre-process data into memory

				uint16_t sizeCount = (uint16_t)pChunk->m_blockIndices.size();
				for (uint16_t j = 0; j < sizeCount; j++)
				{
					int32_t blockIdx = pChunk->m_blockIndices[j];
					if (blockIdx > -1)
					{
						Block& block = pChunk->GetBlockByIndex(blockIdx);
						auto& block_indices = blockIDToIndex[block.GetTemplateId()];
						block_indices.push_back(j);

						if (extended && block.GetUserData() > 65535)
							wideData.emplace_back(j, block.GetUserData());
						else if (block.GetUserData() != 0)
						{
							blockMetaData.push_back(make_pair(j, (uint16_t)(block.GetUserData())));
						}
					}
				}

				int nCustomDataCount = wideData.empty() ? 0 : 1;
				for (auto itCur = blockIDToIndex.begin(); itCur != blockIDToIndex.end(); ++itCur)
				{
					int nBlockCount = itCur->second.size();
					if (nBlockCount < SKIP_CUSTOM_BLOCK_COUNT  && nBlockCount >0)
					{
						// we will not use custom data for blocks that has very few instances,
						// since custom data has 64bits overhead. 
						uint16_t nBlockID = itCur->first;

						auto& block_indices = itCur->second;
						for (auto itBlockCur = block_indices.begin(); itBlockCur != block_indices.end(); ++itBlockCur)
						{
							blockData.push_back(make_pair(*itBlockCur, nBlockID));
						}
						block_indices.clear();
					}
					else
					{
						// in most cases, we will use custom data to store block id and indices
						nCustomDataCount++;
					}
				}

				auto original = m_savedLightInputs.find(dwChunkID);
				const bool inputsMatch = original == m_savedLightInputs.end() || GetLightInputHash(*pChunk, lightInputs) == original->second;
				if (m_pBlockWorld->IsSaveLightMap() && inputsMatch && pChunk->IsLightingInitialized() && !m_pBlockWorld->GetLightGrid().IsSectionLightPending(m_regionX * 32 + pChunk->m_chunkId_rs.x, pChunk->m_chunkId_rs.y, m_regionZ * 32 + pChunk->m_chunkId_rs.z))
				{
					uint32_t nCount = pChunk->m_lightmapArray.size();
					blockLightMapData.resize(nCount);
					for (uint32_t i = 0; i < nCount; i++)
					{
						LightData& light = pChunk->m_lightmapArray[i];
						blockLightMapData[i] = light.GetBrightness(false) | (light.GetBrightness(true) << 4);
					}
					if (extended && nCount && std::all_of(blockLightMapData.begin(), blockLightMapData.end(),
						[&](uint8_t value) { return value == blockLightMapData.front(); }))
						blockLightMapData.resize(1);
					if (!blockLightMapData.empty()) nCustomDataCount += extended ? 2 : 1;
				}

				if (nCustomDataCount > 0)
				{
					dwChunkDataMask |= ChunkDataMask_HasCustomData;
				}
				if (blockData.size() > 0)
				{
					dwChunkDataMask |= ChunkDataMask_HasBlockData;
				}
				if (blockMetaData.size() > 0)
				{
					dwChunkDataMask |= ChunkDataMask_HasMaskData;
				}

				// skip this chunk if it is fully empty
				if (dwChunkDataMask == 0)
					continue;

				// write id and data mask
				memFile.WriteDWORD(dwChunkID | dwChunkDataMask);


				// custom data
				if (nCustomDataCount > 0)
				{
					memFile.WriteEncodedUInt(nCustomDataCount);

					// write block id and indices
					for (auto itCur = blockIDToIndex.begin(); itCur != blockIDToIndex.end(); ++itCur)
					{
						uint16_t nBlockID = itCur->first;
						auto& block_indices = itCur->second;
						int nCount = block_indices.size();
						if (nCount > 0)
						{
							if (nCount > 10 && CIntegerEncoder::IsSkipOneBetter(block_indices))
							{
								strBuilder.clear();
								CIntegerEncoder::EncodeSkipOne(strBuilder, block_indices);
								memFile.WriteEncodedUInt(ChunkCustomDataType_Blocks_SkipOne);
								memFile.WriteEncodedUInt(nBlockID);
								memFile.WriteEncodedUInt(strBuilder.size());
								memFile.write(&(strBuilder[0]), strBuilder.size());
							}
							else if (nCount > 1)
							{
								strBuilder.clear();
								CIntegerEncoder::EncodeIntDeltaArray(strBuilder, block_indices);
								memFile.WriteEncodedUInt(ChunkCustomDataType_Blocks_Delta);
								memFile.WriteEncodedUInt(nBlockID);
								memFile.WriteEncodedUInt(strBuilder.size());
								memFile.write(&(strBuilder[0]), strBuilder.size());
							}
							else
							{
								// this is never used
								memFile.WriteEncodedUInt(ChunkCustomDataType_Blocks);
								memFile.WriteEncodedUInt(nBlockID);
								memFile.WriteEncodedUInt(block_indices.size());
								memFile.write(&(block_indices[0]), block_indices.size() * sizeof(uint16_t));
							}
						}
					}

					if (!wideData.empty())
					{
						memFile.WriteEncodedUInt(ChunkCustomDataType_WideBlockData);
						memFile.WriteEncodedUInt(wideData.size());
						for (const auto& cell : wideData) { memFile.WriteWORD(cell.first); memFile.WriteDWORD(cell.second); }
					}
					// write light map
					if (!blockLightMapData.empty())
					{
						if (extended)
						{
							const uint64_t inputs = GetLightInputHash(*pChunk, lightInputs);
							memFile.WriteEncodedUInt(ChunkCustomDataType_LightInputs);
							memFile.WriteDWORD(uint32_t(inputs));
							memFile.WriteDWORD(uint32_t(inputs >> 32));
						}
						memFile.WriteEncodedUInt(blockLightMapData.size() == 1 ? ChunkCustomDataType_UniformLight : ChunkCustomDataType_LightValues);
						memFile.WriteDWORD(blockLightMapData.size());
						memFile.write(&(blockLightMapData[0]), blockLightMapData.size());
					}
				}

				if (blockData.size() > 0 || ((dwChunkDataMask & ChunkDataMask_HasCustomData) == 0))
				{
					//block count
					memFile.WriteDWORD(blockData.size());
					//block id data
					if (blockData.size() > 0)
					{
						std::pair<uint16_t, uint16_t>* pBlockData = &blockData[0];
						memFile.write(pBlockData, blockData.size() * dataItemSize);
					}
				}

				if (blockMetaData.size() > 0)
				{
					//block count
					memFile.WriteDWORD(blockMetaData.size());
					// block meta data
					std::pair<uint16_t, uint16_t>* pBlockData = &blockMetaData[0];
					memFile.write(pBlockData, blockMetaData.size() * dataItemSize);
				}
			}
		}
		cursor.done = true;
		return true;
	}

	// Never validate an asset fallback or just a prefix of a growing file.
	static bool ReadRegionBytes(const std::string& path, int size, std::string& bytes)
	{
		if (size <= 0) return false;
		bytes.resize(size);
		auto file = CFileUtils::OpenFile(path.c_str(), DiskFileMode::Read);
		if (!file.IsValid()) return false;
		char extra;
		const bool complete = CFileUtils::ReadBytes(file, &bytes[0], size) == size &&
			CFileUtils::ReadBytes(file, &extra, 1) == 0;
		return CFileUtils::CloseFile(file) && complete;
	}

	uint32_t RegionBlockKey(int x, int y, int z)
	{
		// Local X/Z allow explicit region copies. Bias whole sections so even
		// negative Y fits in the high 20 bits, preserving the RAW cell index.
		const auto section = CalcPackedChunkID(x & 511, static_cast<int16_t>(y - BlockConfig::MinBlockY), z & 511);
		return (section << 12) | CalcPackedBlockID(x & 511, static_cast<int16_t>(y), z & 511);
	}

	struct BlockRegion::RawChecks
	{
		RegionBlockChecks& expected;
		const RegionXmlRules* rules;
		std::unordered_set<uint32_t> sections;
		size_t matched = 0;

		RawChecks(RegionBlockChecks& blocks, const RegionXmlRules* snapshot) : expected(blocks), rules(snapshot)
		{
			for (const auto& block : expected) sections.insert(block.first & ~0xfffu);
		}

		bool Match(uint32_t key, uint16_t id)
		{
			auto cell = expected.find(key);
			if (cell == expected.end()) return true;
			if (rules)
			{
				auto remap = rules->remap.find(id);
				if (remap != rules->remap.end()) id = remap->second;
			}
			if (!id || cell->second != id) return false;
			// Keep the key so a second assignment cannot mask a conflict.
			cell->second = 0;
			++matched;
			return true;
		}
	};

	bool BlockRegion::ReadRegionRaw(const std::string& path, int size, std::string& bytes,
		RegionBlockChecks* checks, const RegionXmlRules* rules)
	try
	{
		if (size < 12 || !ReadRegionBytes(path, size, bytes)) return false;
		CParaFile raw(&bytes[0], size);
		// A detached decoder checks the same records as a normal load but
		// must never create chunks, look up templates or run terrain scripts.
		auto decoder = std::make_unique<BlockRegion>(0, 0, nullptr);
		if (checks && !checks->empty())
		{
			RawChecks cells(*checks, rules);
			decoder->ParseRegion(&raw, &cells);
			if (cells.matched != checks->size()) return false;
		}
		else decoder->ParseRegion(&raw);
		return decoder->m_nEventAsyncLoadWorldFinished == LoadSucceeded;
	}
	catch (...) { return false; }

	void BlockRegion::ParseRegion(CParaFile* pFile, RawChecks* checks)
	{
		const uint32_t fileTypeId = !pFile->isEof() && pFile->getSize() >= 6 ? pFile->ReadDWORD() : 0;

		if (fileTypeId == 0x626c6f63)
		{
			ParserFile(pFile, checks);
		}
		else if (fileTypeId == 0x626c6f63 + 1)
		{
			uint16_t version = pFile->ReadWORD();
			m_extendedFormat = version == 0x0101;
			switch (version)
			{
			case 0x0101:
			case 0x0100:
				ParserFile1_0(pFile, checks);
				break;
			default:
				break;
			}
		}
	}

	void BlockRegion::ParserFile(CParaFile* pFile, RawChecks* checks)
	{
		const auto remaining = [pFile] { return pFile->getSize() - pFile->getPos(); };
		const auto readEncoded = [pFile](auto& value) {
			int bytes = 0;
			return CIntegerEncoder::TryDecodeUInt32(*pFile, value, bytes);
		};
		if (remaining() < 8) return;
		uint32_t regionId = pFile->ReadDWORD();

		uint32_t data_mask = pFile->ReadDWORD();
		uint32_t dataItemSize = data_mask & 0xffff;

		if (dataItemSize != sizeof(std::pair<uint16_t, uint16_t>)) return;

		if ((data_mask & ChunkDataMask_HasCustomData) > 0)
		{
			// read all custom data until we meet ChunkCustomDataType_ChunksData
			DWORD nCustomDataType = 0;
			while (!pFile->isEof())
			{
				if (!readEncoded(nCustomDataType)) return;
				if (nCustomDataType == ChunkCustomDataType_ChunksData) break;
				switch (nCustomDataType)
				{
				case ChunkCustomDataType_Biomes:
				case ChunkCustomDataType_Biomes_SameInteger:
					break;
				case ChunkCustomDataType_LightInputs:
				{
					uint32_t bytes;
					if (!readEncoded(bytes)) return;
					if (bytes % 12 || bytes / 12 > 16384 || bytes > remaining()) return;
					for (uint32_t i = 0; i < bytes / 12; ++i)
					{
						const uint32_t section = pFile->ReadDWORD();
						const uint64_t low = pFile->ReadDWORD();
						m_savedLightInputs[section] = low | (uint64_t(pFile->ReadDWORD()) << 32);
					}
					break;
				}
				case ChunkCustomDataType_TimeStamp:
				case ChunkCustomDataType_TimeStamp_SameInteger:
				{
					uint32_t nByteCount;
					if (!readEncoded(nByteCount)) return;
					if (nByteCount > remaining()) return;
					m_chunkTimestamp.clear();

					if (nCustomDataType == ChunkCustomDataType_TimeStamp_SameInteger)
					{
						if (!CIntegerEncoder::DecodeSameInteger(*pFile, m_chunkTimestamp, nByteCount, 1024)) return;
					}
					else
					{
						if (nByteCount > 5 * 1024) return;
						if (!CIntegerEncoder::DecodeIntArray(*pFile, m_chunkTimestamp, nByteCount)) return;
					}
					if (m_chunkTimestamp.size() != 32 * 32)
					{
						m_chunkTimestamp.resize(32 * 32);
						OUTPUT_LOG("error:invalid m_chunkTimestamp \n");
						return;
					}
					break;
				}
				case ChunkCustomDataType_Tag:
				{
					uint32_t nByteCount;
					if (!readEncoded(nByteCount)) return;
					if (nByteCount > remaining()) return;
					if (nByteCount > 0)
					{
						m_sTag.resize(nByteCount);
						pFile->read(&(m_sTag[0]), nByteCount);
					}
					break;
				}
				case ChunkCustomDataType_ExtendedMaterials:
				case ChunkCustomDataType_Materials:
				{
					const size_t indexBytes = nCustomDataType == ChunkCustomDataType_ExtendedMaterials ? sizeof(uint32_t) : sizeof(uint16_t);
					uint32_t nByteCount;
					if (!readEncoded(nByteCount)) return;
					if (nByteCount > remaining()) return;
					while (nByteCount > 0)
					{
						int32_t chunkIndex = 0;
						uint32_t materialKeyCount = 0;
						if (nByteCount < indexBytes + sizeof(uint32_t)) return;
						chunkIndex = indexBytes == 4 ? pFile->ReadDWORD() : pFile->ReadWORD();
						pFile->read(&materialKeyCount, sizeof(uint32_t));
						nByteCount = nByteCount - indexBytes - sizeof(uint32_t);
						auto pChunk = m_pBlockWorld ? GetChunk(chunkIndex, true) : nullptr;
						if (m_pBlockWorld && !pChunk) return;
						if (!BlockConfig::IsSectionY(static_cast<int16_t>(chunkIndex >> 10))) return;
						for (uint32_t i = 0; i < materialKeyCount; i++)
						{
							if (nByteCount < 2 * sizeof(uint32_t)) return;
							uint32_t materialId = 0;
							uint32_t keyCount = 0;
							pFile->read(&materialId, sizeof(uint32_t));
							pFile->read(&keyCount, sizeof(uint32_t));
							std::vector<uint16_t> keys;
							if (keyCount > (nByteCount - 2 * sizeof(uint32_t)) / sizeof(uint16_t)) return;
							keys.resize(keyCount);
							pFile->read(keys.data(), keyCount * sizeof(uint16_t));
							nByteCount = nByteCount - sizeof(uint32_t) - sizeof(uint32_t) - keyCount * sizeof(uint16_t);
							for (uint32_t j = 0; pChunk && j < keyCount; j++)
							{	
								uint16_t key = keys[j];
								uint16_t blockIndex = key % 4096;
								uint16_t faceIndex = key / 4096;
								pChunk->ApplyBlockMaterial(blockIndex, (int16_t)faceIndex, materialId);
							}
						}
					}
					break;
				}
				default:
				{
					uint32_t nByteCount;
					if (!readEncoded(nByteCount)) return;
					if (nByteCount > remaining()) return;
					pFile->seekRelative(nByteCount);
					OUTPUT_LOG("warn: unknown block region file format in custom data \n");
					break;
				}
				}
			}
			if (nCustomDataType != ChunkCustomDataType_ChunksData) return;
		}
		else
		{ // compatible with old formats

		  // timestamp of 32*32 chunk columns. chunk column will be generated if there is no timestamp. 
		  // loading a file without timestamp will be set to default timestamp of 1. 
			std::fill(m_chunkTimestamp.begin(), m_chunkTimestamp.end(), 1);
		}

		std::vector<std::pair<uint16_t, uint16_t>> blockData;
		std::vector<uint16_t> blockIndices;
		std::vector<uint8_t> blockLightMap;

		while (!pFile->isEof())
		{
			if (remaining() < 4) return;
			// A loader may run concurrently with another loader or template
			// registration. Keep the palette stable until this chunk is populated.
			std::unique_lock<std::mutex> palette;
			if (m_pBlockWorld) palette = std::unique_lock<std::mutex>(m_pBlockWorld->m_templateLoadMutex);
			uint32_t chunkId_and_dataMask = pFile->ReadDWORD();
			uint32_t chunkId = chunkId_and_dataMask & 0x1fffffffu;

			m_nChunksLoaded++;

			uint16_t chunkX, chunkZ;
			int16_t chunkY;
			UnpackChunkIndex(chunkId, chunkX, chunkY, chunkZ);
			const uint16_t cellLimit = chunkY == BlockConfig::MaxSectionY ? ((BlockConfig::MaxBlockY & 15) + 1) * 256 : 4096;
			std::vector<std::pair<uint16_t, uint32_t>> wideData;
			blockLightMap.clear();
			if (!BlockConfig::IsSectionY(chunkY) || chunkId != PackChunkIndex(chunkX, chunkY, chunkZ)) return;
			uint16_t offset_x = (chunkX << 4);
			int offset_y = chunkY * 16;
			uint16_t offset_z = (chunkZ << 4);
			const auto base = checks ? RegionBlockKey(offset_x, offset_y, offset_z) : 0u;
			const bool inspect = checks && checks->sections.count(base);

			if ((chunkId_and_dataMask & ChunkDataMask_HasCustomData) > 0)
			{
				uint32_t nCustomDataCount;
				if (!readEncoded(nCustomDataCount)) return;
				if (!nCustomDataCount || nCustomDataCount > remaining()) return;
				for (uint32_t c = 0; c < nCustomDataCount; ++c)
				{
					uint32_t nCustomDataType;
					if (!readEncoded(nCustomDataType)) return;
					switch (nCustomDataType)
					{
					case ChunkCustomDataType_LightInputs:
					{
						if (remaining() < 8) return;
						uint64_t low = pFile->ReadDWORD();
						m_savedLightInputs[chunkId] = low | (uint64_t(pFile->ReadDWORD()) << 32);
						break;
					}
					case ChunkCustomDataType_WideBlockData:
					{
						uint32_t count;
						if (!readEncoded(count)) return;
						if (count > 4096 || count * 6 > remaining()) return;
						for (uint32_t i = 0; i < count; ++i)
						{
							const auto cell = pFile->ReadWORD();
							if (cell >= cellLimit) return;
							wideData.emplace_back(cell, pFile->ReadDWORD());
						}
						break;
					}
					case ChunkCustomDataType_UniformLight:
						if (remaining() < 5 || pFile->ReadDWORD() != 1) return;
						blockLightMap.assign(4096, pFile->ReadByte());
						break;
					case ChunkCustomDataType_LightValues:
					{
						if (remaining() < 4) return;
						uint32_t blockCount = pFile->ReadDWORD();

						if (blockCount != 4096 || blockCount > remaining()) return;
						blockLightMap.resize(blockCount);
						pFile->read(&blockLightMap[0], blockCount);
						break;
					}
					case ChunkCustomDataType_Blocks:
					case ChunkCustomDataType_Blocks_SkipOne:
					case ChunkCustomDataType_Blocks_Delta:
					{
						uint16_t nBlockID;
						if (!readEncoded(nBlockID)) return;
						uint16_t nBlockCount;
						if (!readEncoded(nBlockCount)) return;
						if (!nBlockCount || nBlockCount > remaining()) return;

						if (nCustomDataType == ChunkCustomDataType_Blocks_SkipOne)
						{
							blockIndices.clear();
							if (!CIntegerEncoder::DecodeSkipOne(*pFile, blockIndices, nBlockCount, cellLimit)) return;
							nBlockCount = (uint16_t)blockIndices.size();
						}
						else if (nCustomDataType == ChunkCustomDataType_Blocks_Delta)
						{
							blockIndices.clear();
							if (!CIntegerEncoder::DecodeIntDeltaArray(*pFile, blockIndices, nBlockCount, cellLimit)) return;
							nBlockCount = (uint16_t)blockIndices.size();
						}
						else if (nCustomDataType == ChunkCustomDataType_Blocks)
						{
							if (nBlockCount > cellLimit || nBlockCount * sizeof(uint16_t) > remaining()) return;
							blockIndices.resize(nBlockCount);
							pFile->read(&blockIndices[0], nBlockCount * sizeof(uint16_t));
						}
						if (std::any_of(blockIndices.begin(), blockIndices.end(), [cellLimit](uint16_t cell) { return cell >= cellLimit; })) return;
						if (inspect)
							for (auto cell : blockIndices)
								if (!checks->Match(base | cell, nBlockID)) return;
						if (m_pBlockWorld && nBlockCount > 0)
						{
							uint16_t mappedBlockID = m_pBlockWorld->RemapLoadedBlockId(nBlockID);
							if (mappedBlockID != nBlockID)
								SetModified(true, false);
							BlockTemplate *pTemplate = m_pBlockWorld->TemplateForLoad(mappedBlockID);
							if (pTemplate)
							{
								BlockChunk* pChunk = GetChunk(chunkId, true);
								if (pChunk)
								{
									pChunk->LoadBlocks(blockIndices, pTemplate);
								}
							}
						}
					}
					break;
					case ChunkCustomDataType_Biomes:
					{
						// TODO: 
					}
					break;
					default:
					{
						OUTPUT_LOG("error:unknown block region file format in custom data \n");
						return;
					}
					}
				}
			}

			if ((chunkId_and_dataMask & ChunkDataMask_HasBlockData) > 0 ||
				(chunkId_and_dataMask & ChunkDataMask_HasCustomData) == 0)
			{
				if (remaining() < 4) return;
				uint32_t blockCount = pFile->ReadDWORD();

				if (blockCount > cellLimit || blockCount * dataItemSize > remaining()) return;
				blockData.resize(blockCount);
				if (blockData.size() > 0)
				{
					std::pair<uint16_t, uint16_t> *pData = &blockData[0];
					pFile->read(pData, dataItemSize*blockCount);
				}

				if (std::any_of(blockData.begin(), blockData.end(), [cellLimit](const auto& cell) { return cell.first >= cellLimit; })) return;
				if (inspect)
					for (const auto& cell : blockData)
						if (!checks->Match(base | cell.first, cell.second)) return;
				if (BlockChunk* pChunk = m_pBlockWorld ? GetChunk(chunkId, true) : nullptr)
				{
					pChunk->ReserveBlocks(pChunk->GetBlockCount() + blockCount);
					for (uint32_t i = 0; i < blockCount; i++)
					{
						std::pair<uint16_t, uint16_t>& curBlockData = blockData[i];
						uint16_t mappedBlockID = m_pBlockWorld->RemapLoadedBlockId(curBlockData.second);
						if (mappedBlockID != curBlockData.second)
							SetModified(true, false);
						BlockTemplate *pTemplate = m_pBlockWorld->TemplateForLoad(mappedBlockID);
						if (pTemplate)
						{
							pChunk->LoadBlock(curBlockData.first, pTemplate);
						}
					}
				}
			}

			if ((chunkId_and_dataMask & ChunkDataMask_HasMaskData) > 0)
			{
				if (remaining() < 4) return;
				uint32_t blockCount = pFile->ReadDWORD();

				if (blockCount > cellLimit || blockCount * dataItemSize > remaining()) return;
				blockData.resize(blockCount);
				pFile->read(blockData.data(), dataItemSize*blockCount);

				if (std::any_of(blockData.begin(), blockData.end(), [cellLimit](const auto& cell) { return cell.first >= cellLimit; })) return;
				if (BlockChunk* pChunk = m_pBlockWorld ? GetChunk(chunkId, true) : nullptr)
				{
					for (uint32_t i = 0; i < blockCount; i++)
					{
						std::pair<uint16_t, uint16_t>& curBlockData = blockData[i];
						pChunk->SetBlockData(curBlockData.first, curBlockData.second);
					}
				}
			}
			if (m_pBlockWorld && !wideData.empty())
			{
				auto* chunk = GetChunk(chunkId, true);
				for (const auto& cell : wideData) chunk->SetBlockData(cell.first, cell.second);
			}
			if (m_pBlockWorld && !blockLightMap.empty())
			{
				BlockChunk* pChunk = GetChunk(chunkId, true);
				uint32_t blockCount = blockLightMap.size();
				for (uint32_t i = 0; i < blockCount; i++)
				{
					uint8_t v = blockLightMap[i];
					pChunk->m_lightmapArray[i].LoadBrightness((v & 0xf0) >> 4, v & 0xf);
				}
				pChunk->SetLightingInitialized(true);
			}
		}

		m_nEventAsyncLoadWorldFinished = LoadSucceeded;


	}

	void BlockRegion::ParserFile1_0(CParaFile* pFile, RawChecks* checks)
	{
		if (pFile->getSize() - pFile->getPos() < 8) return;
		const auto uncompressedSize = pFile->ReadDWORD();
		const auto compressedSize = pFile->ReadDWORD();
		const size_t remaining = pFile->getSize() - pFile->getPos();
		if (uncompressedSize < 8 || uncompressedSize > INT_MAX) return;
		if (compressedSize == 0)
		{
			if (remaining == uncompressedSize) ParserFile(pFile, checks);
			return;
		}
		if (compressedSize != remaining) return;

		// OpenAssetFile already owns the compressed bytes. Keep just one
		// extra buffer, including when parsing runs out of memory on Win32.
		std::unique_ptr<char[]> data(new char[uncompressedSize]);
		uLongf size = uncompressedSize;
		if (uncompress(reinterpret_cast<Bytef*>(data.get()), &size,
			reinterpret_cast<const Bytef*>(pFile->getPointer()), compressedSize) != Z_OK || size != uncompressedSize)
			return;
		CParaFile memFile(data.get(), static_cast<int>(size));
		ParserFile(&memFile, checks);
	}

	bool BlockRegion::TryLoadFromFile(const char* filename)
	{
		// Legacy callers can already own a script batch. Never borrow a
		// different thread's lock or overwrite a pending completion.
		if (IsRegionWriteOwner())
		{
			if (m_loading || m_loadFailed || m_nEventAsyncLoadWorldFinished) return false;
			LoadFromFile(filename);
			return true;
		}
		if (!CanClear()) return false;
		Scoped_WriteLock<BlockReadWriteLock> worldLock(m_pBlockWorld->GetReadWriteLock(), __func__);
		Scoped_WriteLock<BlockReadWriteLock> regionLock(m_readWriteLock, std::try_to_lock, __func__);
		if (!regionLock.locked() || !CanClear()) return false;
		LoadFromFile(filename);
		return true;
	}

	// These checks run on physical bytes, including for regions never opened
	// by the current client. Keep the vocabulary in sync with ReadRegionXml
	// in RegionContainer.lua. No callback or access to a live world here.
	static bool RegionNumber(const char* text, double& value)
	{
		if (!text || !*text) return false;
		char* end;
		value = std::strtod(text, &end);
		return end != text && !*end && std::isfinite(value);
	}

	// Mirror the bounded octree grammar, without allocating a render tree.
	static bool RegionVoxelNode(const char*& pos, unsigned depth)
	{
		if (*pos == '-') { ++pos; return true; }
		if (*pos == '(')
		{
			if (!depth) return false;
			++pos;
			for (int i = 0; i < 8; ++i)
				if (!RegionVoxelNode(pos, depth - 1)) return false;
			if (*pos != ')') return false;
			++pos;
			return true;
		}
		for (int i = 0; i < 6; ++i)
		{
			if (!std::isxdigit(static_cast<unsigned char>(*pos))) return false;
			++pos;
		}
		return true;
	}

	static bool ValidRegionVoxel(const std::string& bytes)
	{
		if (bytes.size() > 1800000 || (bytes.compare(0, 3, "v1:") && bytes.compare(0, 3, "v2:"))) return false;
		const char* pos = bytes.c_str() + 3;
		return RegionVoxelNode(pos, bytes[1] == '1' ? 6 : 9) && !*pos;
	}

	// Parse data only, never execute a script or instantiate a rail. The
	// save format is Coaster.valid: indexed spans with two local frames.
	static bool ValidRegionRails(const char* text)
	{
		using Type = NPL::NPLObjectBase;
		auto spans = NPL::NPLHelper::StringToNPLTable(text);
		if (spans.GetType() != Type::NPLObjectType_Table)
		{
			// An empty table is represented by a null proxy.
			std::string compact(text);
			compact.erase(std::remove_if(compact.begin(), compact.end(),
				[](char c){ return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }), compact.end());
			return compact == "{}" || compact == "{};";
		}
		if (spans.begin() != spans.end()) return false;
		for (auto it = spans.index_begin(); it != spans.index_end(); ++it)
		{
			auto& span = it->second;
			if (it->first < 0 || it->first >= 67108864 || span.GetType() != Type::NPLObjectType_Table ||
				span["kind"].GetType() != Type::NPLObjectType_String) return false;
			for (const char* label : {"prev", "next"})
			{
				auto& dir = span[label];
				if (dir.GetType() != Type::NPLObjectType_Table) return false;
				bool nonzero = false;
				for (int i = 1; i <= 3; ++i)
				{
					if (dir[i].GetType() != Type::NPLObjectType_Number) return false;
					double n = dir[i];
					if (n != -1 && n != 0 && n != 1) return false;
					if (n != 0) nonzero = true;
				}
				if (!nonzero) return false;
			}
			double v[24];
			for (int i = 0; i < 24; ++i)
			{
				if (span[i+1].GetType() != Type::NPLObjectType_Number) return false;
				v[i] = span[i+1];
				if (!(std::abs(v[i]) <= 2)) return false;
			}
			auto dot = [&](int i, int j) { return v[i]*v[j]+v[i+1]*v[j+1]+v[i+2]*v[j+2]; };
			const bool smooth = span["smooth"].GetType() == Type::NPLObjectType_Bool && bool(span["smooth"]);
			for (int i = 3; i < 12; i += 3)
				if (std::abs(dot(i,i)-1) > .002 || std::abs(dot(i+12,i+12)-1) > .002 ||
					(!smooth && dot(i,i+12) <= 0)) return false;
			const double length = std::sqrt(dot(0,0) + dot(12,12) - 2*dot(0,12));
			if (!(length >= .00001 && length <= 1.8)) return false;
			if (smooth && (dot(12,3)-dot(0,3) < -.0001 || dot(12,15)-dot(0,15) < -.0001)) return false;
		}
		return true;
	}

	template<typename Element>
	static bool ValidRegionEntities(const Element* root, int key, const RegionXmlRules* rules, RegionBlockChecks* checks)
	{
		const char* rails = root->Attribute("railSpans");
		if (rails && !ValidRegionRails(rails)) return false;
		const auto* secret = root->Attribute("privateKey");
		if (rules && !rules->privateKey.empty() && secret && rules->privateKey != secret) return false;
		std::unordered_map<uint32_t, const Element*> fixed;
		std::unordered_map<std::string, std::string> voxels;
		for (auto* dict = root->FirstChildElement("voxelData"); dict; dict = dict->NextSiblingElement("voxelData"))
		{
			for (auto* entry = dict->FirstChildElement(); entry; entry = entry->NextSiblingElement())
			{
				const char* hash = entry->Attribute("hash");
				const char* data = entry->GetText();
				if (std::strcmp(entry->Value(), "voxel") || !hash || !data) return false;
				std::string text(data);
				text.erase(text.find_last_not_of(" \t\r\n") + 1);
				if (StringHelper::md5(text) != hash || !voxels.emplace(hash, std::move(text)).second) return false;
			}
		}
		for (auto* node = root->FirstChildElement(); node; node = node->NextSiblingElement())
		{
			if (!std::strcmp(node->Value(), "voxelData")) continue;
			const char* name = node->Attribute("class");
			if (std::strcmp(node->Value(), "entity") || !name || !name[std::strspn(name, " \t\r\n")]) return false;
			bool block = false;
			double id = 0;
			const char* item = node->Attribute("item_id");
			if (item && (!RegionNumber(item, id) || id != std::floor(id) || id < 0 || id > INT_MAX)) return false;
			if (rules && (!rules->offline || rules->regional.count(name)))
			{
				auto cls = rules->regional.find(name);
				if (cls == rules->regional.end()) return false;
				auto mapped = rules->items.find(int(id));
				if (mapped != rules->items.end())
				{
					cls = rules->regional.find(mapped->second);
					if (cls == rules->regional.end()) return false;
				}
				name = cls->first.c_str();
				block = cls->second;
				if (block && id == 0)
				{
					auto def = rules->defaultIds.find(name);
					if (def != rules->defaultIds.end()) id = def->second;
				}
				auto model = rules->blocks.find(int(id));
				if (block && model != rules->blocks.end() && model->second != name) return false;
			}
			double x, y, z;
			if (block || node->Attribute("bx") || node->Attribute("by") || node->Attribute("bz"))
			{
				if (!RegionNumber(node->Attribute("bx"), x) || !RegionNumber(node->Attribute("by"), y) ||
					!RegionNumber(node->Attribute("bz"), z) || std::floor(x) != x || std::floor(y) != y || std::floor(z) != z ||
					std::floor(x/512) != key % 64 || std::floor(z/512) != key / 64 || y < INT_MIN || y > INT_MAX) return false;
				if (block)
				{
					if (!BlockConfig::IsBlockY(int(y)) || (rules->legacyHeight && (y < 0 || y > 255))) return false;
					const auto pos = RegionBlockKey(int(x), int(y), int(z));
					auto added = fixed.emplace(pos, node);
					if (checks && added.second)
					{
						// EntityBlockBase:init requires this ID at the exact cell.
						if (id <= 0 || id > UINT16_MAX) return false;
						checks->emplace(pos, static_cast<uint16_t>(id));
					}
					if (!added.second)
					{
						if (std::strcmp(name, "EntityMovieClip")) return false;
#ifdef USE_TINYXML2
						tinyxml2::XMLPrinter before, after;
#else
						TiXmlPrinter before, after;
#endif
						added.first->second->Accept(&before);
						node->Accept(&after);
						if (std::strcmp(before.CStr(), after.CStr())) return false;
					}
				}
			}
			else if (!RegionNumber(node->Attribute("x"), x) || !RegionNumber(node->Attribute("y"), y) ||
				!RegionNumber(node->Attribute("z"), z)) return false;

			const auto* voxel = node->FirstChildElement("voxel");
			const bool model = !std::strcmp(name, "EntityVoxelModel");
			if (model && (!voxel || voxel->NextSiblingElement("voxel"))) return false;
			for (; voxel; voxel = voxel->NextSiblingElement("voxel"))
			{
				const char* hash = voxel->Attribute("hash");
				if (hash)
				{
					auto found = voxels.find(hash);
					if (found == voxels.end() || (model && !ValidRegionVoxel(found->second))) return false;
				}
				else if (model)
				{
					std::string text = voxel->GetText() ? voxel->GetText() : "";
					text.erase(text.find_last_not_of(" \t\r\n") + 1);
					if (!ValidRegionVoxel(text)) return false;
				}
			}
		}
		return true;
	}

	// Read the physical file, never an asset fallback. Publication compares
	// the bytes about to be installed against this exact validated image.
	bool BlockRegion::ReadRegionXml(const std::string& path, int size, std::string& bytes, int key,
		const RegionXmlRules* rules, RegionBlockChecks* checks)
	try
	{
		if (!ReadRegionBytes(path, size, bytes)) return false;

		std::string decoded;
		const bool packed = IsZipData(bytes.data(), bytes.size());
		if (packed && !GetWorldXmlData(bytes.data(), bytes.size(), decoded)) return false;
		const auto& xml = packed ? decoded : bytes;
		if (xml.empty() || xml.find('\0') != std::string::npos) return false;
#ifdef USE_TINYXML2
		tinyxml2::XMLDocument doc;
		doc.Parse(xml.c_str(), xml.size());
		const auto* root = doc.RootElement();
		if (doc.Error() || !root || std::strcmp(root->Name(), "entities")) return false;
#else
		TiXmlDocument doc;
		const auto* tail = doc.Parse(xml.c_str(), nullptr, TIXML_ENCODING_UTF8);
		const auto* root = doc.RootElement();
		if (doc.Error() || (tail && *tail) || !root || std::strcmp(root->Value(), "entities")) return false;
#endif
		// Both parsers accept more than one top-level element. An empty
		// entities root is legitimate when the last entity was removed.
		for (const auto* node = doc.FirstChild(); node; node = node->NextSibling())
			if (node != root && !node->ToComment() && !node->ToDeclaration()) return false;
		// Text belongs inside an entity, never in place of the entity list.
		// Keep extension elements (e.g. voxelData) and XML comments valid.
		for (const auto* node = root->FirstChild(); node; node = node->NextSibling())
		{
			if (const auto* text = node->ToText())
			{
				const char* value = text->Value();
				if (value[std::strspn(value, " \t\r\n")]) return false;
			}
			else if (!node->ToElement() && !node->ToComment()) return false;
		}
		return key < 0 || ValidRegionEntities(root, key, rules, checks);
	}
	catch (...) { return false; }

	bool BlockRegion::ReadRegionPair(const std::string& xmlPath, int xmlSize, const std::string& rawPath, int rawSize,
		int key, const RegionXmlRules* rules, std::string& xmlBytes, std::string& rawBytes)
	{
		xmlBytes.clear();
		rawBytes.clear();
		if (key < 0 || key >= 64 * 64 || (xmlPath.empty() && rawPath.empty())) return false;
		RegionBlockChecks checks;
		if (!xmlPath.empty() && !ReadRegionXml(xmlPath, xmlSize, xmlBytes, key, rules, &checks)) return false;
		if (rawPath.empty()) return checks.empty();
		return ReadRegionRaw(rawPath, rawSize, rawBytes, &checks, rules);
	}

	void BlockRegion::LoadFromFile(const char* sFilename)
	try
	{
		m_cacheLoadedSurface = !sFilename || !*sFilename;
		auto& info = m_pBlockWorld->GetWorldInfo();
#ifndef NPLRUNTIME_SERVER
		// The region-loaded callback otherwise turns an unreadable entity
		// list into an editable empty one and overwrites it on the next save.
		// Explicit imports have their own entity file and recovery checks.
		if (m_cacheLoadedSurface)
		{
			const auto name = std::to_string(m_regionX) + "_" + std::to_string(m_regionZ) + ".region.xml";
			for (bool staged : {true, false})
			{
				const auto path = CFileUtils::GetWritableFullPathForFilename(info.GetBlockGameSaveDir(staged) + name);
				if (CFileUtils::IsDiskFileMissing(path.c_str())) continue;
				std::string bytes;
				if (!ReadRegionXml(path, CFileUtils::GetFileSize(path.c_str()), bytes))
				{
					// Require a fresh load after repair. An automatic RAW-only
					// retry must not fall back to an older entity generation.
					m_cacheLoadedSurface = false;
					m_loadFailed = true;
					m_nEventAsyncLoadWorldFinished = LoadError;
					OUTPUT_LOG("error: preserving region with unreadable entity file %s\n", path.c_str());
					return;
				}
				break;
			}
		}
#endif
		std::string fileName = m_cacheLoadedSurface ?
			info.GetBlockRegionFileName(m_regionX, m_regionZ, true) : sFilename;
		CParaFile tempFile, gameSaveFile;
		CParaFile* pFile = &tempFile;
		// Falling through to an older copy is only safe for a missing file.
		// Asset manifests, packages and disk access errors also count as present.
		auto openOrConfirmMissing = [&]() {
			if (!CFileUtils::IsDiskFileMissing(fileName.c_str()))
			{
				// An inaccessible local save takes priority over older search-path
				// and archive copies. The parser will reject an unsuccessful open.
				pFile->OpenFile(fileName.c_str(), true, nullptr, false, FILE_ON_DISK);
				return false;
			}
			if (pFile->OpenAssetFile(fileName.c_str(), true) && !pFile->isEof()) return false;
			return !CParaFile::DoesAssetFileExist2(fileName.c_str(), true) &&
				!CParaFile::DoesFileExist(fileName.c_str(), true, true) && CFileUtils::IsDiskFileMissing(fileName.c_str());
		};
		// Explicit imports must never fall back to the current world's RAW
		// or generate terrain if a verified snapshot disappears.
		// Losing a file between attempts cannot turn an error into a new
		// region or allow a stale fallback to replace the newer quick save.
		const bool requireStaged = m_loadAttempts && m_retryStaged;
		m_retryStaged = m_cacheLoadedSurface;
		if (openOrConfirmMissing() && m_cacheLoadedSurface && !requireStaged)
		{
			m_retryStaged = false;
			fileName = info.GetBlockRegionFileName(m_regionX, m_regionZ, false);
			pFile = &gameSaveFile;
			if (openOrConfirmMissing() && !m_loadAttempts)
			{
				SetModified(false);
				m_nEventAsyncLoadWorldFinished = LoadMissing;
				return;
			}
		}

		SetModified(false);
		ParseRegion(pFile);

		if (m_nEventAsyncLoadWorldFinished == LoadIdle)
		{
			m_loadFailed = true;
			m_nEventAsyncLoadWorldFinished = LoadError;
			OUTPUT_LOG("error: unreadable, damaged or unsupported region %s; preserving original file.\n", fileName.c_str());
		}
	}
	catch (...)
	{
		m_loadFailed = true;
		m_nEventAsyncLoadWorldFinished = LoadError;
		OUTPUT_LOG("error: exception loading region (%d,%d); preserving original file.\n", m_regionX, m_regionZ);
	}

	void BlockRegion::DeleteAllBlocks()
	{
		m_lastClearSucceeded = false;
		// Async loads complete on a later frame. Blocking the main thread
		// here prevents that frame, especially while the world lock is held.
		if (!CanClear())
		{
			OUTPUT_LOG("Region clear deferred (%d,%d), locked=%d pending=%d\n",
				m_regionX, m_regionZ, int(IsLocked()), int(m_nEventAsyncLoadWorldFinished.load()));
			return;
		}
		Scoped_WriteLock<BlockReadWriteLock> worldLock(m_pBlockWorld->GetReadWriteLock(), __func__);
		Scoped_WriteLock<BlockReadWriteLock> regionLock(m_readWriteLock, std::try_to_lock, __func__);
		if (!regionLock.locked() || !CanClear()) return;
		ClearBlockData();
		m_lastClearSucceeded = true;
	}

	void BlockRegion::ClearBlockData()
	{
		for (auto& entry : m_chunks)
		{
			delete entry.second;
		}
		m_sectionCacheGeneration = NextSectionCacheGeneration();
		m_chunks.clear();
		// A pending snapshot of this dirty region still contains the old blocks.
		if (IsModified()) SetModified();
		m_savedLightInputs.clear();
		m_occupiedRows.clear();
		for (auto& sections : m_columnSections) sections.clear();
		for (auto& column : m_heightColumns) column.reset();
		m_nTotalBytes = 0;

		std::fill(m_biomes.begin(), m_biomes.end(), 0);

		std::fill(m_chunkTimestamp.begin(), m_chunkTimestamp.end(), 0);

		// clear all light
		for (uint16 cx = m_minChunkId_ws.x; cx < m_maxChunkId_ws.x; cx++)
		{
			for (uint16 cz = m_minChunkId_ws.z; cz < m_maxChunkId_ws.z; cz++)
			{
				if (m_pBlockWorld->GetLightGrid().IsChunkColumnLoaded(cx, cz))
				{
					m_pBlockWorld->GetLightGrid().SetColumnUnloaded(cx, cz);
					m_pBlockWorld->GetLightGrid().AddDirtyColumn(cx, cz);
				}
			}
		}
		//  clear all active chunks
		m_pBlockWorld->ClearBlockRenderCache();
	}

	void BlockRegion::SetChunkColumnTimeStamp(uint16_t x_rs, uint16_t z_rs, uint16_t nTimeStamp)
	{
		uint16 nIndex = PackChunkColumnIndex(x_rs >> 4, z_rs >> 4);
		if (nIndex < m_chunkTimestamp.size())
		{
			int nOldValue = m_chunkTimestamp[nIndex];
			m_chunkTimestamp[nIndex] = (unsigned char)nTimeStamp;
			if (nOldValue != m_chunkTimestamp[nIndex] && IsModified()) SetModified(true, false);

			if (nOldValue == 0 && nTimeStamp > 0)
			{
				m_pBlockWorld->RefreshChunkColumn(m_regionX * 32 + (x_rs >> 4), m_regionZ * 32 + (z_rs >> 4));
			}
		}
		else
		{
			OUTPUT_LOG("error: BlockRegion::SetChunkColumnTimeStamp\n");
			PE_ASSERT(FALSE);
		}
	}


	uint16_t BlockRegion::GetChunkColumnTimeStamp(uint16_t x_rs, uint16_t z_rs)
	{
		uint16 nIndex = PackChunkColumnIndex(x_rs >> 4, z_rs >> 4);
		if (nIndex < m_chunkTimestamp.size())
		{
			return m_chunkTimestamp[nIndex];
		}
		return 0;
	}

	bool BlockRegion::IsChunkDirty(int32_t packedChunkID)
	{
		BlockChunk* pChunk = GetChunk(packedChunkID, false);
		return pChunk && pChunk->IsDirty();
	}

	bool BlockRegion::IsModified()
	{
		return m_bIsModified;
	}

	void BlockRegion::SetModified(bool bModified, bool blockEdit)
	{
		if (bModified && m_loadFailed) return;
		if (bModified)
		{
			m_saveGeneration.store(NextSaveGeneration(), std::memory_order_relaxed);
			if (blockEdit && (!m_pBlockWorld || !m_pBlockWorld->IsGeneratingTerrain()))
				m_hasBlockEdits = true;
		}
		else m_hasBlockEdits = false;
		m_bIsModified = bModified;
	}

	CBlockWorld* BlockRegion::GetBlockWorld()
	{
		return m_pBlockWorld;
	}

	const std::string& BlockRegion::GetMapChunkData(uint32_t chunkX_ws, uint32_t chunkZ_ws, bool bIncludeInit, uint32_t verticalSectionFilter, const std::vector<int16_t>* sections)
	{
		uint16_t chunkX_rs = chunkX_ws & 0x1f;
		uint16_t chunkZ_rs = chunkZ_ws & 0x1f;

		static StringBuilder outputStream;
		outputStream.clear();
		// append version format
		outputStream.append(sections ? "chunkV2" : "chunkV1");
		uint32_t nChunkSize = 0;
		int nChunkSizeLocation = outputStream.size();
		outputStream.appendBinary((uint32)nChunkSize);

		if (sections)
		{
			for (int z = 0; z < 16; ++z)
				for (int x = 0; x < 16; ++x)
				{
					auto* h = GetHighestBlock(chunkX_rs * 16 + x, chunkZ_rs * 16 + z);
					outputStream.appendBinary(static_cast<uint16_t>(h->m_nSolidHeight));
					outputStream.appendBinary(static_cast<uint16_t>(h->m_nMaxHeight));
				}
		}
		CSameIntegerEncoder<uint16_t> blockIdEncoder(&outputStream);
		CSameIntegerEncoder<uint32_t> blockDataEncoder(&outputStream);
		for (size_t iSection = 0; iSection < (sections ? sections->size() : 16u); ++iSection)
		{
			const int y = sections ? (*sections)[iSection] : int(iSection);
			if (sections || (verticalSectionFilter & (1u << iSection)) != 0)
			{
				outputStream.appendBinary((uint32)y);
				int32 nBlockCount = 0;
				int nBlockCountIndex = outputStream.size();
				outputStream.appendBinary((uint32)nBlockCount);
				int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, y, chunkZ_rs);
				BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
				if (pChunk)
				{
					blockIdEncoder.Reset();
					uint32_t nCount = pChunk->m_blockIndices.size();
					for (uint32_t i = 0; i < nCount; i++)
					{
						int32_t blockIdx = pChunk->m_blockIndices[i];
						if (blockIdx >= 0)
						{
							Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
							blockIdEncoder.Append(curBlock.GetTemplateId());
							nBlockCount++;
						}
						else
						{
							blockIdEncoder.Append(0);
						}
					}
					blockIdEncoder.Finalize();

					blockDataEncoder.Reset();
					for (uint32_t i = 0; i < nCount; i++)
					{
						int32_t blockIdx = pChunk->m_blockIndices[i];
						if (blockIdx >= 0)
						{
							Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
							blockDataEncoder.Append(curBlock.GetUserData());
						}
						else
						{
							blockDataEncoder.Append(0);
						}
					}
					blockDataEncoder.Finalize();
				}
				else
				{
					blockIdEncoder.Reset();
					blockIdEncoder.Append(0, 4096);
					blockIdEncoder.Finalize();
					blockDataEncoder.Reset();
					blockDataEncoder.Append(0, 4096);
					blockDataEncoder.Finalize();
				}
				outputStream.WriteAt(nBlockCountIndex, nBlockCount);
			}
		}
		outputStream.WriteAt(nChunkSizeLocation, outputStream.length() - nChunkSizeLocation - 4);
		static std::string g_str;
		g_str.assign(outputStream.c_str(), outputStream.length());
		return g_str;
	}

	void BlockRegion::ApplyMapChunkData(uint32_t chunkX, uint32_t chunkZ, uint32_t verticalSectionFilter, const std::string& chunkData, const luabind::adl::object& output, bool extended)
	{
		++m_distantRevisions[((chunkX & 31) >> 2) + ((chunkZ & 31) >> 2) * 8];
		uint16_t chunkX_rs = chunkX & 0x1f;
		uint16_t chunkZ_rs = chunkZ & 0x1f;

		bool IsChunkColumnFirstLoaded = GetChunkColumnTimeStamp(chunkX_rs << 4, chunkZ_rs << 4) <= 1;
		CParaFile file((char*)(chunkData.c_str()), chunkData.size(), false);
		char sVersion[8];
		file.read(sVersion, 7);
		sVersion[7] = '\0';
		int nModifiedCount = 0;
		std::array<ChunkMaxHeight, 256> sky;
		bool bLightSuspended = false;
		if (strcmp(sVersion, extended ? "chunkV2" : "chunkV1") == 0)
		{
			static std::vector<uint16_t> sBlockId(4096);
			static std::vector<uint32_t> sBlockData(4096);

			lua_State* L = output.interpreter();
			luabind::adl::object removeQueue = luabind::newtable(L);
			output["remove"] = removeQueue;
			luabind::adl::object addQueue = luabind::newtable(L);
			output["add"] = addQueue;
			luabind::adl::object addDataQueue = luabind::newtable(L);
			output["addData"] = addDataQueue;
			luabind::adl::object modDataQueue = luabind::newtable(L);
			output["modData"] = modDataQueue;

			const auto size = file.ReadDWORD();
			if (chunkData.size() < 11 || size != chunkData.size() - 11) return;
			if (extended)
			{
				if (size < 1024 || !m_pBlockWorld->IsBuildableY(BlockConfig::MinBlockY)) return;
				for (auto& h : sky)
				{
					h.m_nSolidHeight = static_cast<int16_t>(file.ReadWORD());
					h.m_nMaxHeight = static_cast<int16_t>(file.ReadWORD());
					if (h.m_nSolidHeight < BlockConfig::MinBlockY - 1 || h.m_nMaxHeight > BlockConfig::MaxBlockY || h.m_nMaxHeight < h.m_nSolidHeight) return;
				}
			}
			if (IsChunkColumnFirstLoaded)
			{
				if (!GetBlockWorld()->IsLightUpdateSuspended())
				{
					GetBlockWorld()->SuspendLightUpdate();
					bLightSuspended = true;
				}
			}

			while (!file.isEof())
			{
				int32_t chunkY_rs = static_cast<int32_t>(file.ReadDWORD());
				if (!(extended ? BlockConfig::IsSectionY(chunkY_rs) : (chunkY_rs >= 0 && chunkY_rs < 16))) break;

				{
					uint32_t nBlockCount = (uint32_t)file.ReadDWORD();

					if (nBlockCount > 0)
					{
						if (nBlockCount > 4096) break;
						sBlockId.clear();
						sBlockData.clear();
						CSameIntegerDecoder<uint16_t>::DecodeSameIntegerOfCount(file, sBlockId, 4096);
						CSameIntegerDecoder<uint32_t>::DecodeSameIntegerOfCount(file, sBlockData, 4096);
						if (sBlockId.size() != 4096 || sBlockData.size() != 4096) break;
						if (chunkY_rs == BlockConfig::MaxSectionY && std::any_of(sBlockId.begin() + ((BlockConfig::MaxBlockY % 16) + 1) * 256, sBlockId.end(), [](uint16_t id) { return id != 0; })) break;

						int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, chunkY_rs, chunkZ_rs);
						BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
						if (pChunk == NULL)
						{
							pChunk = GetChunk(packedChunkId_rs, true);
						}
						if (IsChunkColumnFirstLoaded && pChunk && !pChunk->HasBlocks())
						{
							uint32_t nCount = pChunk->m_blockIndices.size();
							pChunk->ReserveBlocks(nBlockCount);
							for (uint32_t i = 0; i < nCount; i++)
							{
								if (sBlockId[i] > 0)
								{
									BlockTemplate* pTemplate = GetBlockWorld()->GetBlockTemplate(sBlockId[i]);
									if (!pTemplate) continue;
									pChunk->LoadBlock(i, pTemplate);
									pChunk->SetBlockData(i, sBlockData[i]);
									nModifiedCount++;
								}
							}
						}
						else if (pChunk)
						{
							uint32_t nCount = pChunk->m_blockIndices.size();
							uint16_t chunkX_ws = (chunkX_rs << 4);
							int16_t chunkY_ws = chunkY_rs * 16;
							uint16_t chunkZ_ws = (chunkZ_rs << 4);
							for (uint32_t i = 0; i < nCount; i++)
							{
								int32_t blockIdx = pChunk->m_blockIndices[i];
								if (sBlockId[i] == 0)
								{
									if (blockIdx >= 0)
									{
										// delete old block
										Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
										if (curBlock.GetTemplate() && curBlock.GetTemplate()->IsMatchAttribute(BlockTemplate::batt_onload))
										{
											removeQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = curBlock.GetTemplateId();
										}

										uint16_t blockX, blockY, blockZ;
										UnpackBlockIndex(i, blockX, blockY, blockZ);
										uint16_t regionBlockX = chunkX_ws + blockX;
										int16_t regionBlockY = chunkY_ws + blockY;
										uint16_t regionBlockZ = chunkZ_ws + blockZ;
										SetBlockTemplateByIndex(regionBlockX, regionBlockY, regionBlockZ, NULL);
										nModifiedCount++;
									}
								}
								else
								{
									if (blockIdx >= 0)
									{
										Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
										bool bSameBlockId = curBlock.GetTemplateId() == sBlockId[i];
										bool bSameBlockData = curBlock.GetUserData() == sBlockData[i];
										if (!bSameBlockId || !bSameBlockData)
										{
											nModifiedCount++;
											BlockTemplate* pTemplate = GetBlockWorld()->GetBlockTemplate(sBlockId[i]);
											if (pTemplate)
											{
												uint16_t blockX, blockY, blockZ;
												UnpackBlockIndex(i, blockX, blockY, blockZ);
												uint16_t regionBlockX = chunkX_ws + blockX;
												int16_t regionBlockY = chunkY_ws + blockY;
												uint16_t regionBlockZ = chunkZ_ws + blockZ;

												if (!bSameBlockId)
												{
													if (curBlock.GetTemplate())
													{
														if (curBlock.GetTemplate()->IsMatchAttribute(BlockTemplate::batt_onload))
														{
															removeQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = curBlock.GetTemplateId();
															if (pTemplate->IsMatchAttribute(BlockTemplate::batt_onload))
															{
																addQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = sBlockId[i];
																if (sBlockData[i] != 0)
																	addDataQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = sBlockData[i];
															}
														}
													}
													else
													{
														OUTPUT_LOG("fatal error: apply chunk to invalid index\n");
													}
													SetBlockTemplateByIndex(regionBlockX, regionBlockY, regionBlockZ, pTemplate);
													SetBlockUserDataByIndex(regionBlockX, regionBlockY, regionBlockZ, sBlockData[i]);
												}
												else
												{
													if (!bSameBlockData)
													{
														modDataQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = sBlockData[i];
														SetBlockUserDataByIndex(regionBlockX, regionBlockY, regionBlockZ, sBlockData[i]);
													}
												}
											}
										}
									}
									else
									{
										// create the new block at given index
										BlockTemplate* pTemplate = GetBlockWorld()->GetBlockTemplate(sBlockId[i]);
										if (pTemplate)
										{
											nModifiedCount++;
											if (pTemplate->IsMatchAttribute(BlockTemplate::batt_onload))
											{
												addQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = sBlockId[i];
												if (sBlockData[i] != 0)
												{
													addDataQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = sBlockData[i];
												}
											}
											uint16_t blockX, blockY, blockZ;
											UnpackBlockIndex(i, blockX, blockY, blockZ);
											uint16_t regionBlockX = chunkX_ws + blockX;
											int16_t regionBlockY = chunkY_ws + blockY;
											uint16_t regionBlockZ = chunkZ_ws + blockZ;
											SetBlockTemplateByIndex(regionBlockX, regionBlockY, regionBlockZ, pTemplate);
											if (sBlockData[i] != 0)
											{
												SetBlockUserDataByIndex(regionBlockX, regionBlockY, regionBlockZ, sBlockData[i]);
											}
										}
									}
								}
							}
						}
						else
						{
							OUTPUT_LOG("error: ApplyMapChunkData failed because chunk does not exist.\n");
						}
					}
					else
					{
						if (!CSameIntegerDecoder<uint16_t>::SkipDecodeSameIntegerOfCount(file, 4096) ||
							!CSameIntegerDecoder<uint32_t>::SkipDecodeSameIntegerOfCount(file, 4096)) break;

						int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, chunkY_rs, chunkZ_rs);
						BlockChunk * pChunk = GetChunk(packedChunkId_rs, false);
						if (pChunk)
						{
							// clear this chunk if has any data
							uint32_t nCount = pChunk->m_blockIndices.size();
							uint16_t chunkX_ws = (chunkX_rs << 4);
							int16_t chunkY_ws = chunkY_rs * 16;
							uint16_t chunkZ_ws = (chunkZ_rs << 4);
							for (uint32_t i = 0; i < nCount; i++)
							{
								int32_t blockIdx = pChunk->m_blockIndices[i];
								if (blockIdx >= 0)
								{
									// delete old block
									nModifiedCount++;
									Block& curBlock = pChunk->GetBlockByIndex(blockIdx);
									if (curBlock.GetTemplate() && curBlock.GetTemplate()->IsMatchAttribute(BlockTemplate::batt_onload))
									{
										removeQueue[(extended ? chunkY_rs * 4096 + int(i) : int(i) * 16 + chunkY_rs)] = curBlock.GetTemplateId();
									}
									uint16_t blockX, blockY, blockZ;
									UnpackBlockIndex(i, blockX, blockY, blockZ);
									uint16_t regionBlockX = chunkX_ws + blockX;
									int16_t regionBlockY = chunkY_ws + blockY;
									uint16_t regionBlockZ = chunkZ_ws + blockZ;
									SetBlockTemplateByIndex(regionBlockX, regionBlockY, regionBlockZ, NULL);
								}
							}
						}
					}
				}
			}
		}
		if (IsChunkColumnFirstLoaded && nModifiedCount > 0)
		{
			SetChunkColumnTimeStamp(chunkX_rs << 4, chunkZ_rs << 4, 2);
			if (!m_pBlockWorld->RefreshChunkColumn(m_minChunkId_ws.x + chunkX_rs, m_minChunkId_ws.z + chunkZ_rs))
				m_pBlockWorld->GetLightGrid().SetColumnUnloaded(m_minChunkId_ws.x + chunkX_rs, m_minChunkId_ws.z + chunkZ_rs);
			/* NOT needed
			// refresh nearby chunk column if any, this fix a bug of lighting
			for (int i = -1; i <= 1; i++)
			{
				for (int j = -1; j <= 1; j++)
				{
					if (i != 0 && j != 0){
						if(!m_pBlockWorld->RefreshChunkColumn(m_minChunkId_ws.x + chunkX_rs + i, m_minChunkId_ws.z + chunkZ_rs + j))
							m_pBlockWorld->GetLightGrid().SetColumnUnloaded(m_minChunkId_ws.x + chunkX_rs + i, m_minChunkId_ws.z + chunkZ_rs + j);
					}
				}
			}*/
		}
		if (bLightSuspended)
			GetBlockWorld()->ResumeLightUpdate();
		if (extended && strcmp(sVersion, "chunkV2") == 0)
		{
			for (int z = 0; z < 16; ++z)
				for (int x = 0; x < 16; ++x)
					SetColumnHeight(chunkX_rs * 16 + x, chunkZ_rs * 16 + z, sky[z * 16 + x]);
		}
	}

	void BlockRegion::Load()
	{
		if (GetBlockWorld() && CanClear())
		{
			if (GetBlockWorld()->OnBeforeLoadBlockRegion(GetRegionX(), GetRegionZ()) != 0)
				return;

			if (!GetBlockWorld()->IsRemote())
			{
				// it is important that server mode always use sync mode or there may be empty chunks on client side. 
#ifndef EMSCRIPTEN_SINGLE_THREAD
				if (GetBlockWorld()->IsUseAsyncLoadWorld() && !GetBlockWorld()->IsServerWorld())
				{
					OUTPUT_LOG("Block loading region %d %d in Async mode\n", m_regionX, m_regionZ);
					// Serialize the handoff to the loader with script writes and clears.
					Scoped_WriteLock<BlockReadWriteLock> regionLock(m_readWriteLock, std::try_to_lock, __func__);
					if (!regionLock.locked() || !CanClear()) return;
					m_loading = true;
					StartAsyncRead();
				}
				else
#endif
				{
					OUTPUT_LOG("Block loading region %d %d in sync mode\n", m_regionX, m_regionZ);
					Scoped_WriteLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
					if (TryLoadFromFile(nullptr)) OnLoadWorldFinished();
				}
			}
			else
			{
				// for remote world, we will disable time stamp loading. 
				for (uint16 cx = 0; cx < 512; cx += 16)
				{
					for (uint16 cz = 0; cz < 512; cz += 16)
					{
						// SetChunkColumnTimeStamp(cx, cz, 1);
						SetChunkColumnTimeStamp(cx, cz, 0);
					}
				}
				GetBlockWorld()->OnLoadBlockRegion(GetRegionX(), GetRegionZ());
			}
		}
	}

	void BlockRegion::StartAsyncRead()
	{
#ifndef EMSCRIPTEN_SINGLE_THREAD
		try {
			m_thread = std::thread(&BlockRegion::LoadFromFile, this, nullptr);
		}
		catch (...) {
			// No worker owns the region. Read inline, then finish on the owner.
			OUTPUT_LOG("warning: cannot start region loader (%d,%d), loading inline\n", m_regionX, m_regionZ);
			LoadFromFile();
		}
#endif
	}

	bool BlockRegion::RetryLoad()
	{
		if (!m_loadFailed || !CanUnload() || !m_cacheLoadedSurface || !m_pBlockWorld) return false;
		Scoped_WriteLock<BlockReadWriteLock> worldLock(m_pBlockWorld->GetReadWriteLock(), __func__);
		{
			Scoped_WriteLock<BlockReadWriteLock> lock(m_readWriteLock, std::try_to_lock, __func__);
			if (!lock.locked() || !m_loadFailed || !CanUnload()) return false;
			// Keep the failed region locked while discarding partial parse data.
			ClearBlockData();
			m_chunkTimestamp.resize(32 * 32);
			m_sTag.clear();
			m_extendedFormat = false;
			m_nChunksLoaded = 0;
			m_loading = true;
			m_loadFailed = false;
#ifndef EMSCRIPTEN_SINGLE_THREAD
			if (m_pBlockWorld->IsUseAsyncLoadWorld() && !m_pBlockWorld->IsServerWorld())
			{
				StartAsyncRead();
				return true;
			}
#endif
			LoadFromFile();
		}
		OnLoadWorldFinished();
		return true;
	}

	void BlockRegion::OnFrameMove()
	{
		if (m_nEventAsyncLoadWorldFinished != 0)
			OnLoadWorldFinished();
		else if (m_loadFailed && m_loadAttempts && m_loadAttempts < 3 &&
			std::chrono::steady_clock::now() >= m_nextLoadRetry &&
			m_pBlockWorld->GetNumOfLockedBlockRegion() < 2)
			RetryLoad();
	}

	void BlockRegion::SetChunksLoaded(uint32 val)
	{
		m_nChunksLoaded = val;
	}

	void BlockRegion::ClearAllLight()
	{
		for (auto& entry : m_chunks)
		{
			BlockChunk * pChunk = entry.second;
			if (pChunk)
			{
				pChunk->ClearAllLight();
			}
		}
		for (uint16 cx = m_minChunkId_ws.x; cx < m_maxChunkId_ws.x; cx++)
		{
			for (uint16 cz = m_minChunkId_ws.z; cz < m_maxChunkId_ws.z; cz++)
			{
				if (m_pBlockWorld->GetLightGrid().IsChunkColumnLoaded(cx, cz))
				{
					m_pBlockWorld->GetLightGrid().SetColumnUnloaded(cx, cz);
					m_pBlockWorld->GetLightGrid().AddDirtyColumn(cx, cz);
				}
			}
		}
	}

	void BlockRegion::RefreshLightChunkColumns(uint16_t chunkX_ws, uint16_t chunkZ_ws, uint16_t chunksLength /*= 1*/)
	{
		for (uint16 x = 0; x < chunksLength; x++)
		{
			for (uint16 z = 0; z < chunksLength; z++)
			{
				uint16 rx = chunkX_ws - m_minChunkId_ws.x + x;
				uint16 rz = chunkZ_ws - m_minChunkId_ws.z + z;
				if (rx < 32 && rz < 32)
				{
					for (int ry : GetColumnSections(rx, rz))
					{
						auto nIndex = PackChunkIndex(rx, ry, rz);
						BlockChunk * pChunk = GetChunk(nIndex, false);
						if (pChunk)
						{
							pChunk->ClearLightMap();
						}
					}
					uint16_t cx = chunkX_ws + x;
					uint16_t cz = chunkZ_ws + z;
					if (m_pBlockWorld->GetLightGrid().IsChunkColumnLoaded(cx, cz))
					{
						m_pBlockWorld->GetLightGrid().SetColumnUnloaded(cx, cz);
						m_pBlockWorld->GetLightGrid().AddDirtyColumn(cx, cz);
					}
				}
			}
		}
	}

	uint32 BlockRegion::GetChunksLoaded() const
	{
		return m_nChunksLoaded;
	}

	// The callback can nest another load or unload the original region.
	// Restore only the thread-local owner, never a field on a stale region.
	static thread_local BlockRegion* checkingEntities = nullptr;

	HRESULT BlockRegion::RejectEntityLoad_s(BlockRegion* region)
	{
		if (region != checkingEntities) return E_FAIL;
		region->m_loadFailed = true;
		region->SetModified(false);
		return S_OK;
	}

	void BlockRegion::OnLoadWorldFinished()
	{
		if (m_nEventAsyncLoadWorldFinished > 0)
		{
			// A synchronous NPL load can finish while its caller still owns a
			// region write lock. Finishing a load must never release that lock.
			if (m_thread.joinable()) m_thread.join();
			Scoped_WriteLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
			// Keep clears and new imports out of callbacks until lighting and
			// terrain generation finish. Normal terrain APIs need IsLocked() false.
			const auto result = m_nEventAsyncLoadWorldFinished.exchange(LoadFinishing);
			m_loading = false;
			if (result == LoadError)
			{
				// Do not mark a partial parse as a player edit or load its entities.
				SetModified(false);
				if (m_cacheLoadedSurface)
				{
					++m_loadAttempts;
					m_nextLoadRetry = std::chrono::steady_clock::now() + std::chrono::seconds(m_loadAttempts == 1 ? 2 : 10);
				}
				m_nEventAsyncLoadWorldFinished = LoadIdle;
				return;
			}
			m_loadAttempts = 0;
			const bool suspend = !m_pBlockWorld->IsLightUpdateSuspended();
			if (suspend) m_pBlockWorld->SuspendLightUpdate();

			if (result == LoadSucceeded)
			{
				if (m_cacheLoadedSurface) m_pBlockWorld->CacheDistantRegion(*this, {});
				m_cacheLoadedSurface = false;
				int nSize = m_chunkTimestamp.size();
				for (int i = 0; i < nSize; ++i)
				{
					if (m_chunkTimestamp[i] == 0)
					{
						uint16_t z = i >> 5;
						uint16_t x = i - (z << 5);
						m_pBlockWorld->OnGenerateTerrain(m_regionX, m_regionZ, x, z);
					}
				}
			}
			else if (result == LoadMissing)
			{
				// region file not created before, we will need to call full generator
				m_pBlockWorld->OnGenerateTerrain(m_regionX, m_regionZ);
			}

			ValidateSavedLighting();
			for (unsigned column = 0; column < m_columnSections.size(); ++column)
			{
				const auto& sections = m_columnSections[column];
				if (!sections.empty() && std::all_of(sections.begin(), sections.end(), [&](int y) {
					const auto key = PackChunkIndex(column & 31, y, column >> 5);
					return GetChunk(key, false)->IsLightingInitialized() && !m_savedLightInputs.count(key);
				}))
					m_pBlockWorld->GetLightGrid().SetColumnPreloaded(m_regionX * 32 + (column & 31), m_regionZ * 32 + (column >> 5));
			}
			if (suspend) m_pBlockWorld->ResumeLightUpdate();

			Int16x3 minChunkId = m_minChunkId_ws;
			Int16x3 maxChunkId = m_maxChunkId_ws;
			bool bHasDirtyColumns = false;
			for (uint16 cx = m_minChunkId_ws.x; cx < m_maxChunkId_ws.x; cx++)
			{
				for (uint16 cz = m_minChunkId_ws.z; cz < m_maxChunkId_ws.z; cz++)
				{
					if (GetChunkColumnTimeStamp((cx & 31) * 16, (cz & 31) * 16) && m_pBlockWorld->IsChunkColumnInActiveRange(cx, cz) && !m_pBlockWorld->GetLightGrid().IsChunkColumnLoaded(cx, cz))
					{
						m_pBlockWorld->GetLightGrid().AddDirtyColumn(cx, cz);
						bHasDirtyColumns = true;
					}
				}
			}
			if (bHasDirtyColumns)
			{
				m_pBlockWorld->SetVisibleChunkDirty(true);
			}
			m_nEventAsyncLoadWorldFinished = LoadIdle;
			struct EntityLoadScope
			{
				BlockRegion* previous;
				~EntityLoadScope() { checkingEntities = previous; }
			} scope{checkingEntities};
			checkingEntities = this;
			m_pBlockWorld->OnLoadBlockRegion(GetRegionX(), GetRegionZ());
		}
	}

	void BlockRegion::OnUnloadWorld()
	{
		for (uint16 cx = m_minChunkId_ws.x; cx < m_maxChunkId_ws.x; cx++)
		{
			for (uint16 cz = m_minChunkId_ws.z; cz < m_maxChunkId_ws.z; cz++)
			{
				m_pBlockWorld->GetLightGrid().SetColumnUnloaded(cx, cz);
			}
		}
	}

	void BlockRegion::GetCenterBlockWs(Uint16x3* pPos)
	{
		*pPos = m_minBlockId_ws;
		pPos->x += BlockConfig::g_regionBlockDimX / 2;
		pPos->z += BlockConfig::g_regionBlockDimZ / 2;
	}

	const Uint16x3& BlockRegion::GetMinBlockWs()
	{
		return m_minBlockId_ws;
	}

	const Uint16x3& BlockRegion::GetMaxBlockWs()
	{
		return m_maxBlockId_ws;
	}


	const std::string& BlockRegion::GetIdentifier()
	{
		return m_sName;
	}

	void BlockRegion::SetIdentifier(const std::string& sID)
	{
		m_sName = sID;
	}

	int BlockRegion::GetTotalBytes()
	{
		if (m_nTotalBytes == 0)
			CalculateTotalBytes();
		return m_nTotalBytes;
	}


	void BlockRegion::CalculateTotalBytes()
	{
		int nBytes = 0;
		for (auto& entry : m_chunks)
		{
			BlockChunk * pChunk = entry.second;
			if (pChunk)
			{
				nBytes += pChunk->GetTotalBytes();
			}
		}
		for (const auto& column : m_heightColumns)
			if (column) nBytes += sizeof(HeightColumn);
		m_nTotalBytes = nBytes
			+ sizeof(BlockRegion)
			+ sizeof(BlockChunkPtr) * m_chunks.size()
			+ sizeof(unsigned char) * m_chunkTimestamp.size()
			+ sizeof(unsigned char) * m_biomes.size()
			;
	}


	bool BlockRegion::IsLocked()
	{
		return m_bIsLocked || m_loading || m_loadFailed;
	}

	void BlockRegion::SetLocked(bool bLocked)
	{
		if (bLocked)
		{
			if (!CanClear() || !m_readWriteLock.TryBeginWrite(__func__)) return;
			if (!CanClear())
			{
				EndWrite();
				return;
			}
			m_bIsLocked = true;
		}
		else if (IsRegionWriteOwner())
		{
			// LoadBlockAsync writes directly to chunks during a script-owned
			// batch. Invalidate earlier snapshots without dirtying clean loads.
			if (IsModified()) SetModified();
			m_bIsLocked = false;
			EndWrite();
		}
	}

	void BlockRegion::BeginRead()
	{
		m_readWriteLock.BeginRead();
	}

	void BlockRegion::EndRead()
	{
		m_readWriteLock.EndRead();
	}

	void BlockRegion::BeginWrite()
	{
		m_readWriteLock.BeginWrite();
	}

	void BlockRegion::EndWrite()
	{
		m_readWriteLock.EndWrite();
	}

	ParaEngine::BlockReadWriteLock& BlockRegion::GetReadWriteLock()
	{
		return m_readWriteLock;
	}

	const std::string& BlockRegion::GetTag()
	{
		return m_sTag;
	}

	void BlockRegion::SetTag(const std::string& sTag)
	{
		if (m_sTag != sTag && IsModified()) SetModified();
		m_sTag = sTag;
	}

	int BlockRegion::InstallFields(CAttributeClass* pClass, bool bOverride)
	{
		IAttributeFields::InstallFields(pClass, bOverride);
		pClass->AddField("RegionX", FieldType_Int, (void*)0, (void*)GetRegionX_s, NULL, NULL, bOverride);
		pClass->AddField("RegionZ", FieldType_Int, (void*)0, (void*)GetRegionZ_s, NULL, NULL, bOverride);
		pClass->AddField("ChunksLoaded", FieldType_Int, (void*)SetChunksLoaded_s, (void*)GetChunksLoaded_s, NULL, NULL, bOverride);
		pClass->AddField("TotalBytes", FieldType_Int, (void*)0, (void*)GetTotalBytes_s, NULL, NULL, bOverride);
		pClass->AddField("IsModified", FieldType_Bool, (void*)SetModified_s, (void*)IsModified_s, NULL, NULL, bOverride);
		pClass->AddField("HasBlockEdits", FieldType_Bool, NULL, (void*)HasBlockEdits_s, NULL, NULL, bOverride);
		pClass->AddField("MarkGeneratedDirty", FieldType_void, (void*)MarkGeneratedDirty_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("SaveToFile", FieldType_String, (void*)SaveToFile_s, (void*)0, NULL, NULL, bOverride);
		pClass->AddField("LoadFromFile", FieldType_String, (void*)LoadFromFile_s, (void*)0, NULL, NULL, bOverride);
		pClass->AddField("Tag", FieldType_String, (void*)SetTag_s, (void*)GetTag_s, NULL, NULL, bOverride);
		pClass->AddField("LastClearSucceeded", FieldType_Bool, NULL, (void*)LastClearSucceeded_s, NULL, "", bOverride);
		pClass->AddField("DeleteAllBlocks", FieldType_void, (void*)DeleteAllBlocks_s, NULL, NULL, "", bOverride);
		pClass->AddField("IsRegionWriteOwner", FieldType_Bool, NULL, (void*)IsRegionWriteOwner_s, NULL, "", bOverride);
		pClass->AddField("LoadFailed", FieldType_Bool, nullptr, (void*)HasLoadFailed_s, nullptr, nullptr, bOverride);
		pClass->AddField("RejectEntityLoad", FieldType_void, (void*)RejectEntityLoad_s, nullptr, nullptr, nullptr, bOverride);
		pClass->AddField("IsLocked", FieldType_Bool, (void*)SetLocked_s, (void*)IsLocked_s, NULL, NULL, bOverride);
		pClass->AddField("ClearAllLight", FieldType_void, (void*)ClearAllLight_s, NULL, NULL, "", bOverride);
		pClass->AddField("RefreshLightChunkColumns", FieldType_Vector3, (void*)RefreshLightChunkColumns_s, (void*)0, NULL, NULL, bOverride);

		return S_OK;
	}
}
