//-----------------------------------------------------------------------------
// Class:	Async Loader
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2009.8.6
// Desc: for async asset streaming. It uses architecture proposed by the content streaming sample in DirectX 9&10
//-----------------------------------------------------------------------------
/** Design 

---++ File Format

---+++ download info log
output service_log to ".downloadinfo.txt"

format is [threadid]:[Replaced|Created] [message]

1544:Starting 8 downloader threads
17b8:Replaced config/GameClient.Config.xml
13b4:Created  Resources/ABC.xml
0e0c:Downloader thread done
1544:Finished in 117 seconds

---+++ assets log
output all asynchronous assets log to service log file "assets_[date].txt"

Examples:

2009-08-17 21:33:20|0|AssetRequested Texture/tooltip2_32bits.PNG
2009-08-17 21:33:44|0|AssetLoaded Texture/tooltip2_32bits.PNG

---+++ Asset manifest
output assets to "Assets_manifest.txt"

format is [relative path],md5,fileSize 
if the name ends with .z, it is zipped. This could be 4MB uncompressed in size
md5 is checksum code of the file. fileSize is the compressed file size. 

character/v3/elf/female/elffemale.x.z,67829385df2e30076044b59aff13c257,398976
character/v3/elf/hair01_01.dds.z,c16e596c3cdac944d1eaa2a26124448a,22328
character/v3/elf/female/cartoonface_r7.dds.z,30d258b7fd5b0d59426610cd23cc17f4,15542
model/skybox/skybox3/skybox3.x.z,a9486905adf2931e57b6bdfc6efd0b12,679
games/tutorial.swf,1157008036,171105

---+++ Client config
the following related settings are in GameClient.config.xml

World=test_world
PreDownloadAssets=1

[AssetDelivery]
IndirectServerAddress=http://patch.paraengine.com/assets/

*/
#include "ParaEngine.h"
#include "util/CSingleton.h"
#include "util/ParaTime.h"
#ifdef PARAENGINE_CLIENT
#include "GDIEngine.h"
#include "ParaWorldAsset.h"
#endif

#include "AssetManifest.h"
#include "UrlLoaders.h"

#include "AsyncLoader.h"
#include "DeviceWorkBudget.h"
#include <new>
#if !defined(USE_NULL_RENDERER) && !defined(NPLRUNTIME_SERVER)
#include "Core/ContentLoaderTexture.h"
#include "2dengine/GUIRoot.h"
#endif
#if !defined(USE_NULL_RENDERER) && !defined(NPLRUNTIME_SERVER) && !defined(EMSCRIPTEN_SINGLE_THREAD) && !defined(PARAENGINE_MOBILE)
#define PE_THREADED_TEXTURE_PREPARATION
#include "Core/TexturePreparation.h"
#endif

using namespace ParaEngine;

/** default resource queue size */
#define DEFAULT_RESOURCE_QUEUE_SIZE		1000
#define MAX_RESOURCE_QUEUE_SIZE		100000

#ifndef NPLRUNTIME_SERVER
#define DEFAULT_LOCAL_THREAD_COUNT		1
#define DEFAULT_ASSETS_THREAD_COUNT		2
#define DEFAULT_WEB_THREAD_COUNT		1
#define DEFAULT_BIGFILE_THREAD_COUNT	1
#define DEFAULT_AUDIOFILE_THREAD_COUNT	1
#else
#define DEFAULT_LOCAL_THREAD_COUNT		1
#define DEFAULT_ASSETS_THREAD_COUNT		1
#define DEFAULT_WEB_THREAD_COUNT		1
#define DEFAULT_BIGFILE_THREAD_COUNT	1
#define DEFAULT_AUDIOFILE_THREAD_COUNT	1
#endif

const int DEFAULT_IO_THREADS = 1;
#ifdef PE_THREADED_TEXTURE_PREPARATION
static constexpr int TextureQueue = ResourceRequestID_AudioFile + 1;
static_assert(TextureQueue < MAX_PROCESS_QUEUE, "Texture queue outside async loader");
#endif

/** easy define :-) */
#define ASSETS_LOG(nLevel, ...) if(m_nLogLevel<=nLevel){ SERVICE_LOG1(g_asset_logger, ## __VA_ARGS__) }

///////////////////////////////////////////////////////
//
// ProcessorWorkerThread
// 
///////////////////////////////////////////////////////

CAsyncLoader::ProcessorWorkerThread::ProcessorWorkerThread()
:m_nQueueID(0), m_curl(0),m_nBytesProcessed(0)
{
}

CAsyncLoader::ProcessorWorkerThread::ProcessorWorkerThread(int nQueueID)
:m_nQueueID(nQueueID), m_curl(0),m_nBytesProcessed(0)
{
}

CAsyncLoader::ProcessorWorkerThread::~ProcessorWorkerThread()
{
	if(m_curl)
	{
#ifndef __EMSCRIPTEN__
		curl_easy_cleanup(m_curl);
#endif
		m_curl = NULL;
	}
}

void ParaEngine::CAsyncLoader::ProcessorWorkerThread::AddBytesProcessed( int nBytesProcessed )
{
	m_nBytesProcessed += nBytesProcessed;
}

int ParaEngine::CAsyncLoader::ProcessorWorkerThread::GetBytesProcessed()
{
	return m_nBytesProcessed;
}


void* CAsyncLoader::ProcessorWorkerThread::GetCurlInterface(int nID)
{
	if(m_curl)
	{
		return m_curl;
	}
	else
	{
#ifndef __EMSCRIPTEN__
		m_curl = curl_easy_init();
#endif

		return (void*)m_curl;
	}
}

void* CAsyncLoader::DefaultWorkerThreadData::GetCurlInterface(int nID)
{
	if(m_curl)
	{
		return m_curl;
	}
	else
	{
#ifndef __EMSCRIPTEN__
		m_curl = curl_easy_init();

		// The official doc says if multi-threaded use, this one should be set to 1. 
		curl_easy_setopt(m_curl, CURLOPT_NOSIGNAL, 1);
#endif
		return (void*)m_curl;
	}
}

bool CAsyncLoader::ProcessorWorkerThread::timed_join(int nSeconds)
{
	if(m_thread.get()) 
	{
#ifndef EMSCRIPTEN_SINGLE_THREAD
		return m_thread->timed_join(boost::posix_time::millisec(nSeconds*1000));
#endif
	}
	return true;
}

///////////////////////////////////////////////////////
//
// ResourceRequest: head file in IDataLoader.h
// 
///////////////////////////////////////////////////////

ResourceRequest::~ResourceRequest()
{
	SAFE_DELETE(m_pDataLoader);
	SAFE_DELETE(m_pDataProcessor);
}

