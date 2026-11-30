//-----------------------------------------------------------------------------
// File:	PhysicsBenchmarkAndSeamTest.cpp
// Desc:	Side-by-side verification & performance benchmark comparing PhysicsBT (Bullet 2.87)
//			vs PhysicsJolt (Jolt v5.7.0) on:
//			1. Voxel seam internal-edge smoothing (sliding crate across flush 1x1x1 static blocks)
//			2. Batch static voxel block insertion + 200-body pile + 300-step simulation speed
//			3. Broadphase raycast throughput (includeBlockGroup=false O(1) skip vs true)
//			4. CPhysicsWorld backend metadata & block property cache behavior
//-----------------------------------------------------------------------------
#include "../Plugins/PhysicsJolt/JoltPhysicsWorld.h"
#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "ParaWorldAsset.h"
#include "Framework/Interface/IParaPhysics.h"
#include "../Plugins/PhysicsBT/ParaPhysicsWorld.h"
#include "3dengine/PhysicsWorld.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace ParaEngine;

namespace
{
	int g_passed = 0;
	int g_failed = 0;

	void Check(bool cond, const char* expr, const char* file, int line)
	{
		if (cond)
			++g_passed;
		else
		{
			++g_failed;
			std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
		}
	}

#define TEST_CHECK(expr) Check((expr), #expr, __FILE__, __LINE__)

	struct SeamResult
	{
		float maxUpwardVel = 0.0f;
		float finalX = 0.0f;
	};

	SeamResult RunVoxelSeamSlide(IParaPhysics& world)
	{
		world.InitPhysics();

		ParaPhysicsSimpleShapeDesc blockShapeDesc;
		blockShapeDesc.m_shape = "box";
		blockShapeDesc.m_halfWidth = 0.5f;
		blockShapeDesc.m_halfHeight = 0.5f;
		blockShapeDesc.m_halfLength = 0.5f;
		IParaPhysicsShape* blockShape = world.CreateSimpleShape(blockShapeDesc);

		// Create a 20 x 3 runway of individual 1x1x1 voxel block colliders (group = BLOCK = 15)
		world.BeginBatchActors();
		for (int bx = -2; bx <= 18; ++bx)
		{
			for (int bz = -1; bz <= 1; ++bz)
			{
				ParaPhysicsActorDesc ad;
				ad.m_origin = PARAVECTOR3((float)bx + 0.5f, -0.5f, (float)bz + 0.5f);
				ad.m_mass = 0.0f;
				ad.m_group = IParaPhysicsGroup::BLOCK;
				ad.m_mask = (short)(-1 ^ (1 << IParaPhysicsGroup::BLOCK));
				ad.m_pShape = blockShape;
				IParaPhysicsActor* blockActor = world.CreateActor(ad);
				if (blockActor)
					blockActor->SetFriction(0.05f);
			}
		}
		world.EndBatchActors();

		// Slide a heavy flat-bottomed crate across 14 block seams at 12 m/s
		ParaPhysicsSimpleShapeDesc crateDesc;
		crateDesc.m_shape = "box";
		crateDesc.m_halfWidth = 0.45f;
		crateDesc.m_halfHeight = 0.35f;
		crateDesc.m_halfLength = 0.45f;
		IParaPhysicsShape* crateShape = world.CreateSimpleShape(crateDesc);

		ParaPhysicsActorDesc crateActorDesc;
		crateActorDesc.m_origin = PARAVECTOR3(0.5f, 0.35f, 0.5f);
		crateActorDesc.m_mass = 10.0f;
		crateActorDesc.m_group = IParaPhysicsGroup::DEFAULT;
		crateActorDesc.m_mask = -1;
		crateActorDesc.m_pShape = crateShape;
		IParaPhysicsActor* crate = world.CreateActor(crateActorDesc);
		crate->SetFriction(0.05f);
		crate->SetRestitution(0.0f);

		// Settle for 15 steps then push along +X
		for (int i = 0; i < 15; ++i)
			world.StepSimulation(1.0f / 60.0f);

		crate->SetLinearVelocity(PARAVECTOR3(12.0f, 0.0f, 0.0f));

		SeamResult res;
		for (int i = 0; i < 90; ++i)
		{
			world.StepSimulation(1.0f / 60.0f);
			const float vy = crate->GetLinearVelocity().y;
			if (vy > res.maxUpwardVel)
				res.maxUpwardVel = vy;
		}
		res.finalX = crate->GetOrigin().x;
		world.ExitPhysics();
		return res;
	}

