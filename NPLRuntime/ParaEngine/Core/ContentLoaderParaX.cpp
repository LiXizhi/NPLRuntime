//-----------------------------------------------------------------------------
// Class:	Content loaders
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2009.8.6
// Desc: for async asset streaming. It uses architecture proposed by the content streaming sample in DirectX 9&10
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "BaseObject.h"
#include "AssetManifest.h"
#include "MeshEntity.h"
#include "ParaXEntity.h"
#include "ParaXModel/ParaXModel.h"
#include "ParaXModel/FBXParser.h"
#include "ParaXModel/ParaXGltfExtras.h"
#include "ParaXModel/PLYParser.h"
#include "BMaxModel/BMaxParser.h"
#include "ParaXSerializer.h"
#include "ParaMeshXMLFile.h"
#include "AsyncLoader.h"
#include "util/StringHelper.h"
#include "ContentLoaderParaX.h"

using namespace ParaEngine;

/**@def enable automatic lod calculation for bmax model */
#define ENABLE_BMAX_AUTO_LOD

//////////////////////////////////////////////////////////////////////////
//
// CParaXLoader
//
//////////////////////////////////////////////////////////////////////////

ParaEngine::CParaXLoader::CParaXLoader(asset_ptr<ParaXEntity>& pAsset, const char* sFileName)
{
	m_asset = pAsset;
	if (sFileName)
		m_sFileName = sFileName;
}

ParaEngine::CParaXLoader::~CParaXLoader()
{

}

const char* ParaEngine::CParaXLoader::GetFileName()
{
	if (!m_sFileName.empty())
	{
		return m_sFileName.c_str();
	}
	else if (m_asset.get() != 0)
	{
		return m_asset->GetLocalFileName().c_str();
	}
	return NULL;
}

HRESULT ParaEngine::CParaXLoader::Decompress(void** ppData, int* pcBytes)
{
	return S_OK;
}
HRESULT ParaEngine::CParaXLoader::CleanUp()
{
	m_asset.reset();
	return S_OK;
}

HRESULT ParaEngine::CParaXLoader::Destroy()
{
	CleanUp();
	return S_OK;
}

HRESULT ParaEngine::CParaXLoader::Load()
{
	// let us only get raw compressed data from local zip file. and let the worker thread to decompress it. 
	if (m_asset.get() == 0)
		return E_FAIL;
	return S_OK;
}

//////////////////////////////////////////////////////////////////////////
//
// CParaXProcessor
//
//////////////////////////////////////////////////////////////////////////
ParaEngine::CParaXProcessor::CParaXProcessor(asset_ptr<ParaXEntity>& pAsset)
	:m_cBytes(0), m_pData(NULL), m_pDevice(NULL), m_nTechniqueHandle(TECH_CHARACTER)
{
	m_asset = pAsset;
}

ParaEngine::CParaXProcessor::~CParaXProcessor()
{

}

bool ParaEngine::CParaXProcessor::CreateMeshLODLevel(float fromDepth, const string& sFilename)
{
	MeshLOD meshLOD;
	meshLOD.m_fromDepthSquared = fromDepth * fromDepth;
	meshLOD.m_sMeshFileName = sFilename;

	m_MeshLODs.push_back(meshLOD);

	std::sort(m_MeshLODs.begin(), m_MeshLODs.end(), MeshLodSortLess());
	return true;
}

HRESULT ParaEngine::CParaXProcessor::LockDeviceObject()
{
	if (m_asset.get() != 0 && m_asset->Lock())
	{
		return S_OK;
	}
	return E_FAIL;
}

RenderDevicePtr ParaEngine::CParaXProcessor::GetRenderDevice()
{
	return (m_pDevice != 0) ? m_pDevice : CGlobals::GetRenderDevice();
}

