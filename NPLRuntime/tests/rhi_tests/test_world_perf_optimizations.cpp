#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "BlockEngine/BlockLightGridClient.h"
#include "Framework/Interface/Render/RHITypes.h"
#if !defined(__EMSCRIPTEN__) && __has_include("RenderDeviceWebGPU.h")
#include "RenderDeviceWebGPU.h"
#define PE_TEST_WEBGPU_CAPS
#endif
#include "Framework/Interface/Render/IBlockSkyRayTracer.h"
#include "3dengine/SoftwareOcclusionBuffer.h"
#include "3dengine/IGameObject.h"
#include "BlockEngine/BlockChunk.h"
#include "BlockEngine/BlockIndex.h"
#include "BlockEngine/BlockRegion.h"
#include "BlockEngine/BlockRenderTask.h"
#include "BlockEngine/BlockWorld.h"
#include "BlockEngine/BlockTemplate.h"
#include "BlockEngine/BlockTessellators.h"
#include "BlockEngine/BlockDirection.h"
#include "BlockEngine/BlockCommon.h"
#include "BlockEngine/RenderableChunk.h"
#include "BlockEngine/ChunkVertexBuilderManager.h"
#include "BlockEngine/ProceduralNoise.h"
#include "BlockEngine/ChunkGeneratorFast.h"
#include "renderer/ParaVertexBuffer.h"
#include "renderer/RenderDevice.h"
#include "RenderDeviceNull.h"
#include "renderer/ParaVertexBufferPool.h"
#include "renderer/VertexFVF.h"
#include "ShapeAABB.h"
#include "3dengine/ParaEngineSettings.h"
#include <chrono>
#include <unordered_set>
#include "IParaWebXR.h"
#include "2dengine/GUIEdit.h"
#include "util/NetworkAdapter.h"
#include "util/StringHelper.h"
#include "Framework/Common/Helper/EditorHelper.h"
#include "Framework/Common/PlatformBridge/PlatformBridge.h"
#include "Framework/FileSystem/ParaFileUtils.h"
#include "NPL/NPLScriptingState.h"
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
#include "Core/ParaUtils.hpp"
#include "util/ParaTime.h"
#include "NPL/DownloadFileWork.h"
#include "IO/ParaFile.h"
#endif
#include "ParaScriptBindings/ParaScriptingGlobal.h"
#include "IParaWebView.h"
#include "ParaXModel/ParaXModel.h"
#include "ParaXModel/ParaXBone.h"
#include "ParaXModel/SoftwareSkinning.h"
#include "ParaXModel/particle.h"
#include "3dengine/SortedFaceGroups.h"
#include "Core/AttributeClass.h"
#include "Core/DynamicAttributeField.h"
#include "RHIStateTracker.h"

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <boost/filesystem.hpp>

using namespace ParaEngine;

#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
#include "IO/AsyncLoader.h"
#include <atomic>
#include <exception>
#include <new>
#include <cstring>

// If a worker lets the injected failure escape, fail just this test process
// without the interactive crash dialog. Do not exhaust the machine's memory.
[[noreturn]] static void InjectAllocationFailure()
{
	std::set_terminate([] {
		std::fputs("FAIL injected bad_alloc escaped the worker\n", stderr);
		std::_Exit(EXIT_FAILURE);
	});
	throw std::bad_alloc();
}

// Restrict injection to the selected worker's one-cube vertex array.
static std::atomic<DWORD> failMeshWorker{0};
void* operator new[](std::size_t bytes)
{
	if (bytes == 6 * 4 * sizeof(BlockVertexCompressed) && failMeshWorker == GetCurrentThreadId())
	{
		failMeshWorker = 0;
		InjectAllocationFailure();
	}
	return ::operator new(bytes);
}
#endif

namespace
{
	int g_passed = 0;
	int g_failed = 0;

	void Check(bool cond, const char* expr, const char* file, int line)
	{
		if (cond)
		{
			++g_passed;
		}
		else
		{
			++g_failed;
			std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
		}
	}

#define TEST_CHECK(expr) Check((expr), #expr, __FILE__, __LINE__)

	Matrix4 BuildTestPerspectiveLH(float fovY, float aspect, float zn, float zf, bool zeroToOneClipZ)
	{
		const float yScale = 1.0f / std::tan(fovY * 0.5f);
		const float xScale = yScale / aspect;
		Matrix4 m;
		m.identity();
		m._11 = xScale;
		m._22 = yScale;
		if (zeroToOneClipZ)
		{
			m._33 = zf / (zf - zn);
			m._34 = 1.0f;
			m._43 = -zn * zf / (zf - zn);
			m._44 = 0.0f;
		}
		else
		{
			// OpenGL [-1, 1] clip Z with +w row-vector convention
			m._33 = (zf + zn) / (zf - zn);
			m._34 = 1.0f;
			m._43 = -2.0f * zn * zf / (zf - zn);
			m._44 = 0.0f;
		}
		return m;
	}

	void TestSentientGroupMasks()
	{
		IGameObject player, model, peer;
		player.SetGroupID(3);
		model.SetGroupID(7);
		peer.SetGroupID(7);
		model.SetSentientField(1u << 3);
		peer.SetSentientField(1u << 3);
		// A sleeping model can detect a player who does not detect it.
		TEST_CHECK(!model.IsSentient() && model.IsSentientWith(&player));
		TEST_CHECK(!player.IsSentientWith(&model));
		TEST_CHECK(!model.IsSentientWith(&peer) && !peer.IsSentientWith(&model));
		player.SetSentientField(1u << 7);
		TEST_CHECK(player.IsSentientWith(&model) && model.IsSentientWith(&player));
		model.SetGroupID(31);
		TEST_CHECK(!player.IsSentientWith(&model));
		player.SetSentientField(1u << 31);
		TEST_CHECK(player.IsSentientWith(&model));
		model.SetGroupID(32);
		TEST_CHECK(!player.IsSentientWith(&model));
		TEST_CHECK(!player.IsSentientWith(nullptr));
	}

	void TestBlockRenderTaskReuse()
	{
		// Keep more tasks live than a signed 16-bit slot index can represent.
		std::vector<BlockRenderTask*> tasks(40000);
		for (auto& task : tasks)
			task = BlockRenderTask::CreateTask();
		std::unordered_set<BlockRenderTask*> expected(tasks.begin(), tasks.end());
		TEST_CHECK(expected.size() == tasks.size());
		for (auto* task : tasks)
			BlockRenderTask::ReleaseTask(task);
		BlockRenderTask::ReleaseTask(tasks.front());

		bool reusedEachTaskOnce = true;
		for (auto& task : tasks)
		{
			task = BlockRenderTask::CreateTask();
			if (expected.erase(task) != 1)
				reusedEachTaskOnce = false;
		}
		TEST_CHECK(reusedEachTaskOnce && expected.empty());
		auto* extraTask = BlockRenderTask::CreateTask();
		TEST_CHECK(std::find(tasks.begin(), tasks.end(), extraTask) == tasks.end());
		BlockRenderTask::ReleaseTask(extraTask);
		for (auto* task : tasks)
			BlockRenderTask::ReleaseTask(task);
		BlockRenderTask::ReleaseTaskPool();
	}

	void TestAnimationKeyIntervals()
	{
		Animated<float> rotationWeight;
		rotationWeight.times = {0, 4, 8, 12, 16, 20, 24, 28};
		rotationWeight.data = {0, 8, 16, 24, 32, 40, 48, 56};
		rotationWeight.ranges = {{0, 7}, {3, 5}};
		Animated<float> opacity;
		opacity.times = {0, 1, 2, 3, 4, 4, 8};
		opacity.data = {0, 1, 2, 3, 4, 12, 20};
		opacity.ranges = {{0, 6}};

		// Seek backwards, switch tracks with different time grids and select a subrange.
		TEST_CHECK(rotationWeight.getValue(0, 26) == 52.f);
		TEST_CHECK(opacity.getValue(0, 4) == 12.f);
		TEST_CHECK(rotationWeight.getValue(1, 14) == 28.f);
		TEST_CHECK(opacity.getValue(0, 6) == 16.f);
		TEST_CHECK(rotationWeight.getValue(1, 0) == 24.f);
		TEST_CHECK(rotationWeight.getValue(1, 30) == 40.f);
	}

	void CheckPoseMatrix(const Matrix4& actual, const Matrix4& expected)
	{
		for (int row = 0; row < 4; ++row)
			for (int col = 0; col < 4; ++col)
				TEST_CHECK(std::fabs(actual.m[row][col] - expected.m[row][col]) < 0.00002f);
	}

	void TestBlendedPoseAndAttachments()
	{
		ParaXHeaderDef header{};
		header.IsAnimated = 1;
		CParaXModel model(header);
		model.m_objNum.nBones = 3;
		model.bones = new Bone[3];
		Bone& hand = model.bones[0];
		Bone& root = model.bones[1];
		Bone& foot = model.bones[2];
		hand.parent = foot.parent = 1;  // Hand precedes its parent in storage.
		hand.mIsUpper = true;
		hand.pivot = Vector3(2, 1, 0);
		const Quaternion turn(Vector3(0, 0, 1), 0.75f);
		hand.rot.used = true;
		hand.rot.data = {turn};
		hand.scale.used = true;
		hand.scale.data = {Vector3(2, 1, 0.5f)};
		root.trans.used = true;
		root.trans.times = {0, 100, 0, 100};
		root.trans.data = {Vector3(0, 0, 0), Vector3(8, 0, 0),
			Vector3(20, 0, 0), Vector3(28, 0, 0)};
		root.trans.ranges = {{0, 1}, {2, 3}};
		model.NewAttachment(false, 1, 0, Vector3(3, 0, 1));
		model.NewAttachment(false, 2, 2, Vector3(0, -2, 0));

		AnimIndex lower(0), blend(1), upper(1), upperBlend(0), none;
		lower.nCurrentFrame = 25;       // root x = 2
		blend.nCurrentFrame = 75;       // root x = 26
		upper.nCurrentFrame = 50;       // root x = 24
		upperBlend.nCurrentFrame = 50;  // root x = 4
		Matrix4 pivotFrom, scale, pivotTo, grip, heel;
		pivotFrom.makeTrans(-hand.pivot);
		pivotTo.makeTrans(hand.pivot);
		scale.makeScale(hand.scale.data[0]);
		grip.makeTrans(3, 0, 1);
		heel.makeTrans(0, -2, 0);
		for (bool layered : {false, true})
		{
			const AnimIndex& top = layered ? upper : none;
			for (float weight : {0.0f, 0.25f, 1.0f, 0.5f})
			{
				Matrix4 lowerRoot, handParent;
				lowerRoot.makeTrans(2 + 24 * weight, 0, 0);
				handParent.makeTrans(layered ? 24 - 20 * weight : 2 + 24 * weight, 0, 0);
				const Matrix4 expectedHand = pivotFrom * scale * Matrix4(Quaternion(turn).invertWinding()) * pivotTo * handParent;
				model.calcBones(nullptr, lower, blend, weight, top, upperBlend, weight);
				CheckPoseMatrix(root.mat, lowerRoot);
				CheckPoseMatrix(foot.mat, lowerRoot);
				CheckPoseMatrix(hand.mat, expectedHand);
				for (bool recalc : {false, true})
				{
					Matrix4 result;
					TEST_CHECK(model.GetAttachmentMatrix(&result, 1, lower, blend, weight, top, upperBlend, weight, recalc) == &result);
					CheckPoseMatrix(result, grip * expectedHand);
					TEST_CHECK(model.GetAttachmentMatrix(&result, 2, lower, blend, weight, top, upperBlend, weight, true) == &result);
					CheckPoseMatrix(result, heel * lowerRoot);
				}
			}
		}
		// A scripted rotation is already in engine winding. The override can
		// change while the model, animation ID and sampled frame stay the same.
		hand.SetIdentifier("pose_test_hand");
		IAttributeFields instance;
		instance.AddDynamicField(hand.GetRotName(), FieldType_AnimatedQuaternion);
		auto* rotation = instance.GetDynamicField(hand.GetRotName());
		const int key = rotation->AddKey(0);
		for (float angle : {0.35f, -0.6f})
		{
			const Quaternion overrideRotation(Vector3(0, 1, 0), angle);
			rotation->SetValue(key, overrideRotation);
			Matrix4 lowerRoot, result;
			lowerRoot.makeTrans(2, 0, 0);
			const Matrix4 expectedHand = pivotFrom * scale * Matrix4(overrideRotation) * pivotTo * lowerRoot;
			model.calcBones(nullptr, lower, none, 0, none, none, 0, &instance);
			CheckPoseMatrix(hand.mat, expectedHand);
			TEST_CHECK(model.GetAttachmentMatrix(&result, 1, lower, none, 0, none, none, 0, true, &instance) == &result);
			CheckPoseMatrix(result, grip * expectedHand);
		}
	}

