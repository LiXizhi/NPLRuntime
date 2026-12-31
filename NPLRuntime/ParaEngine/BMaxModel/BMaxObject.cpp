//-----------------------------------------------------------------------------
// Class:	
// Authors:	Leio, LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine Co.
// Date:	2015.5.19
// Desc: 
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "BMaxObject.h"
#include "RealWorldModels.h"
#include "ParaWorldAsset.h"
#include "SceneState.h"
#include "EffectManager.h"
#include "BlockEngine/BlockCommon.h"
#include "BlockEngine/BlockWorldClient.h"
#include "BlockEngine/BlockModel.h"
#include "ParaXModel/ParaXModel.h"
#include "PhysicsWorld.h"
#include "ShapeOBB.h"
#include "ShapeAABB.h"
#include "IScene.h"
#include <vector>
#include "ParaXModel/ParaXModelExporter.h"
namespace ParaEngine
{
	BMaxObject::BMaxObject()
		:m_fScale(1.0f), m_fPitch(0.f), m_fRoll(0.f), m_fLastBlockLight(0.f), m_dwLastBlockHash(0), m_bEnableAnim(true), m_curTime(0),
		m_nPhysicsGroup(0), m_dwPhysicsGroupMask(0xffffffff), m_dwPhysicsMethod(PHYSICS_FORCE_NO_PHYSICS), m_sPhysicsShape("box"), m_dynamicPhysicsActor(nullptr), m_pLocalTransform(nullptr)
	{
		SetAttribute(OBJ_VOLUMN_FREESPACE);
	}

	BMaxObject::~BMaxObject()
	{
		if (m_pAnimatedMesh)
			m_pAnimatedMesh->m_boundInstances.erase(this);
		UnloadPhysics();
		UnloadDynamicPhysics();
		SAFE_DELETE(m_pLocalTransform);
	}

	int BMaxObject::GetChildAttributeObjectCount(int nColumnIndex /*= 0*/)
	{
		if (nColumnIndex == 0)
			return CBaseObject::GetChildAttributeObjectCount(nColumnIndex);
		else if (nColumnIndex == 1)
			// exposing primary asset and animation instance
			return 2;
		else
			return 0;
	}

	int BMaxObject::GetChildAttributeColumnCount()
	{
		return 2;
	}

	ParaEngine::IAttributeFields* BMaxObject::GetChildAttributeObject(int nRowIndex, int nColumnIndex /*= 0*/)
	{
		if (nColumnIndex == 0)
			return CBaseObject::GetChildAttributeObject(nRowIndex, nColumnIndex);
		else if (nColumnIndex == 1)
		{
			// exposing primary asset and animation instance
			if (nRowIndex == 0)
				return GetPrimaryAsset();
			else if (nRowIndex == 1)
				return GetAnimInstanceFields();
		}
		return NULL;
	}

	ParaEngine::IAttributeFields* BMaxObject::GetAnimInstanceFields()
	{
		return this;
	}

	float BMaxObject::GetScaling()
	{
		return m_fScale;
	}

	Matrix4* BMaxObject::GetRenderMatrix(Matrix4& mxWorld, int nRenderNumber /*= 0*/)
	{
		GetLocalTransform(&mxWorld);

		// world translation
		Vector3 vPos = GetRenderOffset();
		mxWorld._41 += vPos.x;
		mxWorld._42 += vPos.y;
		mxWorld._43 += vPos.z;

		return &mxWorld;
	}

	float BMaxObject::GetAssetHeight()
	{
		if (m_pAnimatedMesh && m_pAnimatedMesh->IsLoaded())
		{
			CParaXModel* pModel = m_pAnimatedMesh->GetModel();
			if (pModel)
			{
				return pModel->GetHeader().maxExtent.y * m_fScale;
			}
		}
		return GetHeight();
	}

	bool BMaxObject::CanHasPhysics()
	{
		return IsPhysicsEnabled();
	}

	void BMaxObject::SetScaling(float fScale)
	{
		if (m_fScale != fScale)
		{
			m_fScale = fScale;
			SetGeometryDirty(true);
		}
	}