	struct BenchStats
	{
		double blockInsertMs = 0.0;
		double sim300StepsMs = 0.0;
		double raycastNoBlocksMs = 0.0;
		double raycastWithBlocksMs = 0.0;
		int rayHitsNoBlocks = 0;
		int rayHitsWithBlocks = 0;
	};

	BenchStats RunPileAndVoxelBenchmark(IParaPhysics& world)
	{
		using Clock = std::chrono::steady_clock;
		BenchStats st;

		world.InitPhysics();

		ParaPhysicsSimpleShapeDesc blockDesc;
		blockDesc.m_shape = "box";
		blockDesc.m_halfWidth = 0.5f;
		blockDesc.m_halfHeight = 0.5f;
		blockDesc.m_halfLength = 0.5f;
		IParaPhysicsShape* blockShape = world.CreateSimpleShape(blockDesc);

		// 1. Insert 32 x 32 = 1024 static voxel terrain blocks
		auto t0 = Clock::now();
		world.BeginBatchActors();
		for (int bx = -16; bx < 16; ++bx)
		{
			for (int bz = -16; bz < 16; ++bz)
			{
				ParaPhysicsActorDesc ad;
				ad.m_origin = PARAVECTOR3((float)bx + 0.5f, -0.5f, (float)bz + 0.5f);
				ad.m_mass = 0.0f;
				ad.m_group = IParaPhysicsGroup::BLOCK;
				ad.m_mask = (short)(-1 ^ (1 << IParaPhysicsGroup::BLOCK));
				ad.m_pShape = blockShape;
				world.CreateActor(ad);
			}
		}
		world.EndBatchActors();
		auto t1 = Clock::now();
		st.blockInsertMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

		// 2. Spawn 200 dynamic boxes in a 5 x 8 x 5 tower above the voxel floor
		ParaPhysicsSimpleShapeDesc dynDesc;
		dynDesc.m_shape = "box";
		dynDesc.m_halfWidth = 0.35f;
		dynDesc.m_halfHeight = 0.35f;
		dynDesc.m_halfLength = 0.35f;
		IParaPhysicsShape* dynShape = world.CreateSimpleShape(dynDesc);

		for (int y = 0; y < 8; ++y)
		{
			for (int x = -2; x <= 2; ++x)
			{
				for (int z = -2; z <= 2; ++z)
				{
					ParaPhysicsActorDesc ad;
					ad.m_origin = PARAVECTOR3((float)x * 0.85f + (y % 2) * 0.08f, 1.0f + (float)y * 0.85f, (float)z * 0.85f);
					ad.m_mass = 2.0f;
					ad.m_group = IParaPhysicsGroup::DEFAULT;
					ad.m_mask = -1;
					ad.m_pShape = dynShape;
					world.CreateActor(ad);
				}
			}
		}

		// 3. Simulate 300 fixed 60Hz steps (5 seconds of dense pile collapse & settling)
		auto t2 = Clock::now();
		for (int step = 0; step < 300; ++step)
		{
			world.StepSimulation(1.0f / 60.0f);
		}
		auto t3 = Clock::now();
		st.sim300StepsMs = std::chrono::duration<double, std::milli>(t3 - t2).count();

		// 4. Cast 2000 rays with includeBlockGroup=false (object picking) vs includeBlockGroup=true
		auto t4 = Clock::now();
		for (int i = 0; i < 2000; ++i)
		{
			const float rx = -12.0f + 24.0f * (float)(i % 50) / 49.0f;
			const float rz = -12.0f + 24.0f * (float)((i / 50) % 40) / 39.0f;
			RayCastHitResult hit;
			if (world.RaycastClosestShapeEx(PARAVECTOR3(rx, 15.0f, rz), PARAVECTOR3(0.f, -1.f, 0.f), 0, hit, -1, 30.0f, false))
				++st.rayHitsNoBlocks;
		}
		auto t5 = Clock::now();
		st.raycastNoBlocksMs = std::chrono::duration<double, std::milli>(t5 - t4).count();

		auto t6 = Clock::now();
		for (int i = 0; i < 2000; ++i)
		{
			const float rx = -12.0f + 24.0f * (float)(i % 50) / 49.0f;
			const float rz = -12.0f + 24.0f * (float)((i / 50) % 40) / 39.0f;
			RayCastHitResult hit;
			if (world.RaycastClosestShapeEx(PARAVECTOR3(rx, 15.0f, rz), PARAVECTOR3(0.f, -1.f, 0.f), 0, hit, -1, 30.0f, true))
				++st.rayHitsWithBlocks;
		}
		auto t7 = Clock::now();
		st.raycastWithBlocksMs = std::chrono::duration<double, std::milli>(t7 - t6).count();

		world.ExitPhysics();
		return st;
	}
}

