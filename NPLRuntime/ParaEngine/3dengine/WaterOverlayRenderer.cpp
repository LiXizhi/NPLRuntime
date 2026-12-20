//-----------------------------------------------------------------------------
// Class:	CWaterOverlayRenderer
// Authors:	ParaEngine / F1H2O Virtual Racing
// Desc:	Water-surface AR course guide splines (dashed / chevrons) and glowing zone rings.
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "WaterOverlayRenderer.h"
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

CWaterOverlayRenderer::CWaterOverlayRenderer()
	: m_fElapsedTime(0.0f)
{
}

CWaterOverlayRenderer::~CWaterOverlayRenderer()
{
	ClearAll();
}

void CWaterOverlayRenderer::ClearOverlay(const char* sId)
{
	if (!sId || sId[0] == '\0')
	{
		ClearAll();
		return;
	}
	m_splines.erase(sId);
	m_rings.erase(sId);
}

void CWaterOverlayRenderer::ClearAll()
{
	m_splines.clear();
	m_rings.clear();
}

bool CWaterOverlayRenderer::SetSplineFromJson(const char* sJson)
{
	if (!sJson || sJson[0] == '\0')
		return false;

	Json::Value root;
	Json::Reader reader;
	if (!reader.parse(sJson, root) || !root.isObject())
		return false;

	std::string id = root.get("id", "course").asString();
	if (id.empty())
		id = "course";

	if (root.get("clear", false).asBool())
	{
		m_splines.erase(id);
		return true;
	}

	const Json::Value& pts = root["points"];
	if (!pts.isArray() || pts.size() < 4)
		return false;

	WaterSplineOverlay sp;
	sp.id = id;
	sp.waterY = (float)root.get("y", (double)CGlobals::GetOceanManager()->GetWaterLevel()).asDouble();
	sp.heightOffset = (float)root.get("heightOffset", 0.035).asDouble();
	sp.width = std::max(0.1f, (float)root.get("width", 0.65).asDouble());
	sp.closed = root.get("closed", true).asBool();
	sp.mode = root.get("mode", 1).asInt();
	sp.dashLen = std::max(0.25f, (float)root.get("dash", 2.4).asDouble());
	sp.gapLen = std::max(0.05f, (float)root.get("gap", 1.6).asDouble());
	sp.scrollSpeed = (float)root.get("scroll", 2.5).asDouble();
	sp.emissiveGain = std::max(1.0f, (float)root.get("emissive", 1.35).asDouble());
	sp.color = LinearColor(
		(float)root.get("r", 1.0).asDouble(),
		(float)root.get("g", 1.0).asDouble(),
		(float)root.get("b", 1.0).asDouble(),
		(float)root.get("a", 0.92).asDouble());

	std::vector<Vector2> points;
	points.reserve(pts.size() / 2);
	for (unsigned int i = 0; i + 1 < pts.size(); i += 2)
	{
		points.push_back(Vector2((float)pts[i].asDouble(), (float)pts[i + 1].asDouble()));
	}
	sp.BuildGeometry(points);

	m_splines[id] = std::move(sp);
	return true;
}

