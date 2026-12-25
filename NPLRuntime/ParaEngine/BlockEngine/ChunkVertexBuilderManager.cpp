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
#include "BlockChunk.h"
#include <new>
#include <chrono>
#include "ParaTime.h"
#include "ChunkVertexBuilderManager.h"
#include "ChunkUploadTrace.h"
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

namespace
{
	int ChunkUploadBudgetUs()
	{
#ifdef _WIN32
		static const int budget = [] {
			const char* text = std::getenv("PE_CHUNK_UPLOAD_BUDGET_US");
			if (!text || !*text) return 3000;
			char* end = nullptr;
			const long value = std::strtol(text, &end, 10);
			return *end || value < 0 || value > 1000000 ? 3000 : static_cast<int>(value);
		}();
		return budget;
#else
		return 0;
#endif
	}
}

void ParaEngine::ChunkVertexBuilderManager::UploadPendingChunksToDevice()
{
	int nChunkCount = 0;
	int nByteCount = 0;
	auto* trace = ChunkUploadTrace::Current();
	if (trace) trace->Begin();
	// Only use the short burst for clean mode conversions on desktop defaults.
	// Explicit streaming budgets and edits keep their original limits.
	bool burst = m_nMaxChunksToUploadPerTick == 8 && m_nMaxBytesToUploadPerTick == 4*1024*1024;
	int budget = burst && m_nMaxUploadingChunks == 4 ? ChunkUploadBudgetUs() : 0;
	const auto deadline = budget ? ChunkUploadTrace::Clock::now() + std::chrono::microseconds(budget)
		: ChunkUploadTrace::Stamp{};
#ifdef PRINT_CHUNK_LOG
	int64 nFromTime = GetTimeUS();
#endif
	while (true)
	{
		RenderableChunk* pChunk = NULL;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (trace) trace->lockUs += trace->Lap();
			if (m_pendingUploadChunks.empty())
				break;

			// Edits first, FIFO within each class. Do not sort or allocate
			// scratch storage under the producer's mutex on every dequeue.
			const bool groupNeighbors = !m_pendingChunks.empty() &&
				(int)m_pendingUploadChunks.size() < (std::max)(4, m_nMaxUploadingChunks);
			auto canUpload = [&](RenderableChunk* chunk, bool edited) {
				if (!groupNeighbors || chunk->GetChunkViewDistance() >= 3 || chunk->IsDirty())
					return true;
				auto adjacent = [chunk](RenderableChunk* other) {
					auto distance = chunk->GetChunkPosWs();
					distance.Subtract(other->GetChunkPosWs());
					distance.Abs();
					return distance.x + distance.y + distance.z == 1;
				};
				for (auto* building : m_pendingChunks)
					if ((edited || building->IsDirtyByBlockChange()) && adjacent(building))
						return false;
				// A deferred edit would precede every ordinary chunk in
				// priority order, regardless of its original queue index.
				if (!edited)
					for (auto* waiting : m_pendingUploadChunks)
						if (waiting->IsDirtyByBlockChange() && adjacent(waiting))
							return false;
				return true;
			};
			for (bool edited : { true, false })
			{
				const auto next = std::find_if(m_pendingUploadChunks.begin(), m_pendingUploadChunks.end(),
					[&](RenderableChunk* chunk) {
						return chunk->IsDirtyByBlockChange() == edited && canUpload(chunk, edited);
					});
				if (next != m_pendingUploadChunks.end())
				{
					// Never split the near-camera edit group or a clean detail
					// conversion. Leave deferred work in place for AddChunk's
					// duplicate check. A fresh tick always makes progress.
					auto* candidate = *next;
					if (budget && nChunkCount > 0 && candidate->GetChunkViewDistance() >= 3 &&
						!candidate->IsDirty() && !candidate->DetailPending() &&
						ChunkUploadTrace::Clock::now() >= deadline)
					{
						if (trace) trace->yielded = true;
						break;
					}
					pChunk = candidate;
					m_pendingUploadChunks.erase(next);
					break;
				}
			}
			if (trace) trace->pending = (int)m_pendingUploadChunks.size();
		}
		if (trace) trace->pickUs += trace->Lap();
		if (pChunk)
		{
			if (trace && pChunk->IsDirtyByBlockChange()) ++trace->edits;
			if (budget && ((pChunk->GetChunkViewDistance() < 3 && pChunk->IsDirtyByBlockChange()) ||
				pChunk->DetailPending()))
				budget = 0;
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
			if (trace)
			{
				const auto us = trace->Lap();
				trace->workUs += us;
				if (us > trace->peakUs) trace->peakUs = us;
			}
			std::lock_guard<std::mutex> Lock_(m_mutex);
			if (trace) trace->lockUs += trace->Lap();
			pChunk->SetChunkBuildState(RenderableChunk::ChunkBuild_Ready);
			nByteCount += pChunk->GetVertexBufferBytes();
			++nChunkCount;
			if (trace) trace->pickUs += trace->Lap();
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
	if (trace) trace->Finish(nChunkCount, nByteCount);
}

int ParaEngine::ChunkVertexBuilderManager::GetPendingChunksCount()
{
	std::lock_guard<std::mutex> Lock_(m_mutex);
	int nSize = m_pendingChunks.size();
	return nSize;
}

int ParaEngine::ChunkVertexBuilderManager::GetPendingUploadChunksCount()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return static_cast<int>(m_pendingUploadChunks.size());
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
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		try
		{
#endif
			pChunkToBuild->RebuildRenderBufferToMemory(&ReadWriteLock_, &nCpuYieldCount);
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		}
		catch (const std::bad_alloc&)
		{
			pChunkToBuild->ClearBuilderBuffer();
			// A dirty render slot hides its mesh. If an older mesh exists,
			// mark the source for another build and leave that mesh visible.
			auto* source = pChunkToBuild->GetChunk();
			if (source && pChunkToBuild->HasRenderableMesh())
				source->SetDirty(true);
			else
				pChunkToBuild->SetChunkDirty(true);

			std::lock_guard<std::mutex> lock(m_mutex);
			m_pendingChunks.erase(std::remove(m_pendingChunks.begin(), m_pendingChunks.end(), pChunkToBuild), m_pendingChunks.end());
			pChunkToBuild->SetChunkBuildState(pChunkToBuild->IsDirty() ? RenderableChunk::ChunkBuild_empty : RenderableChunk::ChunkBuild_Ready);
			return -1;
		}
#endif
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
		if (ProcessOneChunk(lock_) < 0)
		{
			lock_.unlock();
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
		}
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
	pClass->AddField("PendingUploadChunksCount", FieldType_Int, nullptr, (void*)GetPendingUploadChunksCount_s, nullptr, nullptr, bOverride);

	return S_OK;
}

