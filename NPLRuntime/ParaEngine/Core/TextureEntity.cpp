//-----------------------------------------------------------------------------
// Class:	TextureEntity
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2004.3.8
// Revised: 2006.7.12, 2009.8.18(AsyncLoader added), 2014.8(cross platform)
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "ContentLoaders.h"
#include "AsyncLoader.h"
#include "ParaWorldAsset.h"
#include "ImageEntity.h"
#include "TextureEntity.h"
#include "ParaImage.h"
#ifdef USE_FREEIMAGE
#include "ParaFreeImage.h"
#endif


using namespace ParaEngine;


namespace ParaEngine
{
	int TextureEntity::g_nTextureLOD = 0;
	bool TextureEntity::g_bEnable32bitsTexture = true;
	const std::string TextureEntity::DEFAULT_STATIC_TEXTURE = "Texture/whitedot.png";

	const TextureEntity::TextureInfo TextureEntity::TextureInfo::Empty(-1, -1, TextureEntity::TextureInfo::FMT_UNKNOWN, TextureEntity::TextureInfo::TYPE_UNKNOWN);
}

TextureEntity::TextureEntity(const AssetKey& key)
	:AssetEntity(key), SurfaceType(StaticTexture), 	
	m_bAsyncLoad(true), m_bEmbeddedTexture(false),
	m_pRawData(NULL), m_nRawDataSize(0),
	m_pImage(nullptr),
	m_pTextureInfo(NULL), m_nHitCount(0), m_dwColorKey(0)
{
}

TextureEntity::TextureEntity()
	: SurfaceType(StaticTexture), m_pTextureInfo(NULL), m_nHitCount(0), m_dwColorKey(0), m_bEmbeddedTexture(false),
	m_pRawData(NULL), m_nRawDataSize(0),
	m_pImage(nullptr),
	m_bAsyncLoad(true)
{
}

TextureEntity::~TextureEntity()
{
	SAFE_DELETE_ARRAY(m_pRawData);
	SAFE_RELEASE(m_pImage);
	SAFE_DELETE(m_pTextureInfo);
}

bool TextureEntity::StretchRect(TextureEntity* pSrcTexture, TextureEntity* pDestTexture)
{
	if (!pSrcTexture || !pDestTexture)
		return false;
	auto* pDev = CGlobals::GetRenderDevice();
	if (!pDev)
		return false;
	if (pSrcTexture->SurfaceType == RenderTarget)
		pSrcTexture->LoadAsset();
	if (pDestTexture->SurfaceType == RenderTarget)
		pDestTexture->LoadAsset();
	IRHIRenderTarget* srcRT = pSrcTexture->GetRHIRenderTarget();
	IRHIRenderTarget* dstRT = pDestTexture->GetRHIRenderTarget();
	if (srcRT == dstRT)
		return true;
	return pDev->BlitRenderTarget(srcRT, dstRT, nullptr, nullptr, true);
}

void TextureEntity::SetImage(ParaImage* pImage)
{
	SAFE_RELEASE(m_pImage);
	m_pImage = pImage;
}

bool TextureEntity::SetRawDataForImage(const unsigned char* pixel, size_t datalen, int width, int height, int bitsPerComponent, bool preMulti, bool bDeleteData)
{
	SAFE_RELEASE(m_pImage);
	auto pImage = new ParaImage();

	auto ret = pImage->initWithRawData(pixel, datalen, width, height, bitsPerComponent, preMulti);
	if (!ret)
	{
		SAFE_RELEASE(pImage);
	}

	if (bDeleteData)
		SAFE_DELETE_ARRAY(pixel);

	m_pImage = pImage;

	return ret;
}

bool TextureEntity::SetRawDataForImage(const char* pData, int nSize, bool bDeleteData)
{
	SAFE_RELEASE(m_pImage);
	auto pImage = new ParaImage();

	auto ret = pImage->initWithImageData((const unsigned char*)pData, nSize, true);
	if (!ret)
	{
		SAFE_RELEASE(pImage);
	}

	if (bDeleteData)
		SAFE_DELETE_ARRAY(pData);

	m_pImage = pImage;

	return ret;
}

const ParaImage* TextureEntity::GetImage() const
{
	return m_pImage;
}


void TextureEntity::SwapImage(TextureEntity* other)
{
	std::swap(m_pImage, other->m_pImage);
}