CResourceRequestQueue::CResourceRequestQueue()
	: NPL::concurrent_ptr_queue<ResourceRequest_ptr>(DEFAULT_RESOURCE_QUEUE_SIZE)
{
}

CResourceRequestQueue::CResourceRequestQueue(int capacity)
	: NPL::concurrent_ptr_queue<ResourceRequest_ptr>(capacity)
{
}

CResourceRequestQueue::~CResourceRequestQueue()
{
}

void CResourceRequestQueue::SetCapacity(int capacity)
{
	boost_mutex_scoped_lock lock(m_mutex);
	// Shrinking a circular buffer below its occupancy would discard work.
	m_container.set_capacity((std::max)(size_type(capacity), m_container.size()));
}

int CResourceRequestQueue::GetCapacity() const
{
	boost_mutex_scoped_lock lock(m_mutex);
	return static_cast<int>(m_container.capacity());
}

CResourceRequestQueue::BufferStatus CResourceRequestQueue::try_push(ResourceRequest_ptr& item)
{
	// Admission is limited by AddWorkItem. Already accepted requests must
	// always reach their next stage, including unlock, retry and shutdown.
	boost_mutex_scoped_lock lock(m_mutex);
	if (m_container.full())
		m_container.set_capacity(m_container.capacity() + DEFAULT_RESOURCE_QUEUE_SIZE);
	const bool first = m_container.empty();
	m_container.push_back(item);
	item.reset();
	const auto result = m_container.full() ? BufferFull : first ? BufferFirst : BufferNormal;
	const bool notify = m_use_event;
	lock.unlock();
	if (notify)
		m_condition_variable.notify_one();
	return result;
}

///////////////////////////////////////////////////////
//
// CAsyncLoader
// 
///////////////////////////////////////////////////////

CAsyncLoader::CAsyncLoader()
:m_NumOutstandingResources(0), m_nRemainingBytes(0),
#ifdef PARAENGINE_CLIENT
m_pGDIEngine(NULL),
#endif
m_bDone(false), m_bProcessThreadDone(false), m_bIOThreadDone(false), m_bInterruptSignal(false), m_default_processor_worker_data(NULL), m_nLogLevel(CAsyncLoader::Log_Warn)
, m_UsedIOThread(0)
{
#ifdef _DEBUG
	// SetLogLevel(Log_All);
#endif
	g_asset_logger.reset(new CServiceLogger("assets.log", false));
	g_asset_logger->SetForceFlush(false);
	m_RenderThreadQueue.SetUseEvent(false);

	CAssetManifest::GetSingleton().PrintStat();

	m_default_processor_worker_data = new DefaultWorkerThreadData();
}

CAsyncLoader::~CAsyncLoader()
{
	CleanUp();
}

void ParaEngine::CAsyncLoader::CleanUp()
{
	if(m_default_processor_worker_data == 0)
		return;

	Stop();

	for(int i=0; i<(int)(m_workers.size()); ++i)
	{
		SAFE_DELETE(m_workers[i]);
	}
	m_workers.clear();

	SAFE_DELETE(m_default_processor_worker_data);

	{
		ParaEngine::Lock lock_(m_abortableRequestsMutex);
		m_abortableRequests.clear();
	}
}

CAsyncLoader& ParaEngine::CAsyncLoader::GetSingleton()
{
	return *(CAppSingleton<CAsyncLoader>::GetInstance());
}

void ParaEngine::CAsyncLoader::Interrupt() 
{
	m_bInterruptSignal = true;
};

void ParaEngine::CAsyncLoader::log(const string& message)
{
	log(0, message);
}

void ParaEngine::CAsyncLoader::log(int nLogLevel, const string& message)
{
	if (GetLogLevel() <= nLogLevel)
	{
		g_asset_logger->WriteServiceFormated("%s", message.c_str());
	}
}

bool ParaEngine::CAsyncLoader::CreateWorkerThreads(int nProcessorQueueID, int nMaxCount)
{
	int nCount = 0;
	int nWorkerCount = (int)(m_workers.size());
	int i;
	for(i=0; i<nWorkerCount; ++i)
	{
		if(m_workers[i]->GetProcessorQueueID() == nProcessorQueueID)
		{
			nCount++;
		}
	}
	int nNewlyCreated = 0;
	for(i=nCount; i<nMaxCount; ++i, ++nNewlyCreated)
	{
		ProcessorWorkerThread* worker_thread= new ProcessorWorkerThread(nProcessorQueueID);
#ifndef EMSCRIPTEN_SINGLE_THREAD
		worker_thread->reset(new boost::thread(boost::bind(&CAsyncLoader::ProcessingThreadProc, this, worker_thread)));
#else
		worker_thread->reset(CoroutineThread::StartCoroutineThread([this](CoroutineThread* t) -> CO_ASYNC {
			CO_AWAIT(this->ProcessingCorountineThreadProc(t));
		}, worker_thread));
#endif 
		m_workers.push_back(worker_thread);
	}
	if (nNewlyCreated > 0) {
		std::string sName;
		if (nProcessorQueueID == ResourceRequestID_Local)
			sName = "Local";
		else if (nProcessorQueueID == ResourceRequestID_Asset)
			sName = "Asset";
		else if (nProcessorQueueID == ResourceRequestID_Web)
			sName = "Web";
		else if (nProcessorQueueID == ResourceRequestID_Asset_BigFile)
			sName = "Asset_BigFile";
		else if (nProcessorQueueID == ResourceRequestID_AudioFile)
			sName = "AudioFile";
#ifdef PE_THREADED_TEXTURE_PREPARATION
		else if (nProcessorQueueID == TextureQueue)
			sName = "Texture";
#endif
		OUTPUT_LOG("CAsyncLoader QueueID:%d(%s) has %d worker threads\n", nProcessorQueueID, sName.c_str(), nMaxCount);
	}
	return true;
}

int ParaEngine::CAsyncLoader::GetWorkerThreadsCount(int nProcessorQueueID)
{
	int nCount = 0;
	int nWorkerCount = (int)(m_workers.size());
	for (int i = 0; i < nWorkerCount; ++i)
	{
		if (m_workers[i]->GetProcessorQueueID() == nProcessorQueueID)
		{
			nCount++;
		}
	}
	return nCount;
}

void ParaEngine::CAsyncLoader::SetProcessorQueueSize(int nProcessorQueueID, int nSize)
{
	if (nProcessorQueueID >= 0 && nProcessorQueueID < MAX_PROCESS_QUEUE && nSize>0)
		m_ProcessQueues[nProcessorQueueID].SetCapacity(nSize);
}

