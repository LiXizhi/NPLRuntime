//-----------------------------------------------------------------------------
// Class:	Block World Provider
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2014.2.6
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "ShapeAABB.h"
#include "ShapeSphere.h"
#ifdef USE_TINYXML2
#include <tinyxml2.h>
#else
#include <tinyxml.h>
#endif
#include <cstdio>
#include "BlockModel.h"
#include "BlockConfig.h"
#include "BlockCommon.h"
#include "BlockRegion.h"
#include "BlockLightGridBase.h"
#include "TextureEntity.h"
#include "BlockWorld.h"
#ifdef EMSCRIPTEN_SINGLE_THREAD
#include "BlockWorldClient.h"
#endif
#include "SceneObject.h"
#include "BipedObject.h"
#include "BlockMaterialManager.h"
#include "IO/FileUtils.h"
#include "IO/WorldSaveTransaction.h"
#include "IO/WorldFileList.h"
#include "IO/WorldFileCompare.h"
#include "AsyncWorldSave.h"
#ifdef PE_HAS_ASYNC_WORLD_SAVE
#include "IO/AsyncWorldBackup.h"
#include "RegionSaveSnapshot.h"
#include "util/ParaTime.h"
#include "util/StringHelper.h"
#include <filesystem>
#include <future>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#ifndef _WIN32
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#endif
#endif
#include "FileManager.h"
using namespace ParaEngine;

/** default render distance in blocks */
#define DEFAULT_RENDER_BLOCK_DISTANCE	96

namespace ParaEngine
{
	constexpr int MaxRenderChunkRadius = 128;


	inline int64_t GetBlockSparseIndex(uint16_t bx, uint16_t by, uint16_t bz)
	{
		return (((uint64)bx) << 32) + (((uint64)by) << 16) + bz;
	}
}

#ifdef PE_HAS_ASYNC_WORLD_SAVE
namespace ParaEngine { namespace AsyncWorldSave { static void Leave(CBlockWorld* world); } }
#endif

CBlockWorld::CBlockWorld()
	:m_curChunkIdW(-1), m_activeChunkDim(0), m_lastChunkIdW(-1), m_lastChunkIdW_RegionCache(-1), m_lastViewCheckIdW(0), m_dwBlockRenderMethod(BLOCK_RENDER_FAST_SHADER), m_sunIntensity(1), m_isVisibleChunkDirty(true), m_curRegionIdX(0), m_curRegionIdZ(0),
	m_pLightGrid(new CBlockLightGridBase(this)), m_bReadOnlyWorld(false), m_bIsRemote(false), m_bIsServerWorld(false), m_bCubeModePicking(false), m_isInWorld(false), m_bSaveLightMap(false),
	m_bUseAsyncLoadWorld(true), m_bRenderBlocks(true), m_group_by_chunk_before_texture(false), m_is_linear_torch_brightness(false), m_maxCacheRegionCount(0),
	m_minWorldPos(0, 0, 0), m_maxWorldPos(0xffff, 0xffff, 0xffff), m_minRegionX(0), m_minRegionZ(0), m_maxRegionX(63), m_maxRegionZ(63)
{
	m_bAutoPhysics = true;

	// 256 blocks, so that it never wraps
	m_activeChunkDimY = 16;
	SetActiveChunkRadius(12);
	m_blockTemplatesArray.resize(256, 0);

	GenerateLightBrightnessTable(m_is_linear_torch_brightness);
	// resize region
	m_pRegions = new BlockRegionPtr[64 * 64];
	memset(m_pRegions, 0, sizeof(BlockRegionPtr) * 64 * 64);

	SetRenderDist(DEFAULT_RENDER_BLOCK_DISTANCE);

	m_selectedBlockMap.resize(10);
	for (unsigned int i = 0; i < m_selectedBlockMap.size(); ++i)
	{
		auto& select_group = m_selectedBlockMap[i];
		select_group.m_color = LinearColor(0.3f, 0.3f, 0.3f, 0.4f);

		if (i % 2 == 1)
		{
			select_group.m_fScaling = 1.01f;
			select_group.m_bEnableBling = true;
		}
		else
		{
			select_group.m_fScaling = 1.f;
		}
		if (i == 4 || i == 5)
		{
			select_group.m_bOnlyRenderClickableArea = true;
			select_group.m_fScaling = 0.99f;
			select_group.m_bEnableBling = false;
		}
		if (i == BLOCK_GROUP_ID_WIREFRAME)
		{
			select_group.m_bWireFrame = true;
			select_group.m_color = LinearColor(0.2f, 0.2f, 0.2f, 0.7f);
			select_group.m_fScaling = 1.01f;
		}
		else if (i == BLOCK_GROUP_ID_HIGHLIGHT)
		{
			select_group.m_bEnableBling = true;
			select_group.m_fScaling = 1.01f;
		}
	}

	RenderableChunk::StaticInit();
}

CBlockWorld::~CBlockWorld()
{
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	AsyncWorldSave::Leave(this);
#endif
	m_isInWorld = false;
	SAFE_DELETE(m_pLightGrid);
	ClearAllBlockTemplates();
	SAFE_DELETE_ARRAY(m_pRegions);
}

void ParaEngine::CBlockWorld::EnterWorld(const string& sWorldDir, float x, float y, float z)
{
	if (m_isInWorld)
		return;

	if (!sWorldDir.empty())
		m_worldInfo.ResetWorldName(sWorldDir);
	else
		m_worldInfo.ResetWorldName(CWorldInfo::GetSingleton().GetDefaultWorldConfigName());

	m_requiresExtendedHeight = CParaFile::DoesFileExist((m_worldInfo.GetBlockGameSaveDir(true) + "extended-height.xml").c_str(), true)
		|| CParaFile::DoesFileExist((m_worldInfo.GetBlockGameSaveDir(false) + "extended-height.xml").c_str(), true);

	//init data
	// only use more region cache on 64 bits system.
	m_maxCacheRegionCount = (sizeof(void*) > 4) ? 16 : 9;

	/** only cache 4 region for networked world*/
	if (IsRemote())
		m_maxCacheRegionCount = 4;

	m_minActiveChunkId_ws.SetValue(0);

	// LoadBlockTemplateData();
	LoadBlockMaterialData();

	OUTPUT_LOG("Enter Block World %s : max region cache %d\n", m_worldInfo.GetWorldName().c_str(), m_maxCacheRegionCount);
	GetLightGrid().OnEnterWorld();

	OnViewCenterMove(x, y, z);

	m_isInWorld = true;
}

