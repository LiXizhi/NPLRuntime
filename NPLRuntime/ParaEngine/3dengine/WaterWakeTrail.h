#pragma once
#include <deque>
#include <string>
#include <unordered_map>

namespace ParaEngine
{
	struct WaterWakeNode
	{
		Vector3 pos;
		Vector3 right;
		float arcLen;
		float spawnTime;
		float speedNorm;
		float turnFactor;
	};

	struct WaterWakeEmitter
	{
		std::string id;
		std::deque<WaterWakeNode> nodes;
		float baseWidth = 1.8f;
		float spreadRate = 1.35f;
		float lifetime = 6.5f;
		float sampleStep = 0.55f;
		float heightOffset = 0.045f;
		float maxSpeed = 18.0f;
		LinearColor color = LinearColor(1.0f, 1.0f, 1.0f, 0.94f);
		float totalArcLen = 0.0f;
		bool hasLastPos = false;
		Vector3 lastSamplePos = Vector3::ZERO;
		Vector3 lastSampleDir = Vector3(1.0f, 0.0f, 0.0f);
		float lastUpdateTime = 0.0f;
	};

	/** Manages persistent curved foam wake trails rendered on the water surface during COceanManager::RenderSurfaceEffects. */
	class CWaterWakeTrailManager
	{
	public:
		CWaterWakeTrailManager();
		~CWaterWakeTrailManager();

		bool UpdateFromJson(const char* sJson);
		void ClearEmitter(const char* sId);
		void ClearAll();
		bool HasActiveWakes() const { return !m_emitters.empty(); }

		void Render(float fTimeDelta);

	private:
		void PruneExpired();

	private:
		std::unordered_map<std::string, WaterWakeEmitter> m_emitters;
		float m_fElapsedTime;
	};
}