char* TextureEntity::GetRawData()
{
	return m_pRawData;
}

int TextureEntity::GetRawDataSize()
{
	return m_nRawDataSize;
}

void TextureEntity::SetRawData(char* pData, int nSize)
{
#if defined(_WIN64) && !defined(NPLRUNTIME_SERVER)
	// XFile textures keep the model key even if GetLocalFileName() is empty after failure.
	if (m_pRawData && m_bIsInitialized && !IsEmbeddedTexture() && GetKey().find("/*") != std::string::npos)
	{
		CancelPendingTextureLoads();
		m_bIsInitialized = false;
	}
#endif
	SAFE_DELETE_ARRAY(m_pRawData);
	m_pRawData = pData;
	m_nRawDataSize = nSize;
	if (pData)
		SetState(AssetEntity::ASSET_STATE_NORMAL);
}

bool TextureEntity::GiveupRawDataOwnership()
{
	m_pRawData = 0;
	m_nRawDataSize = 0;
	return true;
}

bool TextureEntity::LoadFromImage(ImageEntity * image, PixelFormat dwTextureFormat /*= D3DFMT_UNKNOWN*/, UINT nMipLevels, void** ppTexture)
{
	if (image)
	{
		if (LoadFromMemory((const char*)(image->getData()), image->getDataLen(), nMipLevels, dwTextureFormat, ppTexture) == S_OK)
			return true;
	}
	return false;
}

bool TextureEntity::LoadFromImage(const ParaImage* pImage, UINT nMipLevels, PixelFormat dwTextureFormat, void** ppTexture)
{
	return false;
}

bool TextureEntity::IsAsyncLoad() const
{
	return m_bAsyncLoad;
}

void TextureEntity::SetAsyncLoad(bool val)
{
	m_bAsyncLoad = val;
}

bool TextureEntity::IsFlipY()
{
	return false;
}

void TextureEntity::SetColorKey(Color colorKey) 
{
	m_dwColorKey = colorKey;
}

Color TextureEntity::GetColorKey() 
{ 
	return m_dwColorKey;
}

void TextureEntity::MakeInvalid()
{
	UnloadAsset();
	SurfaceType = StaticTexture;
	SetState(ASSET_STATE_NORMAL);
	SetLocalFileName(CGlobals::GetString().c_str());
	SAFE_DELETE(m_pTextureInfo);
}

void TextureEntity::SetSamplerStateBlocky(bool bIsBlocky)
{

}

bool TextureEntity::IsSamplerStateBlocky()
{
	return false;
}

void TextureEntity::SetTextureInfo(const TextureEntity::TextureInfo& tInfo)
{
	if(SurfaceType!=TextureSequence)
	{
		TextureInfo normalizedInfo(tInfo);
		if ((SurfaceType == RenderTarget || SurfaceType == DEPTHSTENCIL) && (normalizedInfo.m_width <= 0 || normalizedInfo.m_height <= 0))
		{
			normalizedInfo.m_subtype = TextureInfo::TYPE_SCREENSIZE;
		}
		if(m_pTextureInfo==NULL)
		{
			m_pTextureInfo = new TextureInfo(normalizedInfo);
			if(m_pTextureInfo==NULL)
				OUTPUT_LOG("failed creating texture info for %s\n", GetKey().c_str());
		}
		else
		{
			const bool bothScreenSize = (m_pTextureInfo->m_subtype == TextureInfo::TYPE_SCREENSIZE && normalizedInfo.m_subtype == TextureInfo::TYPE_SCREENSIZE);
			if (!bothScreenSize && (m_pTextureInfo->m_width != normalizedInfo.m_width || m_pTextureInfo->m_height != normalizedInfo.m_height || m_pTextureInfo->m_subtype != normalizedInfo.m_subtype))
			{
				(*m_pTextureInfo) = normalizedInfo;
				if(m_bIsInitialized)
				{
					// reset the render target to the new size
					InvalidateDeviceObjects();
					RestoreDeviceObjects();
				}
			}
		}
	}
}


bool TextureEntity::IsLoaded()
{
	return GetTexture() != 0;
}

bool TextureEntity::IsPending()
{
	return IsLocked() || 
		(GetTexture() == 0 && (GetState() != AssetEntity::ASSET_STATE_FAILED_TO_LOAD) && !(GetKey().empty()));
}

