//-----------------------------------------------------------------------------
// Class:	CNPLScriptingState and ParaScripting
// Authors:	Li, Xizhi
// Emails:	LiXizhi@yeah.net
// Date:	2005.4
// Revised 2: Andy Wang 2007.8
//		Note: move in class LoadHAPI_NPL, LoadHAPI_ResourceManager and LoadHAPI_SceneManager from ParaScripting.cpp
// Desc: partially cross platformed
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "ParaScriptingNPL.h"
#include "ParaScriptingCommon.h"
#include "ParaScriptingTerrain.h"
#include "IO/WorldSaveTransaction.h"
#include "BlockEngine/AsyncWorldSave.h"
#include <chrono>
#include "IO/AsyncWorldBackup.h"
#ifdef PE_HAS_ASYNC_WORLD_SAVE
#include "BlockEngine/BlockWorldClient.h"
#include "BlockEngine/BlockRegion.h"
#include "IO/FileUtils.h"
#ifdef _WIN32
#include "3dengine/WorldSavePreview.h"
#endif
#endif
#include "BlockEngine/DistantImpostorRenderer.h"
#include "ParaScriptingScene.h"
#include "ParaWorldAsset.h"
#include "TextureEntity.h"

using namespace ParaEngine;

/** 
for luabind, The main drawback of this approach is that the compilation time will increase for the file 
that does the registration, it is therefore recommended that you register everything in the same cpp-file.
*/
extern "C"
{
	#include "lua.h"
	#include "lualib.h"
	#include "lauxlib.h"
}

#include <luabind/luabind.hpp>
#include <luabind/out_value_policy.hpp>
#include <luabind/return_reference_to_policy.hpp>
#include <luabind/copy_policy.hpp>
#include <luabind/adopt_policy.hpp>
#include <luabind/function.hpp>

#include "NPLRuntime.h"
#include "ParaScriptingIPC.h"
#include "ParaScripting.h"

