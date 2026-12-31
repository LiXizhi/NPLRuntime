//-----------------------------------------------------------------------------
// Class:	Content loaders
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2009.8.6
// Desc: for async asset streaming. It uses architecture proposed by the content streaming sample in DirectX 9&10
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "AssetManifest.h"
#include "ContentLoaderTexture.h"
#include "AsyncLoader.h"
#include "PreparedTextureImage.h"
#include "IO/DeviceWorkBudget.h"
#include "RHISoftwareS3TC.h"
#include <algorithm>
#include <new>
#include <vector>

using namespace ParaEngine;

namespace
{
	// Only the device thread touches weak references. A later download can be
	// made by an unrelated caller, or even by a replacement manifest entry.
	struct FailedTexture
	{
		ParaEngine::weak_ptr<IObject, TextureEntity> texture;
		unsigned generation;
		std::string filename;
	};

	std::vector<FailedTexture> failedTextures;
	size_t checkedTextures = 0;
	size_t nextCleanup = 64;
	unsigned checkedRevision = 0;

	void WatchFailedDownload(TextureEntity* texture, const std::string& filename)
	{
		if (texture->SurfaceType == TextureEntity::StaticTexture && !filename.empty())
			failedTextures.push_back({ParaEngine::weak_ptr<IObject, TextureEntity>(texture), texture->GetLoadGeneration(), filename});
	}
}

bool CTextureLoader::RecoverDownloadedTextures()
{
	if (failedTextures.empty())
		return false;
	// Check new failures once even if a second request finished before the
	// device received the first failure. Never poll the filesystem each frame.
	const unsigned revision = CAssetManifest::GetCacheRevision();
	// Also prune stale generations during extended outages, when there may
	// be many manual retries but no successful cache writes.
	if (checkedRevision != revision || failedTextures.size() >= nextCleanup)
	{
		checkedRevision = revision;
		checkedTextures = 0;
	}
	if (checkedTextures == failedTextures.size())
		return false;
	bool recovered = false;
	auto first = failedTextures.begin() + checkedTextures;
	auto end = std::remove_if(first, failedTextures.end(), [&recovered](const FailedTexture& item) {
		auto* texture = item.texture.get();
		if (!texture || texture->GetLoadGeneration() != item.generation ||
			texture->SurfaceType != TextureEntity::StaticTexture ||
			texture->GetState() != AssetEntity::ASSET_STATE_FAILED_TO_LOAD)
			return true;
		auto* entry = CAssetManifest::GetSingleton().GetFile(item.filename, true, true);
		if (!entry)
			return true;
		if (entry->GetStatus() != AssetFileEntry::AssetFileStatus_Downloaded)
			return false;
		texture->Refresh(nullptr, false);
		recovered = true;
		return true;
	});
	failedTextures.erase(end, failedTextures.end());
	if (!checkedTextures)
		nextCleanup = 64 + 2 * failedTextures.size();
	checkedTextures = failedTextures.size();
	return recovered;
}

ParaEngine::CTextureLoader::CTextureLoader(asset_ptr<TextureEntity>& pAsset, const char* sFileName)
	:m_pData(NULL), m_cBytes(0), m_ppTexture(NULL), m_dwTextureFormat(PixelFormat::Unknown), m_nMipLevels(D3DX_DEFAULT), m_dwColorKey(0)
{
	m_asset = pAsset;
	m_loadGeneration = m_asset.get() ? m_asset->GetLoadGeneration() : 0;
	if (sFileName && *sFileName)
		m_sFileName = sFileName;
	else if (m_asset.get())
		m_sFileName = m_asset->GetLocalFileName();
}

ParaEngine::CTextureLoader::~CTextureLoader()
{

}

void ParaEngine::CTextureLoader::Enqueue(CAsyncLoader& queue, IRenderDevice* device, bool manifestRetry)
{
	auto request = MakeRequest(device, manifestRetry);
	queue.AddWorkItem(request);
}

