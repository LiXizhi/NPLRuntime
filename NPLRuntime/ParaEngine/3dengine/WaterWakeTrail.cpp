//-----------------------------------------------------------------------------
// Class:	CWaterWakeTrailManager
// Authors:	ParaEngine / F1H2O Virtual Racing
// Desc:	Persistent curved Kelvin V-wake foam trails rendered on water surfaces.
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "WaterWakeTrail.h"
#include "SceneObject.h"
#include "BaseCamera.h"
#include "ShapeAABB.h"
#include "OceanManager.h"
#include "EffectManager.h"
#include "ParaWorldAsset.h"
#include "DynamicVertexBufferEntity.h"
#include "json/json.h"
#include <algorithm>
#include <cmath>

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
	return reader.parse(sJson, root) && ApplyWake(root);
}

bool CWaterWakeTrailManager::UpdateBatchFromJson(const char* sJson)
{
	if (!sJson || !*sJson)
		return false;

	Json::Value root;
	Json::Reader reader;
	if (!reader.parse(sJson, root))
		return false;

	// F1H2O sends a bare array. Also accept a named list or one sample.
	if (root.type() == Json::objectValue && !root.isMember("items"))
		return ApplyWake(root);
	const auto& items = root.type() == Json::objectValue ? root["items"] : root;
	if (items.type() != Json::arrayValue)
		return false;

	bool applied = false;
	for (unsigned int i = 0; i < items.size(); ++i)
	{
		// Never short-circuit after the first boat. An id can appear more
		// than once, including a reset followed by a fresh sample.
		if (ApplyWake(items[i]))
			applied = true;
	}
	return applied;
}

