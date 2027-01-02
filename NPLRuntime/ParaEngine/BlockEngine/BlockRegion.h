#pragma once
#include <stdint.h>
#include <vector>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <unordered_map>
#include <luabind/luabind.hpp>
#include <luabind/object.hpp>
#include <thread>
#include "BlockReadWriteLock.h"
#include "BlockConfig.h"
#include "BlockCommon.h"
#include "BlockChunk.h"
#include "IAttributeFields.h"
#include "ChunkMaxHeight.h"

namespace ParaEngine
{
	struct RegionSaveSnapshot;
	// Only the positions occupied by fixed entities are required from RAW.
	using RegionBlockChecks = std::unordered_map<uint32_t, uint16_t>;
	uint32_t RegionBlockKey(int x, int y, int z);
	// Detached on the world thread. Save workers cannot consult the live
	// NPL state, block templates or the currently open world.
	struct RegionXmlRules
	{
		std::string privateKey;
		bool legacyHeight = false;
		bool offline = false;
		std::unordered_map<uint16_t, uint16_t> remap;
		std::unordered_map<std::string, uint16_t> defaultIds;
		std::unordered_map<std::string, bool> regional; // true for fixed block entities
		std::unordered_map<int, std::string> blocks, items;
	};
	struct RegionSaveCursor;
	class VerticalChunkIterator;
	class BlockRegion;
	class BlockChunk;

	/**
	* 512*512 region
	*/
	class BlockRegion : public IAttributeFields
	{
	public:
		BlockRegion(int16_t regionX, int16_t regionZ, CBlockWorld* pBlockWorld);

		virtual ~BlockRegion();

		ATTRIBUTE_DEFINE_CLASS(BlockRegion);
		/** this class should be implemented if one wants to add new attribute. This function is always called internally.*/
		virtual int InstallFields(CAttributeClass* pClass, bool bOverride);