int main()
{
	CParaEngineAppBase application;
	CParaWorldAsset assetManager;

	CParaPhysicsWorld btWorld;
	JoltPhysics::CJoltPhysicsWorld joltWorld;

	TEST_CHECK(std::strcmp(btWorld.GetBackendName(), "bt") == 0);
	TEST_CHECK(std::strcmp(joltWorld.GetBackendName(), "jolt") == 0);
	TEST_CHECK(std::strstr(CPhysicsWorld::GetPhysicsFeatures(), "jolt") != nullptr);

	// 1. Voxel seam internal-edge test
	const SeamResult seamBT = RunVoxelSeamSlide(btWorld);
	const SeamResult seamJolt = RunVoxelSeamSlide(joltWorld);
	std::printf("[Voxel Seam Slide] Bullet maxUpwardVel=%.4f finalX=%.2f | Jolt maxUpwardVel=%.4f finalX=%.2f\n",
		seamBT.maxUpwardVel, seamBT.finalX, seamJolt.maxUpwardVel, seamJolt.finalX);
	TEST_CHECK(seamJolt.finalX > 8.0f);
	TEST_CHECK(seamJolt.maxUpwardVel < 0.05f); // Jolt EnhancedInternalEdgeRemoval prevents ghost-edge pop!

	// 2. 1024-block + 200-body pile & 2000-raycast A/B benchmark
	const BenchStats benchBT = RunPileAndVoxelBenchmark(btWorld);
	const BenchStats benchJolt = RunPileAndVoxelBenchmark(joltWorld);

	std::printf("[Benchmark 1024 Blocks + 200 Dynamic Boxes x 300 Steps]\n");
	std::printf("  Bullet (2.87) : insert=%.2f ms | sim300=%.2f ms (%.3f ms/step) | 2k rays(noBlock)=%.2f ms (%d hits) | 2k rays(withBlock)=%.2f ms (%d hits)\n",
		benchBT.blockInsertMs, benchBT.sim300StepsMs, benchBT.sim300StepsMs / 300.0,
		benchBT.raycastNoBlocksMs, benchBT.rayHitsNoBlocks, benchBT.raycastWithBlocksMs, benchBT.rayHitsWithBlocks);
	std::printf("  Jolt (v5.7.0) : insert=%.2f ms | sim300=%.2f ms (%.3f ms/step) | 2k rays(noBlock)=%.2f ms (%d hits) | 2k rays(withBlock)=%.2f ms (%d hits)\n",
		benchJolt.blockInsertMs, benchJolt.sim300StepsMs, benchJolt.sim300StepsMs / 300.0,
		benchJolt.raycastNoBlocksMs, benchJolt.rayHitsNoBlocks, benchJolt.raycastWithBlocksMs, benchJolt.rayHitsWithBlocks);

	TEST_CHECK(benchJolt.rayHitsWithBlocks == 2000);
	TEST_CHECK(benchBT.rayHitsWithBlocks == 2000);
	TEST_CHECK(benchJolt.rayHitsNoBlocks > 0 && benchJolt.rayHitsNoBlocks < 2000);

	std::printf("PhysicsBenchmarkAndSeamTest: %d passed, %d failed\n", g_passed, g_failed);
	return (g_failed == 0) ? 0 : 1;
}