ResourceRequest_ptr ParaEngine::CTextureLoader::MakeRequest(IRenderDevice* device, bool manifestRetry)
{
	ResourceRequest_ptr request(new ResourceRequest());
	auto* processor = new CTextureProcessor(m_asset);
	processor->m_loadGeneration = m_loadGeneration;
	processor->m_manifestRetry = manifestRetry;
	processor->m_dwTextureFormat = m_dwTextureFormat;
	processor->m_nMipLevels = m_nMipLevels;
	processor->m_pDevice = device;
	processor->m_ppTexture = m_ppTexture;
	processor->m_dwColorKey = m_dwColorKey;
	request->m_pDataLoader = this;
	request->m_pDataProcessor = processor;
	request->m_bCopy = request->m_bLock = request->m_bError = false;
	if (!manifestRetry && m_ppTexture)
		*m_ppTexture = nullptr;
	return request;
}

const char* ParaEngine::CTextureLoader::GetFileName()
{
	return m_sFileName.c_str();
}

const char* ParaEngine::CTextureLoader::GetKeyName()
{
	if (m_asset.get() != 0)
	{
		return m_asset->GetKey().c_str();
	}
	return NULL;
}

HRESULT ParaEngine::CTextureLoader::Decompress(void** ppData, int* pcBytes)
{
	if (!m_file.isEof() && m_file.Decompress())
	{
		*ppData = (void*)m_file.getBuffer();
		*pcBytes = m_file.getSize();
	}
	return S_OK;
}


HRESULT ParaEngine::CTextureLoader::CleanUp()
{
	m_file.close();
	return S_OK;
}

HRESULT ParaEngine::CTextureLoader::Destroy()
{
	if (m_failure != Failure::None && m_asset.get() && m_asset->GetLoadGeneration() == m_loadGeneration &&
		(m_asset->SurfaceType != TextureEntity::TextureSequence || m_sFileName.empty() || m_sFileName == m_asset->GetLocalFileName()))
	{
		m_asset->SetState(AssetEntity::ASSET_STATE_FAILED_TO_LOAD);
		if (m_failure == Failure::Download && !m_ppTexture)
			WatchFailedDownload(m_asset.get(), m_sFileName);
	}
	if (m_pAssetFileEntry && m_asset->GetLoadGeneration() == m_loadGeneration)
	{
		if (m_asset->GetState() == AssetEntity::ASSET_STATE_NORMAL)
			m_asset->m_manifestPending = true;
		m_asset->SetState(AssetEntity::ASSET_STATE_SYNC_START);

		// Build both non-atomic asset references on the device thread. The
		// signal can be copied on a URL worker, so only share a request handle.
		auto* retry = new CTextureLoader(m_asset, m_sFileName.c_str());
		retry->m_loadGeneration = m_loadGeneration;
		retry->m_dwTextureFormat = m_dwTextureFormat;
		retry->m_nMipLevels = m_nMipLevels;
		retry->m_ppTexture = m_ppTexture;
		retry->m_dwColorKey = m_dwColorKey;
		auto pending = std::make_shared<ResourceRequest_ptr>(retry->MakeRequest(nullptr, true));
		const HRESULT hr = m_pAssetFileEntry->SyncFile_Async([pending](int result, AssetFileEntry*) {
			auto& request = *pending;
			if (!request)
				return;
			// Even failure goes through device cleanup. AddWorkItem moves
			// the last request handle into the queue without touching the slot.
			if (result != 0)
			{
				static_cast<CTextureLoader*>(request->m_pDataLoader)->m_failure = Failure::Download;
				request->m_bError = true;
				request->m_last_error_code = E_FAIL;
			}
			CAsyncLoader::GetSingleton().AddWorkItem(request);
		});
		if (FAILED(hr) && hr != E_PENDING)
		{
			// Interrupted downloads can leave the slot registered without
			// scheduling a callback. Release its references on this thread.
			pending->reset();
			m_asset->m_manifestPending = false;
			m_asset->SetState(AssetEntity::ASSET_STATE_FAILED_TO_LOAD);
			if (!m_ppTexture)
				WatchFailedDownload(m_asset.get(), m_sFileName);
		}
		return hr;
	}
	CleanUp();
	return S_OK;
}

