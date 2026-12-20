//-----------------------------------------------------------------------------
// Class:	Building vertex in worker thread
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2014.11.6
/*
UploadPendingChunksToDevice() generally takes only 500 us per chunk. hence function only takes 0.5-2 ms. 
ProcessOneChunk() is most time consuming. takes 20-30ms per chunk (typically 3000-4000 rect faces). We need to break large chunk rebuild into smaller ones. 
*/
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "util/CSingleton.h"
#include "RenderableChunk.h"
#include "BlockWorld.h"
#include "ParaTime.h"
#include "ChunkVertexBuilderManager.h"
#include "CoroutineThread.h"

using namespace ParaEngine;

// define to output log for debugging. 
// #define PRINT_CHUNK_LOG

ParaEngine::ChunkVertexBuilderManager::ChunkVertexBuilderManager()
	:m_nMaxPendingChunks(4), m_nMaxUploadingChunks(4), m_bChunkThreadStarted(false),
	m_nMaxChunksToUploadPerTick(8), m_nMaxBytesToUploadPerTick(4*1024*1024), m_pBlockWorld(nullptr)
{

}

ParaEngine::ChunkVertexBuilderManager::~ChunkVertexBuilderManager()
{
	
}

ChunkVertexBuilderManager& ParaEngine::ChunkVertexBuilderManager::GetInstance()
{
	return *(CAppSingleton<ChunkVertexBuilderManager>::GetInstance());
}

bool ParaEngine::ChunkVertexBuilderManager::AddChunk(RenderableChunk* pChunk)
{
	std::unique_lock<std::mutex> Lock_(m_mutex);
	// Keep the normal block and edit queues unchanged. During a clean
	// conversion the worker may run ahead, still under the upload budget.
	const int extra = pChunk && pChunk->HasRealWorldState() && pChunk->DetailPending() && !pChunk->IsDirty() ? 12 : 0;
	if (!m_bChunkThreadStarted || (int)m_pendingChunks.size() >= m_nMaxPendingChunks + extra ||
		(int)m_pendingUploadChunks.size() >= m_nMaxUploadingChunks + extra)
		return false;
	// An upload deferred by the frame budget still owns the builder buffer.
	// A reused chunk may already be dirty again when the old upload retires.
	if (pChunk && !pChunk->IsBuildingBuffer() &&
		std::find(m_pendingUploadChunks.begin(), m_pendingUploadChunks.end(), pChunk) == m_pendingUploadChunks.end())
	{
		bool bLastReadyOrEmpty = pChunk->IsReadyOrEmpty();
		pChunk->SetChunkBuildState(RenderableChunk::ChunkBuild_RequestRebuild);
		if (bLastReadyOrEmpty)
			pChunk->IsDirtyByBlockChange(pChunk->GetIsDirtyByBlockChange());
		else
			pChunk->IsDirtyByBlockChange(pChunk->IsDirtyByBlockChange() || pChunk->GetIsDirtyByBlockChange());
		m_pendingChunks.push_back(pChunk);
		Lock_.unlock();
#ifndef EMSCRIPTEN_SINGLE_THREAD
		m_chunk_request_signal.notify_one();
#endif
		return true;
	}
	return false;
}

void ParaEngine::ChunkVertexBuilderManager::RemovePendingChunks(std::set<RenderableChunk*>* pExcludeList)
{
	std::lock_guard<std::mutex> Lock_(m_mutex);
	for (auto it = m_pendingChunks.begin(); it != m_pendingChunks.end();)
	{
		auto* chunk = *it;
		const auto state = chunk->GetChunkBuildState();
		if (state == RenderableChunk::ChunkBuild_Rebuilding || (pExcludeList && pExcludeList->count(chunk)))
		{
			++it;
			continue;
		}
		// A cancelled request has no worker left to retire its building flag.
		if (state == RenderableChunk::ChunkBuild_RequestRebuild)
			chunk->SetChunkBuildState(chunk->IsDirty() ? RenderableChunk::ChunkBuild_empty : RenderableChunk::ChunkBuild_Ready);
		it = m_pendingChunks.erase(it);
	}
}