int ParaEngine::CAsyncLoader::GetProcessorQueueSize(int nProcessorQueueID)
{
	if (nProcessorQueueID >= 0 && nProcessorQueueID < MAX_PROCESS_QUEUE)
		return m_ProcessQueues[nProcessorQueueID].GetCapacity();
	else
		return 0;
}

int ParaEngine::CAsyncLoader::GetEstimatedSizeInBytes()
{
	ParaEngine::Lock lock_(m_request_stats);
	return m_nRemainingBytes;
}

int ParaEngine::CAsyncLoader::GetItemsLeft(int nItemType)
{
	if(nItemType == -1)
	{
		ParaEngine::Lock lock_(m_request_stats);
		// total requests in the queue
		return m_NumOutstandingResources;
	}
	else if (nItemType>=ResourceRequestID_Local && nItemType<=ResourceRequestID_Asset_BigFile)
	{
		// only remote requests in the queue. 
		return (int)(m_ProcessQueues[nItemType].size());
	}
	else if(nItemType == -2)
	{
		return GetItemsLeft(ResourceRequestID_Asset_BigFile) + GetItemsLeft(ResourceRequestID_Asset);
	}
	return 0;
}


int ParaEngine::CAsyncLoader::GetBytesProcessed( int nItemType /*= -1*/ )
{
	int nBytesProcessed = 0;
	if(nItemType == -1)
	{
		// total requests in the queue
		int nWorkerCount = (int)(m_workers.size());
		for(int i=0; i<nWorkerCount; ++i)
		{
			nBytesProcessed += m_workers[i]->GetBytesProcessed();
		}
		return nBytesProcessed;
	}
	else if (nItemType>=ResourceRequestID_Local && nItemType<=ResourceRequestID_Asset_BigFile)
	{
		// only remote requests in the queue. 
		int nWorkerCount = (int)(m_workers.size());
		for(int i=0; i<nWorkerCount; ++i)
		{
			if(m_workers[i]->GetProcessorQueueID() == nItemType)
			{
				nBytesProcessed += m_workers[i]->GetBytesProcessed();
			}
		}
		return nBytesProcessed;
	}
	else if(nItemType == -2)
	{
		return GetBytesProcessed(ResourceRequestID_Asset_BigFile) + GetBytesProcessed(ResourceRequestID_Asset);
	}
	return nBytesProcessed;
}


void ParaEngine::CAsyncLoader::WaitForAllItems()
{
	if(GetItemsLeft()> 0)
	{
		OUTPUT_LOG("CAsyncLoader waiting for %d pending resources. \n", GetItemsLeft());
		ProcessDeviceWorkItems( 100000, false );

		// let us wait only limited time. 30*100 = 3000ms 
		for(int i=0; i<30; ++i)
		{
			// Only exit when all resources are loaded
			if( 0 == GetItemsLeft())
				return;

			// Service Queues
			ProcessDeviceWorkItems( 100000, false );
			SLEEP( 100);
		}
		if(GetItemsLeft() != 0)
		{
			OUTPUT_LOG("warning: CAsyncLoader still have %d pending resources, but we will not wait for their completion. \n", GetItemsLeft());
		}
	}
}

int CAsyncLoader::Stop()
{
	// Do not call WaitForAllItems, because Device is already lost. or there will be a crash
	// WaitForAllItems();

	int nWorkerCount = (int)(m_workers.size());

	int i;
	for(i=0; i<nWorkerCount; ++i)
	{
		ResourceRequest_ptr msg(new ResourceRequest(ResourceRequestType_Quit));
		m_ProcessQueues[m_workers[i]->GetProcessorQueueID()].try_push(msg);
	}

	// set the interrupt signal, so some downloading process will exit gracefully.
	Interrupt();

	int nSecondLeft = 1;
	for(i=0; i<nWorkerCount; ++i)
	{
		if(!(m_workers[i]->timed_join(nSecondLeft)))
		{
			OUTPUT_LOG("warning: CAsyncLoader worker thread %d of %d does not exit after %d seconds. we shall terminate the hard way. \n", i, nWorkerCount, nSecondLeft);
			// TODO: find a way to terminate thread the hard way. 
			m_workers[i]->join();
		}
		m_workers[i]->reset();
		OUTPUT_LOG("CAsyncLoader worker thread %d of %d is exited\n", i, nWorkerCount);
		SAFE_DELETE(m_workers[i]);
	}
	m_workers.clear();


	auto count = m_io_threads.size();
	if (count > 0)
	{
		SetIOThreadCount(count);
		for (size_t i = 0; i < count; i++)
		{
            ResourceRequest_ptr msg(new ResourceRequest(ResourceRequestType_Quit));
            m_IOQueue.try_push(msg);
		}
        for (size_t i = 0; i < count; i++)
        {
            m_io_threads[i]->join();
        }
		m_io_threads.clear();
	}


	// No device calls after teardown. Release the queued processors (including
	// any prepared pixel storage) before reporting the stopped loader as idle.
	ResourceRequest_ptr req;
	for(i=0; i<MAX_PROCESS_QUEUE; ++i)
	{
		while(m_ProcessQueues[i].try_pop(req))
		{
			if (req->m_pDataLoader)
				OUTPUT_LOG("warning: process queue %d still has pending item %s \n", i, req->m_pDataLoader->GetFileName());
		}
	}

	while(m_IOQueue.try_pop(req))
	{
		if (req->m_pDataLoader)
			OUTPUT_LOG("warning: IO queue still has pending item %s \n", req->m_pDataLoader->GetFileName());
	}
	while(m_RenderThreadQueue.try_pop(req))
	{
		if (req->m_pDataLoader)
			OUTPUT_LOG("warning: render queue still has pending item %s \n", req->m_pDataLoader->GetFileName());
	}
	req.reset();
	{
		ParaEngine::Lock lock_(m_request_stats);
		m_NumOutstandingResources = 0;
		m_nRemainingBytes = 0;
	}

#ifdef PARAENGINE_CLIENT
	if(m_pGDIEngine)
	{
		m_pGDIEngine->Destroy();
		SAFE_DELETE(m_pGDIEngine);
	}
#endif
	return 0;
}

void CAsyncLoader::SetIOThreadCount(int count)
{
	if (m_io_threads.size() < 1)
		return;

	if (count < 1)
		count = 1;
	if (count > m_io_threads.size())
		count = m_io_threads.size();

	if (count != m_UsedIOThread)
	{
		//m_io_semaphore.reset(count);
		m_UsedIOThread = count;
	}
}