HRESULT ParaEngine::CTextureLoader::Load()
{
	if (m_asset.get() && m_asset->GetLoadGeneration() != m_loadGeneration)
		return S_OK;
	// let us only get raw compressed data from local zip file. and let the worker thread to decompress it. 
	if (m_asset.get() != 0)
	{
		const std::string& sTextureFileName = m_sFileName;

		AssetFileEntry* pEntry = CAssetManifest::GetSingleton().GetFile(sTextureFileName);
		if (pEntry)
		{
			if (pEntry->DoesFileExist())
			{
				// we already downloaded the file, so load it. 
				if (m_file.OpenFile(pEntry->GetLocalFileName().c_str(), true, NULL, true))
				{
					return S_OK;
				}
			}
			else
			{
				m_pAssetFileEntry = pEntry->shared_from_this();
				return E_PENDING;
			}
		}
		else if (m_file.OpenFile(sTextureFileName.c_str(), true, NULL, true))
		{
			// if no entry in the manifest, we will load locally in the normal way. 
			return S_OK;
		}
		m_failure = Failure::File;
	}
	return E_FAIL;
}

//////////////////////////////////////////////////////////////////////////
//
// CTextureProcessor
//
//////////////////////////////////////////////////////////////////////////
ParaEngine::CTextureProcessor::CTextureProcessor(asset_ptr<TextureEntity>& pAsset)
	:m_cBytes(0), m_pData(NULL), m_pDevice(NULL), m_ppTexture(NULL), m_dwTextureFormat(PixelFormat::Unknown), m_nMipLevels(D3DX_DEFAULT), m_dwColorKey(0)
{
	m_asset = pAsset;
	m_loadGeneration = m_asset.get() ? m_asset->GetLoadGeneration() : 0;
#ifndef USE_NULL_RENDERER
	if (TexturePreparation::Enabled() && m_asset.get())
	{
		// Avoid encoding a full BC copy that a lossless override or this
		// device cannot use. The actual upload rechecks both conditions.
		auto* device = CGlobals::GetRenderDevice();
		m_allowBlocks = device && device->GetCaps().supportsBCCompression &&
			TexturePreparation::ResolveTextureFormat(*m_asset.get(), PixelFormat::Unknown) == PixelFormat::Unknown;
	}
#endif
}

ParaEngine::CTextureProcessor::~CTextureProcessor()
{
	CleanUp();
}

bool ParaEngine::CTextureProcessor::PopulateTexture()
{
	return true;
}

HRESULT ParaEngine::CTextureProcessor::LockDeviceObject()
{
	if (!IsCurrent())
		return S_OK;
	if (m_manifestRetry)
	{
		m_asset->m_manifestPending = false;
		m_asset->SetState(AssetEntity::ASSET_STATE_NORMAL);
		m_asset->m_bIsValid = true;
	}
	m_locked = m_asset->Lock();
	if (m_locked)
		m_asset->m_lockedByLoader = true;
	return m_locked ? S_OK : E_FAIL;
}

bool ParaEngine::CTextureProcessor::IsCurrent() const
{
	return m_asset.get() && m_asset->GetLoadGeneration() == m_loadGeneration;
}

IRenderDevice* ParaEngine::CTextureProcessor::GetRenderDevice()
{
	return (m_pDevice != 0) ? m_pDevice : CGlobals::GetRenderDevice();
}

