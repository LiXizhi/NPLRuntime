#pragma once
#ifdef EMSCRIPTEN_SINGLE_THREAD
#include "VertexFVF.h"
#endif
#include "IAttributeFields.h"
#include "math/ShapeSphere.h"
#include "BaseCamera.h"
#include "Framework/Interface/Render/IGPUPassTimer.h"

namespace ParaEngine
{
	class DistantImpostorRenderer;
	class ForwardTerrainMesh;
	class BlockWorldClient;
	class CRenderTarget;
	class RenderableChunk;
	class BlockRenderTask;

	/** Draws a live surface LOD behind the scene. Preview and custom camera modes
	 * retain the incremental, full-detail render target.
	 */
	class CMultiFrameBlockWorldRenderer : public IAttributeFields
	{
	public:
		CMultiFrameBlockWorldRenderer(BlockWorldClient* pWorld);
		~CMultiFrameBlockWorldRenderer();
		ATTRIBUTE_DEFINE_CLASS(CMultiFrameBlockWorldRenderer);

		/** this class should be implemented if one wants to add new attribute. This function is always called internally.*/
		virtual int InstallFields(CAttributeClass* pClass, bool bOverride);

		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, IsEnabled_s, bool*)	{ *p1 = cls->IsEnabled(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetEnabled_s, bool)	{ cls->SetEnabled(p1); return S_OK; }

		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetRealTime_s, bool*) { *p1 = cls->m_realTime; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetRealTime_s, bool) { cls->m_realTime = p1; cls->SetDirty(true); return S_OK; }

		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, IsDirty_s, bool*)	{ *p1 = cls->IsDirty(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetDirty_s, bool)	{ cls->SetDirty(p1); return S_OK; }

		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, IsUseMyCamera_s, bool*)	{ *p1 = cls->IsUseMyCamera(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetUseMyCamera_s, bool)	{ cls->SetUseMyCamera(p1); return S_OK; }

		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, IsDebugImage_s, bool*)	{ *p1 = cls->IsDebugImage(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetDebugImage_s, bool)	{ cls->SetDebugImage(p1); return S_OK; }


		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, IsFinished_s, bool*)	{ *p1 = cls->IsFinished(); return S_OK; }
		

		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetMaxChunksToDrawPerTick_s, int*)	{ *p1 = cls->GetMaxChunksToDrawPerTick(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetMaxChunksToDrawPerTick_s, int)	{ cls->SetMaxChunksToDrawPerTick(p1); return S_OK; }
		
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetRenderDistance_s, int*)	{ *p1 = cls->GetRenderDistance(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetRenderDistance_s, int)	{ cls->SetRenderDistance(p1); return S_OK; }
		
	public:
		/** draw some chunks if not finished. 
		* @param nMaxChunks: how many chunks to draw. if -1 (default), we will use m_nMaxChunksToDrawPerTick
		* @return true if finished. 
		*/
		bool Draw(int nMaxChunks = -1);

		/** render the image to the screen, with z test enabled and z-write disabled. As if drawing on the skybox. */
		bool DrawToSkybox();
		bool CanDrawForwardTerrain() const;
        bool DrawForwardTerrain();
        void ResolveForwardHandoff();
		int GetLiveTerrainDistance() const { return m_bEnabled && UsesLiveTerrain() ? m_nRenderDistance : 0; }
		int GetTerrainPath() const { return m_bEnabled && m_nRenderDistance > 0 ? m_terrainPath : 0; }
        void BeginTerrainView() { m_terrainPath = 0; m_terrainCPUms = 0; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetTerrainPath_s, int*) { *p1 = cls->GetTerrainPath(); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetTerrainDepthView_s, int*) { *p1 = cls->m_depthView; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetTerrainDepthView_s, int) { cls->m_depthView = p1; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetTerrainCPUTime_s, float*) { *p1 = cls->m_terrainCPUms; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetGPUTiming_s, bool*) { *p1 = bool(cls->m_gpuTimes); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, SetGPUTiming_s, bool) { cls->SetGPUTiming(p1); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetGPUSample_s, int*) { *p1 = cls->m_gpuTimes ? cls->m_gpuTimes->sample : 0; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetTerrainGPUTime_s, float*) { *p1 = cls->m_gpuTimes ? cls->m_gpuTimes->ms[0] : -1.f; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetImpostorGPUTime_s, float*) { *p1 = cls->m_gpuTimes ? cls->m_gpuTimes->ms[1] : -1.f; return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, GetCompositeGPUTime_s, float*) { *p1 = cls->m_gpuTimes ? cls->m_gpuTimes->ms[2] : -1.f; return S_OK; }
		std::shared_ptr<DistantImpostorRenderer> m_impostors;
		int DistantStat(int index) const;
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantRenderFileReads_s, int*) { *p1 = cls->DistantStat(6); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantRenderInflates_s, int*) { *p1 = cls->DistantStat(7); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantWorkerFileReads_s, int*) { *p1 = cls->DistantStat(8); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantWorkerInflates_s, int*) { *p1 = cls->DistantStat(9); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantWorkerDeflates_s, int*) { *p1 = cls->DistantStat(10); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantUploadBytes_s, int*) { *p1 = cls->DistantStat(0); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantGPUBytes_s, int*) { *p1 = cls->DistantStat(1); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantRegionBytes_s, int*) { *p1 = cls->DistantStat(2); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantDraws_s, int*) { *p1 = cls->DistantStat(3); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantCompletedRegions_s, int*) { *p1 = cls->DistantStat(4); return S_OK; }
		ATTRIBUTE_METHOD1(CMultiFrameBlockWorldRenderer, DistantLegacyRegions_s, int*) { *p1 = cls->DistantStat(5); return S_OK; }

		/** show the image on left top corner for debugging */
		bool IsDebugImage() const;
		void SetDebugImage(bool val);

		/** whether multi frame rendering is enabled. */
		bool IsEnabled() const;
		void SetEnabled(bool val);

		/** default to false. if true, we will use a separate camera other than the global scene's camera.
		* if false, we will use copy scene camera to my camera whenever it moves.
		*/
		bool IsUseMyCamera() const;
		void SetUseMyCamera(bool val);

		/** max number of chunks to draw per tick*/
		int GetMaxChunksToDrawPerTick() const;
		void SetMaxChunksToDrawPerTick(int val);

		void CheckCreateActiveChunks();

		/** whether render the image to sky box. true by default. */
		bool IsDrawToSkybox() const;
		void SetDrawToSkybox(bool val);

		/** this is true if camera has moved. and we need to start a repaint.
		Please note even it is not dirty, it does not mean the image is finished.*/
		bool IsDirty() const;
		void SetDirty(bool val);

		bool IsFinished() const;
		void SetFinished(bool val);

		/** max number of blocks to render from eye to farthest one*/
		int GetRenderDistance() const;
		void SetRenderDistance(int val);

		void DeleteDeviceObjects();
		void RendererRecreated();

		/** get the camera object. create if the camera does not exist.*/
		CBaseCamera* GetCamera();

	protected:
		/** a render target will be created */
		virtual CRenderTarget* CreateGetRenderTarget(bool bCreateIfNotExist = true);

		bool DrawInternal(int nMaxChunks);
		bool UsesLiveTerrain() const { return m_realTime && m_bDrawToSkybox && !m_bUseMyCamera && !m_bDebugImage; }
		bool DrawLiveTerrain(bool realDepth = false, bool separateTarget = false, bool overlapOnly = false, IGPUPassTimer* timer = nullptr);
		bool DrawLayeredTerrain();
		void SetGPUTiming(bool enabled) { m_gpuTimes = enabled ? std::make_shared<GPUPassTimes>() : nullptr; }
		std::shared_ptr<GPUPassTimes> m_gpuTimes;
		// 0 = inactive, 1 = sky fallback, 2 = sampled far layer, 3 = forward.
		int m_terrainPath = 0, m_depthView = 0;
		float m_terrainCPUms = 0.f;
		IRHIRenderTarget* m_farColor = nullptr;
		asset_ptr<TextureEntity> m_farDepth;