int CAsyncLoader::Start(int nWorkerCount)
{
	if((int)(m_workers.size()) != 0 || nWorkerCount <= 0)
	{
		return 0;
	}
	m_bInterruptSignal = false;
	OUTPUT_LOG("CAsyncLoader::Start, %d\n", std::thread::hardware_concurrency());

	{
#ifdef __EMSCRIPTEN__
		auto count = 1;
#else
		// auto count = (std::max)(std::thread::hardware_concurrency() -1, (unsigned int)1);
		auto count = DEFAULT_IO_THREADS;
#endif
		m_UsedIOThread = count;
		m_io_threads.resize(m_UsedIOThread);

		//m_io_semaphore.reset(1);

		for (unsigned int i = 0; i < count; i++)
		{
			auto& t = m_io_threads[i];
#ifndef EMSCRIPTEN_SINGLE_THREAD
			t.reset(new std::thread(&CAsyncLoader::FileIOThreadProc, this, i + 1));
#else
			t.reset(CoroutineThread::StartCoroutineThread([this](CoroutineThread* co_thread) -> CO_ASYNC {
				unsigned int id = (unsigned int)(co_thread->GetThreadData());

				ResourceRequest_ptr ResourceRequest;
				HRESULT hr = S_OK;

				ASSETS_LOG(Log_All, "CAsyncLoader IO Thread started");

				OUTPUT_LOG("CAsyncLoader IO Thread started"); // deleted

				int nRes = 0;
				int64 sliceStartUS = GetTimeUS();
				while(nRes != -1)
				{
					while (id > m_UsedIOThread) 
					{
						CO_AWAIT(co_thread->Sleep(10));
						sliceStartUS = GetTimeUS();
					}

					while (!m_IOQueue.try_pop(ResourceRequest))
					{
						CO_AWAIT(co_thread->Sleep(16));
						sliceStartUS = GetTimeUS();
					}
					if(ResourceRequest->m_nType == ResourceRequestType_Quit)
					{
						break;
					}
					hr = FileIOThreadProc_HandleRequest(ResourceRequest);
					if ((GetTimeUS() - sliceStartUS) >= 2500)
					{
						CO_AWAIT(co_thread->Sleep(0));
						sliceStartUS = GetTimeUS();
					}
				}
			}, (void*)(i+1)));
#endif
		}
	}

	// queue[0] is for local CPU intensive tasks like unzip. (only one thread process it)
	CreateWorkerThreads(ResourceRequestID_Local, DEFAULT_LOCAL_THREAD_COUNT); 
	// queue[1] is for remote background asset loading. (2 threads process it)
	CreateWorkerThreads(ResourceRequestType_Asset, DEFAULT_ASSETS_THREAD_COUNT);
	// queue[2] is for remote REST URL request. (1 threads process it)
	CreateWorkerThreads(ResourceRequestType_Web, DEFAULT_WEB_THREAD_COUNT);
	// queue[3] is for remote background asset loading (Big file only). (1 threads process it)
	CreateWorkerThreads(ResourceRequestID_Asset_BigFile, DEFAULT_BIGFILE_THREAD_COUNT);
	// queue[4] is for remote background asset loading (Big file only). (1 threads process it)
	CreateWorkerThreads(ResourceRequestID_AudioFile, DEFAULT_AUDIOFILE_THREAD_COUNT);
#ifdef PE_THREADED_TEXTURE_PREPARATION
	if (TexturePreparation::Enabled())
		CreateWorkerThreads(TextureQueue, TexturePreparation::MaxWorkers);
#endif
	

	OUTPUT_LOG("CAsyncLoader is started with 1 IO thread and %d worker threads\n", (int)m_workers.size());

	return 0;
}
#ifdef PARAENGINE_CLIENT
CGDIEngine* CAsyncLoader::GetGDIEngine()
{
	if(m_pGDIEngine == 0)
	{
		m_pGDIEngine = new CGDIEngine();
		m_pGDIEngine->Create();
	}
	return m_pGDIEngine;
}
#endif

// Convert only allocation failures in a worker stage to the existing request
// error path so cleanup and outstanding-resource accounting still run.
template<class Work>
static HRESULT RunWorkerStage(Work work)
{
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
	try { return work(); }
	catch (const std::bad_alloc&)
	{
#ifdef E_OUTOFMEMORY
		return E_OUTOFMEMORY;
#else
		return static_cast<HRESULT>(0x8007000Eu);
#endif
	}
#else
	return work();
#endif
}

int CAsyncLoader::FileIOThreadProc_HandleRequest(ResourceRequest_ptr& ResourceRequest)
{
	HRESULT hr = S_OK;

	// Handle a read request
	if (!ResourceRequest->m_bCopy)
	{
		// ASSETS_LOG(Log_Debug, "DEBUG: IO msg(to proc) %s\n", ResourceRequest->m_pDataLoader->GetFileName());

		if (!ResourceRequest->m_bError)
		{
			// Load the data
			hr = RunWorkerStage([&] { return ResourceRequest->m_pDataLoader->Load(); });

			if (FAILED(hr))
			{
				const char * keyname = ResourceRequest->m_pDataLoader->GetKeyName();
				if (keyname == 0)
					keyname = "key not set";
				const char * filename = ResourceRequest->m_pDataLoader->GetFileName();
				if (filename == 0)
					filename = "unknown file";
				if (hr != E_PENDING)
				{
					OUTPUT_LOG("FileIO Error: hr = %x; key=%s; filename=%s\n", hr, keyname, filename);
				}

				ResourceRequest->m_bError = true;
				ResourceRequest->m_last_error_code = hr;
				if (ResourceRequest->m_pHR)
					*ResourceRequest->m_pHR = hr;
				ResourceRequest->m_pDataProcessor->SetResourceError();
			}
		}

		// Add it to the ProcessQueue
		const int targetQueueID = ResourceRequest->m_nProcessorQueueID;
		m_ProcessQueues[targetQueueID].try_push(ResourceRequest);
#ifdef EMSCRIPTEN_SINGLE_THREAD
		for (auto* worker : m_workers)
		{
			if (worker && worker->GetProcessorQueueID() == targetQueueID && worker->m_thread)
				worker->m_thread->WakeUp();
		}
#endif
	}

	// Handle a copy request
	else
	{
		// ASSETS_LOG(Log_Debug, "DEBUG: IO msg(COPY) %s\n", ResourceRequest->m_pDataLoader->GetFileName());

		if (!ResourceRequest->m_bError)
		{
			// Create the data
			hr = ResourceRequest->m_pDataProcessor->CopyToResource();

			if (FAILED(hr))
			{
				if (hr != E_PENDING)
				{
					OUTPUT_LOG("Failed to Copy Data to Device Object:hr = %x; %s\n", hr, ResourceRequest->m_pDataLoader->GetFileName());
				}

				ResourceRequest->m_bError = true;
				ResourceRequest->m_last_error_code = hr;
				if (ResourceRequest->m_pHR)
					*ResourceRequest->m_pHR = hr;
			}
		}
		else
		{
			ResourceRequest->m_pDataProcessor->SetResourceError();
		}

		// send an unlock request
		ResourceRequest->m_bLock = false;
		if (ResourceRequest->m_pDataProcessor->IsDeviceObject())
		{
			if (DeviceWork::TraceEnabled())
				ResourceRequest->m_deviceQueuedUs = DeviceWork::NowUs();
			m_RenderThreadQueue.try_push(ResourceRequest);
		}
		else
		{
			ProcessDeviceWorkItemImp(ResourceRequest);
		}
	}
	return hr;
}