void CBlockWorld::LoadBlockMaterialData()
{
	CParaFile* pFile = NULL;

	std::string tempXml = m_worldInfo.GetBlockMaterialFileName(true);
	CParaFile file(tempXml.c_str());

	std::string gameSaveXml = m_worldInfo.GetBlockMaterialFileName(false);
	CParaFile gameSaveFile(gameSaveXml.c_str());

	if (file.isEof())
	{
		if (!gameSaveFile.isEof())
			pFile = &gameSaveFile;
	}
	else
	{
		pFile = &file;
	}

	if (pFile == NULL)
		return;

	try
	{
#ifdef USE_TINYXML2
		using namespace tinyxml2;
		typedef tinyxml2::XMLDocument XMLDocumentType;
		typedef XMLDeclaration XMLDeclarationType;
		typedef XMLElement XMLElementType;
		typedef XMLNode XMLNodeType;
#define XML_SUCCESS_ENUM_TYPE XMLError::XML_SUCCESS
#else
		typedef TiXmlDocument XMLDocumentType;
		typedef TiXmlDeclaration XMLDeclarationType;
		typedef TiXmlElement XMLElementType;
		typedef TiXmlNode XMLNodeType;
#define XML_SUCCESS_ENUM_TYPE TIXML_SUCCESS
#endif

#ifdef USE_TINYXML2
		XMLDocumentType doc(true, COLLAPSE_WHITESPACE);
		doc.Parse(pFile->getBuffer(), (int)(pFile->getSize()));
#else
		XMLDocumentType doc;
		doc.Parse(pFile->getBuffer(), 0, TIXML_DEFAULT_ENCODING);
#endif
		XMLElementType* pRoot = doc.RootElement();
		auto mgr = CGlobals::GetBlockMaterialManager();
		if (pRoot)
		{
			for (XMLNodeType* pChild = pRoot->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
			{
#ifdef USE_TINYXML2
				if (pChild->ToElement())
#else
				if (pChild->Type() == TiXmlNode::ELEMENT)
#endif
				{
					XMLElementType* pElement = pChild->ToElement();
					if (pElement)
					{
						int32_t materialID = -1;
						if (pElement->QueryIntAttribute("Id", &materialID) == XML_SUCCESS_ENUM_TYPE)
						{
							CBlockMaterial* pMaterial = mgr->CreateGetBlockMaterialByID(materialID);
							if (!pMaterial) continue;
							CParameterBlock* pParamBlock = pMaterial->GetParamBlock();
							const char* materialName = pElement->Attribute("MaterialName");
							if (materialName) pParamBlock->CreateGetParameter("MaterialName")->SetValueByString(materialName, CParameter::PARAMETER_TYPE::PARAM_STRING);
							const char* baseColor = pElement->Attribute("BaseColor");
							if (baseColor) pParamBlock->CreateGetParameter("BaseColor")->SetValueByString(baseColor, CParameter::PARAMETER_TYPE::PARAM_VECTOR4);
							const char* metallic = pElement->Attribute("Metallic");
							if (metallic) pParamBlock->CreateGetParameter("Metallic")->SetValueByString(metallic, CParameter::PARAMETER_TYPE::PARAM_FLOAT);
							const char* specular = pElement->Attribute("Specular");
							if (specular) pParamBlock->CreateGetParameter("Specular")->SetValueByString(specular, CParameter::PARAMETER_TYPE::PARAM_FLOAT);
							const char* roughness = pElement->Attribute("Roughness");
							if (roughness) pParamBlock->CreateGetParameter("Roughness")->SetValueByString(roughness, CParameter::PARAMETER_TYPE::PARAM_FLOAT);
							const char* emissiveColor = pElement->Attribute("EmissiveColor");
							if (emissiveColor) pParamBlock->CreateGetParameter("EmissiveColor")->SetValueByString(emissiveColor, CParameter::PARAMETER_TYPE::PARAM_VECTOR4);
							const char* emissive = pElement->Attribute("Emissive");
							if (emissive) pParamBlock->CreateGetParameter("Emissive")->SetValueByString(emissive, CParameter::PARAMETER_TYPE::PARAM_STRING);
							const char* opacity = pElement->Attribute("Opacity");
							if (opacity) pParamBlock->CreateGetParameter("Opacity")->SetValueByString(opacity, CParameter::PARAMETER_TYPE::PARAM_FLOAT);
							const char* normal = pElement->Attribute("Normal");
							if (normal) pParamBlock->CreateGetParameter("Normal")->SetValueByString(normal, CParameter::PARAMETER_TYPE::PARAM_STRING);
							const char* diffuse = pElement->Attribute("Diffuse");
							if (diffuse) pParamBlock->CreateGetParameter("Diffuse")->SetValueByString(diffuse, CParameter::PARAMETER_TYPE::PARAM_STRING);
							const char* materialUV = pElement->Attribute("MaterialUV");
							if (materialUV) pParamBlock->CreateGetParameter("MaterialUV")->SetValueByString(materialUV, CParameter::PARAMETER_TYPE::PARAM_VECTOR4);
						}
					}
				}
			}
		}
	}
	catch (...)
	{
		OUTPUT_LOG("error parsing block material file \n");
	}
}

// Commit metadata only after a complete write and a successful flush on close.
static bool SaveWorldMetadata(const std::string& name, const std::string& text)
{
	const auto match = MatchWorldText(name, text);
	if (match != WorldFileMatch::Different) return match == WorldFileMatch::Same;
	const auto staging = name + ".writing";
	CParaFile file;
	if (!file.CreateNewFile(staging.c_str(), true)) return false;
	const auto written = file.WriteString(text);
	return file.CloseChecked() && written >= 0 && static_cast<size_t>(written) == text.size() &&
		CParaFile::MoveFile(staging.c_str(), name.c_str());
}

static std::string BuildBlockMaterialXml()
{
	auto mgr = CGlobals::GetBlockMaterialManager();
#ifdef USE_TINYXML2
	using namespace tinyxml2;
	typedef tinyxml2::XMLDocument XMLDocumentType;
	typedef XMLDeclaration XMLDeclarationType;
	typedef XMLElement XMLElementType;
#define NewXMLElementType doc.NewElement
#else
	typedef TiXmlDocument XMLDocumentType;
	typedef TiXmlDeclaration XMLDeclarationType;
	typedef TiXmlElement XMLElementType;
#define NewXMLElementType new XMLElementType
#endif

	XMLDocumentType doc;
#ifdef USE_TINYXML2
	XMLDeclarationType* decl = doc.NewDeclaration(nullptr);
#else
	XMLDeclarationType* decl = new TiXmlDeclaration("1.0", "", "");
#endif
	doc.LinkEndChild(decl);

	XMLElementType* root = NewXMLElementType("BlockMaterials");
	doc.LinkEndChild(root);
	for (auto it = mgr->begin(); it != mgr->end(); it++)
	{
		CBlockMaterial* pMaterial = mgr->GetEntity(it->second->GetKey());
		CParameterBlock* pParamBlock = pMaterial->GetParamBlock();
		XMLElementType* pNewItem = NewXMLElementType("Material");
		pNewItem->SetAttribute("Id", pMaterial->GetKey());
		auto materialName = pParamBlock->GetParameter("MaterialName"); // vector4
		if (materialName) pNewItem->SetAttribute("MaterialName", materialName->GetValueByString());
		auto baseColor = pParamBlock->GetParameter("BaseColor"); // vector4
		if (baseColor) pNewItem->SetAttribute("BaseColor", baseColor->GetValueByString());
		auto metallic = pParamBlock->GetParameter("Metallic");   // float
		if (metallic) pNewItem->SetAttribute("Metallic", metallic->GetValueByString());
		auto specular = pParamBlock->GetParameter("Specular");   // float
		if (specular) pNewItem->SetAttribute("Specular", specular->GetValueByString());
		auto roughness = pParamBlock->GetParameter("Roughness");   // float
		if (roughness) pNewItem->SetAttribute("Roughness", roughness->GetValueByString());
		auto emissiveColor = pParamBlock->GetParameter("EmissiveColor"); // vector4
		if (emissiveColor) pNewItem->SetAttribute("EmissiveColor", emissiveColor->GetValueByString());
		auto emissive = pParamBlock->GetParameter("Emissive");   // texture
		if (emissive) pNewItem->SetAttribute("Emissive", emissive->GetValueByString());
		auto opacity = pParamBlock->GetParameter("Opacity");   // float
		if (opacity) pNewItem->SetAttribute("Opacity", opacity->GetValueByString());
		auto normal = pParamBlock->GetParameter("Normal");   // texture
		if (normal) pNewItem->SetAttribute("Normal", normal->GetValueByString());
		auto diffuse = pParamBlock->GetParameter("Diffuse");   // texture
		if (diffuse) pNewItem->SetAttribute("Diffuse", diffuse->GetValueByString());
		auto materialUV = pParamBlock->GetParameter("MaterialUV"); // vector4
		if (materialUV) pNewItem->SetAttribute("MaterialUV", materialUV->GetValueByString());
		root->LinkEndChild(pNewItem);
	}
	std::string sText;
	sText << doc;
	return sText;
}

bool CBlockWorld::SaveBlockMaterialData()
{
	return SaveWorldMetadata(m_worldInfo.GetBlockMaterialFileName(true), BuildBlockMaterialXml());
}

#ifndef NPLRUNTIME_SERVER
// A full save promotes older quick saves too. A loader must finish
// validating an existing staged RAW before we copy it over the live file.
static bool LoadingStagedRegion(CBlockWorld* world, BlockRegion* region)
{
	if (!region->IsLoading()) return false;
	auto name = world->GetWorldInfo().GetBlockRegionFileName(region->GetRegionX(), region->GetRegionZ(), true);
	return !CFileUtils::IsDiskFileMissing(CFileUtils::GetWritableFullPathForFilename(name).c_str());
}

static bool IsPublishedBlockFile(const std::string& name)
{
	// .raw.lod is a rebuildable cache. The distant terrain worker may
	// replace it between enumeration and copying, even during a save.
	if (name.size() < 4) return false;
	auto tail = name.substr(name.size() - 4);
	for (char& ch : tail)
		if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
	return tail == ".xml" || tail == ".raw";
}

// Use disk streams for publication. Asset lookup could read the installed
// copy or touch scene resources on the journal worker.
static bool CopyBlockFile(const std::string& src, const std::string& dst, int expected)
{
	if (expected < 0) return false;
	auto in = CFileUtils::OpenFile(src.c_str(), DiskFileMode::Read);
	if (!in.IsValid()) return false;
	auto out = CFileUtils::OpenFile(dst.c_str(), DiskFileMode::Write);
	bool ok = out.IsValid();
	char buffer[32768];
	for (int remaining = expected; ok && remaining > 0; )
	{
		const int n = (std::min)(remaining, static_cast<int>(sizeof(buffer)));
		ok = CFileUtils::ReadBytes(in, buffer, n) == n && CFileUtils::WriteBytes(out, buffer, n) == n;
		remaining -= n;
	}
	if (ok && CFileUtils::ReadBytes(in, buffer, 1) != 0) ok = false;
	if (out.IsValid() && !CFileUtils::CloseFile(out)) ok = false;
	return CFileUtils::CloseFile(in) && ok;
}

// Freeze the region state on the owner thread. The worker must never
// inspect a live region or assume a quick save was read in this session.
struct RegionPublication
{
	std::bitset<64 * 64> protectedFiles, rejected;
	std::string rawPrefix;
	std::string prefix;

	explicit RegionPublication(CBlockWorld* world)
	{
		if (!world) return;
		protectedFiles = world->FailedRegionFiles(false);
		prefix = world->GetWorldInfo().GetWorldName();
		if (!prefix.empty()) prefix += '_';
		rawPrefix = prefix;
		for (char& ch : prefix) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
	}

	// WorldNameFactory prefixes RAW names in legacy worlds. The paired
	// entity file always uses just the coordinates.
	int Key(std::string name, bool& raw) const
	{
		for (char& ch : name) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
		raw = name.size() >= 4 && name.compare(name.size() - 4, 4, ".raw") == 0;
		if (raw && name.compare(0, prefix.size(), prefix)) return -1;
		const auto offset = raw ? prefix.size() : 0;
		unsigned x, z;
		if (std::sscanf(name.c_str() + offset, "%2u_%2u", &x, &z) != 2 || x >= 64 || z >= 64) return -1;
		if (name.substr(offset) != std::to_string(x) + "_" + std::to_string(z) + (raw ? ".raw" : ".region.xml")) return -1;
		return int(x + z * 64);
	}
};

static bool PublishBlockChanges(const std::string& from, const std::string& to, RegionPublication& regions,
	const RegionXmlRules* rules, const std::string& workFile = {})
{
	// Never promote stale installation-side staging files. Previous quick
	// saves may include unloaded regions, so the live dirty set is insufficient.
	const auto lastSaveDir = CFileUtils::GetWritableFullPathForFilename(from);
	const auto gameSaveDir = CFileUtils::GetWritableFullPathForFilename(to);
	CSearchResult result;
	if (!ListWorldFiles(result, lastSaveDir, false)) return false;
	struct RegionChange
	{
		const CFileFindData* raw = nullptr;
		const CFileFindData* xml = nullptr;
	};
	std::map<int, RegionChange> changedRegions;
	std::vector<const CFileFindData*> otherFiles;
	uint64_t required = 0;
	for (int i = 0; i < result.GetNumOfResult(); ++i)
	{
		const auto* item = result.GetItemData(i);
		if (!item) return false;
		if (item->IsDirectory() || !IsPublishedBlockFile(item->m_sFileName)) continue;
		bool raw;
		const int key = regions.Key(item->m_sFileName, raw);
		if (key >= 0 && regions.protectedFiles[key]) continue;
		const auto src = lastSaveDir + item->m_sFileName;
		const auto dst = gameSaveDir + item->m_sFileName;
		int oldSize = 0;
		const auto match = MatchWorldFile(dst, src, static_cast<int>(item->m_dwFileSize), oldSize);
		if (match == WorldFileMatch::Error) return false;
		if (match == WorldFileMatch::Same) continue;
		if (key >= 0)
		{
			auto& change = changedRegions[key];
			auto& member = raw ? change.raw : change.xml;
			if (member) return false; // Ambiguous names for the same region file.
			member = item;
		}
		else otherFiles.push_back(item);
		// Allow space for the replacement, before-images and journal records.
		required += static_cast<uint64_t>(item->m_dwFileSize) + oldSize + 8192;
		const auto staging = dst + ".writing";
		if (workFile.empty() && CFileUtils::FileExistRaw(staging.c_str()))
		{
			const int staleSize = CFileUtils::GetFileSize(staging.c_str());
			if (staleSize < 0) return false;
			required += staleSize;
		}
	}
	if (changedRegions.empty() && otherFiles.empty()) return true;
	const double available = WorldFreeBytes(gameSaveDir);
	if (available >= 0 && available < static_cast<double>(required))
	{
		OUTPUT_LOG("not enough space to publish block world: %.0f required, %.0f available\n",
			static_cast<double>(required), available);
		return false;
	}
	// The empty-file copy path uses the native filesystem directly, so it
	// needs the directory even if the very first published file is empty.
	if (!CFileUtils::MakeDirectoryFromFilePath(gameSaveDir.c_str())) return false;
	auto publish = [&](const CFileFindData* item, const std::string& verified)
	{
		const auto src = lastSaveDir + item->m_sFileName;
		const auto dst = gameSaveDir + item->m_sFileName;
		const auto staging = workFile.empty() ? dst + ".writing" : workFile;
		const bool copied = !workFile.empty() ? CopyBlockFile(src, staging, static_cast<int>(item->m_dwFileSize)) :
			CParaFile::CopyFile(src.c_str(), staging.c_str(), true);
		if (!copied ||
			CFileUtils::GetFileSize(staging.c_str()) != static_cast<int>(item->m_dwFileSize) ||
			(!verified.empty() && MatchWorldText(staging, verified) != WorldFileMatch::Same) ||
			!CParaFile::MoveFile(staging.c_str(), dst.c_str()))
		{
			OUTPUT_LOG("failed to publish block world file %s\n", dst.c_str());
			return false;
		}
		return true;
	};
	for (const auto* item : otherFiles)
		if (!publish(item, {})) return false;
	// A successful load says nothing about the bytes on disk now. Validate
	// both changed members before replacing either, keeping only one pair
	// in memory. A change during copying must roll back the transaction.
	for (const auto& entry : changedRegions)
	{
		const auto* raw = entry.second.raw;
		const auto* xml = entry.second.xml;
		// A single changed member must match its unchanged counterpart too.
		// Do not substitute a missing file for an inaccessible one.
		const auto stem = std::to_string(entry.first % 64) + "_" + std::to_string(entry.first / 64);
		auto source = [&](const CFileFindData* item, const std::string& name)
		{
			if (item) return lastSaveDir + item->m_sFileName;
			const auto path = gameSaveDir + name;
			if (!CFileUtils::IsDiskFileMissing(path.c_str())) return path;
#ifdef WIN32
			// Resolve the unchanged member as a world read. The relative
			// lookup includes installed files and respects deletion masks.
			const auto logical = to + name;
			if (!CFileUtils::IsDiskFileMissing(logical.c_str()))
				return CFileUtils::GetFullPathForFilename(logical);
#endif
			return std::string();
		};
		const auto xmlPath = source(xml, stem + ".region.xml");
		const auto rawPath = source(raw, regions.rawPrefix + stem + ".raw");
		std::string terrain, entities;
		if (!BlockRegion::ReadRegionPair(xmlPath, xml ? static_cast<int>(xml->m_dwFileSize) :
			(xmlPath.empty() ? 0 : CFileUtils::GetFileSize(xmlPath.c_str())),
			rawPath, raw ? static_cast<int>(raw->m_dwFileSize) :
			(rawPath.empty() ? 0 : CFileUtils::GetFileSize(rawPath.c_str())), entry.first, rules, entities, terrain))
		{
			OUTPUT_LOG("error: preserving committed region, invalid or mismatched XML/RAW for %s%s\n", lastSaveDir.c_str(), stem.c_str());
			regions.rejected.set(entry.first);
			continue;
		}
		if (xml && !publish(xml, entities)) return false;
		if (raw && !publish(raw, terrain)) return false;
	}
	return true;
}
#endif

#ifdef PE_HAS_ASYNC_WORLD_SAVE
namespace ParaEngine
{
namespace AsyncWorldSave
{
	namespace
	{
		namespace fs = std::filesystem;
		constexpr int CancelRequested = -2;
		constexpr int Ready = 100;
		constexpr size_t Budget = sizeof(void*) == 4 ? 32u * 1024 * 1024 : 128u * 1024 * 1024;

		// Only retry an unlink if both the original directory and the failed
		// file still belong to this batch. A name alone is not an ownership
		// token, especially if a world was moved or another client restarted.
		struct ScratchIdentity
		{
#ifdef _WIN32
			DWORD volume = 0, high = 0, low = 0;
			FILETIME created{};

			bool CheckHandle(HANDLE file, bool directory, bool remember) noexcept
			{
				BY_HANDLE_FILE_INFORMATION info{};
				if (!GetFileInformationByHandle(file, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
					!!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) return false;
				if (!remember)
					return volume == info.dwVolumeSerialNumber && high == info.nFileIndexHigh &&
						low == info.nFileIndexLow && CompareFileTime(&created, &info.ftCreationTime) == 0;
				volume = info.dwVolumeSerialNumber;
				high = info.nFileIndexHigh;
				low = info.nFileIndexLow;
				created = info.ftCreationTime;
				return true;
			}
#else
			dev_t volume = 0;
			ino_t inode = 0;
#endif
			bool Check(const fs::path& path, bool directory, bool remember) noexcept
			{
#ifdef _WIN32
				const auto file = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
				if (file == INVALID_HANDLE_VALUE) return false;
				const bool ok = CheckHandle(file, directory, remember);
				CloseHandle(file);
				return ok;
#else
				struct stat info{};
				if (::lstat(path.c_str(), &info) != 0 || !(directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode)))
					return false;
				if (!remember) return volume == info.st_dev && inode == info.st_ino;
				volume = info.st_dev;
				inode = info.st_ino;
				return true;
#endif
			}
		};

		struct ScratchFile
		{
			fs::path path;
			ScratchIdentity identity;
			bool identified = false;

			void Remember() noexcept
			{
				identified = identity.Check(path, false, true);
				if (!identified) path.clear();
			}

			void Remove() noexcept
			{
				if (path.empty()) return;
				// The reusable publishing slot is usually empty after a move.
				if (!identified) Remember();
				if (path.empty()) return;
#ifdef _WIN32
				// Delete through the verified handle, not a second path lookup.
				const auto file = CreateFileW(path.c_str(), DELETE | FILE_READ_ATTRIBUTES,
					FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
				if (file == INVALID_HANDLE_VALUE)
				{
					const auto error = GetLastError();
					if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) path.clear();
					return;
				}
				FILE_DISPOSITION_INFO disposition{TRUE};
				const bool done = !identity.CheckHandle(file, false, false) ||
					SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
				CloseHandle(file);
				if (!done) return;
#else
				if (identity.Check(path, false, false) && ::unlink(path.c_str()) != 0) return;
#endif
				path.clear();
			}
		};

		struct Item
		{
			RegionSaveSnapshot snapshot;
			ScratchFile physical;
			std::string filename;
		};

		struct Batch;
		bool PreparePaths(Batch& batch);

		struct RegionCache
		{
			std::string data, signature;
		};

		// No world pointers, scripting objects or journal state on this side
		// of the thread boundary. A worker writes only its own new files.
		struct Batch
		{
			std::map<uint16_t, Item> items;
			std::map<std::string, RegionCache> caches;
			bool privateBatch = false, cachesPublished = false;
			fs::path scratch;
			ScratchIdentity directory;
			ScratchFile stage;
			std::string rootPath, scratchName, workFile;
			std::bitset<64 * 64> failedRegions;
			bool fullPublication = false;
			std::atomic<int> progress{0};

			const std::string& StagePath()
			{
				if (stage.path.empty()) stage.path = scratch / "publish.writing";
				return workFile;
			}

			void RetireSnapshots() noexcept
			{
				if (scratch.empty() || !directory.Check(scratch, true, false)) return;
				for (auto& entry : items) entry.second.physical.Remove();
			}

			void Cleanup() noexcept
			{
				if (scratch.empty() || !directory.Check(scratch, true, false)) return;
				for (auto& entry : items) entry.second.physical.Remove();
				stage.Remove();
				std::error_code ec;
				fs::remove(scratch, ec);
				if (!ec) scratch.clear();
			}
			~Batch() { Cleanup(); }

			void Run() noexcept
			{
				try
				{
					if (PreparePaths(*this))
					{
						int done = 0, previous = 0;
						for (auto& entry : items)
						{
							auto& item = entry.second;
							if (progress.load() == CancelRequested) break;
							item.physical.path = scratch / (std::to_string(entry.first) + ".raw");
							if (!item.snapshot.Write(item.filename))
							{
								// Write uses CREATE_NEW / O_EXCL. A colliding file is
								// never ours, even inside the private directory.
#ifdef _WIN32
								const auto error = GetLastError();
								if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
#else
								if (errno == EEXIST)
#endif
									item.physical.path.clear();
								else item.physical.Remember();
								break;
							}
							item.physical.Remember();
							std::string().swap(item.snapshot.bytes);
							const int next = (++done * Ready) / static_cast<int>(items.size());
							if (!progress.compare_exchange_strong(previous, next)) break;
							if (next == Ready) return;
							previous = next;
						}
					}
				}
				catch (...) {}
				for (auto& entry : items) std::string().swap(entry.second.snapshot.bytes);
				progress.store(-1);
			}
		};

		// Keep the guard trivially destructible: a singleton world can outlive
		// the main thread's session during process teardown.
		thread_local CBlockWorld* currentOwner = nullptr;
		struct TextFile
		{
			std::string path;
			bool compress, privateXml;
			std::vector<std::string> parts;
			size_t total = 0;
			enum State { Receiving, Complete, Failed } state = Receiving;
			bool cacheRequested = false;
			std::string cacheData, coordinatePrefix;

			bool Append(const std::string& bytes, bool last)
			{
				// Never let a later "last" publish a prefix after a failed part.
				if (state != Receiving) return false;
				state = Failed;
				if (bytes.empty() || bytes.size() > INT_MAX - total) return false;
				try { parts.emplace_back(bytes); }
				catch (...) { return false; }
				total += bytes.size();
				state = last ? Complete : Receiving;
				return true;
			}
		};
		using TextFiles = std::vector<TextFile>;
		struct RawFile
		{
			uint16_t key;
			RegionSaveSnapshot snapshot;
			std::string prepared;
		};

		// No region pointers. The worker owns files only between StartWork
		// and PollWork. The owner then accepts them in region-key order.
		struct RegionStage
		{
			struct Version { uint16_t key; uint64_t generation, source; };
			enum class Mode { Legacy, Tracking, Frozen };
			Mode mode = Mode::Legacy;
			std::vector<Version> versions;
			std::vector<RawFile> files;
			size_t next = 0, accepted = 0, bytes = 0;
			bool writing = false, published = false, done = false;
			bool advancing = false, failed = false;
			int restarts = 0;
			std::chrono::steady_clock::time_point waitingSince{};

			bool Snapshot(CBlockWorld* world, bool finish)
			{
				if (!finish) versions.clear();
				size_t index = 0;
				Scoped_WriteLock<BlockReadWriteLock> lock(world->GetReadWriteLock(), __func__);
				for (uint16_t key = 0; key < 64 * 64; ++key)
				{
					auto* region = world->GetRegion(key % 64, key / 64);
					if (!region || !region->IsModified() || region->IsLoading() || region->HasLoadFailed()) continue;
					if (!finish)
					{
						versions.push_back({key, region->GetSaveGeneration(), region->DistantSource()});
						continue;
					}
					if (index == versions.size()) return false;
					const auto& version = versions[index++];
					if (version.key != key || version.generation != region->GetSaveGeneration() ||
						version.source != region->DistantSource()) return false;
				}
				return !finish || index == versions.size();
			}
		};

		// A cancelled writer still owns its last file until it returns.
		// Join it off the owner thread, even if there is never another save.
		// Bound the outstanding batches and use one drain task per session.
		struct RetireQueue
		{
			struct Job
			{
				std::shared_ptr<Batch> batch;
				std::thread writer;
			};
			std::mutex mutex;
			std::deque<Job> pending;
			std::future<void> task;
			bool running = false;
			std::atomic<bool> stopping{false};

			bool Full()
			{
				std::lock_guard<std::mutex> lock(mutex);
				return pending.size() >= 4;
			}

			void Drain() noexcept
			{
				for (;;)
				{
					Job job;
					{
						std::lock_guard<std::mutex> lock(mutex);
						if (pending.empty())
						{
							running = false;
							return;
						}
						job = std::move(pending.front());
						pending.pop_front();
					}
					if (job.writer.joinable()) job.writer.join();
					auto& batch = *job.batch;
					batch.caches.clear();
					batch.Cleanup();
					// Keep only failed names, never snapshot payloads, during
					// backoff. Do not extend shutdown for transient file locks.
					for (auto it = batch.items.begin(); it != batch.items.end(); )
					{
						if (it->second.physical.path.empty()) it = batch.items.erase(it);
						else ++it;
					}
					for (int ms = 10; !batch.scratch.empty() && ms <= 320 && !stopping.load(); ms *= 2)
					{
						std::this_thread::sleep_for(std::chrono::milliseconds(ms));
						batch.Cleanup();
					}
				}
			}

			void Push(std::shared_ptr<Batch>& batch, std::thread& writer)
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (!running)
				{
					task = std::async(std::launch::async, &RetireQueue::Drain, this);
					running = true;
				}
				// Both allocations above and below can fail. Transfer ownership
				// only after the worker and a queue slot are available.
				pending.emplace_back();
				pending.back().batch = std::move(batch);
				pending.back().writer = std::move(writer);
			}

			~RetireQueue()
			{
				stopping.store(true);
				if (task.valid()) task.wait();
			}
		};

		struct Session
		{
			std::string directory;
			TextFiles texts;
			std::shared_ptr<double> size;
			std::thread writer;
			RetireQueue retiring;
			std::shared_ptr<Batch> batch;
			std::shared_ptr<RegionStage> regions;
			// Keep separate until StepRegions. A synchronous SaveBlockWorld
			// may still consume this prepared batch without any region steps.
			std::shared_ptr<RegionStage> nplBaseline;
			// Main thread only. Never retain a region address across ticks.
			std::vector<std::pair<uint16_t, uint64_t>> pending;
			std::shared_ptr<RegionSaveCursor> cursor;
			size_t next = 0, remaining = 0;
			bool armed = false;
			int consumed = 0;

			~Session()
			{
				currentOwner = nullptr;
				if (writer.joinable())
				{
					batch->progress.store(CancelRequested);
					writer.join();
				}
			}
		};

		// Match the thread-local native save transaction.
		thread_local Session session;

		bool PreparePaths(Batch& batch)
		{
			if (!batch.scratch.empty()) return !batch.workFile.empty();
			const auto& full = batch.rootPath;
#if defined(_WIN32) && defined(DEFAULT_FILE_ENCODING)
			fs::path root(StringHelper::MultiByteToWideChar(full.c_str(), DEFAULT_FILE_ENCODING));
#else
			fs::path root(full);
#endif
			if (root.empty()) return false;
			root = fs::absolute(root).lexically_normal();
			if (!root.has_filename()) root = root.parent_path();
			if (root == root.root_path()) return false;
			// Keep temporary data out of the world inventory, beside the
			// transaction directory so the final move stays on the same volume.
			auto scratch = root.parent_path() / batch.scratchName;
			fs::create_directories(root.parent_path());
			if (!fs::create_directory(scratch)) return false;
			if (!batch.directory.Check(scratch, true, true)) return false;
			batch.scratch = std::move(scratch);
			// The single journal worker reuses a private file on the same
			// volume. Only real destinations need durable before-images.
			const auto stage = batch.scratch / "publish.writing";
#if defined(_WIN32) && defined(DEFAULT_FILE_ENCODING)
			batch.workFile = StringHelper::WideCharToMultiByte(stage.generic_wstring().c_str(), DEFAULT_FILE_ENCODING);
#else
			batch.workFile = stage.generic_string();
#endif
			if (batch.workFile.empty() || !CParaFile::IsWritablePath(batch.workFile)) return false;
			for (auto& entry : batch.items)
			{
				auto& item = entry.second;
				const auto physical = batch.scratch / (std::to_string(entry.first) + ".raw");
#if defined(_WIN32) && defined(DEFAULT_FILE_ENCODING)
				item.filename = StringHelper::WideCharToMultiByte(physical.generic_wstring().c_str(), DEFAULT_FILE_ENCODING);
#else
				item.filename = physical.generic_string();
#endif
				if (item.filename.empty() || !CParaFile::IsWritablePath(item.filename)) return false;
			}
			return true;
		}
	}

	bool Start(CBlockWorld* world)
	{
		if (!world || currentOwner || WorldSaveTransaction::Active()) return false;
		// A saturated disk must not produce an unbounded queue of snapshots.
		// Only the owner can enqueue, so this reserves a slot until Release.
		if (session.retiring.Full()) return false;
		try
		{
			session.directory = world->GetWorldInfo().GetWorldDirectory();
			if (session.directory.empty()) return false;
			session.pending.clear();
			session.next = 0;
			session.remaining = Budget;
			{
				Scoped_WriteLock<BlockReadWriteLock> lock(world->GetReadWriteLock(), __func__);
				// GetRegion is a non-loading lookup in the 64 x 64 region grid.
				for (int i = 0; i < 64 * 64; ++i)
				{
					auto* region = world->GetRegion(i % 64, i / 64);
					// The final capture will wait for dirty script batches. Never
					// collect partial native loads or incomplete script data here.
					if (!region || region->IsLocked()) continue;
					if (region->IsModified())
						session.pending.emplace_back(i, region->GetSaveGeneration());
				}
			}
			session.batch = std::make_shared<Batch>();
			// Resolve per-client settings and allocate the unique name on the
			// owner. Only the worker creates the folder and maps RAW paths.
			session.batch->rootPath = CFileUtils::GetWritableFullPathForFilename(session.directory);
			session.batch->scratchName = ".pe-prep-" + GenerateUniqueIDByTime();
			if (session.pending.empty()) session.batch->progress.store(Ready);
			currentOwner = world;
			session.consumed = 0;
			return true;
		}
		catch (...) { return false; }
	}

	bool IsCapturing()
	{
		return currentOwner && !session.pending.empty();
	}

	static int CaptureSlice()
	{
		using Clock = std::chrono::steady_clock;
		const auto deadline = Clock::now() + std::chrono::milliseconds(3);
		auto& batch = *session.batch;
		if (currentOwner->GetWorldInfo().GetWorldDirectory() != session.directory) return -1;
		{
			Scoped_WriteLock<BlockReadWriteLock> lock(currentOwner->GetReadWriteLock(), __func__);
			while (session.remaining && session.next < session.pending.size())
			{
				const auto& entry = session.pending[session.next];
				const auto key = entry.first;
				auto* region = currentOwner->GetRegion(key % 64, key / 64);
				if (!region || region->IsLocked() || !region->IsModified() || region->GetSaveGeneration() != entry.second)
				{
					// A modified, reloaded or newly locked region will be checked
					// again during the main-thread transaction.
					session.cursor.reset();
					batch.items.erase(key);
				}
				else
				{
					auto& snapshot = batch.items[key].snapshot;
					if (!region->CaptureSaveSnapshot(snapshot, session.cursor, deadline)) return -1;
					if (session.cursor) break;
					if (snapshot.bytes.size() > session.remaining)
					{
						batch.items.erase(key);
						session.remaining = 0;
					}
					else session.remaining -= snapshot.bytes.size();
				}
				++session.next;
				if (Clock::now() >= deadline) break;
			}
		}
		if (session.remaining && session.next < session.pending.size())
			return static_cast<int>(session.next * 50 / session.pending.size());
		session.pending.clear();
		if (batch.items.empty()) batch.progress.store(Ready);
		else
		{
			session.writer = std::thread(&Batch::Run, &batch);
		}
		return 50;
	}

	int Poll()
	{
		if (!currentOwner) return -1;
		if (IsCapturing())
		{
			int result = -1;
			try { result = CaptureSlice(); }
			catch (...) {}
			if (result < 0)
			{
				session.pending.clear();
				session.batch->progress.store(-1);
			}
			if (result < 50) return result;
		}
		const int progress = session.batch->progress.load();
		return progress < 0 || progress == Ready ? progress : 50 + progress / 2;
	}

	bool Arm(CBlockWorld* world, bool beforeNpl)
	{
		if (!world || currentOwner != world || session.armed || IsCapturing() || Poll() != Ready ||
			world->GetWorldInfo().GetWorldDirectory() != session.directory) return false;
		if (session.writer.joinable()) session.writer.join();
		if (beforeNpl)
		{
			try
			{
				auto baseline = std::make_shared<RegionStage>();
				baseline->mode = RegionStage::Mode::Tracking;
				baseline->Snapshot(world, false);
				session.nplBaseline = std::move(baseline);
			}
			catch (...) { return false; }
		}
		session.armed = true;
		return true;
	}

	int PreparedCount()
	{
		return !IsCapturing() && Poll() == Ready ? static_cast<int>(session.batch->items.size()) : 0;
	}

	int ConsumedCount()
	{
		return currentOwner ? session.consumed : 0;
	}

	void Release()
	{
		if (!currentOwner) return;
		currentOwner = nullptr;
		session.armed = false;
		session.texts.clear();
		session.size.reset();
		session.regions.reset();
		session.nplBaseline.reset();
		session.pending.clear();
		session.cursor.reset();
		session.batch->progress.store(CancelRequested);
		// The writer may still be creating scratch. Never inspect the batch
		// before joining, or while the journal owns a reference.
		if (session.batch.use_count() == 1 && (session.writer.joinable() || !session.batch->scratch.empty()))
		{
			try
			{
				session.retiring.Push(session.batch, session.writer);
				return;
			}
			catch (...) {} // Dispatch failed. Join before dropping the last reference.
		}
		if (session.writer.joinable()) session.writer.join();
		session.batch.reset();
	}

	// Capture before-images while there are no main-thread callbacks. A
	// region edited since capture will still write the latest bytes at Arm.
	bool PrepareUndo()
	{
		if (!currentOwner || !WorldSaveTransaction::Owns(session.directory) || Poll() != Ready) return false;
		return WorldSaveTransaction::StartWork([batch = session.batch]() {
			if (!PreparePaths(*batch)) return false;
			for (const auto& item : batch->items)
				if (!WorldSaveTransaction::Protect(item.second.snapshot.filename)) return false;
			return true;
		}, false);
	}

	// Match Encoding.EncodeStr / EncodeHTMLInnerTextWithSpace in a single
	// scan. NPL supplies bounded fragments without splitting space pairs.
	std::string EscapeXmlPart(const std::string& text, bool attribute)
	{
		std::string out;
		out.reserve(text.size());
		size_t start = 0;
		for (size_t i = 0; i < text.size(); ++i)
		{
			const char* replacement = nullptr;
			switch (text[i])
			{
			case '&': replacement = "&amp;"; break;
			case '<': replacement = "&lt;"; break;
			case '>': replacement = "&gt;"; break;
			case '"': if (attribute) replacement = "&quot;"; break;
			case '\'': if (attribute) replacement = "&apos;"; break;
			case '\r': if (!attribute) replacement = "&#13;"; break;
			case '\n': if (!attribute) replacement = "&#10;"; break;
			case ' ':
				if (!attribute && i + 1 < text.size() && text[i + 1] == ' ')
				{
					++i;
					replacement = "&#32;";
				}
				break;
			}
			if (!replacement) continue;
			out.append(text, start, i - start);
			out.append(replacement);
			start = i + 1;
		}
		out.append(text, start, text.size() - start);
		return out;
	}

	static bool PartsComplete()
	{
		return session.texts.empty() || session.texts.back().state == TextFile::Complete;
	}

	int BeginParts(const std::string& filename, bool compress, bool privateXml)
	{
		if (!currentOwner || !session.armed || !WorldSaveTransaction::Active()) return 0;
		if (!PartsComplete() || !WorldSaveTransaction::Owns(session.directory)) return -1;
		try
		{
			auto path = CFileUtils::GetWritableFullPathForFilename(filename);
			auto root = CFileUtils::GetWritableFullPathForFilename(session.directory);
			if (root.empty()) return -1;
			if (root.back() != '/') root += '/';
			if (path.compare(0, root.size(), root) != 0) return 0;
			if (path.find('\\') != std::string::npos) return 0;
			if (path.find('\0') != std::string::npos || path.find("/../") != std::string::npos ||
				!CParaFile::IsWritablePath(path)) return -1;
			// Only the tail can be unfinished. Preserve the order of tag.xml
			// and revision.xml even when a document spans several frames.
			session.texts.push_back({std::move(path), compress || privateXml, privateXml, {}});
		}
		catch (...) { return -1; }
		return 1;
	}

	bool AppendPart(const std::string& bytes, bool last)
	{
		if (!currentOwner || !session.armed || PartsComplete() || !WorldSaveTransaction::Owns(session.directory))
			return false;
		return session.texts.back().Append(bytes, last);
	}

	static int EnqueueText(const std::string& filename, const std::string& bytes, bool compress, bool privateXml)
	{
		const int result = BeginParts(filename, compress, privateXml);
		if (result != 1) return result;
		return session.texts.back().Append(bytes, true) ? 1 : -1;
	}

	int QueueText(const std::string& filename, const std::string& bytes, bool compress)
	{
		return EnqueueText(filename, bytes, compress, false);
	}

	int QueuePrivateXml(const std::string& filename, const std::string& bytes)
	{
		return EnqueueText(filename, bytes, true, true);
	}

	bool QueueRegionCache(const std::string& xml, const std::string& data, const std::string& prefix)
	{
		if (!currentOwner || !session.armed || session.texts.empty() || !PartsComplete() ||
			!WorldSaveTransaction::Owns(session.directory)) return false;
		auto& file = session.texts.back();
		// No independent destination is accepted. An empty payload requests
		// only the signature for models whose assets are still loading.
		if (file.privateXml || file.cacheRequested || file.path.size() <= 11 ||
			file.path.compare(file.path.size() - 11, 11, ".region.xml") != 0 ||
			(!data.empty() && (data.size() < 20 || data.size() > 8 * 1024 * 1024 || data.compare(0, 4, "PIMP") != 0)) ||
			(!prefix.empty() && (prefix.size() != 13 || prefix.compare(0, 5, "PIMP1") != 0))) return false;
		try
		{
			if (CFileUtils::GetWritableFullPathForFilename(xml) != file.path) return false;
			file.cacheData = data;
			file.coordinatePrefix = prefix;
			file.cacheRequested = true;
			return true;
		}
		catch (...) { return false; }
	}

	std::string RegionCacheSignature(const std::string& xml)
	{
		if (!currentOwner || !session.armed || WorldSaveTransaction::Active() ||
			WorldSaveTransaction::WorkPending() || !session.batch->cachesPublished) return {};
		const auto& caches = session.batch->caches;
		const auto it = caches.find(CFileUtils::GetWritableFullPathForFilename(xml));
		return it == caches.end() ? std::string() : it->second.signature;
	}

	// Validate without building a second copy of the document in NPL tables.
	static bool ValidSaveXml(const std::string& xml)
	{
		if (xml.find('\0') != std::string::npos) return false;
#ifdef USE_TINYXML2
		tinyxml2::XMLDocument doc;
#else
		TiXmlDocument doc;
#endif
		doc.Parse(xml.c_str());
		return !doc.Error() && doc.RootElement() != nullptr;
	}

	static bool ReplaceText(const std::string& name, const std::string& bytes, const std::string& stage, bool verify)
	{
		const auto match = MatchWorldText(name, bytes);
		if (match == WorldFileMatch::Error) return false;
		if (match == WorldFileMatch::Same) return true;
		if (stage.empty() || !CFileUtils::MakeDirectoryFromFilePath(name.c_str())) return false;
		auto file = CFileUtils::OpenFile(stage.c_str(), DiskFileMode::Write);
		if (!file.IsValid()) return false;
		const int n = static_cast<int>(bytes.size());
		const bool complete = CFileUtils::WriteBytes(file, bytes.data(), n) == n;
		if (!CFileUtils::CloseFile(file) || !complete) return false;
		if (verify && MatchWorldText(stage, bytes) != WorldFileMatch::Same) return false;
		return CParaFile::MoveFile(stage.c_str(), name.c_str());
	}

	static bool WriteTexts(TextFiles& files, Batch& batch)
	{
		// Private worlds have no public display cache. In particular, a later
		// private write may alias an earlier public path on Windows.
		for (auto& entry : files)
		{
			if (entry.privateXml && !batch.privateBatch)
			{
				batch.privateBatch = true;
				batch.caches.clear();
			}
			const auto& name = entry.path;
			// Assemble on the worker and free the parts before parsing the XML.
			// Existing single-string callers need no additional copy.
			std::string bytes;
			if (entry.parts.size() == 1) bytes.swap(entry.parts.front());
			else
			{
				bytes.reserve(entry.total);
				for (const auto& part : entry.parts) bytes.append(part);
			}
			entry.parts.clear();
			if (entry.compress)
			{
				if (!ValidSaveXml(bytes)) return false;
				std::string archive;
				const bool ok = entry.privateXml ? AsyncWorldBackup::EncodePrivateXml(bytes, archive)
					: AsyncWorldBackup::EncodeXml(bytes, archive);
				if (!ok || archive.empty() || archive.size() > INT_MAX) return false;
				bytes.swap(archive);
			}
			if (!ReplaceText(name, bytes, batch.StagePath(), entry.compress)) return false;
			// Only the final write to a given path counts. Use the exact bytes
			// just compared or installed, including any ZIP wrapper.
			batch.caches.erase(name);
			if (entry.cacheRequested && !batch.privateBatch && bytes.size() <= 64 * 1024 * 1024 && bytes.compare(0, 4, ".pkg") != 0)
			{
				try
				{
					auto sig = entry.coordinatePrefix.empty() ? StringHelper::md5(bytes, true) :
						StringHelper::md5(entry.coordinatePrefix + StringHelper::md5(bytes), true);
					sig.resize(8);
					if (!entry.cacheData.empty()) entry.cacheData.replace(12, 8, sig);
					batch.caches.emplace(name, RegionCache{std::move(entry.cacheData), std::move(sig)});
				}
				catch (...) { OUTPUT_LOG("world save: skipped region display cache\n"); }
			}
		}
		return true;
	}

	static void PublishRegionCaches(Batch& batch)
	{
		for (auto& item : batch.caches)
		{
			auto& cache = item.second;
			if (cache.data.empty()) continue;
			bool saved = false;
			try
			{
				const auto path = item.first.substr(0, item.first.size() - 3) + "imp";
				saved = ReplaceText(path, cache.data, batch.StagePath(), true);
			}
			catch (...) {}
			if (!saved) cache.signature.clear();
			std::string().swap(cache.data);
		}
		batch.cachesPublished = true;
	}

	// All RAW destinations belong to the same .lastsave directory. Use
	// the journal's MoveFile guard for both prepared and recaptured files.
	static bool WriteRegions(Batch& batch, RegionStage& stage)
	{
		if (!CFileUtils::MakeDirectoryFromFilePath(stage.files.front().snapshot.filename.c_str())) return false;
		for (auto& file : stage.files)
		{
			const bool prepared = !file.prepared.empty();
			const auto& source = prepared ? file.prepared : batch.StagePath();
			if (!prepared)
			{
				if (!file.snapshot.Write(source)) return false;
				std::string().swap(file.snapshot.bytes);
			}
			if (!CParaFile::MoveFile(source.c_str(), file.snapshot.filename.c_str())) return false;
			if (prepared) batch.items.at(file.key).physical.path.clear();
		}
		stage.published = true;
		return true;
	}

	// Only the owner reads live regions. Preparation can predate the journal,
	// so take the version list here, in the same slice as the first NPL read.
	int SnapshotRegions(bool finish)
	{
		if (!currentOwner || !session.armed || !PartsComplete() || !WorldSaveTransaction::Owns(session.directory) ||
			currentOwner->GetWorldInfo().GetWorldDirectory() != session.directory) return -1;
		try
		{
			if (!finish)
			{
				if (session.regions) return -1;
				// Explicit bracketing starts later, after the journal opened.
				// Edits during that wait belong to this script's snapshot.
				session.regions = std::move(session.nplBaseline);
				if (!session.regions) session.regions = std::make_shared<RegionStage>();
				session.regions->mode = RegionStage::Mode::Tracking;
			}
			const auto& stage = session.regions;
			if (!stage || stage->failed || stage->mode != RegionStage::Mode::Tracking) return -1;
			stage->failed = true;
			if (!stage->Snapshot(currentOwner, finish)) return -2;
			if (finish)
			{
				auto& info = currentOwner->GetWorldInfo();
				if (QueueText(info.GetBlockMaterialFileName(true), BuildBlockMaterialXml(), false) != 1) return -1;
				stage->mode = RegionStage::Mode::Frozen;
			}
			stage->failed = false;
			return 1;
		}
		catch (...) { return -1; }
	}

	static int AdvanceRegions(CBlockWorld* world, RegionStage& stage)
	{
		using Clock = std::chrono::steady_clock;
		const auto deadline = Clock::now() + std::chrono::milliseconds(3);
		const bool frozen = stage.mode == RegionStage::Mode::Frozen;
		const size_t count = frozen ? stage.versions.size() : 64 * 64;
		auto waitForWriter = [&]() {
			if (stage.waitingSince == Clock::time_point{}) stage.waitingSince = Clock::now();
			return Clock::now() - stage.waitingSince < std::chrono::seconds(10) ? 0 : -1;
		};
		if (stage.writing)
		{
			if (!stage.published) return -1;
			// The worker can publish bytes, but only the owner may clear
			// live dirty bits, cache terrain or invoke NPL callbacks.
			while (stage.accepted < stage.files.size())
			{
				const auto& file = stage.files[stage.accepted];
				const auto key = file.key;
				auto* region = world->GetRegion(key % 64, key / 64);
				if (!region || region->NeedsFileProtection() || region->IsLoading() ||
					region->DistantSource() != file.snapshot.source) return -1;
				if (region->IsLocked()) return waitForWriter();
				stage.waitingSince = {};
				WorldSaveTransaction::OnRollback([world, key, region, edits = region->HasBlockEdits()] {
					if (world->GetRegion(key % 64, key / 64) == region) region->SetModified(true, edits);
				});
				if (!region->AcceptPublishedSave(file.snapshot) || currentOwner != world ||
					session.regions.get() != &stage || world->GetRegion(key % 64, key / 64) != region ||
					region->DistantSource() != file.snapshot.source) return -1;
				if (!file.prepared.empty()) ++session.consumed;
				++stage.accepted;
				if (Clock::now() >= deadline) return 0;
			}
			stage.files.clear();
			stage.accepted = stage.bytes = 0;
			stage.writing = stage.published = false;
		}

		Scoped_WriteLock<BlockReadWriteLock> lock(world->GetReadWriteLock(), __func__);
		while (stage.next < count && stage.bytes < Budget)
		{
			const auto* version = frozen ? &stage.versions[stage.next] : nullptr;
			const auto key = version ? version->key : static_cast<uint16_t>(stage.next);
			auto* region = world->GetRegion(key % 64, key / 64);
			if (version && (!region || !region->IsModified() || region->IsLoading() || region->HasLoadFailed() ||
				region->DistantSource() != version->source)) return -2;
			if (region && region->IsLocked())
			{
				if (region->IsLoading() || region->HasLoadFailed() || !region->IsModified())
				{
					if (session.cursor) return -1;
					++stage.next;
					continue;
				}
				return waitForWriter();
			}
			stage.waitingSince = {};
			if (session.cursor && (!region || !region->IsModified())) return -1;
			if (region && region->IsModified())
			{
				if (!session.cursor)
				{
					stage.files.push_back({key, {}, {}});
					const auto found = session.batch->items.find(key);
					if (found != session.batch->items.end() &&
						found->second.snapshot.generation == (version ? version->generation : region->GetSaveGeneration()) &&
						found->second.snapshot.source == region->DistantSource() &&
						found->second.snapshot.filename == world->GetWorldInfo().GetBlockRegionFileName(key % 64, key / 64, true))
					{
						stage.files.back().snapshot = found->second.snapshot;
						stage.files.back().prepared = found->second.filename;
					}
				}
				auto& file = stage.files.back();
				if (file.prepared.empty())
				{
					// Without complete bytes for the pinned generation we must
					// retry NPL and RAW together. Never resume with newer blocks.
					if (version && version->generation != region->GetSaveGeneration()) return -2;
					// A partial serialization cannot mix generations. After two
					// interruptions finish just this region in one owner slice.
					// Compression and file I/O stay on the worker.
					const bool changed = session.cursor && file.snapshot.generation != region->GetSaveGeneration();
					if (changed)
					{
						if (file.snapshot.source != region->DistantSource()) return -1;
						session.cursor.reset();
						file.snapshot = {};
						++stage.restarts;
					}
					if (!region->CaptureSaveSnapshot(file.snapshot, session.cursor,
						stage.restarts >= 2 ? (Clock::time_point::max)() : deadline)) return -1;
					if (session.cursor) return 0;
					stage.restarts = 0;
					stage.bytes += file.snapshot.bytes.size();
				}
			}
			++stage.next;
			if (Clock::now() >= deadline) return 0;
		}
		if (stage.files.empty())
		{
			// Newer edits on already visited keys stay dirty for the next
			// revision. Only wait for an existing staged file being validated.
			for (int i = 0; i < 64 * 64; ++i)
			{
				auto* region = world->GetRegion(i % 64, i / 64);
				if (region && !region->NeedsFileProtection() && LoadingStagedRegion(world, region))
				{
					if (stage.waitingSince == Clock::time_point{}) stage.waitingSince = Clock::now();
					return Clock::now() - stage.waitingSince < std::chrono::seconds(30) ? 0 : -1;
				}
			}
			// The first tall block may have appeared between capture slices.
			if (world->RequiresExtendedHeight() && QueueText(world->GetWorldInfo().GetBlockGameSaveDir(true) +
				"extended-height.xml", "<ExtendedHeight/>", false) != 1) return -1;
			stage.done = true;
			return 1;
		}
		stage.writing = true;
		return WorldSaveTransaction::StartWork([batch = session.batch, regions = session.regions, count] {
			try
			{
				if (PreparePaths(*batch) && WriteRegions(*batch, *regions))
				{
					if (regions->next == count) batch->RetireSnapshots();
					return true;
				}
			}
			catch (...) {}
			// Failed moves can leave the rest of a large batch on disk.
			// Do not defer file removal or snapshot disposal to Release.
			batch->Cleanup();
			regions->files.clear();
			return false;
		}, false) ? 2 : -1;
	}

	int StepRegions()
	{
		if (!currentOwner || !session.armed || !PartsComplete() || !WorldSaveTransaction::Owns(session.directory) ||
			currentOwner->GetWorldInfo().GetWorldDirectory() != session.directory) return -1;
		try
		{
			// Old NPL reaches its first region step with object XML already
			// collected. Fail and roll back if any RAW version changed since
			// Arm. Later steps must use only the matching frozen generations.
			if (!session.regions && session.nplBaseline)
			{
				session.regions = std::move(session.nplBaseline);
				const int result = SnapshotRegions(true);
				if (result != 1) return result;
			}
			if (!session.regions)
			{
				session.regions = std::make_shared<RegionStage>();
				auto& info = currentOwner->GetWorldInfo();
				if (QueueText(info.GetBlockMaterialFileName(true), BuildBlockMaterialXml(), false) != 1)
				{
					session.regions->failed = true;
					return -1;
				}
			}
			// The callback can close the world and release the session.
			const auto stage = session.regions;
			if (stage->advancing || stage->failed || stage->mode == RegionStage::Mode::Tracking) return -1;
			if (stage->done) return 1;
			stage->advancing = true;
			const int result = AdvanceRegions(currentOwner, *stage);
			stage->advancing = false;
			stage->failed = result < 0;
			return result;
		}
		catch (...)
		{
			if (session.regions) session.regions->failed = true;
			return -1;
		}
	}

	bool Publish(bool full)
	{
		return PublishChecked(full, nullptr);
	}

	bool PublishChecked(bool full, std::shared_ptr<const RegionXmlRules> rules)
	{
		if (session.regions && !session.regions->done) return false;
		if (!currentOwner || !session.armed || !PartsComplete() || !WorldSaveTransaction::Owns(session.directory)) return false;
		const auto from = currentOwner->GetWorldInfo().GetBlockGameSaveDir(true);
		const auto to = currentOwner->GetWorldInfo().GetBlockGameSaveDir(false);
		if (full && (from.empty() || to.empty())) return false;
		session.size = std::make_shared<double>(-1);
		return WorldSaveTransaction::StartWork([full, from, to, path = session.directory,
			regions = RegionPublication(full ? currentOwner : nullptr), rules = std::move(rules),
			size = session.size, batch = session.batch, files = std::move(session.texts)]() mutable {
			if (!PreparePaths(*batch) || !WriteTexts(files, *batch) ||
				(full && from != to && !PublishBlockChanges(from, to, regions, rules.get(), batch->StagePath()))) return false;
			batch->fullPublication = full;
			batch->failedRegions = regions.rejected;
			*size = WorldSizeBytes(path);
			return *size >= 0;
		}, false);
	}

	double PublishedSize()
	{
		return currentOwner && session.size && !WorldSaveTransaction::WorkPending() ? *session.size : -1;
	}

	bool Seal()
	{
		if (session.regions && !session.regions->done) return false;
		if (!currentOwner || !session.armed || !PartsComplete() || !WorldSaveTransaction::Owns(session.directory)) return false;
		if (WorldSaveTransaction::WorkPending()) return false;
		if (session.batch->fullPublication) currentOwner->RememberFailedRegions(session.batch->failedRegions);
		return WorldSaveTransaction::StartWork([batch = session.batch, files = std::move(session.texts)]() mutable {
			return WriteTexts(files, *batch);
		}, true, [batch = session.batch](bool committed) {
			if (committed) PublishRegionCaches(*batch);
			else batch->caches.clear();
			batch->Cleanup();
		});
	}

	// The rollback actions refer to live regions. Do not evict them between
	// the initial clear of the dirty bit and the final durable commit.
	static bool BlocksUnload(CBlockWorld* world)
	{
		return currentOwner == world && session.armed;
	}

	static void Leave(CBlockWorld* world)
	{
		if (currentOwner == world) Release();
	}

	static bool WriteRegion(CBlockWorld* world, BlockRegion* region)
	{
		if (session.armed && currentOwner == world && world->GetWorldInfo().GetWorldDirectory() == session.directory)
		{
			// A save callback can itself close the world. Keep the prepared
			// metadata alive until SavePrepared and its callbacks return.
			const auto batch = session.batch;
			const auto it = batch->items.find(region->GetPackedRegionIndex());
			if (it != batch->items.end())
			{
				auto& item = it->second;
				if (region->GetSaveGeneration() == item.snapshot.generation &&
					item.snapshot.filename == world->GetWorldInfo().GetBlockRegionFileName(region->GetRegionX(), region->GetRegionZ(), true))
				{
					if (!region->SavePrepared(item.snapshot, item.filename)) return false;
					// SavePrepared moved this file. No need to unlink it at release.
					item.physical.path.clear();
					++session.consumed;
					return true;
				}
			}
		}
		// Newly loaded or edited regions always save their latest data.
		region->SaveToFile();
		return true;
	}
}
}
#endif