void ParaEngine::ChunkVertexBuilderManager::Cleanup()
{
	{
		std::lock_guard<std::mutex> Lock_(m_mutex);
		m_bChunkThreadStarted = false;
	}
#ifndef EMSCRIPTEN_SINGLE_THREAD
	if (m_chunk_build_thread.joinable())
	{
		m_chunk_request_signal.notify_one();
		// An in-flight build may need to reacquire the world lock after a yield.
		Scoped_WriterUnlock<> unlock_(m_pBlockWorld->GetReadWriteLock());
		m_chunk_build_thread.join();
	}
#endif
	// The last build can publish an upload until join returns.
	std::lock_guard<std::mutex> Lock_(m_mutex);
	for (auto* chunk : m_pendingChunks)
		chunk->SetChunkBuildState(RenderableChunk::ChunkBuild_empty);
	for (auto* chunk : m_pendingUploadChunks)
		chunk->SetChunkBuildState(RenderableChunk::ChunkBuild_empty);
	m_pendingUploadChunks.clear();
	m_pendingChunks.clear();
	m_pBlockWorld = nullptr;
}

void ParaEngine::ChunkVertexBuilderManager::UploadPendingChunksToDevice()
{
	int nChunkCount = 0;
	int nByteCount = 0;
	// Only use the short burst for clean mode conversions on desktop defaults.
	// Explicit streaming budgets and edits keep their original limits.
	bool burst = m_nMaxChunksToUploadPerTick == 8 && m_nMaxBytesToUploadPerTick == 4*1024*1024;
#ifdef PRINT_CHUNK_LOG
	int64 nFromTime = GetTimeUS();
#endif
	while (true)
	{
		RenderableChunk* pChunk = NULL;
		{
			std::lock_guard<std::mutex> Lock_(m_mutex);
			if (m_pendingUploadChunks.empty())
				break;
			std::stable_sort(m_pendingUploadChunks.begin(), m_pendingUploadChunks.end(), [](RenderableChunk* a, RenderableChunk* b){
				return (a->IsDirtyByBlockChange() && !b->IsDirtyByBlockChange());
			});
			for (auto iter = m_pendingUploadChunks.begin(); iter != m_pendingUploadChunks.end();)
			{
				pChunk = *iter;
				bool bShouldBatchLoadChunk = false;
				int nPendingCount = m_pendingChunks.size();
				bool bDiryBlockBlockChange = pChunk->IsDirtyByBlockChange();
				if (!pChunk->IsDirty() && pChunk->GetChunkViewDistance()<3 && (nPendingCount > 0)
					&& (int)m_pendingUploadChunks.size() < max((int)4, m_nMaxUploadingChunks) )
				{
					// we will handle a very special case here, where pending chunks are neighbors of the uploaded chunks.
					// in such case, we will try to wait until neighbor chunks are also uploaded together 
					// in the same render tick to remove possible visual defects introduced.
					for (RenderableChunk* pPendingChunk : m_pendingChunks)
					{
						auto dPos = pChunk->GetChunkPosWs();
						dPos.Subtract(pPendingChunk->GetChunkPosWs());
						dPos.Abs();
						if ((dPos.x + dPos.y + dPos.z) == 1 && (bDiryBlockBlockChange || pPendingChunk->IsDirtyByBlockChange()))
						{
							bShouldBatchLoadChunk = true;
							break;
						}
					}
					if (!bShouldBatchLoadChunk && !bDiryBlockBlockChange)
					{
						// also compare with current uploading chunks just in case it contains adjacent chunk with dirty blocks.
						for (auto iter1 = m_pendingUploadChunks.begin(); iter1 != iter && iter1 != m_pendingUploadChunks.end(); iter1++)
						{
							auto pChunk1 = *iter1;
							if (pChunk != pChunk1 && pChunk1->IsDirtyByBlockChange())
							{
								auto dPos = pChunk->GetChunkPosWs();
								dPos.Subtract(pChunk1->GetChunkPosWs());
								dPos.Abs();
								if ((dPos.x + dPos.y + dPos.z) == 1)
								{
									bShouldBatchLoadChunk = true;
									break;
								}
							}
						}
					}
				}
				if (!bShouldBatchLoadChunk){
					iter = m_pendingUploadChunks.erase(iter);
					break;
				}
				else{
					pChunk = NULL;
					++iter;
				}
			}
		}
		if (pChunk)
		{
#ifdef PRINT_CHUNK_LOG
			Uint16x3 posChunk = pChunk->GetChunkPosWs();
			OUTPUT_LOG("UploadPendingChunksToDevice: %d %d %d \n", posChunk.x, posChunk.y, posChunk.z);
#endif
			burst = burst && pChunk->HasRealWorldState() && pChunk->DetailPending() && !pChunk->IsDirtyByBlockChange();
			if (!pChunk->IsDirty() && pChunk->GetChunkBuildState() == RenderableChunk::ChunkBuild_RequestBufferUpload)
			{
				// only upload when the chunk is not dirty. 
				pChunk->UploadFromMemoryToDeviceBuffer();
#ifdef PRINT_CHUNK_LOG
				OUTPUT_LOG("uploaded face count: %d\n", (int)pChunk->GetTotalFaceCount());
#endif
			}
			else
			{
				// if chunk is dirty again, possibly reused when camera moved, we will not upload the buffer. 
				if (pChunk->IsDirty())
				{
					pChunk->ReleaseVertexBuffers();
					pChunk->ClearRenderTasks();
					pChunk->ClearBuilderBuffer();
				}
			}
			std::lock_guard<std::mutex> Lock_(m_mutex);
			pChunk->SetChunkBuildState(RenderableChunk::ChunkBuild_Ready);
			nByteCount += pChunk->GetVertexBufferBytes();
			++nChunkCount;
			const int scale = burst ? 2 : 1;
			if (nChunkCount >= m_nMaxChunksToUploadPerTick * scale || nByteCount >= m_nMaxBytesToUploadPerTick * scale)
				break;
		}
		else
			break;
	}
#ifdef PRINT_CHUNK_LOG
	if (nChunkCount > 0)
		OUTPUT_LOG("UploadPendingChunksToDevice: %d uploaded. Used time:%d us\n", (int)nChunkCount, (int)(GetTimeUS() - nFromTime));
#endif
	m_lastUploadBytes = nByteCount;
	m_lastUploadCount = nChunkCount;
}

