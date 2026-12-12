//-----------------------------------------------------------------------------
// Class:	CParameterBlock
// Authors:	Li, Xizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2005.6.12
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#ifndef USE_NULL_RENDERER
#include "ShadowMap.h"
#endif
#include "ParaWorldAsset.h"
#include "effect_file.h"
#include "EffectManager.h"
#include "ViewportManager.h"
#include "SceneObject.h"
#include "AutoCamera.h"
#include "BlockEngine/BlockWorldClient.h"
#include "SunLight.h"

#include "ParameterBlock.h"
#include <cstring>

using namespace ParaEngine;
using namespace std;

namespace ParaEngine
{
	const string g_paramTypes[CParameter::PARAM_LAST] = {
		"unknown",
		"int",
		"float", 
		"boolean",
		"vector2",
		"vector3",
		"vector4",
		"matrix43",
		"rawbytes",
		"string",
		"texture",
	};
}

CParameter::operator bool() {
	return !!(*((BOOL*)GetRawData()));
}

bool CParameterBlock::AddParameter( const CParameter& p )
{
	map <string, CParameter>::iterator it = m_params.find(p.GetName());
	if(it!=m_params.end())
	{
		it->second = p;
	}
	else
	{
		m_params[p.GetName()] = p;
	}
	return true;
}

bool CParameterBlock::ApplyToEffect( CEffectFile* pEffectFile )
{
#ifndef NPLRUNTIME_SERVER
	if(!IsEmpty() && pEffectFile!=0 && pEffectFile->IsValid())
	{
		ParamIterator itCur, itEnd = EndIter();
		for (itCur = BeginIter(); itCur!=itEnd; ++itCur)
		{
			CParameter& p = itCur->second;
			if(p.m_type == CParameter::PARAM_TEXTURE_ENTITY)
			{
				const char* name = p.GetName().c_str();
				TextureEntity* pTextureEntity = (TextureEntity*)p;
				if(pTextureEntity != NULL && pTextureEntity->GetTexture())
				{
					if(name[0]>='0' && name[0]<='9')
					{
						int nIndex = atoi(name);
						pEffectFile->UnLockTexture(nIndex);
						pEffectFile->setTexture(nIndex, pTextureEntity);
						pEffectFile->LockTexture(nIndex);
					}
					else
					{
						pEffectFile->SetTextureByName(name, pTextureEntity);
					}
				}
			}
			else
			{
				pEffectFile->SetRawValue(p.GetName().c_str(), p.GetRawData(), 0, p.GetRawDataLength());
			}
		}
	}
#endif
	return true;
}

const string& ParaEngine::CParameter::GetTypeAsString()
{
	return g_paramTypes[m_type];
}

ParaEngine::CParameter::PARAMETER_TYPE ParaEngine::CParameter::SetTypeByString( const char* sType )
{
	if(sType== 0)
		return m_type;

	for (int i=0; i<PARAM_LAST; ++i)
	{
		if(g_paramTypes[i] == sType)
		{
			m_type = (PARAMETER_TYPE) i;
			break;
		}
	}
	return m_type;
}