	void TestPoseWithSharedAncestors()
	{
		ParaXHeaderDef header{};
		header.IsAnimated = 1;
		CParaXModel model(header);
		model.m_objNum.nBones = 5;
		model.bones = new Bone[5];
		// Both leaves are visited before the chain of three shared ancestors.
		const int parents[] = {2, 2, 3, 4, -1};
		for (int i = 0; i < 5; ++i)
		{
			Bone& bone = model.bones[i];
			bone.parent = parents[i];
			bone.mIsUpper = i == 0;
			bone.trans.used = true;
			bone.trans.data = {Vector3(float(i + 1), 0, 0), Vector3(0, float(i + 1), 0)};
			bone.trans.ranges = {{0, 0}, {1, 1}};
		}
		const float sums[] = {13, 14, 12, 9, 5};
		AnimIndex xPose(0), yPose(1), none;
		for (const auto& lower : {xPose, yPose, xPose})
		{
			const bool lowerOnX = lower.nIndex == 0;
			const auto& upper = lowerOnX ? yPose : xPose;
			model.calcBones(nullptr, lower, none, 0, upper, none, 0);
			for (int i = 0; i < 5; ++i)
			{
				const bool onX = i == 0 ? !lowerOnX : lowerOnX;
				Matrix4 expected;
				expected.makeTrans(onX ? sums[i] : 0.f, onX ? 0.f : sums[i], 0.f);
				CheckPoseMatrix(model.bones[i].mat, expected);
			}
		}
	}

	void TestLongRenderDistance()
	{
		CBlockWorld world;
		const auto originalCacheLimit = world.GetMaxCacheRegionCount();
		world.SetRenderDist(2000);
		TEST_CHECK(world.GetRenderDist() == 2000);
		world.SetRenderDist(100000);
		TEST_CHECK(world.GetRenderDist() == 2048);
		world.SetRenderDist(32);
		TEST_CHECK(world.GetActiveChunkDim() < 16);
		TEST_CHECK(world.GetMaxCacheRegionCount() == originalCacheLimit);

		BlockRegion region(0, 0, &world);
		const int emptyBytes = region.GetTotalBytes();
		const ChunkMaxHeight roof(12, 14);
		region.SetColumnHeight(15, 15, roof);
		region.SetColumnHeight(16, 16, ChunkMaxHeight());
		TEST_CHECK(region.GetHighestBlock(15, 15)->GetMaxHeight() == 14);
		TEST_CHECK(region.GetHighestBlock(31, 31)->GetMaxHeight() == BlockConfig::MinBlockY - 1);
		TEST_CHECK(region.GetTotalBytes() == emptyBytes + 256 * sizeof(ChunkMaxHeight));
		// A mesh reader may need the world lock again. Never wait for it
		// while the main thread holds that lock, or free its section data.
		BlockReadWriteLock lock;
		std::atomic<bool> reading{false}, release{false};
		std::thread reader([&] {
			lock.BeginRead();
			reading = true;
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while (!release && std::chrono::steady_clock::now() < limit) std::this_thread::yield();
			lock.EndRead();
		});
		while (!reading) std::this_thread::yield();
		{
			Scoped_WriteLock<BlockReadWriteLock> guard(world.GetReadWriteLock());
			Scoped_ReadLock<BlockReadWriteLock> shared(lock, std::try_to_lock);
			TEST_CHECK(shared.locked());
			Scoped_WriteLock<BlockReadWriteLock> attempt(lock, std::try_to_lock);
			TEST_CHECK(!attempt.locked() && !lock.HasWaitingWriters());
		}
		release = true;
		reader.join();
		{
			Scoped_WriteLock<BlockReadWriteLock> attempt(lock, std::try_to_lock);
			TEST_CHECK(attempt.locked() && !lock.TryBeginWrite());
			Scoped_ReadLock<BlockReadWriteLock> blocked(lock, std::try_to_lock);
			TEST_CHECK(!blocked.locked());
		}
		region.SetLocked(true);
		region.SetLocked(true);
		TEST_CHECK(region.IsRegionWriteOwner());
		std::thread foreign([&] {
			region.SetLocked(true);
			TEST_CHECK(!region.IsRegionWriteOwner());
			region.LoadBlockAsync(3, 5, 7, 1, 0);
			TEST_CHECK(!region.TryLoadFromFile("missing-foreign-region.raw"));
			region.SetLocked(false);
		});
		foreign.join();
		TEST_CHECK(region.IsRegionWriteOwner() && region.GetTotalBytes() == emptyBytes + 256 * sizeof(ChunkMaxHeight));
		region.DeleteAllBlocks();
		TEST_CHECK(!region.LastClearSucceeded() && region.GetHighestBlock(15, 15)->GetMaxHeight() == 14);
		region.SetLocked(false);
		region.SetLocked(false);
		TEST_CHECK(!region.IsLocked());
		region.DeleteAllBlocks();
		TEST_CHECK(region.LastClearSucceeded() && region.GetTotalBytes() == emptyBytes);
		region.SetLocked(true);
		TEST_CHECK(BlockRegion::LoadFromFile_s(&region, "") == S_OK);
		TEST_CHECK(!region.TryLoadFromFile("missing-pending-region.raw"));
		world.SuspendLightUpdate();
		region.OnFrameMove();
		TEST_CHECK(world.IsLightUpdateSuspended());
		world.ResumeLightUpdate();
		TEST_CHECK(region.IsLocked() && !region.CanClear());
		region.SetLocked(false);
		TEST_CHECK(region.CanClear());
		std::thread other([&] {
			region.SetLocked(true);
			TEST_CHECK(region.IsLocked());
			region.SetLocked(false);
		});
		other.join();
		TEST_CHECK(region.CanClear());

		world.SetIsServerWorld(false);
		world.SetUseAsyncLoadWorld(true);
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			region.Load();
			TEST_CHECK(region.IsLocked());
			region.SetLocked(true);
			TEST_CHECK(!region.IsRegionWriteOwner() && !region.TryLoadFromFile("missing-async-region.raw"));
			region.SetLocked(false); // Script must not release a loader's busy flag.
			region.DeleteAllBlocks();
			TEST_CHECK(!region.LastClearSucceeded() && region.IsLocked());
			for (int i = 0; i < 3000 && region.IsLocked(); ++i)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				region.OnFrameMove();
			}
			TEST_CHECK(region.CanClear());
			region.DeleteAllBlocks();
			TEST_CHECK(region.LastClearSucceeded());
		}
	}

	void TestBlockHeightRange()
	{
		CBlockWorld world;
		BlockRegion region(0, 0, &world);
		auto* stone = world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		const int levels[] = {-256, -1, 0, 255, 256, 9000};
		for (int y : levels)
		{
			region.SetBlockTemplateByIndex(2, y, 3, stone);
			TEST_CHECK(region.GetBlockTemplateIdByIndex(2, y, 3) == 1);
			region.SetBlockUserDataByIndex(2, y, 3, y + 257);
		}
		for (int y : levels)
			TEST_CHECK(region.GetBlockUserDataByIndex(2, y, 3) == y + 257);
		TEST_CHECK(region.GetColumnSections(0, 0).size() == 6);
		region.SetBlockTemplateByIndex(2, 9001, 3, stone);
		region.SetBlockTemplateByIndex(2, -257, 3, stone);
		TEST_CHECK(region.GetBlock(2, 9001, 3) == nullptr);
		TEST_CHECK(region.GetBlock(2, -257, 3) == nullptr);
		TEST_CHECK(region.GetHighestBlock(2, 3)->GetMaxSolidHeight() == 9000);

		world.SaveLightMap(true);
		const auto file = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("block-height-%%%%-%%%%.raw");

		region.SetBlockUserDataByIndex(2, 9000, 3, 0xaff0ff01u);
		auto* bottom = region.GetChunk(CalcPackedChunkID(2, -256, 3), false);

		bottom->SetLightingInitialized(true);
		bottom->GetLightData(10)->LoadBrightness(6, 12);

		region.SetBlockMaterial(2, 9000, 3, 0, 12345);
		region.SaveToFile(file.generic_string().c_str());
		TEST_CHECK(!region.IsModified());
		{
			BlockRegion restored(0, 0, &world);
			BlockRegion::LoadFromFile_s(&restored, file.generic_string().c_str());

			for (int y : levels) TEST_CHECK(restored.GetBlockTemplateIdByIndex(2, y, 3) == 1);
			TEST_CHECK(restored.GetBlockUserDataByIndex(2, 9000, 3) == 0xaff0ff01u);
			TEST_CHECK(restored.GetHighestBlock(2, 3)->GetMaxSolidHeight() == 9000);
			TEST_CHECK(restored.GetBlockMaterial(2, 9000, 3, 0) == 12345);
			auto* section = restored.GetChunk(CalcPackedChunkID(2, -256, 3), false);
			TEST_CHECK(section && section->IsLightingInitialized() && section->GetLightData(10)->GetBrightness(false) == 12);
			TEST_CHECK(restored.GetColumnSections(0, 0).size() == 6);
		}
		{
			BlockRegion legacy(0, 0, &world);
			legacy.SetBlockTemplateByIndex(2, 255, 3, stone);
			legacy.SaveToFile(file.generic_string().c_str());
			BlockRegion restored(0, 0, &world);
			BlockRegion::LoadFromFile_s(&restored, file.generic_string().c_str());

			TEST_CHECK(restored.GetBlockTemplateIdByIndex(2, 255, 3) == 1);
			TEST_CHECK(restored.GetColumnSections(0, 0).size() == 1);
		}
		boost::filesystem::remove(file);
		lua_State* L = luaL_newstate();
		{
			auto output = luabind::newtable(L);
			BlockRegion replica(0, 0, &world);
			std::vector<int16_t> sections{-16, 562};
			replica.ApplyMapChunkData(0, 0, 0, region.GetMapChunkData(0, 0, true, 0, &sections), output, true);
			TEST_CHECK(replica.GetBlockTemplateIdByIndex(2, -256, 3) == 1);
			TEST_CHECK(replica.GetBlockUserDataByIndex(2, 9000, 3) == 0xaff0ff01u);
			TEST_CHECK(replica.GetBlockTemplateIdByIndex(2, 255, 3) == 0);
			BlockRegion partial(0, 0, &world);
			sections.pop_back();
			partial.ApplyMapChunkData(0, 0, 0, region.GetMapChunkData(0, 0, true, 0, &sections), output, true);
			TEST_CHECK(partial.GetHighestBlock(2, 3)->GetMaxSolidHeight() == 9000);
			TEST_CHECK(partial.GetColumnSections(0, 0).size() == 1);
			BlockRegion legacyPeer(0, 0, &world);
			legacyPeer.ApplyMapChunkData(0, 0, 0xffff, region.GetMapChunkData(0, 0, true, 0xffff), output);
			TEST_CHECK(legacyPeer.GetBlockTemplateIdByIndex(2, 255, 3) == 1);
			TEST_CHECK(legacyPeer.GetBlockTemplateIdByIndex(2, -256, 3) == 0);
		}
		lua_close(L);
		region.SetBlockTemplateByIndex(2, 9000, 3, nullptr);
		TEST_CHECK(region.GetHighestBlock(2, 3)->GetMaxSolidHeight() == 256);
		for (int y = -256; y <= 9000; ++y)
		{
			uint16_t x, z;
			int16_t section;
			UnpackChunkIndex(CalcPackedChunkID(511, y, 510), x, section, z);
			TEST_CHECK(x == 31 && z == 31 && section * 16 + (y & 15) == y);
		}
	}

	class LightingTestWorld : public CBlockWorld
	{
	public:
		LightingTestWorld() : region(0, 0, this)
		{
			delete m_pLightGrid;
			m_pLightGrid = new CBlockLightGridClient(8, this);
			m_pRegions[0] = &region;
			m_isInWorld = true;
			GetLightGrid().OnEnterWorld();
		}
		~LightingTestWorld() { m_isInWorld = false; m_pRegions[0] = nullptr; }
		void SetBlockRenderMethod(BlockRenderMethod method) override { m_dwBlockRenderMethod = method; }
		void CheckUnloadedRoof()
		{
			auto* roof = new BlockRegion(1, 0, this);
			m_pRegions[roof->GetPackedRegionIndex()] = roof;
			roof->SetBlockTemplateByIndex(24, 9000, 24, GetBlockTemplate(1));
			SetIsRemote(true);
			roof->SetLocked(true);
			TEST_CHECK(!UnloadRegion(536, 0, 24, false) && roof->IsRegionWriteOwner());
			roof->SetLocked(false);
			UnloadRegion(roof, true);
			auto* summary = GetHighestBlock(536, 24);
			TEST_CHECK(summary && summary->GetMaxSolidHeight() == 9000);
			TEST_CHECK(!GetChunk(536, 9000, 24, false));
			SetIsRemote(false);
		}
		BlockRegion region;
	};