void WaterSplineOverlay::BuildGeometry(const std::vector<Vector2>& points)
{
	worldVertices.clear();
	const size_t n = points.size();
	if (n < 2)
		return;

	const size_t segCount = closed ? n : (n - 1);
	worldVertices.reserve(segCount * 6);

	const float y = waterY + heightOffset;
	const float halfW = width * 0.5f;
	const DWORD col = color;

	// Precompute smooth miter normals once when spline is created/updated
	std::vector<Vector2> normals(n);
	boundsMin = boundsMax = Vector3(points[0].x, y, points[0].y);
	for (size_t i = 0; i < n; ++i)
	{
		Vector2 prev = points[(i + n - 1) % n];
		Vector2 cur = points[i];
		Vector2 next = points[(i + 1) % n];

		boundsMin.makeFloor(Vector3(cur.x, y, cur.y));
		boundsMax.makeCeil(Vector3(cur.x, y, cur.y));

		Vector2 d0 = (i == 0 && !closed) ? (next - cur) : (cur - prev);
		Vector2 d1 = (i + 1 == n && !closed) ? (cur - prev) : (next - cur);
		float l0 = d0.length();
		float l1 = d1.length();
		if (l0 > 1e-4f) d0 /= l0; else d0 = Vector2(1, 0);
		if (l1 > 1e-4f) d1 /= l1; else d1 = d0;

		Vector2 n0(-d0.y, d0.x);
		Vector2 n1(-d1.y, d1.x);
		Vector2 miter = n0 + n1;
		float ml = miter.length();
		if (ml < 1e-3f)
		{
			normals[i] = n1;
		}
		else
		{
			miter /= ml;
			float denom = std::max(0.45f, miter.x * n1.x + miter.y * n1.y);
			float scale = std::min(1.8f, 1.0f / denom);
			normals[i] = miter * scale;
		}
	}
	// Joins extend at most 1.8 half-widths from the path.
	const Vector3 padding(halfW * 1.8f, 0.01f, halfW * 1.8f);
	boundsMin -= padding;
	boundsMax += padding;

	float arc = 0.0f;
	for (size_t i = 0; i < segCount; ++i)
	{
		size_t i0 = i;
		size_t i1 = (i + 1) % n;
		const Vector2& p0 = points[i0];
		const Vector2& p1 = points[i1];
		float segLen = (p1 - p0).length();
		if (segLen < 1e-4f)
			continue;

		const Vector2& n0 = normals[i0];
		const Vector2& n1 = normals[i1];

		SPRITEVERTEX v0L, v0R, v1L, v1R;
		v0L.p = Vector3(p0.x - n0.x * halfW, y, p0.y - n0.y * halfW);
		v0L.tu = 0.0f; v0L.tv = arc; v0L.color = col;

		v0R.p = Vector3(p0.x + n0.x * halfW, y, p0.y + n0.y * halfW);
		v0R.tu = 1.0f; v0R.tv = arc; v0R.color = col;

		float arcNext = arc + segLen;
		v1L.p = Vector3(p1.x - n1.x * halfW, y, p1.y - n1.y * halfW);
		v1L.tu = 0.0f; v1L.tv = arcNext; v1L.color = col;

		v1R.p = Vector3(p1.x + n1.x * halfW, y, p1.y + n1.y * halfW);
		v1R.tu = 1.0f; v1R.tv = arcNext; v1R.color = col;

		worldVertices.push_back(v0L); worldVertices.push_back(v1R); worldVertices.push_back(v0R);
		worldVertices.push_back(v0L); worldVertices.push_back(v1L); worldVertices.push_back(v1R);

		arc = arcNext;
	}
}

bool CWaterOverlayRenderer::SetRingFromJson(const char* sJson)
{
	if (!sJson || sJson[0] == '\0')
		return false;

	Json::Value root;
	Json::Reader reader;
	if (!reader.parse(sJson, root) || !root.isObject())
		return false;

	std::string id = root.get("id", "ring").asString();
	if (id.empty())
		id = "ring";

	if (root.get("clear", false).asBool())
	{
		m_rings.erase(id);
		return true;
	}

	WaterRingOverlay rg;
	rg.id = id;
	rg.center = Vector3(
		(float)root.get("x", 0.0).asDouble(),
		(float)root.get("y", (double)CGlobals::GetOceanManager()->GetWaterLevel()).asDouble(),
		(float)root.get("z", 0.0).asDouble());
	rg.heightOffset = (float)root.get("heightOffset", 0.038).asDouble();
	rg.radius = std::max(0.5f, (float)root.get("radius", 10.0).asDouble());
	rg.thicknessNorm = std::min(0.45f, std::max(0.02f, (float)root.get("thickness", 0.14).asDouble()));
	rg.pulseSpeed = (float)root.get("pulse", 1.5).asDouble();
	rg.emissiveGain = std::max(1.0f, (float)root.get("emissive", 1.45).asDouble());
	rg.color = LinearColor(
		(float)root.get("r", 0.0).asDouble(),
		(float)root.get("g", 0.92).asDouble(),
		(float)root.get("b", 0.72).asDouble(),
		(float)root.get("a", 0.88).asDouble());

	m_rings[id] = rg;
	return true;
}

void CWaterOverlayRenderer::DrawBatch(CEffectFile* pEffectFile, const std::vector<SPRITEVERTEX>& vertices,
	const Vector4& params0, const Vector4& params1)
{
	if (vertices.empty() || !pEffectFile)
		return;

	auto pd3dDevice = CGlobals::GetRenderDevice();
	if (!pd3dDevice)
		return;

	pEffectFile->setParameter(CEffectFile::k_ConstVector0, &params0);
	pEffectFile->setParameter(CEffectFile::k_ConstVector1, &params1);

	const int totalVerts = (int)vertices.size();
	const int maxBatchVerts = 6000;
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
}