HRESULT ParaEngine::CParaXProcessor::UnLockDeviceObject()
{
	if (m_asset.get() != 0)
	{
		if (m_MeshLODs.size() > 0 && m_asset->m_MeshLODs.size() == 0)
		{
			m_asset->m_MeshLODs = m_MeshLODs;
			m_MeshLODs.clear();
		}

		// load data from mesh. 
		std::vector<MeshLOD>& pMeshLODs = m_asset->m_MeshLODs;
		std::vector<MeshLOD>::iterator iCur, iEnd = pMeshLODs.end();
		for (iCur = pMeshLODs.begin(); iCur != iEnd; ++iCur)
		{
			MeshLOD& lod = (*iCur);
			if (lod.m_pParaXMesh)
			{
				lod.m_pParaXMesh->InitDeviceObjects();
			}
		}

		if (m_asset->m_MeshLODs.size() > 0 && m_asset->GetPrimaryTechniqueHandle() < 0)
		{
			m_asset->SetPrimaryTechniqueHandle(m_nTechniqueHandle);
		}

		m_asset->UnLock();
		if (m_asset->TryGetModel())
			m_asset->InvalidateInstanceBounds();
	}
	return S_OK;
}

HRESULT ParaEngine::CParaXProcessor::CleanUp()
{
	return S_OK;
}

class SParaXCallBackData
{
public:
	SParaXCallBackData(ParaXEntity* pAsset_) :pAsset(pAsset_) {}

	// The manifest callback can outlive both the processor and the current world.
	asset_ptr<ParaXEntity> pAsset;

	void operator()(int nResult, AssetFileEntry* pAssetFileEntry)
	{
		if (nResult == 0)
		{
			pAsset->SetState(AssetEntity::ASSET_STATE_NORMAL);
			pAsset->m_bIsInitialized = false;
			pAsset->InitDeviceObjects();
		}
	}
};

HRESULT ParaEngine::CParaXProcessor::Destroy()
{
	if (m_pAssetFileEntry)
	{
		m_asset->SetState(AssetEntity::ASSET_STATE_SYNC_START);

		// we need to download from the web server. 
		return m_pAssetFileEntry->SyncFile_Async(SParaXCallBackData(m_asset.get()));
	}
	CleanUp();
	return S_OK;
}

HRESULT ParaEngine::CParaXProcessor::Process(void* pData, int cBytes)
{
	m_pData = (char*)pData;
	m_cBytes = cBytes;
	return S_OK;
}

// Block templates and BMax share the pe:blocktemplate mesh format. Other XML
// assets retain their usual mesh-LOD descriptor semantics.
static std::string ParaXFileFormat(const std::string& filename)
{
	std::string lower = filename;
	StringHelper::make_lower(lower);
	constexpr char suffix[] = ".blocks.xml";
	constexpr size_t length = sizeof(suffix) - 1;
	if (lower.size() >= length && lower.compare(lower.size() - length, length, suffix) == 0)
		return "bmax";
	std::string extension = CParaFile::GetFileExtension(lower);
	return extension == "blocktemplate" ? "bmax" : extension;
}