int CAsyncLoader::FileIOThreadProc(unsigned int id)
{
	ResourceRequest_ptr ResourceRequest;
	HRESULT hr = S_OK;

	ASSETS_LOG(Log_All, "CAsyncLoader IO Thread started");

	OUTPUT_LOG("CAsyncLoader IO Thread started"); // deleted

	int nRes = 0;
	while(nRes != -1)
	{
		//m_io_semaphore.wait();
		while (id > m_UsedIOThread)
			std::this_thread::sleep_for(std::chrono::milliseconds(3));

		m_IOQueue.wait_and_pop(ResourceRequest);
		if(ResourceRequest->m_nType == ResourceRequestType_Quit)
		{
			break;
		}
		hr = FileIOThreadProc_HandleRequest(ResourceRequest);
		//m_io_semaphore.post();
	}
	return 0;
}

#ifdef EMSCRIPTEN_SINGLE_THREAD
CO_ASYNC CAsyncLoader::ProcessingCorountineThreadProc(CoroutineThread* co_thread)
{
	ResourceRequest_ptr ResourceRequest;
	ProcessorWorkerThread* pThreadData = (ProcessorWorkerThread*)(co_thread->GetThreadData());
	if(pThreadData == 0) CO_RETURN;

	int nQueueID = pThreadData->GetProcessorQueueID();

	{
		// print thread info to log
		const char* ThreadType = "";
		switch(nQueueID)
		{
		case ResourceRequestType_Web:
			ThreadType = "Web";
			break;
		case ResourceRequestType_Asset:
			ThreadType = "Asset";
			break;
		case ResourceRequestID_Local:
			ThreadType = "Local";
			break;
		case ResourceRequestID_Asset_BigFile:
			ThreadType = "BigFile";
			break;
		case ResourceRequestID_AudioFile:
			ThreadType = "AudioFile";
			break;
		}
		ASSETS_LOG(Log_All, "Async Processing Thread %s(%d) Started\n", ThreadType, nQueueID);
	}

	int nRes = 0;
	int64 sliceStartUS = GetTimeUS();

	while(nRes != -1)
	{
		while (!m_ProcessQueues[nQueueID].try_pop(ResourceRequest)) 
		{
			CO_AWAIT(co_thread->Sleep(16));
			sliceStartUS = GetTimeUS();
		}

		if(ResourceRequest->m_nType == ResourceRequestType_Quit)
		{
			break;
		}
		// let us sleep some time to emulate slow connection for debugging purposes.
		// Sleep(300);

		// ASSETS_LOG(Log_All, "DEBUG: process msg %s\n", ResourceRequest->m_pDataLoader->GetFileName());
		
		// Decompress the data
		HRESULT hr = S_OK;
		if( !ResourceRequest->m_bError )
		{
			void* pData = NULL;
			int cDataSize = 0;
			hr = RunWorkerStage([&] { return ResourceRequest->m_pDataLoader->Decompress(&pData, &cDataSize); });
			if( SUCCEEDED( hr ) )
			{
				// Process the data
				ResourceRequest->m_pDataProcessor->SetProcessorWorkerData(pThreadData);
				hr = RunWorkerStage([&] { return ResourceRequest->m_pDataProcessor->Process(pData, cDataSize); });
			}
		}

		if( FAILED( hr ) )
		{
			OUTPUT_LOG( "Processing Thread Error: hr = %x\n", hr );
			
			ResourceRequest->m_bError = true;
			ResourceRequest->m_last_error_code = hr;
			if( ResourceRequest->m_pHR )
				*ResourceRequest->m_pHR = hr;
		}

		
		DispatchProcessedRequest(ResourceRequest);
		if ((GetTimeUS() - sliceStartUS) >= 2500)
		{
			CO_AWAIT(co_thread->Sleep(0));
			sliceStartUS = GetTimeUS();
		}
	}
}
#endif

int CAsyncLoader::ProcessingThreadProc(ProcessorWorkerThread* pThreadData)
{
	ResourceRequest_ptr ResourceRequest;

	if(pThreadData == 0)
		return E_FAIL;

	int nQueueID = pThreadData->GetProcessorQueueID();

	{
		// print thread info to log
		const char* ThreadType = "";
		switch(nQueueID)
		{
		case ResourceRequestType_Web:
			ThreadType = "Web";
			break;
		case ResourceRequestType_Asset:
			ThreadType = "Asset";
			break;
		case ResourceRequestID_Local:
			ThreadType = "Local";
			break;
		case ResourceRequestID_Asset_BigFile:
			ThreadType = "BigFile";
			break;
		case ResourceRequestID_AudioFile:
			ThreadType = "AudioFile";
			break;
		}
		ASSETS_LOG(Log_All, "Async Processing Thread %s(%d) Started\n", ThreadType, nQueueID);
	}

	int nRes = 0;
	while(nRes != -1)
	{
		// auto queue = m_ProcessQueues[nQueueID];
		m_ProcessQueues[nQueueID].wait_and_pop(ResourceRequest);
		if(ResourceRequest->m_nType == ResourceRequestType_Quit)
		{
			break;
		}
		// let us sleep some time to emulate slow connection for debugging purposes.
		// Sleep(300);

		// ASSETS_LOG(Log_All, "DEBUG: process msg %s\n", ResourceRequest->m_pDataLoader->GetFileName());
		
		// Decompress the data
		HRESULT hr = S_OK;
		if( !ResourceRequest->m_bError )
		{
			auto* processor = ResourceRequest->m_pDataProcessor;
			void* pData = nullptr;
			int cDataSize = 0;
#ifdef PE_THREADED_TEXTURE_PREPARATION
			auto* texture = TexturePreparation::Enabled() &&
				(nQueueID == ResourceRequestID_Local || nQueueID == TextureQueue)
				? dynamic_cast<CTextureProcessor*>(processor) : nullptr;
			if (texture && texture->IsDeferred())
			{
				pData = texture->m_pData;
				cDataSize = texture->m_cBytes;
			}
			else
#endif
				hr = RunWorkerStage([&] { return ResourceRequest->m_pDataLoader->Decompress(&pData, &cDataSize); });
			if (SUCCEEDED(hr))
			{
#ifdef PE_THREADED_TEXTURE_PREPARATION
				// Move the existing request, including the owning archive buffer.
				// Do not charge it twice or stall unrelated local/URL processors.
				if (texture && nQueueID == ResourceRequestID_Local && !interruption_requested() &&
					texture->DeferLargePng(*this, pData, cDataSize))
				{
					m_ProcessQueues[TextureQueue].try_push(ResourceRequest);
					continue;
				}
#endif
				processor->SetProcessorWorkerData(pThreadData);
				hr = RunWorkerStage([&] { return processor->Process(pData, cDataSize); });
#ifdef PE_THREADED_TEXTURE_PREPARATION
				if (texture && texture->HasPreparedImage())
					if (auto* loader = dynamic_cast<CTextureLoader*>(ResourceRequest->m_pDataLoader))
						loader->CleanUp();
#endif
			}
		}

		if( FAILED( hr ) )
		{
			OUTPUT_LOG( "Processing Thread Error: hr = %x\n", hr );
			
			ResourceRequest->m_bError = true;
			ResourceRequest->m_last_error_code = hr;
			if( ResourceRequest->m_pHR )
				*ResourceRequest->m_pHR = hr;
		}

		
		DispatchProcessedRequest(ResourceRequest);
	}
	return 0;
}