	float BMaxObject::GetPitch()
	{
		return m_fPitch;
	};

 	void BMaxObject::SetPitch(float fValue)
	{
		if (m_fPitch != fValue)
		{
			m_fPitch = fValue;
			SetGeometryDirty(true);
		}
	};

 	float BMaxObject::GetRoll()
	{
		return m_fRoll;
	};

 	void BMaxObject::SetRoll(float fValue)
	{
		if (m_fRoll != fValue)
		{
			m_fRoll = fValue;
			SetGeometryDirty(true);
		}
	};

	void BMaxObject::SetAssetFileName(const std::string& sFilename)
	{
		auto pNewModel = CGlobals::GetAssetManager()->LoadParaX("", sFilename);
		if (m_pAnimatedMesh != pNewModel)
		{
			UnloadPhysics();
			if (m_pAnimatedMesh)
				m_pAnimatedMesh->m_boundInstances.erase(this);
			m_pAnimatedMesh = pNewModel;
			if (m_pAnimatedMesh)
				m_pAnimatedMesh->m_boundInstances.insert(this);
			m_CurrentAnim.MakeInvalid();
			SetGeometryDirty(true);
		}
	}

	Matrix4* BMaxObject::GetAttachmentMatrix(Matrix4& matOut, int nAttachmentID /*= 0*/, int nRenderNumber /*= 0*/)
	{
		if (m_pAnimatedMesh && m_pAnimatedMesh->IsLoaded())
		{
			CParaXModel* pModel = m_pAnimatedMesh->GetModel();
			if (pModel)
			{
				Matrix4* pOut = &matOut;
				if (pModel->GetAttachmentMatrix(pOut, nAttachmentID, m_CurrentAnim, AnimIndex(), 0.f, m_CurrentAnim, AnimIndex(), 0.f))
				{
					Matrix4 matScale;
					float fScaling = GetScaling();
					if (fabs(fScaling - 1.0f) > FLT_TOLERANCE)
					{
						ParaMatrixScaling(&matScale, fScaling, fScaling, fScaling);
						(*pOut) = (*pOut)*matScale;
					}
					return pOut;
				}
			}
		}
		return NULL;
	}

	AssetEntity* BMaxObject::GetPrimaryAsset()
	{
		return m_pAnimatedMesh.get();
	}

	void BMaxObject::UpdateGeometry()
	{
		SetGeometryDirty(false);
		if (m_pAnimatedMesh && m_pAnimatedMesh->IsLoaded())
		{
			Vector3 vMin, vMax;
			if (m_pAnimatedMesh->GetBoundingBox(&vMin, &vMax))
			{
				Matrix4 mat;
				GetLocalTransform(&mat);
				CShapeOBB obb(CShapeBox(vMin, vMax), mat);
				CShapeBox minmaxBox;
				minmaxBox.Extend(obb);
				SetAABB(&minmaxBox.GetMin(), &minmaxBox.GetMax());
			}

			UnloadPhysics();
			if (m_dwPhysicsMethod == 0)
				m_dwPhysicsMethod = PHYSICS_LAZY_LOAD;
			else if (IsPhysicsEnabled() && ((m_dwPhysicsMethod&PHYSICS_ALWAYS_LOAD)>0))
			{
				LoadPhysics();
			}
		}
	}