void TextureEntity::SetTextureFPS(float FPS)
{
	if(SurfaceType==TextureSequence)
	{
		// animated texture
		AnimatedTextureInfo* pInfo = GetAnimatedTextureInfo();
		if(pInfo!=0)
			pInfo->m_fFPS = FPS;
	}
}

void TextureEntity::EnableTextureAutoAnimation(bool bEnable)
{
	if(SurfaceType==TextureSequence)
	{
		// animated texture
		AnimatedTextureInfo* pInfo = GetAnimatedTextureInfo();
		if(pInfo!=0)
			pInfo->m_bAutoAnimation = bEnable;
	}
}

void TextureEntity::SetCurrentFrameNumber(int nFrame)
{
	if(SurfaceType==TextureSequence)
	{
		// animated texture
		AnimatedTextureInfo* pInfo = GetAnimatedTextureInfo();
		if(pInfo!=0)
			pInfo->m_nCurrentFrameIndex = nFrame;
	}
}

int TextureEntity::GetCurrentFrameNumber()
{
	if(SurfaceType==TextureSequence)
	{
		// animated texture
		AnimatedTextureInfo* pInfo = GetAnimatedTextureInfo();
		if(pInfo!=0)
			return pInfo->m_nCurrentFrameIndex;
	}
	return 0;
}

int TextureEntity::GetFrameCount()
{
	if(SurfaceType==TextureSequence)
	{
		// animated texture
		AnimatedTextureInfo* pInfo = GetAnimatedTextureInfo();
		if(pInfo!=0)
			return pInfo->m_nFrameCount;
	}
	return 0;
}

TextureEntity::AnimatedTextureInfo* TextureEntity::GetAnimatedTextureInfo()
{
	if(SurfaceType==TextureSequence)
	{
		if(m_pAnimatedTextureInfo==NULL)
		{
			m_pAnimatedTextureInfo = new AnimatedTextureInfo();
			const string& sTextureFileName = GetLocalFileName();
			int nSize = (int)sTextureFileName.size();
			int nTotalTextureSequence = -1;
			if(nSize > 8)
			{
				if(sTextureFileName[nSize-8] == 'a')
				{
					nTotalTextureSequence = 0;
					for (int i=0;i<3;++i)
					{
						char s=sTextureFileName[nSize-5-i];
						if(s>='0' && s<='9')
						{
							nTotalTextureSequence += (int)(s-'0')*(int)pow((float)10,i);
						}
						else
						{
							nTotalTextureSequence = -1;
							break;
						}
					}
					m_pAnimatedTextureInfo->m_nFrameCount = nTotalTextureSequence;
					
					size_t nFrom = sTextureFileName.find("_fps");
					if(nFrom!=-1)
					{
						size_t nTo = sTextureFileName.find('_', nFrom+4);
						if(nTo!=-1)	
						{
							string sFPS = sTextureFileName.substr(nFrom+4, nTo-nFrom-4);
							try
							{
								m_pAnimatedTextureInfo->m_fFPS = (float)atof(sFPS.c_str());
							}
							catch (...)
							{
								OUTPUT_LOG("FPS can not be read from texture sequence file: %s\r\n", sTextureFileName.c_str());
							}
						}
					}
				}
			}
		}
	}
	else
		return NULL;
	return m_pAnimatedTextureInfo;
}

const TextureEntity::TextureInfo* TextureEntity::GetTextureInfo()
{
	return m_pTextureInfo;
}

HRESULT TextureEntity::InitDeviceObjects()
{
	return S_OK;
}

void TextureEntity::Refresh(const char* sFilename, bool bLazyLoad)
{
	if(sFilename != NULL && sFilename[0] != '\0')
	{
		// set valid to true again, just in case the texture file is downloaded. 
		SetLocalFileName(sFilename);

		if (GetState() == AssetEntity::ASSET_STATE_REMOTE)
			SetState(AssetEntity::ASSET_STATE_NORMAL);
	}
	UnloadAsset();

	// make valid again, because we will reload it
	if (!IsValid() && GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD)
	{
		SetState(AssetEntity::ASSET_STATE_NORMAL);
		m_bIsValid = true;
	}

	SAFE_DELETE(m_pTextureInfo);
	
	if(!bLazyLoad)
		LoadAsset();
}