#ifdef EMSCRIPTEN_SINGLE_THREAD
        std::shared_ptr<ForwardTerrainMesh> m_forwardMesh;
        std::vector<LINEVERTEX> m_forwardOverlap; // streamed fallback when buffers are unavailable
#endif
		bool m_realTime = true;

		void DrawRenderTasks(BlockRenderPass nCurRenderPass);

		/**
		* @param pbFromMainBuffer: output a boolean. if return it means that the returned chunk is from the main renderer buffer. 
		* if false, it means that it is from this class's own buffer. 
		*/
		RenderableChunk* GetRenderableChunkByPosition(const Int16x3& chunkPos, int nBufferIndex, bool* pbFromMainBuffer);

		/** get chunk column position according to render progress.
		* @param nProgress: the render progress. 
		* @param outChunkPos: output chunk position. 
		* @return true if chunk position is found. if false, it means we have finished all chunks. 
		*/
		bool GetChunkByProgress(int nProgress, Int16x3& outChunkPos, bool bIsResuming = false);

		void ResetProgress();

		/** calculate camera related parameters for used in later multi-frame rendering. */
		void UpdateViewParams();


		void SetEyeBlockId(const Uint16x3& eyePos);
		const Uint16x3& GetEyeBlockId();

		const Uint16x3& GetEyeChunkId();
	protected:
		BlockWorldClient* m_pWorld;

		/** the render target that stores the final image. */
		WeakPtr m_renderTarget;

		/** max number of blocks to render from eye to farthest one*/
		int m_nRenderDistance;

		/** max number of chunks to draw per tick*/
		int m_nMaxChunksToDrawPerTick;

		/** this is true if camera has moved. and we need to start a repaint. 
		Please note even it is not dirty, it does not mean the image is finished.*/
		bool m_bIsDirty;

		/** if the image is ready for use. Please note that one can still use the image even if it is not ready 
		for example to show in-progress result to the user. */
		bool m_bIsFinished;

		/** whether multi frame rendering is enabled. */
		bool m_bEnabled;

		/** whether render the image to sky box. true by default. */
		bool m_bDrawToSkybox;

		/** get the current progress*/
		int m_nProgress;
		/** get the current render pass */
		int m_nCurRenderPass;
				
		/** renderable chunks that is rebuilt each frame with some new data. */
		std::vector<RenderableChunk*> m_activeChunks;

		/** only used temporarily when rendering blocks*/
		std::vector<BlockRenderTask*> m_tempRenderTasks;

		/** pending render task. Because RenderableChunk is not valid across frames, we can only cache their chunk locations 
		* Array of chunk position
		*/
		std::vector<Int16x3> m_alphaTestTasks;
		std::vector<Int16x3> m_alphaBlendTasks;
		std::vector<Int16x3> m_reflectedWaterTasks;

		//
		// camera related parameters
		//
		CBaseCamera* m_pCamera;
		Uint16x3 m_curCamChunkId;
		Uint16x3 m_curCamBlockId;
		CShapeSphere m_sEyeSphere;
		int32 m_chunkViewSize;
		CCameraFrustum m_frustum;
		Uint16x3 m_startIdx, m_endIdx;
		Vector3 m_renderOrig;
		/** default to false. if true, we will use a separate camera other than the global scene's camera.
		* if false, we will use copy scene camera to my camera whenever it moves. 
		*/
		bool m_bUseMyCamera;

		/** show the image on left top corner for debugging */
		bool m_bDebugImage;

	private:
		int32 m_nIndex;
		int32 m_dx;
		int32 m_dz;
		int32 m_length;
		int32 m_k;
		int32 m_i;
		int m_nProgressIndex;
		bool m_bCanResumeProgress;
	};
}