	void BMaxObject::ApplyBlockLighting(SceneState * sceneState)
	{
		BlockWorldClient* pBlockWorldClient = BlockWorldClient::GetInstance();
		if (pBlockWorldClient && pBlockWorldClient->IsInBlockWorld())
		{
			uint8_t brightness[2];
			Uint16x3 blockId_ws(0, 0, 0);
			Vector3 vPos = GetPosition();
			BlockCommon::ConvertToBlockIndex(vPos.x, vPos.y + 0.1f, vPos.z, blockId_ws.x, blockId_ws.y, blockId_ws.z);
			float fLightness;

			pBlockWorldClient->GetBlockMeshBrightness(blockId_ws, brightness);
			// block light
			float fBlockLightness = Math::Max(pBlockWorldClient->GetLightBrightnessFloat(brightness[0]), 0.1f);
			sceneState->GetCurrentLightStrength().y = fBlockLightness;
			// sun light
			fLightness = Math::Max(pBlockWorldClient->GetLightBrightnessFloat(brightness[1]), 0.1f);
			sceneState->GetCurrentLightStrength().x = fLightness;
			fLightness *= pBlockWorldClient->GetSunIntensity();
			fLightness = Math::Max(fLightness, fBlockLightness);

			if (!sceneState->IsDeferredShading())
			{
				sceneState->GetLocalMaterial().Ambient = (LinearColor(fLightness*0.7f, fLightness*0.7f, fLightness*0.7f, 1.f));
				sceneState->GetLocalMaterial().Diffuse = (LinearColor(fLightness*0.4f, fLightness*0.4f, fLightness*0.4f, 1.f));
			}
			else
			{
				sceneState->GetLocalMaterial().Diffuse = LinearColor::White;
			}

			sceneState->EnableLocalMaterial(true);
		}
	}

	void BMaxObject::SetLocalTransform(const Matrix4& mXForm)
	{
		if (!m_pLocalTransform)
		{
			m_pLocalTransform = new Matrix4();
		}
		*m_pLocalTransform = mXForm;
		SetGeometryDirty(true);
	}

	void BMaxObject::GetLocalTransform(Matrix4* localTransform)
	{
		if (!localTransform)
			return;

		Matrix4 mxWorld;
		bool bIsIdentity = true;

		float fYaw = GetYaw();
		if (fYaw != 0.f)
		{
			Matrix4 matYaw;
			ParaMatrixRotationY(&matYaw, fYaw);
			mxWorld = bIsIdentity ? matYaw : matYaw.Multiply4x3(mxWorld);
			bIsIdentity = false;
		}

		if (GetPitch() != 0.f)
		{
			Matrix4 matPitch;
			ParaMatrixRotationX(&matPitch, GetPitch());
			mxWorld = bIsIdentity ? matPitch : matPitch.Multiply4x3(mxWorld);
			bIsIdentity = false;
		}

		if (GetRoll() != 0.f)
		{
			Matrix4 matRoll;
			ParaMatrixRotationZ(&matRoll, GetRoll());
			mxWorld = bIsIdentity ? matRoll : matRoll.Multiply4x3(mxWorld);
			bIsIdentity = false;
		}

		float fScaling = GetScaling();
		if (fabs(fScaling - 1.0f) > FLT_TOLERANCE)
		{
			Matrix4 matScale;
			matScale.makeScale(fScaling, fScaling, fScaling);
			mxWorld = bIsIdentity ? matScale : matScale.Multiply4x3(mxWorld);
			bIsIdentity = false;
		}

		if (m_pLocalTransform)
		{
			mxWorld = bIsIdentity ? *m_pLocalTransform : m_pLocalTransform->Multiply4x3(mxWorld);
			bIsIdentity = false;
		}

		if (bIsIdentity)
			mxWorld.identity();

		*localTransform = mxWorld;
	}

	bool BMaxObject::UpdateModel(SceneState * sceneState /*= NULL*/)
	{
		if (!m_pAnimatedMesh)
			return false;
		int nIndex = (sceneState && IsLODEnabled()) ? m_pAnimatedMesh->GetLodIndex(sceneState->GetCameraToCurObjectDistance(), GetScaling()) : 0;
		CParaXModel* pModel = m_pAnimatedMesh->GetModel(nIndex);
		
		if (pModel == NULL)
			return false;
		// just a single standing animation is supported now and looped. 
		if (!m_CurrentAnim.IsValid())
			m_CurrentAnim = pModel->GetAnimIndexByID(0);
		if (m_CurrentAnim.IsValid() && IsAnimEnabled())
		{
			int nAnimLength = std::max(1, m_CurrentAnim.nEndFrame - m_CurrentAnim.nStartFrame);
			int nToDoFrame = (m_CurrentAnim.nCurrentFrame + (int)(sceneState->dTimeDelta * 1000)) % nAnimLength;
			m_CurrentAnim.nCurrentFrame = nToDoFrame;
		}
		pModel->m_CurrentAnim = m_CurrentAnim;
		pModel->m_NextAnim.nIndex = 0;
		pModel->m_BlendingAnim.MakeInvalid();
		pModel->blendingFactor = 0;
		pModel->animate(sceneState, NULL, GetAnimInstanceFields());
		return true;
	}

