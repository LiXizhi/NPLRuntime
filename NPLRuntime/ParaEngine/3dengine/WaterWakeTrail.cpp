//-----------------------------------------------------------------------------
// Class:	CWaterWakeTrailManager
// Authors:	ParaEngine / F1H2O Virtual Racing
// Desc:	Persistent curved Kelvin V-wake foam trails rendered on water surfaces.
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "WaterWakeTrail.h"
#include "SceneObject.h"
#include "OceanManager.h"
#include "EffectManager.h"
#include "ParaWorldAsset.h"
#include "DynamicVertexBufferEntity.h"
#include "json/json.h"
#include <algorithm>
#include <cmath>
#include <vector>

using namespace ParaEngine;

static constexpr size_t MAX_WAKE_NODES_PER_EMITTER = 140;

CWaterWakeTrailManager::CWaterWakeTrailManager()
	: m_fElapsedTime(0.0f)
{
}

CWaterWakeTrailManager::~CWaterWakeTrailManager()
{
	ClearAll();
}

void CWaterWakeTrailManager::ClearEmitter(const char* sId)
{
	if (!sId || sId[0] == '\0')
	{
		ClearAll();
		return;
	}
	m_emitters.erase(sId);
}

void CWaterWakeTrailManager::ClearAll()
{
	m_emitters.clear();
}

bool CWaterWakeTrailManager::UpdateFromJson(const char* sJson)
{
	if (!sJson || sJson[0] == '\0')
		return false;

	Json::Value root;
	Json::Reader reader;
	if (!reader.parse(sJson, root) || !root.isObject())
		return false;

	std::string id = root.get("id", "default").asString();
	if (id.empty())
		id = "default";

	if (root.get("clear", false).asBool())
	{
		m_emitters.erase(id);
		return true;
	}

	auto& em = m_emitters[id];
	em.id = id;
	if (root.isMember("width")) em.baseWidth = std::max(0.2f, (float)root["width"].asDouble());
	if (root.isMember("spread")) em.spreadRate = std::max(0.0f, (float)root["spread"].asDouble());
	if (root.isMember("lifetime")) em.lifetime = std::max(0.4f, (float)root["lifetime"].asDouble());
	if (root.isMember("sampleStep")) em.sampleStep = std::max(0.15f, (float)root["sampleStep"].asDouble());
	if (root.isMember("heightOffset")) em.heightOffset = (float)root["heightOffset"].asDouble();
	if (root.isMember("maxSpeed")) em.maxSpeed = std::max(1.0f, (float)root["maxSpeed"].asDouble());
	if (root.isMember("r") || root.isMember("g") || root.isMember("b") || root.isMember("a"))
	{
		em.color.r = (float)root.get("r", (double)em.color.r).asDouble();
		em.color.g = (float)root.get("g", (double)em.color.g).asDouble();
		em.color.b = (float)root.get("b", (double)em.color.b).asDouble();
		em.color.a = (float)root.get("a", (double)em.color.a).asDouble();
	}

	float x = (float)root.get("x", 0.0).asDouble();
	float y = (float)root.get("y", (double)CGlobals::GetOceanManager()->GetWaterLevel()).asDouble();
	float z = (float)root.get("z", 0.0).asDouble();
	float dirX = (float)root.get("dirX", 1.0).asDouble();
	float dirZ = (float)root.get("dirZ", 0.0).asDouble();
	float speed = (float)root.get("speed", 0.0).asDouble();
	float yawRate = (float)root.get("yawRate", 0.0).asDouble();

	Vector3 forward(dirX, 0.0f, dirZ);
	float fwdLen = forward.length();
	if (fwdLen < 1e-4f)
		forward = Vector3(1.0f, 0.0f, 0.0f);
	else
		forward /= fwdLen;

	// Horizontal right vector (Y-up cross forward)
	Vector3 right(-forward.z, 0.0f, forward.x);
	Vector3 pos(x, y, z);

	float speedNorm = std::min(1.0f, std::max(0.0f, std::fabs(speed) / em.maxSpeed));
	float turnFactor = std::min(1.0f, std::max(-1.0f, yawRate));

	em.lastUpdateTime = m_fElapsedTime;

	// Ignore emitting new nodes when nearly stationary so trails fade away cleanly at docks
	if (speedNorm < 0.04f)
		return true;

	bool shouldPush = false;
	float distMoved = 0.0f;
	if (!em.hasLastPos || em.nodes.empty())
	{
		shouldPush = true;
	}
	else
	{
		Vector3 delta = pos - em.lastSamplePos;
		delta.y = 0.0f;
		distMoved = delta.length();
		float dotDir = forward.x * em.lastSampleDir.x + forward.z * em.lastSampleDir.z;
		if (distMoved > 25.0f)
		{
			// Teleport/reset detected: start a fresh trail
			em.nodes.clear();
			em.totalArcLen = 0.0f;
			distMoved = 0.0f;
			shouldPush = true;
		}
		else if (distMoved >= em.sampleStep || (distMoved >= 0.25f && dotDir < 0.996f))
		{
			shouldPush = true;
		}
	}

	if (shouldPush)
	{
		em.totalArcLen += distMoved;
		WaterWakeNode node;
		node.pos = pos;
		node.right = right;
		node.arcLen = em.totalArcLen;
		node.spawnTime = m_fElapsedTime;
		node.speedNorm = speedNorm;
		node.turnFactor = turnFactor;
		em.nodes.push_back(node);
		while (em.nodes.size() > MAX_WAKE_NODES_PER_EMITTER)
			em.nodes.pop_front();

		em.hasLastPos = true;
		em.lastSamplePos = pos;
		em.lastSampleDir = forward;
	}
	else if (!em.nodes.empty())
	{
		// Smoothly stretch newest tip to current boat stern so trail never lags behind the hull
		WaterWakeNode& tip = em.nodes.back();
		Vector3 delta = pos - tip.pos;
		delta.y = 0.0f;
		tip.pos = pos;
		tip.right = right;
		tip.spawnTime = m_fElapsedTime;
		tip.speedNorm = speedNorm;
		tip.turnFactor = turnFactor;
		tip.arcLen = em.totalArcLen + delta.length();
	}

	return true;
}