bool CBlockWorld::SaveToFile(bool saveToTemp, const RegionXmlRules* rules)
{
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	// An OnSaveBlockRegion callback must not consume a batch a second time.
	if (AsyncWorldSave::currentOwner == this && AsyncWorldSave::session.regions) return false;
#endif
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	// NPL keeps the transaction open through the final revision write.
	// Standalone callers own just the native block publication.
	const auto directory = m_worldInfo.GetWorldDirectory();
	struct LocalSave
	{
		bool owner = false;
		~LocalSave() { if (owner) WorldSaveTransaction::Finish(false); }
	} save;
	if (!WorldSaveTransaction::Active())
	{
		if (!WorldSaveTransaction::Begin(directory)) return false;
		save.owner = true;
	}
	else if (!WorldSaveTransaction::Owns(directory)) return false;
#endif
	// Native loads of new regions do not own edits in this revision.
	for (const auto& entry : m_regionCache)
	{
		if (entry.second->NeedsFileProtection()) continue;
		if (entry.second->IsLocked() && !entry.second->IsLoading() && entry.second->IsModified()) return false;
#ifndef NPLRUNTIME_SERVER
		if (!saveToTemp && LoadingStagedRegion(this, entry.second)) return false;
#endif
	}
	if (!SaveBlockMaterialData()) return false;
	if (m_requiresExtendedHeight && !SaveWorldMetadata(m_worldInfo.GetBlockGameSaveDir(true) + "extended-height.xml", "<ExtendedHeight/>"))
		return false;
	for (auto entry = m_regionCache.begin(); entry != m_regionCache.end(); ++entry)
	{
		const auto key = entry->first;
		auto* region = entry->second;
		if (region->IsLoading() || region->HasLoadFailed() || !region->IsModified()) continue;
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
		{
			// SaveToFile clears the dirty bit before the remaining files commit.
			// Re-resolve by key because a synchronous script callback may unload it.
			WorldSaveTransaction::OnRollback([this, key, region, edits = region->HasBlockEdits()]()
			{
				auto it = m_regionCache.find(key);
				if (it != m_regionCache.end() && it->second == region) region->SetModified(true, edits);
			});
		}
#endif
#ifdef PE_HAS_ASYNC_WORLD_SAVE
		if (!AsyncWorldSave::WriteRegion(this, region)) return false;
#else
		region->SaveToFile();
#endif
		// OnSaveBlockRegion can synchronously unload this region or leave
		// the world. Reacquire the iterator before checking the dirty bit.
		entry = m_regionCache.find(key);
		if (entry == m_regionCache.end() || entry->second != region || region->IsModified()) return false;
	}
#ifndef NPLRUNTIME_SERVER
	if (!saveToTemp)
	{
		std::string lastSaveDir = m_worldInfo.GetBlockGameSaveDir(true);
		std::string gameSaveDir = m_worldInfo.GetBlockGameSaveDir(false);
		if (!lastSaveDir.empty() && !gameSaveDir.empty() && lastSaveDir != gameSaveDir)
		{
			RegionPublication regions(this);
			if (!PublishBlockChanges(lastSaveDir, gameSaveDir, regions, rules)) return false;
			RememberFailedRegions(regions.rejected);
		}
	}
#endif
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	if (save.owner)
	{
		save.owner = false;
		return WorldSaveTransaction::Finish(true);
	}
#endif
	return true;
}

