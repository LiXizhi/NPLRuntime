//-----------------------------------------------------------------------------
// File:  WaterSurfaceTest.cpp
// Desc:  Headless checks for NPL wake batches and water course geometry.
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "ParaWorldAsset.h"
#include "renderer/VertexFVF.h"
#include "3dengine/WaterWakeTrail.h"
#include "3dengine/WaterOverlayRenderer.h"
#include <cmath>
#include <cstdio>

using namespace ParaEngine;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d failed: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
	CParaEngineAppBase application;
	CParaWorldAsset assets;
	CWaterWakeTrailManager wake;
	CHECK(!wake.UpdateBatchFromJson(nullptr));
	CHECK(!wake.UpdateBatchFromJson("["));
	CHECK(!wake.UpdateBatchFromJson("[]"));
	CHECK(!wake.UpdateBatchFromJson(R"({"items":false})"));
	CHECK(!wake.UpdateBatchFromJson("[false, null, 42]"));
	CHECK(!wake.UpdateBatchFromJson(R"([{"id":[]},{"speed":"bad"}])"));
	CHECK(!wake.HasActiveWakes());

	// One player sends independent bow and stern samples alongside other boats.
	CHECK(wake.UpdateBatchFromJson(R"([
		{"id":"stern","x":3,"speed":18}, null,
		{"id":"bow","x":8,"speed":18,"width":3.4,"sampleStep":0.2},
		{"id":"ai","x":-5,"speed":12}])"));
	wake.ClearEmitter("stern");
	wake.ClearEmitter("ai");
	CHECK(wake.HasActiveWakes());
	CHECK(wake.UpdateFromJson(R"({"id":"bow","clear":true})"));
	CHECK(!wake.HasActiveWakes());

	CHECK(wake.UpdateFromJson(R"({"id":"player","speed":2})"));
	CHECK(wake.UpdateBatchFromJson(R"({"items":[
		{"id":"player","clear":true},{"id":"player","x":30,"speed":22}]})"));
	CHECK(wake.HasActiveWakes());
	CHECK(wake.UpdateBatchFromJson(R"([{"id":"player","speed":18},{"id":"player","clear":true}])"));
	CHECK(!wake.HasActiveWakes());
	CHECK(wake.UpdateBatchFromJson(R"({"id":"one","speed":5})"));
	wake.ClearAll();
	CHECK(!wake.HasActiveWakes());

	WaterSplineOverlay spline;
	spline.closed = false;
	spline.width = 2.0f;
	spline.waterY = -2.0f;
	spline.heightOffset = 0.1f;
	std::vector<Vector2> points = {{10000, 20000}, {10003, 20000}, {10003, 20004}};
	spline.BuildGeometry(points);
	CHECK(spline.worldVertices.size() == 12);
	CHECK(spline.worldVertices.front().tv == 0.0f);
	CHECK(spline.worldVertices.back().tv == 7.0f);
	for (const auto& v : spline.worldVertices)
	{
		CHECK(std::fabs(v.p.y + 1.9f) < 0.0001f);
		CHECK(v.p.x >= spline.boundsMin.x && v.p.x <= spline.boundsMax.x);
		CHECK(v.p.z >= spline.boundsMin.z && v.p.z <= spline.boundsMax.z);
	}

	// Closing the triangle adds the five metre return leg exactly once.
	spline.closed = true;
	spline.BuildGeometry(points);
	CHECK(spline.worldVertices.size() == 18);
	CHECK(spline.worldVertices.back().tv == 12.0f);
	spline.BuildGeometry({{1, 2}, {1, 2}});
	CHECK(spline.worldVertices.empty());

	CWaterOverlayRenderer course;
	CHECK(course.SetSplineFromJson(R"({"id":"route","points":[0,0,1,1]})"));
	CHECK(course.SetRingFromJson(R"({"id":"gate","radius":3})"));
	course.ClearOverlay("route");
	CHECK(course.HasActiveOverlays());
	course.ClearOverlay("gate");
	CHECK(!course.HasActiveOverlays());
	return 0;
}
