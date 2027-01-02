//-----------------------------------------------------------------------------
// Class:	Block Manager
// Authors:	LiXizhi, Clayman
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2012.11.26
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "BlockIndex.h"
#include "Core/FrameStageTrace.h"
#include "StyleGeometry.h"
#include "RealWorldCity.h"
#include "BMaxModel/RealWorldModels.h"
#include <bitset>
#include <cstdlib>
#include <sstream>
#include "SceneObject.h"
#include "BipedObject.h"
#include "ParaXAnimInstance.h"
#include "CustomCharModelInstance.h"
#include "EffectManager.h"
#include "OceanManager.h"
#include "ParaVertexBufferPool.h"
#include "ShadowMap.h"
#include "SunLight.h"
#include "BaseCamera.h"
#include "ParaWorldAsset.h"
#include "ParaImage.h"
#include "terrain/GlobalTerrain.h"
#include "WorldInfo.h"
#include "BlockCommon.h"
#include "BlockDirection.h"
#include "BlockRegion.h"
#include "terrain/Settings.h"
#include "IBatchedElementDraw.h"
#include "AISimulator.h"
#include "NPLRuntime.h"
#include "BlockLightGridClient.h"
#include "ParaEngineSettings.h"
#include "ViewportManager.h"
#include "LightObject.h"
#include "NPLHelper.h"
#include "util/ParaTime.h"
#include "util/os_calls.h"
#include "ChunkVertexBuilderManager.h"
#include "BipedObject.h"
#include "MultiFrameBlockWorldRenderer.h"
#include "DistantImpostorRenderer.h"
#include "WeatherEffect.h"
#include "BlockWorldClient.h"

#include "ParaScriptingCommon.h"

#include "ParaScriptingMisc.h"
#include "DeferredLightPlan.h"
#ifndef NPLRUNTIME_SERVER
#include "3dengine/Scene3D/Runtime.h"
#endif

/** default block light color. due to shader optimization, there can only be one color for all emissive blocks.
* ARBG: it is usually white or yellow(red) color. */
// #define DEFAULT_BLOCK_LIGHT_COLOR 0xffffffff
#define DEFAULT_BLOCK_LIGHT_COLOR 0xffffffff

// define to output log for debugging.
//#define PRINT_CHUNK_LOG

namespace ParaEngine
{
	BlockWorldClient* BlockWorldClient::g_pInstance = NULL;
	int32_t BlockWorldClient::g_TexPass = 0;
	int32_t BlockWorldClient::g_twoTexPass = 1;
	int32_t BlockWorldClient::g_TexNormalMapPass = 2;
	int32_t BlockWorldClient::g_twoTexNormalMapPass = 3; // not used.
	int32_t BlockWorldClient::g_materialPass = 4; 
	int32_t BlockWorldClient::g_materialFancyPass = 6;
	int32_t BlockWorldClient::g_transparentBlockPass = 3;
	int32_t BlockWorldClient::g_waterBlockPass = 4;
	int32_t BlockWorldClient::g_bumpyBlockPass = 5;
	int32_t BlockWorldClient::g_wetGlassBlockPass = 7;

	int32_t BlockWorldClient::g_selectBlockPass = 1;

	static bool IsBlockWetGlassActive(CEffectFile* pEffect)
	{
		CParameterBlock* params = pEffect ? pEffect->GetParamBlock() : nullptr;
		if (!params || params->IsEmpty())
			return false;
		CParameter* weather = params->GetParameter("wetGlassWeather");
		return weather && weather->m_type == CParameter::PARAM_VECTOR4 &&
			weather->GetRawDataLength() >= (int)sizeof(Vector4) &&
			((Vector4)(*weather)).x > 0.f;
	}

	inline int64_t GetBlockSparseIndex(uint16_t bx, uint16_t by, uint16_t bz)
	{
		return (((uint64)bx) << 32) + (((uint64)by) << 16) + bz;
	}

	void FromBlockSparseIndex(int64_t index, uint16_t& bx, int16_t& by, uint16_t& bz)
	{
		bx = (uint16_t)(index >> 32);
		by = static_cast<int16_t>(index >> 16);
		bz = (uint16_t)(((DWORD)index) & 0xffff);
	}

	//////////////////////////////////////////////////////////////////////////
	//BlockWorldClient
	//////////////////////////////////////////////////////////////////////////
	BlockWorldClient::BlockWorldClient()
		: m_maxSelectBlockPerBatch(500), m_isUnderLiquid(false), m_vBlockLightColor(DEFAULT_BLOCK_LIGHT_COLOR),
		m_nBufferRebuildCountThisTick(0), m_bUsePointTextureFiltering(true),
		m_nVertexBufferSizeLimit(100 * 1024 * 1024),
		m_nMaxVisibleVertexBufferBytes(100 * 1024 * 1024),
		m_nAlwaysInVertexBufferChunkRadius(2),
		m_pMultiFrameRenderer(NULL),
		m_bAutoBoundColorRT0(false),
		m_bUseSunlightShadowMap(true), m_bUseWaterReflection(true), m_bMovieOutputMode(false), m_bAsyncChunkMode(true)
	{
		g_pInstance = this;
		m_damageDegree = 0;

#if defined(PARAENGINE_CLIENT) || defined(WIN32)
		m_nMaxBufferRebuildPerTick = 4;
		m_nNearCameraChunkDist = 8;
		m_nMaxBufferRebuildPerTick_FarChunk = 2;
		m_nVertexBufferSizeLimit = 200 * 1024 * 1024;
		m_nMaxVisibleVertexBufferBytes = (100 * 1024 * 1024);
#else
		m_nMaxBufferRebuildPerTick = 4;
		m_nNearCameraChunkDist = 6;
		m_nMaxBufferRebuildPerTick_FarChunk = 2;
		m_nVertexBufferSizeLimit = 100 * 1024 * 1024;
		m_nMaxVisibleVertexBufferBytes = (50 * 1024 * 1024);
#endif

#ifdef PARAENGINE_MOBILE
		SetGroupByChunkBeforeTexture(true);
#elif defined(WIN32)
		const char* order = std::getenv("PE_CHUNK_FIRST");
		if (order && order[0] == '1' && !order[1])
			SetGroupByChunkBeforeTexture(true);
#endif

		SAFE_DELETE(m_pLightGrid);
		m_pLightGrid = new CBlockLightGridClient(m_activeChunkDim + 2, this);

		// ensure that all vertices can be indexed by uint16 index buffer.
		PE_ASSERT((BlockConfig::g_maxFaceCountPerBatch * 4) <= 0xffff);
		RenderableChunk::GetVertexBufferPool()->SetFullSizedBufferSize(BlockConfig::g_maxFaceCountPerBatch * sizeof(BlockVertexCompressed) * 4);
		// 6MB at most
		RenderableChunk::GetVertexBufferPool()->SetMaxPooledCount(6000000 / RenderableChunk::GetVertexBufferPool()->GetFullSizedBufferSize());

		m_pMultiFrameRenderer = new CMultiFrameBlockWorldRenderer(this);
	}

	BlockWorldClient::~BlockWorldClient()
	{
		// Stop the worker before releasing the chunks referenced by its queues.
		ChunkVertexBuilderManager::GetInstance().Cleanup();
		Cleanup();
		SAFE_DELETE(m_pMultiFrameRenderer);
		for (int i = 0; i < (int)(m_activeChunks.size()); ++i)
		{
			SAFE_DELETE(m_activeChunks[i]);
		}
		m_activeChunks.clear();

		RenderableChunk::StaticRelease();
	}

	void BlockWorldClient::EnterWorld(const string& sWorldDir, float x, float y, float z)
	{
		if (m_isInWorld)
			return;
		if (CGlobals::GetSettings().IsLowEndRenderDevice())
		{
			m_nVertexBufferSizeLimit = (std::min)(m_nVertexBufferSizeLimit, 64 * 1024 * 1024);
			m_nMaxVisibleVertexBufferBytes = (std::min)(m_nMaxVisibleVertexBufferBytes, 32 * 1024 * 1024);
			m_nMaxBufferRebuildPerTick = (std::min)(m_nMaxBufferRebuildPerTick, 2);
			m_nMaxBufferRebuildPerTick_FarChunk = 1;
			m_bUseSunlightShadowMap = false;
			m_bUseWaterReflection = false;
		}
		ChunkVertexBuilderManager::GetInstance().StartChunkBuildThread(this);
		Scoped_WriteLock<BlockReadWriteLock> lock_(GetReadWriteLock());
		CBlockWorld::EnterWorld(sWorldDir, x, y, z);
	}

	void BlockWorldClient::Cleanup()
	{
		DeleteDeviceObjects();

		if (auto* pDevice = CGlobals::GetRenderDevice())
		{
			pDevice->SetRenderTarget(3, nullptr);
			pDevice->SetRenderTarget(2, nullptr);
			pDevice->SetRenderTarget(1, nullptr);
			if (m_bAutoBoundColorRT0)
			{
				pDevice->SetRenderTargets(0, nullptr, nullptr);
				m_bAutoBoundColorRT0 = false;
			}
		}

		if (CGlobals::GetSceneState())
		{
			CGlobals::GetSceneState()->SetDeferredShading(false);
		}

		if (m_dwBlockRenderMethod == BLOCK_RENDER_FANCY_SHADER)
		{
			m_dwBlockRenderMethod = BLOCK_RENDER_FAST_SHADER;
			if (CGlobals::GetApp() && CGlobals::GetApp()->GetAppState() != PEAppState_Exiting)
			{
				CGlobals::GetSettings().LoadGameEffectSet(CGlobals::GetSettings().GetGameEffectSet());
			}
			else if (auto* pEffectMgr = CGlobals::GetEffectManager())
			{
				pEffectMgr->EndEffect();
				pEffectMgr->MapHandleToEffect(TECH_TERRAIN, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_SHADOW, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_INSTANCED, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_CHARACTER, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_CHARACTER_SKINNED, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_BMAX_MODEL, nullptr);
				pEffectMgr->MapHandleToEffect(TECH_BMAX_SKINNED, nullptr);
			}
		}

		for (int i = 0; i < BLOCK_GROUP_ID_MAX; ++i)
		{
			m_highLightTextures[i].reset();
		}

		m_lastSkyTexture = nullptr;
		m_skyAtlas.reset();
		ReleaseBlockGI();
		m_reflectionTexture.reset();
		m_skySpans.clear();
		std::vector<BlockRayQuad>().swap(m_skyQuads);
		ClearWaterRipples();
		m_rainHeights.reset();
		m_rainColumns.clear();
		m_terrainZigZagTex.reset();
		m_terrainZigZagPixels.clear();
		m_zigzagTileSlotCache.clear();
		m_zigzagNextSlot = 1;
		m_bHasZigZagOrigin = false;
		m_render_target_color_hdr.reset();
		m_render_target_color.reset();
		m_render_target_scene_color.reset();
		m_render_target_block_info.reset();
		m_waterSceneDepth.reset();
		m_hasWaterSceneDepth = false;
		m_deferredUnderwaterFog = false;
		m_render_target_depth_tex.reset();
		m_render_target_normal.reset();
		m_damageTexture.reset();

		m_block_effect_fancy.reset();
		m_block_effect_real.reset();
		m_normal_mesh_effect_fancy.reset();
		m_bmax_model_effect_fancy.reset();
		m_character_skinned_fancy.reset();
		m_bmax_skinned_fancy.reset();
		m_mesh_instanced_fancy.reset();
		m_terrain_fancy.reset();
		m_effect_light_point.reset();
		m_effect_light_spot.reset();
		m_effect_light_directional.reset();
		m_effect_deferred_lighting.reset();
		for (int i = 0; i < 3; ++i)
		{
			m_lightgeometry_effects[i].reset();
		}
		m_softwareOccluder.Reset();
		m_bHasLastMainCameraState = false;
	}

	void BlockWorldClient::LeaveWorld()
	{
		if (!m_isInWorld)
			return;
		ChunkVertexBuilderManager::GetInstance().Cleanup();
		Scoped_WriteLock<BlockReadWriteLock> lock_(GetReadWriteLock());
		Cleanup();
		SetRealWorldMode(0);
		if (m_canopyLoaded)
		{
			CParaFile file;
			if (file.CreateNewFile((CParaFile::GetWritablePath() + "temp/realworld-canopy-v1.bin").c_str()))
			{
				std::ostringstream out(std::ios::binary);
				RealWorld::recipes().save(out);
				const auto data = out.str();
				file.write(data.data(), (int)data.size());
			}
			m_canopyLoaded = false;
		}
		m_realWorldFaces = m_realWorldPending = 0;
		m_realWorldWear = 100;
		m_drawRealWorld = false;
		m_realWorldCache.reset();
		m_realWorldModels.reset();
		m_refinedModels.reset();
		m_distantCharacters.reset();
		m_realWorldModelStyle = 1;
		CBlockWorld::LeaveWorld();
		m_pMultiFrameRenderer->m_impostors->Reset();
		m_distantTerrain.Clear();
	}

	void BlockWorldClient::DeleteAllBlocks()
	{
		Scoped_WriteLock<BlockReadWriteLock> lock_(GetReadWriteLock());
		// Do not partially clear the world if any region still needs a frame.
		for (const auto& entry : m_regionCache)
			if (!entry.second->CanClear()) return;
		for (std::map<int, BlockRegion*>::iterator iter = m_regionCache.begin(); iter != m_regionCache.end(); iter++)
		{
			iter->second->DeleteAllBlocks();
		}

		for (uint32_t i = 0; i < m_activeChunks.size(); i++)
		{
			m_activeChunks[i]->SetChunkDirty(true);
		}

		m_isVisibleChunkDirty = true;
	}

	void BlockWorldClient::PreRender(bool bIsShadowPass)
	{
		if (!m_isInWorld)
			return;
		FrameStageTrace::RenderBreakdown blockTrace;
		Vector3 camWorldPos = CGlobals::GetSceneState()->vEye;
		Uint16x3 camBlockPos;
		BlockCommon::ConvertToBlockIndex(camWorldPos.x, camWorldPos.y, camWorldPos.z, camBlockPos.x, camBlockPos.y, camBlockPos.z);
		SetEyeBlockId(camBlockPos);
		Block* eye_block = GetBlock(camBlockPos.x, camBlockPos.y, camBlockPos.z);
		if (eye_block && eye_block->GetTemplate())
		{
			m_isUnderLiquid = eye_block->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_liquid);
		}
		else
			m_isUnderLiquid = false;

		if (!bIsShadowPass)
			GetLightGrid().UpdateLighting();

		if (!bIsShadowPass) blockTrace.Lap("lighting");
		bool bCameraChanged = !m_bHasLastMainCameraState;
		if (!bIsShadowPass && m_bHasLastMainCameraState)
		{
			if ((camWorldPos - m_lastMainEyePos).squaredLength() > 1e-6f)
			{
				bCameraChanged = true;
			}
			else if (auto* pEffMgr = CGlobals::GetEffectManager())
			{
				const Matrix4 curVP = pEffMgr->GetViewTransform() * pEffMgr->GetProjTransform();
				if (std::memcmp(&curVP, &m_lastMainViewProj, sizeof(Matrix4)) != 0)
					bCameraChanged = true;
			}
		}

		//perform culling and refresh render buffers if dirty.
		m_nBufferRebuildCountThisTick = 0;
		if (bIsShadowPass || m_isVisibleChunkDirty || bCameraChanged || (GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER && GetUseSunlightShadowMap()))
			UpdateVisibleChunks(bIsShadowPass);
		if (!bIsShadowPass) blockTrace.Lap("visible");

		m_solidRenderTasks.clear();
		m_alphaTestRenderTasks.clear();
		m_alphaBlendRenderTasks.clear();
		m_reflectedWaterRenderTasks.clear();

		//fill render task
		Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
		float verticalOffset = GetVerticalOffset();
		if (!bIsShadowPass)
			ChunkVertexBuilderManager::GetInstance().UploadPendingChunksToDevice();
		if (!bIsShadowPass) blockTrace.Lap("chunkUpload");
		if (IsRenderBlocks())
		{
			// please note m_visibleChunks is already arranged in a spiral pattern around the eye.
			// hence the closer ones get updated sooner.

			m_nBufferRebuildCountThisTick = 0;

			CheckRebuildVisibleChunks(IsAsyncChunkMode(), bIsShadowPass);
			if ((m_terrainZigZagEnabled || m_blockBevelEnabled) && !bIsShadowPass && m_nBufferRebuildCountThisTick > 0)
				m_nextZigZagScan = {};
			ClearVisibleChunksToByteLimit(bIsShadowPass);
			if (!bIsShadowPass) blockTrace.Lap("rebuild");

#ifdef PRINT_CHUNK_LOG
			static int64 g_lastTime = GetTimeUS();
			int64 curTime = GetTimeUS();
			if (m_nBufferRebuildCountThisTick > 0)
			{
				OUTPUT_LOG("deltaTime: %d ms: chunk buffer update this tick %d\n", (int)(curTime - g_lastTime) / 1000, (int)m_nBufferRebuildCountThisTick);
			}
			g_lastTime = curTime;
#endif
			// While switching back, a few sections can still use the detail
			// encoding. Keep their material until the last visible one swaps.
			if (!m_realWorldCache)
			{
				for (auto* chunk : m_visibleChunks)
					chunk->FillRenderQueue(this, renderOfs, verticalOffset);
			}
			else
			{
				int faces = 0, pending = 0;
				for (auto* chunk : m_visibleChunks)
				{
					// A direct fallback to the standard renderer can bypass the
					// preset transition. Never give it a packed detail vertex.
					const int generated = chunk->RealWorldFaces();
					if (!generated || m_dwBlockRenderMethod == BLOCK_RENDER_FANCY_SHADER)
						chunk->FillRenderQueue(this, renderOfs, verticalOffset);
					faces += generated;
					if (chunk->DetailPending() && chunk->GetChunk()) ++pending;
				}
				m_drawRealWorld = faces != 0;
				if (!bIsShadowPass)
				{
					if (m_realWorldPending && !pending) m_nextSkyScan = {};
					m_realWorldFaces = faces;
					m_realWorldPending = pending;
				}
			}
		}

		//sort data
		if (!IsGroupByChunkBeforeTexture())
		{
			if (m_solidRenderTasks.size() > 0)
				sort(m_solidRenderTasks.begin(), m_solidRenderTasks.end(), CompareRenderOrder);
		}

		if (m_alphaTestRenderTasks.size() > 0)
			sort(m_alphaTestRenderTasks.begin(), m_alphaTestRenderTasks.end(), CompareRenderOrder);

		if (m_alphaBlendRenderTasks.size() > 0)
			sort(m_alphaBlendRenderTasks.begin(), m_alphaBlendRenderTasks.end(), CompareRenderOrder);

