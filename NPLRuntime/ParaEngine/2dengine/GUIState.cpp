//----------------------------------------------------------------------
// Class:	CGUIState
// Authors:	LiXizhi
// Date:	2005.8.3
//----------------------------------------------------------------------
#include "ParaEngine.h"
#include "EffectManager.h"
#include "PaintEngine/Painter.h"
#include "GUIBase.h"
#include "GUIState.h"

using namespace ParaEngine;


ParaEngine::GUIState::GUIState()
	: painter(NULL), bIsBatchRender(false), nBkbufWidth(0), nBkbufHeight(0), m_nDepthEnableCount(0), m_dwSavedZEnable(FALSE), m_dwSavedZWriteEnable(FALSE)
{

}

void ParaEngine::GUIState::AddToPostRenderingList(IObject* obj)
{
	listPostRenderingObjects.push_back(obj->GetWeakReference());
}

void ParaEngine::GUIState::CleanupGUIState()
{
	listPostRenderingObjects.clear();
	bIsBatchRender = false;
	painter = NULL;
	m_nDepthEnableCount = 0;
	m_dwSavedZEnable = FALSE;
	m_dwSavedZWriteEnable = FALSE;
}

void ParaEngine::GUIState::BeginDepthTest(CGUIBase* pObject)
{
	if (m_nDepthEnableCount == 0)
	{
		if (pObject)
			pObject->GetPainter(this)->Flush();
		m_dwSavedZEnable = FALSE;
		m_dwSavedZWriteEnable = FALSE;
		if (pRenderDevice)
		{
			m_dwSavedZEnable = pRenderDevice->GetRenderState(ERenderState::ZENABLE);
			m_dwSavedZWriteEnable = pRenderDevice->GetRenderState(ERenderState::ZWRITEENABLE);
		}
		CGlobals::GetEffectManager()->EnableZTest(true, true);
		pRenderDevice->SetRenderState(ERenderState::ZWRITEENABLE, FALSE);
	}
	m_nDepthEnableCount++;
}

void ParaEngine::GUIState::EndDepthTest(CGUIBase* pObject)
{
	if (m_nDepthEnableCount>0)
		m_nDepthEnableCount--;
	if (m_nDepthEnableCount == 0)
	{
		if (pObject)
			pObject->GetPainter(this)->Flush();
		CGlobals::GetEffectManager()->EnableZTest(m_dwSavedZEnable != FALSE, true);
		pRenderDevice->SetRenderState(ERenderState::ZWRITEENABLE, m_dwSavedZWriteEnable);
	}
}