void ParaEngine::CBlockWorld::LeaveWorld()
{
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	AsyncWorldSave::Leave(this);
#endif
	Scoped_WriteLock<BlockReadWriteLock> Lock_(GetReadWriteLock());

	m_railSpans.clear();
	m_curRegionIdX = 0;
	m_curRegionIdZ = 0;

	m_curChunkIdW.SetValue(-1);
	m_lastChunkIdW.SetValue(-1);
	m_lastChunkIdW_RegionCache.SetValue(-1);
	m_lastViewCheckIdW = Uint16x3(0);

	std::map<int, BlockRegion*>::iterator iter;
	while ((iter = m_regionCache.begin()) != m_regionCache.end())
	{
		BlockRegion* pRegion = iter->second;
		UnloadRegion(pRegion, false);
	}

	m_renderChunksByPosition.clear();
	m_unloadedFailedRegions.reset();
	m_failedPublication.reset();
	SetGeneratingTerrain(false);
	m_pendingRegionLoads.clear();
	m_trimRegionCache = false;
	m_freeRenderChunks = m_activeChunks;
	for (auto* chunk : m_activeChunks) chunk->OnLeaveWorld();
	m_visibleChunks.clear();

	ClearAllBlockTemplates();

	m_isInWorld = false;
	m_unloadedColumnHeights.clear();
	m_legacyHeightSession = false;
	m_requiresExtendedHeight = false;

	GetLightGrid().OnLeaveWorld();

	DeselectAllBlock(-BLOCK_GROUP_ID_MAX);

	CGlobals::GetBlockMaterialManager()->Cleanup();
}

bool ParaEngine::CBlockWorld::MatchTemplateAttribute(uint16_t templateId, BlockTemplate::BlockAttrubiteFlag flag)
{
	BlockTemplate* pTemplate = GetBlockTemplate(templateId);
	if (pTemplate)
	{
		return pTemplate->IsMatchAttribute(flag);
	}
	return false;
}

float ParaEngine::CBlockWorld::GetLightBrightnessFloat(uint8_t brightness)
{
	return m_lightBrightnessTableFloat[brightness];
}

uint8_t ParaEngine::CBlockWorld::GetLightBrightnessInt(uint8_t brightness)
{
	return m_lightBrightnessTableInt[brightness];
}

float ParaEngine::CBlockWorld::GetLightBrightnessLinearFloat(uint8_t brightness)
{
	return m_lightBrightnessLinearTableFloat[brightness];
}

float ParaEngine::CBlockWorld::GetSunIntensity()
{
	return m_sunIntensity;
}

void ParaEngine::CBlockWorld::UpdateAllActiveChunks()
{
	m_lastChunkIdW.SetValue(-1);
	m_lastChunkIdW_RegionCache.SetValue(-1);
	m_lastViewCheckIdW = Uint16x3(0);
	UpdateActiveChunk();
}

void ParaEngine::CBlockWorld::SetActiveChunkRadius(int nActiveChunkRadius)
{
	if (nActiveChunkRadius < 3 || nActiveChunkRadius > MaxRenderChunkRadius || m_activeChunkDim == 2 * (nActiveChunkRadius + 1) + 1) return;
	m_activeChunkDim = 2 * (nActiveChunkRadius + 1) + 1;
	m_activeChunkDimY = m_activeChunkDim;
	if (IsInBlockWorld()) UpdateAllActiveChunks();
}

void CBlockWorld::SetRenderDist(int nValue)
{
	nValue = (std::max)(0, (std::min)(MaxRenderChunkRadius * BlockConfig::g_chunkBlockDim, nValue));
	SetActiveChunkRadius((std::max)(3, (nValue + BlockConfig::g_chunkBlockDim / 2) / BlockConfig::g_chunkBlockDim));
	m_nRenderDistance = min(nValue, m_activeChunkDim * BlockConfig::g_chunkBlockDim / 2);
	GetLightGrid().SetLightGridSize((int)(m_nRenderDistance * 2 / BlockConfig::g_chunkBlockDim) + 2);
}

int ParaEngine::CBlockWorld::GetRenderDist()
{
	return m_nRenderDistance;
}

const Uint16x3& ParaEngine::CBlockWorld::GetEyeBlockId()
{
	return m_curCamBlockId;
}


void ParaEngine::CBlockWorld::SetEyeBlockId(const Uint16x3& eyePos)
{
	m_curCamBlockId = eyePos;
	m_curCamChunkId.x = m_curCamBlockId.x / 16;
	m_curCamChunkId.y = BlockConfig::SectionY(m_curCamBlockId.y);
	m_curCamChunkId.z = m_curCamBlockId.z / 16;
}

const Uint16x3& ParaEngine::CBlockWorld::GetEyeChunkId()
{
	return m_curCamChunkId;
}

const Int16x3 ParaEngine::CBlockWorld::GetMinActiveChunkId()
{
	return m_minActiveChunkId_ws;
}

void ParaEngine::CBlockWorld::GetCurrentCenterChunkId(Int16x3& oResult)
{
	oResult = m_curChunkIdW;
}

CBlockLightGridBase& ParaEngine::CBlockWorld::GetLightGrid()
{
	return *m_pLightGrid;
}

void ParaEngine::CBlockWorld::SetBlockRenderMethod(BlockRenderMethod method)
{
}


BlockRegion* ParaEngine::CBlockWorld::CreateGetRegion(uint16_t x, int32_t y, uint16_t z)
{
	if (!m_isInWorld || !BlockConfig::IsBlockY(y))
		return NULL;

	uint16_t region_x = x >> 9;
	uint16_t region_z = z >> 9;
	return CreateGetRegion(region_x, region_z);
}

BlockRegion* CBlockWorld::CreateGetRegion(uint16_t region_x, uint16_t region_z)
{
	BlockRegion* pRegion = GetRegion(region_x, region_z);
	if (pRegion)
	{
		return pRegion;
	}
	else if (region_x <= m_maxRegionX && region_z <= m_maxRegionZ && region_x >= m_minRegionX && region_z >= m_minRegionZ)
	{
		pRegion = new BlockRegion(region_x, region_z, this);
		if (pRegion)
		{
			char name[128];
			snprintf(name, 128, "region_%d_%d", pRegion->GetRegionX(), pRegion->GetRegionZ());
			pRegion->SetIdentifier(name);
			OUTPUT_LOG("Load region: %d %d, total regions: %d\n", pRegion->GetRegionX(), pRegion->GetRegionZ(), (int)(m_regionCache.size()));
			{
				Scoped_WriteLock<BlockReadWriteLock> Lock_(GetReadWriteLock());
				m_pRegions[pRegion->GetPackedRegionIndex()] = pRegion;
				m_regionCache[pRegion->GetPackedRegionIndex()] = pRegion;
				// Publish the new region and start its load under the same world
				// lock. A mesh reader must not win the initial region lock.
				pRegion->Load();
			}
		}
		return pRegion;
	}
	else
		return NULL;
}

void ParaEngine::CBlockWorld::ResetAllLight()
{
	for (auto& item : m_regionCache)
	{
		item.second->ClearAllLight();
	}

	auto& lightGrid = GetLightGrid();

	lightGrid.OnEnterWorld();
}

bool ParaEngine::CBlockWorld::UnloadRegion(uint16_t block_x, int32_t block_y, uint16_t block_z, bool bAutoSave /*= true*/)
{
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	if (AsyncWorldSave::BlocksUnload(this)) return false;
#endif
	uint16_t rx, rz;
	int16_t ry;
	BlockRegion* pRegion = GetRegion(block_x, block_y, block_z, rx, ry, rz);
	if (pRegion && pRegion->CanUnload()) {
		const int index = pRegion->GetPackedRegionIndex();
		UnloadRegion(pRegion, bAutoSave);
		return m_pRegions[index] == nullptr;
	}
	return false;
}

void CBlockWorld::UnloadRegion(BlockRegion* pRegion, bool bAutoSave)
{
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	if (AsyncWorldSave::BlocksUnload(this)) return;
#endif
	if (pRegion)
	{
		if (m_pRegions[pRegion->GetPackedRegionIndex()] == pRegion)
		{
			if (!IsRemote() && bAutoSave && !IsReadOnly() && pRegion->IsModified())
			{
				pRegion->SaveToFile();
				if (pRegion->IsModified()) return;
			}
			OnUnLoadBlockRegion(pRegion->GetRegionX(), pRegion->GetRegionZ());
			Scoped_WriteLock<BlockReadWriteLock> Lock_(GetReadWriteLock());
			if (bAutoSave)
			{
#ifdef EMSCRIPTEN_SINGLE_THREAD
				if (auto* client = dynamic_cast<BlockWorldClient*>(this))
					client->GetDistantTerrainCache().InvalidateForwardMesh();
#endif
				for (int z = 0; z < 32; ++z)
					for (int x = 0; x < 32; ++x)
					{
						uint32_t key = ((pRegion->GetRegionX() * 32u + x) << 16) | (pRegion->GetRegionZ() * 32u + z);
						if (!IsRemote() && pRegion->GetColumnSections(x, z).empty()) { m_unloadedColumnHeights.erase(key); continue; }
						std::vector<ChunkMaxHeight> heights;
						heights.reserve(256);
						for (int dz = 0; dz < 16; ++dz)
							for (int dx = 0; dx < 16; ++dx)
								heights.push_back(*pRegion->GetHighestBlock(x * 16 + dx, z * 16 + dz));
						if (std::all_of(heights.begin(), heights.end(), [&](const ChunkMaxHeight& h) {
							return h.m_nSolidHeight == heights.front().m_nSolidHeight && h.m_nMaxHeight == heights.front().m_nMaxHeight;
						}))
						{
							if (heights.front().m_nMaxHeight < BlockConfig::MinBlockY)
							{
								m_unloadedColumnHeights.erase(key);
								continue;
							}
							heights = std::vector<ChunkMaxHeight>(1, heights.front());
						}
						m_unloadedColumnHeights[key] = std::move(heights);
					}
			}
			m_unloadedFailedRegions[pRegion->GetPackedRegionIndex()] = pRegion->NeedsFileProtection();
			m_pRegions[pRegion->GetPackedRegionIndex()] = NULL;
			m_regionCache.erase(pRegion->GetPackedRegionIndex());
			pRegion->OnUnloadWorld();
		}
		else
		{
			OUTPUT_LOG("error: invalid UnloadRegion\n");
		}
		delete pRegion;
	}
}

BlockRegion* CBlockWorld::GetRegion(uint16_t x, int32_t y, uint16_t z, uint16_t& rs_x, int16_t& rs_y, uint16_t& rs_z)
{
	if (m_isInWorld && BlockConfig::IsBlockY(y))
	{
		uint16_t region_x = x >> 9;
		uint16_t region_z = z >> 9;

		if (region_x < 64 && region_z < 64)
		{
			BlockRegion* pRegion = m_pRegions[region_x + (region_z << 6)];
			if (pRegion)
			{
				rs_x = x & 0x1ff;
				rs_y = static_cast<int16_t>(y);
				rs_z = z & 0x1ff;
				return pRegion;
			}
		}
	}
	return NULL;
}

BlockRegion* CBlockWorld::GetRegion(uint16_t region_x, uint16_t region_z)
{
	if (region_x < 64 && region_z < 64)
		return m_pRegions[region_x + (region_z << 6)];
	else
		return NULL;
}

