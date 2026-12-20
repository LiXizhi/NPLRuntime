#pragma once
#include <string>
#include <unordered_map>
#include <vector>

namespace ParaEngine
{
	class CEffectFile;
	struct SPRITEVERTEX;

	struct WaterSplineOverlay
	{
		std::string id;
		// Static in world space. Only the render origin changes each frame.
		std::vector<SPRITEVERTEX> worldVertices;
		Vector3 boundsMin, boundsMax;
		void BuildGeometry(const std::vector<Vector2>& points);
		float waterY = 12.0f;
		float heightOffset = 0.035f;
		float width = 0.65f;
		bool closed = true;
		int mode = 1; // 0 = dash, 1 = dash + directional chevrons
		float dashLen = 2.4f;
		float gapLen = 1.6f;
		float scrollSpeed = 2.5f;
		float emissiveGain = 1.35f;
		LinearColor color = LinearColor(1.0f, 1.0f, 1.0f, 0.92f);
	};

	struct WaterRingOverlay
	{
		std::string id;
		Vector3 center = Vector3::ZERO;
		float heightOffset = 0.038f;
		float radius = 10.0f;
		float thicknessNorm = 0.14f;
		float pulseSpeed = 1.5f;
		float emissiveGain = 1.45f;
		LinearColor color = LinearColor(0.0f, 0.92f, 0.72f, 0.88f);
	};

	/** Renders water-surface AR course guide lines, directional chevrons, and glowing task zone rings. */
	class CWaterOverlayRenderer
	{
	public:
		CWaterOverlayRenderer();
		~CWaterOverlayRenderer();

		bool SetSplineFromJson(const char* sJson);
		bool SetRingFromJson(const char* sJson);
		void ClearOverlay(const char* sId);
		void ClearAll();
		bool HasActiveOverlays() const { return !m_splines.empty() || !m_rings.empty(); }

		void Render(float fTimeDelta);

	private:
		void DrawBatch(CEffectFile* pEffectFile, const std::vector<SPRITEVERTEX>& vertices,
			const Vector4& params0, const Vector4& params1);

	private:
		std::unordered_map<std::string, WaterSplineOverlay> m_splines;
		std::unordered_map<std::string, WaterRingOverlay> m_rings;
		std::vector<SPRITEVERTEX> m_vertexScratch;
		float m_fElapsedTime;
	};
}