bool CWaterWakeTrailManager::ApplyWake(const Json::Value& root)
{
	// The bundled JsonCpp also reports null as an object. Never let
	// a missing sample create an emitter under the default id.
	if (root.type() != Json::objectValue || (root.isMember("id") && !root["id"].isString()))
		return false;

	std::string id = root.get("id", "default").asString();
	if (id.empty())
		id = "default";

	if (root.get("clear", false).asBool())
	{
		m_emitters.erase(id);
		return true;
	}

	// Reject invalid fields before modifying an existing emitter. JsonCpp
	// asserts on asDouble() for strings, arrays, and objects.
	for (const char* key : { "x", "y", "z", "dirX", "dirZ", "speed", "yawRate",
		"width", "spread", "lifetime", "sampleStep", "heightOffset", "maxSpeed", "r", "g", "b", "a" })
	{
		if (!root[key].isConvertibleTo(Json::realValue))
			return false;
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

	// The positive edge of the strip (right in UV space) points to port.
	// Positive yaw turns to starboard, so that edge is on the outside.
	Vector3 right(-forward.z, 0.0f, forward.x);
	Vector3 pos(x, y, z);

	float speedNorm = std::min(1.0f, std::max(0.0f, std::fabs(speed) / em.maxSpeed));
	float turnFactor = std::min(1.0f, std::max(-1.0f, yawRate));

	em.lastUpdateTime = m_fElapsedTime;

	// Ignore emitting new nodes when nearly stationary so trails fade away cleanly at docks
	if (speedNorm < 0.04f)
		return true;

	// Keep the sampled track fixed and move only its unsampled tip. Accumulate
	// each actual step once, including frames shorter than the sample spacing.
	WaterWakeNode node;
	node.startsStrip = em.nodes.empty();
	node.arcLen = 0.0f;
	if (!em.nodes.empty())
	{
		const auto& tip = em.nodes.back();
		Vector3 delta = pos - tip.pos;
		delta.y = 0.0f;
		const float step = delta.length();
		// Keep a separate end cap for each run, including restarts near the
		// same position and reversing through zero speed.
		node.startsStrip = step > 25.0f || m_fElapsedTime - tip.spawnTime > 0.35f
			|| right.x * tip.right.x + right.z * tip.right.z < 0.0f;
		if (!node.startsStrip && step < 1e-4f)
			return true;
		if (!node.startsStrip)
		{
			node.arcLen = tip.arcLen + step;
			if (em.nodes.size() >= 2 && !tip.startsStrip)
			{
				const auto& anchor = em.nodes[em.nodes.size() - 2];
				const float spacing = tip.arcLen - anchor.arcLen;
				const float alignment = tip.right.x * anchor.right.x + tip.right.z * anchor.right.z;
				if (spacing < em.sampleStep && (spacing < 0.25f || alignment >= 0.996f))
					em.nodes.pop_back();
			}
		}
	}

	// Freeze the dimensions and tint at emission so boost/drift changes only
	// affect newly displaced water. Speed controls opacity independently of age.
	const float strength = std::sqrt(speedNorm);
	const float opacity = strength * std::min(1.0f, (speedNorm - 0.04f) * 20.0f);
	node.pos = pos;
	node.right = right;
	node.spawnTime = m_fElapsedTime;
	node.halfWidth = em.baseWidth * 0.5f;
	node.spreadRate = em.spreadRate * strength;
	node.turnFactor = turnFactor;
	node.color = LinearColor(em.color.r, em.color.g, em.color.b, std::min(1.0f, std::max(0.0f, em.color.a * opacity)));
	em.nodes.push_back(node);
	while (em.nodes.size() > MAX_WAKE_NODES_PER_EMITTER)
		em.nodes.pop_front();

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

	auto& vertices = m_vertexScratch;
	vertices.clear();
	auto* scene = CGlobals::GetScene();
	const Vector3 vRenderOrigin = scene->GetRenderOrigin();
	auto* camera = scene->GetCurrentCamera();
	const auto* frustum = camera ? camera->GetFrustum() : nullptr;

	for (const auto& kv : m_emitters)
	{
		const auto& em = kv.second;
		if (em.nodes.size() < 2)
			continue;

		if (frustum)
		{
			// A turn can cross the view with both ends out of frame. Include
			// every run and the maximum possible spread at its current age.
			Vector3 lo = em.nodes.front().pos, hi = lo;
			float margin = 0.0f;
			for (const auto& n : em.nodes)
			{
				lo.makeFloor(n.pos);
				hi.makeCeil(n.pos);
				const float age = std::max(0.0f, m_fElapsedTime - n.spawnTime);
				margin = std::max(margin, n.halfWidth + 1.25f * n.spreadRate * (0.36f * age + 0.36f));
			}
			const Vector3 origin = vRenderOrigin - Vector3(0, em.heightOffset, 0);
			const Vector3 padding(margin, 0.01f, margin);
			CShapeAABB bounds;
			bounds.SetMinMax(lo - origin - padding, hi - origin + padding);
			if (!frustum->TestBox(&bounds))
				continue;
		}

		const size_t nNodes = em.nodes.size();
		size_t stripTip = 0;

		auto makePair = [&](size_t idx, SPRITEVERTEX& outL, SPRITEVERTEX& outR)
		{
			const auto& n = em.nodes[idx];
			float age = std::max(0.0f, m_fElapsedTime - n.spawnTime);
			float ageNorm = std::min(1.0f, age / em.lifetime);

			// The spray thrown out by the sponsons loses its lateral speed
			// quickly. Only the slower surface wave keeps growing afterwards.
			const float jet = std::min(1.0f, age / 0.40f);
			const float spread = n.spreadRate * (0.36f * age + 0.36f * jet * (2.0f - jet));
			const float leftW = n.halfWidth + spread * (1.0f + std::max(0.0f, -n.turnFactor) * 0.25f);
			const float rightW = n.halfWidth + spread * (1.0f + std::max(0.0f, n.turnFactor) * 0.25f);

			Vector3 center = n.pos - vRenderOrigin;
			center.y += em.heightOffset;

			// Find each continuous strip's own tip once. A previous run keeps
			// its soft end when the boat takes off and lands farther away.
			if (idx == 0 || n.startsStrip)
			{
				stripTip = idx;
				while (stripTip + 1 < nNodes && !em.nodes[stripTip + 1].startsStrip)
					++stripTip;
			}
			// Keep the sprite vertex format. Sign encodes the side, integer
			// steps encode the first 4 m aft in 1/64 m, fraction encodes age.
			// water_wake.fx decodes these before raster interpolation.
			const float aft = std::min(4.0f, em.nodes[stripTip].arcLen - n.arcLen);
			const float packedU = 1.0f + std::floor(aft * 64.0f + 0.5f) + ageNorm * 0.5f;
			outL.p = center - n.right * leftW;
			outL.tu = -packedU;
			outL.tv = n.arcLen;
			outL.color = n.color;

			outR.p = center + n.right * rightW;
			outR.tu = packedU;
			outR.tv = n.arcLen;
			outR.color = n.color;
		};

		SPRITEVERTEX prevL, prevR;
		makePair(0, prevL, prevR);
		for (size_t i = 1; i < nNodes; ++i)
		{
			SPRITEVERTEX curL, curR;
			makePair(i, curL, curR);

			if (!em.nodes[i].startsStrip)
			{
				vertices.push_back(prevL);
				vertices.push_back(curR);
				vertices.push_back(prevR);

				vertices.push_back(prevL);
				vertices.push_back(curL);
				vertices.push_back(curR);
			}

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