HRESULT ParaEngine::CTextureProcessor::UnLockDeviceObject()
{
	// Deletion/recreation retires the lock and any sequence output pointers.
	// In particular an old request must never unlock the next generation.
	if (!IsCurrent())
		return S_OK;
	HRESULT hr = E_FAIL;
	if ((m_prepared || (m_pData && m_cBytes > 0)) && GetRenderDevice())
	{
		// Time the actual device-thread call separately from queue residence
		// and worker decode. No asset names or file paths in performance logs.
		const bool trace = DeviceWork::TraceEnabled() && (m_prepared ||
			TexturePreparation::PngReservation(reinterpret_cast<const unsigned char*>(m_pData), m_cBytes));
		const auto start = trace ? DeviceWork::NowUs() : 0;
		if (m_prepared)
			hr = m_asset->LoadFromImage(m_prepared.get(), m_nMipLevels, m_dwTextureFormat, m_ppTexture) ? S_OK : E_FAIL;
		else
			hr = m_asset->LoadFromMemory(m_pData, m_cBytes, m_nMipLevels, m_dwTextureFormat, m_ppTexture);
		if (trace)
		{
			const auto end = DeviceWork::NowUs();
			OUTPUT_LOG("AsyncTextureDevice endUs=%lld prepared=%d loadUs=%lld success=%d\n",
				static_cast<long long>(end), int(m_prepared != nullptr), static_cast<long long>(end - start), int(SUCCEEDED(hr)));
		}
	}
	if (m_locked)
	{
		m_asset->UnLock();
		m_asset->m_lockedByLoader = false;
		m_locked = false;
	}
	if (FAILED(hr))
		m_resourceError = true;
	return hr;
}

HRESULT ParaEngine::CTextureProcessor::CleanUp()
{
	m_prepared.reset();
	if (m_locked && IsCurrent())
	{
		m_asset->UnLock();
		m_asset->m_lockedByLoader = false;
	}
	m_locked = false;
	return S_OK;
}

HRESULT ParaEngine::CTextureProcessor::Destroy()
{
	if ((m_resourceError || m_invalidPayload) && IsCurrent())
	{
		// A rejected static texture must not remain pending forever.
		// E_PENDING has already moved the asset to SYNC_START in the loader.
		if (m_invalidPayload || (m_asset->SurfaceType == TextureEntity::StaticTexture &&
			m_asset->GetState() == AssetEntity::ASSET_STATE_NORMAL))
		{
			m_asset->m_manifestPending = false;
			m_asset->SetState(AssetEntity::ASSET_STATE_FAILED_TO_LOAD);
		}
		m_asset->m_bIsValid = false;
	}
	CleanUp();
	return S_OK;
}

PreparedTextureImage::Result ParaEngine::PreparedTextureImage::Prepare(const unsigned char* data, std::size_t size, PixelFormat requested, bool allowBlocks)
{
	if (!initWithImageData(data, size, true))
		return Result::Invalid;

	const auto width = static_cast<unsigned>(getWidth()), height = static_cast<unsigned>(getHeight());
	const PixelFormat source = getRenderFormat();
	if (source == PixelFormat::A8R8G8B8)
	{
		const std::size_t length = std::size_t(width) * height * 4;
		if (std::size_t(getDataLen()) != length)
			return Result::Invalid;
		for (std::size_t i = 3; i < length; i += 4)
			if (getData()[i] != 255) { hasAlpha = true; break; }
	}
	if ((allowBlocks || RHISoftwareS3TC::IsS3TCFormat(requested)) && width % 4 == 0 && height % 4 == 0 &&
		(source == PixelFormat::R8G8B8 || source == PixelFormat::A8R8G8B8))
	{
		const bool automatic = requested == PixelFormat::Unknown || requested == PixelFormat::COUNT;
		const auto target = automatic ? (hasAlpha ? PixelFormat::DXT5 : PixelFormat::DXT1) : requested;
		try
		{
			if (RHISoftwareS3TC::IsS3TCFormat(target) &&
				RHISoftwareS3TC::EncodeFromPixels(target, source, getData(), getDataLen(), width, height, blocks))
				blockFormat = target;
		}
		catch (const std::bad_alloc&)
		{
			// Retain the decoded source for automatic format selection.
			// Never retry a failed allocation on the device thread.
			if (!automatic)
				return Result::Invalid;
			blockAllocationFailed = true;
		}
	}
	// Preserve decoded pixels for a format/device change, but give back
	// unused RGB and DXT1 headroom as soon as the active worker is done.
	EndProcessing(std::size_t(getDataLen()) + blocks.capacity());
	return Result::Ready;
}