		ATTRIBUTE_METHOD1(BlockRegion, GetRegionX_s, int*) { *p1 = cls->GetRegionX(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, GetRegionZ_s, int*) { *p1 = cls->GetRegionZ(); return S_OK; }

		ATTRIBUTE_METHOD1(BlockRegion, GetChunksLoaded_s, int*) { *p1 = cls->GetChunksLoaded(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, SetChunksLoaded_s, int) { cls->SetChunksLoaded((uint32)p1); return S_OK; }

		ATTRIBUTE_METHOD1(BlockRegion, HasLoadFailed_s, bool*) { *p1 = cls->HasLoadFailed(); return S_OK; }
		// NPL checks the actual entity source (including private-world
		// ownership) in the synchronous region-loaded callback.
		ATTRIBUTE_METHOD(BlockRegion, RejectEntityLoad_s);
		ATTRIBUTE_METHOD1(BlockRegion, IsLocked_s, bool*) { *p1 = !cls->CanClear(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, IsRegionWriteOwner_s, bool*) { *p1 = cls->IsRegionWriteOwner(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, SetLocked_s, bool) { cls->SetLocked(p1); return S_OK; }

		ATTRIBUTE_METHOD1(BlockRegion, IsModified_s, bool*) { *p1 = cls->IsModified(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, HasBlockEdits_s, bool*) { *p1 = cls->HasBlockEdits(); return S_OK; }
		ATTRIBUTE_METHOD(BlockRegion, MarkGeneratedDirty_s) { cls->SetModified(true, false); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, SetModified_s, bool) { cls->SetModified(p1); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, LoadFromFile_s, const char*) { return cls->TryLoadFromFile(p1) && !cls->HasLoadFailed() ? S_OK : E_FAIL; }
		ATTRIBUTE_METHOD1(BlockRegion, SaveToFile_s, const char*) { cls->SaveToFile(p1); return S_OK; }
		
		ATTRIBUTE_METHOD1(BlockRegion, GetTag_s, const char**) { *p1 = cls->GetTag().c_str(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, SetTag_s, const char*) { cls->SetTag(p1); return S_OK; }


		ATTRIBUTE_METHOD(BlockRegion, DeleteAllBlocks_s) { cls->DeleteAllBlocks(); return S_OK; }
		
		ATTRIBUTE_METHOD1(BlockRegion, GetTotalBytes_s, int*) { *p1 = cls->GetTotalBytes(); return S_OK; }


		ATTRIBUTE_METHOD(BlockRegion, ClearAllLight_s) { cls->ClearAllLight(); return S_OK; }
		ATTRIBUTE_METHOD1(BlockRegion, RefreshLightChunkColumns_s, Vector3) { cls->RefreshLightChunkColumns((uint16_t)p1.x, (uint16_t)p1.y, (uint16_t)p1.z); return S_OK; }

	public:
		virtual const std::string& GetIdentifier();
		virtual void SetIdentifier(const std::string& sID);

		/* if locked, all block access functions takes no effect. Since it is either being loaded or saved asynchronously. */
		bool IsLocked();
		bool HasLoadFailed() const { return m_loadFailed; }
		bool IsLoading() const { return m_loading && !m_loadFailed; }
		bool CanUnload() const { return !m_bIsLocked && !m_loading && m_nEventAsyncLoadWorldFinished == LoadIdle; }
		void SetLocked(bool bLocked);
		bool IsRegionWriteOwner() { return m_bIsLocked && m_readWriteLock.IsCurrentThreadHasWriterLock(); }
		bool TryLoadFromFile(const char* filename);

		/**
		@param x,z:  range in [0,512), y range in [0,256)
		@param bNeedUpdate: during loading from file, bNeedUpdate is false.
		*/
		void SetBlockTemplateByIndex(uint16_t x_rs, int32_t y_rs, uint16_t z_rs, BlockTemplate* pTemplate);

		void RefreshBlockTemplateByIndex(uint16_t x_rs, int32_t y_rs, uint16_t z_rs, BlockTemplate* pTemplate);

		uint32_t GetBlockTemplateIdByIndex(int16_t x, int32_t y, int16_t z);

		BlockTemplate* GetBlockTemplateByIndex(int16_t x, int32_t y, int16_t z);

		//user date is a uint32 value,
		//params are in region space,  x,z range in [0,512), y range in [0,256)
		void SetBlockUserDataByIndex(int16_t x, int32_t y, int16_t z, uint32_t data);

		uint32_t GetBlockUserDataByIndex(int16_t x, int32_t y, int16_t z);

		/** Remove a given block material from a block face.
		* @param nFaceIndex: if -1, we will remove all materials from the block
		* @param nMaterialID: global unique material id in CBlockMaterialManager
		*/
		bool SetBlockMaterial(uint16_t x, int32_t y, uint16_t z, int16_t nFaceId, int32_t nMaterial);

		/** Remove a given block material from a block face.
		* @param nFaceIndex: if -1, we will remove all materials from the block
		* @return -1 if not found
		*/
		int32_t GetBlockMaterial(uint16_t x, int32_t y, uint16_t z, int16_t nFaceId);

		/** set chunk column time stamp. usually 0 for non-generated. 1 for generated.
		this is usually called by world generators, so that we will not generate again next time we load the world. */
		void SetChunkColumnTimeStamp(uint16_t x_rs, uint16_t z_rs, uint16_t nTimeStamp);

		/** get the time stamp of for the given chunk column
		0 means not available, 1 means loaded before*/
		uint16_t GetChunkColumnTimeStamp(uint16_t x, uint16_t z);

		bool IntersectBlock(int16_t blockX, int32_t blockY, int16_t blockZ, uint32_t filter);

		//Get region x index
		inline int16_t GetRegionX() { return m_regionX; }

		//Get region Z index
		inline int16_t GetRegionZ() { return m_regionZ; }

		//Get the height of highest soiled block
		const ChunkMaxHeight* GetHighestBlock(uint16_t blockIdX_rs, uint16_t blockIdZ_rs) const;
		void SetColumnHeight(uint16_t x, uint16_t z, const ChunkMaxHeight& height);

		//return neighbor state as a 32bit mask value.
		//if neighbor is not in current region we'll set the neighbor state as empty
		uint32_t QueryApproxNeighborBlockState(const Int16x3& blockPos);

		//return null if block not exist
		//note:do *not* hold a permanent reference of the return value,underlying
		//block address may change after SetBlockTemplate()!
		Block* GetBlock(uint16_t x_rs, int32_t y_rs, uint16_t z_rs);

		void SaveToFile(const char* sFilename = NULL);

		// Main thread only. A later edit invalidates a prepared RAW even
		// if the region was already dirty or its coordinates were reused.
		uint64_t GetSaveGeneration() const { return m_saveGeneration.load(std::memory_order_relaxed); }
		// True with a nonempty cursor means the next frame must resume the
		// capture. The caller re-resolves the region and generation first.
		bool CaptureSaveSnapshot(RegionSaveSnapshot& out, std::shared_ptr<RegionSaveCursor>& cursor,
			std::chrono::steady_clock::time_point deadline);
		bool SavePrepared(const RegionSaveSnapshot& snapshot, const std::string& physicalTempPath);
		// Owner thread only, after the journal worker publishes the RAW.
		bool AcceptPublishedSave(const RegionSaveSnapshot& snapshot);

		void Load();
		// Owner thread only. Retry the original world, never a script import.
		bool RetryLoad();
		// Return the physical bytes validated without a live world or callbacks.
		// Optional expected IDs are consumed while matching the decoded cells.
		static bool ReadRegionRaw(const std::string& path, int size, std::string& bytes,
			RegionBlockChecks* checks = nullptr, const RegionXmlRules* rules = nullptr);
		static bool ReadRegionXml(const std::string& path, int size, std::string& bytes,
			int key = -1, const RegionXmlRules* rules = nullptr, RegionBlockChecks* checks = nullptr);
		// Empty paths mean the member is absent. An entity-only update may
		// still require the unchanged terrain from the published layer.
		static bool ReadRegionPair(const std::string& xmlPath, int xmlSize, const std::string& rawPath, int rawSize,
			int key, const RegionXmlRules* rules, std::string& xmlBytes, std::string& rawBytes);
		bool NeedsFileProtection() const { return m_loadFailed || m_loadAttempts != 0; }

		// called every frame move 
		void OnFrameMove();

		void OnLoadWorldFinished();
		void OnUnloadWorld();

		bool CanClear() const { return CanUnload() && !m_loadFailed; }
		void DeleteAllBlocks();
		bool LastClearSucceeded() const { return m_lastClearSucceeded; }
		ATTRIBUTE_METHOD1(BlockRegion, LastClearSucceeded_s, bool*) { *p1 = cls->LastClearSucceeded(); return S_OK; }

		bool RefreshAllLightsInColumn(uint16_t chunkX_ws, uint16_t chunkZ_ws);

		/** call this function when you make lots of changes to blocks when light is suspended. */
		void RefreshLightChunkColumns(uint16_t chunkX_ws, uint16_t chunkZ_ws, uint16_t chunksLength = 1);

		void GetBlocksInChunk(uint16_t chunkX_ws, uint16_t chunkZ_ws, int16_t startChunkY, int16_t endChunkY,
			uint32_t matchtype, const luabind::adl::object& result, int32_t& blockCount);
		void GetBlocksInChunk(uint16_t chunkX_ws, uint16_t chunkZ_ws, uint32_t verticalSectionFilter,
			uint32_t matchtype, const luabind::adl::object& result, int32_t& blockCount);

		const std::string& GetMapChunkData(uint32_t chunkX, uint32_t chunkZ, bool bIncludeInit, uint32_t verticalSectionFilter = 0xffff, const std::vector<int16_t>* sections = nullptr);

		void ApplyMapChunkData(uint32_t chunkX, uint32_t chunkZ, uint32_t verticalSectionFilter, const std::string& chunkData, const luabind::adl::object& output, bool extended = false);

		// call this function when this chunk is modified
		void SetChunkDirty(int32_t packedChunkID, bool isDirty);
		// this function is only called when neighbor block on the adjacent boundary to this chunk is dirty. 
		// This chunk may or may not be modified. 
		void SetChunkDirtyByNeighbor(int32_t packedChunkID);
		void SetChunkLightDirty(int32_t packedChunkID);

		inline uint16_t GetPackedRegionIndex()
		{
			return m_regionX + (m_regionZ << 6);
		}

		Block* GetBlock(int32_t chunkId, Uint16x3& blockID_r);

		BlockChunk* GetChunk(int32_t packedChunkID, bool createIfNotExist);

		/** whether modified. */
		bool IsModified();
		/** set modified. */
		// Generated terrain still belongs in a save, but must not block recovery.
		bool HasBlockEdits() const { return m_hasBlockEdits; }
		void SetModified(bool bModified = true, bool blockEdit = true);
		uint64_t DistantSource() const { return m_sectionCacheGeneration; }
        uint64_t DistantRevision(int x, int z) const {
            return m_distantRevisions[((x & 511) >> 6) + (((z & 511) >> 6) * 8)].load(std::memory_order_relaxed);
        }
		std::array<uint64_t,64> DistantRevisions() const {
            std::array<uint64_t,64> result;
            for(size_t i=0;i<result.size();++i) result[i]=m_distantRevisions[i].load(std::memory_order_relaxed);
            return result;
        }

		uint32 GetChunksLoaded() const;
		void SetChunksLoaded(uint32 val);

		/** total number of bytes that this region occupies */
		int GetTotalBytes();
		void CalculateTotalBytes();

		/** get the world space position for the center block. */
		void GetCenterBlockWs(Uint16x3* pPos);
		const Uint16x3& GetMinBlockWs();
		const Uint16x3& GetMaxBlockWs();


		void SetSectionOccupied(const Uint16x3& local, bool occupied);
		void GetOccupiedSections(int minX, int minY, int minZ, int maxX, int maxY, int maxZ, std::vector<Uint16x3>& out) const;
		std::vector<int16_t> GetColumnSections(uint16_t chunkX, uint16_t chunkZ) const
		{
			std::lock_guard<std::mutex> guard(m_sectionsMutex);
			return m_columnSections[(chunkX & 31) + ((chunkZ & 31) << 5)];
		}
		void ClearAllLight();
	private:
		// Reuse hashes for shared neighbors for the duration of one save or validation.
		struct LightInputs {
			std::unordered_map<BlockChunk*, uint64_t> geometry;
			std::unordered_map<uint64_t, uint64_t> sky;
		};
		uint64_t GetLightInputHash(BlockChunk& chunk, LightInputs& inputs);
		std::unordered_map<uint32_t, uint64_t> m_savedLightInputs;
		void ValidateSavedLighting();
	public:

		/** refresh chunks include one type block*/
		void SetChunksDirtyByBlockTemplate(uint16_t templateId);

		/** this function is only valid, when the block region is locked. this function is extremely fast. and it does not do light calculation. */
		void LoadBlockAsync(uint16_t x_rs, int32_t y_rs, uint16_t z_rs, uint16_t blockId, uint32_t userData);
	private:
		Block* CreateBlock(Uint16x3& blockID_r);

		//return false if block not exist
		bool SetBlockToAir(int32_t chunkId, Uint16x3& blockId_r);


		BlockChunk* CreateNewChunk(int32_t chunkIndex);

		bool IsChunkDirty(int32_t packedChunkID);

		void CheckNeighborChunkDirty(Uint16x3& blockId_rs);

		void SetNeighborChunkDirty(Uint16x3& neighborChunkId_ws);

		void UpdateBlockHeightMap(Uint16x3& blockId_rs, bool isRemove, bool isTransparent);

		CBlockWorld* GetBlockWorld();

		void LoadFromFile(const char* sFilename = NULL);

		void BeginRead();
		void EndRead();
		void BeginWrite();
		void EndWrite();

		/** get read write lock of this region. */
		BlockReadWriteLock& GetReadWriteLock();

		/** user defined custom data that can be set via scripting interface. */
		const std::string& GetTag();
		void SetTag(const std::string& sTag);
		
	private:
		bool SerializeForSave(RegionSaveCursor& cursor);
		bool PublishSave(const std::string& staging, const std::string& filename, bool extended);
		void CompleteSave(const std::string& filename, bool extended);

		void StartAsyncRead();
		void ClearBlockData();
		struct RawChecks;
		void ParseRegion(CParaFile* pFile, RawChecks* checks = nullptr);
		void ParserFile(CParaFile* pFile, RawChecks* checks);
		void ParserFile1_0(CParaFile* pFile, RawChecks* checks);



		friend class BlockChunk;
		friend class RenderableChunk;

		typedef BlockChunk* BlockChunkPtr;
		// 32*32*16 chunks
		std::unordered_map<uint32_t, BlockChunkPtr> m_chunks;
		mutable std::mutex m_sectionsMutex;
		uint64_t m_sectionCacheGeneration;
		std::array<std::atomic<uint64_t>, 64> m_distantRevisions{};
		std::map<int16_t, std::array<uint32_t, 32>> m_occupiedRows;
		std::array<std::vector<int16_t>, 1024> m_columnSections;

		/** 0 means not available, 1 means loaded before*/
		std::vector<unsigned char> m_chunkTimestamp;

		/** 512*512 biomes values*/
		std::vector<unsigned char> m_biomes;

		//store the highest block 
		//first is highest block,second is highest solid block
		using HeightColumn = std::array<ChunkMaxHeight, 16 * 16>;
		std::array<std::unique_ptr<HeightColumn>, 32 * 32> m_heightColumns;
		ChunkMaxHeight& WritableHeight(uint16_t x, uint16_t z);

		/** total number of bytes that this region occupies */
		int m_nTotalBytes;

		/** whether block is modified or not */
		std::atomic<bool> m_bIsModified;
		std::atomic<bool> m_hasBlockEdits{false};
		std::atomic<uint64_t> m_saveGeneration;

		Int16x3 m_minChunkId_ws;
		Int16x3 m_maxChunkId_ws;

		Uint16x3 m_minBlockId_ws;
		Uint16x3 m_maxBlockId_ws;

		int16_t m_regionX;
		int16_t m_regionZ;
		CBlockWorld* m_pBlockWorld;

		/* if locked, all block access functions takes no effect. Since it is either being loaded or saved asynchronously. */
		std::atomic<bool> m_bIsLocked;
		std::atomic<bool> m_loading{false};
		bool m_lastClearSucceeded = false;
		bool m_extendedFormat = false;
		/** read-write lock. */
		BlockReadWriteLock m_readWriteLock;

		std::thread m_thread;
		enum LoadEvent { LoadFinishing = -1, LoadIdle, LoadSucceeded, LoadMissing, LoadError };
		std::atomic<LoadEvent> m_nEventAsyncLoadWorldFinished{LoadIdle};
		std::atomic<bool> m_loadFailed{false};
		bool m_cacheLoadedSurface = false;
		bool m_retryStaged = false;
		unsigned m_loadAttempts = 0;
		std::chrono::steady_clock::time_point m_nextLoadRetry{};
		uint32 m_nChunksLoaded;

		std::string m_sName;

		/** user defined custom data that can be set via scripting interface. */
		std::string m_sTag;
	};


}