		if (m_reflectedWaterRenderTasks.size() > 0)
			sort(m_reflectedWaterRenderTasks.begin(), m_reflectedWaterRenderTasks.end(), CompareRenderOrder);
		if (!bIsShadowPass) blockTrace.Lap("renderTasks");
	}

	void BlockWorldClient::RenderShadowMap()
	{
		// only render shadow map for fancy shader mode.
		if ((GetBlockRenderMethod() != BLOCK_RENDER_FANCY_SHADER) ||
			!GetUseSunlightShadowMap())
			return;
		// prepare shadow pass
#ifdef _WIN32
		FrameStageTrace::Breakdown shadowTrace;
#endif
		PreRender(true);
#ifdef _WIN32
		shadowTrace.Lap("shadowCull");
#endif
		// make sure all shaders are replaced.
		PrepareAllRenderTargets(false);
#ifdef _WIN32
		shadowTrace.Lap("gbuffer");
#endif
		CGlobals::GetEffectManager()->SetAllEffectsTechnique(EffectManager::EFFECT_GEN_SHADOWMAP);

		if (m_alphaTestRenderTasks.size() == 0 && m_solidRenderTasks.size() == 0 && m_alphaBlendRenderTasks.size() == 0)
			return;

		if (m_block_effect_fancy == 0)
			return;
		m_block_effect_fancy->LoadAsset();

		const float fBlockSize = BlockCoordinates::Scene().BlockSize();
		Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
		float verticalOffset = GetVerticalOffset();

		Uint16x3 renderBlockOfs;
		renderBlockOfs.x = (uint16_t)(renderOfs.x / fBlockSize);
		renderBlockOfs.z = (uint16_t)(renderOfs.z / fBlockSize);

		Vector3 renderBlockOfs_remain;
		renderBlockOfs_remain.x = renderOfs.x - renderBlockOfs.x * fBlockSize;
		renderBlockOfs_remain.z = renderOfs.z - renderBlockOfs.z * fBlockSize;

		EffectManager* pEffectManager = CGlobals::GetEffectManager();
		auto pRenderDevice = CGlobals::GetRenderDevice();
		if (!pRenderDevice)
			return;

		IScene* pScene = CGlobals::GetEffectManager()->GetScene();
		CBaseCamera* pCamera = pScene->GetCurrentCamera();
		Matrix4 matViewProj;
		if (pCamera)
		{
			const Matrix4& pView = (CGlobals::GetEffectManager()->GetViewTransform());
			const Matrix4& pProj = (CGlobals::GetEffectManager()->GetProjTransform());
			matViewProj = (pView) * (pProj);
		}

		CEffectFile* pEffect = NULL;
		pEffectManager->BeginEffect(TECH_BLOCK_FANCY, &pEffect);
		if (pEffect != 0 && pEffect->begin(false))
		{
			VertexDeclarationPtr pVertexLayout = GetVertexLayout();
			pRenderDevice->SetVertexDeclaration(pVertexLayout);

			// turn off alpha blending to enable early-Z on modern graphic cards.
			pRenderDevice->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_ONE);
			pRenderDevice->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_ZERO);
			pRenderDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, FALSE);

			//////////////////////////////////////////////////////////////////////////
			// set the wave time parameter
			double time = CGlobals::GetGameTime();
			time = (int)(time * 1000) % 1000000;
			pEffect->setParameter(CEffectFile::k_ConstVector1, Vector4((float)time, 0.f, 0.f, 0.f).ptr());

			IndexBufferDevicePtr_type pIndexBuffer = GetIndexBuffer();
			pRenderDevice->SetIndices(pIndexBuffer);

			for (int nRenderPass = 0; nRenderPass <= BlockRenderPass_AlphaBlended; nRenderPass++)
			{
				std::vector<BlockRenderTask*>* pCurRenderQueue = GetRenderQueueByPass((BlockRenderPass)nRenderPass);

				VertexBufferDevicePtr_type pCurVB = nullptr;
				uint16_t curTemplateId = 0;
				int32_t curPass = -1;
				ERSVCULL culling = RSV_CULL_CCW;
				DeviceTexturePtr_type pCurTex0 = nullptr;
				Uint16x3 lastMinPos(0xffff, 0xffff, 0xffff);
				bool bHasLastMinPos = false;

				if (pCurRenderQueue->size() > 0)
				{
					for (uint32_t i = 0; i < pCurRenderQueue->size(); i++)
					{
						BlockRenderTask* pRenderTask = (*pCurRenderQueue)[i];
						BlockTemplate* pTempate = pRenderTask->GetTemplate();
						if (!pTempate || !pTempate->IsShadowCaster())
							continue;

						VertexBufferDevicePtr_type pVB = pRenderTask->GetVertexBuffer();

						if (pVB != pCurVB)
						{
							pRenderDevice->SetStreamSource(0, pVB, 0, sizeof(BlockVertexCompressed));
							pCurVB = pVB;
						}
						int32_t passId = 0;
						if (curTemplateId != pRenderTask->GetTemplateId())
						{
							curTemplateId = pRenderTask->GetTemplateId();

							if (curPass != passId)
							{
								if (curPass > -1)
									pEffect->EndPass();

								if (pEffect->BeginPass(passId))
								{
									curPass = passId;
									bHasLastMinPos = false;
								}
								else
								{
									curPass = -1;
									continue;
								}
							}

							// The shared caster shader alpha-tests its input. Opaque geometry covers
							// the whole face, including any translucent border in its color texture.
							TextureEntity* pTexEntity = nRenderPass == BlockRenderPass_Opaque
								? CGlobals::GetAssetManager()->GetDefaultTexture(0)
								: pTempate->GetTexture0(pRenderTask->GetUserData());
							if (pTexEntity && pTexEntity->GetTexture() != pCurTex0)
							{
								pCurTex0 = pTexEntity->GetTexture();
								pRenderDevice->SetTexture(0, pCurTex0);
							}

							// culling mode
							if (pTempate->GetBlockModel().IsDisableFaceCulling())
							{
								if (culling != RSV_CULL_NONE)
								{
									pRenderDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_NONE);
									culling = RSV_CULL_NONE;
								}
							}
							else if (nRenderPass != BlockRenderPass_Opaque && m_isUnderLiquid && pTempate->IsMatchAttribute(BlockTemplate::batt_liquid))
							{
								if (culling != RSV_CULL_CW)
								{
									pRenderDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CW);
									culling = RSV_CULL_CW;
								}
							}
							else
							{
								if (culling != RSV_CULL_CCW)
								{
									pRenderDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);
									culling = RSV_CULL_CCW;
								}
							}
						}

						Uint16x3& vMinPos = pRenderTask->GetMinBlockPos();
						if (!bHasLastMinPos || vMinPos.x != lastMinPos.x || vMinPos.y != lastMinPos.y || vMinPos.z != lastMinPos.z)
						{
							lastMinPos = vMinPos;
							bHasLastMinPos = true;

							Matrix4 vWorldMatrix(Matrix4::IDENTITY);
							vWorldMatrix._11 = vWorldMatrix._22 = vWorldMatrix._33 = fBlockSize;
							vWorldMatrix._41 = (vMinPos.x - renderBlockOfs.x) * fBlockSize - renderBlockOfs_remain.x;
							vWorldMatrix._42 = vMinPos.y * fBlockSize - renderOfs.y + verticalOffset;
							vWorldMatrix._43 = (vMinPos.z - renderBlockOfs.z) * fBlockSize - renderBlockOfs_remain.z;

							if (pEffect == m_block_effect_real.get())
							{
								// Use the same wind phase for the branch and its shadow.
								Vector4 origin(renderOfs.x + vWorldMatrix._41, renderOfs.y + vWorldMatrix._42,
									renderOfs.z + vWorldMatrix._43, fBlockSize);
								pEffect->setParameter(CEffectFile::k_worldPos, &origin);
							}
							vWorldMatrix = vWorldMatrix * matViewProj;

							pEffect->setMatrix(CEffectFile::k_worldViewProjMatrix, &vWorldMatrix);
						}

						pEffect->CommitChanges();

						pRenderDevice->DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, pRenderTask->GetVertexOfs(),
							pRenderTask->GetVertexCount(), pRenderTask->GetIndexOfs(), pRenderTask->GetPrimitiveCount());
					}
				}
				if (curPass > -1)
					pEffect->EndPass();

				pRenderDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);
			}
			// turn blending on again
			pRenderDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, TRUE);
			pRenderDevice->SetRenderState(ERenderState::SRCBLEND, RSV_BLEND_SRCALPHA);
			pRenderDevice->SetRenderState(ERenderState::DESTBLEND, RSV_BLEND_INVSRCALPHA);
			pEffect->end();
		}
	}

	void BlockWorldClient::Render(BlockRenderPass nRenderPass, std::vector<BlockRenderTask*>* pCurRenderQueue, int nRenderMethod)
	{
		RenderQueue(nRenderPass, pCurRenderQueue, nRenderMethod, false);
	}

	void BlockWorldClient::RenderQueue(BlockRenderPass nRenderPass, std::vector<BlockRenderTask*>* pCurRenderQueue, int nRenderMethod, bool glazing)
	{
		BlockRenderMethod dwRenderMethod = (nRenderMethod < 0) ? GetBlockRenderMethod() : (BlockRenderMethod)nRenderMethod;
		if (!pCurRenderQueue)
			pCurRenderQueue = GetRenderQueueByPass(nRenderPass);
		auto pDevice = CGlobals::GetRenderDevice();

		if (nRenderPass == BlockRenderPass_ReflectedWater)
		{
			m_hasWaterSceneDepth = false;
			auto* ocean = CGlobals::GetOceanManager();
			const bool needsOceanDepth = ocean && ocean->OceanEnabled() &&
				ocean->GetRenderTechnique() != COceanManager::OCEAN_TECH_CLOUD &&
				!ocean->IsUnderWater();
			if (dwRenderMethod == BLOCK_RENDER_FANCY_SHADER && m_waterDepthEnabled && m_render_target_depth_tex &&
				(!pCurRenderQueue->empty() || needsOceanDepth))
			{
				// Preserve opaque depth once, before block water and global ocean replace it.
				if (!m_waterSceneDepth)
					m_waterSceneDepth = CGlobals::GetAssetManager()->LoadTexture("_WaterSceneDepth_R32F", "_WaterSceneDepth_R32F", TextureEntity::RenderTarget);
				if (m_waterSceneDepth && pDevice)
				{
					m_waterSceneDepth->LoadAsset();
					auto* dst = m_waterSceneDepth->GetRHIRenderTarget();
					auto* src = m_render_target_depth_tex->GetRHIRenderTarget();
					m_hasWaterSceneDepth = src && dst && pDevice->BlitRenderTarget(src, dst, nullptr, nullptr, false);
				}
			}
		}
		if (!m_isInWorld)
			return;

		if (pCurRenderQueue->size() > 0)
		{
			const float fBlockSize = BlockCoordinates::Scene().BlockSize();
			Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
			float verticalOffset = GetVerticalOffset();

			Uint16x3 renderBlockOfs;
			renderBlockOfs.x = (uint16_t)(renderOfs.x / fBlockSize);
			renderBlockOfs.z = (uint16_t)(renderOfs.z / fBlockSize);

			Vector3 renderBlockOfs_remain;
			renderBlockOfs_remain.x = renderOfs.x - renderBlockOfs.x * fBlockSize;
			renderBlockOfs_remain.z = renderOfs.z - renderBlockOfs.z * fBlockSize;

			EffectManager* pEffectManager = CGlobals::GetEffectManager();

			CEffectFile* pEffect = NULL;
			if (dwRenderMethod == BLOCK_RENDER_FANCY_SHADER)
			{
				if (glazing)
				{
					pEffectManager->BeginEffect(TECH_BLOCK_FANCY, &pEffect);
					if (!pEffect || pEffect != m_block_effect_real.get()) return;
				}
				else if (nRenderPass != BlockRenderPass_AlphaBlended)
				{
					if (!PrepareAllRenderTargets())
					{
						// try a lower shader other than fancy
						SetBlockRenderMethod(BLOCK_RENDER_FAST_SHADER);
						return;
					}

					pEffectManager->BeginEffect(TECH_BLOCK_FANCY, &pEffect);
					if (pEffect == 0)
					{
						// try a lower shader other than fancy ;
						SetBlockRenderMethod(BLOCK_RENDER_FAST_SHADER);
						return;
					}
				}
				else
				{
					// use ordinary shader for alpha blended blocks.
					pEffectManager->BeginEffect(TECH_BLOCK, &pEffect);
				}
			}
			else if (dwRenderMethod == BLOCK_RENDER_FAST_SHADER || dwRenderMethod == BLOCK_RENDER_FIXED_FUNCTION)
			{
				pEffectManager->BeginEffect(TECH_BLOCK, &pEffect);
			}

			const bool bAlphaPass = (nRenderPass == BlockRenderPass_AlphaBlended || nRenderPass == BlockRenderPass_ReflectedWater);
			const bool bPremulAlphaPass = bAlphaPass && !(dwRenderMethod == BLOCK_RENDER_FANCY_SHADER && nRenderPass != BlockRenderPass_AlphaBlended);
			DWORD oldSepAlphaBlend = FALSE;
			DWORD oldSrcBlendAlpha = D3DBLEND_SRCALPHA;
			DWORD oldDestBlendAlpha = D3DBLEND_INVSRCALPHA;
			DWORD oldBlendOpAlpha = D3DBLENDOP_ADD;
			if (bAlphaPass)
			{
				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_SRCALPHA);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_INVSRCALPHA);
				if (bPremulAlphaPass)
				{
					oldSepAlphaBlend = pDevice->GetRenderState(ERenderState::SEPARATEALPHABLENDENABLE);
					oldSrcBlendAlpha = pDevice->GetRenderState(ERenderState::SRCBLENDALPHA);
					oldDestBlendAlpha = pDevice->GetRenderState(ERenderState::DESTBLENDALPHA);
					oldBlendOpAlpha = pDevice->GetRenderState(ERenderState::BLENDOPALPHA);
					pDevice->SetRenderState(ERenderState::SEPARATEALPHABLENDENABLE, TRUE);
					pDevice->SetRenderState(ERenderState::SRCBLENDALPHA, D3DBLEND_ONE);
					pDevice->SetRenderState(ERenderState::DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
					pDevice->SetRenderState(ERenderState::BLENDOPALPHA, D3DBLENDOP_ADD);
				}
			}
			else
			{
				if (nRenderPass == BlockRenderPass_AlphaTest)
					CGlobals::GetRenderDevice()->SetSamplerState(0, ESamplerStateType::MIPFILTER, D3DTEXF_NONE);

				// turn off alpha blending to enable early-Z on modern graphic cards.
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ZERO);
				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, FALSE);
			}

			if (pEffect == 0)
			{
				// All ParaRHI backends render through programmable shaders (TECH_BLOCK).
			}
			else if (pEffect != 0 && pEffect->begin(false))
			{
				VertexDeclarationPtr pVertexLayout = GetVertexLayout();
				CGlobals::GetRenderDevice()->SetVertexDeclaration(pVertexLayout);

				// set the wave time parameter
				double time = CGlobals::GetGameTime();
				// in case it loses accuracy, we will subtract integer number of 2*PI from time
				// time -= ((int)(time / (2*MATH_PI)))*(2*MATH_PI);
				time = (int)(time * 1000) % 1000000;
				Vector4 v4((float)time, 0.f, 0.f, 0.f);
				// The forward shader uses w to skip foliage motion and specular glints at level 0.
				if (dwRenderMethod == BLOCK_RENDER_FIXED_FUNCTION)
					v4.w = 1.f;
				const bool bFancyEffect = (dwRenderMethod == BLOCK_RENDER_FANCY_SHADER && nRenderPass != BlockRenderPass_AlphaBlended);
				const bool bWetGlassActive = bFancyEffect && IsBlockWetGlassActive(pEffect);
				const bool writeSurfaceCodes = bFancyEffect && nRenderPass == BlockRenderPass_Opaque;
				const bool detailPass = bFancyEffect && pEffect == m_block_effect_real.get();
				const bool detailMaterial = writeSurfaceCodes && detailPass;
				// The transparent pass reserves y for rain and wind.
				// Authored materials keep their finish in the paper and handmade looks.
				const float wear = m_blockEffectLook ? 0.f : .01f * m_realWorldWear;
				if (detailMaterial) v4.y = wear;
				else if (detailPass) v4.z = wear;
				if (glazing || (detailPass && nRenderPass == BlockRenderPass_AlphaTest))
				{
					auto& light = CGlobals::GetScene()->GetSunLight();
					Vector3 sun = -light.GetSunDirection();
					Vector4 daylight(sun.x, sun.y, sun.z, (std::max)(0.f, 1.f - fabsf(light.GetTimeOfDaySTD()) * 2.f));
					if (glazing)
					{
						v4 = daylight;
						pDevice->SetRenderState(ERenderState::ZWRITEENABLE, FALSE);
					}
					else pEffect->setParameter(CEffectFile::k_sunVector, &daylight);
				}
				pEffect->setParameter(CEffectFile::k_ConstVector1, v4.ptr());
				float textureWidth = 0.f, layout = 0.f, neighborWidth = 0.f, citySlot = 0.f;
				TextureEntity* groundNeighbor = nullptr;
				int32_t finishCode = 0;
				int32_t curSurfaceCode = 0;

				IndexBufferDevicePtr_type pIndexBuffer = GetIndexBuffer();
				CGlobals::GetRenderDevice()->SetIndices(pIndexBuffer);

				VertexBufferDevicePtr_type pCurVB = 0;
				uint16_t curTemplateId = 0;
				int32 curMaterialId = -1;
				int32 lastMaterialId = -1;
				int32_t curPass = -1;
				int8_t curHasNormal = -1;
				ERSVCULL culling = RSV_CULL_CCW;
				DeviceTexturePtr_type pCurTex0 = 0;
				DeviceTexturePtr_type pCurTex1 = 0;
				DeviceTexturePtr_type pCurTex2 = 0;

				EffectManager* pEffectManager = CGlobals::GetEffectManager();
				IScene* pScene = pEffectManager->GetScene();
				CBaseCamera* pCamera = pScene->GetCurrentCamera();
				Matrix4 matView(Matrix4::IDENTITY);
				Matrix4 matViewProj(Matrix4::IDENTITY);
				if (pCamera)
				{
					matView = pEffectManager->GetViewTransform();
					const Matrix4& pProj = pEffectManager->GetProjTransform();
					matViewProj = matView * pProj;
				}
				if (!bFancyEffect)
				{
#ifndef EMSCRIPTEN_SINGLE_THREAD
					// Standard blocks apply fog during geometry submission, before the live terrain pass.
					// Match the automatic range in FancyPostProcessing without changing authored scene fog.
					if (dwRenderMethod == BLOCK_RENDER_FAST_SHADER && nRenderMethod < 0 && m_pMultiFrameRenderer &&
						pScene == CGlobals::GetScene() && CGlobals::GetScene()->IsRenderSky() &&
						!CGlobals::GetSceneState()->m_bSkipSky && GetDistantTerrainCache().GetStats().draws > 0)
					{
						const float radius = GetRenderDist() * fBlockSize;
						const float farDistance = m_pMultiFrameRenderer->GetLiveTerrainDistance() * fBlockSize;
						const float start = pScene->GetFogStart();
						if (radius > 0.f && farDistance > radius && std::abs(pScene->GetFogEnd() - radius) < 0.01f &&
							std::abs(start - (std::max)(radius * 0.5f, radius - 40.f)) < 0.01f)
						{
							const float finish = (std::min)(farDistance, 4.f * radius);
							const float fade = (std::max)(start, finish * 0.5f);
							Vector4 fog(fade, finish - fade, pScene->GetFogDensity(), 1.f);
							pEffect->setParameter(CEffectFile::k_fogParameters, &fog);
						}
					}
#endif
					Vector3 vDir = -CGlobals::GetScene()->GetSunLight().GetSunDirection();
					Vector4 vDir_(vDir.x, vDir.y, vDir.z, 1.0f);
					pEffect->setParameter(CEffectFile::k_sunVector, &vDir_);
					if (pEffect->isParameterUsed(CEffectFile::k_cameraPos))
					{
						const Vector3 vEye = pCamera ? pCamera->GetRenderEyePosition() : renderOfs;
						Vector4 vEye4(vEye.x, vEye.y, vEye.z, 1.0f);
						pEffect->setParameter(CEffectFile::k_cameraPos, &vEye4);
					}
				}

				/** block light params and sun intensity*/
				Vector4 vLightParams(m_vBlockLightColor.r, m_vBlockLightColor.g, m_vBlockLightColor.b, m_sunIntensity);
				if (glazing)
				{
					// The separate window pass has no emissive layer. Reuse
					// the rain system's live 64 x 64 roof heights for its sky
					// occlusion, including buildings behind the camera.
					vLightParams = Vector4(0,0,0,0);
					if ((m_realWorldMode & RealWorld::High) && UpdateRainHeightMap().w > 0.f)
						vLightParams = Vector4(float(m_rainOrigin.x), BlockConfig::MinBlockY + verticalOffset/fBlockSize,
							float(m_rainOrigin.z), 1.f);
				}
				pEffect->setParameter(CEffectFile::k_ConstVector0, (const void*)(&vLightParams));
				Uint16x3 lastMinPos(0xffff, 0xffff, 0xffff);
				bool bHasLastMinPos = false;
				const bool bUsingShadowMap = pEffectManager->IsUsingShadowMap();
				const Matrix4* pTexViewProj = bUsingShadowMap ? pEffectManager->GetTexViewProjMatrix() : nullptr;

				for (uint32_t i = 0; i < pCurRenderQueue->size(); i++)
				{
					BlockRenderTask* pRenderTask = (*pCurRenderQueue)[i];
					VertexBufferDevicePtr_type pVB = pRenderTask->GetVertexBuffer();
					if (pVB != pCurVB)
					{
						pDevice->SetStreamSource(0, pVB, 0, sizeof(BlockVertexCompressed));
						pCurVB = pVB;
					}
					int32_t passId;
					BlockTemplate* pTemplate = pRenderTask->GetTemplate();
					if (curTemplateId != pRenderTask->GetTemplateId() || curMaterialId != pRenderTask->GetMaterialId())
					{
						curTemplateId = pRenderTask->GetTemplateId();
						curMaterialId = pRenderTask->GetMaterialId();
						if (detailMaterial)
						{
							// Classify layouts once per template. Preserve native UVs
							// on custom materials, tiled blocks and special layouts.
							layout = 0.f;
							citySlot = 0.f;
							if (curMaterialId <= 0 && !pTemplate->IsMatchAttribute(
								BlockTemplate::batt_pos_tiling | BlockTemplate::batt_random_tiling |
								BlockTemplate::batt_fourSideTex | BlockTemplate::batt_sixSideTex))
								layout = pTemplate->IsMatchAttribute(BlockTemplate::batt_threeSideTex) ? -1.f : 1.f;
							// Share the existing pack across a mixed shoreline. Never
							// trigger a load for a neighbor, or displace a second layer.
							groundNeighbor = nullptr;
							neighborWidth = 0.f;
							const auto kind = RealWorld::classify(curTemplateId);
							if (layout && (kind == RealWorld::Grass || kind == RealWorld::Sand || curTemplateId == 160) &&
								!pTemplate->GetTexture1() && !pTemplate->GetNormalMap())
							{
								const bool grass = kind != RealWorld::Grass;
								auto other = GetBlockTemplate(grass ? 62 : 51);
								if (other && other->IsMatchAttribute(BlockTemplate::batt_threeSideTex) == grass &&
									!other->IsMatchAttribute(BlockTemplate::batt_pos_tiling | BlockTemplate::batt_random_tiling |
										BlockTemplate::batt_fourSideTex | BlockTemplate::batt_sixSideTex))
								{
									auto tex = other->GetTexture0(0);
									// IsLoaded() itself calls GetTexture() and can start a load.
									auto gpu = tex && tex->IsInitialized() && !tex->IsLocked() ? tex->GetTexture() : nullptr;
									if (gpu && gpu->GetWidth() == gpu->GetHeight() && gpu->GetWidth() >= 8 && gpu->GetWidth() <= 128)
									{
										groundNeighbor = tex;
										neighborWidth = float(gpu->GetWidth());
									}
								}
							}
						}
						else if (detailPass)
						{
							// Search for pigment through transparent pixels only on
							// standalone sprites. Never cross into another atlas tile.
							float single = curMaterialId <= 0 && !pTemplate->IsMatchAttribute(
								BlockTemplate::batt_pos_tiling | BlockTemplate::batt_random_tiling | BlockTemplate::batt_threeSideTex |
								BlockTemplate::batt_fourSideTex | BlockTemplate::batt_sixSideTex) ? 1.f : 0.f;
							if (v4.w != single)
							{
								v4.w = single;
								pEffect->setParameter(CEffectFile::k_ConstVector1, v4.ptr());
							}
						}
						// Reuse the MRT terrain byte on non-terrain blocks. Keep custom
						// materials in charge of their own finish (mrt_blocks.fx).
						finishCode = 0;
						if (writeSurfaceCodes && curMaterialId <= 0 && pTemplate->GetCategoryID() == 0)
						{
							switch (curTemplateId)
							{
							case 81: case 138: case 139: case 140: // planks
							case 98: case 126: case 99: case 128:  // logs
							case 160: case 183: case 184: case 185: // slabs
							case 112: case 172: case 173: case 188: // stairs
								finishCode = 248;
								break;
							case 143: finishCode = 249; break; // iron
							case 142: finishCode = 250; break; // gold
							}
						}
						if (glazing)
							passId = 8; // opt-in window pass in mrt_blocks.fx
						else if (curMaterialId > 0) {
							if (bFancyEffect)
							{
								passId = g_materialFancyPass;
							}
							else
							{
								passId = g_materialPass;
							}
						}
						else if (pTemplate->IsMatchAttribute(BlockTemplate::batt_twoTexture))
							passId = g_twoTexPass;
						else if (nRenderPass == BlockRenderPass_AlphaTest)
						{
							const uint16_t id = pTemplate->GetID();
							passId = (bWetGlassActive && (id == 95 || id == 73)) ? g_wetGlassBlockPass : g_transparentBlockPass;
						}
						else if (nRenderPass == BlockRenderPass_AlphaBlended || nRenderPass == BlockRenderPass_ReflectedWater)
						{
							passId = g_TexPass;
							if (pTemplate->GetCategoryID() == 8 && bFancyEffect)
							{
								passId = g_waterBlockPass;
							}
						}
						else if (pTemplate->GetNormalMap() && bFancyEffect)
						{
							passId = g_bumpyBlockPass;
						}
						else
							passId = g_TexPass;

						if (curPass != passId)
						{
							if (curPass > -1)
								pEffect->EndPass();

							bool bPassStarted = pEffect->BeginPass(passId);
							if (!bPassStarted && passId == g_wetGlassBlockPass)
							{
								passId = g_transparentBlockPass;
								bPassStarted = pEffect->BeginPass(passId);
							}
							if (bPassStarted)
							{
								curPass = passId;
								bHasLastMinPos = false;
								curSurfaceCode = -1;
								curHasNormal = -1;

								pCurTex0 = 0;
#ifdef __EMSCRIPTEN__
								// Streaming can leave the first block texture unavailable. Do not
								// sample the color attachment left in slot 0 by the previous pass.
								pDevice->SetTexture(0, nullptr);
#endif
								pCurTex1 = 0;
								pCurTex2 = 0;
								lastMaterialId = -1;
								// pEffect->setMatrix(CEffectFile::k_viewProjMatrix, &matViewProj);
								// pDevice->SetVertexShaderConstantF(0,&matViewProj._11,4);
							}
							else
							{
								curPass = -1;
								continue;
							}
						}

						// use linear filtering and wrap addressing for block material diffuse texture
						if (lastMaterialId != curMaterialId)
						{
							if (lastMaterialId <= 0 && curMaterialId > 0)
							{
								pEffectManager->SetSamplerState(0, ESamplerStateType::MINFILTER, D3DTEXF_LINEAR, true);
								pEffectManager->SetSamplerState(0, ESamplerStateType::MAGFILTER, D3DTEXF_LINEAR, true);
								pEffectManager->SetSamplerState(0, ESamplerStateType::ADDRESSU, D3DTADDRESS_WRAP, true);
								pEffectManager->SetSamplerState(0, ESamplerStateType::ADDRESSV, D3DTADDRESS_WRAP, true);
							}
							else if (lastMaterialId > 0 && curMaterialId <= 0)
							{
								pEffectManager->SetSamplerState(0, ESamplerStateType::MINFILTER, D3DTEXF_POINT, true);
								pEffectManager->SetSamplerState(0, ESamplerStateType::MAGFILTER, D3DTEXF_POINT, true);
							}
							lastMaterialId = curMaterialId;
						}
						
						if (curMaterialId > 0)
						{
							TextureEntity* defaultTex = CGlobals::GetAssetManager()->GetDefaultTexture(0);
							CBlockMaterial* material = CGlobals::GetBlockMaterialManager()->GetBlockMaterialByID(curMaterialId);
							CParameterBlock* paramBlock = material ? material->GetParamBlock() : nullptr;
							if (paramBlock)
							{
								CParameter* materialUV = paramBlock->GetParameter("MaterialUV");
								if (materialUV) pEffect->setParameter(CEffectFile::k_material_uv, materialUV->GetRawData(), materialUV->GetRawDataLength());
								CParameter* baseColor = paramBlock->GetParameter("BaseColor");
								if (baseColor) pEffect->setParameter(CEffectFile::k_material_base_color, baseColor->GetRawData(), baseColor->GetRawDataLength());
								CParameter* metallic = paramBlock->GetParameter("Metallic");
								if (metallic) pEffect->setParameter(CEffectFile::k_material_metallic, metallic->GetRawData(), metallic->GetRawDataLength());
								CParameter* specular = paramBlock->GetParameter("Specular");
								if (specular) pEffect->setParameter(CEffectFile::k_material_specular, specular->GetRawData(), specular->GetRawDataLength());
								CParameter* roughness = paramBlock->GetParameter("Roughness");
								if (roughness) pEffect->setParameter(CEffectFile::k_material_roughness, roughness->GetRawData(), roughness->GetRawDataLength());
								CParameter* emissiveColor = paramBlock->GetParameter("EmissiveColor");
								if (emissiveColor) pEffect->setParameter(CEffectFile::k_material_emissive_color, emissiveColor->GetRawData(), emissiveColor->GetRawDataLength());
								CParameter* opacity = paramBlock->GetParameter("Opacity");
								if (opacity) pEffect->setParameter(CEffectFile::k_material_opacity, opacity->GetRawData(), opacity->GetRawDataLength());


								bool bHasDiffuseTex = false;
								const std::string& sDiffuseFile = material->GetTexturePath(CBlockMaterial::TextureChannel::Diffuse);
								if (detailMaterial) citySlot = (float)RealWorld::cityMaterial(curMaterialId, sDiffuseFile);
								if (!sDiffuseFile.empty())
								{
									auto tex = CGlobals::GetAssetManager()->GetTexture(sDiffuseFile);
									if(tex == NULL)
										tex = CGlobals::GetAssetManager()->LoadTexture(sDiffuseFile, sDiffuseFile);
									if (tex)
									{
										auto curTex = tex->GetTexture();
										if (curTex != nullptr)
										{
											bHasDiffuseTex = true;
											if (pCurTex0 != curTex)
											{
												pCurTex0 = curTex;
												pEffect->setTexture(0, tex);
											}
										}
									}
								}
								if(!bHasDiffuseTex && defaultTex)
								{
									// always use a white texture instead of setting a conditional boolean in shader, since 99% cases, there is a diffuse texture. 
									auto curTex = defaultTex->GetTexture();
									if (curTex != nullptr && pCurTex0 != curTex)
									{
										pCurTex0 = curTex;
										pEffect->setTexture(0, defaultTex);
									}
								}

								bool bHasNormalTex = false;
								const std::string& sNormalFile = material->GetTexturePath(CBlockMaterial::TextureChannel::Normal);
								if (!sNormalFile.empty())
								{
									auto tex = CGlobals::GetAssetManager()->GetTexture(sNormalFile);
									if (tex == NULL)
										tex = CGlobals::GetAssetManager()->LoadTexture(sNormalFile, sNormalFile);
									if (tex)
									{
										auto curTex = tex->GetTexture();
										if (curTex != nullptr)
										{
											bHasNormalTex = true;
											if (dwRenderMethod == BLOCK_RENDER_FANCY_SHADER && pCurTex2 != curTex)
											{
												pCurTex2 = curTex;
												pEffect->setTexture(2, tex);
											}
										}
									}
								}
								// A leather or concrete normal map changes surface orientation independently of metalness.
								const bool independentNormal = pEffect->isParameterUsed(CEffectFile::k_material_has_normal);
								const int8_t hasNormalFlag = bHasNormalTex ? 1 : 0;
								if (independentNormal && curHasNormal != hasNormalFlag)
								{
									curHasNormal = hasNormalFlag;
									pEffect->setFloat(CEffectFile::k_material_has_normal, bHasNormalTex ? 1.f : 0.f);
								}
								if (!bHasNormalTex)
								{
									if (!independentNormal)
									{
										float zeroMetallic = 0.f;
										pEffect->setParameter(CEffectFile::k_material_metallic, &zeroMetallic, sizeof(float));
									}
									if (bFancyEffect && defaultTex)
									{
										auto curTex = defaultTex->GetTexture();
										if (curTex != nullptr && pCurTex2 != curTex)
										{
											pCurTex2 = curTex;
											pEffect->setTexture(2, defaultTex);
										}
									}
								}

								bool bHasEmissiveTex = false;
								const std::string& sEmissiveFile = material->GetTexturePath(CBlockMaterial::TextureChannel::Emissive);
								if (!sEmissiveFile.empty())
								{
									auto tex = CGlobals::GetAssetManager()->GetTexture(sEmissiveFile);
									if (tex == NULL)
										tex = CGlobals::GetAssetManager()->LoadTexture(sEmissiveFile, sEmissiveFile);
									if (tex)
									{
										auto curTex = tex->GetTexture();
										if (curTex != nullptr)
										{
											bHasEmissiveTex = true;
											if (pCurTex1 != curTex)
											{
												pCurTex1 = curTex;
												pEffect->setTexture(1, tex);
											}
										}
									}
								}
								if (!bHasEmissiveTex)
								{
									LinearColor zeroEmissive(0.f, 0.f, 0.f, 0.f);
									pEffect->setParameter(CEffectFile::k_material_emissive_color, &zeroEmissive, sizeof(LinearColor));
									if (defaultTex)
									{
										auto curTex = defaultTex->GetTexture();
										if (curTex != nullptr && pCurTex1 != curTex)
										{
											pCurTex1 = curTex;
											pEffect->setTexture(1, defaultTex);
										}
									}
								}
							}
							else if (defaultTex)
							{
								auto curTex = defaultTex->GetTexture();
								if (curTex != nullptr && pCurTex0 != curTex)
								{
									pCurTex0 = curTex;
									pEffect->setTexture(0, defaultTex);
								}
								if (pEffect->isParameterUsed(CEffectFile::k_material_has_normal) && curHasNormal != 0)
								{
									curHasNormal = 0;
									pEffect->setFloat(CEffectFile::k_material_has_normal, 0.f);
								}
								float zeroMetallic = 0.0f;
								pEffect->setParameter(CEffectFile::k_material_metallic, &zeroMetallic, sizeof(float));
								LinearColor zeroEmissive(0.f, 0.f, 0.f, 0.f);
								pEffect->setParameter(CEffectFile::k_material_emissive_color, &zeroEmissive, sizeof(LinearColor));
							}
						}
	
						// culling mode
						if (pTemplate->GetBlockModel().IsDisableFaceCulling())
						{
							if (culling != RSV_CULL_NONE)
							{
								pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_NONE);
								culling = RSV_CULL_NONE;
							}
						}
						else if (nRenderPass != BlockRenderPass_Opaque && m_isUnderLiquid && pRenderTask->GetTemplate()->IsMatchAttribute(BlockTemplate::batt_liquid))
						{
							if (culling != RSV_CULL_CW)
							{
								pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CW);
								culling = RSV_CULL_CW;
							}
						}
						else
						{
							if (culling != RSV_CULL_CCW)
							{
								pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);
								culling = RSV_CULL_CCW;
							}
						}
					}

					if (curMaterialId <= 0)
					{
						// use block's internal material
						TextureEntity* pTexEntity = pTemplate->GetTexture0(pRenderTask->GetUserData());
						if (pTexEntity)
						{
							auto curTex = pTexEntity->GetTexture();
							if (curTex != nullptr && curTex != pCurTex0)
							{
								pCurTex0 = curTex;
								pEffect->setTexture(0, pTexEntity);
								if (detailMaterial)
									textureWidth = curTex->GetWidth() == curTex->GetHeight() ? float(curTex->GetWidth()) : 0.f;
							}
						}

						pTexEntity = glazing ? m_rainHeights.get() : (groundNeighbor ? groundNeighbor : pTemplate->GetTexture1());
						if (pTexEntity)
						{
							auto curTex = pTexEntity->GetTexture();
							if (curTex != nullptr && curTex != pCurTex1)
							{
								pCurTex1 = curTex;
								pEffect->setTexture(1, pTexEntity);
							}
						}

						pTexEntity = pTemplate->GetNormalMap();
						if (pTexEntity)
						{
							auto curTex = pTexEntity->GetTexture();
							if (curTex != nullptr && curTex != pCurTex2)
							{
								pCurTex2 = curTex;
								if (dwRenderMethod == BLOCK_RENDER_FANCY_SHADER) {
									pEffect->setTexture(2, pTexEntity);
								}
							}
						}
					}

					Uint16x3& vMinPos = pRenderTask->GetMinBlockPos();
					if (!bHasLastMinPos || vMinPos.x != lastMinPos.x || vMinPos.y != lastMinPos.y || vMinPos.z != lastMinPos.z)
					{
						lastMinPos = vMinPos;
						bHasLastMinPos = true;

						Matrix4 vWorldMatrix(Matrix4::IDENTITY);
						vWorldMatrix._11 = vWorldMatrix._22 = vWorldMatrix._33 = fBlockSize;
						vWorldMatrix._41 = (vMinPos.x - renderBlockOfs.x) * fBlockSize - renderBlockOfs_remain.x;
						vWorldMatrix._42 = vMinPos.y * fBlockSize - renderOfs.y + verticalOffset;
						vWorldMatrix._43 = (vMinPos.z - renderBlockOfs.z) * fBlockSize - renderBlockOfs_remain.z;

						Matrix4 mWorldViewProj = vWorldMatrix * matViewProj;
						pEffect->setMatrix(CEffectFile::k_worldViewProjMatrix, &mWorldViewProj);
						if (pEffect->isMatrixUsed(CEffectFile::k_worldViewMatrix))
						{
							Matrix4 mWorldView;
							ParaMatrixMultiply(&mWorldView, &vWorldMatrix, &matView);
							pEffect->setMatrix(CEffectFile::k_worldViewMatrix, &mWorldView);
						}
						if (pTexViewProj && pEffect->isMatrixUsed(CEffectFile::k_TexWorldViewProjMatrix))
						{
							Matrix4 mTex;
							ParaMatrixMultiply(&mTex, &vWorldMatrix, pTexViewProj);
							pEffect->setMatrix(CEffectFile::k_TexWorldViewProjMatrix, &mTex);
						}
						Vector4 vWorldPos(
							renderOfs.x + vWorldMatrix._41,
							renderOfs.y + vWorldMatrix._42,
							renderOfs.z + vWorldMatrix._43,
							fBlockSize);
						pEffect->setParameter(CEffectFile::k_worldPos, &vWorldPos);
					}

					if (writeSurfaceCodes)
					{
						const int32_t blendCode = finishCode || !m_terrainZigZagEnabled ? finishCode :
							ComputeTerrainZigZagBlendCode(pTemplate, curMaterialId, pRenderTask->GetUserData());
						// Negative z is private to the procedural opaque pass.
						const float surfaceLayout = detailMaterial ? (citySlot > 0.f ? citySlot : layout * textureWidth) : 0.f;
						if (blendCode != curSurfaceCode || (detailMaterial && (v4.w != surfaceLayout ||
							(neighborWidth > 0.f ? v4.z != -neighborWidth : v4.z < 0.f))))
						{
							curSurfaceCode = blendCode;
							v4.z = neighborWidth > 0.f ? -neighborWidth : (float)blendCode / 255.0f;
							v4.w = surfaceLayout;
							pEffect->setParameter(CEffectFile::k_ConstVector1, v4.ptr());
						}
					}

					pEffect->CommitChanges();

					pDevice->DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, pRenderTask->GetVertexOfs(),
						pRenderTask->GetVertexCount(), pRenderTask->GetIndexOfs(), pRenderTask->GetPrimitiveCount());
				}

				if (curPass > -1)
					pEffect->EndPass();

				if (lastMaterialId > 0)
				{
					pEffectManager->SetSamplerState(0, ESamplerStateType::MINFILTER, D3DTEXF_POINT, true);
					pEffectManager->SetSamplerState(0, ESamplerStateType::MAGFILTER, D3DTEXF_POINT, true);
				}

				pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);

				if (dwRenderMethod == BLOCK_RENDER_FANCY_SHADER)
				{
					// disable render target again
				}

				pEffect->end();
				if (glazing) pDevice->SetRenderState(ERenderState::ZWRITEENABLE, TRUE);
				if (pCurVB != 0)
				{
					// unbind buffer if any, this fixed a crash bug with OpenGL multi-frame renderer
					// where the same stream source is used both in multi-frame renderer and main renderer.
					CGlobals::GetRenderDevice()->SetStreamSource(0, 0, 0, 0);
				}
			}

			if (bPremulAlphaPass)
			{
				pDevice->SetRenderState(ERenderState::SEPARATEALPHABLENDENABLE, oldSepAlphaBlend);
				pDevice->SetRenderState(ERenderState::SRCBLENDALPHA, oldSrcBlendAlpha);
				pDevice->SetRenderState(ERenderState::DESTBLENDALPHA, oldDestBlendAlpha);
				pDevice->SetRenderState(ERenderState::BLENDOPALPHA, oldBlendOpAlpha);
			}
			if (nRenderPass != BlockRenderPass_AlphaBlended)
			{
				if (nRenderPass == BlockRenderPass_AlphaTest)
					CGlobals::GetRenderDevice()->SetSamplerState(0, ESamplerStateType::MIPFILTER, D3DTEXF_LINEAR);
				// turn blending on again
				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_SRCALPHA);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_INVSRCALPHA);
			}
		}
		if (nRenderPass == BlockRenderPass_AlphaBlended)
		{
			if (dwRenderMethod != BLOCK_RENDER_FANCY_SHADER)
			{
				RenderDynamicBlocks();
			}
		}
	}

	void BlockWorldClient::RenderWireFrameBlock(int nSelectionIndex, float fScaling, LinearColor* pLineColor)
	{
		auto& selectedBlocks = m_selectedBlockMap[nSelectionIndex];
		auto& selectedBlockMap = selectedBlocks.m_blocks;

		if (selectedBlockMap.size() == 0)
			return;

		SceneState* sceneState = CGlobals::GetSceneState();
		IBatchedElementDraw* pBatchedElementDraw = sceneState->GetBatchedElementDrawer();
		if (pBatchedElementDraw == 0)
			return;

		Vector3 pVecBounds[8];
		int nNumVertices;

		const float fBlockSize = BlockCoordinates::Scene().BlockSize();
		Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
		float verticalOffset = GetVerticalOffset();

		int32_t renderBlockOfs_x = (int32_t)(renderOfs.x / fBlockSize);
		int32_t renderBlockOfs_y = (int32_t)(renderOfs.y / fBlockSize);
		int32_t renderBlockOfs_z = (int32_t)(renderOfs.z / fBlockSize);

		Vector3 renderBlockOfs_remain;
		renderBlockOfs_remain.x = renderOfs.x - renderBlockOfs_x * fBlockSize;
		renderBlockOfs_remain.y = renderOfs.y - renderBlockOfs_y * fBlockSize;
		renderBlockOfs_remain.z = renderOfs.z - renderBlockOfs_z * fBlockSize;

		// scale the block a little to avoid z fighting.
		float fScaledBlockSize = BlockCoordinates::Scene().BlockSize() * fScaling;

		if (pBatchedElementDraw)
		{
			PARAVECTOR4 color(0.2f, 0.2f, 0.2f, 0.7f);

			if (pLineColor)
			{
				color = *((PARAVECTOR4*)pLineColor);
			}
			const float fLineWidth = -2.f;

			auto itEnd = selectedBlockMap.end();
			for (auto itCur = selectedBlockMap.begin(); itCur != itEnd; itCur++)
			{
				uint16_t x, z;
				int16_t y;
				FromBlockSparseIndex((*itCur).first, x, y, z);

				BlockTemplate* pBlockTemplate = GetBlockTemplate(x, y, z);
				if (pBlockTemplate == 0)
					pBlockTemplate = GetBlockTemplate(1);
				if (pBlockTemplate)
				{
					int nLenCount = 12;
					CShapeAABB aabb;
					pBlockTemplate->GetAABB(this, x, y, z, &aabb);

					Vector3 vOffset((x - renderBlockOfs_x) * fBlockSize, (y - renderBlockOfs_y) * fBlockSize + verticalOffset, (z - renderBlockOfs_z) * fBlockSize);
					vOffset -= renderBlockOfs_remain;

					aabb.GetCenter() += vOffset;
					aabb.GetExtents() *= fScaling;

					BlockModel::GetBoundingBoxVertices(aabb, pVecBounds, &nNumVertices);
					{
						static const int pIndexBuffer[] = {
							0, 1, 2, 3, 0,	// bottom
							4, 5, 6, 7, 4,	// top
							5, 1, 6, 2, 3, 7, // sides
						};

						Vector3 pVertexList[16];
						for (int i = 0; i < 16; i++)
						{
							pVertexList[i] = pVecBounds[pIndexBuffer[i]];
						}

						pBatchedElementDraw->AddThickLines((PARAVECTOR3*)pVertexList, 10, color, fLineWidth);
						pBatchedElementDraw->AddThickLines((PARAVECTOR3*)pVertexList + 10, 2, color, fLineWidth);
						pBatchedElementDraw->AddThickLines((PARAVECTOR3*)pVertexList + 12, 2, color, fLineWidth);
						pBatchedElementDraw->AddThickLines((PARAVECTOR3*)pVertexList + 14, 2, color, fLineWidth);
					}
				}
			}
		}
	}

	void BlockWorldClient::RenderSelectionBlock(int nSelectionIndex, float fScaledBlockSize, LinearColor* pColor, BOOL bColorAnimate)
	{
		auto& selectedBlocks = m_selectedBlockMap[nSelectionIndex];
		auto& selectedBlockMap = selectedBlocks.m_blocks;
		auto& highLightTexture = m_highLightTextures[nSelectionIndex];
		if (selectedBlockMap.size() == 0)
			return;

		if ((int)m_selectBlockInstData.size() < m_maxSelectBlockPerBatch * 4)
			m_selectBlockInstData.resize(m_maxSelectBlockPerBatch * 4);

		RenderDevicePtr pDevice = CGlobals::GetRenderDevice();
		float blockSize = BlockCoordinates::Scene().BlockSize();

		if (!highLightTexture)
		{
			return;
		}
		else if (!highLightTexture->IsLoaded())
		{
			highLightTexture->LoadAsset();
			return;
		}

		BuildSelectionBlockBuffer();

		const float fBlockSize = BlockCoordinates::Scene().BlockSize();
		Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
		float verticalOffset = GetVerticalOffset();

		int32_t renderBlockOfs_x = (int32_t)(renderOfs.x / fBlockSize);
		int32_t renderBlockOfs_y = (int32_t)(renderOfs.y / fBlockSize);
		int32_t renderBlockOfs_z = (int32_t)(renderOfs.z / fBlockSize);

		Vector3 renderBlockOfs_remain;
		renderBlockOfs_remain.x = renderOfs.x - renderBlockOfs_x * fBlockSize;
		renderBlockOfs_remain.y = renderOfs.y - renderBlockOfs_y * fBlockSize;
		renderBlockOfs_remain.z = renderOfs.z - renderBlockOfs_z * fBlockSize;

		// scale the block a little to avoid z fighting.
		fScaledBlockSize = BlockCoordinates::Scene().BlockSize() * fScaledBlockSize;

		int32_t count = (int32)selectedBlockMap.size();
		int32_t curInstCount = 0;
		int32_t instFloatCount = 0;

		EffectManager* pEffectManager = CGlobals::GetEffectManager();
		pEffectManager->BeginEffect(TECH_BLOCK);
		CEffectFile* pEffect = pEffectManager->GetCurrentEffectFile();

		CGlobals::GetRenderDevice()->SetStreamSource(0, 0, 0, 0);
		CGlobals::GetRenderDevice()->SetIndices(0);

		// culling mode
		if (selectedBlocks.m_bOnlyRenderClickableArea)
		{
			pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_NONE);
		}
		else
		{
			pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);
		}

		if (pEffect == 0)
		{
			// All ParaRHI backends render through programmable shaders (TECH_BLOCK).
		}
		else if (pEffect != 0 && pEffect->begin(false))
		{
			CGlobals::GetRenderDevice()->SetVertexDeclaration(GetSelectBlockVertexLayout());

			if (pEffect->BeginPass(g_selectBlockPass))
			{
				IScene* pScene = CGlobals::GetEffectManager()->GetScene();
				CBaseCamera* pCamera = pScene->GetCurrentCamera();

				Matrix4 matViewProj;
				if (pCamera)
				{
					const Matrix4& pView = (CGlobals::GetEffectManager()->GetViewTransform());
					const Matrix4& pProj = (CGlobals::GetEffectManager()->GetProjTransform());
					matViewProj = (pView) * (pProj);
				}

				CGlobals::GetRenderDevice()->SetTexture(0, highLightTexture->GetTexture());

				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::ZWRITEENABLE, FALSE);

				uint32_t time = CGlobals::GetSceneState()->GetGlobalTime();
				float lightIntensity = 1.f;
				if (bColorAnimate)
				{
					// Smooth, slow breathing pulse (~5.2s cycle, 0.14..0.30) instead of a sharp abs(sin) flash to 0.
					lightIntensity = 0.14f + 0.16f * (0.5f + 0.5f * sinf(time * 0.0012f));
				}

				Vector4 vLightParams(lightIntensity, 0, 0, 0);
				pEffect->setParameter(CEffectFile::k_ConstVector0, (const void*)(&vLightParams));

				Matrix4 vWorldMatrix(Matrix4::IDENTITY);
				vWorldMatrix._41 = -renderBlockOfs_remain.x - (fScaledBlockSize - fBlockSize) * 0.5f;
				vWorldMatrix._42 = -renderBlockOfs_remain.y - (fScaledBlockSize - fBlockSize) * 0.5f;
				vWorldMatrix._43 = -renderBlockOfs_remain.z - (fScaledBlockSize - fBlockSize) * 0.5f;

				vWorldMatrix = vWorldMatrix * matViewProj;

				pEffect->setMatrix(CEffectFile::k_worldViewProjMatrix, &vWorldMatrix);

				pEffect->CommitChanges();

				int nMaxFaceCount = (m_maxSelectBlockPerBatch - 1) * 6;

				int eyeX = GetEyeBlockId().x;
				int eyeZ = GetEyeBlockId().z;
				int nRenderDist = GetRenderDist();

				auto itEnd = selectedBlockMap.end();
				for (auto itCur = selectedBlockMap.begin(); itCur != itEnd; itCur++)
				{
					uint16_t nNearbyValue = (*itCur).second;
					if (nNearbyValue == 0 && !selectedBlocks.m_bOnlyRenderClickableArea)
						continue;

					uint16_t x, z;
					int16_t y;
					FromBlockSparseIndex((*itCur).first, x, y, z);

					if (abs(eyeX - x) >= nRenderDist || abs(eyeZ - z) >= nRenderDist)
						continue;

					if (curInstCount >= nMaxFaceCount)
					{

						CGlobals::GetRenderDevice()->DrawIndexedPrimitiveUP(EPrimitiveType::TRIANGLELIST, 0, curInstCount * 4, curInstCount * 2, &(m_select_block_indices[0]), PixelFormat::INDEX16, &(m_select_block_vertices[0]), sizeof(SelectBlockVertex));
						curInstCount = 0;
						instFloatCount = 0;
					}

					int nCount = 0;
					Vector3 vOffset((x - renderBlockOfs_x)* fBlockSize, (y - renderBlockOfs_y)* fBlockSize + verticalOffset, (z - renderBlockOfs_z)* fBlockSize);

					if (selectedBlocks.m_bOnlyRenderClickableArea)
						nCount = FillSelectBlockInvert(nNearbyValue, x, y, z, &(m_select_block_vertices[instFloatCount * 4]), vOffset, fScaledBlockSize);
					else
						nCount = FillSelectBlockVertice(nNearbyValue, x, y, z, &(m_select_block_vertices[instFloatCount * 4]), vOffset, fScaledBlockSize);

					instFloatCount += nCount;
					curInstCount += nCount;
				}

				if (curInstCount > 0)
				{
					CGlobals::GetRenderDevice()->DrawIndexedPrimitiveUP(EPrimitiveType::TRIANGLELIST, 0, curInstCount * 4, curInstCount * 2, &(m_select_block_indices[0]), PixelFormat::INDEX16, &(m_select_block_vertices[0]), sizeof(SelectBlockVertex));
				}

				pEffect->EndPass();
				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, FALSE);
				pDevice->SetRenderState(ERenderState::ZWRITEENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_SRCALPHA);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_INVSRCALPHA);
				pDevice->SetRenderState(ERenderState::DEPTHBIAS, 0);
			}
			pEffect->end();
		}
		pDevice->SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);
	}

	void BlockWorldClient::RenderDamagedBlock()
	{
		if (m_damageDegree <= 0)
			return;
		RenderDevicePtr pDevice = CGlobals::GetRenderDevice();
		if (!pDevice)
			return;
		float blockSize = BlockCoordinates::Scene().BlockSize();

		if (!m_damageTexture)
		{
			return;
		}
		else if (!m_damageTexture->IsLoaded())
		{
			m_damageTexture->LoadAsset();
			return;
		}

		//-----------------------------------------
		BuildSelectionBlockBuffer();

		const float fBlockSize = BlockCoordinates::Scene().BlockSize();
		Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
		float verticalOffset = GetVerticalOffset();

		int32_t renderBlockOfs_x = (int32_t)(renderOfs.x / fBlockSize);
		int32_t renderBlockOfs_y = (int32_t)(renderOfs.y / fBlockSize);
		int32_t renderBlockOfs_z = (int32_t)(renderOfs.z / fBlockSize);

		Vector3 renderBlockOfs_remain;
		renderBlockOfs_remain.x = renderOfs.x - renderBlockOfs_x * fBlockSize;
		renderBlockOfs_remain.y = renderOfs.y - renderBlockOfs_y * fBlockSize;
		renderBlockOfs_remain.z = renderOfs.z - renderBlockOfs_z * fBlockSize;

		// scale the block a little to avoid z fighting.
		float fScaledBlockSize = BlockCoordinates::Scene().BlockSize() * 1.02f;

		//-----------------------------------------
		EffectManager* pEffectManager = CGlobals::GetEffectManager();
		pEffectManager->BeginEffect(TECH_BLOCK);
		CEffectFile* pEffect = pEffectManager->GetCurrentEffectFile();

		if (pEffect != 0 && pEffect->begin(false))
		{
			pDevice->SetVertexDeclaration(GetSelectBlockVertexLayout());

			if (pEffect->BeginPass(2))
			{
				IScene* pScene = CGlobals::GetEffectManager()->GetScene();
				CBaseCamera* pCamera = pScene->GetCurrentCamera();
				Matrix4 matViewProj;
				if (pCamera)
				{
					const Matrix4& pView = (CGlobals::GetEffectManager()->GetViewTransform());
					const Matrix4& pProj = (CGlobals::GetEffectManager()->GetProjTransform());
					matViewProj = (pView) * (pProj);
				}

				pDevice->SetTexture(0, m_damageTexture->GetTexture());

				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::ZWRITEENABLE, FALSE);

				Matrix4 vWorldMatrix(Matrix4::IDENTITY);
				vWorldMatrix._41 = -renderBlockOfs_remain.x - (fScaledBlockSize - fBlockSize) * 0.5f;
				vWorldMatrix._42 = -renderBlockOfs_remain.y - (fScaledBlockSize - fBlockSize) * 0.5f;
				vWorldMatrix._43 = -renderBlockOfs_remain.z - (fScaledBlockSize - fBlockSize) * 0.5f;

				vWorldMatrix = vWorldMatrix * matViewProj;

				pEffect->setMatrix(CEffectFile::k_worldViewProjMatrix, &vWorldMatrix);

				pEffect->CommitChanges();

				int curInstCount = 0;
				int instFloatCount = 0;
				{
					Vector3 vOffset((m_damagedBlockId.x - renderBlockOfs_x) * fBlockSize, (m_damagedBlockId.y - renderBlockOfs_y) * fBlockSize + verticalOffset, (m_damagedBlockId.z - renderBlockOfs_z) * fBlockSize);
					// animate the UV's y offset according to m_damageDegree
					FillSelectBlockVertice(0xff, 0, 0, 0, &(m_select_block_vertices[instFloatCount * 24]), vOffset, fScaledBlockSize, ((int)(max(m_damageDegree - 0.1f, 0.f) * 8)) / 8.f, 1 / 8.f);
					instFloatCount++;
					curInstCount++;
				}
				pDevice->DrawIndexedPrimitiveUP(EPrimitiveType::TRIANGLELIST, 0, curInstCount * 24, curInstCount * 12, &(m_select_block_indices[0]), PixelFormat::INDEX16, &(m_select_block_vertices[0]), sizeof(SelectBlockVertex));

				pEffect->EndPass();
				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, FALSE);
				pDevice->SetRenderState(ERenderState::ZWRITEENABLE, TRUE);
			}
			pEffect->end();
		}
	}

	int BlockWorldClient::FillSelectBlockInvert(uint16_t nNearbyValue, uint16_t x, uint16_t y, uint16_t z, SelectBlockVertex* blockModel, const Vector3& vOffset, const float blockSize, float fUV_Y_Offset /*= 0.f*/, float fUV_Y_Size/*=1.f*/)
	{
		int nCount = 0;

		if (GetBlockTemplateIdByIdx(x, y + 1, z) != 0)
		{
			//top face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y + blockSize;
			blockModel[0].position.z = vOffset.z;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z + blockSize;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z + blockSize;
			blockModel[2].texcoord = Vector2(1, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y + blockSize;
			blockModel[3].position.z = vOffset.z;
			blockModel[3].texcoord = Vector2(1, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}
		if (GetBlockTemplateIdByIdx(x, y, z - 1) != 0)
		{
			//front face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);
			blockModel += 4;
			nCount++;
		}
		if (GetBlockTemplateIdByIdx(x, y - 1, z) != 0)
		{
			//bottom face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z + blockSize;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y;
			blockModel[1].position.z = vOffset.z;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y;
			blockModel[2].position.z = vOffset.z;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z + blockSize;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);
			blockModel += 4;
			nCount++;
		}
		if (GetBlockTemplateIdByIdx(x - 1, y, z) != 0)
		{
			//left face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z + blockSize;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z + blockSize;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}
		if (GetBlockTemplateIdByIdx(x + 1, y, z) != 0)
		{
			//right
			blockModel[0].position.x = vOffset.x + blockSize;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x + blockSize;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z + blockSize;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z + blockSize;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);
			blockModel += 4;
			nCount++;
		}
		if (GetBlockTemplateIdByIdx(x, y, z + 1) != 0)
		{
			//back face
			blockModel[0].position.x = vOffset.x + blockSize;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z + blockSize;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x + blockSize;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z + blockSize;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z + blockSize;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z + blockSize;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);
			blockModel += 4;
			nCount++;
		}
		if (nCount == 0)
		{
			nCount = FillSelectBlockVertice(nNearbyValue, x, y, z, blockModel, vOffset, blockSize, fUV_Y_Offset, fUV_Y_Size);
		}
		return nCount;
	}

	int BlockWorldClient::FillSelectBlockVertice(uint16_t nNearbyValue, uint16_t x, uint16_t y, uint16_t z, SelectBlockVertex* blockModel, const Vector3& vOffset, const float blockSize, float fUV_Y_Offset, float fUV_Y_Size)
	{
		int nCount = 0;
		uint16_t value = nNearbyValue;
		if (value & 0x1)
		{
			//top face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y + blockSize;
			blockModel[0].position.z = vOffset.z;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z + blockSize;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z + blockSize;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y + blockSize;
			blockModel[3].position.z = vOffset.z;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}
		if (value & (0x1 << 1))
		{
			//front face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}
		if (value & (0x1 << 2))
		{
			//bottom face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z + blockSize;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y;
			blockModel[1].position.z = vOffset.z;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y;
			blockModel[2].position.z = vOffset.z;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z + blockSize;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}
		if (value & (0x1 << 3))
		{
			//left face
			blockModel[0].position.x = vOffset.x;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z + blockSize;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z + blockSize;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}

		if (value & (0x1 << 4))
		{
			//right
			blockModel[0].position.x = vOffset.x + blockSize;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x + blockSize;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x + blockSize;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z + blockSize;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x + blockSize;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z + blockSize;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);

			blockModel += 4;
			nCount++;
		}

		if (value & (0x1 << 5))
		{
			//back face
			blockModel[0].position.x = vOffset.x + blockSize;
			blockModel[0].position.y = vOffset.y;
			blockModel[0].position.z = vOffset.z + blockSize;
			blockModel[0].texcoord = Vector2(0, fUV_Y_Offset + fUV_Y_Size);

			blockModel[1].position.x = vOffset.x + blockSize;
			blockModel[1].position.y = vOffset.y + blockSize;
			blockModel[1].position.z = vOffset.z + blockSize;
			blockModel[1].texcoord = Vector2(0, fUV_Y_Offset);

			blockModel[2].position.x = vOffset.x;
			blockModel[2].position.y = vOffset.y + blockSize;
			blockModel[2].position.z = vOffset.z + blockSize;
			blockModel[2].texcoord = Vector2(1.f, fUV_Y_Offset);

			blockModel[3].position.x = vOffset.x;
			blockModel[3].position.y = vOffset.y;
			blockModel[3].position.z = vOffset.z + blockSize;
			blockModel[3].texcoord = Vector2(1.f, fUV_Y_Offset + fUV_Y_Size);
			blockModel += 4;
			nCount++;
		}

		return nCount;
	}

	void BlockWorldClient::BuildSelectionBlockBuffer()
	{
		if (m_select_block_vertices.empty())
		{
			float blockSize = BlockCoordinates::Scene().BlockSize();
			SelectBlockVertex blockModel[24];

			Vector3 vOffset(0, 0, 0);
			FillSelectBlockVertice(0xff, 0, 0, 0, blockModel, vOffset, BlockCoordinates::Scene().BlockSize());

			m_select_block_vertices.resize(24 * m_maxSelectBlockPerBatch);

			SelectBlockVertex* pVertices = &(m_select_block_vertices[0]);
			for (int i = 0; i < m_maxSelectBlockPerBatch; i++)
			{
				memcpy(pVertices, blockModel, sizeof(SelectBlockVertex) * 24);
				pVertices += 24;
			}
		}
		if (m_select_block_indices.empty())
		{
			m_select_block_indices.resize(36 * m_maxSelectBlockPerBatch);

			uint16_t* pIndices = &(m_select_block_indices[0]);

			for (int i = 0; i < m_maxSelectBlockPerBatch; i++)
			{
				uint16_t indexOfs = 24 * i;
				//top face
				*pIndices = indexOfs + 0;
				pIndices++;
				*pIndices = indexOfs + 1;
				pIndices++;
				*pIndices = indexOfs + 3;
				pIndices++;

				*pIndices = indexOfs + 1;
				pIndices++;
				*pIndices = indexOfs + 2;
				pIndices++;
				*pIndices = indexOfs + 3;
				pIndices++;

				//front face
				*pIndices = indexOfs + 4;
				pIndices++;
				*pIndices = indexOfs + 5;
				pIndices++;
				*pIndices = indexOfs + 7;
				pIndices++;

				*pIndices = indexOfs + 5;
				pIndices++;
				*pIndices = indexOfs + 6;
				pIndices++;
				*pIndices = indexOfs + 7;
				pIndices++;

				//bottom face
				*pIndices = indexOfs + 8;
				pIndices++;
				*pIndices = indexOfs + 9;
				pIndices++;
				*pIndices = indexOfs + 11;
				pIndices++;

				*pIndices = indexOfs + 9;
				pIndices++;
				*pIndices = indexOfs + 10;
				pIndices++;
				*pIndices = indexOfs + 11;
				pIndices++;

				//left face
				*pIndices = indexOfs + 12;
				pIndices++;
				*pIndices = indexOfs + 13;
				pIndices++;
				*pIndices = indexOfs + 15;
				pIndices++;

				*pIndices = indexOfs + 13;
				pIndices++;
				*pIndices = indexOfs + 14;
				pIndices++;
				*pIndices = indexOfs + 15;
				pIndices++;

				//right face
				*pIndices = indexOfs + 16;
				pIndices++;
				*pIndices = indexOfs + 17;
				pIndices++;
				*pIndices = indexOfs + 19;
				pIndices++;

				*pIndices = indexOfs + 17;
				pIndices++;
				*pIndices = indexOfs + 18;
				pIndices++;
				*pIndices = indexOfs + 19;
				pIndices++;

				//back face
				*pIndices = indexOfs + 20;
				pIndices++;
				*pIndices = indexOfs + 21;
				pIndices++;
				*pIndices = indexOfs + 23;
				pIndices++;

				*pIndices = indexOfs + 21;
				pIndices++;
				*pIndices = indexOfs + 22;
				pIndices++;
				*pIndices = indexOfs + 23;
				pIndices++;
			}
		}
	}

	void BlockWorldClient::AddRenderTask(BlockRenderTask* pRenderTask)
	{
		GetRenderQueueByPass(pRenderTask->GetTemplate()->GetRenderPass())->push_back(pRenderTask);
	}

	IndexBufferDevicePtr_type BlockWorldClient::GetIndexBuffer()
	{
		if (!m_sharedIndexBuffer.IsValid())
		{
			// at most 6 indices per face (2 triangles)
			const int face_count = BlockConfig::g_maxFaceCountPerBatch;
			int32_t bufferSize = sizeof(uint16_t) * 6 * face_count;
			// D3DFMT_INDEX16 boundary check
			PE_ASSERT((face_count * 4) <= 0xffff);
			m_sharedIndexBuffer.CreateBuffer(bufferSize, D3DFMT_INDEX16, 0);

			uint16_t* pIndices;
			if (m_sharedIndexBuffer.Lock((void**)&pIndices, 0, 0))
			{
				for (int i = 0; i < face_count; i++)
				{
					uint16_t indexOfs = 4 * i;
					*pIndices = indexOfs + 0;
					pIndices++;
					*pIndices = indexOfs + 1;
					pIndices++;
					*pIndices = indexOfs + 3;
					pIndices++;

					*pIndices = indexOfs + 1;
					pIndices++;
					*pIndices = indexOfs + 2;
					pIndices++;
					*pIndices = indexOfs + 3;
					pIndices++;
				}
				m_sharedIndexBuffer.Unlock();
			}
		}
		return m_sharedIndexBuffer.GetDevicePointer();
	}
	VertexDeclarationPtr BlockWorldClient::GetVertexLayout()
	{
		return CGlobals::GetEffectManager()->GetVertexDeclaration(EffectManager::S0_POS_NORM_TEX0_COLOR0_COLOR1);
	}

	VertexDeclarationPtr BlockWorldClient::GetSelectBlockVertexLayout()
	{
		return CGlobals::GetEffectManager()->GetVertexDeclaration(EffectManager::S0_POS_TEX0);
	}
	void BlockWorldClient::DeleteDeviceObjects()
	{
		if (m_realWorldModels) m_realWorldModels->clear();
		if (m_refinedModels) m_refinedModels->clear();
		if (m_distantCharacters) m_distantCharacters->clear();
		m_distantTerrain.ReleaseGraphics();
		m_sharedIndexBuffer.ReleaseBuffer();
		m_deferredLights.reset();
		m_lightSphereVB.ReleaseBuffer();
		m_lightSphereIB.ReleaseBuffer();
		for (uint32_t i = 0; i < m_activeChunks.size(); i++)
			m_activeChunks[i]->DeleteDeviceObjects();
		m_pMultiFrameRenderer->DeleteDeviceObjects();
		m_alphaTestRenderTasks.clear();
		m_solidRenderTasks.clear();
		m_alphaBlendRenderTasks.clear();
		m_reflectedWaterRenderTasks.clear();
	}

	void BlockWorldClient::RendererRecreated()
	{
		if (m_realWorldModels) m_realWorldModels->clear(true);
		if (m_refinedModels) m_refinedModels->clear(true);
		if (m_distantCharacters) m_distantCharacters->clear(true);
		m_distantTerrain.ReleaseGraphics();
		m_sharedIndexBuffer.RendererRecreated();
		m_deferredLights.reset();
		m_lightSphereVB.RendererRecreated();
		m_lightSphereIB.RendererRecreated();
		for (uint32_t i = 0; i < m_activeChunks.size(); i++)
			m_activeChunks[i]->RendererRecreated();
		m_pMultiFrameRenderer->RendererRecreated();
		m_alphaTestRenderTasks.clear();
		m_solidRenderTasks.clear();
		m_alphaBlendRenderTasks.clear();
		m_reflectedWaterRenderTasks.clear();
		if (IsInBlockWorld())
			UpdateAllActiveChunks();
	}

	void BlockWorldClient::SetDamagedBlock(uint16_t x, uint16_t y, uint16_t z)
	{
		m_damagedBlockId.x = x;
		m_damagedBlockId.y = y;
		m_damagedBlockId.z = z;
	}

	void BlockWorldClient::SetDamagedBlockDegree(float degree)
	{
		m_damageDegree = degree;
	}

	void BlockWorldClient::SetSelectionTexture(const char* textureName)
	{
		if (textureName)
		{
			char c = textureName[0];
			int nIndex = 0;
			if (textureName[1] == ':' && c >= '0' && c <= '9')
			{
				nIndex = c - '0';
				textureName += 2;
			}
			if (nIndex < BLOCK_GROUP_ID_MAX)
			{
				if (m_highLightTextures[nIndex])
				{
					if (m_highLightTextures[nIndex]->GetKey() == textureName)
					{
						return;
					}
				}
				m_highLightTextures[nIndex] = CGlobals::GetAssetManager()->LoadTexture("", textureName, TextureEntity::StaticTexture);
			}
		}
	}

	std::string BlockWorldClient::GetSelectionTexture()
	{
		if (m_highLightTextures[0])
		{
			return (m_highLightTextures[0]->GetKey());
		}
		return "";
	}

	void BlockWorldClient::SetDamageTexture(const char* textureName)
	{
		if (m_damageTexture)
		{
			if (m_damageTexture->GetKey() == textureName)
			{
				return;
			}
		}
		m_damageTexture = CGlobals::GetAssetManager()->LoadTexture("", textureName, TextureEntity::StaticTexture);
	}

	std::string BlockWorldClient::GetDamageTexture()
	{
		if (m_damageTexture)
		{
			return (m_damageTexture->GetKey());
		}
		return "";
	}

	bool BlockWorldClient::IsPointUnderWater(const Vector3& vPos)
	{
		if (IsInBlockWorld())
		{
			// first check block world and then check real world
			uint16_t block_id = GetBlockTemplateId(vPos.x, vPos.y, vPos.z);
			if (block_id > 0)
			{
				BlockTemplate* pBlockTemplate = GetBlockTemplate(block_id);
				if (pBlockTemplate != 0 && pBlockTemplate->IsMatchAttribute(BlockTemplate::batt_liquid))
				{
					return true;
				}
			}
		}
		return CGlobals::GetOceanManager() ? CGlobals::GetOceanManager()->IsPointUnderWater(vPos) : false;
	}

	float BlockWorldClient::GetWaterLevel(float x, float y, float z, int nRayLength)
	{
		float fWaterLevel = -1000.f;
		if (m_isInWorld)
		{
			Uint16x3 blockIdx;
			BlockCommon::ConvertToBlockIndex(x, y, z, blockIdx.x, blockIdx.y, blockIdx.z);

			if (BlockConfig::IsBlockY(blockIdx.y))
			{
				for (int i = 0; i < nRayLength; i++)
				{
					uint16_t block_id = GetBlockTemplateIdByIdx(blockIdx.x, blockIdx.y - i, blockIdx.z);
					if (block_id > 0)
					{
						BlockTemplate* pBlockTemplate = GetBlockTemplate(block_id);
						if (pBlockTemplate != 0 && (pBlockTemplate->IsMatchAttribute(BlockTemplate::batt_liquid) && !pBlockTemplate->IsMatchAttribute(BlockTemplate::batt_solid)))
						{
							Vector3 vPos = BlockCommon::ConvertToRealPosition(blockIdx.x, blockIdx.y - i, blockIdx.z, 4);
							fWaterLevel = vPos.y - BlockCoordinates::Scene().BlockSize() * 0.2f;
						}
						break;
					}
				}
			}

			if (CGlobals::GetOceanManager() && CGlobals::GetOceanManager()->OceanEnabled())
			{
				float fLevel = CGlobals::GetOceanManager()->GetWaterLevel();
				if (fLevel > fWaterLevel)
					fWaterLevel = fLevel;
			}
		}
		return fWaterLevel;
	}

	void BlockWorldClient::SetBlockRenderMethod(BlockRenderMethod method)
	{
		if (method == BLOCK_RENDER_FANCY_SHADER && !CanUseAdvancedShading())
			method = BLOCK_RENDER_FAST_SHADER;

		if (m_dwBlockRenderMethod != method)
		{
			// Both forward presets use TECH_BLOCK and the same vertex lighting.
			// Only the draw parameters change, so keep the visible chunk buffers.
			if (!m_realWorldMode && method != BLOCK_RENDER_FANCY_SHADER && m_dwBlockRenderMethod != BLOCK_RENDER_FANCY_SHADER)
			{
				m_dwBlockRenderMethod = method;
				return;
			}

			if (method == BLOCK_RENDER_FANCY_SHADER)
			{
				if (CGlobals::GetSettings().GetMultiSampleType() != 0)
				{
					OUTPUT_LOG("BLOCK_RENDER_FANCY_SHADER can not be set with AA\n");
					return;
				}
				if (CGlobals::GetSettings().GetGameEffectSet() >= 1024)
				{
					CGlobals::GetSettings().LoadGameEffectSet(0);
				}
				CGlobals::GetScene()->EnableFullScreenGlow(false);

				CShadowMap* pShadowMap = CGlobals::GetEffectManager()->GetShadowMap();
				if (pShadowMap != NULL)
				{
					CGlobals::GetScene()->SetShadow(GetUseSunlightShadowMap());
				}
				auto* pRenderDevice = CGlobals::GetRenderDevice();
				const bool bCanInstanceFancy = pRenderDevice
					&& pRenderDevice->GetCaps().supportsInstancing
					&& !CGlobals::GetSettings().IsLowEndRenderDevice();
				CGlobals::GetScene()->EnableInstancing(bCanInstanceFancy);

				// replacing shader to support multiple render target.
				if (m_terrain_fancy)
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_TERRAIN, m_terrain_fancy.get());
				}
				if (m_normal_mesh_effect_fancy)
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL, m_normal_mesh_effect_fancy.get());
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_SHADOW, m_normal_mesh_effect_fancy.get());
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_CHARACTER, m_normal_mesh_effect_fancy.get());
				}
				if (m_mesh_instanced_fancy && bCanInstanceFancy)
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_INSTANCED, m_mesh_instanced_fancy.get());
				}
				if (m_bmax_model_effect_fancy)
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_BMAX_MODEL, GetBMaxEffect(false));
				}
				if (!CGlobals::GetSettings().IsLowEndRenderDevice() && pRenderDevice && pRenderDevice->GetCaps().GetMaxGpuSkinningBones() > 0)
				{
					if (m_character_skinned_fancy)
						CGlobals::GetEffectManager()->MapHandleToEffect(TECH_CHARACTER_SKINNED, m_character_skinned_fancy.get());
					if (m_bmax_skinned_fancy)
						CGlobals::GetEffectManager()->MapHandleToEffect(TECH_BMAX_SKINNED, GetBMaxEffect(true));
				}
			}
			else
			{
				// reset effect mapping to default values.
				CGlobals::GetSettings().LoadGameEffectSet(CGlobals::GetSettings().GetGameEffectSet());
			}

			if (m_dwBlockRenderMethod == BLOCK_RENDER_FANCY_SHADER)
			{
				auto* pDevice = CGlobals::GetRenderDevice();
				if (pDevice)
				{
					pDevice->SetRenderTarget(3, nullptr);
					pDevice->SetRenderTarget(2, nullptr);
					pDevice->SetRenderTarget(1, nullptr);
					if (m_bAutoBoundColorRT0)
					{
						pDevice->SetRenderTargets(0, nullptr, nullptr);
						m_bAutoBoundColorRT0 = false;
					}
				}
				m_render_target_color_hdr.reset();
				m_render_target_color.reset();
				m_render_target_scene_color.reset();
				m_render_target_block_info.reset();
				m_waterSceneDepth.reset();
				m_hasWaterSceneDepth = false;
				m_deferredUnderwaterFog = false;
				m_render_target_depth_tex.reset();
				m_render_target_normal.reset();
			}
			// The general tessellator uses identical block vertices for
			// standard and deferred rendering. Keep them during a temporary
			// RealWorld promotion between those two modes.
			const bool share = m_realWorldCache && method != BLOCK_RENDER_FIXED_FUNCTION
				&& m_dwBlockRenderMethod != BLOCK_RENDER_FIXED_FUNCTION;
			m_dwBlockRenderMethod = method;
			if (m_realWorldMode && method != BLOCK_RENDER_FANCY_SHADER)
				SetRealWorldMode(0);
			if (share)
				m_isVisibleChunkDirty = true;
			else
				ClearBlockRenderCache();
		}
	}

	void BlockWorldClient::SetRealWorldCacheMB(int mb)
	{
		m_realWorldCacheMB = (std::min)(64, (std::max)(0, mb));
		if (m_realWorldModels)
			m_realWorldModels->configure(m_realWorldModelStyle, m_realWorldMode && !RealWorld::styled(m_realWorldMode), m_realWorldCacheMB);
		if (m_realWorldCache)
		{
			auto& cache = *m_realWorldCache;
			cache.limit = (std::min)(m_realWorldCacheMB * 1024 * 1024, (std::max)(0, GetVertexBufferSizeLimit() / 6));
			cache.Trim(cache.limit);
		}
	}

	int BlockWorldClient::GetRealWorldCacheBytes() const
	{
		return m_realWorldCache ? (int)m_realWorldCache->bytes : 0;
	}

	int BlockWorldClient::GetRealWorldCacheHits() const
	{
		return m_realWorldCache ? (int)m_realWorldCache->hits : 0;
	}

	void BlockWorldClient::ApplyRealWorldPaint(CEffectFile* effect)
	{
		// Called only on entry to the opt-in lacquer pass. Use the exact
		// same live columns as the windows. No probe render or asset load.
		Vector4 grid(0,0,0,0);
		if (m_realWorldMode & RealWorld::High)
		{
			grid = UpdateRainHeightMap();
			if (grid.w > 0.f && !effect->setTexture(3, m_rainHeights.get()))
				grid.w = 0.f;
		}
		effect->setParameter(CEffectFile::k_ConstVector0, &grid);
		auto& light = CGlobals::GetScene()->GetSunLight();
		const Vector3 sun = -light.GetSunDirection();
		Vector4 daylight(sun.x, sun.y, sun.z, (std::max)(0.f, 1.f - fabsf(light.GetTimeOfDaySTD()) * 2.f));
		effect->setParameter(CEffectFile::k_sunVector, &daylight);
	}

	CEffectFile* BlockWorldClient::GetBMaxEffect(bool skinned)
	{
		auto* stock = skinned ? m_bmax_skinned_fancy.get() : m_bmax_model_effect_fancy.get();
		// These effects include the stock passes verbatim. Only an active
		// automatic world or an individual finish needs the extra passes.
		if ((!m_realWorldMode || m_realWorldModelStyle != 1) && !RealWorld::ModelLook::needsEffects()) return stock;
		auto& effect = skinned ? m_realWorldBMaxSkinned : m_realWorldBMax;
		if (!effect)
		{
			effect = skinned ? CGlobals::GetAssetManager()->LoadEffectFile("realWorldBMaxSkinned", ":IDR_FX_MRT_REALWORLD_BMAX_SKINNED")
				: CGlobals::GetAssetManager()->LoadEffectFile("realWorldBMax", ":IDR_FX_MRT_REALWORLD_BMAX");
			if (effect) effect->LoadAsset();
		}
		return effect && effect->IsValid() ? effect.get() : stock;
	}

	int BlockWorldClient::GetDistantCharacterStat(int stat) const
	{
		if (stat==2) return int(RealWorld::ModelCache::characterRequests & 0x7fffffff);
		if (!m_distantCharacters) return 0;
		return stat ? m_distantCharacters->builds() : m_distantCharacters->bytes();
	}

	RealWorld::ModelCache* BlockWorldClient::GetDistantCharacters()
	{
		if (!m_distantCharacters)
		{
			m_distantCharacters = std::make_shared<RealWorld::ModelCache>();
			m_distantCharacters->configureDistantCharacters();
		}
		return m_distantCharacters.get();
	}

	RealWorld::ModelCache* BlockWorldClient::GetRefinedModels()
	{
		if (!m_refinedModels)
		{
			m_refinedModels = std::make_shared<RealWorld::ModelCache>();
			m_refinedModels->configureRefined();
		}
		return m_refinedModels.get();
	}

	int BlockWorldClient::GetRefinedModelStat(int stat) const
	{
		if (!m_refinedModels) return 0;
		switch (stat)
		{
		case 0: return m_refinedModels->ready();
		case 1: return m_refinedModels->pending();
		case 2: return m_refinedModels->bytes();
		default: return m_refinedModels->builds();
		}
	}

	void BlockWorldClient::SetRealWorldModels(int style)
	{
		if (style < 0 || style > 3) return;
		m_realWorldModelStyle = style;
		if (m_realWorldMode && !RealWorld::styled(m_realWorldMode) && style && !m_realWorldModels)
			m_realWorldModels = std::make_shared<RealWorld::ModelCache>();
		if (m_realWorldModels)
			m_realWorldModels->configure(style, m_realWorldMode && !RealWorld::styled(m_realWorldMode), m_realWorldCacheMB);
	}

	int BlockWorldClient::GetRealWorldModelStat(int stat) const
	{
		if (!m_realWorldModels) return 0;
		switch (stat)
		{
		case 0: return m_realWorldModels->ready();
		case 1: return m_realWorldModels->pending();
		case 2: return m_realWorldModels->bytes();
		default: return m_realWorldModels->builds();
		}
	}

	void BlockWorldClient::SetRealWorldMode(int mode)
	{
		const int look = mode & (RealWorld::Paper | RealWorld::Craft);
		if (mode < 0 || (mode & ~look) > 255 || (mode && !(mode & RealWorld::Enabled)) ||
			look == (RealWorld::Paper | RealWorld::Craft) || mode == m_realWorldMode)
			return;
		asset_ptr<CEffectFile> previous;
		if (mode && look != m_blockEffectLook)
		{
			previous = m_block_effect_real;
			m_block_effect_real.reset();
		}
		if (mode && !m_block_effect_real)
		{
			// Load this variant only on demand. Block-only games compile and
			// render the original shader without the extra varying or branches.
			m_block_effect_real = CGlobals::GetAssetManager()->LoadEffectFile(
				look == RealWorld::Paper ? "blockPaper" : look ? "blockCraft" : "blockRealWorld",
				look == RealWorld::Paper ? ":IDR_FX_MRT_PAPER" : look ? ":IDR_FX_MRT_CRAFT" : ":IDR_FX_MRT_REALWORLD");
			if (!m_block_effect_real) { m_block_effect_real = previous; return; }
			m_block_effect_real->LoadAsset();
			if (!m_block_effect_real->IsValid())
			{
				m_block_effect_real = previous;
				return;
			}
			m_blockEffectLook = look;
		}
		if (mode && !m_realWorldCache)
		{
			m_realWorldCache = std::make_shared<RealWorldMeshCache>();
			SetRealWorldCacheMB(m_realWorldCacheMB);
		}
		if ((mode & RealWorld::Learned) && !m_canopyLoaded)
		{
			CParaFile file;
			const auto path = CParaFile::GetWritablePath() + "temp/realworld-canopy-v1.bin";
			if (file.OpenFile(path.c_str(), true, nullptr, false, FILE_ON_DISK)
				&& file.getSize() == RealWorld::recipes().fileBytes())
			{
				std::istringstream in(std::string(file.getBuffer(), file.getSize()), std::ios::binary);
				RealWorld::recipes().restore(in);
			}
			m_canopyLoaded = true;
		}
		m_realWorldMode = mode;
		SetRealWorldModels(m_realWorldModelStyle);
		m_isVisibleChunkDirty = true;
		m_nextSkyScan = {};
	}

	void BlockWorldClient::ClearBlockRenderCache()
	{
		for (auto* chunk : m_activeChunks) chunk->SetChunkDirty(true);
}

	void BlockWorldClient::SetBlockLightColor(const LinearColor& color)
	{
		m_vBlockLightColor = color;
	}

	LinearColor BlockWorldClient::GetBlockLightColor()
	{
		return m_vBlockLightColor;
	}

	bool BlockWorldClient::CompareRenderOrder(BlockRenderTask* v0, BlockRenderTask* v1)
	{
		return (v0->GetRenderOrder() < v1->GetRenderOrder());
	}

	bool BlockWorldClient::GetUsePointTextureFiltering()
	{
		return m_bUsePointTextureFiltering;
	}

	void BlockWorldClient::SetUsePointTextureFiltering(bool bUse)
	{
		m_bUsePointTextureFiltering = bUse;
	}

	void BlockWorldClient::InitDeviceObjects()
	{
		if (IsInBlockWorld())
			UpdateAllActiveChunks();
	}

	void BlockWorldClient::RestoreDeviceObjects()
	{
	}

	void BlockWorldClient::InvalidateDeviceObjects()
	{
		m_lastSkyTexture = nullptr;
		m_skyAtlas.reset();
		ReleaseBlockGI();
		m_reflectionTexture.reset();
		ClearWaterRipples();
		m_rainHeights.reset();
		m_rainColumns.clear();
		m_terrainZigZagTex.reset();
		m_bHasZigZagOrigin = false;
		m_bAutoBoundColorRT0 = false;
		m_render_target_color_hdr.reset();
		m_render_target_color.reset();
		m_render_target_scene_color.reset();
		m_render_target_block_info.reset();
		m_waterSceneDepth.reset();
		m_hasWaterSceneDepth = false;
		m_deferredUnderwaterFog = false;
		m_render_target_depth_tex.reset();
		m_render_target_normal.reset();
	}

	bool BlockWorldClient::DeferredSceneColorBound() const
	{
		auto* device = CGlobals::GetRenderDevice();
		return m_bAutoBoundColorRT0 && device && m_render_target_scene_color &&
			device->GetCurrentRenderTargetBinding().targets[0] == m_render_target_scene_color->GetRHIRenderTarget();
	}

	void BlockWorldClient::FinishAutoBoundSceneColorRT()
	{
		if (!m_bAutoBoundColorRT0)
			return;
		auto* pDevice = CGlobals::GetRenderDevice();
		if (pDevice)
		{
			const auto binding = pDevice->GetCurrentRenderTargetBinding();
			if (binding.count > 1)
				pDevice->SetRenderTargets(1, binding.targets, binding.depthStencilOverride);
			IRHIRenderTarget* sceneColorRT = m_render_target_scene_color ? m_render_target_scene_color->GetRHIRenderTarget() : nullptr;
			if (sceneColorRT && pDevice->GetCurrentRenderTargetBinding().targets[0] == sceneColorRT)
			{
				pDevice->BlitRenderTarget(sceneColorRT, nullptr, nullptr, nullptr, false);
				pDevice->SetRenderTargets(0, nullptr, nullptr);
				if (CGlobals::GetViewportManager() && CGlobals::GetViewportManager()->GetActiveViewPort())
					CGlobals::GetViewportManager()->GetActiveViewPort()->ApplyViewport();
			}
		}
		m_bAutoBoundColorRT0 = false;
	}

	void BlockWorldClient::RestoreNormalShader()
	{
		// restore effect to old one.
		EffectManager* pEffectManager = CGlobals::GetEffectManager();
		pEffectManager->EndEffect();
		// The next reflection pass draws global terrain before the G-buffer is bound.
		auto* pEffect = pEffectManager->GetEffectByName("terrain_normal");
		if (pEffect)
			pEffectManager->MapHandleToEffect(TECH_TERRAIN, pEffect);
		pEffect = pEffectManager->GetEffectByName("simple_mesh_normal");
		if (pEffect)
		{
			pEffect->LoadAsset();
			pEffectManager->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL, pEffect);
			pEffectManager->MapHandleToEffect(TECH_CHARACTER, pEffect);
		}
		pEffect = pEffectManager->GetEffectByName("simple_mesh_normal_shadow");
		if (pEffect)
			pEffectManager->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_SHADOW, pEffect);
		pEffect = pEffectManager->GetEffectByName("BMaxModel");
		if (pEffect)
		{
			pEffect->LoadAsset();
			pEffectManager->MapHandleToEffect(TECH_BMAX_MODEL, pEffect);
		}
		auto* pDevice = CGlobals::GetRenderDevice();
		if (!CGlobals::GetSettings().IsLowEndRenderDevice())
		{
			if (pDevice && pDevice->GetCaps().supportsInstancing)
			{
				pEffect = pEffectManager->GetEffectByName("simple_mesh_normal_instanced");
				if (pEffect)
				{
					pEffect->LoadAsset();
					pEffectManager->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_INSTANCED, pEffect);
				}
			}
			if (!pDevice || pDevice->GetCaps().GetMaxGpuSkinningBones() > 0)
			{
				pEffect = pEffectManager->GetEffectByName("character_skinned");
				if (pEffect)
				{
					pEffect->LoadAsset();
					pEffectManager->MapHandleToEffect(TECH_CHARACTER_SKINNED, pEffect);
				}
				pEffect = pEffectManager->GetEffectByName("bmax_model_skinned");
				if (pEffect)
				{
					pEffect->LoadAsset();
					pEffectManager->MapHandleToEffect(TECH_BMAX_SKINNED, pEffect);
				}
			}
		}
		// Transparent objects now use forward shaders and need forward material lighting.
		CGlobals::GetSceneState()->SetDeferredShading(false);
	}

	static float StreetLightNightFactor()
	{
		float t = (fabsf(CGlobals::GetScene()->GetSunLight().GetTimeOfDaySTD()) - 0.38f) / 0.15f;
		return (std::min)(1.f, (std::max)(0.f, t));
	}

	// Batch the road footprints into
	// the lighting MRTs, then the smaller optical streaks after composition.
	static void RenderStreetLights(const DeferredLightPlan::List& lights, SceneState* scene, TextureEntity* depth, TextureEntity* normal = nullptr)
	{
		if (!scene || !depth || !scene->IsDeferredShading())
			return;
		if (lights.empty())
			return;
		const float night = StreetLightNightFactor();
		auto* device = scene->GetRenderDevice();
		auto* manager = CGlobals::GetViewportManager();
		auto* viewport = manager ? manager->GetActiveViewPort() : nullptr;
		if (night <= 0 || !device || !viewport || !depth->GetRHIRenderTarget())
			return;
		const auto& view = CGlobals::GetViewMatrixStack().SafeGetTop();
		const auto& proj = CGlobals::GetProjectionMatrixStack().SafeGetTop();
		if (proj._11 == 0 || proj._22 == 0 || proj._34 == 0)
			return;
		const bool glare = !normal;
		mesh_vertex_normal_tex2 vertices[6 * 128];
		unsigned count = 0;
		auto flush = [&]() {
			device->DrawPrimitiveUP(EPrimitiveType::TRIANGLELIST, count / 3, vertices, sizeof(vertices[0]));
			count = 0;
		};
		CEffectFile* effect = nullptr;
		for (const auto& sample : lights)
		{
			const float strength = night * (glare ? sample.strength : sample.copies);
			const auto& color = sample.color;
			const float yaw = sample.yaw;
			Vector3 center;
			ParaVec3TransformCoord(&center, &sample.position, &view);
			float size = sample.range;
			float left = 1, right = -1, bottom = 1, top = -1;
			if (glare)
			{
				if (center.z <= 0.1f) continue;
				float x = center.x * proj._11 / center.z + proj._31;
				float y = center.y * proj._22 / center.z + proj._32;
				if (fabsf(x) > 1 || fabsf(y) > 1) continue;
				size = (std::max)(0.0019f, (std::min)(0.01f, 0.095f / center.z));
				left = x - 36 * size * proj._11;
				right = x + 36 * size * proj._11;
				bottom = y - 13 * size * proj._22;
				top = y + 13 * size * proj._22;
			}
			else
			{
				if (center.z + size <= 0) continue;
				// Bound the downward lobe. The transverse cutoff is 1/sqrt(3.6).
				const Vector3 along = Vector3(sinf(yaw), 0, cosf(yaw)).TransformNormal(view) * size;
				const Vector3 across = Vector3(cosf(yaw), 0, -sinf(yaw)).TransformNormal(view) * (size * 0.53f);
				const Vector3 down = Vector3(0, -size, 0).TransformNormal(view);
				for (int c = 0; c < 8; ++c)
				{
					Vector3 v = center + ((c & 1) ? along : -along) + ((c & 2) ? across : -across);
					if (c & 4) v += down;
					float z = (std::max)(0.001f, v.z);
					float x = v.x * proj._11 / z + proj._31;
					float y = v.y * proj._22 / z + proj._32;
					left = (std::min)(left, x);
					right = (std::max)(right, x);
					bottom = (std::min)(bottom, y);
					top = (std::max)(top, y);
				}
			}
			left = (std::max)(left, -1.f); right = (std::min)(right, 1.f);
			bottom = (std::max)(bottom, -1.f); top = (std::min)(top, 1.f);
			if (left >= right || bottom >= top) continue;

			if (!effect)
			{
				CGlobals::GetEffectManager()->EndEffect();
				effect = CGlobals::GetAssetManager()->LoadEffectFile("deferredStreetLight", ":IDR_FX_DEFERRED_STREET_LIGHT");
				if (!effect) return;
				effect->LoadAsset();
				if (!effect->IsValid() || !effect->begin(false, 0, true)) return;
				viewport->ApplyViewport();
				device->SetVertexDeclaration(CGlobals::GetEffectManager()->GetVertexDeclaration(EffectManager::S0_POS_NORM_TEX0_TEX1));
				Vector2 scale, offset;
				viewport->GetViewportTransform(&scale, &offset);
				const bool flip = !device->GetCaps().topLeftScreenOrigin;
				const float midY = offset.y + 0.5f * scale.y;
				auto* params = effect->GetParamBlock();
				params->SetParameter("RoadProjection", Vector4(proj._11, proj._22, proj._31, proj._32));
				params->SetParameter("RoadUV", Vector4(0.5f * scale.x, (flip ? 0.5f : -0.5f) * scale.y,
					offset.x + 0.5f * scale.x, flip ? 1.f - midY : midY));
				params->SetParamByStringValue("matView", "mat4View");
				params->ApplyToEffect(effect);
				effect->SetTextureByName("tex1", depth);
				if (normal) effect->SetTextureByName("tex2", normal);
				if (!effect->BeginPass(glare ? 1 : 0, true))
				{
					effect->end(true);
					return;
				}
				effect->setTexture(1, depth);
				if (normal) effect->setTexture(2, normal);
			}
			auto vertex = [&](float x, float y) {
				return mesh_vertex_normal_tex2{Vector3(x, y, size), center,
					Vector2(color.x * strength, color.y * strength), Vector2(color.z * strength, yaw)};
			};
			vertices[count++] = vertex(left, bottom);
			vertices[count++] = vertex(right, bottom);
			vertices[count++] = vertex(left, top);
			vertices[count++] = vertex(left, top);
			vertices[count++] = vertex(right, bottom);
			vertices[count++] = vertex(right, top);
			if (count == sizeof(vertices) / sizeof(vertices[0])) flush();
		}
		if (effect)
		{
			if (count) flush();
			effect->EndPass(true);
			effect->end(true);
			device->SetTexture(1, nullptr);
			if (normal) device->SetTexture(2, nullptr);
		}
	}

	// A whole batch shares a shader and depth texture. Carry per-cone data
	// in vertices instead of updating the effect and issuing a draw per lamp.
	static void RenderLightBeams(DeferredLightPlan& plan, SceneState* scene, TextureEntity* depth)
	{
		if (plan.shafts.empty() || !depth || !depth->GetRHIRenderTarget()) return;
		auto* device = scene->GetRenderDevice();
		auto* manager = CGlobals::GetViewportManager();
		auto* viewport = manager ? manager->GetActiveViewPort() : nullptr;
		if (!device || !viewport) return;
		const auto& view = CGlobals::GetViewMatrixStack().SafeGetTop();
		const auto& proj = CGlobals::GetProjectionMatrixStack().SafeGetTop();
		if (proj._11 == 0 || proj._22 == 0 || proj._34 == 0) return;
		struct Vertex { Vector3 pos; Vector4 origin, axis, color; };
		if (!plan.beamLayout)
		{
			VertexElement layout[] = {
				{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
				{0, offsetof(Vertex, origin), D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
				{0, offsetof(Vertex, axis), D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1},
				{0, offsetof(Vertex, color), D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2},
				D3DDECL_END()
			};
			if (!device->CreateVertexDeclaration(layout, &plan.beamLayout)) return;
		}
		Vertex vertices[6 * 128];
		unsigned count = 0;
		auto flush = [&]() {
			device->DrawPrimitiveUP(EPrimitiveType::TRIANGLELIST, count / 3, vertices, sizeof(Vertex));
			count = 0;
		};
		CEffectFile* effect = nullptr;
		// A viewport is four square clip units. Spend the first eight
		// viewport equivalents at full reach, then smoothly shorten lower
		// priority cones. Source glows never move to a group centroid.
		constexpr float fullReachArea = 4.f * 8;
		constexpr float glowReserve = 4.f * 2;
		float remainingArea = 2 * fullReachArea;
		for (const auto& sample : plan.shafts)
		{
			// Near-camera halos can themselves cover the viewport.
			if (remainingArea <= -glowReserve) break;
			Vector3 origin;
			ParaVec3TransformCoord(&origin, &sample.position, &view);
			Vector3 axis = sample.direction.TransformNormal(view);
			if (axis.squaredLength() < 1e-6f) continue;
			axis.normalise();
			const float angle = (std::min)(sample.phi * 0.5f, 1.562f);
			const float slope = tanf(angle);
			const float reach = (std::max)(0.f, (std::min)(1.f, remainingArea / fullReachArea));
			const float range = sample.range * reach;
			const float aperture = (std::max)(0.015f, (std::min)(0.22f, sample.range * 0.003f));

			// A disk perpendicular to the beam has extent r*sqrt(1-axis_i^2)
			// on axis i. Project both end bounds, including near-plane crossings.
			float left = 1, right = -1, bottom = 1, top = -1;
			auto include = [&](const Vector3& p, const Vector3& ext) {
				for (float z : { (std::max)(0.0001f, p.z - ext.z), (std::max)(0.0001f, p.z + ext.z) })
				{
					left = (std::min)(left, (p.x - ext.x) * proj._11 / z + proj._31);
					right = (std::max)(right, (p.x + ext.x) * proj._11 / z + proj._31);
					bottom = (std::min)(bottom, (p.y - ext.y) * proj._22 / z + proj._32);
					top = (std::max)(top, (p.y + ext.y) * proj._22 / z + proj._32);
				}
			};
			const float radius = aperture * 25.f;
			if (reach <= 0 && origin.z <= 0) continue;
			include(origin, Vector3(radius, radius, radius));
			if (reach > 0)
			{
				const Vector3 end = origin + axis * range;
				const float rim = aperture + range * slope;
				auto extent = [rim](float a) { return rim * sqrtf((std::max)(0.f, 1.f - a * a)); };
				Vector3 ext(extent(axis.x), extent(axis.y), extent(axis.z));
				if (origin.z + radius <= 0 && end.z + ext.z <= 0) continue;
				include(end, ext);
			}
			left = (std::max)(left, -1.f); right = (std::min)(right, 1.f);
			bottom = (std::max)(bottom, -1.f); top = (std::min)(top, 1.f);
			if (left >= right || bottom >= top) continue;
			remainingArea -= (right - left) * (top - bottom);

			if (!effect)
			{
				CGlobals::GetEffectManager()->EndEffect();
				effect = CGlobals::GetAssetManager()->LoadEffectFile("deferredLightBeam", ":IDR_FX_DEFERRED_LIGHT_BEAM");
				if (!effect) return;
				effect->LoadAsset();
				if (!effect->IsValid() || !effect->begin(false, 0, true)) return;
				viewport->ApplyViewport();
				device->SetVertexDeclaration(plan.beamLayout);
				auto* params = effect->GetParamBlock();
				params->SetParameter("BeamRay", Vector4(1.f / proj._11, 1.f / proj._22, -proj._31 / proj._11, -proj._32 / proj._22));
				Vector2 scale, offset;
				viewport->GetViewportTransform(&scale, &offset);
				const bool flip = !device->GetCaps().topLeftScreenOrigin;
				const float midY = offset.y + 0.5f * scale.y;
				params->SetParameter("BeamUV", Vector4(0.5f * scale.x, (flip ? 0.5f : -0.5f) * scale.y,
					offset.x + 0.5f * scale.x, flip ? 1.f - midY : midY));
				params->ApplyToEffect(effect);
				effect->SetTextureByName("tex0", depth);
				if (!effect->BeginPass(0, true))
				{
					effect->end(true);
					return;
				}
				effect->setTexture(0, depth);
			}
			const float inner = (std::max)(0.f, (std::min)(sample.theta * 0.5f, angle));
			const Vector3 rgb = sample.color * sample.strength;
			auto vertex = [&](float x, float y) {
				return Vertex{ Vector3(x, y, aperture), Vector4(origin.x, origin.y, origin.z, range),
					Vector4(axis.x, axis.y, axis.z, slope), Vector4(rgb.x, rgb.y, rgb.z, tanf(inner) / slope) };
			};
			vertices[count++] = vertex(left, bottom);
			vertices[count++] = vertex(right, bottom);
			vertices[count++] = vertex(left, top);
			vertices[count++] = vertex(left, top);
			vertices[count++] = vertex(right, bottom);
			vertices[count++] = vertex(right, top);
			if (count == sizeof(vertices) / sizeof(vertices[0])) flush();
		}
		if (effect)
		{
			if (count) flush();
			effect->EndPass(true);
			effect->end(true);
			device->SetTexture(0, nullptr);
		}
	}

	void BlockWorldClient::DoPostRenderingProcessing(BlockRenderPass nRenderPass)
	{
		if (GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER)
		{
			if (nRenderPass == BlockRenderPass_Opaque)
			{
				// The NPL composite samples all three G-buffer attachments. Detach
				// them together, preserving the primary target and its depth buffer.
				if (auto* pDevice = CGlobals::GetRenderDevice())
				{
					const auto binding = pDevice->GetCurrentRenderTargetBinding();
					if (binding.count > 1)
						pDevice->SetRenderTargets(1, binding.targets, binding.depthStencilOverride);
				}

				if (!m_sPostProcessorCallbackScript.empty())
					CGlobals::GetNPLRuntime()->GetMainRuntimeState()->DoString(m_sPostProcessorCallbackScript.c_str(), (int)m_sPostProcessorCallbackScript.size());
				auto* scene = CGlobals::GetSceneState();
				if (m_deferredLights && scene && scene->IsDeferredShading() && !scene->listDeferredLightObjects.empty())
				{
					RenderLightBeams(*m_deferredLights, scene, m_render_target_depth_tex.get());
					RenderStreetLights(m_deferredLights->streaks, scene, m_render_target_depth_tex.get());
				}
				if (IsInBlockWorld())
					RenderDynamicBlocks();
				if (m_drawRealWorld && m_block_effect_real && !m_blockEffectLook && !(m_realWorldMode & (RealWorld::Semantics | RealWorld::Geometry)))
				{
					// Reuse the existing pane vertices after deferred lighting.
					// Draw the thin reflective surface over the visible interior.
					// The ordinary alpha test and all stock queues stay intact.
					for (auto* task : m_alphaTestRenderTasks)
						if (task->GetTemplateId() == 95 && task->GetMaterialId() <= 0 && !task->GetTemplate()->GetNormalMap())
							m_windowSurfaces.push_back(task);
					if (!m_windowSurfaces.empty())
					{
						RenderQueue(BlockRenderPass_AlphaBlended, &m_windowSurfaces, BLOCK_RENDER_FANCY_SHADER, true);
						m_windowSurfaces.clear();
					}
				}
				RestoreNormalShader();
			}
			else if (nRenderPass == BlockRenderPass_AlphaBlended)
			{
				m_deferredUnderwaterFog = false;
				if (!m_sPostProcessorAlphaCallbackScript.empty())
					CGlobals::GetNPLRuntime()->GetMainRuntimeState()->DoString(m_sPostProcessorAlphaCallbackScript.c_str(), (int)m_sPostProcessorAlphaCallbackScript.size());
			}
		}
	}

	bool BlockWorldClient::PrepareAllRenderTargets(bool bSetRenderTarget /*= true*/)
	{
		if (GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER)
		{
			RenderDevicePtr pDevice = CGlobals::GetRenderDevice();
			if (!pDevice || !CanUseAdvancedShading())
				return false;
			auto* ocean = CGlobals::GetOceanManager();
			if (ocean && ocean->OceanEnabled() && ocean->GetRenderTechnique() != COceanManager::OCEAN_TECH_CLOUD &&
				!CGlobals::GetEffectManager()->CheckLoadEffect(TECH_OCEAN_DEFERRED))
				return false;

			if (m_block_effect_fancy == 0)
			{
				m_block_effect_fancy = CGlobals::GetAssetManager()->LoadEffectFile("blockFancy", ":IDR_FX_MRT_BLOCKS");
				m_block_effect_fancy->LoadAsset();
				if (!m_block_effect_fancy->IsValid())
				{
					return false;
				}
			}
			else if (!m_block_effect_fancy->IsValid())
			{
				return false;
			}

			if (m_render_target_block_info == 0)
			{
				m_render_target_block_info = CGlobals::GetAssetManager()->LoadTexture("_BlockInfoRT", "_BlockInfoRT", TextureEntity::RenderTarget);
				m_render_target_block_info->LoadAsset();
			}

			if (m_render_target_depth_tex == 0)
			{
				m_render_target_depth_tex = CGlobals::GetAssetManager()->LoadTexture("_DepthTexRT_R32F", "_DepthTexRT_R32F", TextureEntity::RenderTarget);
				m_render_target_depth_tex->LoadAsset();
			}
			if (m_render_target_normal == 0)
			{
				m_render_target_normal = CGlobals::GetAssetManager()->LoadTexture("_NormalRT", "_NormalRT", TextureEntity::RenderTarget);
				m_render_target_normal->LoadAsset();
			}

			// Start using the variant when a worker has produced the first
			// detailed section. A shadow-only view may see none of the main
			// camera's sections. Keep both passes on the same effect then.
			bool detail = m_drawRealWorld || (m_realWorldMode && m_realWorldFaces);
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_BLOCK_FANCY,
				detail && m_block_effect_real ? m_block_effect_real.get() : m_block_effect_fancy.get());

			if (m_normal_mesh_effect_fancy == 0)
			{
				m_normal_mesh_effect_fancy = CGlobals::GetAssetManager()->LoadEffectFile("mesh_normal_fancy", ":IDR_FX_MRT_MESH_NORMAL");
				m_normal_mesh_effect_fancy->LoadAsset();
				if (!m_normal_mesh_effect_fancy->IsValid())
				{
					return false;
				}
			}
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL, m_normal_mesh_effect_fancy.get());
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_SHADOW, m_normal_mesh_effect_fancy.get());
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_CHARACTER, m_normal_mesh_effect_fancy.get());

			if (pDevice->GetCaps().supportsInstancing && !CGlobals::GetSettings().IsLowEndRenderDevice())
			{
				if (m_mesh_instanced_fancy == 0)
				{
					m_mesh_instanced_fancy = CGlobals::GetAssetManager()->LoadEffectFile("mesh_instanced_fancy", ":IDR_FX_MRT_MESH_NORMAL_INSTANCED");
					m_mesh_instanced_fancy->LoadAsset();
				}
				if (m_mesh_instanced_fancy && m_mesh_instanced_fancy->IsValid())
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_SIMPLE_MESH_NORMAL_INSTANCED, m_mesh_instanced_fancy.get());
				}
			}

			if (m_effect_light_point == 0)
			{
				m_effect_light_point = CGlobals::GetAssetManager()->LoadEffectFile("m_effect_light_point", ":IDR_FX_DEFERRED_POINT_LIGHTING");
				m_effect_light_point->LoadAsset();
			}
			if (m_effect_light_spot == 0)
			{
				m_effect_light_spot = CGlobals::GetAssetManager()->LoadEffectFile("m_effect_light_spot", ":IDR_FX_DEFERRED_SPOT_LIGHTING");
				m_effect_light_spot->LoadAsset();
			}
			if (m_effect_light_directional == 0)
			{
				m_effect_light_directional = CGlobals::GetAssetManager()->LoadEffectFile("m_effect_light_directional", ":IDR_FX_DEFERRED_DIRECTIONAL_LIGHTING");
				m_effect_light_directional->LoadAsset();
			}
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_LIGHT_POINT, m_effect_light_point.get());
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_LIGHT_SPOT, m_effect_light_spot.get());
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_LIGHT_DIRECTIONAL, m_effect_light_directional.get());

			if (m_bmax_model_effect_fancy == 0)
			{
				m_bmax_model_effect_fancy = CGlobals::GetAssetManager()->LoadEffectFile("bmax_model_effect_fancy", ":IDR_FX_MRT_BMAX_MODEL");
				m_bmax_model_effect_fancy->LoadAsset();
				if (!m_bmax_model_effect_fancy->IsValid())
				{
					return false;
				}
			}
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_BMAX_MODEL, GetBMaxEffect(false));

			if (!CGlobals::GetSettings().IsLowEndRenderDevice() && pDevice->GetCaps().GetMaxGpuSkinningBones() > 0)
			{
				if (m_character_skinned_fancy == 0)
				{
					m_character_skinned_fancy = CGlobals::GetAssetManager()->LoadEffectFile("character_skinned_fancy", ":IDR_FX_MRT_CHARACTER_SKINNED");
					m_character_skinned_fancy->LoadAsset();
				}
				if (m_character_skinned_fancy && m_character_skinned_fancy->IsValid())
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_CHARACTER_SKINNED, m_character_skinned_fancy.get());
				}

				if (m_bmax_skinned_fancy == 0)
				{
					m_bmax_skinned_fancy = CGlobals::GetAssetManager()->LoadEffectFile("bmax_skinned_fancy", ":IDR_FX_MRT_BMAX_MODEL_SKINNED");
					m_bmax_skinned_fancy->LoadAsset();
				}
				if (m_bmax_skinned_fancy && m_bmax_skinned_fancy->IsValid())
				{
					CGlobals::GetEffectManager()->MapHandleToEffect(TECH_BMAX_SKINNED, GetBMaxEffect(true));
				}
			}

			if (m_terrain_fancy == 0)
			{
				m_terrain_fancy = CGlobals::GetAssetManager()->LoadEffectFile("terrain_normal_fancy", ":IDR_FX_MRT_TERRAIN_NORMAL");
				m_terrain_fancy->LoadAsset();
				if (!m_terrain_fancy->IsValid())
				{
					return false;
				}
			}
			CGlobals::GetEffectManager()->MapHandleToEffect(TECH_TERRAIN, m_terrain_fancy.get());

			if (bSetRenderTarget)
			{
				IRHIRenderTarget* depthRT = m_render_target_depth_tex ? m_render_target_depth_tex->GetRHIRenderTarget() : nullptr;
				IRHIRenderTarget* blockInfoRT = m_render_target_block_info ? m_render_target_block_info->GetRHIRenderTarget() : nullptr;
				IRHIRenderTarget* normalRT = m_render_target_normal ? m_render_target_normal->GetRHIRenderTarget() : nullptr;
				if (!depthRT || !blockInfoRT || !normalRT)
					return false;

				static int nLastFrameCount = 0;
				const int curFrameCount = CGlobals::GetSceneState()->GetRenderFrameCount();
				const bool bIsNewFrame = (nLastFrameCount != curFrameCount);
				if (bIsNewFrame)
				{
					nLastFrameCount = curFrameCount;
					IRHIRenderTarget* gbufferRTs[3] = { depthRT, blockInfoRT, normalRT };
					// These targets have the same dimensions and clear value. Leave
					// scene color alone: it may already contain distant terrain.
					pDevice->SetClearColor(Color4f(0.f, 0.f, 0.f, 0.f));
					const auto api = pDevice->GetBackendType();
					bool cleared = false;
					if (api == ERHIBackend::OpenGL || api == ERHIBackend::Metal)
					{
						const bool bound = pDevice->PushRenderTargets(3, gbufferRTs);
						cleared = bound && pDevice->Clear(true, false, false);
						pDevice->PopRenderTarget();
					}
					if (!cleared)
					{
						for (IRHIRenderTarget* gbRT : gbufferRTs)
						{
							pDevice->PushRenderTarget(gbRT);
							pDevice->Clear(true, false, false);
							pDevice->PopRenderTarget();
						}
					}
				}

				IRHIRenderTarget* rt0 = pDevice->GetCurrentRenderTargetBinding().targets[0];
				const ERHIBackend backend = pDevice->GetBackendType();
				const bool supportsSwapchainMRT = (backend == ERHIBackend::D3D11 || backend == ERHIBackend::D3D12 || backend == ERHIBackend::Vulkan);
				if (rt0 == nullptr && !supportsSwapchainMRT)
				{
					// OpenGL/Metal/WebGPU default FBO 0 cannot attach offscreen MRT color attachments:
					// render into a dedicated screen-sized RT (distinct from _ColorRT used by FancyPostProcessing.lua).
					if (m_render_target_scene_color == 0)
					{
						m_render_target_scene_color = CGlobals::GetAssetManager()->LoadTexture("_DeferredSceneColorRT", "_DeferredSceneColorRT", TextureEntity::RenderTarget);
					}
					m_render_target_scene_color->LoadAsset();
					rt0 = m_render_target_scene_color->GetRHIRenderTarget();
					if (!rt0)
						return false;
					if (bIsNewFrame)
					{
						const bool copiedBackbuffer = pDevice->BlitRenderTarget(nullptr, rt0, nullptr, nullptr, false);
						pDevice->PushRenderTarget(rt0);
						if (!copiedBackbuffer)
						{
							LinearColor bg = CGlobals::GetScene() ? CGlobals::GetScene()->GetFogColor() : LinearColor(0.f, 0.f, 0.f, 0.f);
							pDevice->SetClearColor(Color4f(bg.r, bg.g, bg.b, bg.a));
						}
						pDevice->SetClearDepth(1.0f);
						pDevice->SetClearStencil(0);
						pDevice->Clear(!copiedBackbuffer, true, true);
						pDevice->PopRenderTarget();
					}
					m_bAutoBoundColorRT0 = true;
				}

				IRHIRenderTarget* mrtTargets[4] = { rt0, depthRT, blockInfoRT, normalRT };
				const bool hasOwnDepthAttachment = (rt0 != nullptr) &&
					(rt0->GetDepthTexture() != nullptr || backend == ERHIBackend::OpenGL);
				IRHIRenderTarget* depthStencilRT = hasOwnDepthAttachment ? rt0 : pDevice->GetCurrentRenderTargetBinding().depthStencilOverride;
				if (!pDevice->SetRenderTargets(4, mrtTargets, depthStencilRT))
					return false;

				CGlobals::GetSceneState()->SetDeferredShading(true);
				if (CGlobals::GetViewportManager() && CGlobals::GetViewportManager()->GetActiveViewPort())
					CGlobals::GetViewportManager()->GetActiveViewPort()->ApplyViewport();
			}
		}
		return true;
	}

	bool BlockWorldClient::DrawMultiFrameBlockWorld()
	{
		if (m_pMultiFrameRenderer)
			return m_pMultiFrameRenderer->Draw();
		return false;
	}

	void BlockWorldClient::SetPostProcessingScript(const char* sCallbackScript)
	{
		m_waterDepthEnabled = false;
		m_sPostProcessorCallbackScript = sCallbackScript;
	}

	void BlockWorldClient::SetPostProcessingAlphaScript(const char* sCallbackScript)
	{
		m_sPostProcessorAlphaCallbackScript = sCallbackScript;
	}

	Vector4 BlockWorldClient::UpdateWaterView()
	{
		auto* camera = CGlobals::GetScene()->GetCurrentCamera();
		if (!camera)
			return Vector4(0, 0, 0, 0);
		const Vector3 eye = camera->GetRenderEyePosition();
		auto* ocean = CGlobals::GetOceanManager();
		const float oceanDepth = ocean && ocean->OceanEnabled() ? (std::max)(0.f, ocean->GetWaterLevel() - eye.y) : 0.f;
		if (!IsInBlockWorld())
		{
			m_deferredUnderwaterFog = oceanDepth > 0.f;
			return Vector4(oceanDepth, static_cast<float>(CGlobals::GetGameTime()), eye.x, eye.z);
		}
		uint16_t x, z;
		int16_t y;
		BlockCommon::ConvertToBlockIndex(eye.x, eye.y, eye.z, x, y, z);
		int top = y;
		// Beyond this distance direct surface light is already extinguished.
		while (top < y + 48 && BlockConfig::IsBlockY(top))
		{
			auto* block = GetBlockTemplate(x, top, z);
			if (!block || block->GetCategoryID() != 8 || !block->IsMatchAttribute(BlockTemplate::batt_liquid))
				break;
			++top;
		}
		// The exposed liquid face sits at 80% of a block, as in GetWaterLevel.
		// Handle the air gap above it here too: the legacy overlay tests the entire voxel.
		m_deferredUnderwaterFog = top > y;
		const float depth = !m_deferredUnderwaterFog ? 0.f : (std::max)(0.f,
			BlockCommon::ConvertToRealPosition(x, top - 1, z, 4).y - BlockCoordinates::Scene().BlockSize() * 0.2f - eye.y);
		m_deferredUnderwaterFog = m_deferredUnderwaterFog || oceanDepth > 0.f;
		return Vector4((std::max)(depth, oceanDepth), static_cast<float>(CGlobals::GetGameTime()), eye.x, eye.z);
	}

	bool BlockWorldClient::CanTraceBlockGI()
	{
		auto* tracer = dynamic_cast<IBlockSkyRayTracer*>(CGlobals::GetRenderDevice());
		return tracer && tracer->SupportsBlockIrradiance();
	}

	void BlockWorldClient::ReleaseBlockGI()
	{
		if (m_giAtlas)
		{
			if (auto* tracer = dynamic_cast<IBlockSkyRayTracer*>(CGlobals::GetRenderDevice()))
				tracer->ReleaseBlockIrradiance();
			m_giAtlas->UnloadAsset();
			m_giAtlas.reset();
		}
		m_lastGITexture = nullptr;
		m_giPhase = 0;
	}

	bool BlockWorldClient::UpdateRayTracedGI()
	{
		using Tracer = IBlockSkyRayTracer;
		auto* tracer = dynamic_cast<Tracer*>(CGlobals::GetRenderDevice());
		if (!m_lastSkyTexture || !tracer || !tracer->SupportsBlockIrradiance()) return false;
		if (!m_giAtlas)
		{
			m_giAtlas = CGlobals::GetAssetManager()->LoadTexture("_BlockGI_HDR", "_BlockGI_HDR", TextureEntity::RenderTarget);
			if (!m_giAtlas) return false;
			using Info = TextureEntity::TextureInfo;
			m_giAtlas->SetTextureInfo(Info(Tracer::AtlasWidth, Tracer::AtlasHeight, Info::FMT_UNKNOWN, Info::TYPE_UNKNOWN));
			m_giAtlas->LoadAsset();
		}
		auto* rt = m_giAtlas->GetRHIRenderTarget();
		auto* target = rt ? rt->GetColorTexture() : nullptr;
		if (!target) return false;
		auto& light = CGlobals::GetScene()->GetSunLight();
		Vector3 sun = -light.GetSunDirection();
		float daylight = (std::max)(0.f, 1.f - fabsf(light.GetTimeOfDaySTD()) * 2.f);
		if (target != m_lastGITexture || (sun - m_giSun).length() > 0.025f || fabsf(daylight - m_giDaylight) > 0.025f)
			m_giPhase = 0;
		if (m_giPhase < 4)
		{
			if (!m_giPhase) { m_giSun = sun; m_giDaylight = daylight; }
			float lighting[] = { m_giSun.x, m_giSun.y, m_giSun.z, m_giDaylight };
			if (!tracer->TraceBlockIrradiance(target, lighting, m_giPhase)) { m_giPhase = 0; return false; }
			m_lastGITexture = target;
			++m_giPhase;
		}
		return true;
	}

	bool BlockWorldClient::CanTraceBlockSky()
	{
		auto* tracer = dynamic_cast<IBlockSkyRayTracer*>(CGlobals::GetRenderDevice());
		return tracer && tracer->SupportsBlockSkyTracing();
	}

	Vector4 BlockWorldClient::UpdateRayTracedSky()
	{
		using Tracer = IBlockSkyRayTracer;
		auto* tracer = dynamic_cast<Tracer*>(CGlobals::GetRenderDevice());
		if (!tracer || !IsInBlockWorld() || !tracer->SupportsBlockSkyTracing())
			return Vector4(0, 0, 0, 0);
		if (!m_skyAtlas)
		{
			m_skyAtlas = CGlobals::GetAssetManager()->LoadTexture("_BlockSky_R32F", "_BlockSky_R32F", TextureEntity::RenderTarget);
			if (!m_skyAtlas)
				return Vector4(0, 0, 0, 0);
			using Info = TextureEntity::TextureInfo;
			m_skyAtlas->SetTextureInfo(Info(Tracer::AtlasWidth, Tracer::AtlasHeight, Info::FMT_UNKNOWN, Info::TYPE_UNKNOWN));
			m_skyAtlas->LoadAsset();
		}
		auto* rt = m_skyAtlas->GetRHIRenderTarget();
		auto* target = rt ? rt->GetColorTexture() : nullptr;
		if (!target)
			return Vector4(0, 0, 0, 0);
		const auto& eye = GetEyeBlockId();
		auto anchor = [](int coord, int limit) {
			return (uint16_t)(std::max)(0, (std::min)(limit - Tracer::Side, ((coord + 2) / 4) * 4 - Tracer::Side / 2));
		};
		Uint16x3 origin(anchor(eye.x, 65536), BlockConfig::MinBlockY + anchor(eye.y - BlockConfig::MinBlockY, BlockConfig::MaxBlockY - BlockConfig::MinBlockY + 1), anchor(eye.z, 65536));
		auto now = std::chrono::steady_clock::now();
		if (target != m_lastSkyTexture || origin != m_skyOrigin || now >= m_nextSkyScan)
		{
			// Use the last published raster mesh. Unloaded and unmodified
			// cells retain the compact cube spans. Never trace both at once.
			std::vector<BlockRayQuad> quads;
			std::vector<BlockSkySpan> spans;
			auto collectSpans = [&](const auto& replaced)
			{
				Scoped_ReadLock<BlockReadWriteLock> lock(GetReadWriteLock());
				for (int y = 0; y < Tracer::Side; ++y)
					for (int z = 0; z < Tracer::Side; ++z)
					{
						int start = -1;
						uint32_t runMaterial = 0;
						for (int x = 0; x <= Tracer::Side; ++x)
						{
							auto* block = x < Tracer::Side ? GetBlockTemplate(origin.x + x, origin.y + y, origin.z + z) : nullptr;
							bool solid = block && !replaced((y*32+z)*32+x) && block->IsFullyOpaque() && block->IsMatchAttribute(BlockTemplate::batt_cubeModel)
								&& !block->IsMatchAttribute(BlockTemplate::batt_customModel | BlockTemplate::batt_alphaTestTexture | BlockTemplate::batt_blendedTexture);
							uint32_t material = 0;
							if (solid)
							{
								const int data = block->HasColorData() || block->IsColorData8Bits()
									? GetBlockData(origin.x + x, origin.y + y, origin.z + z) : 0;
								material = (block->GetBlockColor(data) & 0xffffff) | (uint32_t(block->GetLightValue()) << 24);
							}
							if (start >= 0 && (!solid || material != runMaterial))
							{
								spans.push_back({ (uint8_t)start, (uint8_t)y, (uint8_t)z, (uint8_t)(x - start), runMaterial });
								start = -1;
							}
							if (solid && start < 0) { start = x; runMaterial = material; }
						}
					}
			};
			if (m_realWorldMode & RealWorld::Ray)
			{
				std::bitset<Tracer::Side*Tracer::Side*Tracer::Side> covered;
				// Match the block tracer's material source. The raster pass
				// samples the active texture and rays use its block map tint.
				quads.reserve(m_skyQuads.size());
				for (int cy=origin.y>>4; cy<=((origin.y+31)>>4); ++cy)
				for (int cz=origin.z>>4; cz<=((origin.z+31)>>4); ++cz)
				for (int cx=origin.x>>4; cx<=((origin.x+31)>>4); ++cx)
				{
					auto* chunk = GetRenderableChunk(Int16x3(cx,cy,cz));
					if (!chunk) continue;
					const int dx=cx*16-origin.x, dy=cy*16-origin.y, dz=cz*16-origin.z;
					for (const auto& q : chunk->RealWorldRays())
					{
						int x=dx+(q.source&15), y=dy+(q.source>>8), z=dz+((q.source>>4)&15);
						if (x<0 || y<0 || z<0 || x>=32 || y>=32 || z>=32) continue;
						covered.set((y*32+z)*32+x);
						quads.emplace_back();
						auto& out = quads.back();
						out.surface = q.rgb | (uint32_t(q.face) << 24);
						for (int j = 0; j < 12; j += 3)
						{
							out.xyz[j] = dx + q.xyz[j];
							out.xyz[j+1] = dy + q.xyz[j+1];
							out.xyz[j+2] = dz + q.xyz[j+2];
						}
					}
				}
				collectSpans([&](int index) { return covered[index]; });
			}
			else
				collectSpans([](int) { return false; });
			if (target != m_lastSkyTexture || spans != m_skySpans || quads != m_skyQuads)
			{
				if (!tracer->TraceBlockSky(spans, target, quads))
					return Vector4(0, 0, 0, 0);
				m_giPhase = 0;
				m_skySpans.swap(spans);
				m_skyQuads.swap(quads);
				m_lastSkyTexture = target;
			}
			m_skyOrigin = origin;
			m_nextSkyScan = now + std::chrono::milliseconds(250);
		}
		float size = (float)BlockCoordinates::Scene().blockSize;
		Vector3 corner = BlockCommon::ConvertToRealPosition(origin.x, origin.y, origin.z)
			- Vector3(size, size, size) * 0.5f - CGlobals::GetScene()->GetRenderOrigin();
		return Vector4(corner.x, corner.y, corner.z, 1.f / size);
	}

	namespace
	{
		constexpr int kZigZagVolSide = 32;
		constexpr int kZigZagTexSize = 256;

		float SnapCleanBlockUV(float v)
		{
			const float grid[5] = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
			for (float g : grid)
			{
				if (std::fabs(v - g) < 0.015f)
					return g;
			}
			return v;
		}

		Uint16x3 ComputeNearCameraGridOrigin8(BlockWorldClient* world)
		{
			Uint16x3 refBlock = world->GetEyeBlockId();
			if (IScene* scene = CGlobals::GetScene())
			{
				if (CBaseCamera* cam = scene->GetCurrentCamera())
				{
					const Vector3 eye = cam->GetRenderEyePosition();
					const Vector3 lookAt = cam->GetLookAtPosition();
					const float distSq = (lookAt - eye).squaredLength();
					// In 3rd-person orbit mode, anchor on LookAt so 360-deg camera rotation keeps origin 100% stationary;
					// in 1st-person / fly mode, anchor slightly ahead of Eye.
					Vector3 focus = (distSq >= 2.25f && distSq <= 144.0f) ? lookAt : eye;
					int16_t signedY = 0;
					BlockCommon::ConvertToBlockIndex(focus.x, focus.y, focus.z, refBlock.x, signedY, refBlock.z);
					refBlock.y = static_cast<uint16_t>(signedY);
				}
			}
			auto anchor8 = [](int coord, int limit) -> int {
				const int snapped = ((coord + 4) / 8) * 8 - (kZigZagVolSide / 2);
				return (std::max)(0, (std::min)(limit - kZigZagVolSide, snapped));
			};
			const int ox = anchor8((int)refBlock.x, 65536);
			const int oyRel = anchor8((int)(int16_t)refBlock.y - BlockConfig::MinBlockY, BlockConfig::MaxBlockY - BlockConfig::MinBlockY + 1);
			const int oy = BlockConfig::MinBlockY + oyRel;
			const int oz = anchor8((int)refBlock.z, 65536);
			return Uint16x3((uint16_t)ox, (uint16_t)(int16_t)oy, (uint16_t)oz);
		}

		Vector4 BlockOriginToRenderSpaceVec4(const Uint16x3& origin, float verticalOffset)
		{
			const float fBlockSize = BlockCoordinates::Scene().BlockSize();
			const Vector3 renderOfs = CGlobals::GetScene()->GetRenderOrigin();
			const uint16_t renderBlockOfsX = (uint16_t)(renderOfs.x / fBlockSize);
			const uint16_t renderBlockOfsZ = (uint16_t)(renderOfs.z / fBlockSize);
			const float remainX = renderOfs.x - renderBlockOfsX * fBlockSize;
			const float remainZ = renderOfs.z - renderBlockOfsZ * fBlockSize;

			const float cornerX = (float)((int32_t)origin.x - (int32_t)renderBlockOfsX) * fBlockSize - remainX;
			const float cornerY = (float)(int32_t)(int16_t)origin.y * fBlockSize - renderOfs.y + verticalOffset;
			const float cornerZ = (float)((int32_t)origin.z - (int32_t)renderBlockOfsZ) * fBlockSize - remainZ;
			return Vector4(cornerX, cornerY, cornerZ, 1.0f / fBlockSize);
		}
	}

	void BlockWorldClient::ClearWaterRipples()
	{
		m_rainImpacts.clear();
		m_playerWaves.clear();
		m_rippleMap.reset();
		m_playerTracked = m_playerTouchingWater = false;
		m_wakeTravel = 0.f;
		m_lastRippleUpload = {};
	}

	void BlockWorldClient::SetWaterRipplesEnabled(bool enabled)
	{
		if (enabled != m_waterRipplesEnabled)
		{
			ClearWaterRipples();
			m_waterRipplesEnabled = enabled;
		}
	}

	static bool IsRippleWater(BlockTemplate* block)
	{
		return block && block->GetCategoryID() == 8 && block->IsMatchAttribute(BlockTemplate::batt_liquid);
	}

	bool BlockWorldClient::RecordRainImpact(float x, float y, float z)
	{
		if (!m_waterRipplesEnabled || !IsInBlockWorld()) return false;
		uint16_t bx, bz;
		int16_t by;
		BlockCommon::ConvertToBlockIndex(x, y - 0.05f * BlockCoordinates::Scene().BlockSize(), z, bx, by, bz);
		if (!IsRippleWater(GetBlockTemplate(bx, by, bz))) return false;
		if (m_rainImpacts.size() >= 512) m_rainImpacts.pop_front();
		m_rainImpacts.push_back({x, z, by, -1.f, RippleClock::now()});
		return true;
	}

	void BlockWorldClient::UpdatePlayerWake(RippleClock::time_point now)
	{
		auto* player = CGlobals::GetScene()->GetCurrentPlayer();
		if (!player)
		{
			m_playerTracked = false;
			return;
		}
		const auto pos = player->GetPosition();
		const Vector3 feet((float)pos.x, (float)pos.y, (float)pos.z);
		const float block = BlockCoordinates::Scene().BlockSize();
		const float bodyHeight = (std::max)(0.5f * block, player->GetPhysicsHeight());
		uint16_t bx, bz;
		int16_t by;
		BlockCommon::ConvertToBlockIndex(feet.x, feet.y - 0.15f * block, feet.z, bx, by, bz);
		const int maxY = (std::min)(int(BlockConfig::MaxBlockY), int(by + ceilf(bodyHeight / block) + 1));
		int top = by;
		if (!IsRippleWater(GetBlockTemplate(bx, top, bz))) ++top;
		const int first = top;
		while (top <= maxY && IsRippleWater(GetBlockTemplate(bx, top, bz))) ++top;
		const float depth = BlockCommon::ConvertToRealY(top) - 0.2f * block - feet.y;
		const bool touching = top > first && top <= maxY && depth >= -0.14f * block && depth <= bodyHeight
			&& !GetBlockTemplate(bx, top, bz);
		const Vector3 delta = feet - m_lastPlayerPos;
		const bool continuous = m_playerTracked && now - m_lastPlayerSample < std::chrono::milliseconds(500)
			&& delta.squaredLength() < 6.25f * block * block;
		if (!continuous) m_playerWaves.clear();
		if (continuous && touching)
		{
			const bool swimming = depth > 0.55f * bodyHeight;
			m_wakeTravel += sqrtf(delta.x * delta.x + delta.z * delta.z);
			if ((!m_playerTouchingWater || m_wakeTravel > (swimming ? 0.48f : 0.36f) * block)
				&& now - m_lastWake > std::chrono::milliseconds(160))
			{
				if (m_playerWaves.size() >= 6) m_playerWaves.pop_front();
				// A negative heading is a circular footfall. Swimmers leave two trailing wave arms.
				const float heading = swimming ? atan2f(delta.z, delta.x) / (2.f * MATH_PI) + 0.5f : -1.f;
				m_playerWaves.push_back({feet.x, feet.z, top - 1, heading, now});
				m_wakeTravel = 0;
				m_lastWake = now;
			}
		}
		else m_wakeTravel = 0;
		m_lastPlayerPos = feet;
		m_lastPlayerSample = now;
		m_playerTouchingWater = touching;
		m_playerTracked = true;
	}

	static Uint16x3 GetPrecipitationFocusBlockId(BlockWorldClient& world)
	{
		if (auto* scene = CGlobals::GetScene())
		{
			if (auto* weather = dynamic_cast<CWeatherEffect*>(scene->GetChildByName("WeatherEffect", false)))
			{
				if (weather->IsUseCustomSpawnCenter())
				{
					const Vector3& center = weather->GetSpawnCenter();
					Uint16x3 blockId(0, 0, 0);
					BlockCommon::ConvertToBlockIndex(center.x, center.y, center.z, blockId.x, blockId.y, blockId.z);
					return blockId;
				}
			}
		}
		return world.GetEyeBlockId();
	}

	Vector4 BlockWorldClient::UpdateWaterRipples()
	{
		const Vector4 inactive(0, 0, 0, 0);
		if (!m_waterRipplesEnabled || !IsInBlockWorld()) return inactive;
		const auto now = RippleClock::now();
		UpdatePlayerWake(now);
		while (!m_rainImpacts.empty() && now - m_rainImpacts.front().time >= std::chrono::milliseconds(650))
			m_rainImpacts.pop_front();
		while (!m_playerWaves.empty() && now - m_playerWaves.front().time >= std::chrono::milliseconds(1450))
			m_playerWaves.pop_front();
		if (m_rainImpacts.empty() && m_playerWaves.empty()) return inactive;
		const Uint16x3 eye = GetPrecipitationFocusBlockId(*this);
		constexpr int side = 32;
		const Uint16x3 origin((std::max)(0, int(eye.x) - side / 2), int16_t(eye.y) - 120, (std::max)(0, int(eye.z) - side / 2));
		if (!m_rippleMap)
		{
			m_rippleMap = CGlobals::GetAssetManager()->LoadTexture("_WaterRipples_32bits", "_WaterRipples_32bits", TextureEntity::StaticTexture);
			if (!m_rippleMap) return inactive;
			m_rippleMap->SetState(AssetEntity::ASSET_STATE_CACHE);
			m_rippleMap->SetLocalFileName("");
		}
		if (origin != m_rippleOrigin || now - m_lastRippleUpload >= std::chrono::milliseconds(24))
		{
			// Rows 0..31 store real rain contacts. The last row holds independent wake events.
			uint32_t pixels[side * (side + 1)] = {};
			const float block = BlockCoordinates::Scene().BlockSize();
			auto pack = [](unsigned r, unsigned g, unsigned a) { return (a << 24) | (r << 16) | (g << 8) | r; };
			auto write = [&](const RippleImpact& hit, int wake) {
				const float x = hit.x / block - origin.x, z = hit.z / block - origin.z;
				const int y = hit.y - (int16_t)origin.y;
				if (x < 0 || z < 0 || x >= side || z >= side || y < 0 || y > 255) return;
				const float age = std::chrono::duration<float>(now - hit.time).count();
				const unsigned remaining = 255 - (unsigned)(254.f * age / (wake >= 0 ? 1.45f : 0.65f));
				const unsigned subcell = (unsigned)((x - floorf(x)) * 16) + 16 * (unsigned)((z - floorf(z)) * 16);
				if (wake >= 0)
				{
					auto* pair = pixels + side * side + 2 * wake;
					pair[0] = pack((unsigned)x, (unsigned)z, remaining);
					pair[1] = pack(subcell, y, hit.heading >= 0.f ? 1u + (unsigned)(hit.heading * 254.f) : 0u);
				}
				else pixels[(int)z * side + (int)x] = pack(subcell, y, remaining);
			};
			for (const auto& hit : m_rainImpacts) write(hit, -1);
			for (int i = 0; i < (int)m_playerWaves.size(); ++i) write(m_playerWaves[i], i);
			ParaImage img;
			if (!img.initWithRawData(reinterpret_cast<const uint8_t*>(pixels), sizeof(pixels), side, side + 1, 32, false)
				|| !m_rippleMap->LoadFromImage(&img, 1, PixelFormat::A8R8G8B8)) return inactive;
			m_rippleMap->SetSamplerStateBlocky(true);
			m_rippleOrigin = origin;
			m_lastRippleUpload = now;
		}
		return BlockOriginToRenderSpaceVec4(origin, GetVerticalOffset());
	}

	// One texel per XZ column. The height map includes transparent roofs and
	// geometry above the camera or outside the view frustum.
	Vector4 BlockWorldClient::UpdateRainHeightMap()
	{
		const Vector4 unavailable(0, 0, 0, 0);
		if (!IsInBlockWorld() || !CGlobals::GetScene() || BlockCoordinates::Scene().BlockSize() <= 0.f)
			return unavailable;
		constexpr int side = 64;
		const Uint16x3 eye = GetPrecipitationFocusBlockId(*this);
		auto anchor = [side](int coord) { return (std::max)(0, (std::min)(65536 - side, ((coord + 4) / 8) * 8 - side / 2)); };
		const Uint16x3 origin(anchor(eye.x), static_cast<uint16_t>(BlockConfig::MinBlockY), anchor(eye.z));
		const auto now = std::chrono::steady_clock::now();
		if (!m_rainHeights)
		{
			m_rainHeights = CGlobals::GetAssetManager()->LoadTexture("_RainHeights_32bits", "_RainHeights_32bits", TextureEntity::StaticTexture);
			if (!m_rainHeights)
				return unavailable;
			m_rainHeights->SetState(AssetEntity::ASSET_STATE_CACHE);
			m_rainHeights->SetLocalFileName("");
		}
		if (m_rainColumns.empty() || origin != m_rainOrigin || now >= m_nextRainScan)
		{
			const bool first = m_rainColumns.empty();
			m_rainColumns.resize(side * side);
			bool changed = first;
			for (int z = 0; z < side; ++z)
			{
				for (int x = 0; x < side; ++x)
				{
					const auto* column = GetHighestBlock(origin.x + x, origin.z + z);
					const int y = column ? column->GetMaxHeight() : BlockConfig::MinBlockY - 1;
					const unsigned height = BlockConfig::IsBlockY(y) ? y - BlockConfig::MinBlockY : 65535u;
					// Duplicate the low byte in R and B for both RGBA and BGRA uploads.
					uint32_t pixel = 0xff000000u | ((height & 255u) << 16) | height;
					auto& saved = m_rainColumns[z * side + x];
					changed |= saved != pixel;
					saved = pixel;
				}
			}
			if (changed)
			{
				ParaImage image;
				if (!image.initWithRawData(reinterpret_cast<const uint8_t*>(m_rainColumns.data()), side * side * 4, side, side, 32, false) ||
					!m_rainHeights->LoadFromImage(&image, 1, PixelFormat::A8R8G8B8))
				{
					m_rainColumns.clear();
					return unavailable;
				}
				m_rainHeights->SetSamplerStateBlocky(true);
			}
			m_rainOrigin = origin;
			m_nextRainScan = now + std::chrono::milliseconds(150);
		}
		return BlockOriginToRenderSpaceVec4(origin, GetVerticalOffset());
	}

	Vector4 BlockWorldClient::GetNearBlockGridOrigin()
	{
		const float fBlockSize = BlockCoordinates::Scene().BlockSize();
		if (!IsInBlockWorld() || !CGlobals::GetScene() || fBlockSize <= 0.f)
			return Vector4(0.f, 0.f, 0.f, 0.f);
		return BlockOriginToRenderSpaceVec4(ComputeNearCameraGridOrigin8(this), GetVerticalOffset());
	}

	uint8_t BlockWorldClient::EnsureTerrainZigZagTileSlot(BlockTemplate* pTemplate, uint32_t userData, bool isSide, bool& outAtlasDirty)
	{
		if (!pTemplate)
			return 0;
		const uint32_t key = ((uint32_t)pTemplate->GetID() << 5) | ((userData & 0x0fu) << 1) | (isSide ? 1u : 0u);
		auto it = m_zigzagTileSlotCache.find(key);
		if (it != m_zigzagTileSlotCache.end())
			return it->second;

		if (m_terrainZigZagPixels.size() != kZigZagTexSize * kZigZagTexSize * 4)
			m_terrainZigZagPixels.assign(kZigZagTexSize * kZigZagTexSize * 4, 0);

		const uint8_t slot = (m_zigzagNextSlot < 32) ? m_zigzagNextSlot++ : 31;
		m_zigzagTileSlotCache[key] = slot;
		outAtlasDirty = true;

		const int tileOriginX = (slot & 7) * 32;
		const int tileOriginY = 128 + (slot >> 3) * 32;

		const Color mapCol = pTemplate->GetMapColor();
		uint8_t fallbackR = (uint8_t)((mapCol >> 16) & 0xffu);
		uint8_t fallbackG = (uint8_t)((mapCol >> 8) & 0xffu);
		uint8_t fallbackB = (uint8_t)(mapCol & 0xffu);

		std::vector<uint8_t> decodedRGBA;
		int imgW = 0;
		int imgH = 0;
		if (TextureEntity* texEnt = pTemplate->GetTexture0(userData))
		{
			std::string texPath = texEnt->GetLocalFileName();
			if (texPath.empty())
				texPath = texEnt->GetKey();
			if (!texPath.empty())
			{
				CParaFile file(texPath.c_str());
				if (!file.isEof() && file.getSize() > 0)
				{
					ParaImage img;
					if (img.initWithImageData(reinterpret_cast<const unsigned char*>(file.getBuffer()), static_cast<size_t>(file.getSize())))
					{
						imgW = static_cast<int>(img.getWidth());
						imgH = static_cast<int>(img.getHeight());
						if (imgW > 0 && imgH > 0)
						{
							if (img.getRenderFormat() == PixelFormat::A8R8G8B8 && img.getData())
							{
								decodedRGBA.assign(img.getData(), img.getData() + (size_t)imgW * (size_t)imgH * 4);
							}
							else if (img.getData())
							{
								unsigned char* conv = nullptr;
								size_t convLen = 0;
								if (ParaImage::convertDataToFormat(img.getData(), static_cast<size_t>(img.getDataLen()), img.getRenderFormat(), PixelFormat::A8R8G8B8, &conv, &convLen) == PixelFormat::A8R8G8B8 && conv)
								{
									decodedRGBA.assign(conv, conv + (size_t)imgW * (size_t)imgH * 4);
									free(conv);
								}
							}
						}
					}
				}
			}
		}

		float u0 = 0.0f, v0 = 1.0f;
		float u1 = 0.0f, v1 = 0.0f;
		float u2 = 1.0f, v2 = 0.0f;
		float u3 = 1.0f, v3 = 1.0f;
		BlockModel& bm = pTemplate->GetBlockModel();
		if (bm.GetVerticesCount() >= 8)
		{
			const BlockVertexCompressed* verts = bm.GetVerticesConst();
			const int base = isSide ? BlockModel::g_frtLB : BlockModel::g_topLB;
			u0 = SnapCleanBlockUV(verts[base + 0].texcoord[0]);
			v0 = SnapCleanBlockUV(verts[base + 0].texcoord[1]);
			u1 = SnapCleanBlockUV(verts[base + 1].texcoord[0]);
			v1 = SnapCleanBlockUV(verts[base + 1].texcoord[1]);
			u2 = SnapCleanBlockUV(verts[base + 2].texcoord[0]);
			v2 = SnapCleanBlockUV(verts[base + 2].texcoord[1]);
			u3 = SnapCleanBlockUV(verts[base + 3].texcoord[0]);
			v3 = SnapCleanBlockUV(verts[base + 3].texcoord[1]);
		}

		for (int ty = 0; ty < 32; ++ty)
		{
			const float fv = (ty + 0.5f) / 32.0f;
			for (int tx = 0; tx < 32; ++tx)
			{
				const float fu = (tx + 0.5f) / 32.0f;
				uint8_t r = fallbackR, g = fallbackG, b = fallbackB;
				if (!decodedRGBA.empty() && imgW > 0 && imgH > 0)
				{
					const float su = (u0 + (u3 - u0) * fu) + ((u1 + (u2 - u1) * fu) - (u0 + (u3 - u0) * fu)) * fv;
					const float sv = (v0 + (v3 - v0) * fu) + ((v1 + (v2 - v1) * fu) - (v0 + (v3 - v0) * fu)) * fv;
					const int sx = (std::max)(0, (std::min)(imgW - 1, (int)(su * (float)imgW)));
					const int sy = (std::max)(0, (std::min)(imgH - 1, (int)(sv * (float)imgH)));
					const size_t srcIdx = ((size_t)sy * (size_t)imgW + (size_t)sx) * 4;
					r = decodedRGBA[srcIdx + 0];
					g = decodedRGBA[srcIdx + 1];
					b = decodedRGBA[srcIdx + 2];
				}
				const size_t dstIdx = ((size_t)(tileOriginY + ty) * kZigZagTexSize + (size_t)(tileOriginX + tx)) * 4;
				m_terrainZigZagPixels[dstIdx + 0] = r;
				m_terrainZigZagPixels[dstIdx + 1] = g;
				m_terrainZigZagPixels[dstIdx + 2] = b;
				m_terrainZigZagPixels[dstIdx + 3] = 255;
			}
		}
		return slot;
	}

	Vector4 BlockWorldClient::UpdateTerrainZigZagVolume()
	{
		if (!m_terrainZigZagEnabled && !m_blockBevelEnabled)
			return Vector4(0.f, 0.f, 0.f, 0.f);

		const float fBlockSize = BlockCoordinates::Scene().BlockSize();
		if (!IsInBlockWorld() || !CGlobals::GetScene() || !CGlobals::GetAssetManager() || fBlockSize <= 0.f)
			return Vector4(0.f, 0.f, 0.f, 0.f);

		if (!m_terrainZigZagTex)
		{
			m_terrainZigZagTex = CGlobals::GetAssetManager()->LoadTexture("_TerrainZigZag_32bits", "_TerrainZigZag_32bits", TextureEntity::StaticTexture);
			if (!m_terrainZigZagTex)
				return Vector4(0.f, 0.f, 0.f, 0.f);
			m_terrainZigZagTex->SetState(AssetEntity::ASSET_STATE_CACHE);
			m_terrainZigZagTex->SetLocalFileName("");
		}

		if (m_terrainZigZagPixels.size() != kZigZagTexSize * kZigZagTexSize * 4)
			m_terrainZigZagPixels.assign(kZigZagTexSize * kZigZagTexSize * 4, 0);

		const Uint16x3 origin = ComputeNearCameraGridOrigin8(this);
		const auto now = std::chrono::steady_clock::now();
		const bool needsUploadInit = !m_terrainZigZagTex->IsInitialized() || !m_bHasZigZagOrigin;

		if (needsUploadInit || origin != m_zigzagOrigin || now >= m_nextZigZagScan)
		{
			bool atlasDirty = false;
			bool volumeDirty = false;
			constexpr int kPad = kZigZagVolSide + 2;
			std::vector<uint8_t> solidPad((size_t)kPad * kPad * kPad, 0);
			std::vector<uint8_t> codes((size_t)kZigZagVolSide * kZigZagVolSide * kZigZagVolSide, 0);
			std::vector<uint8_t> topSlots((size_t)kZigZagVolSide * kZigZagVolSide * kZigZagVolSide, 0);
			std::vector<uint8_t> sideSlots((size_t)kZigZagVolSide * kZigZagVolSide * kZigZagVolSide, 0);

			const int baseX = (int)origin.x;
			const int baseY = (int)(int16_t)origin.y;
			const int baseZ = (int)origin.z;

			{
				Scoped_ReadLock<BlockReadWriteLock> lock(GetReadWriteLock());
				for (int dy = -1; dy <= kZigZagVolSide; ++dy)
				{
					const int wy = baseY + dy;
					if (wy < BlockConfig::MinBlockY || wy > BlockConfig::MaxBlockY)
						continue;
					for (int dz = -1; dz <= kZigZagVolSide; ++dz)
					{
						const int wz = baseZ + dz;
						if (wz < 0 || wz >= 65536)
							continue;
						for (int dx = -1; dx <= kZigZagVolSide; ++dx)
						{
							const int wx = baseX + dx;
							if (wx < 0 || wx >= 65536)
								continue;

							BlockTemplate* tpl = GetBlockTemplate((uint16_t)wx, (uint16_t)(int16_t)wy, (uint16_t)wz);
							const bool solid = tpl && tpl->IsFullyOpaque() && tpl->IsMatchAttribute(BlockTemplate::batt_cubeModel)
								&& !tpl->IsMatchAttribute(BlockTemplate::batt_customModel | BlockTemplate::batt_alphaTestTexture | BlockTemplate::batt_blendedTexture | BlockTemplate::batt_liquid);
							if (!solid)
								continue;

							solidPad[((size_t)(dy + 1) * kPad + (size_t)(dz + 1)) * kPad + (size_t)(dx + 1)] = 1;

							if (m_terrainZigZagEnabled && dx >= 0 && dx < kZigZagVolSide && dy >= 0 && dy < kZigZagVolSide && dz >= 0 && dz < kZigZagVolSide)
							{
								const uint8_t code = ComputeTerrainZigZagBlendCode(tpl, 0, 0);
								if (code > 0)
								{
									const size_t idx = ((size_t)dy * kZigZagVolSide + (size_t)dz) * kZigZagVolSide + (size_t)dx;
									codes[idx] = code;
									const uint8_t tSlot = EnsureTerrainZigZagTileSlot(tpl, 0, false, atlasDirty);
									const bool hasSeparateSide = tpl->IsMatchAttribute(BlockTemplate::batt_threeSideTex | BlockTemplate::batt_fourSideTex | BlockTemplate::batt_sixSideTex);
									const uint8_t sSlot = hasSeparateSide ? EnsureTerrainZigZagTileSlot(tpl, 0, true, atlasDirty) : tSlot;
									topSlots[idx] = tSlot;
									sideSlots[idx] = sSlot;
								}
							}
						}
					}
				}
			}

			for (int ly = 0; ly < kZigZagVolSide; ++ly)
			{
				const int tileX = (ly & 7) * kZigZagVolSide;
				const int tileY = (ly >> 3) * kZigZagVolSide;
				for (int lz = 0; lz < kZigZagVolSide; ++lz)
				{
					for (int lx = 0; lx < kZigZagVolSide; ++lx)
					{
						const size_t idx = ((size_t)ly * kZigZagVolSide + (size_t)lz) * kZigZagVolSide + (size_t)lx;
						const size_t pIdx = ((size_t)(ly + 1) * kPad + (size_t)(lz + 1)) * kPad + (size_t)(lx + 1);
						const bool isSolid = solidPad[pIdx] != 0;
						uint8_t mask = 0;
						if (isSolid)
						{
							mask |= 64u;
							if (!solidPad[pIdx + (size_t)kPad * kPad]) mask |= 1u;  // +Y exposed
							if (!solidPad[pIdx - (size_t)kPad * kPad]) mask |= 2u;  // -Y exposed
							if (!solidPad[pIdx + 1])                   mask |= 4u;  // +X exposed
							if (!solidPad[pIdx - 1])                   mask |= 8u;  // -X exposed
							if (!solidPad[pIdx + kPad])                mask |= 16u; // +Z exposed
							if (!solidPad[pIdx - kPad])                mask |= 32u; // -Z exposed
						}
						const uint8_t r = codes[idx];
						const uint8_t g = topSlots[idx];
						const uint8_t b = mask;
						const uint8_t a = sideSlots[idx];

						const size_t dst = ((size_t)(tileY + lz) * kZigZagTexSize + (size_t)(tileX + lx)) * 4;
						if (m_terrainZigZagPixels[dst + 0] != r ||
							m_terrainZigZagPixels[dst + 1] != g ||
							m_terrainZigZagPixels[dst + 2] != b ||
							m_terrainZigZagPixels[dst + 3] != a)
						{
							m_terrainZigZagPixels[dst + 0] = r;
							m_terrainZigZagPixels[dst + 1] = g;
							m_terrainZigZagPixels[dst + 2] = b;
							m_terrainZigZagPixels[dst + 3] = a;
							volumeDirty = true;
						}
					}
				}
			}

			if (needsUploadInit || atlasDirty || volumeDirty)
			{
				ParaImage img;
				bool uploaded = false;
				if (img.initWithRawData(m_terrainZigZagPixels.data(), m_terrainZigZagPixels.size(), kZigZagTexSize, kZigZagTexSize, 32, false))
				{
					uploaded = m_terrainZigZagTex->LoadFromImage(&img, 1, PixelFormat::A8R8G8B8);
				}
				m_terrainZigZagTex->SetSamplerStateBlocky(true);
				if (!uploaded)
				{
					const uint32_t pixelBytes = kZigZagTexSize * kZigZagTexSize * 4u;
					std::vector<uint8_t> bmp(54u + pixelBytes, 0);
					auto w16 = [&](size_t o, uint16_t v) { bmp[o] = (uint8_t)(v & 0xffu); bmp[o + 1] = (uint8_t)((v >> 8) & 0xffu); };
					auto w32 = [&](size_t o, uint32_t v) { bmp[o] = (uint8_t)(v & 0xffu); bmp[o + 1] = (uint8_t)((v >> 8) & 0xffu); bmp[o + 2] = (uint8_t)((v >> 16) & 0xffu); bmp[o + 3] = (uint8_t)((v >> 24) & 0xffu); };
					bmp[0] = 'B'; bmp[1] = 'M';
					w32(2, 54u + pixelBytes); w32(10, 54u); w32(14, 40u);
					w32(18, (uint32_t)kZigZagTexSize); w32(22, (uint32_t)(-kZigZagTexSize));
					w16(26, 1u); w16(28, 32u); w32(34, pixelBytes);
					uint8_t* dst = bmp.data() + 54;
					for (size_t i = 0; i + 3 < m_terrainZigZagPixels.size(); i += 4)
					{
						dst[i + 0] = m_terrainZigZagPixels[i + 2];
						dst[i + 1] = m_terrainZigZagPixels[i + 1];
						dst[i + 2] = m_terrainZigZagPixels[i + 0];
						dst[i + 3] = m_terrainZigZagPixels[i + 3];
					}
					m_terrainZigZagTex->UnloadAsset();
					m_terrainZigZagTex->LoadFromMemory(reinterpret_cast<const char*>(bmp.data()), (DWORD)bmp.size(), 1, PixelFormat::A8R8G8B8);
				}
			}

			m_zigzagOrigin = origin;
			m_bHasZigZagOrigin = true;
			m_nextZigZagScan = now + std::chrono::milliseconds(200);
		}

		return BlockOriginToRenderSpaceVec4(m_zigzagOrigin, GetVerticalOffset());
	}

	uint8_t BlockWorldClient::ComputeTerrainZigZagBlendCode(BlockTemplate* pTemplate, int32_t materialId, uint32_t userData) const
	{
		if (!pTemplate || materialId > 0 || pTemplate->GetCategoryID() != 0 || !pTemplate->IsFullyOpaque() ||
			!pTemplate->IsMatchAttribute(BlockTemplate::batt_cubeModel) ||
			pTemplate->IsMatchAttribute(BlockTemplate::batt_customModel | BlockTemplate::batt_alphaTestTexture |
				BlockTemplate::batt_blendedTexture | BlockTemplate::batt_liquid | BlockTemplate::batt_color_data))
		{
			return 0;
		}

		// Encode (priorityTier << 4) | subTypeId in [1..127]. 0 = excluded, 128..250 = material, 255 = legacy.
		switch (pTemplate->GetID())
		{
		// Tier 7: Lush surface cover (grass, snow, mycelium)
		case 62:  return (7 << 4) | 1;  // Grass
		case 26:  return (7 << 4) | 2;  // Lawn / Caodi
		case 52:  return (7 << 4) | 3;  // Snow
		case 5:   return (7 << 4) | 4;  // Snow_Block
		case 153: return (7 << 4) | 5;  // Mycelium
		case 63:  return (7 << 4) | 6;  // Top_Ice

		// Tier 5: Mossy / cultivated / organic earth
		case 145: return (5 << 4) | 1;  // Moss_Stone
		case 13:  return (5 << 4) | 2;  // Soil / Farmland
		case 186: return (5 << 4) | 3;  // Hay_Block

		// Tier 4: Loose soil, dirt, clay & sand
		case 55:  return (4 << 4) | 1;  // Dirt
		case 53:  return (4 << 4) | 2;  // Clay
		case 51:  return (4 << 4) | 3;  // Sand
		case 151: return (4 << 4) | 4;  // Soul_Sand
		case 11:  return (4 << 4) | 5;  // Earth2
		case 14:  return (4 << 4) | 6;  // Earth_Purple
		case 15:  return (4 << 4) | 7;  // Earth

		// Tier 3: Gravel & natural sandstone
		case 12:  return (3 << 4) | 1;  // Gravel
		case 4:   return (3 << 4) | 2;  // Sandstone
		case 170: return (3 << 4) | 3;  // Chiseled_Sandstone
		case 171: return (userData & 0xff00) == 0 ? ((3 << 4) | 4) : 0; // Unpainted Smooth_Sandstone

		// Tier 2: Natural rock, cobblestone & ores
		case 56:  return (2 << 4) | 1;  // Stone
		case 58:  return (2 << 4) | 2;  // Cobblestone
		case 123: return (2 << 4) | 3;  // Bedrock
		case 150: return (2 << 4) | 4;  // Netherrack
		case 155: return (2 << 4) | 5;  // EndStone
		case 146: return (2 << 4) | 6;  // Obsidian
		case 54:  return (2 << 4) | 7;  // BlueStone
		case 57:  return (2 << 4) | 8;  // CyanStone
		case 60:  return (2 << 4) | 9;  // YellowStone
		case 72:  return (2 << 4) | 10; // White_Crackstone
		case 2:
		case 16:
		case 18:
		case 124:
		case 125:
		case 130:
		case 147:
		case 158:
			return (uint8_t)((2 << 4) | (11 + (pTemplate->GetID() % 5)));
		default:
			return 0;
		}
	}

	bool BlockWorldClient::UpdateRayTracedReflections()
	{
		auto* tracer = dynamic_cast<IBlockSkyRayTracer*>(CGlobals::GetRenderDevice());
		if (!tracer || !m_lastSkyTexture || !GetUseWaterReflection() || !m_render_target_depth_tex ||
			!m_render_target_normal || !m_render_target_block_info) return false;
		auto* mgr = CGlobals::GetEffectManager();
		auto* camera = mgr->GetScene()->GetCurrentCamera();
		auto* viewport = CGlobals::GetViewportManager()->GetActiveViewPort();
		if (!camera || !viewport) return false;
		if (!m_render_target_color_hdr)
			m_render_target_color_hdr = CGlobals::GetAssetManager()->LoadTexture("_ColorRT_HDR", "_ColorRT_HDR", TextureEntity::RenderTarget);
		if (!m_reflectionTexture)
			m_reflectionTexture = CGlobals::GetAssetManager()->LoadTexture("_BlockReflectionRT", "_BlockReflectionRT", TextureEntity::RenderTarget);
		auto color = [](TextureEntity* tex) -> IRHITexture* {
			auto* rt = tex ? tex->GetRHIRenderTarget() : nullptr;
			return rt ? rt->GetColorTexture() : nullptr;
		};
		BlockReflectionView view = {};
		const Matrix4 inverse = mgr->GetViewTransform().inverse();
		memcpy(view.inverseView, &inverse._11, sizeof(view.inverseView));
		float size = (float)BlockCoordinates::Scene().blockSize;
		Vector3 corner = BlockCommon::ConvertToRealPosition(m_skyOrigin.x, m_skyOrigin.y, m_skyOrigin.z)
			- Vector3(size, size, size) * 0.5f - CGlobals::GetScene()->GetRenderOrigin();
		view.volume[0] = corner.x; view.volume[1] = corner.y; view.volume[2] = corner.z; view.volume[3] = 1.f / size;
		Vector2 scale, offset;
		viewport->GetViewportTransform(&scale, &offset);
		view.viewport[0] = scale.x; view.viewport[1] = scale.y; view.viewport[2] = offset.x; view.viewport[3] = offset.y;
		view.lens[1] = tanf(camera->GetFieldOfView() * 0.5f);
		view.lens[0] = view.lens[1] * camera->GetAspectRatio();
		auto& light = CGlobals::GetScene()->GetSunLight();
		Vector3 sun = -light.GetSunDirection();
		view.sun[0] = sun.x; view.sun[1] = sun.y; view.sun[2] = sun.z;
		view.daylight = (std::max)(0.f, 1.f - fabsf(light.GetTimeOfDaySTD()) * 2.f);
		auto* scene = CGlobals::GetScene();
		auto* player = scene->GetCurrentPlayer();
		PlayerReflectionMesh mesh;
		if (player && player->IsVisible() && player->GetOpacity() > 0.f)
		{
			auto* anim = dynamic_cast<CParaXAnimInstance*>(player->GetAnimInstance());
			auto* state = scene->GetSceneState();
			const float distance = (player->GetPosition() - camera->GetEyePosition()).length();
			if (anim && state && distance <= size * IBlockSkyRayTracer::Side)
			{
				auto* previousObject = state->GetCurrentSceneObject();
				float previousDistance = state->GetCameraToCurObjectDistance();
				state->SetCurrentSceneObject(player);
				state->SetCameraToCurObjectDistance(distance);
				Matrix4 world;
				if (player->GetRenderMatrix(world, state->GetRenderFrameCount()) && anim->UpdateModel(state))
				{
					CGlobals::GetWorldMatrixStack().push(world);
					player->GetCharModelInstance()->Draw(state, nullptr, &mesh);
					CGlobals::GetWorldMatrixStack().pop();
				}
				state->SetCurrentSceneObject(previousObject);
				state->SetCameraToCurObjectDistance(previousDistance);
			}
		}
		return tracer->TraceBlockReflections(view, color(m_render_target_depth_tex.get()), color(m_render_target_normal.get()),
			color(m_render_target_block_info.get()), color(m_render_target_color_hdr.get()), color(m_reflectionTexture.get()), &mesh);
	}

	bool BlockWorldClient::CanUseAdvancedShading()
	{
		auto* pDevice = CGlobals::GetRenderDevice();
		if (!pDevice || pDevice->GetBackendType() == ERHIBackend::Null)
			return false;
		const RHIDeviceCaps& caps = pDevice->GetCaps();
		if (caps.IsLowEndDevice())
			return false;
		return caps.GetShaderModelMajor() >= 3 && caps.maxSimultaneousRTs >= 4 && caps.supportsFloatRenderTargets;
	}

	void BlockWorldClient::SetUseSunlightShadowMap(bool bEnable)
	{
		if (bEnable && CGlobals::GetSettings().IsLowEndRenderDevice())
			bEnable = false;
		m_bUseSunlightShadowMap = bEnable;
		if (GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER)
		{
			CShadowMap* pShadowMap = CGlobals::GetEffectManager()->GetShadowMap();
			if (pShadowMap != NULL)
			{
				CGlobals::GetScene()->SetShadow(m_bUseSunlightShadowMap);
			}
		}
	}

	bool BlockWorldClient::HasSunlightShadowMap()
	{
		return GetUseSunlightShadowMap() && CGlobals::GetScene()->IsShadowMapEnabled();
	}

	bool BlockWorldClient::GetUseSunlightShadowMap()
	{
		if (CGlobals::GetSettings().IsLowEndRenderDevice())
			return false;
		return m_bUseSunlightShadowMap;
	}

	void BlockWorldClient::SetUseWaterReflection(bool bEnable)
	{
		if (bEnable && CGlobals::GetSettings().IsLowEndRenderDevice())
			bEnable = false;
		m_bUseWaterReflection = bEnable;
	}

	bool BlockWorldClient::GetUseWaterReflection()
	{
		if (CGlobals::GetSettings().IsLowEndRenderDevice())
			return false;
		return m_bUseWaterReflection;
	}

	void BlockWorldClient::PrepareShadowCasters(CShadowMap* pShadowMap)
	{
		if (pShadowMap && GetBlockRenderMethod() == BLOCK_RENDER_FANCY_SHADER && GetUseSunlightShadowMap())
		{
			// TODO: add all shadow caster chunks within shadow radius.
			CShapeAABB aabb;
			Vector3 camWorldPos = CGlobals::GetSceneState()->vEye;
			Vector3 renderOrig = CGlobals::GetScene()->GetRenderOrigin();
			Vector3 vCenter = camWorldPos - renderOrig;
			float fRadius = min(CGlobals::GetScene()->GetShadowRadius(), 50.f);
			Vector3 vExtent(fRadius, fRadius, fRadius);
			aabb.SetCenterExtents(vCenter, vExtent);
			pShadowMap->AddShadowCasterPoint(aabb);
		}
	}

	void BlockWorldClient::RenderDynamicBlocks()
	{
		// no need to lock

		int nCount = (int)m_selectedBlockMap.size();
		for (int i = 0; i < nCount; ++i)
		{
			auto& select_group = m_selectedBlockMap[i];
			if (select_group.GetBlocks().size() > 0)
			{
				if (select_group.m_bWireFrame)
					RenderWireFrameBlock(i, select_group.m_fScaling, &select_group.m_color);
				else
					RenderSelectionBlock(i, select_group.m_fScaling, &select_group.m_color, select_group.m_bEnableBling);
			}
		}

		if (m_damageDegree > 0)
			RenderDamagedBlock();
	}

	BlockWorldClient* BlockWorldClient::GetInstance()
	{
		return g_pInstance;
	}

	void BlockWorldClient::GetMaxBlockHeightWatchingSky(uint16_t blockX_ws, uint16_t blockZ_ws, ChunkMaxHeight* pResult)
	{
		CBlockWorld::GetMaxBlockHeightWatchingSky(blockX_ws, blockZ_ws, pResult);
#ifndef NPLRUNTIME_SERVER
		ParaTerrain::CGlobalTerrain* pTerrain = CGlobals::GetGlobalTerrain();
		uint16_t mask = 0;
		if (pTerrain && pTerrain->TerrainRenderingEnabled())
		{
			for (int i = 0; i < 5; i++)
			{
				float x, z;
				if (i == 0)
				{
					x = blockX_ws * BlockCoordinates::Scene().BlockSize();
					z = blockZ_ws * BlockCoordinates::Scene().BlockSize();
				}
				else if (i == 1)
				{
					x = (blockX_ws + 1) * BlockCoordinates::Scene().BlockSize();
					z = blockZ_ws * BlockCoordinates::Scene().BlockSize();
				}
				else if (i == 2)
				{
					x = (blockX_ws - 1) * BlockCoordinates::Scene().BlockSize();
					z = blockZ_ws * BlockCoordinates::Scene().BlockSize();
				}
				else if (i == 3)
				{
					x = blockX_ws * BlockCoordinates::Scene().BlockSize();
					z = (blockZ_ws + 1) * BlockCoordinates::Scene().BlockSize();
				}
				else
				{
					x = blockX_ws * BlockCoordinates::Scene().BlockSize();
					z = (blockZ_ws - 1) * BlockCoordinates::Scene().BlockSize();
				}

				float elevation = pTerrain->GetElevation(x, z);
				if (elevation != -FLOAT_POS_INFINITY)
				{
					elevation -= GetVerticalOffset();
					int32 terrainBlockHeight = (int32)(elevation / BlockCoordinates::Scene().BlockSize());
					terrainBlockHeight = (std::max<int>)(BlockConfig::MinBlockY - 1,
						(std::min<int>)(BlockConfig::MaxBlockY, terrainBlockHeight));

					if (terrainBlockHeight > pResult[i].GetMaxHeight())
					{
						pResult[i].SetHeight((int16)terrainBlockHeight);
						mask |= (1 << i);
					}
				}
			}
		}
		pResult[5].SetHeight(mask);
#endif
	}

	void BlockWorldClient::UpdateVisibleChunks(bool bIsShadowPass /*= false*/)
	{
		static const bool useOcclusion = [] {
			const char* value = std::getenv("PE_SOFTWARE_OCCLUSION");
			return !(value && value[0] == '0' && !value[1]);
		}();
		m_visibleChunks.clear();
		if (m_activeChunkDim <= 0)
			return;

		Vector3 camWorldPos = CGlobals::GetSceneState()->vEye;
		Vector3 renderOrig = CGlobals::GetScene()->GetRenderOrigin();
		int nRenderFrameCount = CGlobals::GetSceneState()->GetRenderFrameCount();

		CCameraFrustum* frustum = nullptr;
		static CCameraFrustum caster_frustum;

		Vector3 camMin;
		Vector3 camMax;

		if (bIsShadowPass)
		{
			CShadowMap* pShadowMap = CGlobals::GetEffectManager() ? CGlobals::GetEffectManager()->GetShadowMap() : nullptr;
			if (!pShadowMap)
				return;
			frustum = &caster_frustum;
			Vector3 vCenter = camWorldPos - renderOrig;
			float fRadius = (std::min)(CGlobals::GetScene()->GetShadowRadius(), 50.f);

			frustum->UpdateFrustum(pShadowMap->GetViewProjMatrix());
			camMin = Vector3(vCenter.x - fRadius, vCenter.y - fRadius, vCenter.z - fRadius);
			camMax = Vector3(vCenter.x + fRadius, vCenter.y + fRadius, vCenter.z + fRadius);
		}
		else
		{
			auto* pCam = CGlobals::GetScene()->GetCurrentCamera();
			if (!pCam)
				return;
			frustum = pCam->GetFrustum();

			Vector3* frusCorner = frustum->vecFrustum;
			camMin = frusCorner[0];
			camMax = frusCorner[0];

			for (int i = 1; i < 8; i++)
			{
				Vector3& v = frusCorner[i];
				if (camMin.x > v.x) camMin.x = v.x;
				if (camMin.y > v.y) camMin.y = v.y;
				if (camMin.z > v.z) camMin.z = v.z;
				if (camMax.x < v.x) camMax.x = v.x;
				if (camMax.y < v.y) camMax.y = v.y;
				if (camMax.z < v.z) camMax.z = v.z;
			}
		}
		camMax += renderOrig;
		camMin += renderOrig;

		Uint16x3 camBlockPos;
		BlockCommon::ConvertToBlockIndex(camWorldPos.x, camWorldPos.y, camWorldPos.z, camBlockPos.x, camBlockPos.y, camBlockPos.z);
		SetEyeBlockId(camBlockPos);

		const int32 minActiveX = (std::max<int32>)(0, static_cast<int32>(m_minActiveChunkId_ws.x));
		const int32 maxActiveX = static_cast<int32>(m_minActiveChunkId_ws.x) + m_activeChunkDim - 1;
		const int32 minActiveZ = (std::max<int32>)(0, static_cast<int32>(m_minActiveChunkId_ws.z));
		const int32 maxActiveZ = static_cast<int32>(m_minActiveChunkId_ws.z) + m_activeChunkDim - 1;
		if (minActiveX > maxActiveX || minActiveZ > maxActiveZ)
			return;

		Uint16x3 rawStart, rawEnd;
		BlockCommon::ConvertToBlockIndex(camMin.x, camMin.y, camMin.z, rawStart.x, rawStart.y, rawStart.z);
		BlockCommon::ConvertToBlockIndex(camMax.x, camMax.y, camMax.z, rawEnd.x, rawEnd.y, rawEnd.z);

		const int32 startIdxX = (std::max<int32>)(minActiveX, static_cast<int32>(rawStart.x / 16) - 1);
		const int32 startIdxY = (std::max<int>)(BlockConfig::MinSectionY, BlockConfig::SectionY(rawStart.y) - 1);
		const int32 startIdxZ = (std::max<int32>)(minActiveZ, static_cast<int32>(rawStart.z / 16) - 1);

		const int32 endIdxX = (std::min<int32>)(maxActiveX, static_cast<int32>(rawEnd.x / 16) + 1);
		const int32 endIdxY = (std::min<int>)(BlockConfig::MaxSectionY, BlockConfig::SectionY(rawEnd.y) + 1);
		const int32 endIdxZ = (std::min<int32>)(maxActiveZ, static_cast<int32>(rawEnd.z / 16) + 1);

		const float fRenderDist = GetRenderDist() * BlockCoordinates::Scene().BlockSize();
		CShapeSphere sEyeSphere(camWorldPos - renderOrig, fRenderDist);
		const Vector3 vChunkSize(BlockCoordinates::Scene().ChunkSize(), BlockCoordinates::Scene().ChunkSize(), BlockCoordinates::Scene().ChunkSize());

		const int32 chunkX = GetEyeChunkId().x;
		const int32 chunkY = GetEyeChunkId().y;
		const int32 chunkZ = GetEyeChunkId().z;

		if (!bIsShadowPass)
		{
			Matrix4 matViewProj = Matrix4::IDENTITY;
			if (auto* pEffMgr = CGlobals::GetEffectManager())
			{
				matViewProj = pEffMgr->GetViewTransform() * pEffMgr->GetProjTransform();
			}
			m_lastMainEyePos = camWorldPos;
			m_lastMainViewProj = matViewProj;
			m_bHasLastMainCameraState = true;

			bool clipZeroToOne = true;
			if (auto* pDev = CGlobals::GetRenderDevice())
				clipZeroToOne = pDev->GetCaps().clipSpaceZeroToOne;
			if (useOcclusion) m_softwareOccluder.BeginFrame(matViewProj, camWorldPos, renderOrig, clipZeroToOne);
			else m_softwareOccluder.Reset();

		}

		const int radius = GetRenderDist() / 16 + 1;
		const int minX = (std::max)(startIdxX, chunkX - radius), maxX = (std::min)(endIdxX, chunkX + radius);
		const int minZ = (std::max)(startIdxZ, chunkZ - radius), maxZ = (std::min)(endIdxZ, chunkZ + radius);
		const int minY = (std::max)(startIdxY, chunkY - radius), maxY = (std::min)(endIdxY, chunkY + radius);
		m_renderCandidates.clear();
		for (int rz = minZ >> 5; rz <= (maxZ >> 5); ++rz)
			for (int rx = minX >> 5; rx <= (maxX >> 5); ++rx)
			{
				auto* region = GetRegion(rx, rz);
				if (region && !region->IsLocked()) region->GetOccupiedSections(minX, minY, minZ, maxX, maxY, maxZ, m_renderCandidates);
			}
		m_sectionsByDistance.resize(radius + 1);
		for (auto& ring : m_sectionsByDistance) ring.clear();
		for (const auto& p : m_renderCandidates)
		{
			const int dist = (std::max)(abs(p.x - chunkX), (std::max)(abs(p.y - chunkY), abs(p.z - chunkZ)));
			m_sectionsByDistance[dist].push_back(p);
		}
		for (int dist = 0; dist <= radius; ++dist)
		{
			for (const auto& candidate : m_sectionsByDistance[dist])
			{
				const int x = candidate.x, y = candidate.y, z = candidate.z;
				Vector3 worldMin = BlockCommon::ConvertToRealPosition(x * 16, y * 16, z * 16, 7);
				CShapeAABB box;
				box.SetMinMax(worldMin - renderOrig, worldMin - renderOrig + vChunkSize);
				CShapeBox bounds;
				bounds.SetMinMax(worldMin - renderOrig, worldMin - renderOrig + vChunkSize);
				if (!frustum->TestBox(&box) || !bounds.Intersect(sEyeSphere) || (useOcclusion && !bIsShadowPass && dist > 1 && m_softwareOccluder.IsRenderAABBOccluded(box))) continue;
				auto& chunk = GetActiveChunk(x, y, z);
				if (!chunk.IsNearbyChunksLoaded()) continue;
				// Keep new sections in the list through their first upload, which happens after culling.
				if (chunk.IsDirty() || chunk.GetTotalFaceCount() || !chunk.IsReadyOrEmpty() || chunk.ShouldRebuildRenderBuffer(this, false, true))
					AddToVisibleChunk(chunk, dist, nRenderFrameCount);
				if (useOcclusion && !bIsShadowPass && dist <= 8 && !chunk.IsDirty())
				{
					chunk.RefreshVisibilityCache(this);
					Vector3 minCorner, maxCorner;
					if (chunk.GetOpaqueOccluderBoxWS(minCorner, maxCorner))
						m_softwareOccluder.RasterizeOccluderWorldAABB(minCorner, maxCorner);
				}
			}
		}
		if (!bIsShadowPass)
		{
			if (useOcclusion) m_softwareOccluder.FinalizeHierarchy();
			m_isVisibleChunkDirty = false;
		}
	}

	void BlockWorldClient::AddToVisibleChunk(RenderableChunk& chunk, int nViewDist, int nRenderFrameCount)
	{
		if (m_realWorldMode || (m_realWorldCache && chunk.HasRequestedDetail()))
			chunk.SetRealWorldDetail(m_dwBlockRenderMethod == BLOCK_RENDER_FANCY_SHADER ? m_realWorldMode : 0, nViewDist, m_realWorldCache);
		chunk.SetChunkViewDistance((int16)nViewDist);
		chunk.SetViewIndex(static_cast<int>(m_visibleChunks.size()));
		chunk.SetRenderFrameCount(nRenderFrameCount);
		m_visibleChunks.push_back(&chunk);
	}

	void BlockWorldClient::ClearVisibleChunksToByteLimit(bool bIsShadowPass)
	{
		int nMaxChunkIndex = (int)m_visibleChunks.size();

		if (!bIsShadowPass)
		{
			int nCurrentVertexBufferSize = 0;
			for (int i = 0; i < nMaxChunkIndex; i++)
			{
				RenderableChunk* pRenderChunk = m_visibleChunks[i];
				int nBufferSize = pRenderChunk->GetLastBufferBytes();
				nCurrentVertexBufferSize += nBufferSize;
				if (nCurrentVertexBufferSize > GetMaxVisibleVertexBufferBytes())
				{
					nMaxChunkIndex = i + 1;
					m_visibleChunks.resize(nMaxChunkIndex);
					break;
				}
			}
		}
	}

	int BlockWorldClient::ClearActiveChunksToMemLimit(bool bIsShadowPass)
	{
		int nMaxChunkIndex = (int)m_visibleChunks.size();

		int nUsedBytes = (int)(RenderableChunk::GetVertexBufferPool()->GetTotalBufferBytes());

		int nBytesToRemove = nUsedBytes - GetVertexBufferSizeLimit();
		if (nBytesToRemove > 0 && m_realWorldCache)
		{
			// ReleaseBuffer returns storage to the unused pool. Reclaim it
			// before counting bytes again or visible blocks can be evicted
			// even when dropping standby meshes freed enough space.
			auto pool = RenderableChunk::GetVertexBufferPool();
			pool->TrimUnusedBuffers(0);
			if (pool->GetTotalBufferBytes() > size_t(GetVertexBufferSizeLimit()) && m_realWorldCache->bytes)
			{
				m_realWorldCache->Trim(0);
				pool->TrimUnusedBuffers(0);
			}
			nBytesToRemove = (int)pool->GetTotalBufferBytes() - GetVertexBufferSizeLimit();
		}
		if (nBytesToRemove > 0)
		{
			if (bIsShadowPass)
				return 0;
			static std::set<RenderableChunk*> m_safeVisibleChunks;
			static std::deque<RenderableChunk*> m_removableChunks;
			m_safeVisibleChunks.clear();
			m_removableChunks.clear();
			int nCurrentRenderFrame = (m_visibleChunks.size() > 0) ? m_visibleChunks[0]->GetRenderFrameCount() : 0;

			if (GetAlwaysInVertexBufferChunkRadius() > 0)
			{
				// add all always in cache chunks to safe chunks.
				int32 chunkX = GetEyeChunkId().x;
				int32 chunkY = GetEyeChunkId().y;
				int32 chunkZ = GetEyeChunkId().z;
				int32 nCacheRadius = GetAlwaysInVertexBufferChunkRadius();

				for (auto& entry : m_renderChunksByPosition)
				{
					const auto pos = entry.second->GetChunkPosWs();
					if (abs(pos.x-chunkX) <= nCacheRadius && abs(pos.y-chunkY) <= nCacheRadius && abs(pos.z-chunkZ) <= nCacheRadius)
						m_safeVisibleChunks.insert(entry.second);
				}
			}
			int nCurrentVertexBufferSize = 0;
			for (int i = 0; i < nMaxChunkIndex; i++)
			{
				RenderableChunk* pRenderChunk = m_visibleChunks[i];
				int nBufferSize = pRenderChunk->GetLastBufferBytes();
				nCurrentVertexBufferSize += nBufferSize;
				m_safeVisibleChunks.insert(pRenderChunk);
				if (nCurrentVertexBufferSize > GetVertexBufferSizeLimit())
				{
					nMaxChunkIndex = i + 1;
					// if memory is tight, remove chunks that is out of memory range.
					ChunkVertexBuilderManager::GetInstance().RemovePendingChunks(&m_safeVisibleChunks);
					break;
				}
			}

			for (auto* pChunk : m_activeChunks)
			{
			int nBufferSize = pChunk->GetVertexBufferBytes();
			if (nBufferSize > 0 && !pChunk->IsBuildingBuffer() && m_safeVisibleChunks.find(pChunk) == m_safeVisibleChunks.end())
			{
				if (nCurrentVertexBufferSize < GetVertexBufferSizeLimit())
				{
					// visible chunks has not exceed memory limit, we will put unused chunks to a sorted queue according to render frame count.
					if (m_removableChunks.empty() || m_removableChunks.back()->GetRenderFrameCount() > pChunk->GetRenderFrameCount() || (nCurrentRenderFrame == pChunk->GetRenderFrameCount() && m_removableChunks.back()->GetChunkViewDistance() < pChunk->GetChunkViewDistance()))
						m_removableChunks.push_back(pChunk);
					else
						m_removableChunks.push_front(pChunk);
				}
				else
				{
					// visible chunks already consumes too much memory, we will remove everything else
					if (nBytesToRemove > nBufferSize)
					{
						nBytesToRemove -= nBufferSize;
						pChunk->ClearChunkData();
					}
				}
			}
			}
			// m_removableChunks is sorted from newest chunk to oldest chunk.
			// we will remove oldest chunks first.
			while (!m_removableChunks.empty())
			{
				RenderableChunk* pChunk = m_removableChunks.back();
				int nBufferSize = pChunk->GetVertexBufferBytes();
				if (nBytesToRemove > nBufferSize)
				{
					nBytesToRemove -= nBufferSize;
					pChunk->ClearChunkData();
					m_removableChunks.pop_back();
				}
				else
					break;
			}
			m_removableChunks.clear();
		}
		return nMaxChunkIndex;
	}

	void BlockWorldClient::CheckRebuildVisibleChunks(bool bAsyncMode, bool bIsShadowPass)
	{
		int nMaxChunkIndex = ClearActiveChunksToMemLimit(bIsShadowPass);

		m_tempDirtyChunks.clear();
		for (int i = 0; i < nMaxChunkIndex; i++)
		{
			RenderableChunk* pRenderChunk = m_visibleChunks[i];
			BlockChunk* pChunk = pRenderChunk->GetChunk();
			if (pChunk /* && pChunk->IsLightingInitialized()*/)
			{
				if (pRenderChunk->ShouldRebuildRenderBuffer(this, true, false))
				{
					// new buffer first
					int nLastDelayTick = pRenderChunk->GetDelayedRebuildTick();
					int nViewDist = pRenderChunk->GetChunkViewDistance();
					if (nViewDist <= m_nNearCameraChunkDist)
						pRenderChunk->SetDelayedRebuildTick(nLastDelayTick + 3);
					else
						pRenderChunk->SetDelayedRebuildTick(nLastDelayTick + 1);
					m_tempDirtyChunks.push_back(pRenderChunk);
				}
				else if (pRenderChunk->ShouldRebuildRenderBuffer(this, false, true))
				{
					if (m_realWorldCache && pRenderChunk->DetailPending() && pRenderChunk->RestoreMeshIfReady(*pChunk))
						continue;
					// check update buffer.
					int nLastDelayTick = pRenderChunk->GetDelayedRebuildTick();
					int nViewDist = pRenderChunk->GetChunkViewDistance();
					if (nViewDist <= m_nNearCameraChunkDist)
						pRenderChunk->SetDelayedRebuildTick(nLastDelayTick + 2);
					else
						pRenderChunk->SetDelayedRebuildTick(nLastDelayTick + 1);
					m_tempDirtyChunks.push_back(pRenderChunk);
				}
			}
		}

		std::stable_sort(m_tempDirtyChunks.begin(), m_tempDirtyChunks.end(), [](RenderableChunk* a, RenderableChunk* b) {
			return (a->GetDelayedRebuildTick() > b->GetDelayedRebuildTick());
		});

		int nMaxBufferRebuildPerTick = GetMaxBufferRebuildPerTick();
#ifdef EMSCRIPTEN_SINGLE_THREAD
		const bool bBudgetSyncRebuild = m_bAsyncChunkMode && !m_bMovieOutputMode && !bIsShadowPass;
		const int64 nRebuildStartUS = bBudgetSyncRebuild ? GetTimeUS() : 0;
#endif
		for (RenderableChunk* pRenderChunk : m_tempDirtyChunks)
		{
			if (pRenderChunk->RebuildRenderBuffer(this, bAsyncMode))
			{
#ifdef PRINT_CHUNK_LOG
				if (pRenderChunk->IsDirty())
					OUTPUT_LOG("rebuild New chunk: pos(%d %d %d) ViewDist:%d  DelayCount:%d\n", pRenderChunk->GetChunkPosWs().x, pRenderChunk->GetChunkPosWs().y, pRenderChunk->GetChunkPosWs().z, pRenderChunk->GetChunkViewDistance(), pRenderChunk->GetDelayedRebuildTick());
				else
					OUTPUT_LOG("rebuild chunk: pos(%d %d %d) ViewDist:%d  DelayCount:%d\n", pRenderChunk->GetChunkPosWs().x, pRenderChunk->GetChunkPosWs().y, pRenderChunk->GetChunkPosWs().z, pRenderChunk->GetChunkViewDistance(), pRenderChunk->GetDelayedRebuildTick());
#endif
				m_nBufferRebuildCountThisTick++;
				if (bAsyncMode && pRenderChunk->HasRealWorldState() && pRenderChunk->DetailPending() && !pRenderChunk->IsDirty())
					nMaxBufferRebuildPerTick = (std::max)(16, GetMaxBufferRebuildPerTick());
				else if (pRenderChunk->GetChunkViewDistance() > GetNearCameraChunkDist())
				{
					// for far away blocks, we will only rebuild 1 per tick, instead of 3. just in case the view distance is set really high.
					nMaxBufferRebuildPerTick = GetMaxBufferRebuildPerTick_FarChunk();
				}
				if (bAsyncMode && m_nBufferRebuildCountThisTick >= nMaxBufferRebuildPerTick)
					break;
#ifdef EMSCRIPTEN_SINGLE_THREAD
				if (bBudgetSyncRebuild && (m_nBufferRebuildCountThisTick >= nMaxBufferRebuildPerTick || (GetTimeUS() - nRebuildStartUS) >= 4000))
					break;
#endif
			}
			else
				break;
		}
		m_tempDirtyChunks.clear();
	}

	std::vector<BlockRenderTask*>* BlockWorldClient::GetRenderQueueByPass(BlockRenderPass nRenderPass)
	{
		if (nRenderPass == BlockRenderPass_Opaque)
			return &m_solidRenderTasks;
		else if (nRenderPass == BlockRenderPass_AlphaTest)
			return &m_alphaTestRenderTasks;
		else if (nRenderPass == BlockRenderPass_ReflectedWater)
			return &m_reflectedWaterRenderTasks;
		else
			return &m_alphaBlendRenderTasks;
	}

	bool BlockWorldClient::IsMovieOutputMode() const
	{
		return m_bMovieOutputMode;
	}

	void BlockWorldClient::EnableMovieOutputMode(bool val)
	{
#ifdef WIN32
		if (m_bMovieOutputMode != val)
		{
			static int s_lastMaxCacheRegionCount = m_maxCacheRegionCount;
			static int s_nMaxBufferRebuildPerTick = m_nMaxBufferRebuildPerTick;
			static int s_nNearCameraChunkDist = m_nNearCameraChunkDist;
			static int s_nMaxBufferRebuildPerTick_FarChunk = m_nMaxBufferRebuildPerTick_FarChunk;

			m_bMovieOutputMode = val;
			if (m_bMovieOutputMode)
			{
				s_lastMaxCacheRegionCount = m_maxCacheRegionCount;
				s_nMaxBufferRebuildPerTick = m_nMaxBufferRebuildPerTick;
				s_nNearCameraChunkDist = m_nNearCameraChunkDist;
				s_nMaxBufferRebuildPerTick_FarChunk = m_nMaxBufferRebuildPerTick_FarChunk;
				m_maxCacheRegionCount = 64;
				m_nMaxBufferRebuildPerTick = 100;
				m_nNearCameraChunkDist = 20;
				m_nMaxBufferRebuildPerTick_FarChunk = 100;

				ChunkVertexBuilderManager::GetInstance().m_nMaxPendingChunks = 100;
				ChunkVertexBuilderManager::GetInstance().m_nMaxUploadingChunks = 100;
				ChunkVertexBuilderManager::GetInstance().m_nMaxChunksToUploadPerTick = 100;

				OUTPUT_LOG("movie output mode is on\n");
			}
			else
			{
				m_maxCacheRegionCount = s_lastMaxCacheRegionCount;
				m_nMaxBufferRebuildPerTick = s_nMaxBufferRebuildPerTick;
				m_nNearCameraChunkDist = s_nNearCameraChunkDist;
				m_nMaxBufferRebuildPerTick_FarChunk = s_nMaxBufferRebuildPerTick_FarChunk;

				ChunkVertexBuilderManager::GetInstance().m_nMaxPendingChunks = 4;
				ChunkVertexBuilderManager::GetInstance().m_nMaxUploadingChunks = 4;
				ChunkVertexBuilderManager::GetInstance().m_nMaxChunksToUploadPerTick = 8;

				OUTPUT_LOG("movie output mode is off\n");
			}
		}
#endif
	}

	void BlockWorldClient::UpdateActiveChunk()
	{
		UpdateActiveChunkRange(m_activeChunkDim / 2 > 32 && !IsServerWorld());
		UpdateRegionCache();
	}

	void BlockWorldClient::UpdateRegionCache()
	{
		// Release old terrain over successive frames after travel or a radius change.
		m_trimRegionCache = !IsServerWorld();
	}

	int BlockWorldClient::GetVertexBufferSizeLimit() const
	{
		return m_nVertexBufferSizeLimit;
	}

	void BlockWorldClient::SetVertexBufferSizeLimit(int val)
	{
		m_nVertexBufferSizeLimit = val;
		if (m_realWorldCache) SetRealWorldCacheMB(m_realWorldCacheMB);
	}

	IAttributeFields* BlockWorldClient::GetChildAttributeObject(const char * sName)
	{
		std::string strName = sName;
		if (strName == "ChunkVertexBuilderManager")
		{
			return &(ChunkVertexBuilderManager::GetInstance());
		}
		else if (strName == "LightGrid")
		{
			return &(GetLightGrid());
		}
		else if (strName == "CMultiFrameBlockWorldRenderer")
		{
			return m_pMultiFrameRenderer;
		}
		else
			return CBlockWorld::GetChildAttributeObject(sName);
	}

	int BlockWorldClient::GetChildAttributeColumnCount()
	{
		return 2;
	}

	IAttributeFields* BlockWorldClient::GetChildAttributeObject(int nRowIndex, int nColumnIndex /*= 0*/)
	{
		if (nColumnIndex == 1)
		{
			if (nRowIndex == 0)
				return &(GetLightGrid());
			else if (nRowIndex == 1)
				return &(ChunkVertexBuilderManager::GetInstance());
			else if (nRowIndex == 2)
				return m_pMultiFrameRenderer;
		}
		return CBlockWorld::GetChildAttributeObject(nRowIndex, nColumnIndex);
	}

	int BlockWorldClient::GetChildAttributeObjectCount(int nColumnIndex /*= 0*/)
	{
		if (nColumnIndex == 1)
		{
			return 3;
		}
		return CBlockWorld::GetChildAttributeObjectCount(nColumnIndex);
	}

	int BlockWorldClient::GetAlwaysInVertexBufferChunkRadius() const
	{
		return m_nAlwaysInVertexBufferChunkRadius;
	}

	void BlockWorldClient::SetAlwaysInVertexBufferChunkRadius(int val)
	{
		m_nAlwaysInVertexBufferChunkRadius = val;
	}

	int BlockWorldClient::GetMaxVisibleVertexBufferBytes() const
	{
		return m_nMaxVisibleVertexBufferBytes;
	}

	void BlockWorldClient::SetMaxVisibleVertexBufferBytes(int val)
	{
		m_nMaxVisibleVertexBufferBytes = val;
	}

	bool BlockWorldClient::IsAsyncChunkMode() const
	{
#ifdef EMSCRIPTEN_SINGLE_THREAD
		return false;
#else
		return m_bAsyncChunkMode;
#endif
	}

	void BlockWorldClient::SetAsyncChunkMode(bool val)
	{
		if (m_bAsyncChunkMode != val)
		{
			m_bAsyncChunkMode = val;
			if (!m_bAsyncChunkMode)
			{
			}
		}
	}

	int BlockWorldClient::GetMaxBufferRebuildPerTick() const
	{
		return m_nMaxBufferRebuildPerTick;
	}

	void BlockWorldClient::SetMaxBufferRebuildPerTick(int val)
	{
		m_nMaxBufferRebuildPerTick = val;
	}

	int BlockWorldClient::GetNearCameraChunkDist() const
	{
		return m_nNearCameraChunkDist;
	}

	void BlockWorldClient::SetNearCameraChunkDist(int val)
	{
		m_nNearCameraChunkDist = val;
	}

	int BlockWorldClient::GetMaxBufferRebuildPerTick_FarChunk() const
	{
		return m_nMaxBufferRebuildPerTick_FarChunk;
	}

	void BlockWorldClient::SetMaxBufferRebuildPerTick_FarChunk(int val)
	{
		m_nMaxBufferRebuildPerTick_FarChunk = val;
		if (m_nMaxBufferRebuildPerTick_FarChunk > GetMaxBufferRebuildPerTick())
			SetMaxBufferRebuildPerTick(m_nMaxBufferRebuildPerTick_FarChunk);
	}

	bool BlockWorldClient::DrawMultiFrameBlockWorldOnSky()
	{
		return m_pMultiFrameRenderer->DrawToSkybox();
	}

	namespace
	{
		void BuildUnitSphereMesh(int slices, int stacks, std::vector<Vector3>& outVerts, std::vector<uint16_t>& outIndices)
		{
			outVerts.clear();
			outIndices.clear();
			outVerts.reserve(static_cast<size_t>((stacks + 1) * (slices + 1)));
			outIndices.reserve(static_cast<size_t>(stacks * slices * 6));
			const float kPi = 3.14159265358979323846f;
			for (int i = 0; i <= stacks; ++i)
			{
				const float phi = kPi * static_cast<float>(i) / static_cast<float>(stacks);
				const float sinPhi = sinf(phi);
				const float cosPhi = cosf(phi);
				for (int j = 0; j <= slices; ++j)
				{
					const float theta = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(slices);
					outVerts.emplace_back(sinPhi * cosf(theta), cosPhi, sinPhi * sinf(theta));
				}
			}
			const int ringStride = slices + 1;
			for (int i = 0; i < stacks; ++i)
			{
				for (int j = 0; j < slices; ++j)
				{
					const uint16_t i0 = static_cast<uint16_t>(i * ringStride + j);
					const uint16_t i1 = static_cast<uint16_t>((i + 1) * ringStride + j);
					const uint16_t i2 = static_cast<uint16_t>((i + 1) * ringStride + j + 1);
					const uint16_t i3 = static_cast<uint16_t>(i * ringStride + j + 1);
					// Emit CW outward-facing triangles in left-handed D3D coordinates (matching D3DXCreateSphere),
					// required by DeferredShadingPointLighting/SpotLighting two-pass stencil light volumes.
					outIndices.push_back(i0);
					outIndices.push_back(i2);
					outIndices.push_back(i1);
					outIndices.push_back(i0);
					outIndices.push_back(i3);
					outIndices.push_back(i2);
				}
			}
		}
	}

	void BlockWorldClient::RenderDeferredLightsMesh()
	{
		// Obsolete legacy debug stub; deferred local lights are rendered in RenderDeferredLighting().
	}

	// Prepare the shared plan before writing material indices. On unsupported
	// paths or allocation failure the entire frame keeps its old MRT contract.
	void BlockWorldClient::PrepareDeferredPoints()
	{
		m_pointGrid = m_pointStats = Vector4(0,0,0,0);
		if (m_deferredLights) m_deferredLights->Clear();
#ifndef NPLRUNTIME_SERVER
		auto* state = CGlobals::GetSceneState();
		if (!m_useDeferredPoints || !state || !state->IsDeferredShading() ||
			(state->listDeferredLightObjects.empty() && Scene3D::Scenes().empty())) return;
		auto* device = state->GetRenderDevice();
		if (!device || (device->GetBackendType() != ERHIBackend::Metal &&
			device->GetBackendType() != ERHIBackend::OpenGL)) return;

		const auto& view = CGlobals::GetViewMatrixStack().SafeGetTop();
		const auto& proj = CGlobals::GetProjectionMatrixStack().SafeGetTop();
		if (!m_deferredLights) m_deferredLights.reset(new DeferredLightPlan());
		auto& plan = *m_deferredLights;
		plan.Build(state->listDeferredLightObjects, StreetLightNightFactor(), view, proj, true);
		auto* scene = CGlobals::GetScene();
		const auto origin = scene->GetRenderOrigin();
		unsigned finishes = 0;
		for (auto& pair : Scene3D::Scenes())
		{
			auto& s = pair.second;
			s.prepareFinishes();
			s.materialOffset = finishes;
			finishes += unsigned(s.finishes.size());
			for (const auto& lamp : s.lamps)
			{
				if (lamp.color.squaredLength() <= 0) continue;
				DeferredLightSample sample{};
				const DVector3 relOrigin = s.origin - DVector3(origin.x, origin.y, origin.z);
				sample.position = Vector3(float(relOrigin.x), float(relOrigin.y), float(relOrigin.z)) + lamp.position * s.unit;
				sample.color = lamp.color;
				sample.range = lamp.radius * s.unit;
				plan.points.push_back(sample);
			}
		}
		if (plan.points.empty() && !finishes) return;
		const unsigned capacity = Scene3D::Scene::MaxLayeredMaterials;
		const auto vp = device->GetViewport();
		auto& grid = plan.grid;
		if (!grid.Build(plan.points, view, proj, vp.Width, vp.Height, (std::min)(finishes, capacity))) return;
		grid.data[0] = Vector4(-scene->GetSunLight().GetSunDirection(),GetSunIntensity());
		unsigned slot = 0;
		size_t cursor = 1 + 3 * grid.bounds.size() + grid.columns * grid.rows;
		for (const auto& pair : Scene3D::Scenes())
		{
			const auto& s = pair.second;
			for (const auto& f : s.finishes)
			{
				if (slot == capacity) break;
				++slot;
				const unsigned layers = unsigned(f[5])-1;
				grid.data[cursor++] = Vector4(f[0],f[1],float(layers&31)/31.f,float((layers>>5)&31)/31.f);
				grid.data[cursor++] = Vector4(f[2],f[3],f[4],float((layers>>10)&31)/31.f);
				grid.data[cursor++] = Vector4(s.skyColor,0);
				grid.data[cursor++] = Vector4(s.groundColor,0);
			}
		}
		if (grid.Upload(device,m_pointGrid))
			m_pointStats = Vector4(float(plan.points.size()),float(grid.references),float(grid.peak),float(finishes-slot));
#endif
	}

	void BlockWorldClient::RenderDeferredLighting()
	{
		// PrepareDeferredPoints may have attempted an upload and fallen back.
		if (!UsesDeferredPoints() && m_deferredLights) m_deferredLights->Clear();
		SceneState* sceneState = CGlobals::GetSceneState();
		if (!sceneState || !sceneState->IsDeferredShading() || sceneState->listDeferredLightObjects.empty())
			return;

		auto* pDevice = sceneState->GetRenderDevice();
		if (!pDevice || !m_render_target_block_info || !m_render_target_depth_tex || !m_render_target_normal)
			return;

		IRHIRenderTarget* blockInfoRT = m_render_target_block_info->GetRHIRenderTarget();
		IRHIRenderTarget* depthRT = m_render_target_depth_tex->GetRHIRenderTarget();
		IRHIRenderTarget* normalRT = m_render_target_normal->GetRHIRenderTarget();
		if (!blockInfoRT || !depthRT || !normalRT)
			return;

		if (!m_deferredLights) m_deferredLights.reset(new DeferredLightPlan());
		auto& plan = *m_deferredLights;
		if (!UsesDeferredPoints())
			plan.Build(sceneState->listDeferredLightObjects, StreetLightNightFactor(),
				CGlobals::GetViewMatrixStack().SafeGetTop(), CGlobals::GetProjectionMatrixStack().SafeGetTop());
		const bool streetsOnly = plan.volumes.empty();
		if (streetsOnly && plan.roads.empty()) return;
		CGlobals::GetEffectManager()->EndEffect();

		const auto prevBinding = pDevice->GetCurrentRenderTargetBinding();
		IRHIRenderTarget* rt0 = prevBinding.targets[0];
		IRHIRenderTarget* depthStencilRT = (rt0 && rt0->GetDepthTexture()) ? rt0 : prevBinding.depthStencilOverride;
		IRHIRenderTarget* lightMrtTargets[2] = { rt0, blockInfoRT };
		bool bMrtBound = false;

		static std::vector<Vector3> s_unitSphereVerts;
		static std::vector<uint16_t> s_sphereIndices;
		if (!streetsOnly && s_unitSphereVerts.empty())
		{
			BuildUnitSphereMesh(28, 18, s_unitSphereVerts, s_sphereIndices);
			// Circumscribe slightly so polygonal facets fully enclose the true attenuation sphere.
			for (Vector3& v : s_unitSphereVerts)
				v *= 1.025f;
		}
		const uint32_t numSphereVerts = static_cast<uint32_t>(s_unitSphereVerts.size());
		const uint32_t spherePrimCount = static_cast<uint32_t>(s_sphereIndices.size() / 3);

		if (!streetsOnly && (!m_lightSphereVB.IsValid() || !m_lightSphereIB.IsValid()))
		{
			m_lightSphereVB.ReleaseBuffer();
			m_lightSphereIB.ReleaseBuffer();
			const uint32 vbBytes = numSphereVerts * sizeof(Vector3);
			const uint32 ibBytes = static_cast<uint32>(s_sphereIndices.size() * sizeof(uint16_t));
			if (m_lightSphereVB.CreateBuffer(vbBytes, 0, D3DUSAGE_WRITEONLY) &&
				m_lightSphereIB.CreateBuffer(ibBytes, D3DFMT_INDEX16, D3DUSAGE_WRITEONLY))
			{
				void* pVBData = nullptr;
				if (m_lightSphereVB.Lock(&pVBData, 0, vbBytes))
				{
					std::memcpy(pVBData, s_unitSphereVerts.data(), vbBytes);
					m_lightSphereVB.Unlock();
				}
				void* pIBData = nullptr;
				if (m_lightSphereIB.Lock(&pIBData, 0, ibBytes))
				{
					std::memcpy(pIBData, s_sphereIndices.data(), ibBytes);
					m_lightSphereIB.Unlock();
				}
				m_lightSphereVertCount = numSphereVerts;
				m_lightSpherePrimCount = spherePrimCount;
			}
		}
		const bool bUseGpuSphereBuffers = m_lightSphereVB.IsValid() && m_lightSphereIB.IsValid();

		CCameraFrustum* pFrustum = nullptr;
		if (CGlobals::GetScene() && CGlobals::GetScene()->GetCurrentCamera())
			pFrustum = CGlobals::GetScene()->GetCurrentCamera()->GetFrustum();

		Vector2 vpScale(1.0f, 1.0f);
		Vector2 vpOffset(0.0f, 0.0f);
		Vector2 screenSize(1.0f, 1.0f);
		if (CGlobals::GetViewportManager())
		{
			screenSize = Vector2(
				static_cast<float>((std::max)(1, CGlobals::GetViewportManager()->GetWidth())),
				static_cast<float>((std::max)(1, CGlobals::GetViewportManager()->GetHeight())));
			if (CGlobals::GetViewportManager()->GetActiveViewPort())
				CGlobals::GetViewportManager()->GetActiveViewPort()->GetViewportTransform(&vpScale, &vpOffset);
		}

		const RHIDeviceCaps& caps = pDevice->GetCaps();
		Vector2 pointSpotScreenParam = screenSize;
		Vector2 pointSpotVpScale = vpScale;
		if (!caps.needsHalfPixelOffset)
		{
			// MainVS computes: output.texCoord = (t + 0.5 / screenParam) * viewportScale.
			// On modern APIs (pixel centers already at +0.5), eliminate the D3D9 half-texel bias
			// (and fold any non-zero viewportOffset into 0.5 / screenParam * viewportScale).
			pointSpotScreenParam.x = (vpOffset.x > 1e-6f && vpScale.x > 1e-6f) ? (0.5f * vpScale.x / vpOffset.x) : 1e30f;
			if (!caps.topLeftScreenOrigin)
			{
				// OpenGL FBOs have bottom-left origin while SetViewport maps top-left (Y, Height) to RTHeight - Y - Height:
				// v_gl = (1 - o_y) - t_y * s_y == (t_y + 0.5 / screenParam.y) * (-s_y).
				const float invTop = 1.0f - vpOffset.y;
				pointSpotVpScale.y = -vpScale.y;
				pointSpotScreenParam.y = (invTop > 1e-6f && vpScale.y > 1e-6f) ? (-0.5f * vpScale.y / invTop) : 1e30f;
			}
			else
			{
				pointSpotScreenParam.y = (vpOffset.y > 1e-6f && vpScale.y > 1e-6f) ? (0.5f * vpScale.y / vpOffset.y) : 1e30f;
			}
		}

		CEffectFile* pEffectFile = nullptr;
		VertexDeclarationPtr pDecl = nullptr;
		int nLastType = -1;

		auto bindLightTargets = [&]() {
			// Lazily bind MRTs and load only the shader effect actually needed by visible in-frustum lights.
			if (!bMrtBound)
			{
				pDevice->SetTexture(0, nullptr);
				pDevice->SetTexture(1, nullptr);
				pDevice->SetTexture(2, nullptr);
				if (!pDevice->SetRenderTargets(2, lightMrtTargets, depthStencilRT))
					return false;
				if (CGlobals::GetViewportManager() && CGlobals::GetViewportManager()->GetActiveViewPort())
					CGlobals::GetViewportManager()->GetActiveViewPort()->ApplyViewport();
				pDevice->SetRenderState(ERenderState::ZENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::ALPHATESTENABLE, FALSE);
				pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, TRUE);
				pDevice->SetRenderState(ERenderState::SEPARATEALPHABLENDENABLE, FALSE);
				pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_ADD);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ONE);
				bMrtBound = true;
			}
			return true;
		};

		for (const auto& sample : plan.volumes)
		{
			auto* lightObject = sample.source;
			auto* light_param = lightObject->GetLightParams();
			const auto light_type = light_param->Type;
			const auto light_range = sample.range;
			const auto& light_diffuse = sample.color;
			const auto light_specular = light_param->Specular;
			const auto light_ambient = light_param->Ambient;
			const auto light_position = sample.position;
			const auto light_direction = light_type == ELightType::Spot ? sample.direction : lightObject->GetLightingDirection();
			const auto light_falloff = light_param->Falloff;
			// Additive point lights sum energy. Spotlights use MAX for the
			// torch channel, so retain their original attenuation.
			const float weight = light_type == ELightType::Point ? sample.copies : 1.f;
			const auto light_attenuation0 = light_param->Attenuation0 / weight;
			const auto light_attenuation1 = light_param->Attenuation1 / weight;
			const auto light_attenuation2 = light_param->Attenuation2 / weight;
			const auto light_theta = light_param->Theta;
			const auto light_phi = light_param->Phi;

			Matrix4 mxWorld;
			lightObject->GetRenderMatrix(mxWorld);
			const auto delta = sample.position - light_param->Position;
			mxWorld._41 += delta.x;
			mxWorld._42 += delta.y;
			mxWorld._43 += delta.z;
			if (light_type == ELightType::Point)
			{
				if (light_range <= 0.001f)
					continue;
				const Vector3 renderCenter(mxWorld._41, mxWorld._42, mxWorld._43);
				const float cullRadius = light_range * 1.04f;
				CShapeAABB lightBox;
				lightBox.SetMinMax(
					renderCenter - Vector3(cullRadius, cullRadius, cullRadius),
					renderCenter + Vector3(cullRadius, cullRadius, cullRadius));
				if (pFrustum && !pFrustum->TestBox(&lightBox))
					continue;
				if (m_softwareOccluder.IsRenderAABBOccluded(lightBox))
					continue;

				Matrix4 mxScaling;
				mxScaling.makeScale(Vector3(light_range, light_range, light_range));
				mxWorld = mxScaling * mxWorld;
			}
			else if (light_type == ELightType::Spot)
			{
				if (light_range <= 0.001f || light_phi <= 0.001f)
					continue;
				const Vector3 renderCenter(mxWorld._41, mxWorld._42, mxWorld._43);
				const float dirLenSq = light_direction.squaredLength();
				const float halfPhi = 0.5f * light_phi;
				if (dirLenSq > 1e-6f && halfPhi < 1.48f)
				{
					// Tight cone-enclosing oriented ellipsoid: eliminates ~75% wasted backface sky/rear pixels
					// and culls off-frustum spotlights whose cone points away from the camera.
					const Vector3 dir = light_direction * (1.0f / sqrtf(dirLenSq));
					const float cosHalf = cosf(halfPhi);
					const float sinHalf = sinf(halfPhi);
					const float axialCenter = 0.53f * light_range;
					const float axialSemi = 0.55f * light_range;
					const float uRim = (cosHalf - 0.53f) / 0.55f;
					const float rimDenom = sqrtf((std::max)(0.06f, 1.0f - uRim * uRim));
					const float radialSemi = light_range * 1.04f * (std::max)(sinHalf / rimDenom, 0.78f * sinHalf + 0.16f);

					const Vector3 ref = (fabsf(dir.y) < 0.9f) ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f);
					const Vector3 axisU = ref.crossProduct(dir).normalisedCopy();
					const Vector3 axisW = axisU.crossProduct(dir); // det[axisU; dir; axisW] == +1 preserves CW winding
					const Vector3 center = renderCenter + dir * axialCenter;

					const Vector3 ext(
						sqrtf(radialSemi * radialSemi * (axisU.x * axisU.x + axisW.x * axisW.x) + axialSemi * axialSemi * dir.x * dir.x) * 1.03f,
						sqrtf(radialSemi * radialSemi * (axisU.y * axisU.y + axisW.y * axisW.y) + axialSemi * axialSemi * dir.y * dir.y) * 1.03f,
						sqrtf(radialSemi * radialSemi * (axisU.z * axisU.z + axisW.z * axisW.z) + axialSemi * axialSemi * dir.z * dir.z) * 1.03f);
					CShapeAABB lightBox;
					lightBox.SetMinMax(center - ext, center + ext);
					if (pFrustum && !pFrustum->TestBox(&lightBox))
						continue;
					if (m_softwareOccluder.IsRenderAABBOccluded(lightBox))
						continue;

					mxWorld = Matrix4::IDENTITY;
					mxWorld._11 = axisU.x * radialSemi; mxWorld._12 = axisU.y * radialSemi; mxWorld._13 = axisU.z * radialSemi;
					mxWorld._21 = dir.x * axialSemi;    mxWorld._22 = dir.y * axialSemi;    mxWorld._23 = dir.z * axialSemi;
					mxWorld._31 = axisW.x * radialSemi; mxWorld._32 = axisW.y * radialSemi; mxWorld._33 = axisW.z * radialSemi;
					mxWorld._41 = center.x;             mxWorld._42 = center.y;             mxWorld._43 = center.z;
				}
				else
				{
					const float cullRadius = light_range * 1.04f;
					CShapeAABB lightBox;
					lightBox.SetMinMax(
						renderCenter - Vector3(cullRadius, cullRadius, cullRadius),
						renderCenter + Vector3(cullRadius, cullRadius, cullRadius));
					if (pFrustum && !pFrustum->TestBox(&lightBox))
						continue;
					if (m_softwareOccluder.IsRenderAABBOccluded(lightBox))
						continue;
					Matrix4 mxScaling;
					mxScaling.makeScale(Vector3(light_range, light_range, light_range));
					mxWorld = mxScaling * mxWorld;
				}
			}

			if (!bindLightTargets()) return;

			if (static_cast<int>(light_type) != nLastType)
			{
				nLastType = static_cast<int>(light_type);
				if (pEffectFile)
				{
					pEffectFile->end(true);
					pEffectFile = nullptr;
				}

				if (light_type == ELightType::Point)
				{
					if (!m_effect_light_point)
					{
						m_effect_light_point = CGlobals::GetAssetManager()->LoadEffectFile("m_effect_light_point", ":IDR_FX_DEFERRED_POINT_LIGHTING");
						if (m_effect_light_point)
							m_effect_light_point->LoadAsset();
					}
					pEffectFile = m_effect_light_point.get();
					pDecl = CGlobals::GetEffectManager()->GetVertexDeclaration(EffectManager::S0_POS);
				}
				else if (light_type == ELightType::Spot)
				{
					if (!m_effect_light_spot)
					{
						m_effect_light_spot = CGlobals::GetAssetManager()->LoadEffectFile("m_effect_light_spot", ":IDR_FX_DEFERRED_SPOT_LIGHTING");
						if (m_effect_light_spot)
							m_effect_light_spot->LoadAsset();
					}
					pEffectFile = m_effect_light_spot.get();
					pDecl = CGlobals::GetEffectManager()->GetVertexDeclaration(EffectManager::S0_POS);
				}
				else if (light_type == ELightType::Directional)
				{
					if (!m_effect_light_directional)
					{
						m_effect_light_directional = CGlobals::GetAssetManager()->LoadEffectFile("m_effect_light_directional", ":IDR_FX_DEFERRED_DIRECTIONAL_LIGHTING");
						if (m_effect_light_directional)
							m_effect_light_directional->LoadAsset();
					}
					pEffectFile = m_effect_light_directional.get();
					pDecl = CGlobals::GetEffectManager()->GetVertexDeclaration(EffectManager::S0_POS_TEX0);
				}

				if (!pEffectFile)
					continue;

				pEffectFile->LoadAsset();
				if (!pEffectFile->IsValid())
				{
					pEffectFile = nullptr;
					continue;
				}

				if (pDecl)
					pDevice->SetVertexDeclaration(pDecl);
				if ((light_type == ELightType::Point || light_type == ELightType::Spot) && bUseGpuSphereBuffers)
				{
					pDevice->SetStreamSource(0, m_lightSphereVB.GetDevicePointer(), 0, sizeof(Vector3));
					pDevice->SetIndices(m_lightSphereIB.GetDevicePointer());
				}

				if (!pEffectFile->begin(false, 0, true))
				{
					pEffectFile = nullptr;
					continue;
				}

				auto* params = pEffectFile->GetParamBlock();
				params->SetParamByStringValue("ViewAspect", "floatViewAspect");
				params->SetParamByStringValue("TanHalfFOV", "floatTanHalfFOV");
				params->SetParameter("viewportOffset", vpOffset);
				if (light_type == ELightType::Point || light_type == ELightType::Spot)
				{
					params->SetParameter("screenParam", pointSpotScreenParam);
					params->SetParameter("viewportScale", pointSpotVpScale);
				}
				else
				{
					params->SetParameter("screenParam", screenSize);
					params->SetParameter("viewportScale", vpScale);
				}

				pEffectFile->SetTextureByName("tex0", nullptr);
				pEffectFile->SetTextureByName("tex1", m_render_target_depth_tex.get());
				pEffectFile->SetTextureByName("tex2", m_render_target_normal.get());
				pDevice->SetTexture(0, nullptr);
				pEffectFile->setTexture(1, m_render_target_depth_tex.get());
				pEffectFile->setTexture(2, m_render_target_normal.get());
			}

			if (!pEffectFile)
				continue;

			auto* params = pEffectFile->GetParamBlock();

			CGlobals::GetWorldMatrixStack().push(mxWorld);
			params->SetParamByStringValue("matWorld", "mat4World");
			CGlobals::GetWorldMatrixStack().pop();

			params->SetParamByStringValue("matView", "mat4View");
			params->SetParamByStringValue("matProj", "mat4Projection");

			params->SetParameter("light_diffuse", Vector4(light_diffuse.x, light_diffuse.y, light_diffuse.z, light_param->Diffuse.a));
			params->SetParameter("light_specular", Vector4(light_specular.r, light_specular.g, light_specular.b, light_specular.a));
			params->SetParameter("light_ambient", Vector4(light_ambient.r, light_ambient.g, light_ambient.b, light_ambient.a));

			params->SetParameter("light_position", Vector3(light_position.x, light_position.y, light_position.z));
			params->SetParameter("light_direction", Vector3(light_direction.x, light_direction.y, light_direction.z));

			params->SetParameter("light_range", light_range);
			params->SetParameter("light_falloff", light_falloff);

			params->SetParameter("light_attenuation0", light_attenuation0);
			params->SetParameter("light_attenuation1", light_attenuation1);
			params->SetParameter("light_attenuation2", light_attenuation2);

			params->SetParameter("light_theta", light_theta);
			params->SetParameter("light_phi", light_phi);

			pEffectFile->applyCameraMatrices();
			params->ApplyToEffect(pEffectFile);

			pDevice->SetRenderState(ERenderState::STENCILWRITEMASK, 0xFFFFFFFF);
			pDevice->SetClearStencil(0);
			pDevice->Clear(false, false, true);

			switch (light_type)
			{
			case ELightType::Point:
				pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_ADD);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ONE);
				for (int pass = 0; pass < 2; ++pass)
				{
					if (pEffectFile->BeginPass(pass, true))
					{
						if (pass == 1)
						{
							pEffectFile->setTexture(1, m_render_target_depth_tex.get());
							pEffectFile->setTexture(2, m_render_target_normal.get());
						}
						if (bUseGpuSphereBuffers)
						{
							pDevice->DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, 0, m_lightSphereVertCount, 0, m_lightSpherePrimCount);
						}
						else
						{
							pDevice->DrawIndexedPrimitiveUP(EPrimitiveType::TRIANGLELIST, 0, numSphereVerts, spherePrimCount, s_sphereIndices.data(), PixelFormat::INDEX16, s_unitSphereVerts.data(), sizeof(Vector3));
						}
						pEffectFile->EndPass(true);
					}
				}
				break;
			case ELightType::Spot:
				for (int pass = 0; pass < 3; ++pass)
				{
					if (pEffectFile->BeginPass(pass, true))
					{
						if (pass == 1)
						{
							// Pass 1 (BackFaceColor): Screen-blend chromatic tint + specular glint onto COLOR0 albedo
							pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_ADD);
							pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
							pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_INVSRCCOLOR);
							pEffectFile->setTexture(1, m_render_target_depth_tex.get());
							pEffectFile->setTexture(2, m_render_target_normal.get());
						}
						else if (pass == 2)
						{
							// Pass 2 (BackFaceTorch): MAX-blend inverse-encoded torch lightmap into COLOR1.b
							pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_MAX);
							pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
							pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ONE);
							pEffectFile->setTexture(1, m_render_target_depth_tex.get());
							pEffectFile->setTexture(2, m_render_target_normal.get());
						}
						if (bUseGpuSphereBuffers)
						{
							pDevice->DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, 0, m_lightSphereVertCount, 0, m_lightSpherePrimCount);
						}
						else
						{
							pDevice->DrawIndexedPrimitiveUP(EPrimitiveType::TRIANGLELIST, 0, numSphereVerts, spherePrimCount, s_sphereIndices.data(), PixelFormat::INDEX16, s_unitSphereVerts.data(), sizeof(Vector3));
						}
						pEffectFile->EndPass(true);
					}
				}
				pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_ADD);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ONE);
				break;
			case ELightType::Directional:
				pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_ADD);
				pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_ONE);
				pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_ONE);
				if (pEffectFile->BeginPass(0, true))
				{
					pEffectFile->setTexture(1, m_render_target_depth_tex.get());
					pEffectFile->setTexture(2, m_render_target_normal.get());
					ParaScripting::CParaEngine::DrawQuad();
					pEffectFile->EndPass(true);
				}
				break;
			default:
				break;
			}
		}

		if (pEffectFile)
		{
			pEffectFile->end(true);
		}

		if (!plan.roads.empty() && bindLightTargets())
			RenderStreetLights(plan.roads, sceneState, m_render_target_depth_tex.get(), m_render_target_normal.get());

		if (bMrtBound)
		{
			pDevice->SetTexture(1, nullptr);
			pDevice->SetTexture(2, nullptr);

			pDevice->SetRenderTargets(rt0 ? 1u : 0u, rt0 ? &rt0 : nullptr, depthStencilRT);
			if (CGlobals::GetViewportManager() && CGlobals::GetViewportManager()->GetActiveViewPort())
				CGlobals::GetViewportManager()->GetActiveViewPort()->ApplyViewport();

			pDevice->SetRenderState(ERenderState::BLENDOP, D3DBLENDOP_ADD);
			pDevice->SetRenderState(ERenderState::SRCBLEND, D3DBLEND_SRCALPHA);
			pDevice->SetRenderState(ERenderState::DESTBLEND, D3DBLEND_INVSRCALPHA);
			pDevice->SetRenderState(ERenderState::ALPHABLENDENABLE, FALSE);
		}
	}

	int BlockWorldClient::InstallFields(CAttributeClass* pClass, bool bOverride)
	{
		// install parent fields if there are any. Please replace CBlockWorld with your parent class name.
		CBlockWorld::InstallFields(pClass, bOverride);

		PE_ASSERT(pClass != NULL);

		pClass->AddField("BlockLightColor", FieldType_Vector3, (void*)SetBlockLightColor_s, (void*)GetBlockLightColor_s, NULL, NULL, bOverride);

		pClass->AddField("PostProcessingScript", FieldType_String, (void*)SetPostProcessingScript_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("PostProcessingAlphaScript", FieldType_String, (void*)SetPostProcessingAlphaScript_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("HasSunlightShadowMap", FieldType_Bool, (void*)0, (void*)HasSunlightShadowMap_s, NULL, NULL, bOverride);
		pClass->AddField("UseSunlightShadowMap", FieldType_Bool, (void*)SetUseSunlightShadowMap_s, (void*)GetUseSunlightShadowMap_s, NULL, NULL, bOverride);
		pClass->AddField("UseWaterReflection", FieldType_Bool, (void*)SetUseWaterReflection_s, (void*)GetUseWaterReflection_s, NULL, NULL, bOverride);
		pClass->AddField("CanTraceBlockGI", FieldType_Bool, NULL, (void*)CanTraceBlockGI_s, NULL, NULL, bOverride);
		pClass->AddField("UpdateRayTracedGI", FieldType_Bool, NULL, (void*)UpdateRayTracedGI_s, NULL, NULL, bOverride);
		pClass->AddField("ReleaseBlockGI", FieldType_void, (void*)ReleaseBlockGI_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("CanTraceBlockSky", FieldType_Bool, NULL, (void*)CanTraceBlockSky_s, NULL, NULL, bOverride);
		pClass->AddField("UpdateRayTracedReflections", FieldType_Bool, NULL, (void*)UpdateRayTracedReflections_s, NULL, NULL, bOverride);
		pClass->AddField("WaterDepthEnabled", FieldType_Bool, (void*)SetWaterDepthEnabled_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("UseDeferredPoints", FieldType_Bool, (void*)SetUseDeferredPoints_s, (void*)GetUseDeferredPoints_s, NULL, NULL, bOverride);
		pClass->AddField("DeferredPointGrid", FieldType_Vector4, NULL, (void*)GetDeferredPointGrid_s, NULL, NULL, bOverride);
		pClass->AddField("DeferredPointStats", FieldType_Vector4, NULL, (void*)GetDeferredPointStats_s, NULL, NULL, bOverride);
		pClass->AddField("DeferredSceneColorBound", FieldType_Bool, NULL, (void*)DeferredSceneColorBound_s, NULL, NULL, bOverride);
		pClass->AddField("HasWaterSceneDepth", FieldType_Bool, NULL, (void*)HasWaterSceneDepth_s, NULL, NULL, bOverride);
		pClass->AddField("WaterRipplesEnabled", FieldType_Bool, (void*)SetWaterRipplesEnabled_s, (void*)GetWaterRipplesEnabled_s, NULL, NULL, bOverride);
		pClass->AddField("UpdateWaterRipples", FieldType_Vector4, NULL, (void*)UpdateWaterRipples_s, NULL, NULL, bOverride);
		pClass->AddField("UpdateRainHeightMap", FieldType_Vector4, NULL, (void*)UpdateRainHeightMap_s, NULL, NULL, bOverride);
		pClass->AddField("UpdateWaterView", FieldType_Vector4, NULL, (void*)UpdateWaterView_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldMode", FieldType_Int, (void*)SetRealWorldMode_s, (void*)GetRealWorldMode_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldModels", FieldType_Int, (void*)SetRealWorldModels_s, (void*)GetRealWorldModels_s, NULL, NULL, bOverride);
		pClass->AddField("BlockLooks", FieldType_Int, NULL, (void*)GetBlockLooks_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldModelVersion", FieldType_Int, NULL, (void*)GetRealWorldModelVersion_s, NULL, NULL, bOverride);
		pClass->AddField("RefinedModelCount", FieldType_Int, NULL, (void*)GetRefinedModelCount_s, NULL, NULL, bOverride);
		pClass->AddField("RefinedModelPending", FieldType_Int, NULL, (void*)GetRefinedModelPending_s, NULL, NULL, bOverride);
		pClass->AddField("RefinedModelBytes", FieldType_Int, NULL, (void*)GetRefinedModelBytes_s, NULL, NULL, bOverride);
		pClass->AddField("RefinedModelBuilds", FieldType_Int, NULL, (void*)GetRefinedModelBuilds_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldModelCount", FieldType_Int, NULL, (void*)GetRealWorldModelCount_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldModelPending", FieldType_Int, NULL, (void*)GetRealWorldModelPending_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldModelBytes", FieldType_Int, NULL, (void*)GetRealWorldModelBytes_s, NULL, NULL, bOverride);
		pClass->AddField("DistantCharacterBytes", FieldType_Int, NULL, (void*)GetDistantCharacterBytes_s, NULL, NULL, bOverride);
		pClass->AddField("DistantCharacterBuilds", FieldType_Int, NULL, (void*)GetDistantCharacterBuilds_s, NULL, NULL, bOverride);
		pClass->AddField("CharacterProfileRequests", FieldType_Int, NULL, (void*)GetCharacterRequests_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldModelBuilds", FieldType_Int, NULL, (void*)GetRealWorldModelBuilds_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldWear", FieldType_Int, (void*)SetRealWorldWear_s, (void*)GetRealWorldWear_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldPending", FieldType_Int, NULL, (void*)GetRealWorldPending_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldCacheMB", FieldType_Int, (void*)SetRealWorldCacheMB_s, (void*)GetRealWorldCacheMB_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldCacheBytes", FieldType_Int, NULL, (void*)GetRealWorldCacheBytes_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldCacheHits", FieldType_Int, NULL, (void*)GetRealWorldCacheHits_s, NULL, NULL, bOverride);
		pClass->AddField("RealWorldFaces", FieldType_Int, NULL, (void*)GetRealWorldFaces_s, NULL, NULL, bOverride);
		pClass->AddField("UpdateRayTracedSky", FieldType_Vector4, NULL, (void*)UpdateRayTracedSky_s, NULL, NULL, bOverride);
		pClass->AddField("NearBlockGridOrigin", FieldType_Vector4, NULL, (void*)GetNearBlockGridOrigin_s, NULL, NULL, bOverride);
		pClass->AddField("TerrainZigZagEnabled", FieldType_Bool, (void*)SetTerrainZigZagEnabled_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("BlockBevelEnabled", FieldType_Bool, (void*)SetBlockBevelEnabled_s, NULL, NULL, NULL, bOverride);
		pClass->AddField("UpdateTerrainZigZagVolume", FieldType_Vector4, NULL, (void*)UpdateTerrainZigZagVolume_s, NULL, NULL, bOverride);
		pClass->AddField("CanUseAdvancedShading", FieldType_Bool, NULL, (void*)CanUseAdvancedShading_s, NULL, NULL, bOverride);
		pClass->AddField("MovieOutputMode", FieldType_Bool, (void*)EnableMovieOutputMode_s, (void*)IsMovieOutputMode_s, NULL, NULL, bOverride);
		pClass->AddField("AsyncChunkMode", FieldType_Bool, (void*)SetAsyncChunkMode_s, (void*)IsAsyncChunkMode_s, NULL, NULL, bOverride);
		pClass->AddField("VertexBufferSizeLimit", FieldType_Int, (void*)SetVertexBufferSizeLimit_s, (void*)GetVertexBufferSizeLimit_s, NULL, NULL, bOverride);
		pClass->AddField("AlwaysInVertexBufferChunkRadius", FieldType_Int, (void*)SetAlwaysInVertexBufferChunkRadius_s, (void*)GetAlwaysInVertexBufferChunkRadius_s, NULL, NULL, bOverride);
		pClass->AddField("MaxVisibleVertexBufferBytes", FieldType_Int, (void*)SetMaxVisibleVertexBufferBytes_s, (void*)GetMaxVisibleVertexBufferBytes_s, NULL, NULL, bOverride);

		pClass->AddField("NearCameraChunkDist", FieldType_Int, (void*)SetNearCameraChunkDist_s, (void*)GetNearCameraChunkDist_s, NULL, NULL, bOverride);
		pClass->AddField("MaxBufferRebuildPerTick", FieldType_Int, (void*)SetMaxBufferRebuildPerTick_s, (void*)GetMaxBufferRebuildPerTick_s, NULL, NULL, bOverride);
		pClass->AddField("MaxBufferRebuildPerTick_FarChunk", FieldType_Int, (void*)SetMaxBufferRebuildPerTick_FarChunk_s, (void*)GetMaxBufferRebuildPerTick_FarChunk_s, NULL, NULL, bOverride);
		pClass->AddField("UsePointTextureFiltering", FieldType_Bool, (void*)SetUsePointTextureFiltering_s, (void*)GetUsePointTextureFiltering_s, NULL, NULL, bOverride);
		return S_OK;
	}

} // namespace ParaEngine

uint16_t ParaEngine::BlockWorldClient::GetDistantPatchCoverage(CBaseCamera& camera, int x, int z, int lowY, int highY, std::vector<Uint16x3>& occupied)
{
    Scoped_ReadLock<BlockReadWriteLock> lock(GetReadWriteLock());
    auto* region = GetRegion(x >> 9, z >> 9);
    if (!region || region->IsLocked() || highY <= lowY)
        return 0;
    // Mesh bounds are [bottom, top + 1). One bit per 16x16 column of a 64x64 patch.
    occupied.clear();
    region->GetOccupiedSections(x >> 4, BlockConfig::SectionY(lowY), z >> 4, (x + 63) >> 4,
        BlockConfig::SectionY(highY - 1), (z + 63) >> 4, occupied);
    const auto origin = CGlobals::GetScene()->GetRenderOrigin();
    const float size = GetCoordinates().ChunkSize();
    uint16_t ready = 0, missing = 0;
    for (const auto& pos : occupied)
    {
        const int bit = 1 << ((pos.x & 3) + 4 * (pos.z & 3));
        if (missing & bit)
            continue;
        const auto found = m_renderChunksByPosition.find(GetBlockSparseIndex(pos.x, pos.y, pos.z));
        auto* chunk = found == m_renderChunksByPosition.end() ? nullptr : found->second;
        const int index = chunk ? chunk->GetViewIndex() : -1;
        // Match FillRenderQueue even while an edit is being rebuilt. Drawing the
        // distant surface over a still-visible floor causes a one-frame flash.
        if (index >= 0 && size_t(index) < m_visibleChunks.size() && m_visibleChunks[index] == chunk &&
            chunk->HasRenderableMesh())
        {
            ready |= bit;
            continue;
        }
        // Off-screen sections cannot block the handoff. Visible, unbuilt sections still need the fallback.
        const auto lo = BlockCommon::ConvertToRealPosition(pos.x * 16, pos.y * 16, pos.z * 16, 7) - origin;
        CShapeAABB box;
        box.SetMinMax(lo, lo + Vector3(size, size, size));
        if (camera.GetFrustum()->TestBox(&box))
            missing |= bit;
    }
    // Local regions are complete once unlocked. Remote summaries can cover columns not yet received.
    if (ready && !missing && !IsRemote())
        return 0xffff;
    return ready & ~missing;
}