void CBlockWorld::ConfigureCoordinates(int version, float width)
{
	m_coordinates = BlockCoordinates();
	if (version == 1 && BlockCoordinates::IsValidWidth(width))
	{
		m_coordinates.version = version;
		m_coordinates.regionWidth = width;
		m_coordinates.blockSize = double(width) / 512;
		m_coordinates.inverse = 1 / m_coordinates.blockSize;
	}
}

void CBlockWorld::SetVerticalOffset(float offset)
{
	m_coordinates.offsetY = offset;
}

int32_t CBlockWorld::GetActiveChunkDim()
{
	return m_activeChunkDim;
}

int32_t CBlockWorld::GetActiveChunkDimY()
{
	return m_activeChunkDimY;
}


bool CBlockWorld::IsInBlockWorld()
{
	return m_isInWorld;
}

void CBlockWorld::SetReadOnly(bool bValue)
{
	m_bReadOnlyWorld = bValue;
}

bool CBlockWorld::IsReadOnly()
{
	return m_bReadOnlyWorld;
}


void ParaEngine::CBlockWorld::ClearAllBlockTemplates()
{
	std::lock_guard<std::mutex> guard(m_templateLoadMutex);
	for (auto& it : m_blockTemplates)
	{
		if (it.first < 256) {
			m_blockTemplatesArray[it.first] = NULL;
		}
		SAFE_DELETE(it.second);
	}
	m_blockTemplates.clear();
	m_inactiveBlockTemplates.clear();
	m_blockTemplateVisibleDatas.clear();
}


void CBlockWorld::SaveBlockTemplateData()
{
#ifdef USE_TINYXML2
	using namespace tinyxml2;
	tinyxml2::XMLDocument doc;

	XMLDeclaration* decl = doc.NewDeclaration(nullptr);
	doc.LinkEndChild(decl);

	XMLElement* root = doc.NewElement("BlockTemplates");
	doc.LinkEndChild(root);
	for (std::map<uint16_t, BlockTemplate*>::iterator it = m_blockTemplates.begin(); it != m_blockTemplates.end(); it++)
	{
		BlockTemplate* pTemplate = it->second;

		XMLElement* pNewItem = doc.NewElement("Template");
		pNewItem->SetAttribute("Id", pTemplate->GetID());
		pNewItem->SetAttribute("Att", pTemplate->GetAttFlag());
		pNewItem->SetAttribute("Priority", pTemplate->GetRenderPriority());
		TextureEntity* pTex = pTemplate->GetTexture0();
		if (pTex)
		{
			pNewItem->SetAttribute("Tex0", pTex->GetLocalFileName().c_str());

			pTex = pTemplate->GetTexture1();
			if (pTex)
			{
				pNewItem->SetAttribute("Tex1", pTex->GetLocalFileName().c_str());
			}

			pTex = pTemplate->GetNormalMap();
			if (pTex)
			{
				pNewItem->SetAttribute("NorMap", pTex->GetLocalFileName().c_str());
			}
		}
		root->LinkEndChild(pNewItem);
	}
	std::string fileName = m_worldInfo.GetBlockTemplateFileName(true);
	std::string sText;
	sText << doc;
	CParaFile file;
	if (file.CreateNewFile(fileName.c_str(), true))
		file.write(sText.c_str(), sText.size());
#else
	TiXmlDocument doc;

	TiXmlDeclaration* decl = new TiXmlDeclaration("1.0", "", "");
	doc.LinkEndChild(decl);

	TiXmlElement* root = new TiXmlElement("BlockTemplates");
	doc.LinkEndChild(root);
	for (std::map<uint16_t, BlockTemplate*>::iterator it = m_blockTemplates.begin(); it != m_blockTemplates.end(); it++)
	{
		BlockTemplate* pTemplate = it->second;

		TiXmlElement* pNewItem = new TiXmlElement("Template");
		pNewItem->SetAttribute("Id", pTemplate->GetID());
		pNewItem->SetAttribute("Att", pTemplate->GetAttFlag());
		pNewItem->SetAttribute("Priority", pTemplate->GetRenderPriority());
		TextureEntity* pTex = pTemplate->GetTexture0();
		if (pTex)
		{
			pNewItem->SetAttribute("Tex0", pTex->GetLocalFileName());

			pTex = pTemplate->GetTexture1();
			if (pTex)
			{
				pNewItem->SetAttribute("Tex1", pTex->GetLocalFileName());
			}

			pTex = pTemplate->GetNormalMap();
			if (pTex)
			{
				pNewItem->SetAttribute("NorMap", pTex->GetLocalFileName());
			}
		}
		root->LinkEndChild(pNewItem);
	}
	std::string fileName = m_worldInfo.GetBlockTemplateFileName(true);
	std::string sText;
	sText << doc;
	CParaFile file;
	if (file.CreateNewFile(fileName.c_str(), true))
		file.write(sText.c_str(), sText.size());
#endif
}

void CBlockWorld::LoadBlockTemplateData()
{
	CParaFile* pFile = NULL;

	std::string tempXml = m_worldInfo.GetBlockTemplateFileName(true);
	CParaFile file(tempXml.c_str());

	std::string gameSaveXml = m_worldInfo.GetBlockTemplateFileName(false);
	CParaFile gameSaveFile(gameSaveXml.c_str());

	if (file.isEof())
	{
		if (!gameSaveFile.isEof())
			pFile = &gameSaveFile;
	}
	else
	{
		pFile = &file;
	}

	if (pFile == NULL)
		return;

	try
	{
#ifdef USE_TINYXML2
		using namespace tinyxml2;
		tinyxml2::XMLDocument doc(true, COLLAPSE_WHITESPACE);
		doc.Parse(pFile->getBuffer(), (int)(pFile->getSize()));
		XMLElement* pRoot = doc.RootElement();

		if (pRoot)
		{
			for (XMLNode* pChild = pRoot->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
			{
				if (pChild->ToElement())
				{
					XMLElement* pElement = pChild->ToElement();
					if (pElement)
					{
						int32_t templateID = 0;
						int32_t categoryID = 0;
						pElement->QueryIntAttribute("Category", &categoryID);

						if (pElement->QueryIntAttribute("Id", &templateID) == XMLError::XML_SUCCESS)
						{
							uint32_t templateAtt = 0;
							if (pElement->QueryIntAttribute("Att", (int32_t*)&templateAtt) == XMLError::XML_SUCCESS)
							{
								int32_t priority = 0;
								pElement->QueryIntAttribute("Priority", &priority);

								const char* tex0 = pElement->Attribute("Tex0");
								const char* tex1 = pElement->Attribute("Tex1");
								const char* normalMap = pElement->Attribute("NorMap");

								BlockTemplate* pTemplate = RegisterTemplate(templateID & 0xffff, templateAtt, categoryID);
								if (pTemplate)
								{
									pTemplate->SetRenderPriority(priority & 0xf);
									if (tex0)
										pTemplate->SetTexture0(tex0);
									if (tex1)
										pTemplate->SetTexture1(tex1);
									if (normalMap)
										pTemplate->SetNormalMap(normalMap);
								}
							}
						}
					}
				}
			}
		}
#else
		TiXmlDocument doc;
		doc.Parse(pFile->getBuffer(), 0, TIXML_DEFAULT_ENCODING);
		TiXmlElement* pRoot = doc.RootElement();

		if (pRoot)
		{
			for (TiXmlNode* pChild = pRoot->FirstChild(); pChild != 0; pChild = pChild->NextSibling())
			{
				if (pChild->Type() == TiXmlNode::ELEMENT)
				{
					TiXmlElement* pElement = pChild->ToElement();
					if (pElement)
					{
						int32_t templateID = 0;
						int32_t categoryID = 0;
						pElement->QueryIntAttribute("Category", &categoryID);

						if (pElement->QueryIntAttribute("Id", &templateID) == TIXML_SUCCESS)
						{
							uint32_t templateAtt = 0;
							if (pElement->QueryIntAttribute("Att", (int32_t*)&templateAtt) == TIXML_SUCCESS)
							{
								int32_t priority = 0;
								pElement->QueryIntAttribute("Priority", &priority);

								int32_t temp;
								const char* tex0 = pElement->Attribute("Tex0", &temp);
								const char* tex1 = pElement->Attribute("Tex1", &temp);
								const char* normalMap = pElement->Attribute("NorMap", &temp);

								BlockTemplate* pTemplate = RegisterTemplate(templateID & 0xffff, templateAtt, categoryID);
								if (pTemplate)
								{
									pTemplate->SetRenderPriority(priority & 0xf);
									if (tex0)
										pTemplate->SetTexture0(tex0);
									if (tex1)
										pTemplate->SetTexture1(tex1);
									if (normalMap)
										pTemplate->SetNormalMap(normalMap);
								}
							}
						}
					}
				}
			}

		}
#endif
	}
	catch (...)
	{
		OUTPUT_LOG("error parsing block template file \n");
	}

}

RenderableChunk& CBlockWorld::GetActiveChunk(uint16_t x, int16_t y, uint16_t z)
{
	const auto key = GetBlockSparseIndex(x, y, z);
	auto it = m_renderChunksByPosition.find(key);
	if (it != m_renderChunksByPosition.end()) return *it->second;

	RenderableChunk* chunk;
	if (m_freeRenderChunks.empty())
	{
		chunk = new RenderableChunk();
		m_activeChunks.push_back(chunk);
	}
	else
	{
		chunk = m_freeRenderChunks.back();
		m_freeRenderChunks.pop_back();
	}
	chunk->ReuseChunk(GetRegion(x >> 5, z >> 5), PackChunkIndex(x & 31, y, z & 31));
	m_renderChunksByPosition.emplace(key, chunk);
	return *chunk;
}

BlockTemplate* CBlockWorld::GetBlockTemplate(uint16_t id)
{
	if (id < 256)
		return m_blockTemplatesArray[id];
	else
	{
		std::map<uint16_t, BlockTemplate*>::iterator it = m_blockTemplates.find(id);
		if (it == m_blockTemplates.end())
			return NULL;

		return (*it).second;
	}
}

static constexpr uint32_t PlaceholderAttributes = BlockTemplate::batt_invisible | BlockTemplate::batt_transparent;

BlockTemplate* CBlockWorld::TemplateForLoad(uint16_t id)
{
	if (!id) return nullptr; // Air, including explicit load remaps to air.
	if (auto* active = GetBlockTemplate(id)) return active;
	auto& inactive = m_inactiveBlockTemplates[id];
	if (!inactive)
		inactive.reset(new BlockTemplate(id, PlaceholderAttributes, 0));
	return inactive.get();
}

BlockTemplate* CBlockWorld::RegisterTemplate(uint16_t id, uint32_t attFlag, uint16_t category_id)
{
	Scoped_WriteLock<BlockReadWriteLock> lock(GetReadWriteLock(), __func__);
	std::lock_guard<std::mutex> guard(m_templateLoadMutex);
	if (GetBlockTemplate(id))
		return NULL;

	// Reactivate the same object so blocks already in loaded chunks see the
	// new definition without rewriting their palette ID or per-block data.
	BlockTemplate* newTemplate;
	auto inactive = m_inactiveBlockTemplates.find(id);
	if (inactive != m_inactiveBlockTemplates.end())
	{
		inactive->second->Init(attFlag, category_id);
		newTemplate = inactive->second.release();
		m_inactiveBlockTemplates.erase(inactive);
		ClearBlockRenderCache();
	}
	else
		newTemplate = new BlockTemplate(id, attFlag, category_id);
	m_blockTemplates.insert(std::pair<uint16_t, BlockTemplate*>(id, newTemplate));
	if (id < 256)
		m_blockTemplatesArray[id] = newTemplate;
	return newTemplate;
}

bool CBlockWorld::UnregisterTemplate(uint16_t id)
{
	if (id < 2000)
		return false;
	Scoped_WriteLock<BlockReadWriteLock> lock(GetReadWriteLock(), __func__);
	std::lock_guard<std::mutex> guard(m_templateLoadMutex);
	auto it = m_blockTemplates.find(id);
	if (it == m_blockTemplates.end())
		return false;
	ClearBlockRenderCache();
	// Marking chunks dirty does not release their Block::m_pTemplate pointers.
	it->second->Init(PlaceholderAttributes, 0);
	m_inactiveBlockTemplates[id].reset(it->second);
	m_blockTemplateVisibleDatas.erase(id);
	m_blockTemplates.erase(it);
	return true;
}

void CBlockWorld::SetLoadBlockIdRemap(const std::unordered_map<uint16_t, uint16_t>& remap)
{
	std::lock_guard<std::mutex> guard(m_templateLoadMutex);
	m_loadBlockIdRemap = remap;
}

void CBlockWorld::CopyRegionLoadRules(RegionXmlRules& rules) const
{
	rules.legacyHeight = m_legacyHeightSession;
	rules.remap = m_loadBlockIdRemap;
}

void CBlockWorld::ClearLoadBlockIdRemap()
{
	std::lock_guard<std::mutex> guard(m_templateLoadMutex);
	m_loadBlockIdRemap.clear();
}

void CBlockWorld::SetBlockTemplateId(float x, float y, float z, uint16_t templateId)
{
	Uint16x3 blockIdx;
	BlockCommon::ConvertToBlockIndex(x, y, z, blockIdx.x, blockIdx.y, blockIdx.z, m_coordinates);
	SetBlockId(blockIdx.x, blockIdx.y, blockIdx.z, templateId);
}

void CBlockWorld::SetBlockTemplateIdByIdx(uint16_t x, int32_t y, uint16_t z, uint16_t templateId)
{
	SetBlockId(x, y, z, templateId);
}

uint16_t CBlockWorld::GetBlockTemplateId(float x, float y, float z)
{
	Uint16x3 blockIdx;
	BlockCommon::ConvertToBlockIndex(x, y, z, blockIdx.x, blockIdx.y, blockIdx.z, m_coordinates);
	return GetBlockId(blockIdx.x, blockIdx.y, blockIdx.z);
}

uint16_t CBlockWorld::GetBlockTemplateIdByIdx(uint16_t x, int32_t y, uint16_t z)
{
	return GetBlockId(x, y, z);
}

void CBlockWorld::SetBlockUserData(float x, float y, float z, uint32_t data)
{
	Uint16x3 blockIdx;
	BlockCommon::ConvertToBlockIndex(x, y, z, blockIdx.x, blockIdx.y, blockIdx.z, m_coordinates);
	SetBlockData(blockIdx.x, blockIdx.y, blockIdx.z, data);
}

void CBlockWorld::SetBlockUserDataByIdx(uint16_t x, int32_t y, uint16_t z, uint32_t data)
{
	SetBlockData(x, y, z, data);
}

uint32_t CBlockWorld::GetBlockUserData(float x, float y, float z)
{
	Uint16x3 blockIdx;
	BlockCommon::ConvertToBlockIndex(x, y, z, blockIdx.x, blockIdx.y, blockIdx.z, m_coordinates);
	return GetBlockData(blockIdx.x, blockIdx.y, blockIdx.z);
}

uint32_t CBlockWorld::GetBlockUserDataByIdx(uint16_t x, int32_t y, uint16_t z)
{
	return GetBlockData(x, y, z);
}

bool CBlockWorld::SetBlockVisible(uint16_t templateId, bool value, bool bRefreshWorld)
{
	BlockTemplate* pTemp = GetBlockTemplate(templateId);

	if (pTemp)
	{
		if (!value == pTemp->IsMatchAttribute(BlockTemplate::batt_invisible))
			return false;

		if (!value)
		{
			BlockTemplateVisibleData visibleData;
			visibleData.lightOpyValue = pTemp->GetLightOpacity();
			visibleData.isTransparent = pTemp->IsMatchAttribute(BlockTemplate::batt_transparent);
			visibleData.torchLight = pTemp->GetTorchLight();

			m_blockTemplateVisibleDatas[templateId] = visibleData;

			pTemp->SetAttribute(BlockTemplate::batt_transparent, true);
			pTemp->SetAttribute(BlockTemplate::batt_invisible, true);
			pTemp->SetLightOpacity(0);
			pTemp->SetTorchLight(0);
		}
		else
		{
			pTemp->SetAttribute(BlockTemplate::batt_invisible, false);
			auto visibleDataItr = m_blockTemplateVisibleDatas.find(templateId);
			if (visibleDataItr != m_blockTemplateVisibleDatas.end())
			{
				pTemp->SetAttribute(BlockTemplate::batt_transparent, visibleDataItr->second.isTransparent);
				pTemp->SetLightOpacity(visibleDataItr->second.lightOpyValue);
				pTemp->SetTorchLight(visibleDataItr->second.torchLight);

				m_blockTemplateVisibleDatas.erase(templateId);
			}
		}
		if (bRefreshWorld) {
			RefreshBlockTemplate(templateId);
			return false;
		}
		return true;
	}
	return false;
}

void ParaEngine::CBlockWorld::RefreshBlockTemplate(uint16_t templateId)
{
	for (auto& iter : m_regionCache)
	{
		iter.second->SetChunksDirtyByBlockTemplate(templateId);
	}
}

uint32_t ParaEngine::CBlockWorld::SetBlockId(uint16_t x, int32_t y, uint16_t z, uint32_t nBlockID)
{
	if (!IsBuildableY(y))
		return 0;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		BlockTemplate* pTemplate = (nBlockID > 0) ? GetBlockTemplate(nBlockID) : NULL;
		pRegion->SetBlockTemplateByIndex(lx, ly, lz, pTemplate);
		if (pTemplate && (y < 0 || y > 255)) m_requiresExtendedHeight = true;
		m_isVisibleChunkDirty = true;
		return 0;
	}
	return 0;
}

uint32_t ParaEngine::CBlockWorld::GetBlockId(uint16_t x, int32_t y, uint16_t z)
{
	if (!IsBuildableY(y))
		return 0;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		return pRegion->GetBlockTemplateIdByIndex(lx, ly, lz);
	}
	return 0;
}

uint32_t ParaEngine::CBlockWorld::SetBlockData(uint16_t x, int32_t y, uint16_t z, uint32_t nBlockData)
{
	if (!IsBuildableY(y))
		return 0;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		pRegion->SetBlockUserDataByIndex(lx, ly, lz, nBlockData);
		m_isVisibleChunkDirty = true;
		return 0;
	}
	return 0;
}

uint32_t ParaEngine::CBlockWorld::GetBlockData(uint16_t x, int32_t y, uint16_t z)
{
	if (!IsBuildableY(y))
		return 0;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		return pRegion->GetBlockUserDataByIndex(lx, ly, lz);
	}
	return 0;
}

bool ParaEngine::CBlockWorld::SetBlockMaterial(uint16_t x, int32_t y, uint16_t z, int16_t nFaceId, int32_t nMaterial)
{
	if (!IsBuildableY(y))
		return false;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		pRegion->SetBlockMaterial(lx, ly, lz, nFaceId, nMaterial);
		m_isVisibleChunkDirty = true;
		return true;
	}
	return false;
}

int32_t ParaEngine::CBlockWorld::GetBlockMaterial(uint16_t x, int32_t y, uint16_t z, int16_t nFaceId)
{
	if (!IsBuildableY(y))
		return -1;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		return pRegion->GetBlockMaterial(lx, ly, lz, nFaceId);
	}
	return -1;
}

void ParaEngine::CBlockWorld::LoadBlockAsync(uint16_t x, int32_t y, uint16_t z, uint16_t blockId, uint32_t userData)
{
	if (!IsBuildableY(y)) return;
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		pRegion->LoadBlockAsync(lx, ly, lz, blockId, userData);
	}
}

Block* CBlockWorld::GetBlock(uint16_t x_ws, int32_t y_ws, uint16_t z_ws)
{
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x_ws, y_ws, z_ws, lx, ly, lz);

	if (pRegion)
	{
		return pRegion->GetBlock(lx, ly, lz);
	}
	return NULL;
}