void CWaterOverlayRenderer::Render(float fTimeDelta)
{
	if (fTimeDelta > 0.0f && fTimeDelta < 0.5f)
		m_fElapsedTime += fTimeDelta;

	if (m_splines.empty() && m_rings.empty())
		return;

	auto pd3dDevice = CGlobals::GetRenderDevice();
	if (!pd3dDevice)
		return;

	CGlobals::GetWorldMatrixStack().push(Matrix4::IDENTITY);
	CGlobals::GetEffectManager()->BeginEffect(TECH_WATER_OVERLAY);
	CEffectFile* pEffectFile = CGlobals::GetEffectManager()->GetCurrentEffectFile();
	if (!pEffectFile)
	{
		CGlobals::GetWorldMatrixStack().pop();
		return;
	}

	auto* scene = CGlobals::GetScene();
	const Vector3 vRenderOrigin = scene->GetRenderOrigin();
	auto* camera = scene->GetCurrentCamera();
	const auto* frustum = camera ? camera->GetFrustum() : nullptr;
	auto& verts = m_vertexScratch;
	verts.clear();

	// Preserve alpha blending order. Only merge adjacent draws with
	// identical shader parameters. Colour is stored per vertex.
	Vector4 batch0, batch1;
	auto beginBatch = [&](const Vector4& p0, const Vector4& p1)
	{
		if (!verts.empty() && (p0 != batch0 || p1 != batch1))
		{
			DrawBatch(pEffectFile, verts, batch0, batch1);
			verts.clear();
		}
		batch0 = p0;
		batch1 = p1;
	};

	for (const auto& kv : m_splines)
	{
		const auto& sp = kv.second;
		if (sp.worldVertices.empty())
			continue;
		if (frustum)
		{
			CShapeAABB bounds;
			bounds.SetMinMax(sp.boundsMin - vRenderOrigin, sp.boundsMax - vRenderOrigin);
			if (!frustum->TestBox(&bounds))
				continue;
		}

		beginBatch(Vector4(m_fElapsedTime, (float)sp.mode, sp.dashLen, sp.gapLen),
			Vector4(sp.scrollSpeed, sp.emissiveGain, 0.14f, 0.0f));
		const size_t start = verts.size();
		verts.insert(verts.end(), sp.worldVertices.begin(), sp.worldVertices.end());
		for (size_t i = start; i < verts.size(); ++i)
			verts[i].p -= vRenderOrigin;
	}

	for (const auto& kv : m_rings)
	{
		const auto& rg = kv.second;
		Vector3 c = rg.center - vRenderOrigin;
		c.y += rg.heightOffset;
		float r = rg.radius;
		if (frustum)
		{
			CShapeAABB bounds(c, Vector3(r, 0.01f, r));
			if (!frustum->TestBox(&bounds))
				continue;
		}
		beginBatch(Vector4(m_fElapsedTime, 2.0f, 1.0f, 1.0f),
			Vector4(0.0f, rg.emissiveGain, rg.thicknessNorm, rg.pulseSpeed));
		DWORD col = rg.color;

		SPRITEVERTEX v00, v10, v11, v01;
		v00.p = Vector3(c.x - r, c.y, c.z - r); v00.tu = -1.0f; v00.tv = -1.0f; v00.color = col;
		v10.p = Vector3(c.x + r, c.y, c.z - r); v10.tu =  1.0f; v10.tv = -1.0f; v10.color = col;
		v11.p = Vector3(c.x + r, c.y, c.z + r); v11.tu =  1.0f; v11.tv =  1.0f; v11.color = col;
		v01.p = Vector3(c.x - r, c.y, c.z + r); v01.tu = -1.0f; v01.tv =  1.0f; v01.color = col;

		verts.push_back(v00); verts.push_back(v11); verts.push_back(v10);
		verts.push_back(v00); verts.push_back(v01); verts.push_back(v11);
	}
	if (!verts.empty())
		DrawBatch(pEffectFile, verts, batch0, batch1);
	CGlobals::GetEffectManager()->EndEffect();
	CGlobals::GetWorldMatrixStack().pop();
}