	bool BMaxObject::HasAlphaBlendedObjects()
	{
		auto* model = m_pAnimatedMesh ? m_pAnimatedMesh->TryGetModel() : nullptr;
		return GetOpacity() < 1.f || (model && model->HasAlphaBlendedObjects());
	}

	HRESULT BMaxObject::Draw(SceneState * sceneState)
	{
		if (!m_pAnimatedMesh)
			return E_FAIL;
		if (GetPrimaryTechniqueHandle() < 0)
		{
			// try loading the asset if it has not been done before. 
			m_pAnimatedMesh->LoadAsset();
			if (m_pAnimatedMesh->IsLoaded())
			{
				SetPrimaryTechniqueHandle(m_pAnimatedMesh->GetPrimaryTechniqueHandle());
				UpdateGeometry();
			}
			return E_FAIL;
		}

		if (!CGlobals::GetEffectManager()->IsCurrentEffectValid())
		{
			return E_FAIL;
		}
		sceneState->SetCurrentSceneObject(this);

		int nIndex = (sceneState && sceneState->IsLODEnabled()) ?
			m_pAnimatedMesh->GetLodIndex(sceneState->GetCameraToCurObjectDistance(), GetScaling()) : 0;
		CParaXModel* pModel = m_pAnimatedMesh->GetModel(nIndex);
		if (pModel == NULL)
			return E_FAIL;
		
		int nRestoreSpecialTextures = -1;
		for (auto const & tex : mReplaceTextures)
		{
			if(pModel->specialTextures[tex.first] >= 0)
				pModel->replaceTextures[pModel->specialTextures[tex.first]] = tex.second;
			else
			{
				// if there is only one texture, we will force replace it even there is no special replaceable id redefined.
				if (pModel->GetObjectNum().nTextures <= 1 && nRestoreSpecialTextures<0)
				{
					nRestoreSpecialTextures = tex.first;
					pModel->specialTextures[tex.first] = tex.first;
					pModel->replaceTextures[pModel->specialTextures[tex.first]] = tex.second;
					break;
				}
			}
		}

		sceneState->SetCurrentSceneObject(this);
		SetFrameNumber(sceneState->m_nRenderCount);
		// get world transform matrix
		Matrix4 mxWorld;
		GetRenderMatrix(mxWorld);


		RenderDevicePtr pRenderDevice = CGlobals::GetRenderDevice();
		EffectManager* pEffectManager = CGlobals::GetEffectManager();
		pEffectManager->applyObjectLocalLighting(this);

		CEffectFile* pEffectFile = pEffectManager->GetCurrentEffectFile();
		CGlobals::GetWorldMatrixStack().push(mxWorld);

		// ApplyBlockLighting(sceneState);

		
		CApplyObjectLevelParamBlock p(GetEffectParamBlock());

		if (pEffectFile == 0)
		{
			// TODO: Fixed Function. 
		}
		else
		{
			bool bUsePointTextureFilter = false;

			// apply block space lighting for object whose size is comparable to a single block size
			if (CheckAttribute(MESH_USE_LIGHT) && !(sceneState->IsShadowPass()))
			{
				BlockWorldClient* pBlockWorldClient = BlockWorldClient::GetInstance();
				if (pBlockWorldClient && pBlockWorldClient->IsInBlockWorld())
				{
					Vector3 vPos = GetPosition();
					vPos.y += 0.1f;
					Uint16x3 blockId_ws(0, 0, 0);
					BlockCommon::ConvertToBlockIndex(vPos.x, vPos.y, vPos.z, blockId_ws.x, blockId_ws.y, blockId_ws.z);
					DWORD dwPositionHash = blockId_ws.GetHashCode();
					uint8_t brightness[2];
					pBlockWorldClient->GetBlockMeshBrightness(blockId_ws, brightness, 2);
					// block light
					float fBlockLightness = Math::Max(pBlockWorldClient->GetLightBrightnessLinearFloat(brightness[0]), 0.1f);
					sceneState->GetCurrentLightStrength().y = fBlockLightness;
					// sun light
					float fSunLightness = Math::Max(pBlockWorldClient->GetLightBrightnessLinearFloat(brightness[1]), 0.1f);
					sceneState->GetCurrentLightStrength().x = fSunLightness;

					float fLightness = Math::Max(fBlockLightness, fSunLightness*pBlockWorldClient->GetSunIntensity());
					if (m_fLastBlockLight != fLightness)
					{
						float fMaxStep = (float)(sceneState->dTimeDelta*0.5f);
						if (dwPositionHash == m_dwLastBlockHash || m_dwLastBlockHash == 0)
							m_fLastBlockLight = fLightness;
						else
							Math::SmoothMoveFloat1(m_fLastBlockLight, fLightness, fMaxStep);

						fLightness = m_fLastBlockLight;
					}
					else
					{
						m_dwLastBlockHash = dwPositionHash;
					}
					if (!sceneState->IsDeferredShading())
					{
						sceneState->GetLocalMaterial().Ambient = (LinearColor(fLightness*0.7f, fLightness*0.7f, fLightness*0.7f, 1.f));
						sceneState->GetLocalMaterial().Diffuse = (LinearColor(fLightness*0.4f, fLightness*0.4f, fLightness*0.4f, 1.f));
					}
					else
					{
						sceneState->GetLocalMaterial().Diffuse = LinearColor::White;
					}

					if (auto* params = GetEffectParamBlock())
					{
						auto* value = params->GetParameter("BMaxTint");
						if (value && value->m_type == CParameter::PARAM_VECTOR3)
						{
							const Vector3 tint = (Vector3)*value;
							auto& material = sceneState->GetLocalMaterial();
							material.Diffuse.r *= tint.x; material.Diffuse.g *= tint.y; material.Diffuse.b *= tint.z;
							if (!sceneState->IsDeferredShading()) {
								material.Ambient.r *= tint.x; material.Ambient.g *= tint.y; material.Ambient.b *= tint.z;
							}
						}
					}
					sceneState->EnableLocalMaterial(true);
					bUsePointTextureFilter = bUsePointTextureFilter || pBlockWorldClient->GetUsePointTextureFiltering();
				}
			}

			if (bUsePointTextureFilter)
			{
				pEffectManager->SetSamplerState(0, ESamplerStateType::MINFILTER, D3DTEXF_POINT);
				pEffectManager->SetSamplerState(0, ESamplerStateType::MAGFILTER, D3DTEXF_POINT);
			}
			else
			{
				pEffectManager->SetSamplerState(0, ESamplerStateType::MINFILTER, pEffectManager->GetDefaultSamplerState(0, ESamplerStateType::MINFILTER));
				pEffectManager->SetSamplerState(0, ESamplerStateType::MAGFILTER, pEffectManager->GetDefaultSamplerState(0, ESamplerStateType::MAGFILTER));
			}

			// just a single standing animation is supported now and looped. 
			UpdateModel(sceneState);
			auto* visual = pModel;
			CParaXModel* accents = nullptr;
			auto* look = GetModelLook();
			if ((RealWorld::ModelCache::active || look) && !nIndex && pModel->IsBmaxModel() && !pModel->m_pVoxelModel)
			{
				float distance = sceneState->GetCameraToCurObjectDistance();
				if (!sceneState->IsLODEnabled() || distance < 14.f || distance < 48.f * GetScaling() * pModel->GetBoundingRadius())
					if (auto* cache = RealWorld::ModelCache::select(look))
						visual = cache->render(*m_pAnimatedMesh, pModel, sceneState->GetRenderFrameCount(), accents, look);
			}
			visual->draw(sceneState, p.GetParamsBlock(), -1, accents != nullptr);
			if (accents) accents->draw(sceneState, p.GetParamsBlock());
		}

		if (nRestoreSpecialTextures >= 0)
		{
			pModel->specialTextures[nRestoreSpecialTextures] = -1;
			pModel->replaceTextures[nRestoreSpecialTextures] = nullptr;
		}

		CGlobals::GetWorldMatrixStack().pop();
		return S_OK;
	}