HRESULT TextureEntity::CreateTextureFromFile_Async(void* pContext, RenderDevicePtr pDev /*= NULL*/, const char* sFileName /*= NULL*/, void** ppTexture /*= NULL*/, PixelFormat dwTextureFormat /*= D3DFMT_UNKNOWN*/, UINT nMipLevels /*= D3DX_DEFAULT*/, Color dwColorKey /*= 0*/)
{
	if (GetRawData())
	{
		return LoadFromMemory(GetRawData(), GetRawDataSize(), nMipLevels, dwTextureFormat, ppTexture);
	}

	if (GetImage())
	{
		return LoadFromImage(GetImage(), nMipLevels, dwTextureFormat, ppTexture) ? S_OK : E_FAIL;
	}

	// Load Texture asynchronously
	asset_ptr<TextureEntity> my_asset(this);
	if (pContext == 0)
		pContext = &(CAsyncLoader::GetSingleton());
	CAsyncLoader* pAsyncLoader = (CAsyncLoader*)pContext;
	if (pAsyncLoader)
	{
		CTextureLoader* pLoader = new CTextureLoader(my_asset, sFileName);

		pLoader->m_dwTextureFormat = dwTextureFormat;
		pLoader->m_nMipLevels = nMipLevels;
		pLoader->m_ppTexture = ppTexture;
		pLoader->m_dwColorKey = dwColorKey;

		pLoader->Enqueue(*pAsyncLoader, pDev, false);
	}
	return S_OK;
}

HRESULT TextureEntity::RestoreDeviceObjects()
{
	return S_OK;
}

HRESULT TextureEntity::InvalidateDeviceObjects()
{
	return S_OK;
}

void TextureEntity::CancelPendingTextureLoads()
{
	++m_loadGeneration;
	if (m_lockedByLoader)
	{
		UnLock();
		m_lockedByLoader = false;
	}
	// Only undo a local manifest transition owned by this generation.
	// An unrelated remote sync may also use ASSET_STATE_SYNC_START.
	if (m_manifestPending && GetState() == ASSET_STATE_SYNC_START)
	{
		SetState(ASSET_STATE_NORMAL);
		m_bIsValid = true;
	}
	m_manifestPending = false;
}

HRESULT TextureEntity::DeleteDeviceObjects()
{
	CancelPendingTextureLoads();
	m_bIsInitialized = false;
	return S_OK;
}

int32 TextureEntity::GetWidth()
{
	const TextureInfo* pInfo = GetTextureInfo();
	return pInfo ? pInfo->GetWidth() : 0;
}

int32 TextureEntity::GetHeight()
{
	const TextureInfo* pInfo = GetTextureInfo();
	return pInfo ? pInfo->GetHeight() : 0;
}

bool TextureEntity::SaveToFile(const char* filename, PixelFormat dwFormat, int width, int height, UINT MipLevels /*= 1*/, DWORD Filter /*= D3DX_DEFAULT*/, Color ColorKey /*= 0*/)
{
	return false;
}

void TextureEntity::LoadImage(char *sBufMemFile, int sizeBuf, int &width, int &height, unsigned char ** ppBuffer, bool bAlpha)
{
#ifndef USE_NULL_RENDERER
	TextureEntityOpenGL::LoadImage(sBufMemFile, sizeBuf, width, height, ppBuffer, bAlpha);
#endif
}

TextureEntity* TextureEntity::CreateTexture(const uint8 * pTexels, int width, int height, int rowLength, int bytesPerPixel, uint32 nMipLevels /*= 0*/, EPoolType dwCreatePool/*= D3DPOOL_MANAGED*/, DWORD nFormat /*= 0*/)
{
#ifndef USE_NULL_RENDERER
	return TextureEntityOpenGL::CreateTexture(pTexels, width, height, rowLength, bytesPerPixel, nMipLevels, dwCreatePool, nFormat);
#else
	return NULL;
#endif
}

TextureEntity* TextureEntity::CreateTexture(const char* pFileName, uint32 nMipLevels /*= 0*/, EPoolType dwCreatePool /*= D3DPOOL_MANAGED*/)
{
#ifndef USE_NULL_RENDERER
	return TextureEntityOpenGL::CreateTexture(pFileName, nMipLevels, dwCreatePool);
#else
	return NULL;
#endif
}