bool ParaEngine::CTextureProcessor::DeferLargePng(CAsyncLoader& queue, void* data, int size)
{
#ifndef USE_NULL_RENDERER
	if (size > 0 && IsCurrent() && dynamic_cast<TextureEntityOpenGL*>(m_asset.get()) &&
		TexturePreparation::PngReservation(static_cast<const unsigned char*>(data), size))
	{
		m_pData = static_cast<char*>(data);
		m_cBytes = size;
		m_deferredQueue = &queue;
	}
#endif
	return IsDeferred();
}

HRESULT ParaEngine::CTextureProcessor::Process(void* pData, int cBytes)
{
	m_pData = static_cast<char*>(pData);
	m_cBytes = cBytes;
#ifndef USE_NULL_RENDERER
	if (!TexturePreparation::Enabled() || cBytes <= 0 || !IsCurrent() ||
		!dynamic_cast<TextureEntityOpenGL*>(m_asset.get()))
		return S_OK;
	auto& queue = m_deferredQueue ? *m_deferredQueue : CAsyncLoader::GetSingleton();
	if (queue.interruption_requested())
		return S_OK;
	const auto* source = static_cast<const unsigned char*>(pData);
	const auto requested = TexturePreparation::PngReservation(source, cBytes);
	if (!requested)
		return S_OK;
	std::unique_ptr<PreparedTextureImage> image(new (std::nothrow) PreparedTextureImage());
	if (!image)
	{
#ifdef E_OUTOFMEMORY
		return E_OUTOFMEMORY;
#else
		return E_FAIL;
#endif
	}
#ifndef EMSCRIPTEN_SINGLE_THREAD
	if (m_deferredQueue)
	{
		if (!image->WaitForSpace(requested, [this] {
			return !IsCurrent() || m_deferredQueue->interruption_requested();
		}))
			return S_OK;
	}
	else
#endif
	if (!image->Begin(requested))
		return S_OK; // Synchronous callers cannot wait for the device queue.

	const auto start = DeviceWork::TraceEnabled() ? DeviceWork::NowUs() : 0;
	if (image->Prepare(source, cBytes, m_dwTextureFormat, m_allowBlocks) == PreparedTextureImage::Result::Invalid)
	{
		// Never repeat a failed decode on the device thread.
		m_pData = nullptr;
		m_cBytes = 0;
		m_invalidPayload = true;
		return E_FAIL;
	}
	if (IsCurrent())
	{
		if (DeviceWork::TraceEnabled())
			OUTPUT_LOG("AsyncTexture width=%d height=%d blocks=%u reserved=%u prepareUs=%lld\n",
				int(image->getWidth()), int(image->getHeight()), unsigned(image->blocks.size()),
				unsigned(TexturePreparation::Reservation::PendingBytes()), static_cast<long long>(DeviceWork::NowUs() - start));
		m_prepared = std::move(image);
		m_pData = nullptr;
		m_cBytes = 0;
	}
#endif
	return S_OK;
}

HRESULT ParaEngine::CTextureProcessor::CopyToResource()
{
	return S_OK;
}

void ParaEngine::CTextureProcessor::SetResourceError()
{
	// Called by I/O as well as render threads. Publish only in Destroy().
	m_resourceError = true;
}