#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
	void TestLoaderAllocationFailure(int stage)
	{
		struct Loader : IDataLoader
		{
			int fail;
			explicit Loader(int f) : fail(f) {}
			const char* GetFileName() override { return "memory-test"; }
			HRESULT Load() override { if (fail == 1) InjectAllocationFailure(); return S_OK; }
			HRESULT Decompress(void**, int*) override { if (fail == 2) InjectAllocationFailure(); return S_OK; }
			HRESULT Destroy() override { return S_OK; }
		};
		struct Processor : IDataProcessor
		{
			int fail;
			bool& processed;
			Processor(int f, bool& done) : fail(f), processed(done) {}
			HRESULT Process(void*, int) override
			{
				if (fail == 3) InjectAllocationFailure();
				processed = true;
				return S_OK;
			}
			HRESULT LockDeviceObject() override { return S_OK; }
			HRESULT CopyToResource() override { return S_OK; }
			HRESULT UnLockDeviceObject() override { return S_OK; }
			HRESULT Destroy() override { return S_OK; }
			void SetResourceError() override {}
		};
		CAsyncLoader loader;
		loader.Start();
		HRESULT failed = E_PENDING, recovered = E_PENDING;
		bool firstProcessed = false, retryProcessed = false;
		TEST_CHECK(loader.AddWorkItem(new Loader(stage), new Processor(stage, firstProcessed), &failed, nullptr) == S_OK);
		loader.WaitForAllItems();
		TEST_CHECK(loader.GetItemsLeft() == 0);
		// Submit the retry only after the failing request has retired.
		TEST_CHECK(loader.AddWorkItem(new Loader(0), new Processor(0, retryProcessed), &recovered, nullptr) == S_OK);
		loader.WaitForAllItems();
		TEST_CHECK(loader.GetItemsLeft() == 0);
		loader.Stop();
		TEST_CHECK(!firstProcessed && failed == E_OUTOFMEMORY);
		TEST_CHECK(retryProcessed && recovered == S_OK);
	}

	void TestMeshAllocationFailure()
	{
		struct Queue : ChunkVertexBuilderManager
		{
			DWORD WorkerId() { return GetThreadId(m_chunk_build_thread.native_handle()); }
		} queue;
		RenderDeviceNull device;
		auto* previous = CGlobals::GetRenderDevice();
		CGlobals::SetRenderDevice(&device);
		LightingTestWorld world;
		world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		world.SetBlockId(8, 8, 8, 1);
		RenderableChunk mesh;
		mesh.ReuseChunk(&world.region, CalcPackedChunkID(8, 8, 8));
		queue.StartChunkBuildThread(&world);
		auto build = [&] {
			TEST_CHECK(queue.AddChunk(&mesh));
			auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			while (queue.GetPendingChunksCount() && std::chrono::steady_clock::now() < end)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			TEST_CHECK(queue.GetPendingChunksCount() == 0);
		};
		build();
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(mesh.HasRenderableMesh() && mesh.GetTotalFaceCount() == 6);
		mesh.GetChunk()->SetDirty(true);
		failMeshWorker = queue.WorkerId();
		TEST_CHECK(failMeshWorker != 0);
		build();
		TEST_CHECK(failMeshWorker.exchange(0) == 0);
		TEST_CHECK(!queue.GetPendingUploadChunksCount() && mesh.IsReadyOrEmpty());
		TEST_CHECK(mesh.HasRenderableMesh() && mesh.GetTotalFaceCount() == 6);
		TEST_CHECK(mesh.ShouldRebuildRenderBuffer(&world));
		build();
		TEST_CHECK(queue.GetPendingUploadChunksCount() == 1);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(mesh.HasRenderableMesh() && mesh.GetTotalFaceCount() == 6);
		queue.Cleanup();
		CGlobals::SetRenderDevice(previous);
	}
#endif

	void TestRegionWriterDuringMeshBuild()
	{
		LightingTestWorld world;
		auto& region = world.region;
		auto& lock = world.GetReadWriteLock();
		world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		RenderableChunk mesh;
		for (bool clear : {false, true})
		{
			mesh.ReuseChunk(&region, CalcPackedChunkID(1, 1, 1));
			world.SetBlockId(1, 1, 1, 1);
			mesh.SetChunkBuildState(RenderableChunk::ChunkBuild_Rebuilding);
			int yields = 0;
			std::atomic<bool> reading{false};
			std::thread worker([&] {
				Scoped_ReadLock<BlockReadWriteLock> read(lock);
				reading = true;
				while (!lock.HasWaitingWriters()) std::this_thread::yield();
				mesh.RebuildRenderBufferToMemory(&read, &yields);
			});
			while (!reading) std::this_thread::yield();
			{
				Scoped_WriteLock<BlockReadWriteLock> writer(lock);
				if (clear)
				{
					region.DeleteAllBlocks();
					TEST_CHECK(region.LastClearSucceeded());
				}
				else
				{
					region.SetLocked(true);
					TEST_CHECK(region.IsRegionWriteOwner());
					region.LoadBlockAsync(2, 1, 1, 1, 0);
					region.SetLocked(false);
				}
			}
			worker.join();
			TEST_CHECK(yields == 1 && mesh.IsDirty());
			mesh.SetChunkBuildState(RenderableChunk::ChunkBuild_Ready);
		}
		// An empty build still carries a source generation until upload.
		mesh.SetChunkBuildState(RenderableChunk::ChunkBuild_Rebuilding);
		mesh.RebuildRenderBufferToMemory(nullptr, nullptr);
		TEST_CHECK(!mesh.IsDirty());
		region.DeleteAllBlocks();
		mesh.UploadFromMemoryToDeviceBuffer();
		TEST_CHECK(mesh.IsDirty());
		mesh.SetChunkBuildState(RenderableChunk::ChunkBuild_Ready);
	}

#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
	void TestWindowsClockAffinity()
	{
		DWORD_PTR processMask = 0, systemMask = 0;
		TEST_CHECK(GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask));
		// Exclude the first allowed CPU. A single-CPU process can still check time.
		const DWORD_PTR subset = processMask & (processMask - 1);
		auto checkClock = [subset](auto readUS, auto readMS) {
			const HANDLE thread = GetCurrentThread();
			const DWORD_PTR original = subset ? SetThreadAffinityMask(thread, subset) : 0;
			if (subset && !original)
				return false;

			const auto start = readUS();
			auto previous = start;
			bool monotonic = true;
			for (int i = 0; i < 1024; ++i)
			{
				const auto ms = readMS();
				const auto now = readUS();
				monotonic &= now >= previous && previous / 1000 <= ms && ms <= now / 1000;
				previous = now;
			}
			// Restoring the original mask returns the mask left by the clock.
			const bool preserved = !subset || SetThreadAffinityMask(thread, original) == subset;
			return preserved && monotonic && previous > start;
		};
		TEST_CHECK(checkClock(ParaEngine::GetTimeUS, ParaEngine::GetTimeMS));
		TEST_CHECK(checkClock(CParaUtils::GetTimeUS, CParaUtils::GetTimeMS));
	}

	void TestDownloadFileWork()
	{
		namespace Work = DownloadFileWork;
		const char* setting = std::getenv("PE_DOWNLOAD_IO_UNLOCK");
		const bool enabled = !setting || setting[0] != '0';
		TEST_CHECK(Work::Enabled() == enabled);
		BlockReadWriteLock lock;
		Work::Guard guard(lock);
		auto checkHeld = [&](bool disk = true) {
			Work::DiskCall call(disk);
			TEST_CHECK(guard.locked() && lock.IsCurrentThreadHasWriterLock());
		};
		{
			Work::Message outside(true);
			checkHeld();
		}
		{
			Work::Frame frame(guard);
			checkHeld();
			{
				Work::Message download(true);
				CParaFile file, other;
				TEST_CHECK(!Work::OpenTarget::Matches(&file));
				Work::OpenTarget target(&file);
				TEST_CHECK(Work::OpenTarget::Matches(&file) && !Work::OpenTarget::Matches(&other));
				{
					Work::OpenTarget nested(&other);
					TEST_CHECK(!Work::OpenTarget::Matches(&file) && Work::OpenTarget::Matches(&other));
				}
				TEST_CHECK(Work::OpenTarget::Matches(&file));
				checkHeld(false);
				{
					Work::Message nested(false);
					TEST_CHECK(!Work::OpenTarget::Matches(&file));
					checkHeld();
				}
				{
					Scoped_ReadLock<BlockReadWriteLock> read(lock);
					TEST_CHECK(!lock.CanYieldFrameWrite());
					checkHeld();
				}
				{
					Work::Guard recursive(lock);
					TEST_CHECK(!lock.CanYieldFrameWrite());
					checkHeld();
					TEST_CHECK(lock.GetWritelockRecursiveDepth() == 2);
				}
				bool isolated = false;
				std::thread foreign([&] {
					Work::Message message(true);
					Work::DiskCall call;
					isolated = !Work::Current() && !lock.CanYieldFrameWrite() && lock.HasWriterLock();
				});
				foreign.join();
				TEST_CHECK(isolated && lock.CanYieldFrameWrite());

				// A failed native operation must reacquire the frame lock before
				// the next script instruction, even when another writer used it.
				struct DiskError {};
				bool acquired = false;
				try
				{
					Work::DiskCall call;
					TEST_CHECK(guard.locked() == !enabled);
					std::thread writer([&] {
						Work::Guard attempt(lock, std::try_to_lock);
						acquired = attempt.locked();
					});
					writer.join();
					throw DiskError{};
				}
				catch (const DiskError&)
				{
					TEST_CHECK(acquired == enabled);
					TEST_CHECK(guard.locked() && lock.CanYieldFrameWrite());
				}
			}
			checkHeld();
			if (DeviceWork::TraceEnabled())
			{
				TEST_CHECK(frame.calls == 1 && frame.yields == (enabled ? 1u : 0u));
				TEST_CHECK(frame.unlockedUs == (enabled ? frame.fileUs : 0));
			}
		}
		TEST_CHECK(!Work::Current() && lock.CanYieldFrameWrite());
	}