	void BMaxObject::LoadPhysics()
	{
		if (m_dwPhysicsMethod > 0 && IsPhysicsEnabled() && (GetStaticActorCount() == 0))
		{
			if (m_pAnimatedMesh && m_pAnimatedMesh->IsLoaded())
			{
				CParaXModel* ppMesh = m_pAnimatedMesh->GetModel();
				if (ppMesh == 0 || ppMesh->GetHeader().maxExtent.x <= 0.f)
				{
					EnablePhysics(false); // disable physics forever, if failed loading physics data
					return;
				}
				// get world transform matrix
				Matrix4 mxWorld;
				GetWorldTransform(mxWorld);
				IParaPhysicsActor* pActor = CGlobals::GetPhysicsWorld()->CreateStaticMesh(m_pAnimatedMesh.get(), mxWorld, m_nPhysicsGroup, &m_staticActors, this);
				if (m_staticActors.empty())
				{
					// disable physics forever, if no physics actors are loaded. 
					EnablePhysics(false);
				}
			}
		}
	}

	void BMaxObject::SetAlwaysLoadPhysics(bool bEnable)
	{
		if (bEnable)
		{
			m_dwPhysicsMethod |= PHYSICS_ALWAYS_LOAD;
		}
		else
		{
			m_dwPhysicsMethod &= (~PHYSICS_ALWAYS_LOAD);
		}
	}

