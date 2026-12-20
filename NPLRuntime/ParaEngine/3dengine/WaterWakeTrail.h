#pragma once
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace Json { class Value; }

namespace ParaEngine
{
	struct SPRITEVERTEX;

	struct WaterWakeNode
	{
		Vector3 pos;
		Vector3 right;
		float arcLen;
		float spawnTime;
		float halfWidth;
		float spreadRate;
		float turnFactor;
		DWORD color;
		bool startsStrip;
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
		float lastUpdateTime = 0.0f;
	};

	/** Manages persistent curved foam wake trails rendered on the water surface during COceanManager::RenderSurfaceEffects. */
	class CWaterWakeTrailManager
	{
	public:
		CWaterWakeTrailManager();
		~CWaterWakeTrailManager();

		bool UpdateFromJson(const char* sJson);
		// Apply an array of wake samples in order, using a single JSON parse.
		bool UpdateBatchFromJson(const char* sJson);
		void ClearEmitter(const char* sId);
		void ClearAll();
		bool HasActiveWakes() const { return !m_emitters.empty(); }

		void Render(float fTimeDelta);

	private:
		bool ApplyWake(const Json::Value& root);
		void PruneExpired();

	private:
		std::unordered_map<std::string, WaterWakeEmitter> m_emitters;
		std::vector<SPRITEVERTEX> m_vertexScratch;
		float m_fElapsedTime;
	};
}