int ParaEngine::ChunkVertexBuilderManager::GetPendingChunksCount()
{
	std::lock_guard<std::mutex> Lock_(m_mutex);
	int nSize = m_pendingChunks.size();
	return nSize;
}

void ParaEngine::ChunkVertexBuilderManager::StartChunkBuildThread(CBlockWorld* pBlockWorld)
{
	std::lock_guard<std::mutex> Lock_(m_mutex);
	if (!m_bChunkThreadStarted)
	{
		m_pBlockWorld = pBlockWorld;
		m_bChunkThreadStarted = true;
#ifndef EMSCRIPTEN_SINGLE_THREAD
		m_chunk_build_thread = std::thread(std::bind(&ChunkVertexBuilderManager::ChunkBuildThreadProc, this));
#else
		// Single-threaded WASM rebuilds budgeted chunks directly in BlockWorldClient::CheckRebuildVisibleChunks;
		// avoid spawning an idle 10ms polling coroutine.
#endif
	}
}

int ParaEngine::ChunkVertexBuilderManager::ProcessOneChunk(Scoped_ReadLock<BlockReadWriteLock>& ReadWriteLock_)
{
	RenderableChunk* pChunkToBuild = NULL;
	{
		std::lock_guard<std::mutex> Lock_(m_mutex);
		if (!m_bChunkThreadStarted || m_pendingChunks.empty())
			return 0;
		for (auto itCur = m_pendingChunks.begin(); itCur != m_pendingChunks.end();)
		{
			RenderableChunk* pChunk = *itCur;
			if (pChunk)
			{
				if (!pChunk->IsBuildingBuffer())
				{
					itCur = m_pendingChunks.erase(itCur);
					continue;
				}
				else if (pChunkToBuild == NULL)
				{
					pChunk->SetChunkBuildState(RenderableChunk::ChunkBuild_Rebuilding);
					pChunkToBuild = pChunk;
				}
			}
			itCur++;
		}
	}
	if (pChunkToBuild)
	{
#ifdef PRINT_CHUNK_LOG
		int64 nFromTime = GetTimeUS();
#endif
		int nCpuYieldCount = 0;
		pChunkToBuild->RebuildRenderBufferToMemory(&ReadWriteLock_, &nCpuYieldCount);
#ifdef PRINT_CHUNK_LOG
		Uint16x3 posChunk = pChunkToBuild->GetChunkPosWs();
		OUTPUT_LOG("chunk rebuild: %d %d %d time: %d us cpu yieldtime: %d\n", (int)posChunk.x, (int)posChunk.y, (int)posChunk.z, (int)(GetTimeUS() - nFromTime), (int)nCpuYieldCount);
#endif
		{
			std::lock_guard<std::mutex> Lock_(m_mutex);
			m_pendingChunks.erase(std::remove(m_pendingChunks.begin(), m_pendingChunks.end(), pChunkToBuild), m_pendingChunks.end());
			// move from pending chunks to upload chunks. 
			pChunkToBuild->SetChunkBuildState(RenderableChunk::ChunkBuild_RequestBufferUpload);
			m_pendingUploadChunks.push_back(pChunkToBuild);
		}
		return 1;
	}
	return 0;
}