bool TextureEntity::LoadImageOfFormatEx(const std::string& sTextureFileName, char *sBufMemFile, int sizeBuf, int &width, int &height, unsigned char ** ppBuffer, int* pBytesPerPixel, int nFormat, ImageExtendInfo *exInfo)
{
	if (!sBufMemFile || sizeBuf <= 0 || !ppBuffer)
		return false;

#ifndef USE_NULL_RENDERER
	if (nFormat == -2)
	{
		return TextureEntityOpenGL::LoadImageOfFormat(sTextureFileName, sBufMemFile, sizeBuf, width, height, ppBuffer, pBytesPerPixel, nFormat);
	}
#endif

#ifdef USE_FREEIMAGE
	{
		// GDI+ PixelFormat constants used historically across ParaEngine callers
		constexpr int kPixelFormat24bppRGB = 0x21808;
		constexpr int kPixelFormat32bppARGB = 0x26200a;
		int targetFormat = (nFormat <= 0) ? kPixelFormat32bppARGB : nFormat;

		FIMEMORY* hmem = FreeImage_OpenMemory(reinterpret_cast<BYTE*>(sBufMemFile), static_cast<DWORD>(sizeBuf));
		if (hmem != nullptr)
		{
			int fifInt = GetFormatByFileName(sTextureFileName);
			FREE_IMAGE_FORMAT fif = (fifInt >= 0) ? static_cast<FREE_IMAGE_FORMAT>(fifInt) : FreeImage_GetFileTypeFromMemory(hmem, 0);
			if (fif == FIF_UNKNOWN)
				fif = FreeImage_GetFileTypeFromMemory(hmem, 0);

			FIBITMAP* dib = (fif != FIF_UNKNOWN) ? FreeImage_LoadFromMemory(fif, hmem, 0) : nullptr;
			if (dib != nullptr)
			{
				if (exInfo != nullptr)
				{
					FITAG* tag = nullptr;
					FreeImage_GetMetadata(FIMD_EXIF_EXIF, dib, "FocalLength", &tag);
					if (tag != nullptr && FreeImage_GetTagType(tag) == FIDT_RATIONAL)
					{
						const int32_t* value = static_cast<const int32_t*>(FreeImage_GetTagValue(tag));
						if (value != nullptr && value[1] != 0)
							exInfo->FocalLength = static_cast<double>(value[0]) / static_cast<double>(value[1]);
					}
				}

				unsigned int bpp = FreeImage_GetBPP(dib);
				if (((targetFormat == kPixelFormat32bppARGB && bpp != 32) ||
					(targetFormat == kPixelFormat24bppRGB && bpp != 24) ||
					bpp < 8) && FreeImage_GetColorType(dib) == FIC_PALETTE)
				{
					FIBITMAP* oldDib = dib;
					dib = (targetFormat == kPixelFormat24bppRGB) ? FreeImage_ConvertTo24Bits(dib) : FreeImage_ConvertTo32Bits(dib);
					FreeImage_Unload(oldDib);
				}

				if (dib != nullptr)
				{
					width = static_cast<int>(FreeImage_GetWidth(dib));
					height = static_cast<int>(FreeImage_GetHeight(dib));
					int nBytesPerPx = static_cast<int>(FreeImage_GetBPP(dib) / 8);
					unsigned int pitch = FreeImage_GetPitch(dib);
					BYTE* pPixels = FreeImage_GetBits(dib);
					if (pPixels != nullptr && width > 0 && height > 0 && nBytesPerPx > 0)
					{
						int rowBytes = width * nBytesPerPx;
						int totalBytes = rowBytes * height;
						unsigned char* pData = new unsigned char[totalBytes];
						if (static_cast<int>(pitch) == rowBytes)
						{
							memcpy(pData, pPixels, totalBytes);
						}
						else
						{
							for (int y = 0; y < height; ++y)
							{
								memcpy(pData + y * rowBytes, pPixels + y * pitch, rowBytes);
							}
						}
						*ppBuffer = pData;
						if (pBytesPerPixel)
							*pBytesPerPixel = nBytesPerPx;
						FreeImage_Unload(dib);
						FreeImage_CloseMemory(hmem);
						return true;
					}
					FreeImage_Unload(dib);
				}
			}
			FreeImage_CloseMemory(hmem);
		}
	}
#endif

#ifndef USE_NULL_RENDERER
	return TextureEntityOpenGL::LoadImageOfFormat(sTextureFileName, sBufMemFile, sizeBuf, width, height, ppBuffer, pBytesPerPixel, nFormat);
#else
	return false;
#endif
}