namespace ParaScripting
{

#ifdef PE_HAS_ASYNC_WORLD_SAVE
// Snapshot only plain names and IDs; never retain an NPL object on a worker.
static std::shared_ptr<const RegionXmlRules> CopyRegionRules(const luabind::object& source)
{
	using namespace luabind;
	object classes = source["regional"];
	if (type(classes) != LUA_TTABLE) return {}; // offline ZIP, no active world
	auto rules = std::make_shared<RegionXmlRules>();
	for (luabind::iterator it(classes), end; it != end; ++it)
		rules->regional.emplace(object_cast<std::string>(it.key()), object_cast<bool>(*it));
	object defaults = source["defaultIds"];
	if (type(defaults) == LUA_TTABLE)
		for (luabind::iterator it(defaults), end; it != end; ++it)
			rules->defaultIds.emplace(object_cast<std::string>(it.key()), object_cast<uint16_t>(*it));
	object offline = source["offline"];
	rules->offline = type(offline) == LUA_TBOOLEAN && object_cast<bool>(offline);
	if (rules->offline)
	{
		object key = source["privateKey"];
		if (type(key) == LUA_TSTRING) rules->privateKey = object_cast<std::string>(key);
		return rules;
	}
	if (auto* world = BlockWorldClient::GetInstance()) world->CopyRegionLoadRules(*rules);
	auto copy = [&](const char* field, std::unordered_map<int, std::string>& dest)
	{
		object table = source[field];
		for (luabind::iterator it(table), end; it != end; ++it)
			dest.emplace(object_cast<int>(it.key()), object_cast<std::string>(*it));
	};
	copy("blocks", rules->blocks);
	copy("items", rules->items);
	rules->privateKey = object_cast<std::string>(source["privateKey"]);
	return rules;
}

static bool SaveBlockWorldChecked(const luabind::object& source)
{
	auto rules = CopyRegionRules(source);
	auto* world = BlockWorldClient::GetInstance();
	return rules && !rules->offline && world && world->SaveToFile(false, rules.get());
}

static bool PublishWorldSaveChecked(const luabind::object& source)
{
	auto rules = CopyRegionRules(source);
	return rules && !rules->offline && AsyncWorldSave::PublishChecked(true, rules);
}

static bool StartWorldBackupChecked(const std::string& folder, const std::string& name,
	const std::string& file, bool isPrivate, const luabind::object& source)
{
	auto rules = CopyRegionRules(source);
	return rules && !rules->offline && AsyncWorldBackup::StartChecked(folder, name, file, isPrivate, rules);
}

static bool ValidateRegionPair(const std::string& xml, const std::string& raw, int x, int z, const luabind::object& source)
{
	if (x < 0 || x >= 64 || z < 0 || z >= 64) return false;
	const auto rules = CopyRegionRules(source);
	std::string entities, terrain;
	return BlockRegion::ReadRegionPair(xml, xml.empty() ? 0 : CFileUtils::GetFileSize(xml.c_str()),
		raw, raw.empty() ? 0 : CFileUtils::GetFileSize(raw.c_str()), x + 64 * z, rules.get(), entities, terrain);
}

static bool ValidateRegionFiles(const std::string& xml, const std::string& raw, int x, int z, const luabind::object& source)
{
	if (!raw.empty()) return ValidateRegionPair(xml, raw, x, z, source);
	if (x < 0 || x >= 64 || z < 0 || z >= 64) return false;
	const auto rules = CopyRegionRules(source);
	std::string bytes;
	return BlockRegion::ReadRegionXml(xml, CFileUtils::GetFileSize(xml.c_str()), bytes, x + 64 * z, rules.get());
}

static double WorldSaveClock()
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
#if defined(_WIN32)
// An older NPL runtime still supports voluntary checkpoints. Resolve the
// optional entry point from the same runtime instead of requiring a new DLL.
using ResumeSlice = int (*)(lua_State*, int, int (*)(void*), void*, int*);
static ResumeSlice WorldSaveResumer()
{
	static const auto fn = reinterpret_cast<ResumeSlice>(
		::GetProcAddress(::GetModuleHandleW(L"lua.dll"), "lua_npl_resumeslice"));
	return fn;
}

using CheckSliceCall = int (*)(lua_State*);
static CheckSliceCall SaveCallGuard()
{
	static const auto fn = reinterpret_cast<CheckSliceCall>(
		::GetProcAddress(::GetModuleHandleW(L"lua.dll"), "lua_npl_canslicecall"));
	return fn;
}

static bool StartWorldPreview(const std::string& filename, int width, int height)
{
	// Only the owner of a published save can access the render device.
	return AsyncWorldSave::PublishedSize() >= 0 && WorldSavePreview::Start(filename, width, height);
}

static int CanSliceSaveCall(lua_State* L)
{
	lua_pushboolean(L, SaveCallGuard()(L));
	return 1;
}

static int WorldSaveExpired(void* deadline)
{
	return WorldSaveClock() >= *static_cast<double*>(deadline);
}

// Resume exactly one mod coroutine. Return (ok, first result, interrupted).
static int ResumeWorldSaveCallback(lua_State* L)
{
	auto* thread = lua_tothread(L, 1);
	double deadline = luaL_checknumber(L, 2);
	const int nargs = lua_gettop(L) - 2;
	lua_Debug frame;
	if (!thread || thread == L ||
		(lua_status(thread) == LUA_YIELD ? nargs != 0 :
			(lua_status(thread) != 0 || lua_getstack(thread, 0, &frame) ||
			 lua_gettop(thread) != 1 || !lua_isfunction(thread, 1))) ||
		!lua_checkstack(thread, nargs))
		return luaL_error(L, "invalid save callback coroutine");
	if (nargs) lua_xmove(L, thread, nargs);
	int interrupted = 0;
	const int status = WorldSaveResumer()(thread, nargs, WorldSaveExpired, &deadline, &interrupted);
	const bool ok = status == 0 || status == LUA_YIELD;
	lua_pushboolean(L, ok);
	// A suspended count hook owns its continuation frame. Never pop
	// values or inspect that frame as ordinary coroutine results.
	if (interrupted || !lua_gettop(thread))
		lua_pushnil(L);
	else
	{
		if (ok) lua_settop(thread, 1);
		lua_xmove(thread, L, 1);
	}
	lua_pushboolean(L, interrupted);
	return 3;
}
#endif
static bool StartWorldSavePreparation()
{
	return AsyncWorldSave::Start(BlockWorldClient::GetInstance());
}
static bool ArmWorldSavePreparation()
{
	return AsyncWorldSave::Arm(BlockWorldClient::GetInstance(), true);
}
#endif

// Update an explicitly created dynamic texture on the render thread. The
// string is binary RGB8, not a path or an encoded image. No file I/O.
static bool UpdateRGBTexture(const std::string& key, const std::string& bytes, int width, int height)
{
	if (key.empty() || width < 1 || height < 1 || width > 4096 || height > 4096 ||
		width > 4194304 / height || bytes.size() != static_cast<size_t>(width * height * 3))
		return false;
	auto manager = CGlobals::GetAssetManager();
	auto texture = manager ? manager->GetTexture(key) : nullptr;
	if (!texture || texture->GetSurfaceType() != TextureEntity::DynamicTexture)
		return false;
	return texture->LoadUint8Buffer(reinterpret_cast<const uint8*>(bytes.data()),
		width, height, width * 3, 3) != nullptr;
}

// Named render targets are resolved on every pass so a resized or replaced
// texture is never retained by NPL. Keep the temporary asset off the VM heap.
static void SetTextureByKey(ParaParamBlock& params, int slot, const char* key, int surfaceType)
{
	if (slot < 0 || slot >= 16 || !key || !*key || (surfaceType != 0 && surfaceType != 1))
		return;
	params.SetTextureObj(slot, ParaAsset::LoadTexture(key, key, surfaceType));
}

void CNPLScriptingState::LoadHAPI_SceneManager()
{
	using namespace luabind;
	lua_State* L = GetLuaState();

	LoadParaScene();

	LoadParaWorld();

	module(L)
		[
			namespace_("ParaTerrain")
			[
				// function declarations
				def("GetElevation", &ParaTerrain::GetElevation),
				def("GetTerrainElevFile", &ParaTerrain::GetTerrainElevFile),
				def("GetTerrainOnloadScript", &ParaTerrain::GetTerrainOnloadScript),
				def("GetRegionValue", &ParaTerrain::GetRegionValue),
				def("GetRegionValue", &ParaTerrain::GetRegionValue4),
				
				def("GetTextureCount", &ParaTerrain::GetTextureCount),
				def("GetTexture", &ParaTerrain::GetTexture),
				def("ReplaceTexture", &ParaTerrain::ReplaceTexture),
				def("ReplaceTexture", &ParaTerrain::ReplaceTexture_),
				def("GetTexturesInCell", &ParaTerrain::GetTexturesInCell),
				def("RemoveTextureInCell", &ParaTerrain::RemoveTextureInCell),
				
				def("SnapPointToVertexGrid", &ParaTerrain::SnapPointToVertexGrid,pure_out_value(_3) + pure_out_value(_4)),
				def("GetVertexSpacing", &ParaTerrain::GetVertexSpacing),

				def("Flatten", &ParaTerrain::Flatten),
				def("DigCircleFlat", &ParaTerrain::DigCircleFlat),
				def("GaussianHill", &ParaTerrain::GaussianHill),
				def("RadialScale", &ParaTerrain::RadialScale),
				def("Roughen_Smooth", &ParaTerrain::Roughen_Smooth),
				def("Spherical", &ParaTerrain::Spherical),
				def("AddHeightField", &ParaTerrain::AddHeightField),
				def("MergeHeightField", &ParaTerrain::MergeHeightField),
				def("Ramp", &ParaTerrain::Ramp),
				
				def("PaintTerrainData",&ParaTerrain::PaintTerrainData),
				def("GetTerrainData",&ParaTerrain::GetTerrainData),
				def("SetVisibleDataMask",&ParaTerrain::SetVisibleDataMask),

				def("IsHole", &ParaTerrain::IsHole),
				def("SetHole", &ParaTerrain::SetHole),
				def("UpdateHoles", &ParaTerrain::UpdateHoles),
				
				def("Paint", &ParaTerrain::Paint),
				def("Paint", &ParaTerrain::Paint_),

				def("UpdateTerrain", &ParaTerrain::UpdateTerrain),
				def("UpdateTerrain", &ParaTerrain::UpdateTerrain1),
				def("ReloadTerrain", &ParaTerrain::ReloadTerrain),
				def("IsModified", &ParaTerrain::IsModified),
				def("SetContentModified", &ParaTerrain::SetContentModified),
				def("SetContentModified", &ParaTerrain::SetContentModified4),
				def("SetAllLoadedModified", &ParaTerrain::SetAllLoadedModified),
				def("SaveTerrain", &ParaTerrain::SaveTerrain),

				def("EnableLighting", &ParaTerrain::EnableLighting),

				def("GetAttributeObject", &ParaTerrain::GetAttributeObject),
				def("GetAttributeObjectAt", &ParaTerrain::GetAttributeObjectAt),
				def("GetBlockAttributeObject", &ParaTerrain::GetBlockAttributeObject),
				def("PublishDistantImpostorRegion", &DistantImpostorRenderer::PublishPackedRegion),
								
				def("EnterBlockWorld",&ParaTerrain::EnterBlockWorld),
				def("LeaveBlockWorld",&ParaTerrain::LeaveBlockWorld),
				def("IsInBlockWorld",&ParaTerrain::IsInBlockWorld),
				def("SaveBlockWorld",&ParaTerrain::SaveBlockWorld),
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
				def("BeginWorldSave", &WorldSaveTransaction::Begin),
				def("FinishWorldSave", &WorldSaveTransaction::Finish),
				def("RecoverWorldSave", &WorldSaveTransaction::Recover),
				def("IsWorldSaveReserved", &WorldSaveTransaction::IsReserved),
#ifdef PE_HAS_ASYNC_WORLD_SAVE
				def("BeginWorldSaveAsync", &WorldSaveTransaction::StartBegin),
				def("PollWorldSaveBegin", &WorldSaveTransaction::PollBegin),
				def("TakeOpenedWorldRevision", &WorldSaveTransaction::TakeOpenedRevision),
				def("StartWorldSavePreparation", &StartWorldSavePreparation),
				def("IsCapturingWorldSave", &AsyncWorldSave::IsCapturing),
				def("PauseWorldSave", &WorldSaveTransaction::Pause),
				def("StartWorldBackup", &AsyncWorldBackup::Start),
				def("ValidateRegionFiles", &ValidateRegionFiles),
				def("ValidateRegionPair", &ValidateRegionPair),
				def("StartWorldBackupChecked", &StartWorldBackupChecked),
				// Older checked workers validated only regions with XML.
				def("StartWorldBackupWithRawCheck", &StartWorldBackupChecked),
				def("SaveBlockWorldChecked", &SaveBlockWorldChecked),
				def("PublishWorldSaveChecked", &PublishWorldSaveChecked),
				def("PollWorldBackup", &AsyncWorldBackup::Poll),
				def("ReleaseWorldBackup", &AsyncWorldBackup::Release),
				def("PrepareWorldSaveUndo", &AsyncWorldSave::PrepareUndo),
				def("SnapshotWorldSaveRegions", &AsyncWorldSave::SnapshotRegions),
				def("StepWorldSaveRegions", &AsyncWorldSave::StepRegions),
				def("QueueWorldSaveText", &AsyncWorldSave::QueueText),
				def("QueuePrivateWorldXml", &AsyncWorldSave::QueuePrivateXml),
				def("QueueRegionCache", &AsyncWorldSave::QueueRegionCache),
				def("WorldSaveRegionCacheSignature", &AsyncWorldSave::RegionCacheSignature),
				def("BeginWorldSaveParts", &AsyncWorldSave::BeginParts),
				def("AppendWorldSavePart", &AsyncWorldSave::AppendPart),
				def("WorldSaveClock", &WorldSaveClock),
#ifdef _WIN32
				def("StartSaveCodec", &CNPL::StartSaveCodec),
				def("PollSaveCodec", &CNPL::PollSaveCodec),
				def("StartWorldPreview", &StartWorldPreview),
				def("PollWorldPreview", &WorldSavePreview::Poll),
#endif
				def("EscapeWorldXmlPart", &AsyncWorldSave::EscapeXmlPart),
				def("RollbackWorldSaveAsync", &WorldSaveTransaction::StartRollback),
				def("PublishWorldSave", &AsyncWorldSave::Publish),
				def("GetPublishedWorldSize", &AsyncWorldSave::PublishedSize),
				def("SealWorldSave", &AsyncWorldSave::Seal),
				def("PollWorldSaveWork", &WorldSaveTransaction::PollWork),
				def("PollWorldSavePreparation", &AsyncWorldSave::Poll),
				def("ArmWorldSavePreparation", &ArmWorldSavePreparation),
				def("ReleaseWorldSavePreparation", &AsyncWorldSave::Release),
				def("GetWorldSavePreparedCount", &AsyncWorldSave::PreparedCount),
				def("GetWorldSaveConsumedCount", &AsyncWorldSave::ConsumedCount),
#endif
#endif
				def("DeleteAllBlocks",&ParaTerrain::DeleteAllBlocks),

				def("SetBlockTemplate",&ParaTerrain::SetBlockTemplateId),
				def("SetBlockTemplateByIdx",&ParaTerrain::SetBlockTemplateIdByIdx),

				def("GetBlockTemplate",&ParaTerrain::GetBlockTemplateId),
				def("GetBlockTemplateByIdx",&ParaTerrain::GetBlockTemplateIdByIdx),

				def("SetBlockUserData",&ParaTerrain::SetBlockUserData),
				def("SetBlockUserDataByIdx",&ParaTerrain::SetBlockUserDataByIdx),
		
				def("GetBlockUserData",&ParaTerrain::GetBlockUserData),
				def("GetBlockUserDataByIdx",&ParaTerrain::GetBlockUserDataByIdx),

				def("SetRailSpan", &ParaTerrain::SetRailSpan),
				def("SetBlockMaterial", &ParaTerrain::SetBlockMaterial),
				def("GetBlockMaterial", &ParaTerrain::GetBlockMaterial),

				def("GetBlocksInRegion",&ParaTerrain::GetBlocksInRegion),
				def("GetActiveRegion",&ParaTerrain::GetVisibleChunkRegion),
				def("LoadBlockAsync", &ParaTerrain::LoadBlockAsync),

				def("Pick",&ParaTerrain::Pick),
				def("MousePick",&ParaTerrain::MousePick),
				def("FindFirstBlock",&ParaTerrain::FindFirstBlock),
				def("GetFirstBlock",&ParaTerrain::GetFirstBlock),
				def("RegisterBlockTemplate",&ParaTerrain::RegisterBlockTemplate),
				def("SetTemplateTexture",&ParaTerrain::SetTemplateTexture),
				def("SetBlockWorldYOffset",&ParaTerrain::SetBlockWorldYOffset),

				def("SelectBlock",&ParaTerrain::SelectBlock),
				def("SelectBlock",&ParaTerrain::SelectBlock1),
				def("DeselectAllBlock",&ParaTerrain::DeselectAllBlock),
				def("DeselectAllBlock",&ParaTerrain::DeselectAllBlock1),
				def("SetDamagedBlock",&ParaTerrain::SetDamagedBlock),
				def("SetDamagedDegree",&ParaTerrain::SetDamageDegree),
				def("GetChunkColumnTimeStamp", &ParaTerrain::GetChunkColumnTimeStamp),
				def("SetChunkColumnTimeStamp", &ParaTerrain::SetChunkColumnTimeStamp),
				def("GetChunkSections", &ParaTerrain::GetChunkSections),
			def("GetColumnLightHeights", &ParaTerrain::GetColumnLightHeights),
			def("ApplyColumnLightHeights", &ParaTerrain::ApplyColumnLightHeights),
			def("GetMapSectionData", &ParaTerrain::GetMapSectionData),
			def("ApplyMapSectionData", &ParaTerrain::ApplyMapSectionData),
			def("GetBlocksInSections", &ParaTerrain::GetBlocksInSections),
			def("GetMapChunkData", &ParaTerrain::GetMapChunkData),
				def("ApplyMapChunkData", &ParaTerrain::ApplyMapChunkData),
				def("GetBlockFullData", &ParaTerrain::GetBlockFullData, pure_out_value(_4) + pure_out_value(_5)),
				def("SetBlockWorldSunIntensity",&ParaTerrain::SetBlockWorldSunIntensity),
				def("ConfigureWorldGen", &ParaTerrain::ConfigureWorldGen),
				def("GenerateBaseColumn", &ParaTerrain::GenerateBaseColumn),
				def("SampleWorldColumn", &ParaTerrain::SampleWorldColumn),
				def("GenResetBuffer", &ParaTerrain::GenResetBuffer),
				def("GenSetBlock", &ParaTerrain::GenSetBlock),
				def("GenGetBlockId", &ParaTerrain::GenGetBlockId),
				def("GenFillBox", &ParaTerrain::GenFillBox),
				def("GenFillEllipsoid", &ParaTerrain::GenFillEllipsoid),
				def("GenStampTree", &ParaTerrain::GenStampTree),
				def("GenStampCrystal", &ParaTerrain::GenStampCrystal),
				def("GenEncodeChunkV2", &ParaTerrain::GenEncodeChunkV2),
				def("GenCommitColumn", &ParaTerrain::GenCommitColumn),
				def("Noise2D", &ParaTerrain::Noise2D),
				def("Noise3D", &ParaTerrain::Noise3D),
				def("RidgedNoise2D", &ParaTerrain::RidgedNoise2D)
			]
		];

#if defined(PE_HAS_ASYNC_WORLD_SAVE) && defined(_WIN32)
	if (WorldSaveResumer())
	{
		lua_getglobal(L, "ParaTerrain");
		lua_pushcfunction(L, ResumeWorldSaveCallback);
		lua_setfield(L, -2, "ResumeWorldSaveCallback");
		if (SaveCallGuard())
		{
			lua_pushcfunction(L, CanSliceSaveCall);
			lua_setfield(L, -2, "CanSliceSaveCall");
		}
		lua_pop(L, 1);
	}
#endif

	module(L)
		[
			namespace_("ParaCamera")
			[
				// function declarations
				def("GetPosition", &ParaCamera::GetPosition, pure_out_value(_1) + pure_out_value(_2) + pure_out_value(_3)),
				def("GetLookAtPosition", &ParaCamera::GetLookAtPosition, pure_out_value(_1) + pure_out_value(_2) + pure_out_value(_3)),
				def("FollowObject", (void(*)(ParaObject))&ParaCamera::FollowObject),
				def("FollowObject", (void(*)(const char*))&ParaCamera::FollowObject),
				def("FirstPerson", &ParaCamera::FirstPerson),
				def("ThirdPerson", &ParaCamera::ThirdPerson),
				def("Default", &ParaCamera::Default),
				def("Fixed", &ParaCamera::Fixed),
				def("GetKeyMap", &ParaCamera::GetKeyMap),
				def("SetKeyMap", &ParaCamera::SetKeyMap),
				def("GetAttributeObject", &ParaCamera::GetAttributeObject)
			]
		];

}


void CNPLScriptingState::LoadHAPI_ResourceManager()
{
	using namespace luabind;
	lua_State* L = GetLuaState();

	module(L)
		[
			namespace_("ParaAsset")
			[
				// ParaObject class declarations
				class_<ParaAssetObject>("ParaAssetObject")
				.def(constructor<>())
				.def("Reload", &ParaAssetObject::Reload)
				.def("IsLoaded", &ParaAssetObject::IsLoaded)
				.def("GetKeyName", &ParaAssetObject::GetKeyName)
				.def("GetFileName", &ParaAssetObject::GetFileName)
				.def("GetAttributeObject", &ParaAssetObject::GetAttributeObject)
				.def("IsValid", &ParaAssetObject::IsValid)
				.def("equals", &ParaAssetObject::equals)
				.def("GetHeight", &ParaAssetObject::GetHeight)
				.def("GetWidth", &ParaAssetObject::GetWidth)
				.def("SetSize", &ParaAssetObject::SetSize)
				.def("GetBoundingBox", &ParaAssetObject::GetBoundingBox)
				.def("SetTextureFPS", &ParaAssetObject::SetTextureFPS)
				.def("SaveTextureToPNG", &ParaAssetObject::SaveTextureToPNG)
				.def("EnableTextureAutoAnimation", &ParaAssetObject::EnableTextureAutoAnimation)
				.def("SetCurrentFrameNumber", &ParaAssetObject::SetCurrentFrameNumber)
				.def("GetCurrentFrameNumber", &ParaAssetObject::GetCurrentFrameNumber)
				.def("GetFrameCount", &ParaAssetObject::GetFrameCount)
				.def("UnloadAsset", &ParaAssetObject::UnloadAsset)
				.def("LoadAsset", &ParaAssetObject::LoadAsset)
				.def("Refresh", &ParaAssetObject::Refresh)
				.def("Refresh", &ParaAssetObject::Refresh1)
				.def("Release", &ParaAssetObject::Release)
				.def("GetRefCount", &ParaAssetObject::GetRefCount)
				.def("GarbageCollectMe", &ParaAssetObject::GarbageCollectMe)
				.def("SetHandle", &ParaAssetObject::SetHandle)
				.def("GetHandle", &ParaAssetObject::GetHandle)
				.def("GetParamBlock", &ParaAssetObject::GetParamBlock)
				.def("GetNumReplaceableTextures", &ParaAssetObject::GetNumReplaceableTextures)
				.def("GetDefaultReplaceableTexture", &ParaAssetObject::GetDefaultReplaceableTexture)
				.def("Begin", &ParaAssetObject::Begin)
				.def("BeginPass", &ParaAssetObject::BeginPass)
				.def("SetTexture", &ParaAssetObject::SetTexture)
				.def("EndPass", &ParaAssetObject::EndPass)
				.def("End", &ParaAssetObject::End)
				.def("CommitChanges", &ParaAssetObject::CommitChanges)
				.def("SetCallback", &ParaAssetObject::SetCallback)
				.def("GetType", &ParaAssetObject::GetType),
				// parameter block object declarations
				class_<ParaParamBlock>("ParaParamBlock")
				.def(constructor<>())
				.def("IsValid", &ParaParamBlock::IsValid)
				.def("SetInt", &ParaParamBlock::SetInt)
				.def("SetBoolean", &ParaParamBlock::SetBoolean)
				.def("SetFloat", &ParaParamBlock::SetFloat)
				.def("SetVector2", &ParaParamBlock::SetVector2)
				.def("SetVector3", &ParaParamBlock::SetVector3)
				.def("SetVector4", &ParaParamBlock::SetVector4)
				.def("SetMatrix43", &ParaParamBlock::SetMatrix43)
				.def("SetParam", &ParaParamBlock::SetParam)
				.def("SetTexture", &ParaParamBlock::SetTexture)
				.def("SetTexture", &ParaParamBlock::SetTexture_)
				.def("SetTextureObj", &ParaParamBlock::SetTextureObj)
				.def("SetTextureByKey", &SetTextureByKey)
				.def("Clear", &ParaParamBlock::Clear),

				// function declarations
				def("OpenArchive", &ParaAsset::OpenArchive),
				def("OpenArchive", &ParaAsset::OpenArchive2),
				def("OpenArchive", &ParaAsset::OpenArchiveEx),
				def("CloseArchive", &ParaAsset::CloseArchive),
				def("GeneratePkgFile", &ParaAsset::GeneratePkgFile),
				def("GeneratePkgFile", &ParaAsset::GeneratePkgFile_),
				def("Init", &ParaAsset::Init),
				def("Unload", &ParaAsset::Unload),
				def("UnloadAll", &ParaAsset::UnloadAll),
				def("UnloadDatabase", &ParaAsset::UnloadDatabase),
				def("GarbageCollect", &ParaAsset::GarbageCollect),
				def("LoadEffectFile", &ParaAsset::LoadEffectFile),
				def("GetEffectFile", &ParaAsset::GetEffectFile),
				def("GetBlockMaterial", &ParaAsset::GetBlockMaterial),
				def("CreateBlockMaterial", &ParaAsset::CreateBlockMaterial),
				def("GetBlockMaterialTexture", &ParaAsset::GetBlockMaterialTexture),
				def("CreateGetBlockMaterial", &ParaAsset::CreateGetBlockMaterial),
				def("DeleteBlockMaterial", &ParaAsset::DeleteBlockMaterial),
				def("LoadParaX", &ParaAsset::LoadParaX),
				def("LoadDatabase", &ParaAsset::LoadDatabase),
				def("LoadStaticMesh", &ParaAsset::LoadStaticMesh),
				def("LoadTexture", &ParaAsset::LoadTexture),
				def("UpdateRGBTexture", &UpdateRGBTexture),
				def("LoadRenderTarget", &ParaAsset::LoadRenderTarget),
				def("LoadPickingBuffer", &ParaAsset::LoadPickingBuffer),
				def("LoadSpriteFrame", &ParaAsset::LoadSpriteFrame),
				def("LoadFont", &ParaAsset::LoadFont),
				def("LoadImageFont", &ParaAsset::LoadImageFont),
				def("GetBoneAnimProviderIDByName", &ParaAsset::GetBoneAnimProviderIDByName),
				def("GetBoneAnimProviderFileNameByID", &ParaAsset::GetBoneAnimProviderFileNameByID),
				def("CreateBoneAnimProvider", &ParaAsset::CreateBoneAnimProvider),
				def("DeleteBoneAnimProvider", &ParaAsset::DeleteBoneAnimProvider),
				def("PrintToFile", &ParaAsset::PrintToFile),
				def("AddFontName", &ParaAsset::AddFontName),
				def("SetAssetServerUrl", & ParaAsset::SetAssetServerUrl),
				def("GetAssetServerUrl", & ParaAsset::GetAssetServerUrl),
				def("Refresh", & ParaAsset::Refresh),
				def("LoadSound", & ParaAsset::LoadSound),
				def("ConvertGLB", & ParaAsset::ConvertGLB)
			]
		];

}


int NPL_export_capi(lua_State *L){
	return ParaScripting::CNPL::export_(L);
}

int NPL_filename_capi(lua_State *L){
	const char* filename = ParaScripting::CNPL::GetFileName(L);
	if (filename != 0)
	{
		lua_pushlstring(L, filename, strlen(filename));
		return 1;
	}
	return 0;
}

void CNPLScriptingState::LoadHAPI_NPL()
{
	using namespace luabind;
	lua_State* L = GetLuaState();

	module(L)
		[
			//		def("_ALERT", (void (*) (const object& ))&NPL_Alert),

			namespace_("NPL")
			[
				class_<ParaNPLRuntimeState>("ParaNPLRuntimeState")
				.def(constructor<>())
				.def("IsValid", &ParaNPLRuntimeState::IsValid)
				.def("GetName", &ParaNPLRuntimeState::GetName)
				.def("Start", &ParaNPLRuntimeState::Start)
				.def("Stop", &ParaNPLRuntimeState::Stop)
				.def("Reset", &ParaNPLRuntimeState::Reset)
				.def("Reset", &ParaNPLRuntimeState::Reset1)
				.def("GetCurrentQueueSize", &ParaNPLRuntimeState::GetCurrentQueueSize)
				.def("GetProcessedMsgCount", &ParaNPLRuntimeState::GetProcessedMsgCount)
				.def("SetMsgQueueSize", &ParaNPLRuntimeState::SetMsgQueueSize)
				.def("GetMsgQueueSize", &ParaNPLRuntimeState::GetMsgQueueSize)
				.def("WaitForMessage", &ParaNPLRuntimeState::WaitForMessage)
				.def("WaitForMessage", &ParaNPLRuntimeState::WaitForMessage2)
				.def("GetField", &ParaNPLRuntimeState::GetField)
				.def("SetField", &ParaNPLRuntimeState::SetField)
				.def("PeekMessage", &ParaNPLRuntimeState::PeekMessage)
				.def("PopMessageAt", &ParaNPLRuntimeState::PopMessageAt)
				.def("GetStats", &ParaNPLRuntimeState::GetStats),

				// function declarations
				def("activate", &CNPL::activate),
				def("activate", &CNPL::activate3),
				def("activate", &CNPL::activate5),
				def("activate", &CNPL::activate1),
				def("call",&CNPL::call),
				def("ShowWindow", &CNPL::ShowWindow),
				def("load", &CNPL::load1),
				def("load", &CNPL::load),
				def("StartNetServer", &CNPL::StartNetServer),
				def("StopNetServer", &CNPL::StopNetServer),
				def("Ping", &CNPL::Ping),
				def("AddPublicFile", &CNPL::AddPublicFile),
				def("ClearPublicFiles", &CNPL::ClearPublicFiles),
				def("AddNPLRuntimeAddress", &CNPL::AddNPLRuntimeAddress),
				def("GetIP", &CNPL::GetIP),
				def("accept", &CNPL::accept),
				def("SetProtocol", &CNPL::SetProtocol),
				def("reject", &CNPL::reject),
				def("SetUseCompression", &CNPL::SetUseCompression),
				def("SetCompressionKey", &CNPL::SetCompressionKey),
				def("GetAttributeObject", &CNPL::GetAttributeObject),
				
				def("EnableNetWork", &CNPL::EnableNetwork),
				def("AddDNSRecord", &CNPL::AddDNSRecord),
				def("GetExternalIP", &CNPL::GetExternalIP),
				def("SetTimer", &CNPL::SetTimer),
				def("KillTimer",&CNPL::KillTimer),
				def("ChangeTimer",&CNPL::ChangeTimer),
				def("Compile",&CNPL::Compile),
				def("DoString",&CNPL::DoString),
				def("DoString",&CNPL::DoString2),
				def("test",&CNPL::test),
				def("SerializeToSCode",&CNPL::SerializeToSCode),
				def("SerializeToSCode", &CNPL::SerializeToSCode2),
				def("IsSCodePureData",&CNPL::IsSCodePureData),
				def("IsPureData",&CNPL::IsPureData),
				def("IsPureTable",&CNPL::IsPureTable),
				def("LoadTableFromString",&CNPL::LoadTableFromString),
				def("LoadObjectFromString", &CNPL::LoadObjectFromString),
				def("GetSourceName",&CNPL::GetSourceName),
				def("SetSourceName",&CNPL::SetSourceName),
				def("SetDefaultChannel",&CNPL::SetDefaultChannel),
				def("GetDefaultChannel",&CNPL::GetDefaultChannel),
				def("SetChannelProperty",&CNPL::SetChannelProperty),
				def("ResetChannelProperties",&CNPL::ResetChannelProperties),
				def("GetChannelProperty",&CNPL::GetChannelProperty, pure_out_value(_2) + pure_out_value(_3)),
				def("RegisterWSCallBack",&CNPL::RegisterWSCallBack),
				def("UnregisterWSCallBack",&CNPL::UnregisterWSCallBack),
				def("AsyncDownload",&CNPL::AsyncDownload),
				def("CancelDownload",&CNPL::CancelDownload),
				def("Download",&CNPL::Download),
				def("CreateRuntimeState",&CNPL::CreateRuntimeState),
				def("GetRuntimeState",&CNPL::GetRuntimeState),
				def("DeleteRuntimeState",&CNPL::DeleteRuntimeState),
				def("CreateGetRuntimeState",&CNPL::CreateGetRuntimeState),
				def("AppendURLRequest",&CNPL::AppendURLRequest1),
				def("EncodeURLQuery",&CNPL::EncodeURLQuery),
				def("ChangeRequestPoolSize",&CNPL::ChangeRequestPoolSize),
				def("RegisterEvent",&CNPL::RegisterEvent),
				def("UnregisterEvent",&CNPL::UnregisterEvent),
				def("GetStats", &CNPL::GetStats),
				def("GetLuaState", &CNPL::GetLuaState),

				def("FromJson",&CNPL::FromJson),
				def("ToJson", &CNPL::ToJson),
				def("ToJson", &CNPL::ToJson2),
				def("Compress", &CNPL::Compress),
				def("Decompress", &CNPL::Decompress),
				def("this", &CNPL::this2_),
				def("this", &CNPL::this_)
			]
		];

	{
		// register a number of NPL C API. 
		lua_pushlstring(L, "NPL", 3);
		lua_rawget(L, LUA_GLOBALSINDEX);
		if (lua_istable(L, -1))
		{
			// NPL.export function
			lua_pushlstring(L, "export", 6);
			lua_pushcfunction(L, NPL_export_capi);
			lua_rawset(L, -3);
			// NPL.filename function
			lua_pushlstring(L, "filename", 8);
			lua_pushcfunction(L, NPL_filename_capi);
			lua_rawset(L, -3);

			lua_pop(L, 1);
		}
	}

#if !defined(__EMSCRIPTEN__) && !defined(PARAENGINE_MOBILE) && !defined(NPLRUNTIME_SERVER)
	module(L)
		[
			namespace_("ParaIPC")
			[
				class_<ParaIPCQueue>("ParaIPCQueue")
				.def(constructor<>())
				.def(constructor<const char*, int>())
				.def("GetName", &ParaIPCQueue::GetName)
				.def("Cleanup", &ParaIPCQueue::Cleanup)
				.def("Remove", &ParaIPCQueue::Remove)
				.def("Clear", &ParaIPCQueue::Clear)
				.def("send", &ParaIPCQueue::send)
				.def("try_send", &ParaIPCQueue::try_send)
				.def("receive", &ParaIPCQueue::receive)
				.def("try_receive", &ParaIPCQueue::try_receive)
				.def("IsValid", &ParaIPCQueue::IsValid),

				// function declarations
				def("CreateGetQueue", &ParaIPC::CreateGetQueue),
				def("RemoveQueue", &ParaIPC::RemoveQueue),
				def("Clear", &ParaIPC::Clear)
			]
		];
#endif
	LoadHAPI_Jabber();
}

}//namespace ParaScripting