HRESULT ParaEngine::CAsyncLoader::RunWorkItem( IDataLoader* pLoader, IDataProcessor* pProcessor, HRESULT* pHResult, void** ppDeviceObject)
{
	if( !pLoader || !pProcessor )
		return E_INVALIDARG;

	HRESULT res = S_OK;
	void* pLocalData;
	int Bytes;

	ParaEngine::Lock lock_(m_default_processor_mutex);
	pProcessor->SetProcessorWorkerData(m_default_processor_worker_data);

	if( SUCCEEDED(res=pLoader->Load()) && 
		SUCCEEDED(res=pLoader->Decompress( &pLocalData, &Bytes )) && 
		SUCCEEDED(res=pProcessor->Process( pLocalData, Bytes )) && 
		SUCCEEDED(res=pProcessor->LockDeviceObject()) && 
		SUCCEEDED(res=pProcessor->CopyToResource()) && 
		SUCCEEDED(res=pProcessor->UnLockDeviceObject()) )
	{
	}
	
	if(FAILED(res))
	{
		pProcessor->SetResourceError();
	}
	pProcessor->Destroy();
	pLoader->Destroy();

	return res;
}

HRESULT ParaEngine::CAsyncLoader::RunWorkItem( ResourceRequest_ptr& request )
{
	OUTPUT_LOG("warning: TODO: RunWorkItem(ResourceRequest_ptr) is not supported yet\n");
	return S_OK;
}

int ParaEngine::CAsyncLoader::AddWorkItem( IDataLoader* pDataLoader, IDataProcessor* pDataProcessor, HRESULT* pHResult, void** ppDeviceObject , int nProcessorThreadID)
{
	if( !pDataLoader || !pDataProcessor )
		return E_INVALIDARG;

#ifdef __EMSCRIPTEN__
	auto async_callback = [this, pDataLoader, pDataProcessor, pHResult, ppDeviceObject, nProcessorThreadID] () {
		ResourceRequest_ptr msg(new ResourceRequest(ResourceRequestType_Local));
		msg->m_nProcessorQueueID = nProcessorThreadID;
		msg->m_pDataLoader = pDataLoader;
		msg->m_pDataProcessor = pDataProcessor;
		msg->m_pHR = pHResult;
		msg->m_ppDeviceObject = ppDeviceObject;
		msg->m_bCopy = false;
		msg->m_bLock = false;
		msg->m_bError = false;
		
		if( ppDeviceObject)
			*ppDeviceObject = NULL;

		AddWorkItem(msg);
	};

	if (!pDataProcessor->AsyncProcess(async_callback)) async_callback();

	return S_OK;
#else
	ResourceRequest_ptr msg(new ResourceRequest(ResourceRequestType_Local));
	msg->m_nProcessorQueueID = nProcessorThreadID;
	msg->m_pDataLoader = pDataLoader;
	msg->m_pDataProcessor = pDataProcessor;
	msg->m_pHR = pHResult;
	msg->m_ppDeviceObject = ppDeviceObject;
	msg->m_bCopy = false;
	msg->m_bLock = false;
	msg->m_bError = false;
	
	if( ppDeviceObject)
		*ppDeviceObject = NULL;

	return AddWorkItem(msg);
#endif
}

int ParaEngine::CAsyncLoader::AddWorkItem( ResourceRequest_ptr& msg)
{
	const char* name = msg->m_pDataLoader->GetFileName();
	if(name == 0)
		name = "unknown";

	if(msg->m_nProcessorQueueID == ResourceRequestID_Local)
	{
		ASSETS_LOG(Log_All, "AssetRequested %s\n", name);
	}
	else
	{
		ASSETS_LOG(Log_Remote, "AddWorkItem(%d) %s\n", (int)(msg->m_nProcessorQueueID), name);
	}
	int nSizeBytes = msg->m_pDataLoader->GetEstimatedSizeInBytes();
	const bool device = msg->m_pDataProcessor->IsDeviceObject();
	{
		// Account before publication. A URL worker may finish immediately.
		ParaEngine::Lock lock_(m_request_stats);
		// URL requests never consume the device budget. Keep them independent
		// of a stalled render queue and retain the original IO admission limit.
		if (!device && m_IOQueue.size() >= MAX_RESOURCE_QUEUE_SIZE)
			return E_FAIL;
		const bool rejectDevice = device && m_NumOutstandingResources >= MAX_RESOURCE_QUEUE_SIZE;
		++m_NumOutstandingResources;
		m_nRemainingBytes += nSizeBytes;
		if (rejectDevice)
		{
			// Never release the last device reference on a download worker.
			// Queue only its failure notification, without reading or decoding.
			if (msg->m_pHR)
				*msg->m_pHR = E_FAIL;
			msg->m_bLock = false;
			msg->m_bError = true;
			msg->m_last_error_code = E_FAIL;
			if (DeviceWork::TraceEnabled())
				msg->m_deviceQueuedUs = DeviceWork::NowUs();
			m_RenderThreadQueue.try_push(msg);
			return S_OK;
		}
		m_IOQueue.try_push(msg);
	}
#ifdef EMSCRIPTEN_SINGLE_THREAD
	for (auto& t : m_io_threads)
	{
		if (t)
			t->WakeUp();
	}
#endif
	return S_OK;
}