#endif

	void TestChunkUploadQueue()
	{
		// Publish empty meshes in a fixed order without a worker or GPU.
		struct Queue : ChunkVertexBuilderManager
		{
			void Publish(RenderableChunk& chunk)
			{
				chunk.SetChunkBuildState(RenderableChunk::ChunkBuild_RequestBufferUpload);
				m_pendingUploadChunks.push_back(&chunk);
			}
			void HoldBuild(RenderableChunk& chunk)
			{
				chunk.SetChunkBuildState(RenderableChunk::ChunkBuild_Rebuilding);
				m_pendingChunks.push_back(&chunk);
			}
			void FinishBuild()
			{
				Publish(*m_pendingChunks.back());
				m_pendingChunks.pop_back();
			}
		};
		LightingTestWorld world;
		RenderableChunk chunks[4];
		Queue queue;
		queue.SetMaxChunksToUploadPerTick(1);
		for (int i = 0; i < 4; ++i)
		{
			auto& chunk = chunks[i];
			chunk.ReuseChunk(&world.region, PackChunkIndex(i == 3 ? 6 : i, 0, 0));
			chunk.SetChunkDirty(false);
			chunk.SetChunkViewDistance(1);
			chunk.IsDirtyByBlockChange(i == 1 || i == 3);
			queue.Publish(chunk);
		}

		// One retirement per tick, edits first, FIFO within both groups.
		int remaining = 4;
		for (int i : {1, 3, 0, 2})
		{
			TEST_CHECK(chunks[i].GetChunkBuildState() == RenderableChunk::ChunkBuild_RequestBufferUpload);
			queue.UploadPendingChunksToDevice();
			TEST_CHECK(queue.LastUploadCount() == 1 && queue.LastUploadBytes() == 0);
			--remaining;
			TEST_CHECK(queue.GetPendingUploadChunksCount() == remaining);
			TEST_CHECK(chunks[i].GetChunkBuildState() == RenderableChunk::ChunkBuild_Ready);
		}
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(queue.LastUploadCount() == 0);

		// Edit 1 waits on build 2. Its neighbor 0 must wait too, even
		// though it was published first. An unrelated mesh can still retire.
		chunks[3].IsDirtyByBlockChange(false);
		queue.HoldBuild(chunks[2]);
		queue.Publish(chunks[0]);
		queue.Publish(chunks[1]);
		queue.Publish(chunks[3]);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(chunks[3].GetChunkBuildState() == RenderableChunk::ChunkBuild_Ready);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(queue.LastUploadCount() == 0 && queue.GetPendingUploadChunksCount() == 2);
		queue.FinishBuild();
		queue.SetMaxChunksToUploadPerTick(3);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(queue.LastUploadCount() == 3);
		TEST_CHECK(queue.GetPendingChunksCount() == 0 && queue.GetPendingUploadChunksCount() == 0);
		for (auto& chunk : chunks)
			TEST_CHECK(chunk.GetChunkBuildState() == RenderableChunk::ChunkBuild_Ready);
	}

	void TestBlockModelEditsDuringMeshUpload()
	{
		RenderDeviceNull device;
		auto* previous = CGlobals::GetRenderDevice();
		CGlobals::SetRenderDevice(&device);
		struct World : LightingTestWorld
		{
			int faces = 0;
			void AddRenderTask(BlockRenderTask* task) override
			{
				if (task->GetVertexBuffer()) faces += task->GetPrimitiveCount() / 2;
			}
		} world;
		world.SetGroupByChunkBeforeTexture(true);
		world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		world.RegisterTemplate(254, BlockTemplate::batt_obstruction | BlockTemplate::batt_onload, 0);
		world.SetBlockId(8, 8, 8, 1);
		RenderableChunk mesh;
		mesh.ReuseChunk(&world.region, CalcPackedChunkID(8, 8, 8));
		// Step the worker manually so each edit lands between build and upload.
		struct Queue : ChunkVertexBuilderManager
		{
			Queue() { m_bChunkThreadStarted = true; }
		} queue;
		auto build = [&] {
			Scoped_ReadLock<BlockReadWriteLock> read(world.GetReadWriteLock());
			TEST_CHECK(queue.AddChunk(&mesh));
			TEST_CHECK(queue.ProcessOneChunk(read) == 1);
		};
		auto visibleFaces = [&] {
			world.faces = 0;
			Vector3 offset(0, 0, 0);
			mesh.FillRenderQueue(&world, offset, 0);
			return world.faces;
		};
		build();
		TEST_CHECK(!mesh.HasRenderableMesh());
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(visibleFaces() == 6);

		// A second cube makes a premature upload distinguishable from the old floor.
		world.SetBlockId(10, 8, 8, 1);
		build();
		TEST_CHECK(!mesh.IsReadyOrEmpty() && mesh.HasRenderableMesh());
		world.SetBlockId(8, 9, 8, 254);
		const auto revision = world.region.DistantRevision(8, 8);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(visibleFaces() == 6 && mesh.ShouldRebuildRenderBuffer(&world, false, true));
		TEST_CHECK(world.region.DistantRevision(8, 8) == revision);
		// Supersede the retry too. The complete two-cube snapshot must
		// reach the screen while the third cube still needs a rebuild.
		world.SetBlockId(8, 9, 8, 0);
		build();
		world.SetBlockId(12, 8, 8, 1);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(visibleFaces() == 12 && mesh.ShouldRebuildRenderBuffer(&world, false, true));
		// Another section of the same distant patch cannot starve this one.
		build();
		world.SetBlockId(40, 9, 8, 254);
		TEST_CHECK(mesh.GetChunk() && !mesh.GetChunk()->IsDirty());
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(visibleFaces() == 18);
		TEST_CHECK(!mesh.ShouldRebuildRenderBuffer(&world));
		// Even a retry cannot publish geometry after the region is cleared.
		build();
		world.SetBlockId(12, 8, 8, 0);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(visibleFaces() == 18 && mesh.ShouldRebuildRenderBuffer(&world));
		build();
		world.region.DeleteAllBlocks();
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(!mesh.HasRenderableMesh() && visibleFaces() == 0);

		// The only instance of this template is at section-local index zero.
		// A refresh must invalidate its in-flight mesh before the first upload.
		world.SetBlockId(16, 16, 16, 1);
		mesh.ReuseChunk(&world.region, CalcPackedChunkID(16, 16, 16));
		build();
		auto* corner = mesh.GetChunk();
		TEST_CHECK(corner && !corner->IsDirty());
		const auto beforeRefresh = corner->MeshRevision();
		world.region.SetChunksDirtyByBlockTemplate(1);
		TEST_CHECK(corner->IsDirty() && corner->MeshRevision() != beforeRefresh);
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(!mesh.HasRenderableMesh() && mesh.ShouldRebuildRenderBuffer(&world));
		build();
		queue.UploadPendingChunksToDevice();
		TEST_CHECK(visibleFaces() == 6 && !mesh.ShouldRebuildRenderBuffer(&world));
		CGlobals::SetRenderDevice(previous);
	}

	void TestForwardBlockLighting()
	{
		LightingTestWorld world;
		world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		world.SetBlockId(8, 8, 8, 1);
		static_cast<CBlockLightGridClient&>(world.GetLightGrid()).ProcessPendingLightCells(100000);
		RenderableChunk mesh;
		mesh.ReuseChunk(&world.region, CalcPackedChunkID(8, 8, 8));
		BlockGeneralTessellator tessellator(&world);
		for (auto level : {BLOCK_RENDER_FIXED_FUNCTION, BLOCK_RENDER_FAST_SHADER})
		{
			world.SetBlockRenderMethod(level);
			TEST_CHECK(world.GetBlockRenderMethod() == level);
			TEST_CHECK(mesh.GetShaderID() == BLOCK_RENDER_FAST_SHADER);
			BlockVertexCompressed* vertices = nullptr;
			const int faces = tessellator.TessellateBlock(world.GetChunk(8, 8, 8), CalcPackedBlockID(8, 8, 8),
				static_cast<BlockRenderMethod>(mesh.GetShaderID()), &vertices);
			int top = 0;
			for (int i = 0; i < faces * 4; ++i)
			{
				if (vertices[i].normal[1] < 0.5f) continue;
				// Full sky light (15 << 4) must never create a second, artificial torch.
				TEST_CHECK(((vertices[i].color >> 16) & 255) == 240);
				TEST_CHECK(((vertices[i].color >> 8) & 255) == 0);
				++top;
			}
			TEST_CHECK(top == 4);
		}
		world.SetBlockRenderMethod(BLOCK_RENDER_FANCY_SHADER);
		mesh.SetShaderID(BLOCK_RENDER_FIXED_FUNCTION);
		TEST_CHECK(mesh.GetShaderID() == BLOCK_RENDER_FAST_SHADER);
		mesh.SetShaderID(-1);
		TEST_CHECK(mesh.GetShaderID() == BLOCK_RENDER_FANCY_SHADER);
	}

	void TestWaterFacesAgainstFoliage()
	{
		LightingTestWorld world;
		constexpr uint32_t cube = BlockTemplate::batt_cubeModel | BlockTemplate::batt_transparent;
		world.RegisterTemplate(76, cube | BlockTemplate::batt_liquid | BlockTemplate::batt_blendedTexture, 8);
		world.RegisterTemplate(85, cube | BlockTemplate::batt_solid | BlockTemplate::batt_alphaTestTexture, 31);
		world.RegisterTemplate(95, cube | BlockTemplate::batt_alphaTestTexture | BlockTemplate::batt_blendedTexture, 0);
		world.SetBlockId(8, 8, 8, 76);
		BlockGeneralTessellator mesh(&world);
		auto faces = [&]() {
			BlockVertexCompressed* vertices = nullptr;
			return mesh.TessellateBlock(world.GetChunk(8, 8, 8), CalcPackedBlockID(8, 8, 8), BLOCK_RENDER_FANCY_SHADER, &vertices);
		};
		TEST_CHECK(faces() == 6);
		world.SetBlockId(9, 8, 8, 85);
		TEST_CHECK(faces() == 5); // no water wall against the leaves
		world.SetBlockId(8, 7, 8, 85);
		TEST_CHECK(faces() == 4); // no water underside covering the leaves
		world.SetBlockId(9, 8, 8, 95);
		TEST_CHECK(faces() == 5); // glass still bounds the water
		world.SetBlockId(8, 9, 8, 85);
		TEST_CHECK(faces() == 5); // exposed surface beneath an overhang
	}

	void TestSparseSkyLight()
	{
		size_t referenceSeeds = 0, referenceSections = 0;
		uint64_t referenceVisits = 0;
		// The first pair aligns section boundaries. The second leaves precisely 256 and 9,000 air cells.
		for (int roof : {8, 9000, 1, 8745})
		{
			LightingTestWorld world;
			auto& grid = static_cast<CBlockLightGridClient&>(world.GetLightGrid());
			auto* stone = world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
			auto* torch = world.RegisterTemplate(2, BlockTemplate::batt_light | BlockTemplate::batt_transparent, 0);
			torch->SetTorchLight(15);
			torch->SetLightOpacity(1);
			world.SetBlockId(24, -256, 24, 1);
			grid.ProcessPendingLightCells(100000);
			Uint16x3 sample(24, -255, 24);
			uint8_t light[2] = {};
			grid.GetBrightness(sample, light, 1, 2);
			TEST_CHECK(light[1] == 15);
			PickResult picked{};
			TEST_CHECK(world.Pick(BlockCommon::ConvertToRealPosition(24, -254, 24), Vector3(0, -1, 0), 10, picked) && picked.BlockY == -256);
			auto before = grid.GetLightCellsVisited();
			world.SetBlockId(24, roof, 24, 1);
			TEST_CHECK(world.Pick(BlockCommon::ConvertToRealPosition(24, roof + 2, 24), Vector3(0, -1, 0), 10, picked) && picked.BlockY == roof);
			auto seeds = grid.GetPendingLightCellCount();
			TEST_CHECK(seeds > 0 && seeds < 64);
			grid.ProcessPendingLightCells(100000);
			grid.GetBrightness(sample, light, 1, 2);
			TEST_CHECK(light[1] == 14);
			auto sections = world.region.GetColumnSections(1, 1);
			for (int y : sections) TEST_CHECK(y <= -14 || y >= BlockConfig::SectionY(roof) - 2);
			auto count = BlockChunk::GetTotalChunksInMemory();
			for (int y = -220; y < roof - 20; y += 16)
			{
				Uint16x3 air(24, y, 24);
				grid.GetBrightness(air, light, 1, 2);
				TEST_CHECK(light[1] == 14);
			}
			TEST_CHECK(BlockChunk::GetTotalChunksInMemory() == count);
			std::printf("roof Y %d: %zu seeds, %llu light queue visits, %zu stored sections in column\n", roof, seeds,
				static_cast<unsigned long long>(grid.GetLightCellsVisited() - before), sections.size());
			const auto visits = grid.GetLightCellsVisited() - before;
			TEST_CHECK(visits < 128 && sections.size() <= 6);
			if (roof == 9000)
			{
				world.CheckUnloadedRoof();
				TEST_CHECK(seeds == referenceSeeds);
				TEST_CHECK(visits == referenceVisits);
				TEST_CHECK(sections.size() == referenceSections);
			}
			referenceSeeds = seeds;
			referenceVisits = visits;
			referenceSections = sections.size();
			world.SetBlockId(24, roof, 24, 0);
			grid.ProcessPendingLightCells(100000);
			grid.GetBrightness(sample, light, 1, 2);
			TEST_CHECK(light[1] == 15);
			auto* glass = world.RegisterTemplate(3, BlockTemplate::batt_transparent, 0);
			glass->SetLightOpacity(1);
			auto* water = world.RegisterTemplate(4, BlockTemplate::batt_liquid, 0);
			water->SetLightOpacity(3);
			world.SetBlockId(24, roof, 24, 3);
			grid.ProcessPendingLightCells(100000);
			grid.GetBrightness(sample, light, 1, 2);
			TEST_CHECK(light[1] == 15);
			world.SetBlockId(24, roof, 24, 4);
			grid.ProcessPendingLightCells(100000);
			grid.GetBrightness(sample, light, 1, 2);
			TEST_CHECK(light[1] == 14);
			world.SetBlockId(24, -241, 24, 2);
			world.SetBlockId(26, -239, 24, 2);
			grid.ProcessPendingLightCells(100000);
			Uint16x3 seam(24, -240, 24);
			grid.GetBrightness(seam, light, 1, 2);
			TEST_CHECK(light[0] == 14);
			world.SetBlockId(24, -241, 24, 0);
			grid.ProcessPendingLightCells(100000);
			grid.GetBrightness(seam, light, 1, 2);
			TEST_CHECK(light[0] == 12);
			if (roof == 9000)
			{
				// Tessellation batches both channels across signed and partial sections.
				world.SetBlockId(31, -1, 31, 2);
				grid.ProcessPendingLightCells(100000);
				for (int level : {-256, -241, -1, 0, 9000, 9001})
				{
					Uint16x3 center(31, level, 31);
					uint8_t batch[81], single[3];
					grid.GetBrightness(center, batch, 27, 3);
					for (int i = 0; i < 27; ++i)
					{
						Uint16x3 neighbor = center + BlockCommon::NeighborOfsTable[i];
						grid.GetBrightness(neighbor, single, 1, 3);
						for (int channel = 0; channel < 3; ++channel)
							TEST_CHECK(batch[27 * channel + i] == single[channel]);
					}
				}
			}
		}
	}

	void TestSavedSectionValidity()
	{
		const auto file = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("block-light-%%%%-%%%%.raw");
		LightingTestWorld world;
		world.SaveLightMap(true);
		auto& grid = static_cast<CBlockLightGridClient&>(world.GetLightGrid());
		world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		grid.SetColumnPreloaded(1, 1);
		world.SetBlockId(24, -256, 24, 1);
		world.SetBlockId(24, 9000, 24, 1);
		grid.ProcessPendingLightCells(100000);
		world.region.SaveToFile(file.generic_string().c_str());
		{
			LightingTestWorld loaded;
			loaded.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
			BlockRegion::LoadFromFile_s(&loaded.region, file.generic_string().c_str());
			loaded.region.OnLoadWorldFinished();
			auto& warm = static_cast<CBlockLightGridClient&>(loaded.GetLightGrid());
			TEST_CHECK(warm.IsChunkColumnLoaded(1, 1));
			TEST_CHECK(warm.GetPendingLightCellCount() == 0);
		}
		world.SetBlockId(24, 8999, 24, 1);
		TEST_CHECK(grid.IsSectionLightPending(1, 562, 1));
		TEST_CHECK(!grid.IsSectionLightPending(1, -16, 1));
		world.region.SaveToFile(file.generic_string().c_str());
		LightingTestWorld restored;
		restored.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		BlockRegion::LoadFromFile_s(&restored.region, file.generic_string().c_str());
		restored.region.OnLoadWorldFinished();
		TEST_CHECK(restored.GetBlockTemplateIdByIdx(24, 8999, 24) == 1);
		TEST_CHECK(!restored.region.GetChunk(CalcPackedChunkID(24, 8999, 24), false)->IsLightingInitialized());
		TEST_CHECK(!restored.GetLightGrid().IsChunkColumnLoaded(1, 1));
		world.GetLightGrid().SetSkyHeight(-255);
		uint8_t light[2]{};
		Uint16x3 shadow(24, -255, 24);
		grid.GetBrightness(shadow, light, 1, 2);
		TEST_CHECK(grid.GetSkyHeight() == -255 && light[1] == 15);
		CBlockWorld::SetLegacyHeightSession_s(&world, true);
		world.SetBlockId(30, -256, 30, 1);
		world.SetBlockId(30, 9000, 30, 1);
		TEST_CHECK(!world.region.GetBlock(30, -256, 30) && !world.region.GetBlock(30, 9000, 30));
		world.SetBlockId(30, 255, 30, 1);
		TEST_CHECK(world.GetBlockId(30, 255, 30) == 1);
		boost::filesystem::remove(file);
	}

	void TestFrameDrawStatistics()
	{
		auto& settings = CGlobals::GetSettings();
		RenderDevice::ClearAllPerfCount();
		RenderDevice::RecordDraw(EPrimitiveType::LINELIST, 20);
		RenderDevice::RecordDraw(EPrimitiveType::POINTLIST, 8);
		RenderDevice::RecordDraw(EPrimitiveType::TRIANGLESTRIP, 2);
		RenderDevice::RecordDraw(EPrimitiveType::TRIANGLEFAN, 5);
		RenderDevice::RecordDraw(EPrimitiveType::TRIANGLELIST, 10, 3);
		RenderDevice::PublishFramePerfCounts();
		TEST_CHECK(settings.GetDrawCallCount() == 5);
		TEST_CHECK(settings.GetTriangleCount() == 37);

		// Scripts reading during the next frame still see the completed frame.
		RenderDevice::ClearAllPerfCount();
		TEST_CHECK(settings.GetDrawCallCount() == 5);
		TEST_CHECK(settings.GetTriangleCount() == 37);
		RenderDevice::PublishFramePerfCounts();
		TEST_CHECK(settings.GetDrawCallCount() == 0);
		TEST_CHECK(settings.GetTriangleCount() == 0);
	}

	void TestLowEndAndSkinningCaps()
	{
#ifdef PE_TEST_WEBGPU_CAPS
		// A CPU adapter can have an ordinary name. Check the production
		// device caps without initializing a live surface or a WebGPU driver.
		for (bool software : { false, true })
		{
			WebGPUDispatch dispatch{};
			RenderDeviceWebGPU device(dispatch, nullptr, nullptr, nullptr, nullptr, nullptr,
				WGPUTextureFormat_BGRA8Unorm, false, false, "Test Adapter", software);
			TEST_CHECK(device.GetCaps().isSoftwareAdapter == software);
			TEST_CHECK(device.GetCaps().IsLowEndDevice() == software);
		}
#endif
		// 1. DirectX 9-class feature levels (9_1, 9_2, 9_3)
		for (uint32_t fl : { 0x9100u, 0x9200u, 0x9300u })
		{
			RHIDeviceCaps caps{};
			caps.backend = ERHIBackend::D3D11;
			caps.featureLevel = fl;
			caps.maxSimultaneousRTs = (fl == 0x9300u) ? 4u : 1u;
			caps.supportsDepthTextures = false;
			caps.supportsInstancing = (fl == 0x9300u);
			caps.supports32BitIndices = (fl != 0x9100u);
			caps.maxVertexUniformVectors = 256;

			TEST_CHECK(caps.GetShaderModelMajor() == 2);
			TEST_CHECK(caps.IsDX9ClassDevice());
			TEST_CHECK(caps.IsLowEndDevice());
		}

		// 2. Software rasterizer adapter (e.g., WARP / SwiftShader fallback)
		{
			RHIDeviceCaps warpCaps{};
			warpCaps.backend = ERHIBackend::D3D12;
			warpCaps.featureLevel = 0xB000u;
			warpCaps.maxSimultaneousRTs = 8;
			warpCaps.supportsDepthTextures = true;
			warpCaps.supportsOcclusionQuery = true;
			warpCaps.supportsInstancing = true;
			warpCaps.isSoftwareAdapter = true;
			warpCaps.maxVertexUniformVectors = 4096;

			// WARP is still low-end even after passing the D3D12 SM6 gate.
			TEST_CHECK(warpCaps.GetShaderModelMajor() == 6);
			TEST_CHECK(!warpCaps.IsDX9ClassDevice());
			TEST_CHECK(warpCaps.IsLowEndDevice());
			warpCaps.backend = ERHIBackend::D3D11;
			TEST_CHECK(warpCaps.GetShaderModelMajor() == 5);
			TEST_CHECK(warpCaps.IsLowEndDevice());
		}

		// 3. Mobile GLES2 / constrained uniform budget (< 192 vec4 uniforms)
		{
			RHIDeviceCaps gles2Caps{};
			gles2Caps.backend = ERHIBackend::OpenGL;
			gles2Caps.featureLevel = 200u;
			gles2Caps.maxSimultaneousRTs = 1;
			gles2Caps.supportsDepthTextures = false;
			gles2Caps.maxVertexUniformVectors = 128;

			TEST_CHECK(gles2Caps.GetShaderModelMajor() == 2);
			TEST_CHECK(gles2Caps.IsDX9ClassDevice());
			TEST_CHECK(gles2Caps.IsLowEndDevice());
			TEST_CHECK(gles2Caps.GetMaxGpuSkinningBones() == 0);
		}

		// 4. Modern SM5 desktop GPU
		{
			RHIDeviceCaps modernCaps{};
			modernCaps.backend = ERHIBackend::D3D11;
			modernCaps.featureLevel = 0xB000u;
			modernCaps.maxSimultaneousRTs = 8;
			modernCaps.supportsDepthTextures = true;
			modernCaps.supportsOcclusionQuery = true;
			modernCaps.supportsInstancing = true;
			modernCaps.supports32BitIndices = true;
			modernCaps.maxVertexUniformVectors = 4096;

			TEST_CHECK(modernCaps.GetShaderModelMajor() == 5);
			TEST_CHECK(!modernCaps.IsDX9ClassDevice());
			TEST_CHECK(!modernCaps.IsLowEndDevice());
			TEST_CHECK(modernCaps.GetMaxGpuSkinningBones() == 58);
		}

		// 5. GPU skinning vertex struct byte strides match VertexDeclaration & HLSL
		TEST_CHECK(sizeof(mesh_vertex_normal_skinned) == 40);
		TEST_CHECK(sizeof(bmax_vertex_skinned) == 36);
	}

	void TestBlockChunkVisibilityGraph()
	{
		BlockTemplate solidStone(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel | BlockTemplate::batt_obstruction, 0);
		BlockTemplate clearGlass(2, BlockTemplate::batt_transparent | BlockTemplate::batt_cubeModel, 0);

		// 1. Empty chunk: all 15 face pairs mutually visible, 0 opaque layers
		{
			BlockChunk chunk(0, nullptr);
			chunk.UpdateVisibilityGraph();
			const auto earlyLayers = chunk.GetOpaqueLayerMask();
			const uint16_t vis = chunk.GetVisibilityGraph();
			TEST_CHECK(chunk.GetOpaqueLayerMask() == earlyLayers);
			TEST_CHECK(vis == BlockChunk::kVisGraphAllConnected);
			TEST_CHECK(chunk.GetOpaqueLayerMask() == 0);

			int minY = -1, maxY = -1;
			TEST_CHECK(!BlockChunk::GetBestOpaqueLayerSpan(0, minY, maxY));

			for (int a = 0; a < 6; ++a)
			{
				for (int b = a + 1; b < 6; ++b)
				{
					TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, a, b));
				}
			}
		}

		// 2. Fully solid 16x16x16 chunk: 0 face pairs visible, kVisGraphFullyOpaque set, 16 opaque layers
		{
			BlockChunk chunk(0, nullptr);
			for (uint16_t x = 0; x < 16; ++x)
			{
				for (uint16_t y = 0; y < 16; ++y)
				{
					for (uint16_t z = 0; z < 16; ++z)
					{
						chunk.SetBlockTemplate(CalcPackedBlockID(x, y, z), &solidStone);
					}
				}
			}
			chunk.UpdateVisibilityGraph();
			const auto earlyLayers = chunk.GetOpaqueLayerMask();
			const uint16_t vis = chunk.GetVisibilityGraph();
			TEST_CHECK(chunk.GetOpaqueLayerMask() == earlyLayers);
			TEST_CHECK(vis == BlockChunk::kVisGraphFullyOpaque);
			TEST_CHECK(chunk.GetOpaqueLayerMask() == 0xFFFFu);

			int minY = -1, maxY = -1;
			TEST_CHECK(BlockChunk::GetBestOpaqueLayerSpan(chunk.GetOpaqueLayerMask(), minY, maxY));
			TEST_CHECK(minY == 0 && maxY == 15);

			for (int a = 0; a < 6; ++a)
			{
				for (int b = a + 1; b < 6; ++b)
				{
					TEST_CHECK(!BlockChunk::CanTraverseVisGraph(vis, a, b));
				}
			}
		}

		// 3. Horizontal solid slab at y = 6..8 (3 layers): blocks top<->bottom, preserves lateral visibility
		{
			BlockChunk chunk(0, nullptr);
			for (uint16_t y = 6; y <= 8; ++y)
			{
				for (uint16_t x = 0; x < 16; ++x)
				{
					for (uint16_t z = 0; z < 16; ++z)
					{
						chunk.SetBlockTemplate(CalcPackedBlockID(x, y, z), &solidStone);
					}
				}
			}
			chunk.UpdateVisibilityGraph();
			const auto earlyLayers = chunk.GetOpaqueLayerMask();
			const uint16_t vis = chunk.GetVisibilityGraph();
			TEST_CHECK(chunk.GetOpaqueLayerMask() == earlyLayers);
			const uint16_t layers = chunk.GetOpaqueLayerMask();
			TEST_CHECK(layers == ((1u << 6) | (1u << 7) | (1u << 8)));

			int minY = -1, maxY = -1;
			TEST_CHECK(BlockChunk::GetBestOpaqueLayerSpan(layers, minY, maxY));
			TEST_CHECK(minY == 6 && maxY == 8);

			TEST_CHECK(!BlockChunk::CanTraverseVisGraph(vis, BlockDirection::top, BlockDirection::bottom));
			TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, BlockDirection::left, BlockDirection::right));
			TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, BlockDirection::front, BlockDirection::back));
			TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, BlockDirection::top, BlockDirection::left));
			TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, BlockDirection::bottom, BlockDirection::right));
		}

		// 4. L-shaped cave tunnel inside a solid chunk:
		//    cx == 0 is BlockDirection::right (-X face), cy == 15 is BlockDirection::top (+Y face).
		{
			BlockChunk chunk(0, nullptr);
			for (uint16_t x = 0; x < 16; ++x)
			{
				for (uint16_t y = 0; y < 16; ++y)
				{
					for (uint16_t z = 0; z < 16; ++z)
					{
						const bool isTunnel = (y == 8 && z == 8 && x <= 8) || (x == 8 && z == 8 && y >= 8);
						if (!isTunnel)
							chunk.SetBlockTemplate(CalcPackedBlockID(x, y, z), &solidStone);
					}
				}
			}

			chunk.UpdateVisibilityGraph();
			const auto earlyLayers = chunk.GetOpaqueLayerMask();
			const uint16_t vis = chunk.GetVisibilityGraph();
			TEST_CHECK(chunk.GetOpaqueLayerMask() == earlyLayers);

			TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, BlockDirection::right, BlockDirection::top));
			TEST_CHECK(!BlockChunk::CanTraverseVisGraph(vis, BlockDirection::right, BlockDirection::left));
			TEST_CHECK(!BlockChunk::CanTraverseVisGraph(vis, BlockDirection::right, BlockDirection::bottom));
			TEST_CHECK(!BlockChunk::CanTraverseVisGraph(vis, BlockDirection::top, BlockDirection::bottom));
			TEST_CHECK(!BlockChunk::CanTraverseVisGraph(vis, BlockDirection::front, BlockDirection::back));
		}

		// 5. Transparent glass wall does NOT occlude visibility or opaque layer mask
		{
			BlockChunk chunk(0, nullptr);
			for (uint16_t x = 0; x < 16; ++x)
				for (uint16_t z = 0; z < 16; ++z)
					chunk.SetBlockTemplate(CalcPackedBlockID(x, 8, z), &clearGlass);

			chunk.UpdateVisibilityGraph();
			const auto earlyLayers = chunk.GetOpaqueLayerMask();
			const uint16_t vis = chunk.GetVisibilityGraph();
			TEST_CHECK(chunk.GetOpaqueLayerMask() == earlyLayers);
			TEST_CHECK(chunk.GetOpaqueLayerMask() == 0);
			TEST_CHECK(BlockChunk::CanTraverseVisGraph(vis, BlockDirection::top, BlockDirection::bottom));
		}
	}

	void TestSoftwareOcclusionBufferMode(bool zeroToOneClipZ)
	{
		CSoftwareOcclusionBuffer occluder;
		occluder.SetEnabled(true);
		TEST_CHECK(!occluder.IsFrameValid());

		Vector3 eye(0.0f, 5.0f, -20.0f);
		Vector3 at(0.0f, 5.0f, 0.0f);
		Vector3 up(0.0f, 1.0f, 0.0f);

		Matrix4 matView;
		ParaMatrixLookAtLH(&matView, &eye, &at, &up);
		Matrix4 matProj = BuildTestPerspectiveLH(3.14159265f * 0.4f, 16.0f / 9.0f, 0.5f, 500.0f, zeroToOneClipZ);
		Matrix4 matViewProj = matView * matProj;

		occluder.BeginFrame(matViewProj, eye, Vector3::ZERO, zeroToOneClipZ);
		TEST_CHECK(occluder.IsFrameValid());
		TEST_CHECK(occluder.GetOccluderCount() == 0);

		CShapeBox hiddenBehindWall(Vector3(-2.0f, 2.0f, 8.0f), Vector3(2.0f, 6.0f, 12.0f));
		// Empty buffer must never report occluded
		TEST_CHECK(!occluder.IsWorldAABBOccluded(hiddenBehindWall));

		// Rasterize opaque wall spanning [-10..10, 0..12, 0..2]
		CShapeBox wall(Vector3(-10.0f, 0.0f, 0.0f), Vector3(10.0f, 12.0f, 2.0f));
		occluder.RasterizeOccluderWorldAABB(wall.m_Min, wall.m_Max);
		TEST_CHECK(occluder.GetOccluderCount() == 1);
		occluder.FinalizeHierarchy();

		// 1. Completely behind wall -> occluded (both AABB and point-light sphere)
		TEST_CHECK(occluder.IsWorldAABBOccluded(hiddenBehindWall));
		TEST_CHECK(occluder.IsWorldSphereOccluded(Vector3(0.0f, 4.0f, 10.0f), 2.0f));

		// 2. Tower peeking above wall top (y up to 16 > wall y=12) -> visible (NOT occluded)
		CShapeBox tallTower(Vector3(-1.0f, 2.0f, 8.0f), Vector3(1.0f, 16.0f, 10.0f));
		TEST_CHECK(!occluder.IsWorldAABBOccluded(tallTower));

		// 3. Object in front of wall (z = -8..-5 < wall z=0) -> visible (NOT occluded)
		CShapeBox inFront(Vector3(-1.0f, 3.0f, -8.0f), Vector3(1.0f, 6.0f, -5.0f));
		TEST_CHECK(!occluder.IsWorldAABBOccluded(inFront));

		// 4. Box containing the camera -> visible (NOT occluded)
		CShapeBox aroundCamera(Vector3(-5.0f, 0.0f, -25.0f), Vector3(5.0f, 10.0f, -15.0f));
		TEST_CHECK(!occluder.IsWorldAABBOccluded(aroundCamera));

		// 5. Two adjacent 16x16x16 chunk walls sharing exact seam x = 0:
		//    Conservative interior rule must leave zero cracks along x = 0!
		occluder.BeginFrame(matViewProj, eye, Vector3::ZERO, zeroToOneClipZ);
		CShapeBox leftChunk(Vector3(-16.0f, 0.0f, 10.0f), Vector3(0.0f, 16.0f, 26.0f));
		CShapeBox rightChunk(Vector3(0.0f, 0.0f, 10.0f), Vector3(16.0f, 16.0f, 26.0f));
		occluder.RasterizeOccluderWorldAABB(leftChunk.m_Min, leftChunk.m_Max);
		occluder.RasterizeOccluderWorldAABB(rightChunk.m_Min, rightChunk.m_Max);
		occluder.FinalizeHierarchy();

		CShapeBox straddlingSeamBehind(Vector3(-3.0f, 3.0f, 32.0f), Vector3(3.0f, 9.0f, 36.0f));
		TEST_CHECK(occluder.IsWorldAABBOccluded(straddlingSeamBehind));

		occluder.Reset();
		TEST_CHECK(!occluder.IsFrameValid());
		TEST_CHECK(!occluder.IsWorldAABBOccluded(straddlingSeamBehind));
	}

	void TestCpuSkinning()
	{
		ParaXHeaderDef header{};
		header.IsAnimated = 4; // bone animation
		CParaXModel model(header);
		model.m_objNum.nBones = 2;
		model.bones = new Bone[2];
		for (int i = 0; i < 2; ++i)
		{
			Bone& bone = model.bones[i];
			bone.calc = true;
			bone.mat = Matrix4::IDENTITY;
			bone.mat._11 = bone.mat._33 = i ? -1.f : 1.f;
			bone.mrot = bone.mat;
			bone.mat._41 = i ? -3.f : 6.f;
		}
		ModelVertex vertices[6]{};
		for (auto& v : vertices)
		{
			v.pos = Vector3(0, 2, 0);
			v.normal = Vector3(1, 0, 0);
		}
		vertices[0].bones[0] = 255; // unweighted: no palette read
		vertices[1].weights[0] = 255;
		vertices[2].weights[3] = 255;
		vertices[2].bones[3] = 1;
		vertices[3].weights[0] = 85;
		vertices[3].weights[2] = 170;
		vertices[3].bones[2] = 1;
		vertices[4].weights[0] = 255;
		vertices[4].bones[0] = 2; // out of range: same fallback as GPU upload
		vertices[5].weights[0] = 85;
		vertices[5].weights[1] = 170;
		vertices[5].bones[1] = 1;
		uint16 indices[] = {0, 1, 2, 3, 4, 5};
		model.initVertices(6, vertices);
		model.initIndices(6, indices);
		model.geosets.emplace_back();
		model.geosets[0].SetVertexStart(0);
		ModelRenderPass pass{};
		pass.geoset = 0;
		pass.SetStartIndex(0);
		pass.indexCount = 6;
		pass.force_physics = true;
		model.passes.push_back(pass);

		Vector3* positions = nullptr;
		DWORD* triangles = nullptr;
		TEST_CHECK(model.ClonePhysicsMesh(nullptr, &positions, nullptr, &triangles) == S_OK);
		model.m_nCurrentFrameNumber = 1;
		TEST_CHECK(model.m_frame_number_vertices[0] != model.m_nCurrentFrameNumber);
		bmax_vertex output[6]{};
		model.FillBMaxVertices(pass, 0, 6, output);
		// The transparent sorter packs four indices and weights per vertex.
		// Simulate a dynamic vertex buffer that only holds one triangle.
		CFaceGroup group;
		group.m_bSkinningAni = true;
		for (int i = 0; i < 6; ++i)
		{
			vertices[i].texcoords = Vector2(float(i), 1);
			SoftwareSkinning::AppendFaceVertex(group, vertices[i], model.m_objNum.nBones);
		}
		CFaceGroupInstance face(&Matrix4::IDENTITY, &group);
		face.m_bones = model.bones;
		mesh_vertex_normal sorted[6]{};
		SoftwareSkinning::FillFaceVertices(face, 0, 3, sorted);
		SoftwareSkinning::FillFaceVertices(face, 3, 3, sorted + 3);
		const float x[] = {0, 6, -3, 0, 6, 0};
		const float nx[] = {1, 1, -1, -1.f / 3, 1, -1.f / 3};
		for (int i = 0; i < 6; ++i)
		{
			TEST_CHECK(positions && (positions[i] - Vector3(x[i], 2, 0)).length() < 1e-5f);
			TEST_CHECK((output[i].p - Vector3(x[i], 2, 0)).length() < 1e-5f);
			TEST_CHECK((output[i].n - Vector3(nx[i], 0, 0)).length() < 1e-5f);
			TEST_CHECK((sorted[i].p - output[i].p).length() < 1e-5f);
			TEST_CHECK((sorted[i].n - output[i].n).length() < 1e-5f);
			TEST_CHECK(sorted[i].uv.x == float(i));
		}
		delete[] positions;
		delete[] triangles;
	}

	void TestReflectionMeshRemap()
	{
		ParaXHeaderDef header{};
		CParaXModel model(header);
		model.SetRenderMethod(CParaXModel::SOFT_ANIM);
		ModelVertex vertices[8] = {};
		for (int i = 0; i < 8; ++i)
			vertices[i].pos = Vector3(float(i), 1.f, 2.f);
		uint16 indices[] = { 2, 0, 1, 1, 0, 3, 0, 1, 5 };
		model.initVertices(8, vertices);
		model.initIndices(9, indices);
		model.showGeosets = new bool[2]{ false, true };
		for (int i = 0; i < 2; ++i)
		{
			ModelGeoset geoset{};
			geoset.SetVertexStart(i * 4);
			model.geosets.push_back(geoset);
			ModelRenderPass pass{};
			pass.geoset = i;
			pass.SetStartIndex(0);
			pass.indexCount = 9;
			model.passes.push_back(pass);
		}

		PlayerReflectionMesh mesh;
		model.AppendReflectionMesh(Matrix4::IDENTITY, mesh);
		// Hidden vertices and the malformed final triangle must not be uploaded.
		TEST_CHECK(mesh.vertices.size() == 4);
		TEST_CHECK(mesh.indices == std::vector<uint32_t>({0, 1, 2, 2, 1, 3}));
		TEST_CHECK(mesh.materials.size() == 2);
		const float expected[] = {6, 4, 5, 5, 4, 7};
		for (size_t i = 0; i < 6; ++i)
			TEST_CHECK(i < mesh.indices.size() && mesh.indices[i] < mesh.vertices.size() &&
				mesh.vertices[mesh.indices[i]].x == expected[i]);

		// The same source indices in another attachment have a different transform.
		Matrix4 world = Matrix4::IDENTITY;
		world._41 = 10.f;
		model.AppendReflectionMesh(world, mesh);
		TEST_CHECK(mesh.vertices.size() == 8 && mesh.indices.size() == 12 && mesh.materials.size() == 4);
		for (size_t i = 0; i < 6; ++i)
			TEST_CHECK(i + 6 < mesh.indices.size() && mesh.indices[i + 6] < mesh.vertices.size() &&
				mesh.vertices[mesh.indices[i + 6]].x == expected[i] + 10.f);
		model.passes[1].blendmode = BM_ALPHA_BLEND;
		model.AppendReflectionMesh(world, mesh);
		TEST_CHECK(mesh.vertices.size() == 8 && mesh.indices.size() == 12 && mesh.materials.size() == 4);
	}

	void TestRigidBodyFastPathAndPsoStateHashCache()
	{
		// 1. All-rigid-body multi-pass ParaX model (like Bumi robot links: 100% weight on 1 bone per pass)
		{
			ParaXHeaderDef hdr{};
			hdr.IsAnimated = 1;
			CParaXModel rigidModel(hdr);
			rigidModel.animated = true;
			rigidModel.animBones = true;
			rigidModel.animGeometry = false;
			rigidModel.m_objNum.nBones = 26;
			rigidModel.bones = new Bone[26];

			ModelVertex verts[6] = {};
			for (int i = 0; i < 3; ++i)
			{
				verts[i].pos = Vector3(static_cast<float>(i), 0.0f, 0.0f);
				verts[i].bones[0] = 5;
				verts[i].weights[0] = 0xff;
			}
			for (int i = 3; i < 6; ++i)
			{
				verts[i].pos = Vector3(static_cast<float>(i), 1.0f, 0.0f);
				verts[i].bones[0] = 18;
				verts[i].weights[0] = 0xff;
			}
			uint16 indices[6] = { 0, 1, 2, 0, 1, 2 };

			rigidModel.SetRenderMethod(CParaXModel::SOFT_ANIM);
			rigidModel.initVertices(6, verts);
			rigidModel.initIndices(6, indices);

			ModelGeoset g0{}, g1{};
			g0.SetVertexStart(0);
			g1.SetVertexStart(3);
			rigidModel.geosets.push_back(g0);
			rigidModel.geosets.push_back(g1);

			ModelRenderPass p0{}, p1{};
			p0.geoset = 0;
			p0.SetStartIndex(0);
			p0.indexCount = 3;
			p1.geoset = 1;
			p1.SetStartIndex(3);
			p1.indexCount = 3;
			rigidModel.passes.push_back(p0);
			rigidModel.passes.push_back(p1);

			rigidModel.DetectRigidBodyPasses();
			TEST_CHECK(rigidModel.passes[0].is_rigid_body);
			TEST_CHECK(rigidModel.passes[1].is_rigid_body);

			// Now make pass 1 have a 2-bone blended vertex and verify mixed model does NOT falsely report rigid
			rigidModel.passes[1].is_rigid_body = false;
			rigidModel.m_origVertices[4].weights[0] = 128;
			rigidModel.m_origVertices[4].weights[1] = 127;
			rigidModel.m_origVertices[4].bones[1] = 19;
			rigidModel.DetectRigidBodyPasses();
			TEST_CHECK(rigidModel.passes[0].is_rigid_body);
			TEST_CHECK(!rigidModel.passes[1].is_rigid_body);
			TEST_CHECK(!rigidModel.CanUseRigidBodyGpuBuffers());
		}

		// 2. RHIStateTracker cached PSO hash consistency and invalidation
		{
			RHIStateTracker tracker;
			const uint64_t h0 = tracker.ComputePSOHash(0x1111ULL, 0x2222ULL, EPrimitiveType::TRIANGLELIST, 0x3333ULL);
			const uint64_t h0Repeat = tracker.ComputePSOHash(0x1111ULL, 0x2222ULL, EPrimitiveType::TRIANGLELIST, 0x3333ULL);
			TEST_CHECK(h0 == h0Repeat);

			// Changing CULLMODE (e.g. doubleSided robot pass) must invalidate cached render-state hash
			tracker.SetRenderState(ERenderState::CULLMODE, RSV_CULL_NONE);
			const uint64_t hNoCull = tracker.ComputePSOHash(0x1111ULL, 0x2222ULL, EPrimitiveType::TRIANGLELIST, 0x3333ULL);
			TEST_CHECK(hNoCull != h0);

			// Restoring CULLMODE must produce the exact original deterministic PSO hash
			tracker.SetRenderState(ERenderState::CULLMODE, RSV_CULL_CCW);
			const uint64_t hRestored = tracker.ComputePSOHash(0x1111ULL, 0x2222ULL, EPrimitiveType::TRIANGLELIST, 0x3333ULL);
			TEST_CHECK(hRestored == h0);
		}
	}

	class TestPoolableBuffer : public ParaVertexBuffer
	{
	public:
		void InitFakeValid(uint32 sz)
		{
			m_bufferType = BufferType_MemoryBuffer;
			m_nBufferSize = sz;
			m_buffer = new char[sz];
		}
	};

	void TestVertexBufferAllocationFailure()
	{
		struct Device : RenderDeviceNull
		{
			int failures = 0;
			IRHIBuffer* CreateBuffer(uint32_t bytes, bool index, ERHIBufferUsage usage, const void* data) override
			{
				if (failures > 0)
				{
					--failures;
					return nullptr;
				}
				return RenderDeviceNull::CreateBuffer(bytes, index, usage, data);
			}
		} device;
		auto* previous = CGlobals::GetRenderDevice();
		CGlobals::SetRenderDevice(&device);
		{
			ParaVertexBufferPool pool;
			pool.SetFullSizedBufferSize(720000u);
			pool.ReleaseBuffer(pool.CreateBuffer(3200));
			device.failures = 1;
			auto* recovered = pool.CreateBuffer(128);
			TEST_CHECK(recovered && recovered->IsValid() && pool.GetActiveBufferCount() == 1);
			TEST_CHECK(pool.GetTotalBufferBytes() == 2560 && pool.GetTotalBufferCount() == 1);
			pool.ReleaseBuffer(recovered);
			device.failures = 2;
			TEST_CHECK(pool.CreateBuffer(3200) == nullptr);
			TEST_CHECK(pool.GetTotalBufferBytes() == 0 && pool.GetActiveBufferCount() == 0);
		}

		for (bool async : {false, true})
		{
			LightingTestWorld world;
			world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
			world.SetBlockId(8, 8, 8, 1);
			RenderableChunk mesh;
			mesh.ReuseChunk(&world.region, CalcPackedChunkID(8, 8, 8));
			struct Queue : ChunkVertexBuilderManager
			{
				Queue() { m_bChunkThreadStarted = true; }
			} queue;
			auto rebuild = [&] {
				if (!async)
				{
					TEST_CHECK(mesh.RebuildRenderBuffer(&world, false));
					return;
				}
				Scoped_ReadLock<BlockReadWriteLock> read(world.GetReadWriteLock());
				TEST_CHECK(queue.AddChunk(&mesh));
				TEST_CHECK(queue.ProcessOneChunk(read) == 1);
				queue.UploadPendingChunksToDevice();
			};
			auto* pool = RenderableChunk::GetVertexBufferPool();
			pool->TrimUnusedBuffers(0);
			const auto active = pool->GetActiveBufferCount();
			device.failures = 2;
			rebuild();
			TEST_CHECK(mesh.IsDirty() && !mesh.ShouldRebuildRenderBuffer(&world));
			TEST_CHECK(pool->GetActiveBufferCount() == active);
			std::this_thread::sleep_for(std::chrono::milliseconds(250));
			TEST_CHECK(mesh.ShouldRebuildRenderBuffer(&world));
			device.failures = 0;
			rebuild();
			TEST_CHECK(mesh.HasRenderableMesh() && !mesh.ShouldRebuildRenderBuffer(&world));
		}
		CGlobals::SetRenderDevice(previous);
	}

	void TestChunkCompactMemoryAndBucketPool()
	{
		// 1. ParaMemoryBuffer tracks exact post-culling byte count separately from pre-culling capacity
		{
			ParaMemoryBuffer memBuf;
			const uint32 faceBytes = 4u * (uint32)sizeof(BlockVertexCompressed);
			TEST_CHECK(memBuf.CreateBuffer(6u * faceBytes));
			TEST_CHECK(memBuf.GetBufferSize() == 6u * faceBytes);
			TEST_CHECK(memBuf.GetUsedSize() == 0u);
			memBuf.SetUsedSize(2u * faceBytes);
			TEST_CHECK(memBuf.GetUsedSize() == 2u * faceBytes);
			memBuf.ReleaseBuffer();
		}

		// 2. ParaVertexBufferPool size-bucketed reuse and unused byte budget eviction
		{
			class TestBucketPool : public ParaVertexBufferPool
			{
			public:
				uint32 TestRoundUp(uint32 sz) const { return RoundUpBucketSize(sz); }
				void InjectFakeActive(ParaVertexBuffer* buf)
				{
					m_activeBuffers.insert(buf);
					m_nTotalBufferBytes += buf->GetBufferSize();
				}
			};

			TestBucketPool pool;
			pool.SetFullSizedBufferSize(720000u);
			pool.SetMaxPooledCount(1u); // 720 KB unused budget

			TEST_CHECK(pool.TestRoundUp(80u) == 2560u);
			TEST_CHECK(pool.TestRoundUp(2560u) == 2560u);
			TEST_CHECK(pool.TestRoundUp(2561u) == 5120u);
			TEST_CHECK(pool.TestRoundUp(700000u) == 720000u);

			auto* fakeSmall = new TestPoolableBuffer();
			fakeSmall->InitFakeValid(5120u);
			pool.InjectFakeActive(fakeSmall);
			TEST_CHECK(pool.GetActiveBufferCount() == 1);
			pool.ReleaseBuffer(fakeSmall);
			TEST_CHECK(pool.GetActiveBufferCount() == 0);
			TEST_CHECK(pool.GetTotalBufferCount() == 1);
			TEST_CHECK(pool.GetTotalBufferBytes() == 5120u);

			// Requesting 3200 bytes rounds up to 5120 bucket and reuses fakeSmall in O(1)
			ParaVertexBuffer* reused = pool.CreateBuffer(3200u);
			TEST_CHECK(reused == fakeSmall);
			TEST_CHECK(pool.GetActiveBufferCount() == 1);
			TEST_CHECK(pool.GetTotalBufferCount() == 1);
			pool.ReleaseBuffer(reused);

			// Exceeding unused byte budget evicts largest unused buffers in TickCache
			auto* fakeLarge = new TestPoolableBuffer();
			fakeLarge->InitFakeValid(720000u);
			pool.InjectFakeActive(fakeLarge);
			pool.ReleaseBuffer(fakeLarge);
			TEST_CHECK(pool.GetTotalBufferBytes() == 725120u);
			pool.TickCache();
			TEST_CHECK(pool.GetTotalBufferBytes() == 5120u);
			TEST_CHECK(pool.GetTotalBufferBytes(true) == 5120u);
			pool.Cleanup();
			TEST_CHECK(pool.GetTotalBufferBytes() == 0u);
		}
	}

	void TestWaveBRuntimeOptimizations()
	{
		// 1. Animated::CompactConstantRanges collapses constant per-animation ranges while preserving varying ranges
		{
			Animated<Quaternion> rotTrack;
			rotTrack.used = true;
			rotTrack.seq = -1;
			rotTrack.type = INTERPOLATION_LINEAR;
			Quaternion qIdle(0.f, 0.70710678f, 0.f, 0.70710678f);
			Quaternion qWalk0(0.f, 0.f, 0.f, 1.f);
			Quaternion qWalk1(0.f, 1.f, 0.f, 0.f);
			for (int k = 0; k < 5; ++k)
				rotTrack.AppendKey(k * 100, qIdle);
			rotTrack.AppendKey(500, qWalk0);
			rotTrack.AppendKey(600, qWalk1);
			rotTrack.SetRangeByAnimIndex(0, AnimRange(0, 4)); // constant across 5 keys
			rotTrack.SetRangeByAnimIndex(1, AnimRange(5, 6)); // varying across 2 keys

			rotTrack.CompactConstantRanges();
			TEST_CHECK(rotTrack.ranges[0].first == 0 && rotTrack.ranges[0].second == 0);
			TEST_CHECK(rotTrack.ranges[1].first == 5 && rotTrack.ranges[1].second == 6);
			TEST_CHECK(rotTrack.getValue(0, 250) == qIdle);
		}

		// 2. Matrix4::RemoveScaling fast-path preserves orthonormal matrices and normalizes scaled matrices
		{
			Quaternion q(0.f, 0.70710678f, 0.f, 0.70710678f);
			Matrix4 mUnit(q);
			Matrix4 mBefore = mUnit;
			mUnit.RemoveScaling();
			TEST_CHECK(std::fabs(mUnit._11 - mBefore._11) < 1e-6f && std::fabs(mUnit._13 - mBefore._13) < 1e-6f);

			Matrix4 mScaled;
			mScaled.makeScale(Vector3(2.f, 3.f, 4.f));
			mScaled.RemoveScaling();
			TEST_CHECK(std::fabs(mScaled._11 - 1.f) < 1e-4f);
			TEST_CHECK(std::fabs(mScaled._22 - 1.f) < 1e-4f);
			TEST_CHECK(std::fabs(mScaled._33 - 1.f) < 1e-4f);
		}

		// 3. CAttributeClass::GetFieldIndex zero-alloc string_view lookup and <=2 attribute sort stability
		{
			CAttributeClass smallCls(999901, "WaveBSmallAttr", "test");
			smallCls.AddField("Alpha", FieldType_Int, nullptr, nullptr, nullptr, nullptr, true);
			smallCls.AddField("Beta", FieldType_Float, nullptr, nullptr, nullptr, nullptr, true);
			const int idxA = smallCls.GetFieldIndex("Alpha");
			const int idxB = smallCls.GetFieldIndex("Beta");
			TEST_CHECK(idxA >= 0 && idxB >= 0 && idxA != idxB);
			TEST_CHECK(smallCls.GetFieldIndex("MissingFieldWithLongNameExceedingSSO") == -1);
			TEST_CHECK(smallCls.GetFieldIndex(static_cast<const char*>(nullptr)) == -1);
			TEST_CHECK(smallCls.GetField("Beta") != nullptr && smallCls.GetField("Beta")->GetFieldname() == "Beta");
		}

		// 4. ParticleSystem std::vector FIFO compaction preserves particle order when expiring middle particles
		{
			ParticleSystem ps;
			ps.gravity.AppendKey(0, 0.f);
			ps.slowdown = 0.f;
			ps.mid = 0.5f;
			ps.sizes[0] = ps.sizes[1] = ps.sizes[2] = 1.f;
			ps.colors[0] = ps.colors[1] = ps.colors[2] = Vector4(1, 1, 1, 1);
			ps.billboard = true;

			ParticleList list;
			list.m_bUseAbsCord = true;
			for (int i = 0; i < 4; ++i)
			{
				Particle p{};
				p.pos = Vector3(static_cast<float>(i + 1), 0.f, 0.f);
				p.speed = Vector3::ZERO;
				p.down = Vector3::ZERO;
				p.origin = p.pos;
				p.life = (i == 1) ? 0.95f : 0.1f; // particle #1 expires on dt=0.1
				p.maxlife = 1.0f;
				p.tile = i + 10;
				list.particles.push_back(p);
			}
			TEST_CHECK(ps.AnimateExistingParticles(0.1f, Vector3::ZERO, &list));
			TEST_CHECK(list.particles.size() == 3);
			TEST_CHECK(list.particles[0].tile == 10 && list.particles[1].tile == 12 && list.particles[2].tile == 13);
			TEST_CHECK(std::fabs(list.m_positionSum.x - (1.f + 3.f + 4.f)) < 1e-4f);
		}
	}

	void TestProceduralWorldGenFast()
	{
		using namespace ParaEngine::WorldGen;

		// 1. Settings threading capability attributes
		auto& settings = CGlobals::GetSettings();
		TEST_CHECK(settings.GetHardwareConcurrency() >= 1);
#ifdef EMSCRIPTEN_SINGLE_THREAD
		TEST_CHECK(settings.IsSingleThread());
#else
		TEST_CHECK(!settings.IsSingleThread());
#endif

		// 2. ProceduralNoise determinism & range bounds
		const float n0 = ProceduralNoise::Fbm2D(20261126, 123.45, -678.9, 4, 2.0, 0.5);
		const float n1 = ProceduralNoise::Fbm2D(20261126, 123.45, -678.9, 4, 2.0, 0.5);
		const float r0 = ProceduralNoise::Ridged2D(20261126, 42.1, 88.7, 4, 2.1, 0.5);
		float f1 = 0.f, f2 = 0.f;
		uint32_t cellHash = 0;
		ProceduralNoise::Cellular2D(20261126, 12.3, 45.6, 0.85f, &f1, &f2, &cellHash);
		TEST_CHECK(n0 == n1 && n0 >= -1.5f && n0 <= 1.5f);
		TEST_CHECK(r0 >= 0.0f && r0 <= 1.01f);
		TEST_CHECK(f2 >= f1 && f1 >= 0.0f);

		// 3. Configure an extended-height profile with Danxia ColorBlock strata, sky islands & deep caves
		WorldGenProfile profile;
		profile.seed = 20261126;
		profile.presetMode = Preset_SkyIslands;
		profile.seaLevel = 64;
		profile.bedrockY = -240;
		profile.lavaLevel = -216;
		profile.skyIslandChance = 0.85f;
		profile.skyIslandMinY = 300;
		profile.skyIslandMaxY = 580;
		profile.strata = {
			{10, 0x0c43u},
			{10, 0x0df8u},
			{4, 0u},
		};
		profile.ores = {
			{147, 0u, -238, -48, 0.08f, 0.96f},
		};

		ChunkColumnBuffer bufA, bufB;
		ChunkGeneratorFast::GenerateBaseColumn(profile, 1200, 1200, bufA);
		ChunkGeneratorFast::GenerateBaseColumn(profile, 1200, 1200, bufB);

		std::string encA, encB;
		bufA.EncodeChunkV2(encA);
		bufB.EncodeChunkV2(encB);
		TEST_CHECK(encA.size() > 1035 && encA == encB);
		TEST_CHECK(encA.compare(0, 7, "chunkV2") == 0);

		// Verify negative-Y bedrock (-240) exists
		TEST_CHECK(bufA.GetBlockId(5, -240, 5) == profile.blocks.bedrock);

		// Stamp a high-altitude sky crystal & tree above Y=320 with 16-bit ColorBlock metadata
		bufA.StampTree(8, 340, 8, Tree_CherryUmbrella, 99, 0, 92, 0, 0, 0, 7, 3, 777u);
		bufA.StampCrystalCluster(4, 345, 4, 87, 73, 0x03efu, 6, 2, true, 999u);
		bufA.SetBlock(2, -200, 3, 10, 0x0c43u, false);

		// Sparse air gap check: sections between surface (~120) and sky (340) should remain unallocated!
		const int allocatedSections = bufA.GetActiveSectionCount();
		TEST_CHECK(allocatedSections > 0 && allocatedSections < 38);

		// 4. Verify EncodeChunkV2 -> ApplyMapChunkData matches direct zero-copy CommitToRegion
		CBlockWorld world;
		for (uint16_t id : {4, 5, 10, 12, 17, 28, 51, 52, 53, 55, 56, 62, 73, 76, 82, 87, 92, 99, 123, 145, 146, 147, 150, 153})
		{
			uint32_t att = BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel;
			if (id == 73 || id == 92) att = BlockTemplate::batt_transparent | BlockTemplate::batt_cubeModel;
			if (id == 76 || id == 82) att = BlockTemplate::batt_liquid;
			world.RegisterTemplate(id, att, 0);
		}

		BlockRegion regionEncoded(37, 37, &world); // 1200 >> 5 == 37
		BlockRegion regionDirect(37, 37, &world);

		std::string encodedV2;
		bufA.EncodeChunkV2(encodedV2);
		lua_State* L = luaL_newstate();
		{
			auto output = luabind::newtable(L);
			regionEncoded.ApplyMapChunkData(1200, 1200, 0, encodedV2, output, true);
		}
		lua_close(L);

		TEST_CHECK(bufA.CommitToRegion(&world, &regionDirect, 1200, 1200));

		const uint16_t rxBase = (1200 & 31) * 16;
		const uint16_t rzBase = (1200 & 31) * 16;
		TEST_CHECK(regionEncoded.GetBlockTemplateIdByIndex(rxBase + 5, -240, rzBase + 5) == profile.blocks.bedrock);
		TEST_CHECK(regionDirect.GetBlockTemplateIdByIndex(rxBase + 5, -240, rzBase + 5) == profile.blocks.bedrock);
		TEST_CHECK(regionEncoded.GetBlockTemplateIdByIndex(rxBase + 2, -200, rzBase + 3) == 10);
		TEST_CHECK(regionEncoded.GetBlockUserDataByIndex(rxBase + 2, -200, rzBase + 3) == 0x0c43u);
		TEST_CHECK(regionDirect.GetBlockUserDataByIndex(rxBase + 2, -200, rzBase + 3) == 0x0c43u);
		TEST_CHECK(regionEncoded.GetBlockTemplateIdByIndex(rxBase + 8, 342, rzBase + 8) == 99);
		TEST_CHECK(regionDirect.GetBlockTemplateIdByIndex(rxBase + 8, 342, rzBase + 8) == 99);
		TEST_CHECK(regionEncoded.GetBlockUserDataByIndex(rxBase + 4, 349, rzBase + 4) == 0x03efu);
		TEST_CHECK(regionDirect.GetBlockUserDataByIndex(rxBase + 4, 349, rzBase + 4) == 0x03efu);
		TEST_CHECK(regionEncoded.GetHighestBlock(rxBase + 8, rzBase + 8)->GetMaxHeight() ==
			regionDirect.GetHighestBlock(rxBase + 8, rzBase + 8)->GetMaxHeight());

		// 5. Smoke-test all 4 presets + throughput benchmark (64 extended-height chunks)
		for (int mode : {Preset_EpicOverworld, Preset_SkyIslands, Preset_KarstCanyon, Preset_LushCavern})
		{
			profile.presetMode = mode;
			const auto sample = ChunkGeneratorFast::SampleWorldColumn(profile, 19200, 19200);
			TEST_CHECK(sample.surfaceY >= profile.bedrockY && sample.surfaceY <= BlockConfig::MaxBlockY);
		}

		profile.presetMode = Preset_EpicOverworld;
		profile.skyIslandChance = 0.25f;
		const auto tStart = std::chrono::steady_clock::now();
		size_t totalBytes = 0;
		for (int dz = 0; dz < 8; ++dz)
		{
			for (int dx = 0; dx < 8; ++dx)
			{
				ChunkGeneratorFast::GenerateBaseColumn(profile, 1200 + dx, 1200 + dz, bufA);
				bufA.StampTree(7, bufA.m_surfaceY[7 * 16 + 7] + 1, 7, Tree_CherryUmbrella, 99, 0, 92, 0, 0, 0, 7, 3, static_cast<uint32_t>(dx * 31 + dz));
				bufA.EncodeChunkV2(encodedV2);
				totalBytes += encodedV2.size();
			}
		}
		const auto tEnd = std::chrono::steady_clock::now();
		const double elapsedMs = std::chrono::duration<double, std::milli>(tEnd - tStart).count();
		const double msPerChunk = elapsedMs / 64.0;
		std::printf("[WorldGen Benchmark] 64 extended-height chunks generated + encoded in %.2f ms (%.3f ms/chunk, avg %.1f KB/chunk)\n",
			elapsedMs, msPerChunk, (totalBytes / 64.0) / 1024.0);
		TEST_CHECK(totalBytes > 64 * 1024);
		TEST_CHECK(msPerChunk < 5.0);
	}

	void TestVicinityFirstBudgetedLighting()
	{
		LightingTestWorld world;
		auto& grid = static_cast<CBlockLightGridClient&>(world.GetLightGrid());
		grid.SetLightGridSize(16);
		world.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		auto* lamp = world.RegisterTemplate(2, BlockTemplate::batt_light | BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		lamp->SetTorchLight(14);
		lamp->SetLightOpacity(15);

		grid.SuspendLightUpdate();
		for (uint16_t cz = 0; cz <= 11; ++cz)
		{
			for (uint16_t cx = 0; cx <= 11; ++cx)
			{
				world.region.SetChunkColumnTimeStamp(cx * 16, cz * 16, 1);
				for (uint16_t lz = 0; lz < 16; ++lz)
				{
					for (uint16_t lx = 0; lx < 16; ++lx)
					{
						world.region.SetBlockTemplateByIndex(cx * 16 + lx, 62, cz * 16 + lz, world.GetBlockTemplate(1));
					}
				}
			}
		}

		// Build an overhang/alcove room (open on +Z side, like Project 530) in player chunk (5, 5)
		const int roomX0 = 5 * 16 + 4, roomZ0 = 5 * 16 + 4;
		for (int z = roomZ0; z <= roomZ0 + 6; ++z)
		{
			for (int x = roomX0; x <= roomX0 + 6; ++x)
			{
				// Solid roof at y = 67
				world.region.SetBlockTemplateByIndex(x, 67, z, world.GetBlockTemplate(1));
				// Side and back walls (leave z == roomZ0 + 6 open as doorway)
				if (x == roomX0 || x == roomX0 + 6 || z == roomZ0)
				{
					for (int y = 63; y <= 66; ++y)
						world.region.SetBlockTemplateByIndex(x, y, z, world.GetBlockTemplate(1));
				}
			}
		}

		// Place an emissive solid lamp in distant chunk (9, 9)
		world.region.SetBlockTemplateByIndex(9 * 16 + 8, 63, 9 * 16 + 8, lamp);

		grid.ResumeLightUpdate();
		grid.OnWorldMove(5, 5);

		// 1. Trigger budgeted single-step starting from player chunk (5, 5): closest column solved first
		grid.UpdateLightingBudgeted(1);
		TEST_CHECK(grid.IsChunkColumnLoaded(5, 5));
		TEST_CHECK(!grid.IsChunkColumnLoaded(9, 9));

		// 2. Drain remaining lighting budget and verify interior alcove receives propagated sunlight (> 0, < 15)
		while (grid.UpdateLightingBudgeted(50000)) {}
		TEST_CHECK(grid.IsChunkColumnLoaded(9, 9));

		uint8_t interiorLight[2] = {};
		Uint16x3 alcoveInside(roomX0 + 3, 64, roomZ0 + 4);
		grid.GetBrightness(alcoveInside, interiorLight, 1, 2);
		TEST_CHECK(interiorLight[1] > 6 && interiorLight[1] < 15);

		uint8_t lampNeighborLight[2] = {};
		Uint16x3 nearLamp(9 * 16 + 9, 63, 9 * 16 + 8);
		grid.GetBrightness(nearLamp, lampNeighborLight, 1, 2);
		TEST_CHECK(lampNeighborLight[0] == 13);

		// 3. Verify flat grass chunks visited 0 cells when initialized
		LightingTestWorld flatWorld;
		auto& flatGrid = static_cast<CBlockLightGridClient&>(flatWorld.GetLightGrid());
		flatGrid.SetLightGridSize(8);
		flatWorld.RegisterTemplate(1, BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel, 0);
		flatGrid.SuspendLightUpdate();
		for (uint16_t cz = 0; cz <= 4; ++cz)
		{
			for (uint16_t cx = 0; cx <= 4; ++cx)
			{
				flatWorld.region.SetChunkColumnTimeStamp(cx * 16, cz * 16, 1);
				for (uint16_t lz = 0; lz < 16; ++lz)
					for (uint16_t lx = 0; lx < 16; ++lx)
						flatWorld.region.SetBlockTemplateByIndex(cx * 16 + lx, 62, cz * 16 + lz, flatWorld.GetBlockTemplate(1));
			}
		}
		flatGrid.ResumeLightUpdate();
		flatGrid.OnWorldMove(2, 2);
		const uint64_t flatBefore = flatGrid.GetLightCellsVisited();
		while (flatGrid.UpdateLightingBudgeted(50000)) {}
		TEST_CHECK(flatGrid.IsChunkColumnLoaded(2, 2));
		TEST_CHECK(flatGrid.GetLightCellsVisited() == flatBefore);
	}
}