Block* CBlockWorld::GetUnlockBlock(uint16_t x, int32_t y, uint16_t z)
{
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion && !pRegion->IsLocked())
	{
		return pRegion->GetBlock(lx, ly, lz);
	}
	return nullptr;
}

BlockTemplate* CBlockWorld::GetBlockTemplate(uint16_t x, int32_t y, uint16_t z)
{
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		return pRegion->GetBlockTemplateByIndex(lx, ly, lz);
	}
	return NULL;
}

BlockTemplate* CBlockWorld::GetBlockTemplate(Uint16x3& blockId)
{
	return GetBlockTemplate(blockId.x, blockId.y, blockId.z);
}

void CBlockWorld::SetRailSpan(uint16_t x, uint16_t y, uint16_t z, const RailSpan* span)
{
	Scoped_WriteLock<BlockReadWriteLock> guard(GetReadWriteLock());
	auto key = RailKey(x, y, z);
	if (span)
		m_railSpans[key] = *span;
	else if (!m_railSpans.erase(key))
		return;
	Uint16x3 chunk(x >> 4, y >> 4, z >> 4);
	SetChunkDirty(chunk, true);
}

void CBlockWorld::SetChunkDirty(Uint16x3& chunkId_ws, bool isDirty)
{
	int16_t regionX = chunkId_ws.x >> 5;
	int16_t regionZ = chunkId_ws.z >> 5;

	BlockRegion* pRegion = GetRegion(regionX, regionZ);
	if (pRegion)
	{
		int16_t chunkX_rs = chunkId_ws.x & 0x1f;
		int16_t chunkZ_rs = chunkId_ws.z & 0x1f;

		int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, chunkId_ws.y, chunkZ_rs);
		pRegion->SetChunkDirty(packedChunkId_rs, isDirty);
	}
}

void ParaEngine::CBlockWorld::SetChunkLightDirty(Uint16x3& chunkId_ws)
{
	int16_t regionX = chunkId_ws.x >> 5;
	int16_t regionZ = chunkId_ws.z >> 5;

	BlockRegion* pRegion = GetRegion(regionX, regionZ);
	if (pRegion)
	{
		int16_t chunkX_rs = chunkId_ws.x & 0x1f;
		int16_t chunkZ_rs = chunkId_ws.z & 0x1f;

		int32_t packedChunkId_rs = PackChunkIndex(chunkX_rs, chunkId_ws.y, chunkZ_rs);
		pRegion->SetChunkLightDirty(packedChunkId_rs);
	}
}


const ChunkMaxHeight* CBlockWorld::GetHighestBlock(uint16_t blockX_ws, uint16_t blockZ_ws)
{
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(blockX_ws, 0, blockZ_ws, lx, ly, lz);
	if (pRegion && !pRegion->IsLocked())
		return pRegion->GetHighestBlock(lx, lz);
	auto it = m_unloadedColumnHeights.find((uint32_t(blockX_ws >> 4) << 16) | (blockZ_ws >> 4));
	if (it == m_unloadedColumnHeights.end()) return nullptr;
	auto& heights = it->second;
	return &heights[heights.size() == 1 ? 0 : ((blockZ_ws & 15) << 4) + (blockX_ws & 15)];
}

void CBlockWorld::GetMaxBlockHeightWatchingSky(uint16_t blockX_ws, uint16_t blockZ_ws, ChunkMaxHeight* pResult)
{
	const ChunkMaxHeight* pBlockHeight = NULL;
	pBlockHeight = GetHighestBlock(blockX_ws, blockZ_ws);
	if (pBlockHeight)
		pResult[0] = *pBlockHeight;

	pBlockHeight = GetHighestBlock(blockX_ws + 1, blockZ_ws);
	if (pBlockHeight)
		pResult[1] = *pBlockHeight;

	pBlockHeight = GetHighestBlock(blockX_ws - 1, blockZ_ws);
	if (pBlockHeight)
		pResult[2] = *pBlockHeight;

	pBlockHeight = GetHighestBlock(blockX_ws, blockZ_ws + 1);
	if (pBlockHeight)
		pResult[3] = *pBlockHeight;

	pBlockHeight = GetHighestBlock(blockX_ws, blockZ_ws - 1);
	if (pBlockHeight)
		pResult[4] = *pBlockHeight;
}

bool ParaEngine::CBlockWorld::IsChunkColumnInActiveRange(int16_t curChunkWX, int16_t curChunkWZ)
{
	return (curChunkWX >= m_minActiveChunkId_ws.x && curChunkWX < (m_minActiveChunkId_ws.x + m_activeChunkDim) &&
		curChunkWZ >= m_minActiveChunkId_ws.z && curChunkWZ < (m_minActiveChunkId_ws.z + m_activeChunkDim));
}

bool CBlockWorld::RefreshChunkColumn(int16_t curChunkWX, int16_t curChunkWZ)
{
	if (!IsChunkColumnInActiveRange(curChunkWX, curChunkWZ)) return false;
	auto* region = GetRegion(curChunkWX >> 5, curChunkWZ >> 5);
	if (region)
	{
		for (int y : region->GetColumnSections(curChunkWX, curChunkWZ))
		{
			auto it = m_renderChunksByPosition.find(GetBlockSparseIndex(curChunkWX, y, curChunkWZ));
			if (it != m_renderChunksByPosition.end()) it->second->SetChunkDirty(true);
		}
	}
	GetLightGrid().AddDirtyColumn(curChunkWX, curChunkWZ);
	m_isVisibleChunkDirty = true;
	return true;
}

void CBlockWorld::UpdateActiveChunk()
{
	UpdateActiveChunkRange(false);
}

void CBlockWorld::UpdateActiveChunkRange(bool streamRegions)
{
	const int radius = m_activeChunkDim / 2;
	m_minActiveChunkId_ws = Int16x3(m_curChunkIdW.x - radius, m_curChunkIdW.y - radius, m_curChunkIdW.z - radius);
	for (auto it = m_renderChunksByPosition.begin(); it != m_renderChunksByPosition.end(); )
	{
		auto* chunk = it->second;
		const auto pos = chunk->GetChunkPosWs();
		if (!chunk->IsBuildingBuffer() && (!IsChunkColumnInActiveRange(pos.x, pos.z) || abs(pos.y - m_curChunkIdW.y) > radius))
		{
			chunk->ReuseChunk(nullptr, -1);
			m_freeRenderChunks.push_back(chunk);
			it = m_renderChunksByPosition.erase(it);
		}
		else ++it;
	}
	m_pendingRegionLoads.clear();
	const int firstX = (std::max)(int(m_minRegionX), int(m_minActiveChunkId_ws.x) >> 5);
	const int firstZ = (std::max)(int(m_minRegionZ), int(m_minActiveChunkId_ws.z) >> 5);
	const int lastX = (std::min)(int(m_maxRegionX), (m_curChunkIdW.x + radius) >> 5);
	const int lastZ = (std::min)(int(m_maxRegionZ), (m_curChunkIdW.z + radius) >> 5);
	for (int rz = firstZ; rz <= lastZ; ++rz)
	{
		for (int rx = firstX; rx <= lastX; ++rx)
		{
			if (GetRegion(rx, rz)) continue;
			// Distance to the closest column includes border regions at a region crossing.
			const int dx = (std::max)(0, (std::max)(rx * 32 - m_curChunkIdW.x, m_curChunkIdW.x - (rx * 32 + 31)));
			const int dz = (std::max)(0, (std::max)(rz * 32 - m_curChunkIdW.z, m_curChunkIdW.z - (rz * 32 + 31)));
			const int distanceSq = dx * dx + dz * dz;
			if (!streamRegions || distanceSq <= 4 * 4)
				CreateGetRegion(rx, rz);
			else if (distanceSq <= (radius + 2) * (radius + 2))
				m_pendingRegionLoads.emplace_back(distanceSq, rx + (rz << 6));
		}
	}
	std::sort(m_pendingRegionLoads.rbegin(), m_pendingRegionLoads.rend());
}

bool CBlockWorld::RefreshAllLightsInColumn(uint16_t chunkX_ws, uint16_t chunkZ_ws)
{
	uint16_t regionX = chunkX_ws / BlockConfig::g_regionChunkDimX;
	uint16_t regionZ = chunkZ_ws / BlockConfig::g_regionChunkDimZ;

	BlockRegion* pRegion = GetRegion(regionX, regionZ);
	return pRegion && pRegion->RefreshAllLightsInColumn(chunkX_ws, chunkZ_ws);
}

void CBlockWorld::NotifyBlockHeightMapChanged(uint16_t blockIdX_ws, uint16_t blockIdZ_ws, ChunkMaxHeight& prevBlockHeight)
{
	GetLightGrid().NotifyBlockHeightChanged(blockIdX_ws, blockIdZ_ws, prevBlockHeight);
}


bool CBlockWorld::GetBlockBrightness(Uint16x3& blockId_ws, uint8_t* brightness, int nSize, int nLightType)
{
	return GetLightGrid().GetBrightness(blockId_ws, brightness, nSize, nLightType);
}

bool CBlockWorld::GetBlockMeshBrightness(Uint16x3& blockId_ws, uint8_t* brightness, int nLightType)
{
	BlockTemplate* pBlock = GetBlockTemplate(blockId_ws);
	if (pBlock && !pBlock->IsTransparent())
	{
		// if the block is solid, we will return the max brightness of the block's 6 neighbors. 
		uint8_t brightnesses[14];
		int nSize = 7;
		if (GetBlockBrightness(blockId_ws, brightnesses, nSize, nLightType))
		{
			uint8_t max_value = brightnesses[1];
			for (int i = 2; i < nSize; i++)
			{
				if (max_value < brightnesses[i])
					max_value = brightnesses[i];
			}
			brightness[0] = max_value;
			if (nLightType == 2)
			{
				max_value = brightnesses[1 + nSize];
				for (int i = 2; i < nSize; i++)
				{
					if (max_value < brightnesses[i + nSize])
						max_value = brightnesses[i + nSize];
				}
				brightness[1] = max_value;
			}
			return true;
		}
		else
			return false;
	}
	else
	{
		// if the block in Not solid, we will simply return the block's brightness. 
		return (GetBlockBrightness(blockId_ws, brightness, 1, nLightType));
	}
}


float CBlockWorld::GetBlockBrightnessReal(Uint16x3& blockId_ws, float* pBrightness)
{
	uint8_t brightness = 0;
	GetBlockMeshBrightness(blockId_ws, &brightness, -1);
	float fBrightness = GetLightBrightnessFloat(brightness);
	if (pBrightness != NULL)
		pBrightness[0] = fBrightness;
	return fBrightness;
}

float CBlockWorld::GetBlockBrightnessReal(const Vector3& vPos, float* pBrightness)
{
	Uint16x3 blockId_ws(0, 0, 0);
	BlockCommon::ConvertToBlockIndex(vPos.x, vPos.y, vPos.z, blockId_ws.x, blockId_ws.y, blockId_ws.z, m_coordinates);
	return GetBlockBrightnessReal(blockId_ws, pBrightness);
}

void CBlockWorld::SetLightBlockDirty(Uint16x3& blockId_ws, bool isSunLight)
{
	GetLightGrid().SetLightDirty(blockId_ws, isSunLight, 1);
}

int32_t CBlockWorld::GetBlocksInRegion(Uint16x3& startChunk_ws, Uint16x3& endChunk_ws, uint32_t matchType, const luabind::adl::object& result, uint32_t verticalSectionFilter)
{
	int32_t blockCount = 0;
	for (uint16_t x = startChunk_ws.x; x <= endChunk_ws.x; x++)
	{
		uint16_t regionX = x >> 5;
		for (uint16_t z = startChunk_ws.z; z <= endChunk_ws.z; z++)
		{
			uint16_t regionZ = z >> 5;

			BlockRegion* pRegion = GetRegion(regionX, regionZ);
			if (pRegion)
			{
				if (verticalSectionFilter == 0)
					pRegion->GetBlocksInChunk(x, z, startChunk_ws.y, endChunk_ws.y, matchType, result, blockCount);
				else
					pRegion->GetBlocksInChunk(x, z, verticalSectionFilter, matchType, result, blockCount);
			}
		}
	}
	return blockCount;
}


void CBlockWorld::SetCubeModePicking(bool bIsCubeModePicking)
{
	m_bCubeModePicking = bIsCubeModePicking;
}

bool CBlockWorld::IsCubeModePicking()
{
	return m_bCubeModePicking;
}

bool CBlockWorld::Pick(const Vector3& rayOrig, const Vector3& dir, float length, PickResult& result, uint32_t filter, const std::function<bool(uint32 bx, int32_t by, uint32 bz, const BlockTemplate* pBlock)>& blockFilterCallback)
{
	if (m_coordinates.IsUnit())
		return PickScaled<true>(rayOrig, dir, length, result, filter, blockFilterCallback);
	return PickScaled<false>(rayOrig, dir, length, result, filter, blockFilterCallback);
}

template<bool Unit>
bool CBlockWorld::PickScaled(const Vector3& rayOrig, const Vector3& dir, float length, PickResult& result, uint32_t filter, const std::function<bool(uint32 bx, int32_t by, uint32 bz, const BlockTemplate* pBlock)>& blockFilterCallback)
{
	const float scale = Unit ? 1.f : float(m_coordinates.blockSize);
	const float offsetY = Unit ? 0.f : m_coordinates.offsetY;
	if (!m_isInWorld)
		return false;
	//////////////////////////////////////////////////////////////
	//
	// use 3D DDA algorithm to find hit block more detail see 
	// http://www.flipcode.com/archives/Raytracing_Topics_Techniques-Part_4_Spatial_Subdivisions.shtml
	//
	//////////////////////////////////////////////////////////////

	Uint16x3 tempBlockId;
	BlockCommon::ConvertToBlockIndex(rayOrig.x, rayOrig.y, rayOrig.z, tempBlockId.x, tempBlockId.y, tempBlockId.z, m_coordinates);
	int32_t startBlockIdX = tempBlockId.x;
	int32_t startBlockIdY = tempBlockId.y;
	int32_t startBlockIdZ = tempBlockId.z;

	int32_t curBlockIdX = startBlockIdX;
	int32_t curBlockIdY = startBlockIdY;
	int32_t curBlockIdZ = startBlockIdZ;

	//ray tracing direction
	int32_t blockStepX;
	int32_t blockStepY;
	int32_t blockStepZ;

	//setup 3d dda init value
	Vector3 nextBlockPos;
	if (dir.x > 0)
	{
		blockStepX = 1;
		nextBlockPos.x = (curBlockIdX + 1) * scale;
	}
	else
	{
		blockStepX = -1;
		nextBlockPos.x = curBlockIdX * scale;
	}

	if (dir.y > 0)
	{
		blockStepY = 1;
		nextBlockPos.y = (curBlockIdY + 1) * scale;
	}
	else
	{
		blockStepY = -1;
		nextBlockPos.y = curBlockIdY * scale;
	}

	if (dir.z > 0)
	{
		blockStepZ = 1;
		nextBlockPos.z = (curBlockIdZ + 1) * scale;
	}
	else
	{
		blockStepZ = -1;
		nextBlockPos.z = curBlockIdZ * scale;
	}

	// distance we can travel along the ray before hitting a block boundary, in either of the three axis.
	Vector3 errDist;
	// the delta distance to travel in the three axis, before we move to next block. This is a constant;
	Vector3 delta;

	float maxRayDist = 100000;
	if (dir.x != 0)
	{
		float invX = 1.0f / dir.x;
		errDist.x = (nextBlockPos.x - rayOrig.x) * invX;
		delta.x = scale * blockStepX * invX;
	}
	else
		errDist.x = maxRayDist;

	if (dir.y != 0)
	{
		float invY = 1.0f / dir.y;
		errDist.y = (nextBlockPos.y - rayOrig.y + offsetY) * invY;
		delta.y = scale * blockStepY * invY;
	}
	else
		errDist.y = maxRayDist;

	if (dir.z != 0)
	{
		float invZ = 1.0f / dir.z;
		errDist.z = (nextBlockPos.z - rayOrig.z) * invZ;
		delta.z = scale * blockStepZ * invZ;
	}
	else
		errDist.z = maxRayDist;

	int16_t curRegionX = -1;
	int16_t curRegionZ = -1;
	BlockRegion* curRegion = NULL;
	int32_t side;
	while (true)
	{
		//find the smallest value of traveledDist and going alone that direction
		float distTraveled = 0;
		if (errDist.x < errDist.y)
		{
			if (errDist.x < errDist.z)
			{
				distTraveled = errDist.x;
				curBlockIdX += blockStepX;
				errDist.x += delta.x;
				side = 0;
			}
			else
			{
				distTraveled = errDist.z;
				curBlockIdZ += blockStepZ;
				errDist.z += delta.z;
				side = 2;
			}
		}
		else
		{
			if (errDist.y < errDist.z)
			{
				distTraveled = errDist.y;
				curBlockIdY += blockStepY;
				errDist.y += delta.y;
				side = 4;
			}
			else
			{
				distTraveled = errDist.z;
				curBlockIdZ += blockStepZ;
				errDist.z += delta.z;
				side = 2;
			}
		}

		uint16_t regionX = curBlockIdX >> 9;
		uint16_t regionZ = curBlockIdZ >> 9;
		if (regionX != curRegionX || regionZ != curRegionZ)
		{
			curRegionX = regionX;
			curRegionZ = regionZ;
			curRegion = GetRegion(curRegionX, curRegionZ);
		}

		if (curRegion == NULL || curBlockIdX < 0 || curBlockIdZ < 0)
			return false;

		Block* pBlock = BlockConfig::IsBlockY(curBlockIdY) ? curRegion->GetBlock(curBlockIdX & 0x1ff, curBlockIdY, curBlockIdZ & 0x1ff) : nullptr;
		BlockTemplate* pBlockTemplate = NULL;
		if (pBlock != 0 && (pBlockTemplate = pBlock->GetTemplate()) != 0 && ((pBlockTemplate->GetAttFlag() & filter) > 0)
			&& (!blockFilterCallback || blockFilterCallback(curBlockIdX, curBlockIdY, curBlockIdZ, pBlockTemplate)))
		{
			const double blockSize = scale;
			float rayLength = -1;

			if (side == 0 && blockStepX <= 0)
				side = 1;
			if (side == 2 && blockStepZ <= 0)
				side = 3;
			if (side == 4 && blockStepY <= 0)
				side = 5;

			if (pBlockTemplate->GetBlockModel().IsCubeAABB() || IsCubeModePicking())
			{
				rayLength = distTraveled;
			}
			else
			{
				// use AABB for non-cube model
				CShapeAABB aabbs[6];
				const int nAABBCount = pBlockTemplate->GetPickingAABBs(this, curBlockIdX, curBlockIdY, curBlockIdZ, aabbs, 6);
				Vector3 vOrig = rayOrig - Vector3((float)(blockSize * curBlockIdX), (float)(blockSize * curBlockIdY + offsetY), (float)(blockSize * curBlockIdZ));

				for (int i = 0; i < nAABBCount; ++i)
				{
					float fHitDist = -1;
					int nHitSide = 0;
					if (aabbs[i].IntersectOutside(&fHitDist, &vOrig, &dir, &nHitSide) && (rayLength < 0 || fHitDist < rayLength))
					{
						rayLength = fHitDist;
						side = nHitSide;
					}
				}
			}

			if (rayLength >= 0)
			{
				m_selectBlockIdW.x = curBlockIdX;
				m_selectBlockIdW.y = curBlockIdY;
				m_selectBlockIdW.z = curBlockIdZ;

				float collsionX = rayOrig.x + rayLength * dir.x;
				float collsionY = rayOrig.y + rayLength * dir.y;
				float collsionZ = rayOrig.z + rayLength * dir.z;

				result.X = collsionX;
				result.Y = collsionY;
				result.Z = collsionZ;

				result.BlockX = curBlockIdX;
				result.BlockY = curBlockIdY;
				result.BlockZ = curBlockIdZ;

				result.Side = side;
				result.Distance = rayLength;
				return true;
			}
		}
		if (distTraveled > length)
			return false;
	}
	return false;
}