void ParaEngine::CAsyncLoader::DispatchProcessedRequest(ResourceRequest_ptr& request)
{
	request->m_bLock = true;
	if (request->m_pDataProcessor->IsDeviceObject())
	{
		if (DeviceWork::TraceEnabled())
			request->m_deviceQueuedUs = DeviceWork::NowUs();
		m_RenderThreadQueue.try_push(request);
		return;
	}

	// URL completions run inline on the processing thread. This measures
	// completion through callback dispatch, excluding later NPL execution.
	const bool traceUrl = DeviceWork::TraceEnabled() && dynamic_cast<CUrlProcessor*>(request->m_pDataProcessor);
	const auto start = traceUrl ? DeviceWork::NowUs() : 0;
	ProcessDeviceWorkItemImp(request);
	if (traceUrl)
		OUTPUT_LOG("AsyncURL dispatchUs=%lld\n", static_cast<long long>(DeviceWork::NowUs() - start));
}

void ParaEngine::CAsyncLoader::ProcessDeviceWorkItemImp(ResourceRequest_ptr& ResourceRequest, bool bRetryLoads)
{
	HRESULT hr = S_OK;
	if (ResourceRequest->m_bLock)
	{
		 //ASSETS_LOG(Log_Debug, "DEBUG: render msg(lock) %s\n", ResourceRequest->m_pDataLoader->GetFileName());

		if (!ResourceRequest->m_bError)
		{
			hr = ResourceRequest->m_pDataProcessor->LockDeviceObject();
			if (E_TRYAGAIN == hr && bRetryLoads && ResourceRequest->m_pDataProcessor->IsDeviceObject())
			{
				// add it back to the list
				if (DeviceWork::TraceEnabled())
					ResourceRequest->m_deviceQueuedUs = DeviceWork::NowUs();
				m_RenderThreadQueue.try_push(ResourceRequest);

				// move on to the next guy
				return;
			}
			else if (FAILED(hr))
			{
				ResourceRequest->m_bError = true;
				ResourceRequest->m_last_error_code = hr;
				if (ResourceRequest->m_pHR)
					*ResourceRequest->m_pHR = hr;
			}
		}

		ResourceRequest->m_bCopy = true;
#ifdef PE_THREADED_TEXTURE_PREPARATION
		// Prepared textures already own their CPU pixels. Their CopyToResource
		// is a no-op, so finish the upload and release the budget in this tick.
		auto* texture = !ResourceRequest->m_bError && TexturePreparation::Enabled()
			? dynamic_cast<CTextureProcessor*>(ResourceRequest->m_pDataProcessor) : nullptr;
		if (texture && texture->HasPreparedImage())
			ResourceRequest->m_bLock = false;
		else
#endif
		{
			if (ResourceRequest->m_pDataProcessor->IsDeviceObject())
			{
				m_IOQueue.try_push(ResourceRequest);
#ifdef EMSCRIPTEN_SINGLE_THREAD
				for (auto& t : m_io_threads)
				{
					if (t)
						t->WakeUp();
				}
#endif
			}
			else
				FileIOThreadProc_HandleRequest(ResourceRequest);
			return;
		}
	}
	{
		// ASSETS_LOG(Log_Debug, "DEBUG: render msg(unlock) %s\n", ResourceRequest->m_pDataLoader->GetFileName());

		if (!ResourceRequest->m_bError)
		{
			HRESULT hr = ResourceRequest->m_pDataProcessor->UnLockDeviceObject();
			ResourceRequest->m_last_error_code = hr;
			if (ResourceRequest->m_pHR)
				*ResourceRequest->m_pHR = hr;

			const char* name = ResourceRequest->m_pDataLoader->GetFileName();
			if (name == 0)
				name = "unknown";
			ASSETS_LOG(Log_All, "AssetLoaded %s\n", name);
		}
		else
		{
			if (ResourceRequest->m_last_error_code != E_PENDING)
			{
				const char* sFileName = ResourceRequest->m_pDataLoader->GetFileName();
				if (sFileName && sFileName[0] != '\0')
				{
					// bug fix: we only set resource error if file name is not ""
					// for some reason, if we set resource error for empty file, some models will not show up.  Empty file is considered valid. 
					ASSETS_LOG(Log_Error, "ERROR: AssetFailed (%d)%s\n", ResourceRequest->m_last_error_code, sFileName);
					ResourceRequest->m_pDataProcessor->SetResourceError();
				}
			}
		}

		{
			ParaEngine::Lock lock_(m_request_stats);
			m_nRemainingBytes -= ResourceRequest->m_pDataLoader->GetEstimatedSizeInBytes();
		}

		ResourceRequest->m_pDataLoader->Destroy();
		ResourceRequest->m_pDataProcessor->Destroy();

		SAFE_DELETE(ResourceRequest->m_pDataLoader);
		SAFE_DELETE(ResourceRequest->m_pDataProcessor);

		{
			ParaEngine::Lock lock_(m_request_stats);
			// Decrement num outstanding resources
			m_NumOutstandingResources--;
		}
	}
}

void ParaEngine::CAsyncLoader::ProcessDeviceWorkItems( int CurrentNumResourcesToService, bool bRetryLoads )
{
	DrainDeviceQueue(CurrentNumResourcesToService, bRetryLoads, 0);
}

void ParaEngine::CAsyncLoader::ProcessFrameDeviceWork()
{
	bool guardPrepared = false;
#if defined(_WIN64) && defined(PE_THREADED_TEXTURE_PREPARATION)
	static const bool enabled = DeviceWork::GuardPreparedUploads(
		std::getenv("PE_ASYNC_DEVICE_BUDGET_MS"), TexturePreparation::Enabled());
	guardPrepared = enabled;
#elif defined(_WIN32) && defined(PE_THREADED_TEXTURE_PREPARATION)
	// Win32 also guards inline unlocks on low-core machines and when
	// background preparation is explicitly disabled.
	static const bool enabled = !std::getenv("PE_ASYNC_DEVICE_BUDGET_MS");
	guardPrepared = enabled;
#endif
	DrainDeviceQueue(100, false, DeviceWork::FrameBudgetMs(), guardPrepared);
#if !defined(USE_NULL_RENDERER) && !defined(NPLRUNTIME_SERVER)
	// A SelfPaint window stops repainting once the original request failed.
	// Wake cached windows once per recovered batch. Pending uploads then keep
	// their own windows dirty until the image is actually available.
	if (CTextureLoader::RecoverDownloadedTextures())
	{
		if (auto* gui = CGlobals::GetGUI())
			gui->SetDirtyRecursive(true);
	}
#endif
}