#ifndef EMSCRIPTEN_SINGLE_THREAD
void ParaEngine::ChunkVertexBuilderManager::ChunkBuildThreadProc()
{
	for (;;)
	{
		{
			std::unique_lock<std::mutex> queueLock(m_mutex);
			m_chunk_request_signal.wait(queueLock, [this] {
				return !m_bChunkThreadStarted || !m_pendingChunks.empty();
			});
			if (!m_bChunkThreadStarted)
				return;
		}
		// ProcessOneChunk takes world then queue. Never wait for either work
		// or the world lock while holding the other lock.
		Scoped_ReadLock<BlockReadWriteLock> lock_(m_pBlockWorld->GetReadWriteLock(), __func__);
		if (!m_pBlockWorld->IsInBlockWorld())
			return;
		ProcessOneChunk(lock_);
	}
}
#endif

int ParaEngine::ChunkVertexBuilderManager::GetMaxChunksToUploadPerTick() const
{
	return m_nMaxChunksToUploadPerTick;
}

void ParaEngine::ChunkVertexBuilderManager::SetMaxChunksToUploadPerTick(int val)
{
	m_nMaxChunksToUploadPerTick = val;
}

int ParaEngine::ChunkVertexBuilderManager::GetMaxBytesToUploadPerTick() const
{
	return m_nMaxBytesToUploadPerTick;
}

void ParaEngine::ChunkVertexBuilderManager::SetMaxBytesToUploadPerTick(int val)
{
	m_nMaxBytesToUploadPerTick = val;
}


int ParaEngine::ChunkVertexBuilderManager::InstallFields(CAttributeClass* pClass, bool bOverride)
{
	IAttributeFields::InstallFields(pClass, bOverride);

	pClass->AddField("MaxChunksToUploadPerTick", FieldType_Int, (void*)SetMaxChunksToUploadPerTick_s, (void*)GetMaxChunksToUploadPerTick_s, NULL, NULL, bOverride);
	pClass->AddField("MaxBytesToUploadPerTick", FieldType_Int, (void*)SetMaxBytesToUploadPerTick_s, (void*)GetMaxBytesToUploadPerTick_s, NULL, NULL, bOverride);
	pClass->AddField("PendingChunksCount", FieldType_Int, (void*)0, (void*)GetPendingChunksCount_s, NULL, NULL, bOverride);

	return S_OK;
}