bool CBlockWorld::IsObstructionBlock(uint16_t x, int32_t y, uint16_t z)
{
	if (!m_isInWorld)
		return 0;

	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);

	if (pRegion)
	{
		uint32_t templateId = pRegion->GetBlockTemplateIdByIndex(lx, ly, lz);
		if (templateId > 0)
		{
			BlockTemplate* temp = GetBlockTemplate(templateId);
			if (temp && temp->IsMatchAttribute(BlockTemplate::batt_obstruction))
				return true;
		}
	}
	return false;
}

void CBlockWorld::SetTemplatePhysicsProperty(uint16_t id, const char* property)
{
	BlockTemplate* pTemplate = GetBlockTemplate(id);
	if (pTemplate)
	{
		pTemplate->SetPhysicsProperty(property);
	}
}

const char* CBlockWorld::GetTemplatePhysicsProperty(uint16_t id)
{
	BlockTemplate* pTemplate = GetBlockTemplate(id);
	if (pTemplate)
	{
		pTemplate->GetPhysicsProperty();
	}
	return "";
}

void CBlockWorld::SetTemplateTexture(uint16_t id, const char* textureName)
{
	BlockTemplate* pTemplate = GetBlockTemplate(id);
	if (pTemplate)
	{
		std::string sTextureName = textureName;

#ifdef USE_TEXTURE_NAME_FOR_BLOCK_TEXTURING
		if (sTextureName.find("_three") != std::string::npos)
		{
			if (pTemplate->IsMatchAttribute(BlockTemplate::batt_singleSideTex))
			{
				pTemplate->SetAttribute(BlockTemplate::batt_singleSideTex, false);
				pTemplate->SetAttribute(BlockTemplate::batt_threeSideTex, true);
				pTemplate->SetAttribute(BlockTemplate::batt_fourSideTex, false);
				pTemplate->GetBlockModel().LoadModelByTexture(3);
				ClearBlockRenderCache();
			}
		}
		else if (sTextureName.find("_four") != std::string::npos)
		{
			if (pTemplate->IsMatchAttribute(BlockTemplate::batt_singleSideTex))
			{
				pTemplate->SetAttribute(BlockTemplate::batt_singleSideTex, false);
				pTemplate->SetAttribute(BlockTemplate::batt_threeSideTex, false);
				pTemplate->SetAttribute(BlockTemplate::batt_fourSideTex, true);
				pTemplate->GetBlockModel().LoadModelByTexture(4);
				ClearBlockRenderCache();
			}
		}
		else
		{
			if (pTemplate->IsMatchAttribute(BlockTemplate::batt_threeSideTex))
			{
				pTemplate->SetAttribute(BlockTemplate::batt_singleSideTex, true);
				pTemplate->SetAttribute(BlockTemplate::batt_threeSideTex, false);
				pTemplate->SetAttribute(BlockTemplate::batt_fourSideTex, false);
				pTemplate->GetBlockModel().LoadModelByTexture(0);
				ClearBlockRenderCache();
			}
		}
#endif
		pTemplate->SetTexture0(textureName);
	}
}

void CBlockWorld::SuspendLightUpdate()
{
	GetLightGrid().SuspendLightUpdate();
}

void CBlockWorld::ResumeLightUpdate()
{
	GetLightGrid().ResumeLightUpdate();
}

bool CBlockWorld::IsLightUpdateSuspended()
{
	return GetLightGrid().IsLightUpdateSuspended();
}

void CBlockWorld::SetChunkColumnTimeStamp(uint16_t x, uint16_t z, uint16_t nTimeStamp)
{
	int16_t y = 0;
	BlockRegion* pRegion = GetRegion(x, y, z, x, y, z);
	if (pRegion)
	{
		pRegion->SetChunkColumnTimeStamp(x, z, nTimeStamp);
	}
}

int32_t CBlockWorld::GetChunkColumnTimeStamp(uint16_t x, uint16_t z)
{
	int16_t y = 0;
	BlockRegion* pRegion = GetRegion(x, y, z, x, y, z);
	if (pRegion)
	{
		return pRegion->GetChunkColumnTimeStamp(x, z);
	}
	return -1;
}



// Search allocated sections in ray order. A distant roof must not make a downward
// pick or a dynamic block query visit every air cell in between.
template<class Predicate>
static int FindVerticalBlock(BlockRegion* region, int x, int y, int z, int side, uint32_t limit, Predicate matches)
{
	if (!region || limit == 0) return -1;
	const auto sections = region->GetColumnSections(x >> 4, z >> 4);
	for (size_t i = 0; i < sections.size(); ++i)
	{
		const int section = sections[side == 4 ? i : sections.size() - 1 - i];
		auto* chunk = region->GetChunk(PackChunkIndex((x >> 4) & 31, section, (z >> 4) & 31), false);
		if (!chunk || !chunk->HasBlocks()) continue;
		for (int layer = 0; layer < 16; ++layer)
		{
			const int by = section * 16 + (side == 4 ? layer : 15 - layer);
			const int64_t distance = side == 4 ? int64_t(by) - y : int64_t(y) - by;
			if (distance <= 0) continue;
			if (distance > limit || distance > INT32_MAX) return -1;
			auto* block = chunk->GetBlockTemplate(CalcPackedBlockID(x, by, z));
			if (block && matches(block)) return static_cast<int>(distance);
		}
	}
	return -1;
}

int CBlockWorld::FindFirstBlock(uint16_t x, int32_t y, uint16_t z, uint16_t nSide /*= 4*/, uint32_t max_dist /*= 32*/, uint32_t filter /*= 0xffffffff*/, int nCategoryID)
{
	int bx = x;
	int by = y;
	int bz = z;

	if ((nSide == 4 || nSide == 5) && filter != 0)
		return FindVerticalBlock(GetRegion(x >> 9, z >> 9), x, y, z, nSide, max_dist, [&](BlockTemplate* p) {
			return p->IsMatchAttribute(filter) && (nCategoryID < 0 || p->GetCategoryID() == nCategoryID);
		});
	for (uint32_t nDist = 1; nDist <= max_dist; ++nDist)
	{
		BlockCommon::GetBlockPosBySide(bx, by, bz, nSide);
		if (BlockConfig::IsBlockY(by))
		{
			BlockTemplate* pTemplate = GetBlockTemplate(bx, by, bz);
			if (pTemplate)
			{
				if (pTemplate->IsMatchAttribute(filter) && (nCategoryID < 0 || pTemplate->GetCategoryID() == nCategoryID))
				{
					return nDist;
				}
			}
			else if (filter == 0)
			{
				return nDist;
			}
		}
	}
	return -1;
}


int CBlockWorld::GetFirstBlock(uint16_t x, int32_t y, uint16_t z, int nBlockId, uint16_t nSide /*= 4*/, uint32_t max_dist /*= 32*/)
{
	int bx = x;
	int by = y;
	int bz = z;

	if (nSide == 4 || nSide == 5)
		return FindVerticalBlock(GetRegion(x >> 9, z >> 9), x, y, z, nSide, max_dist, [&](BlockTemplate* p) { return p->GetID() == nBlockId; });
	for (uint32_t nDist = 1; nDist <= max_dist; ++nDist)
	{
		BlockCommon::GetBlockPosBySide(bx, by, bz, nSide);
		if (BlockConfig::IsBlockY(by))
		{
			BlockTemplate* pTemplate = GetBlockTemplate(bx, by, bz);
			if (pTemplate && pTemplate->GetID() == nBlockId)
			{
				return nDist;
			}
		}
	}
	return -1;
}


BlockIndex CBlockWorld::GetBlockIndex(uint16_t x, int32_t y, uint16_t z, bool bCreateIfNotExist)
{
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);
	if (pRegion)
	{
		BlockChunk* pChunk = pRegion->GetChunk(CalcPackedChunkID(lx, ly, lz), bCreateIfNotExist);
		if (pChunk)
		{
			return BlockIndex(pChunk, CalcPackedBlockID(lx, ly, lz));
		}
	}
	return BlockIndex((BlockChunk*)NULL, 0);
}

BlockChunk* CBlockWorld::GetChunk(uint16_t x, int32_t y, uint16_t z, bool bCreateIfNotExist)
{
	uint16_t lx, lz;
	int16_t ly;
	BlockRegion* pRegion = GetRegion(x, y, z, lx, ly, lz);
	if (pRegion)
	{
		return pRegion->GetChunk(CalcPackedChunkID(lx, ly, lz), bCreateIfNotExist);
	}
	return NULL;
}

LightData* CBlockWorld::GetLightData(uint16_t x, int32_t y, uint16_t z, bool bCreateIfNotExist)
{
	BlockIndex index = GetBlockIndex(x, y, z, bCreateIfNotExist);
	if (index.m_pChunk != NULL)
		return index.m_pChunk->GetLightData(index.m_nChunkBlockIndex);
	else
		return NULL;
}

int CBlockWorld::GetDirtyColumnCount()
{
	return GetLightGrid().GetDirtyColumnCount();
}

int ParaEngine::CBlockWorld::GetDirtyBlockCount()
{
	return GetLightGrid().GetDirtyBlockCount();
}

void CBlockWorld::GenerateLightBrightnessTable(bool bUseLinearBrightness)
{
	float fLight = 0.0f;

	for (int nIntensity = 0; nIntensity <= 15; ++nIntensity)
	{
		float fLightDist = 1.0f - nIntensity / 15.0f;
		if (bUseLinearBrightness)
			m_lightBrightnessTableFloat[nIntensity] = nIntensity / 15.0f;
		else
			m_lightBrightnessTableFloat[nIntensity] = (1.0f - fLightDist) / (fLightDist * 3.0f + 1.0f) * (1.0f - fLight) + fLight;
		m_lightBrightnessTableInt[nIntensity] = min((int)(m_lightBrightnessTableFloat[nIntensity] * 255), 255);
		m_lightBrightnessLinearTableFloat[nIntensity] = nIntensity / 15.0f;
	}
	for (int nIntensity = 16; nIntensity < sizeof(m_lightBrightnessTableInt); ++nIntensity)
	{
		m_lightBrightnessTableFloat[nIntensity] = 1.f;
		m_lightBrightnessTableInt[nIntensity] = 255;
		m_lightBrightnessLinearTableFloat[nIntensity] = 1.f;
	}
	if (m_is_linear_torch_brightness != bUseLinearBrightness)
	{
		ClearBlockRenderCache();
		m_is_linear_torch_brightness = bUseLinearBrightness;
	}
}

bool CBlockWorld::UnloadUnusedRegion()
{
	if (m_regionCache.size() <= GetMaxCacheRegionCount()) return false;

	BlockRegion* farthest = nullptr;
	int farthestDist = 0;
	// Keep the neighboring columns needed to mesh the edge of the visible range.
	const int keepDistance = BlockConfig::g_regionBlockDimX / 2 + (m_activeChunkDim / 2 + 1) * BlockConfig::g_chunkBlockDim;
	for (const auto& entry : m_regionCache)
	{
		auto* region = entry.second;
		if (!region->CanUnload() || (!IsRemote() && region->IsModified())) continue;
		Uint16x3 center;
		region->GetCenterBlockWs(&center);
		const int dist = (std::max)(abs(int(m_curCenterBlockId.x) - center.x), abs(int(m_curCenterBlockId.z) - center.z));
		if (dist >= keepDistance && dist > farthestDist)
		{
			farthestDist = dist;
			farthest = region;
		}
	}
	if (!farthest) return false;
	const auto previousCount = m_regionCache.size();
	UnloadRegion(farthest);
	return m_regionCache.size() < previousCount;
}

void CBlockWorld::UpdateRegionCache()
{
	if (IsServerWorld()) return;
	const int delta = (std::max)(abs(m_curChunkIdW.x - m_lastChunkIdW_RegionCache.x), abs(m_curChunkIdW.z - m_lastChunkIdW_RegionCache.z));
	if (delta >= 2)
	{
		m_lastChunkIdW_RegionCache = m_curChunkIdW;
		while (UnloadUnusedRegion()) {}
	}
}

void CBlockWorld::OnViewCenterMove(float viewCenterX, float viewCenterY, float viewCenterZ)
{
	if (!m_isInWorld)
		return;

	BlockCommon::ConvertToBlockIndex(viewCenterX, viewCenterY, viewCenterZ, m_curCenterBlockId.x, m_curCenterBlockId.y, m_curCenterBlockId.z, m_coordinates);

	m_curRegionIdX = m_curCenterBlockId.x >> 9;
	m_curRegionIdZ = m_curCenterBlockId.z >> 9;

	m_lastChunkIdW = m_curChunkIdW;

	m_curChunkIdW.x = m_curCenterBlockId.x >> 4;
	m_curChunkIdW.y = m_curCenterBlockId.y >> 4;
	m_curChunkIdW.z = m_curCenterBlockId.z >> 4;


	if (m_curChunkIdW.x != m_lastChunkIdW.x || m_curChunkIdW.y != m_lastChunkIdW.y || m_curChunkIdW.z != m_lastChunkIdW.z)
	{
		UpdateRegionCache();
		UpdateActiveChunk();
		GetLightGrid().OnWorldMove(m_curChunkIdW.x, m_curChunkIdW.z);
	}

	int nDeltaBlocksMoved = Math::Max(abs((int)m_curCenterBlockId.x - (int)m_lastViewCheckIdW.x), abs((int)m_curCenterBlockId.z - (int)m_lastViewCheckIdW.z));
	// at least walk cross one chunk to update region cache. 
	if (nDeltaBlocksMoved >= 16)
	{
		m_lastViewCheckIdW = m_curCenterBlockId;
		// ClearOutOfRangeActiveChunkData();
	}

	m_isVisibleChunkDirty = true;
}

void CBlockWorld::UpdateVisibleChunks(bool bIsShadowPass)
{

}

void CBlockWorld::SetSunIntensity(float intensity)
{
	if (intensity < 0) intensity = 0;
	if (intensity > 1) intensity = 1;

	// All live chunk formats keep sunlight separate. TECH_BLOCK applies the
	// current intensity at draw time, without rebuilding meshes at dusk.
	m_sunIntensity = intensity;
}


void CBlockWorld::SelectBlock(uint16_t x, int32_t y, uint16_t z, int nGroupID)
{
	if (!IsBuildableY(y)) return;
	if (nGroupID >= 0 && nGroupID < BLOCK_GROUP_ID_MAX)
	{
		int64_t	nIndex = GetBlockSparseIndex(x, y, z);

		auto& blocks = m_selectedBlockMap[nGroupID].GetBlocks();
		if (blocks.find(nIndex) == blocks.end())
		{
			blocks[nIndex] = 0;
			UpdateSelectedBlockNearbyValues(x, y, z, nGroupID);
		}
	}
}

void CBlockWorld::DeselectBlock(uint16_t x, int32_t y, uint16_t z, int nGroupID)
{
	if (!IsBuildableY(y)) return;
	if (nGroupID >= 0 && nGroupID < BLOCK_GROUP_ID_MAX)
	{
		int64_t	nIndex = GetBlockSparseIndex(x, y, z);

		auto itCur = m_selectedBlockMap[nGroupID].GetBlocks().find(nIndex);
		if (itCur != m_selectedBlockMap[nGroupID].GetBlocks().end())
		{
			m_selectedBlockMap[nGroupID].GetBlocks().erase(itCur);
			UpdateSelectedBlockNearbyValues(x, y, z, nGroupID);
		}
	}
}

void CBlockWorld::UpdateSelectedBlockNearbyValues(uint16_t x, int32_t y, uint16_t z, int nGroupID)
{
	UpdateSelectedBlockValue(x, y, z, nGroupID);
	UpdateSelectedBlockValue(x, y + 1, z, nGroupID);
	UpdateSelectedBlockValue(x, y, z - 1, nGroupID);
	UpdateSelectedBlockValue(x, y - 1, z, nGroupID);
	UpdateSelectedBlockValue(x - 1, y, z, nGroupID);
	UpdateSelectedBlockValue(x + 1, y, z, nGroupID);
	UpdateSelectedBlockValue(x, y, z + 1, nGroupID);
}

void CBlockWorld::UpdateSelectedBlockValue(uint16_t x, int32_t y, uint16_t z, int nGroupID)
{
	if (nGroupID >= 0 && nGroupID < BLOCK_GROUP_ID_MAX)
	{
		int64_t	nIndex = GetBlockSparseIndex(x, y, z);

		auto& blocks = m_selectedBlockMap[nGroupID].GetBlocks();
		if (blocks.find(nIndex) != blocks.end())
		{
			uint16_t v = 0;
			if (blocks.find(GetBlockSparseIndex(x, y + 1, z)) == blocks.end()) {
				v = v | 0x1;
			}
			if (blocks.find(GetBlockSparseIndex(x, y, z - 1)) == blocks.end()) {
				v = v | (0x1 << 1);
			}
			if (blocks.find(GetBlockSparseIndex(x, y - 1, z)) == blocks.end()) {
				v = v | (0x1 << 2);
			}
			if (blocks.find(GetBlockSparseIndex(x - 1, y, z)) == blocks.end()) {
				v = v | (0x1 << 3);
			}
			if (blocks.find(GetBlockSparseIndex(x + 1, y, z)) == blocks.end()) {
				v = v | (0x1 << 4);
			}
			if (blocks.find(GetBlockSparseIndex(x, y, z + 1)) == blocks.end()) {
				v = v | (0x1 << 5);
			}
			blocks[nIndex] = v;
		}
	}
}

void CBlockWorld::DeselectAllBlock(int nGroupID)
{
	if (nGroupID < 0)
	{
		nGroupID = min(-nGroupID, BLOCK_GROUP_ID_MAX - 1);
		for (int i = 0; i <= nGroupID; i++)
		{
			m_selectedBlockMap[i].GetBlocks().clear();
		}
	}
	else if (nGroupID < BLOCK_GROUP_ID_MAX)
	{
		m_selectedBlockMap[nGroupID].GetBlocks().clear();
	}
}

ParaEngine::BlockRenderMethod ParaEngine::CBlockWorld::GetBlockRenderMethod()
{
	return m_dwBlockRenderMethod;
}

// Generation also runs from the deferred NPL chunk queue. Only suppress
// edits on its calling thread, never on an unrelated world writer.
static thread_local const CBlockWorld* generatingTerrain = nullptr;

bool CBlockWorld::IsGeneratingTerrain() const
{
	return generatingTerrain == this;
}

void CBlockWorld::SetGeneratingTerrain(bool value)
{
	if (value || IsGeneratingTerrain()) generatingTerrain = value ? this : nullptr;
}

void CBlockWorld::OnGenerateTerrain(int nRegionX, int nRegionY, int nChunkX, int nChunkZ)
{
	ScriptCallback* pCallback = GetScriptCallback(Type_GeneratorScript);
	if (pCallback) {
		char sMsg[512];
		snprintf(sMsg, 512, "msg={region_x=%d, region_y=%d,chunk_x=%d, chunk_z=%d};", nRegionX, nRegionY, nChunkX, nChunkZ);
		std::string script = sMsg;
		script += pCallback->GetCode();
		pCallback->ActivateLocalNow(script);
	}
}


int ParaEngine::CBlockWorld::OnBeforeLoadBlockRegion(int x, int y)
{
	ScriptCallback* pCallback = GetScriptCallback(Type_BeforeLoadBlockRegion);
	if (pCallback) {
		char sMsg[100];
		snprintf(sMsg, 100, "msg={x=%d,y=%d};", x, y);
		std::string script = sMsg;
		script += pCallback->GetCode();
		return pCallback->ActivateLocalNow(script);
	}
	return S_OK;
}