void ParaEngine::CAsyncLoader::DrainDeviceQueue(int count, bool retryLoads, int budgetMs, bool guardPrepared)
{
	bool (*isUpload)(const ResourceRequest_ptr&) = nullptr;
#ifdef PE_THREADED_TEXTURE_PREPARATION
	if (guardPrepared)
	{
		isUpload = [](const ResourceRequest_ptr& request) {
#if defined(_WIN32) && !defined(_WIN64)
			// The synchronous path keeps the source until Destroy(). Its lock
			// pass does no decode, so only classify the subsequent unlock.
			if (!request->m_bError && !request->m_bLock)
			{
				auto* texture = dynamic_cast<CTextureProcessor*>(request->m_pDataProcessor);
				return texture && texture->m_cBytes > 0 && TexturePreparation::PngReservation(
					reinterpret_cast<const unsigned char*>(texture->m_pData), texture->m_cBytes) != 0;
			}
#endif
			auto* texture = !request->m_bError && request->m_bLock
				? dynamic_cast<CTextureProcessor*>(request->m_pDataProcessor) : nullptr;
			return texture && texture->HasPreparedImage();
		};
	}
#endif
	const bool trace = DeviceWork::TraceEnabled();
	const int depth = trace ? static_cast<int>(m_RenderThreadQueue.size()) : 0;
	auto sample = DeviceWork::Drain<ResourceRequest_ptr>(m_RenderThreadQueue, count, budgetMs, trace,
		[this, retryLoads](ResourceRequest_ptr& request) { ProcessDeviceWorkItemImp(request, retryLoads); },
		DeviceWork::NowUs, isUpload);
	if (trace && sample.count)
	{
		OUTPUT_LOG("AsyncDevice depth=%d remaining=%d items=%d budgetMs=%d hit=%d headWaitUs=%lld slowestUs=%lld elapsedUs=%lld endUs=%lld\n",
			depth, static_cast<int>(m_RenderThreadQueue.size()), sample.count, sample.effectiveBudgetMs, int(sample.hitBudget),
			static_cast<long long>(sample.headWaitUs), static_cast<long long>(sample.slowestUs),
			static_cast<long long>(sample.elapsedUs), static_cast<long long>(DeviceWork::NowUs()));
	}
}

void ParaEngine::CAsyncLoader::AddPendingRequest( const char* sURL )
{
	if(sURL)
	{
		ParaEngine::Lock lock_(m_pending_request_mutex);

		m_pending_requests.insert(sURL);
		if((int)(m_pending_requests.size())>500)
		{
			OUTPUT_LOG("warning: too many (>500) pending URL request found \n");
		}
	}
}

void ParaEngine::CAsyncLoader::RemovePendingRequest( const char* sURL )
{
	if(sURL)
	{
		ParaEngine::Lock lock_(m_pending_request_mutex);
		m_pending_requests.erase(sURL);
	}
}

void ParaEngine::CAsyncLoader::ClearAllPendingRequests()
{
	ParaEngine::Lock lock_(m_pending_request_mutex);
	m_pending_requests.clear();
}

int ParaEngine::CAsyncLoader::GetLogLevel() const
{
	return m_nLogLevel;
}

void ParaEngine::CAsyncLoader::SetLogLevel(int val)
{
	m_nLogLevel = (ParaEngine::CAsyncLoader::AssetLogLevelEnum)val;
}

bool ParaEngine::CAsyncLoader::HasPendingRequest( const char* sURL )
{
	if(sURL)
	{
		ParaEngine::Lock lock_(m_pending_request_mutex);
		return m_pending_requests.find(sURL) != m_pending_requests.end();
	}
	else
		return false;
}

void ParaEngine::CAsyncLoader::AddAbortableRequest(const char* sName)
{
	ParaEngine::Lock lock_(m_abortableRequestsMutex);
	m_abortableRequests[sName] = 0.f;
}

void ParaEngine::CAsyncLoader::AbortRequest(const char* sName)
{
	ParaEngine::Lock lock_(m_abortableRequestsMutex);

	auto it = m_abortableRequests.find(sName);
	if (it != m_abortableRequests.end())
	{
		it->second = 1.f;
	}
}

void ParaEngine::CAsyncLoader::RemoveAbortableRequest(const char* sName)
{
	ParaEngine::Lock lock_(m_abortableRequestsMutex);
	m_abortableRequests.erase(sName);
}

bool ParaEngine::CAsyncLoader::IsRequestAborted(const char* sName)
{
	ParaEngine::Lock lock_(m_abortableRequestsMutex);
	auto it = m_abortableRequests.find(sName);
	if (it != m_abortableRequests.end())
	{
		return it->second == 1.f;
	}
	return false;
}

int ParaEngine::CAsyncLoader::InstallFields(CAttributeClass * pClass, bool bOverride)
{
	IAttributeFields::InstallFields(pClass, bOverride);
	pClass->AddField("EstimatedSizeInBytes", FieldType_Int, (void*)0, (void*)GetEstimatedSizeInBytes_s, NULL, "", bOverride);
	pClass->AddField("ItemsLeft", FieldType_Int, (void*)0, (void*)GetItemsLeft_s, NULL, "", bOverride);
	pClass->AddField("BytesProcessed", FieldType_Int, (void*)0, (void*)GetBytesProcessed_s, NULL, "", bOverride);

	pClass->AddField("WorkerThreadsCount", FieldType_Vector2, (void*)SetWorkerThreads_s, (void*)0, NULL, "", bOverride);
	pClass->AddField("ProcessorQueueSize", FieldType_Vector2, (void*)SetProcessorQueueSize_s, (void*)0, NULL, "", bOverride);
	pClass->AddField("LogLevel", FieldType_Int, (void*)SetLogLevel_s, (void*)GetLogLevel_s, NULL, "", bOverride);
	pClass->AddField("log", FieldType_String, (void*)log_s, (void*)0, NULL, "", bOverride);
	pClass->AddField("WaitForAllItems", FieldType_void, (void*)WaitForAllItems_s, (void*)0, NULL, "", bOverride);

	pClass->AddField("IOThreadsCount", FieldType_Int, (void*)SetIOThreadCount_s, (void*)0, NULL, "", bOverride);
	pClass->AddField("AbortRequest", FieldType_String, (void*)AbortRequest_s, (void*)0, NULL, "", bOverride);
	return S_OK;
	return 0;
}