void CWaterWakeTrailManager::PruneExpired()
{
	for (auto it = m_emitters.begin(); it != m_emitters.end();)
	{
		auto& em = it->second;
		while (!em.nodes.empty() && (m_fElapsedTime - em.nodes.front().spawnTime) > em.lifetime)
		{
			em.nodes.pop_front();
		}
		if (em.nodes.empty() && (m_fElapsedTime - em.lastUpdateTime) > (em.lifetime + 2.0f))
			it = m_emitters.erase(it);
		else
			++it;
	}
}

void CWaterWakeTrailManager::Render(float fTimeDelta)
{
	if (fTimeDelta > 0.0f && fTimeDelta < 0.5f)
		m_fElapsedTime += fTimeDelta;

	PruneExpired();
	if (m_emitters.empty())
		return;

	auto pd3dDevice = CGlobals::GetRenderDevice();
	if (!pd3dDevice)
		return;

	std::vector<SPRITEVERTEX> vertices;
	Vector3 vRenderOrigin = CGlobals::GetScene()->GetRenderOrigin();

	for (const auto& kv : m_emitters)
	{
		const auto& em = kv.second;
		if (em.nodes.size() < 2)
			continue;

		const size_t nNodes = em.nodes.size();
		vertices.reserve(vertices.size() + (nNodes - 1) * 6);

		auto makePair = [&](size_t idx, SPRITEVERTEX& outL, SPRITEVERTEX& outR)
		{
			const auto& n = em.nodes[idx];
			float age = std::max(0.0f, m_fElapsedTime - n.spawnTime);
			float ageNorm = std::min(1.0f, age / em.lifetime);

			// Kelvin V-wake expansion over age
			float halfW = em.baseWidth * 0.5f + std::pow(ageNorm, 0.78f) * em.spreadRate * em.lifetime * 0.45f;
			// Slight outer wing widening during sharp turns
			float leftW = halfW * (1.0f + std::max(0.0f, n.turnFactor) * 0.25f);
			float rightW = halfW * (1.0f + std::max(0.0f, -n.turnFactor) * 0.25f);

			float headFade = (idx + 1 == nNodes) ? 0.85f : std::min(1.0f, (float)(nNodes - 1 - idx) * 0.45f + 0.55f);
			float lifeFade = (1.0f - ageNorm) * n.speedNorm * em.color.a * headFade;
			lifeFade = std::min(1.0f, std::max(0.0f, lifeFade));
			DWORD col = LinearColor(em.color.r, em.color.g, em.color.b, lifeFade);

			Vector3 center = n.pos - vRenderOrigin;
			center.y += em.heightOffset;

			outL.p = center - n.right * leftW;
			outL.tu = 0.0f;
			outL.tv = n.arcLen;
			outL.color = col;

			outR.p = center + n.right * rightW;
			outR.tu = 1.0f;
			outR.tv = n.arcLen;
			outR.color = col;
		};

		SPRITEVERTEX prevL, prevR;
		makePair(0, prevL, prevR);
		for (size_t i = 1; i < nNodes; ++i)
		{
			SPRITEVERTEX curL, curR;
			makePair(i, curL, curR);

			vertices.push_back(prevL);
			vertices.push_back(curR);
			vertices.push_back(prevR);

			vertices.push_back(prevL);
			vertices.push_back(curL);
			vertices.push_back(curR);

			prevL = curL;
			prevR = curR;
		}
	}

	if (vertices.empty())
		return;

	CGlobals::GetWorldMatrixStack().push(Matrix4::IDENTITY);
	CGlobals::GetEffectManager()->BeginEffect(TECH_WATER_WAKE);
	CEffectFile* pEffectFile = CGlobals::GetEffectManager()->GetCurrentEffectFile();
	if (!pEffectFile)
	{
		CGlobals::GetWorldMatrixStack().pop();
		return;
	}

	Vector4 wakeParams(m_fElapsedTime, 1.0f, 0.85f, 1.0f);
	pEffectFile->setParameter(CEffectFile::k_ConstVector0, &wakeParams);

	const int totalVerts = (int)vertices.size();
	const int maxBatchVerts = 6000; // multiple of 3 (2000 triangles per batch)
	if (pEffectFile->begin(true, 0))
	{
		int totalPasses = pEffectFile->totalPasses();
		for (int pass = 0; pass < totalPasses; ++pass)
		{
			if (pEffectFile->BeginPass(pass))
			{
				pEffectFile->CommitChanges();
				int finished = 0;
				while (finished < totalVerts)
				{
					int batchVerts = std::min(maxBatchVerts, totalVerts - finished);
					int tris = batchVerts / 3;
					if (tris <= 0)
						break;
					pd3dDevice->DrawPrimitiveUP(EPrimitiveType::TRIANGLELIST, (uint32)tris, &vertices[finished], sizeof(SPRITEVERTEX));
					finished += tris * 3;
				}
				pEffectFile->EndPass();
			}
		}
		pEffectFile->end();
	}
	CGlobals::GetEffectManager()->EndEffect();
	CGlobals::GetWorldMatrixStack().pop();
}