int CBlockWorld::OnLoadBlockRegion(int x, int y)
{
	// A previously failed pair is safe again only after a successful load.
	if (unsigned(x) < 64 && unsigned(y) < 64) m_unloadedFailedRegions.reset(x + y * 64);
	ScriptCallback* pCallback = GetScriptCallback(Type_LoadBlockRegion);
	if (pCallback) {
		char sMsg[100];
		snprintf(sMsg, 100, "msg={x=%d,y=%d};", x, y);
		std::string script = sMsg;
		script += pCallback->GetCode();
		pCallback->ActivateLocalNow(script);
	}
	return S_OK;
}

int CBlockWorld::OnUnLoadBlockRegion(int x, int y)
{
	ScriptCallback* pCallback = GetScriptCallback(Type_UnLoadBlockRegion);
	if (pCallback) {
		char sMsg[100];
		snprintf(sMsg, 100, "msg={x=%d,y=%d};", x, y);
		std::string script = sMsg;
		script += pCallback->GetCode();
		pCallback->ActivateAsync(script);
	}
	return S_OK;
}

int ParaEngine::CBlockWorld::OnSaveBlockRegion(int x, int y)
{
	ScriptCallback* pCallback = GetScriptCallback(Type_SaveRegionCallbackScript);
	if (pCallback) {
		char sMsg[100];
		snprintf(sMsg, 100, "msg={x=%d,y=%d,type=\"raw\"};", x, y);
		std::string script = sMsg;
		script += pCallback->GetCode();
		pCallback->ActivateLocalNow(script);
	}
	return S_OK;
}


void ParaEngine::CBlockWorld::AddRenderTask(BlockRenderTask* pRenderTask)
{

}

CWorldInfo& ParaEngine::CBlockWorld::GetWorldInfo()
{
	return m_worldInfo;
}

bool ParaEngine::CBlockWorld::IsSaveLightMap() const
{
	return m_bSaveLightMap;
}

void ParaEngine::CBlockWorld::SaveLightMap(bool val)
{
	m_bSaveLightMap = val;
}


ParaEngine::mutex& ParaEngine::CBlockWorld::GetBlockWorldMutex()
{
	return m_blockworld_mutex;
}

void ParaEngine::CBlockWorld::LockWorld()
{
	m_blockworld_mutex.lock();
}

void ParaEngine::CBlockWorld::UnlockWorld()
{
	m_blockworld_mutex.unlock();
}

void ParaEngine::CBlockWorld::ClearBlockRenderCache()
{

}

bool ParaEngine::CBlockWorld::DoChunksNearChunkExist(uint16_t x, int32_t y, uint16_t z, uint16_t radius)
{
	return CheckChunkColumnsExist(x - radius, y - radius, z - radius, x + radius, y + radius, z + radius);
}

bool ParaEngine::CBlockWorld::CheckChunkColumnsExist(int minX, int minY, int minZ, int maxX, int maxY, int maxZ)
{
	if (maxY >= BlockConfig::MinBlockY && minY <= BlockConfig::MaxBlockY)
	{
		minX >>= 4;
		minZ >>= 4;
		maxX >>= 4;
		maxZ >>= 4;

		for (int cx = minX; cx <= maxX; ++cx)
		{
			for (int cz = minZ; cz <= maxZ; ++cz)
			{
				if (!ChunkColumnExists(cx, cz))
				{
					return false;
				}
			}
		}

		return true;
	}
	else
	{
		return false;
	}
}

bool ParaEngine::CBlockWorld::ChunkColumnExists(uint16_t chunkX, uint16_t chunkZ)
{
	ChunkLocation chunkPos(chunkX, chunkZ);
	int16_t y = 0;
	uint16_t x = chunkPos.GetCenterWorldX();
	uint16_t z = chunkPos.GetCenterWorldZ();

	BlockRegion* pRegion = GetRegion(x, y, z, x, y, z);
	if (pRegion && !pRegion->IsLocked())
	{
		return pRegion->GetChunkColumnTimeStamp(x, z) > 0;
	}
	return false;
}


bool ParaEngine::CBlockWorld::IsChunkLocked(uint32 worldX, uint32 worldZ)
{
	int16_t regionX = (int16_t)(worldX >> 9);
	int16_t regionZ = (int16_t)(worldZ >> 9);

	BlockRegion* pRegion = GetRegion(regionX, regionZ);
	if (pRegion && !pRegion->IsLocked())
	{
		return false;
	}
	return true;
}

bool ParaEngine::CBlockWorld::IsRemote()
{
	return m_bIsRemote;
}

void ParaEngine::CBlockWorld::SetIsRemote(bool bValue)
{
	m_bIsRemote = bValue;
}


void ParaEngine::CBlockWorld::SetIsServerWorld(bool bValue)
{
	m_bIsServerWorld = bValue;
}

bool ParaEngine::CBlockWorld::IsServerWorld()
{
	return m_bIsServerWorld;
}

void ParaEngine::CBlockWorld::SetLightCalculationStep(uint32 nTicks)
{
	GetLightGrid().SetLightCalculationStep(nTicks);
}

uint32 ParaEngine::CBlockWorld::GetLightCalculationStep()
{
	return GetLightGrid().GetLightCalculationStep();
}

void ParaEngine::CBlockWorld::SetRenderBlocks(bool bValue)
{
	if (m_bRenderBlocks != bValue)
	{
		m_bRenderBlocks = bValue;
		SetVisibleChunkDirty(true);
	}
}

bool ParaEngine::CBlockWorld::IsRenderBlocks()
{
	return m_bRenderBlocks;
}

bool ParaEngine::CBlockWorld::IsUseAsyncLoadWorld() const
{
#ifdef EMSCRIPTEN_SINGLE_THREAD
	return false;
#else
	return m_bUseAsyncLoadWorld;
#endif
}

void ParaEngine::CBlockWorld::SetUseAsyncLoadWorld(bool val)
{
	m_bUseAsyncLoadWorld = val;
}

void ParaEngine::CBlockWorld::OnFrameMove()
{
	if (m_trimRegionCache && m_pendingRegionLoads.empty() && GetNumOfLockedBlockRegion() == 0)
		m_trimRegionCache = UnloadUnusedRegion();
	if (!m_pendingRegionLoads.empty() && GetNumOfLockedBlockRegion() < 2)
	{
		const int index = m_pendingRegionLoads.back().second;
		m_pendingRegionLoads.pop_back();
		CreateGetRegion(index & 63, index >> 6);
	}
	for (auto& iter : m_regionCache)
	{
		iter.second->OnFrameMove();
	}
}

std::bitset<64 * 64> ParaEngine::CBlockWorld::FailedRegionFiles(bool includePublication) const
{
	auto failed = m_unloadedFailedRegions;
	if (includePublication) failed |= m_failedPublication;
	for (const auto& entry : m_regionCache)
	{
		auto* region = entry.second;
		if (region->NeedsFileProtection()) failed.set(entry.first);
	}
	return failed;
}

int ParaEngine::CBlockWorld::GetNumOfLockedBlockRegion()
{
	int nCount = 0;
	for (auto& iter : m_regionCache)
	{
		if (iter.second->IsLocked() && !iter.second->HasLoadFailed())
			nCount++;
	}
	return nCount;
}


int ParaEngine::CBlockWorld::GetNumOfBlockRegion()
{
	return (int)m_regionCache.size();
}

int ParaEngine::CBlockWorld::GetTotalNumOfLoadedChunksInLockedBlockRegion()
{
	int nCount = 0;
	for (auto& iter : m_regionCache)
	{
		if (iter.second->IsLocked() && !iter.second->HasLoadFailed())
			nCount += iter.second->GetChunksLoaded();
	}
	return nCount;
}

bool ParaEngine::CBlockWorld::IsVisibleChunkDirty() const
{
	return m_isVisibleChunkDirty;
}

void ParaEngine::CBlockWorld::SetVisibleChunkDirty(bool val)
{
	m_isVisibleChunkDirty = val;
}

BlockReadWriteLock& ParaEngine::CBlockWorld::GetReadWriteLock()
{
	return m_readWriteLock;
}


bool ParaEngine::CBlockWorld::IsGroupByChunkBeforeTexture() const
{
	return m_group_by_chunk_before_texture;
}

void ParaEngine::CBlockWorld::SetGroupByChunkBeforeTexture(bool val)
{
	m_group_by_chunk_before_texture = val;
}

const ParaEngine::Int32x3& ParaEngine::CBlockWorld::GetMinWorldPos() const
{
	return m_minWorldPos;
}

void ParaEngine::CBlockWorld::SetMinWorldPos(const ParaEngine::Int32x3& val)
{
	m_minWorldPos = val;
	m_minRegionX = (std::max)((int32)0, m_minWorldPos.x >> 9);
	m_minRegionZ = (std::max)((int32)0, m_minWorldPos.z >> 9);
}

const ParaEngine::Int32x3& ParaEngine::CBlockWorld::GetMaxWorldPos() const
{
	return m_maxWorldPos;
}

void ParaEngine::CBlockWorld::SetMaxWorldPos(const ParaEngine::Int32x3& val)
{
	m_maxWorldPos = val;
	m_maxRegionX = (std::min)((int32)63, m_maxWorldPos.x >> 9);
	m_maxRegionZ = (std::min)((int32)63, m_maxWorldPos.z >> 9);
}

uint16_t ParaEngine::CBlockWorld::GetMaxCacheRegionCount() const
{
	const int width = m_nRenderDistance / 512 + 2;
	return (std::max)(int(m_maxCacheRegionCount), width * width);
}

void ParaEngine::CBlockWorld::SetMaxCacheRegionCount(uint16_t val)
{
	if (val >= 4)
	{
		m_maxCacheRegionCount = val;
	}
}


RenderableChunk* ParaEngine::CBlockWorld::GetRenderableChunk(const Int16x3& chunkPos)
{
	auto it = m_renderChunksByPosition.find(GetBlockSparseIndex(chunkPos.x, chunkPos.y, chunkPos.z));
	return it != m_renderChunksByPosition.end() && !it->second->IsDirty() ? it->second : nullptr;
}


void ParaEngine::CBlockWorld::ClearOutOfRangeActiveChunkData()
{
	UpdateActiveChunk();
}

IAttributeFields* ParaEngine::CBlockWorld::GetChildAttributeObject(const char* sName)
{
	for (auto& iter : m_regionCache)
	{
		if (iter.second->GetIdentifier() == sName)
			return iter.second;
	}
	return NULL;
}

IAttributeFields* ParaEngine::CBlockWorld::GetChildAttributeObject(int nRowIndex, int nColumnIndex /*= 0*/)
{
	if (nRowIndex < (int)m_regionCache.size())
	{
		auto iter = m_regionCache.begin();
		std::advance(iter, nRowIndex);
		return iter->second;
	}
	return NULL;
}

int ParaEngine::CBlockWorld::GetChildAttributeObjectCount(int nColumnIndex /*= 0*/)
{
	return (int)m_regionCache.size();
}

const std::string& ParaEngine::CBlockWorld::GetIdentifier()
{
	return m_sName;
}

void ParaEngine::CBlockWorld::SetIdentifier(const std::string& sID)
{
	m_sName = sID;
}

bool ParaEngine::CBlockWorld::IsAutoPhysics()
{
	return m_bAutoPhysics;
}

void ParaEngine::CBlockWorld::SetAutoPhysics(bool bValue)
{
	m_bAutoPhysics = bValue;
}


bool ParaEngine::CBlockWorld::IsAsyncLightCalculation()
{
	return m_pLightGrid->IsAsyncLightCalculation();
}

void ParaEngine::CBlockWorld::SetAsyncLightCalculation(bool val)
{
	m_pLightGrid->SetAsyncLightCalculation(val);
}

int ParaEngine::CBlockWorld::InstallFields(CAttributeClass* pClass, bool bOverride)
{
	// install parent fields if there are any. Please replace __super with your parent class name.
	IAttributeFields::InstallFields(pClass, bOverride);

	PE_ASSERT(pClass != NULL);

	pClass->AddField("BlockRenderMethod", FieldType_Int, (void*)SetBlockRenderMethod_s, (void*)GetBlockRenderMethod_s, NULL, NULL, bOverride);

	pClass->AddField("ResumeLightUpdate", FieldType_void, (void*)ResumeLightUpdate_s, NULL, NULL, "", bOverride);
	pClass->AddField("SuspendLightUpdate", FieldType_void, (void*)SuspendLightUpdate_s, NULL, NULL, "", bOverride);

	pClass->AddField("ResetAllLight", FieldType_void, (void*)ResetAllLight_s, NULL, NULL, "", bOverride);
	pClass->AddField("ClearBlockRenderCache", FieldType_void, (void*)ClearBlockRenderCache_s, NULL, NULL, "", bOverride);

	pClass->AddField("LockWorld", FieldType_void, (void*)LockWorld_s, NULL, NULL, "", bOverride);
	pClass->AddField("UnlockWorld", FieldType_void, (void*)UnlockWorld_s, NULL, NULL, "", bOverride);

	pClass->AddField("IsLightUpdateSuspended", FieldType_Bool, NULL, (void*)IsLightUpdateSuspended_s, NULL, NULL, bOverride);
	pClass->AddField("IsGeneratingTerrain", FieldType_Bool, (void*)SetGeneratingTerrain_s, (void*)IsGeneratingTerrain_s, NULL, NULL, bOverride);

	pClass->AddField("SetChunkColumnTimeStamp", FieldType_Float_Float_Float, (void*)SetChunkColumnTimeStamp_s, NULL, NULL, NULL, bOverride);

	pClass->AddField("LegacyHeightSession", FieldType_Bool, (void*)SetLegacyHeightSession_s, (void*)GetLegacyHeightSession_s, NULL, NULL, bOverride);
	pClass->AddField("RequiresExtendedHeight", FieldType_Bool, NULL, (void*)RequiresExtendedHeight_s, NULL, NULL, bOverride);
	pClass->AddField("BlockCoordinateVersion", FieldType_Int, NULL, (void*)GetCoordinateVersion_s, NULL, NULL, bOverride);
	pClass->AddField("BlockRegionWidth", FieldType_Float, NULL, (void*)GetRegionWidth_s, NULL, NULL, bOverride);
	pClass->AddField("MinBlockY", FieldType_Int, NULL, (void*)GetMinBlockY_s, NULL, NULL, bOverride);
	pClass->AddField("MaxBlockY", FieldType_Int, NULL, (void*)GetMaxBlockY_s, NULL, NULL, bOverride);
	pClass->AddField("RenderDist", FieldType_Int, (void*)SetRenderDist_s, (void*)GetRenderDist_s, NULL, NULL, bOverride);

	pClass->AddField("DirtyColumnCount", FieldType_Int, NULL, (void*)GetDirtyColumnCount_s, NULL, NULL, bOverride);
	pClass->AddField("DirtyBlockCount", FieldType_Int, NULL, (void*)GetDirtyBlockCount_s, NULL, NULL, bOverride);
	pClass->AddField("IsReadOnly", FieldType_Bool, (void*)SetReadOnly_s, (void*)IsReadOnly_s, NULL, NULL, bOverride);
	pClass->AddField("IsRemote", FieldType_Bool, (void*)SetIsRemote_s, (void*)IsRemote_s, NULL, NULL, bOverride);
	pClass->AddField("IsServerWorld", FieldType_Bool, (void*)SetIsServerWorld_s, (void*)IsServerWorld_s, NULL, NULL, bOverride);
	pClass->AddField("SupportWireFaces", FieldType_Bool, NULL, (void*)SupportWireFaces_s, NULL, NULL, bOverride);
	pClass->AddField("SaveLightMap", FieldType_Bool, (void*)SetSaveLightMap_s, (void*)IsSaveLightMap_s, NULL, NULL, bOverride);
	pClass->AddField("UseAsyncLoadWorld", FieldType_Bool, (void*)SetUseAsyncLoadWorld_s, (void*)IsUseAsyncLoadWorld_s, NULL, NULL, bOverride);
	pClass->AddField("UseLinearTorchBrightness", FieldType_Bool, (void*)UseLinearTorchBrightness_s, (void*)0, NULL, NULL, bOverride);
	pClass->AddField("GeneratorScript", FieldType_String, (void*)SetGeneratorScript_s, (void*)GetGeneratorScript_s, NULL, NULL, bOverride);

	pClass->AddField("OnBeforeLoadBlockRegion", FieldType_String, (void*)SetBeforeLoadBlockRegion_s, (void*)GetBeforeLoadBlockRegion_s, CAttributeField::GetSimpleSchemaOfScript(), "", bOverride);
	pClass->AddField("OnLoadBlockRegion", FieldType_String, (void*)SetLoadBlockRegion_s, (void*)GetLoadBlockRegion_s, CAttributeField::GetSimpleSchemaOfScript(), "", bOverride);
	pClass->AddField("OnUnLoadBlockRegion", FieldType_String, (void*)SetUnLoadBlockRegion_s, (void*)GetUnLoadBlockRegion_s, CAttributeField::GetSimpleSchemaOfScript(), "", bOverride);
	pClass->AddField("OnSaveRegionCallbackScript", FieldType_String, (void*)SetSaveRegionCallbackScript_s, (void*)GetSaveRegionCallbackScript_s, NULL, NULL, bOverride);

	pClass->AddField("LightCalculationStep", FieldType_Int, (void*)SetLightCalculationStep_s, (void*)GetLightCalculationStep_s, NULL, NULL, bOverride);
	pClass->AddField("IsAsyncLightCalculation", FieldType_Bool, (void*)SetAsyncLightCalculation_s, (void*)IsAsyncLightCalculation_s, NULL, NULL, bOverride);

	pClass->AddField("RenderBlocks", FieldType_Bool, (void*)SetRenderBlocks_s, (void*)IsRenderBlocks_s, NULL, NULL, bOverride);
	pClass->AddField("NumOfFailedBlockRegion", FieldType_Int, (void*)NULL, (void*)GetNumOfFailedBlockRegion_s, NULL, NULL, bOverride);
	pClass->AddField("NumOfLockedBlockRegion", FieldType_Int, (void*)NULL, (void*)GetNumOfLockedBlockRegion_s, NULL, NULL, bOverride);
	pClass->AddField("NumOfBlockRegion", FieldType_Int, (void*)NULL, (void*)GetNumOfBlockRegion_s, NULL, NULL, bOverride);
	pClass->AddField("MaxCacheRegionCount", FieldType_Int, (void*)SetMaxCacheRegionCount_s, (void*)GetMaxCacheRegionCount_s, NULL, NULL, bOverride);
	pClass->AddField("TotalNumOfLoadedChunksInLockedBlockRegion", FieldType_Int, (void*)NULL, (void*)GetTotalNumOfLoadedChunksInLockedBlockRegion_s, NULL, NULL, bOverride);
	pClass->AddField("SunIntensity", FieldType_Float, (void*)SetSunIntensity_s, (void*)GetSunIntensity_s, NULL, NULL, bOverride);

	pClass->AddField("MinWorldPos", FieldType_Vector3, (void*)SetMinWorldPos_s, (void*)GetMinWorldPos_s, NULL, NULL, bOverride);
	pClass->AddField("MaxWorldPos", FieldType_Vector3, (void*)SetMaxWorldPos_s, (void*)GetMaxWorldPos_s, NULL, NULL, bOverride);
	pClass->AddField("TotalChunksInMemory", FieldType_Int, (void*)0, (void*)GetTotalChunksInMemory_s, NULL, NULL, bOverride);
	pClass->AddField("TotalRenderableChunksInMemory", FieldType_Int, (void*)0, (void*)GetTotalRenderableChunksInMemory_s, NULL, NULL, bOverride);
	pClass->AddField("IsAutoPhysics", FieldType_Bool, (void*)SetAutoPhysics_s, (void*)IsAutoPhysics_s, NULL, NULL, bOverride);

	return S_OK;
}


