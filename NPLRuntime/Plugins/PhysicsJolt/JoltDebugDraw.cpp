//-----------------------------------------------------------------------------
// Class:	Jolt Physics Debug Drawing adapter
// Company: ParaEngine
// Date:	2026.11.30
//-----------------------------------------------------------------------------
#include "JoltDebugDraw.h"
#include "IParaDebugDraw.h"

#include <string>

namespace ParaEngine
{
	namespace JoltPhysics
	{
#ifdef JPH_DEBUG_RENDERER
		void CJoltDebugRenderer::DrawLine(JPH::RVec3Arg inFrom, JPH::RVec3Arg inTo, JPH::ColorArg inColor)
		{
			if (!m_pTarget)
				return;
			const JPH::Vec4 c = inColor.ToVec4();
			PARAVECTOR3 from((float)inFrom.GetX(), (float)inFrom.GetY(), (float)inFrom.GetZ());
			PARAVECTOR3 to((float)inTo.GetX(), (float)inTo.GetY(), (float)inTo.GetZ());
			PARAVECTOR3 col(c.GetX(), c.GetY(), c.GetZ());
			m_pTarget->DrawLine(from, to, col);
		}

		void CJoltDebugRenderer::DrawText3D(JPH::RVec3Arg inPosition, const std::string_view& inString, JPH::ColorArg /*inColor*/, float /*inHeight*/)
		{
			if (!m_pTarget || inString.empty())
				return;
			PARAVECTOR3 pos((float)inPosition.GetX(), (float)inPosition.GetY(), (float)inPosition.GetZ());
			std::string text(inString.data(), inString.size());
			m_pTarget->Draw3dText(pos, text.c_str());
		}
#endif
	}
}