int main(int argc, char** argv)
{
	std::printf("=== Running World & Block Rendering Optimization Unit Tests ===\n");

	CParaEngineAppBase application;
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
	// A legacy script only intercepts window close. A current one publishes
	// its own clean/dirty state before taking over the normal close command.
	auto& settings = ParaEngineSettings::GetSingleton();
	TEST_CHECK(!settings.HasUnsavedWork(false));
	TEST_CHECK(settings.HasUnsavedWork(true));
	settings.SetHasUnsavedWork(false);
	TEST_CHECK(!settings.HasUnsavedWork(true));
	settings.SetHasUnsavedWork(true);
	TEST_CHECK(settings.HasUnsavedWork(false));
	settings.SetHasUnsavedWork(false);
	TEST_CHECK(!settings.HasUnsavedWork());

	const char* probes[] = { "--oom-load", "--oom-decompress", "--oom-process", "--oom-chunk" };
	for (int i = 0; i < 4; ++i)
	{
		if (argc > 1 && std::strcmp(argv[1], probes[i])) continue;
		std::fprintf(stderr, "Running %s\n", probes[i]);
		auto previousHandler = std::get_terminate();
		if (i == 3) TestMeshAllocationFailure();
		else TestLoaderAllocationFailure(i + 1);
		std::set_terminate(previousHandler);
		if (argc > 1) return g_failed ? EXIT_FAILURE : EXIT_SUCCESS;
	}
#endif
	TestSentientGroupMasks();
	TestBlockRenderTaskReuse();
	TestAnimationKeyIntervals();
	TestBlendedPoseAndAttachments();
	TestPoseWithSharedAncestors();
	TestLongRenderDistance();
	TestRegionWriterDuringMeshBuild();
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
	TestWindowsClockAffinity();
	TestDownloadFileWork();
#endif
	TestChunkUploadQueue();
	TestBlockModelEditsDuringMeshUpload();
	TestBlockHeightRange();
	TestForwardBlockLighting();
	TestWaterFacesAgainstFoliage();
	TestSparseSkyLight();
	TestSavedSectionValidity();
	TestFrameDrawStatistics();
	TestLowEndAndSkinningCaps();
	TestBlockChunkVisibilityGraph();
	TestSoftwareOcclusionBufferMode(true);   // D3D11 / D3D12 / Vulkan / Metal / WebGPU [0, 1] clip Z
	TestSoftwareOcclusionBufferMode(false);  // OpenGL [-1, 1] clip Z
	TestCpuSkinning();
	TestReflectionMeshRemap();
	TestRigidBodyFastPathAndPsoStateHashCache();
	TestVertexBufferAllocationFailure();
	TestChunkCompactMemoryAndBucketPool();
	TestWaveBRuntimeOptimizations();
	TestProceduralWorldGenFast();
	TestVicinityFirstBudgetedLighting();

	std::printf("=== Summary: %d passed, %d failed ===\n", g_passed, g_failed);
	return (g_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