bool ParaEngine::CParameter::SetValueByString( const char* sValue, int nType /*= -1*/ )
{
	if(sValue== 0)
		return false;
	if(nType>= 0 && nType < PARAM_LAST)
		m_type = (PARAMETER_TYPE) nType;
	switch(m_type)
	{
	case PARAM_INT:
		{
			int value;
			if(sscanf(sValue, "%d", &value)>0)
			{
				*this = value;
			}
			break;
		}
	case PARAM_BOOLEAN:
		{
			int value;
			if(sscanf(sValue, "%d", &value)>0)
			{
				*this = (bool)(value>0);
			}
			else
			{
				string sFalse = "false";
				*this = (bool)(sFalse != sValue);
			}
			break;
		}
	case PARAM_FLOAT:
		{
			float value;
			if(sscanf(sValue, "%f", &value)>0)
			{
				*this = value;
			}
			break;
		}
	case PARAM_VECTOR2:
		{
			Vector2 value;
			if(sscanf(sValue, "%f, %f", &value.x, &value.y)>1)
			{
				*this = value;
			}
			break;
		}
	case PARAM_VECTOR3:
		{
			Vector3 value;
			if(sscanf(sValue, "%f, %f, %f", &value.x, &value.y, &value.z)>2)
			{
				*this = value;
			}
			break;
		}
	case PARAM_VECTOR4:
		{
			Vector4 value;
			if(sscanf(sValue, "%f, %f, %f, %f", &value.x, &value.y, &value.z, &value.w)>3)
			{
				*this = value;
			}
			break;
		}
	case PARAM_MATRIX:
		{
			// TODO: need to convert from row to column matrix: LiXizhi. 2009.4.19
			Matrix4 mat; 
			if(sscanf(sValue,  "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", &mat._11, &mat._12, &mat._13, &mat._21, &mat._22, &mat._23,&mat._31, &mat._32, &mat._33,&mat._41, &mat._42, &mat._43) >=12)
			{
				mat._14 = 0;
				mat._24 = 0;
				mat._34 = 0;
				mat._44 = 1;
			}
			else
			{
				mat = Matrix4::IDENTITY;
			}
			*this = *((Matrix4*)(&mat));
			break;
		}
	case PARAM_STRING:
		{
			*this = sValue;
			break;		
		}
	case PARAM_TEXTURE_ENTITY:
		{
			TextureEntity* pEntity = CGlobals::GetAssetManager()->LoadTexture("", sValue, TextureEntity::StaticTexture);
			*this = pEntity;
			break;
		}

	default:
		return false;
	}
	return true;
}