HRESULT ParaEngine::CParaXProcessor::CopyToResource()
{
	if (m_asset.get() == 0)
		return E_FAIL;
	std::string sRootFileExt;
	if (m_asset->m_MeshLODs.size() == 0)
	{
		string filename = m_asset->GetLocalFileName();

		bool bLoadHeaderFromXFile = true;
		bool bSingleLOD = true;
		const auto& key = m_asset->GetKey();
		sRootFileExt = IsBMaxPath(key, key.size()) || GetBMaxRenderMode(key) != BMaxRenderMode::FileDefault
			? "bmax" : ParaXFileFormat(filename);
		bool bIsXML = (sRootFileExt == "xml");
		string sParentDirectory = CParaFile::GetParentDirectoryFromPath(filename);

		// check in manifest
		AssetFileEntry* pEntry = CAssetManifest::GetSingleton().GetFile(filename);
		if (pEntry)
		{
			if (pEntry->DoesFileExist())
			{
				filename = pEntry->GetLocalFileName();
			}
			else
			{
				m_pAssetFileEntry = pEntry->shared_from_this();
				return E_PENDING;
			}
		}

		if (bIsXML)
		{
			sRootFileExt = "";
			CParaMeshXMLFile file;
			if (file.LoadFromFile(filename, sParentDirectory))
			{
				if (file.GetType() == CParaMeshXMLFile::TYPE_MESH_LOD)
				{
					int i;
					// check if all sub files are available locally.
					for (i = 0; i < file.GetSubMeshCount(); ++i)
					{
						CParaMeshXMLFile::CSubMesh* pSubLODMesh = file.GetSubMesh(i);
						AssetFileEntry* pEntry = CAssetManifest::GetSingleton().GetFile(pSubLODMesh->m_sFileName);
						if (pEntry)
						{
							if (pEntry->DoesFileExist())
							{
								pSubLODMesh->m_sFileName = pEntry->GetLocalFileName();
							}
							else
							{
								m_pAssetFileEntry = pEntry->shared_from_this();
								return E_PENDING;
							}
						}
					}

					if (file.m_bHasBoundingBox)
					{
					}

					for (i = 0; i < file.GetSubMeshCount(); ++i)
					{
						CParaMeshXMLFile::CSubMesh* pSubLODMesh = file.GetSubMesh(i);
						CreateMeshLODLevel(pSubLODMesh->m_fToCameraDist, pSubLODMesh->m_sFileName);
					}
					if (file.GetSubMeshCount() == 0)
					{
						OUTPUT_LOG("warning: LOD file %s does not contain any lod mesh references\n", filename.c_str());
						return E_FAIL;
					}
				}
			}
			else
			{
				OUTPUT_LOG("failed loading mesh xml file: %s\n", filename.c_str());
				return E_FAIL;
			}
		}
		else
		{
			CreateMeshLODLevel(0.f, filename);
		}
	}

	try
	{
		// preload file data to memory in the IO thread. 
		std::vector<MeshLOD>& pMeshLODs = m_MeshLODs.size() > 0 ? m_MeshLODs : m_asset->m_MeshLODs;
		for (auto iCur = pMeshLODs.begin(); iCur != pMeshLODs.end(); ++iCur)
		{
			if (!(iCur->m_pParaXMesh))
			{
				CParaFile myFile(iCur->m_sMeshFileName.c_str());

				if (myFile.isEof())
				{
					if (!iCur->m_sMeshFileName.empty()) {
						OUTPUT_LOG("warning: ParaX model file not found %s\n", iCur->m_sMeshFileName.c_str());
					}
					return E_FAIL;
				}
				std::string sExt;
				if (sRootFileExt.empty()) {
					const auto& key = m_asset->GetKey();
					sExt = IsBMaxPath(key, key.size()) || GetBMaxRenderMode(key) != BMaxRenderMode::FileDefault
						? "bmax" : ParaXFileFormat(iCur->m_sMeshFileName);
				}
				else {
					sExt = sRootFileExt;
				}

				if (sExt == "bmax")
				{
					// block max model. 
					BMaxParser p;
					const auto& key = m_asset->GetKey();
					p.SetRenderMode(IsBMaxPath(key, key.size()) ? BMaxRenderMode::Standard : GetBMaxRenderMode(key));
					ParaXEntity* pParaEntity = dynamic_cast<ParaXEntity*>(m_asset.get());
					if (pParaEntity != nullptr) {
						p.SetMergeCoplanerBlockFace(pParaEntity->GetMergeCoplanerBlockFace());
					}
					p.Load(myFile.getBuffer(), myFile.getSize());
					iCur->m_pParaXMesh = p.ParseParaXModel();
					auto pParaXMesh = iCur->m_pParaXMesh;

#ifdef ENABLE_BMAX_AUTO_LOD
					// generate LOD
					bool bGenerateLOD = true;
					if (iCur == pMeshLODs.begin())
					{
						if (pMeshLODs.size() > 1)
						{
							for (int i = 1; i < (int)pMeshLODs.size(); ++i)
							{
								if (!pMeshLODs[i].m_sMeshFileName.empty())
								{
									bGenerateLOD = false;
								}
							}
							if (bGenerateLOD)
							{
								pMeshLODs.resize(1);
							}
						}
					}
					if (bGenerateLOD)
					{
						// Scale LOD switch distances by the unscaled mesh's largest bounding dimension (baseline = 1.0m block/character),
						// so large auto_scale="false" BMax models only switch to coarse voxel LOD when their apparent screen angle is small.
						float fModelSizeScale = 1.0f;
						if (pParaXMesh)
						{
							Vector3 vExt = pParaXMesh->GetHeader().maxExtent - pParaXMesh->GetHeader().minExtent;
							float fMaxDim = (std::max)((std::max)(vExt.x, vExt.y), vExt.z);
							if (fMaxDim > 1.0f)
								fModelSizeScale = fMaxDim;
						}

						struct LODSetting {
							int nMaxTriangleCount;
							float fSwitchDistance;
						};
						const LODSetting nLodsMaxTriangleCounts[] = { {2000, 30.f}, {500, 60.f}, {100, 90.f} };

						// Each tier switches from the previous LOD at fSwitchDistance * fModelSizeScale.
						for (int i = 0; pParaXMesh && i < (int)(sizeof(nLodsMaxTriangleCounts) / sizeof(LODSetting)); i++)
						{
							if ((int)pParaXMesh->GetPolyCount() >= nLodsMaxTriangleCounts[i].nMaxTriangleCount)
							{
								MeshLOD lod;
								lod.m_pParaXMesh = p.ParseParaXModel((std::min)(nLodsMaxTriangleCounts[i].nMaxTriangleCount, (int)(pParaXMesh->GetPolyCount() / 2) - 4));
								lod.m_fromDepthSquared = Math::Sqr(120.f * fModelSizeScale);
								if (lod.m_pParaXMesh && (!p.UsesMarchingCubes() || lod.m_pParaXMesh->GetPolyCount() > 0))
								{
									pMeshLODs.back().m_fromDepthSquared = Math::Sqr(nLodsMaxTriangleCounts[i].fSwitchDistance * fModelSizeScale);
									pParaXMesh = lod.m_pParaXMesh;
									pMeshLODs.push_back(lod);
									iCur = pMeshLODs.end() - 1;
								}
							}
						}
					}
#endif
				}

#ifdef SUPPORT_FBX_MODEL_FILE
				else if (sExt == "fbx" || sExt == "gltf" || sExt == "glb")
				{
					// static or animated fbx model
					FBXParser parser(iCur->m_sMeshFileName);
					iCur->m_pParaXMesh = parser.ParseParaXModel(myFile.getBuffer(), myFile.getSize(), sExt.c_str());
				}
#else
				else if (sExt == "gltf" || sExt == "glb")
				{
					iCur->m_pParaXMesh = ParaXGltfExtras::ParseStandaloneModelFromBuffer(myFile.getBuffer(), myFile.getSize());
				}
#endif
				else if (sExt == "ply") {
					// ply point cloud 
					PLYParser parser(iCur->m_sMeshFileName);
					iCur->m_pParaXMesh = parser.ParseParaXModel(myFile.getBuffer(), myFile.getSize(), sExt.c_str());
				}
				else
				{
					CParaXSerializer serializer;
					serializer.SetFilename(iCur->m_sMeshFileName);
					iCur->m_pParaXMesh = (CParaXModel*)serializer.LoadParaXMesh(myFile);
				}
				if (iCur->m_pParaXMesh == 0)
				{
					// lod.m_pParaXMesh = new CParaXModel(ParaXHeaderDef());
					OUTPUT_LOG("warning: cannot load ParaX model file %s\n", iCur->m_sMeshFileName.c_str());
					return E_FAIL;
				}

				if (!iCur->m_pParaXMesh->IsValid())
				{
					return E_FAIL;
				}
				else
				{
					m_nTechniqueHandle = iCur->m_pParaXMesh->IsBmaxModel() ? TECH_BMAX_MODEL : TECH_CHARACTER;
				}
			}
		}
	}
	catch (...)
	{
		OUTPUT_LOG("warning: failed initialize ParaX model %s\n", m_asset->GetLocalFileName().c_str());
		return E_FAIL;
	}
	return S_OK;
}

void ParaEngine::CParaXProcessor::SetResourceError()
{
	if (m_asset.get() != 0)
	{
		m_asset->m_bIsValid = false;
	}
}