	void BMaxObject::UnloadPhysics()
	{
		int nSize = (int)m_staticActors.size();
		if (nSize > 0)
		{
			for (int i = 0; i < nSize; ++i)
			{
				CGlobals::GetPhysicsWorld()->ReleaseActor(m_staticActors[i]);
			}
			m_staticActors.clear();
		}
	}

	void BMaxObject::SetPhysicsGroup(int nGroup)
	{
		PE_ASSERT(0 <= nGroup && nGroup < 32);
		if (m_nPhysicsGroup != nGroup)
		{
			m_nPhysicsGroup = nGroup;
			UnloadPhysics();
			if (m_dynamicPhysicsActor)
				m_dynamicPhysicsActor->SetCollisionFilter((short)m_nPhysicsGroup, (short)(m_dwPhysicsGroupMask & 0xffff));
		}
	}

	void BMaxObject::SetPhysicsGroupMask(DWORD dwValue)
	{
		if (m_dwPhysicsGroupMask != dwValue)
		{
			m_dwPhysicsGroupMask = dwValue;
			if (m_dynamicPhysicsActor)
				m_dynamicPhysicsActor->SetCollisionFilter((short)m_nPhysicsGroup, (short)(m_dwPhysicsGroupMask & 0xffff));
		}
	}

	DWORD BMaxObject::GetPhysicsGroupMask()
	{
		return m_dwPhysicsGroupMask;
	}

	int BMaxObject::GetPhysicsGroup()
	{
		return m_nPhysicsGroup;
	}

	void BMaxObject::EnablePhysics(bool bEnable)
	{
		if (IsDynamicPhysicsEnabled())
			return;
		if (!bEnable){
			UnloadPhysics();
			m_dwPhysicsMethod |= PHYSICS_FORCE_NO_PHYSICS;
		}
		else
		{
			m_dwPhysicsMethod &= (~PHYSICS_FORCE_NO_PHYSICS);
			if ((m_dwPhysicsMethod&PHYSICS_ALWAYS_LOAD)>0)
				LoadPhysics();
		}
	}

	bool BMaxObject::IsPhysicsEnabled()
	{
		return !((m_dwPhysicsMethod & PHYSICS_FORCE_NO_PHYSICS)>0);
	}

	void BMaxObject::SetPhysicsShape(const char* shape)
	{
		m_sPhysicsShape = shape ? shape : "box";
	}

	const char* BMaxObject::GetPhysicsShape()
	{
		return m_sPhysicsShape.c_str();
	}

	void BMaxObject::SetPhysicsProperty(const char* property)
	{
		if (m_dynamicPhysicsActor)
		{
			CGlobals::GetPhysicsWorld()->SetActorPhysicsProperty(m_dynamicPhysicsActor, property);
		}
	}