std::string ParaEngine::CParameter::GetValueByString()
{
	string sValue;

#define TMP_BUFFER_SIZE		500
	char tmp[TMP_BUFFER_SIZE];
	memset(tmp, 0, sizeof(tmp));

	switch(m_type)
	{
	case PARAM_INT:
		{
			int value = (int)(*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%d", value);
			sValue = tmp;
			break;
		}
	case PARAM_BOOLEAN:
		{
			bool value = (bool)(*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%d", value?1:0);
			sValue = tmp;
			break;
		}
	case PARAM_FLOAT:
		{
			float value = (float)(*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%f", value);
			sValue = tmp;
			break;
		}
	case PARAM_VECTOR2:
		{
			Vector2 value = (*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%f,%f", value.x, value.y);
			sValue = tmp;
			break;
		}
	case PARAM_VECTOR3:
		{
			Vector3 value = (*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%f,%f,%f", value.x, value.y,value.z);
			sValue = tmp;
			break;
		}
	case PARAM_VECTOR4:
		{
			Vector4 value = (*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%f,%f,%f,%f", value.x, value.y,value.z,value.w);
			sValue = tmp;
			break;
		}
	case PARAM_MATRIX:
		{
			Matrix4 mat = (Matrix4)(*this);
			snprintf(tmp, TMP_BUFFER_SIZE, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", mat._11, mat._12, mat._13, mat._21, mat._22, mat._23,mat._31, mat._32, mat._33,mat._41, mat._42, mat._43);
			sValue = tmp;
			break;
		}
	case PARAM_STRING:
		{
			sValue = m_sStringValue;
			break;
		}
	case PARAM_TEXTURE_ENTITY:
		{
			TextureEntity* pEntity = (TextureEntity*)(*this);
			if(pEntity)
			{
				sValue = pEntity->GetKey();
			}
			break;
		}

	default:
		break;
	}
	return sValue;
}

const string & ParaEngine::CParameter::GetValueAsConstString()
{
	if (m_type == PARAM_STRING)
		return m_sStringValue;
	m_sStringValue = GetValueByString();
	return m_sStringValue;
}

void CParameterBlock::SetParamByStringValue(const char* sParamName, const char* sValue_)
{
#ifndef USE_NULL_RENDERER
	const std::string sValue = sValue_;

	if (sValue.find("mat4") == 0)
	{
		Matrix4 mat;

		const Matrix4* pWorld = &(CGlobals::GetEffectManager()->GetWorldTransform());
		const Matrix4* pView = &(CGlobals::GetEffectManager()->GetViewTransform());
		const Matrix4* pProj = &(CGlobals::GetEffectManager()->GetProjTransform());
		if (sValue == "mat4ProjectionInverse")
		{
			mat = pProj->inverse();
		}
		else if (sValue == "mat4Projection")
		{
			mat = *pProj;
			auto* pDev = CGlobals::GetRenderDevice();
			if (pDev && !pDev->GetCaps().topLeftScreenOrigin && sParamName && std::strcmp(sParamName, "matProjection") == 0)
			{
				// Screen-space ray-marching shaders (compositeLite.fx, composite.fx, SuperMultiviewStereo.fx)
				// bind "matProjection" and map NDC Y via (1 - ScreenPos.y) assuming D3D top-left texture origin.
				// On OpenGL FBOs (bottom-left texture origin), negating clip-space Y maps (1 - ScreenPos.y) to ScreenPos.y.
				mat._12 = -mat._12;
				mat._22 = -mat._22;
				mat._32 = -mat._32;
				mat._42 = -mat._42;
			}
		}
		else if (sValue == "mat4ModelView")
		{
			ParaMatrixMultiply(&mat, pWorld, pView);
		}
		else if (sValue == "mat4World")
		{
			mat = *pWorld;
		}
		else if (sValue == "mat4WorldInverse")
		{
			mat = pWorld->inverse();
		}
		else if (sValue == "mat4View")
		{
			mat = *pView;
		}
		else if (sValue == "mat4ViewInverse")
		{
			mat = pView->inverse();
		}
		else if (sValue == "mat4ModelViewInverse")
		{
			Matrix4 mat_;
			ParaMatrixMultiply(&mat_, pWorld, pView);
			mat = mat_.inverse();
		}
		// FIXME: maybe the next 2 matrix calculation here got something wrong!
		else if (sValue == "mat4WorldViewProjection")
		{
			Matrix4 ViewProj;
			ParaMatrixMultiply(&ViewProj, pView, pProj);
			Matrix4 mWorldViewProj;
			ParaMatrixMultiply(&mWorldViewProj, pWorld, &ViewProj);
			ParaMatrixMultiply(&mat, pWorld, pView);
		}
		else if (sValue == "mat4WorldViewProjectionInverse")
		{
			Matrix4 ViewProj;
			ParaMatrixMultiply(&ViewProj, pView, pProj);
			Matrix4 mWorldViewProj;
			ParaMatrixMultiply(&mWorldViewProj, pWorld, &ViewProj);
			Matrix4 mat_;
			ParaMatrixMultiply(&mat_, pWorld, pView);
			mat = mat_.inverse();
		}
		else if (sValue == "mat4ShadowMapTex")
		{
			ParaMatrixMultiply(&mat, pWorld, CGlobals::GetEffectManager()->GetTexViewProjMatrix());
		}
		else if (sValue == "mat4ShadowMapViewProj")
		{
			if (CGlobals::GetEffectManager()->GetShadowMap())
				ParaMatrixMultiply(&mat, pWorld, CGlobals::GetEffectManager()->GetShadowMap()->GetViewProjMatrix());
			else
				mat = Matrix4::IDENTITY;
		}
		else
		{
			mat = Matrix4::IDENTITY;
		}
		// CEffectFileRHI compiles all RHI shader targets (DXBC/DXIL with -Zpr, GLSL/SPIR-V/MSL/WGSL)
		// expecting ParaEngine's native row-major Matrix4 layout (matching CEffectFileRHI::setMatrix / SetMatrix).
		SetParameter(sParamName, mat);
	}
	else if (sValue.find("vec3") != string::npos)
	{
		Vector3 v(0, 0, 0);
		IScene* pScene = CGlobals::GetEffectManager()->GetScene();
		CBaseCamera* pCamera = pScene->GetCurrentCamera();
		if (sValue == "vec3cameraPosition")
		{
			v = pCamera->GetRenderEyePosition() - pScene->GetRenderOrigin();
		}
		else if (sValue == "vec3SunDirection")
		{
			v = -CGlobals::GetScene()->GetSunLight().GetSunDirection();
		}
		else if (sValue == "vec3SunColor")
		{
			LinearColor vColor = CGlobals::GetScene()->GetSunLight().GetSunColor();
			v.x = vColor.r;
			v.y = vColor.g;
			v.z = vColor.b;
		}
		else if (sValue == "vec3SunAmbient")
		{
			LinearColor vColor = CGlobals::GetScene()->GetSunLight().GetSunAmbient();
			v.x = vColor.r;
			v.y = vColor.g;
			v.z = vColor.b;
		}
		else if (sValue == "vec3BlockLightColor")
		{
			LinearColor vColor = BlockWorldClient::GetInstance()->GetBlockLightColor();
			v.x = vColor.r;
			v.y = vColor.g;
			v.z = vColor.b;
		}
		else if (sValue == "vec3FogColor")
		{
			LinearColor vColor = CGlobals::GetScene()->GetFogColor();
			v.x = vColor.r;
			v.y = vColor.g;
			v.z = vColor.b;
		}
		SetParameter(sParamName, v);
	}
	else if (sValue.find("vec2") != string::npos)
	{
		Vector2 v(0, 0);
		IScene* pScene = CGlobals::GetEffectManager()->GetScene();
		CBaseCamera* pCamera = pScene->GetCurrentCamera();

		if (sValue == "vec2ViewportScale")
		{
			CGlobals::GetViewportManager()->GetActiveViewPort()->GetViewportTransform(&v, NULL);
		}
		else if (sValue == "vec2ViewportOffset")
		{
			CGlobals::GetViewportManager()->GetActiveViewPort()->GetViewportTransform(NULL, &v);
		}
		else if (sValue == "vec2ScreenSize")
		{
			v.x = (float)CGlobals::GetViewportManager()->GetWidth();
			v.y = (float)CGlobals::GetViewportManager()->GetHeight();
		}
		else if (sValue == "vec2ShadowMapSize")
		{
			if (CGlobals::GetEffectManager()->GetShadowMap())
			{
				v.x = (float)(CGlobals::GetEffectManager()->GetShadowMap()->GetShadowMapTexelSize());
				v.y = (v.x != 0.f) ? (float)(1.f / v.x) : 0.f;
			}
		}
		SetParameter(sParamName, v);
	}
	else if (sValue.find("float") != string::npos)
	{
		float v = 0.f;
		IScene* pScene = CGlobals::GetEffectManager()->GetScene();
		CBaseCamera* pCamera = pScene->GetCurrentCamera();
		if (sValue == "floatFOV")
		{
			v = pCamera->GetFieldOfView();
		}
		else if (sValue == "floatTanHalfFOV")
		{
			v = tanf(pCamera->GetFieldOfView() / 2);
		}
		else if (sValue == "floatViewAspect")
		{
			v = pCamera->GetAspectRatio();
		}
		else if (sValue == "floatCameraFarPlane")
		{
			v = pCamera->GetFarPlane();
		}
		else if (sValue == "floatCameraNearPlane")
		{
			v = pCamera->GetNearPlane();
		}
		else if (sValue == "floatShadowFactor")
		{
			v = CGlobals::GetScene()->GetSunLight().GetShadowFactor();
		}
		else if (sValue == "floatTimeOfDaySTD")
		{
			v = CGlobals::GetScene()->GetSunLight().GetTimeOfDaySTD();
		}
		else if (sValue == "floatShadowRadius")
		{
			v = CGlobals::GetScene()->GetShadowRadius();
		}

		SetParameter(sParamName, v);
	}
#endif
}

CApplyObjectLevelParamBlock::CApplyObjectLevelParamBlock(CParameterBlock* pBlock) :m_pBlock(pBlock)
{
	if (m_pBlock)
	{
		CParameter* pParam = NULL;
		pParam = m_pBlock->GetParameter("ztest");
		if (pParam)
		{
			bool bZTest = (bool)(*pParam);
			m_bLastZEnabled = CGlobals::GetEffectManager()->IsZTestEnabled();
			CGlobals::GetEffectManager()->EnableZTest(bZTest);
		}
	}
}

CApplyObjectLevelParamBlock::~CApplyObjectLevelParamBlock()
{
	if (m_pBlock)
	{
		CParameter* pParam = NULL;
		pParam = m_pBlock->GetParameter("ztest");
		if (pParam)
		{
			CGlobals::GetEffectManager()->EnableZTest(m_bLastZEnabled);
		}
	}
}

ParaEngine::CParameterBlock* CApplyObjectLevelParamBlock::GetParamsBlock()
{
	return m_pBlock;
}

