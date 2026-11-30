//-----------------------------------------------------------------------------
// Class:	Jolt Physics Debug Drawing adapter
// Company: ParaEngine
// Date:	2026.11.30
//-----------------------------------------------------------------------------
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Jolt/Jolt.h>
#ifdef JPH_DEBUG_RENDERER
#include <Jolt/Renderer/DebugRendererSimple.h>
#endif

namespace ParaEngine
{
	class IParaDebugDraw;

	namespace JoltPhysics
	{
#ifdef JPH_DEBUG_RENDERER
		/** Singleton-friendly Jolt DebugRendererSimple forwarding lines and 3D text to ParaEngine's IParaDebugDraw. */
		class CJoltDebugRenderer final : public JPH::DebugRendererSimple
		{
		public:
			JPH_OVERRIDE_NEW_DELETE

			CJoltDebugRenderer() = default;
			~CJoltDebugRenderer() override = default;

			void SetTarget(IParaDebugDraw* pTarget) { m_pTarget = pTarget; }
			IParaDebugDraw* GetTarget() const { return m_pTarget; }

			void DrawLine(JPH::RVec3Arg inFrom, JPH::RVec3Arg inTo, JPH::ColorArg inColor) override;
			void DrawText3D(JPH::RVec3Arg inPosition, const std::string_view& inString, JPH::ColorArg inColor, float inHeight) override;

		private:
			IParaDebugDraw* m_pTarget = nullptr;
		};
#endif
	}
}