bool TextureEntity::LoadImageOfFormat(const std::string& sTextureFileName, char *sBufMemFile, int sizeBuf, int &width, int &height, unsigned char ** ppBuffer, int* pBytesPerPixel, int nFormat)
{
	return LoadImageOfFormatEx(sTextureFileName, sBufMemFile, sizeBuf, width, height, ppBuffer, pBytesPerPixel, nFormat, nullptr);
}

int TextureEntity::GetFormatByFileName(const std::string& filename)
{
	int dwTextureFormat = -1; //  FREE_IMAGE_FORMAT    -1: FIF_UNKNOWN;
	int nSize = (int)filename.size();
	if (nSize >= 3)
	{
		// to lower case
#define MAKE_LOWER(c)  if((c)>='A' && (c)<='Z'){(c) = (c)-'A'+'a';}
		char c1 = filename[nSize - 3]; MAKE_LOWER(c1)
			char c2 = filename[nSize - 2]; MAKE_LOWER(c2)
			char c3 = filename[nSize - 1]; MAKE_LOWER(c3)

			// if it is png file we will use dxt3 internally since it contains alpha. 
			if (c1 == 'd' && c2 == 'd' && c3 == 's')
				dwTextureFormat = 24; //  FIF_DDS;
			else if (c1 == 'p' && c2 == 'n' && c3 == 'g')
				dwTextureFormat = 13; //  FIF_PNG;
			else if (c1 == 'j' && c2 == 'p' && c3 == 'g')
				dwTextureFormat = 2; //  FIF_JPEG;
			else if (c1 == 't' && c2 == 'g' && c3 == 'a')
				dwTextureFormat = 17; //  FIF_TARGA;
	}
	return dwTextureFormat;
}

TextureEntity* ParaEngine::TextureEntity::LoadUint8Buffer(const uint8* pTexels, int width, int height, int rowLength, int bytesPerPixel, uint32 nMipLevels, D3DPOOL dwCreatePool, DWORD nFormat)
{
	return NULL;
}

bool ParaEngine::TextureEntity::LoadImageFromString(const char* pImageString)
{
	return false;
}

int ParaEngine::TextureEntity::GetSurfaceType() const
{
	return SurfaceType;
}

void ParaEngine::TextureEntity::SetSurfaceType(int nType)
{
	if (SurfaceType != nType)
	{
		SurfaceType = (_SurfaceType)nType;
		m_bIsValid = true;
		SetState(AssetEntity::ASSET_STATE_NORMAL);
		UnloadAsset();
	}
}

bool ParaEngine::TextureEntity::GetImageData(void** ppData, int* pSize, int* pWidth, int* pHeight, int* pBytesPerPixel)
{
	return false;
}

int TextureEntity::InstallFields(CAttributeClass* pClass, bool bOverride)
{
	AssetEntity::InstallFields(pClass, bOverride);

	pClass->AddField("PointMagnification", FieldType_Bool, (void*)SetPointMagnification_s, (void*)GetPointMagnification_s, NULL, NULL, bOverride);
	pClass->AddField("HitCount", FieldType_Int, (void*)SetHitCount_s, (void*)GetHitCount_s, NULL, NULL, bOverride);
	pClass->AddField("LoadImageFromString", FieldType_String, (void*)LoadImageFromString_s, NULL, NULL, NULL, bOverride);
	pClass->AddField("SaveToFile", FieldType_String, (void*)SaveToFile_s, NULL, NULL, NULL, bOverride);
	pClass->AddField("run", FieldType_String, (void*)LoadImageFromString_s, NULL, NULL, NULL, bOverride);
	pClass->AddField("SurfaceType", FieldType_Int, (void*)SetSurfaceType_s, (void*)GetSurfaceType_s, NULL, NULL, bOverride);
	pClass->AddField("ColorKey", FieldType_DWORD, (void*)SetColorKey_s, (void*)GetColorKey_s, NULL, NULL, bOverride);
	pClass->AddField("width", FieldType_Int, (void*)NULL, (void*)GetWidth_s, NULL, NULL, bOverride);
	pClass->AddField("height", FieldType_Int, (void*)NULL, (void*)GetHeight_s, NULL, NULL, bOverride);
	pClass->AddField("CurrentFrameNumber", FieldType_Int, (void*)SetCurrentFrameNumber_s, (void*)GetCurrentFrameNumber_s, NULL, NULL, bOverride);
	return S_OK;
}