	const char* BMaxObject::GetPhysicsProperty(const char* inputTable)
	{
		if (m_dynamicPhysicsActor)
		{
			return CGlobals::GetPhysicsWorld()->GetActorPhysicsProperty(m_dynamicPhysicsActor, inputTable);
		}
		return "";
	}

	void BMaxObject::EnableDynamicPhysics(bool bEnable)
	{
		if (IsPhysicsEnabled())
			EnablePhysics(false);

		if (bEnable)
		{
			m_dwPhysicsMethod |= PHYSICS_FORCE_DYNAMIC;
			LoadDynamicPhysics();
		}
		else
		{
			m_dwPhysicsMethod &= (~PHYSICS_FORCE_DYNAMIC);
			UnloadDynamicPhysics();
		}
	}

	bool BMaxObject::IsDynamicPhysicsEnabled()
	{
		return (m_dwPhysicsMethod & PHYSICS_FORCE_DYNAMIC) > 0;
	}

	void BMaxObject::LoadDynamicPhysics()
	{
		if (m_dynamicPhysicsActor == nullptr)
		{
			m_dynamicPhysicsActor = CGlobals::GetPhysicsWorld()->CreateDynamicMesh(this);
		}
	}

	void BMaxObject::UnloadDynamicPhysics()
	{
		if (m_dynamicPhysicsActor != nullptr)
		{
			CGlobals::GetPhysicsWorld()->ReleaseActor(m_dynamicPhysicsActor);
			m_dynamicPhysicsActor = nullptr;
		}
	}

	void BMaxObject::ApplyCentralImpulse(const Vector3& impulse)
	{
		if (m_dynamicPhysicsActor != nullptr)
		{
			m_dynamicPhysicsActor->ApplyCentralImpulse(PARAVECTOR3(impulse.x, impulse.y, impulse.z));
		}
	}

	void BMaxObject::EnableAnim(bool bAnimated)
	{
		m_bEnableAnim = bAnimated;
	}

	bool BMaxObject::IsAnimEnabled()
	{
		return m_bEnableAnim;
	}

	int BMaxObject::GetTime()
	{
		return m_curTime;
	}

	void BMaxObject::SetTime(int nTime)
	{
		m_curTime = nTime;
	}

	void BMaxObject::SetAnimFrame(int nFrame)
	{
		if (m_CurrentAnim.IsValid() && !m_CurrentAnim.IsUndetermined())
		{
			int nLength = m_CurrentAnim.nEndFrame - m_CurrentAnim.nStartFrame;
			if (nLength > 0 && nFrame >= 0)
			{
				if (nFrame <= nLength)
				{
					m_CurrentAnim.nCurrentFrame = m_CurrentAnim.nStartFrame + nFrame;
				}
				else
				{
					m_CurrentAnim.nCurrentFrame = m_CurrentAnim.nStartFrame + nFrame % nLength;
				}
			}
		}
	}

	int BMaxObject::GetAnimFrame()
	{
		return m_CurrentAnim.IsValid() ? (m_CurrentAnim.nCurrentFrame - m_CurrentAnim.nStartFrame) : 0;
	}

	TextureEntity* BMaxObject::GetReplaceableTexture(int ReplaceableTextureID)
	{
		auto iter=mReplaceTextures.find(ReplaceableTextureID);
		return (mReplaceTextures.end()==iter)?nullptr:iter->second;
	}

	bool BMaxObject::SetReplaceableTexture(int ReplaceableTextureID,TextureEntity* pTextureEntity)
	{
		mReplaceTextures[ReplaceableTextureID]=pTextureEntity;
		return true;
	}

	int BMaxObject::GetStaticActorCount()
	{
		return (int)m_staticActors.size();
	}

	int BMaxObject::InstallFields(CAttributeClass* pClass, bool bOverride)
	{
		CTileObject::InstallFields(pClass, bOverride);
		pClass->AddField("UpdateModel", FieldType_void, (void*)UpdateModel_s, (void*)0, NULL, "", bOverride);
		return S_OK;
	}
}
