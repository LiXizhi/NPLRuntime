//-----------------------------------------------------------------------------
// File:	VehiclePhysicsTest.cpp
// Desc:	Unit & physics integration tests for IParaPhysicsVehicle & CPhysicsWorld:
//			1. Paracraft +X-forward coordinate system (RightAxis=0, UpAxis=1, ForwardAxis=0, Axle=+Z)
//			2. 4-wheel suspension equilibrium on voxel/static ground (including BLOCK group 15)
//			3. Engine acceleration along +X, front steering yaw turn, and brake stop
//			4. Filtered raycaster skips vehicle's own chassis and CF_NO_CONTACT_RESPONSE sensors
//			5. VehicleState NPL serialization (Speed, GroundedWheels, per-wheel suspension/spin/center)
//-----------------------------------------------------------------------------
#ifdef TEST_USE_JOLT
#include "../Plugins/PhysicsJolt/JoltPhysicsWorld.h"
#endif
#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "ParaWorldAsset.h"
#include "Framework/Interface/IParaPhysics.h"
#ifndef TEST_USE_JOLT
#include "../Plugins/PhysicsBT/ParaPhysicsWorld.h"
#endif
#include "3dengine/PhysicsWorld.h"
#include "NPL/NPLHelper.h"
#include "NPL/NPLTable.h"

#include <cmath>
#include <ctime>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>

using namespace ParaEngine;

#ifdef TEST_USE_JOLT
using TestPhysicsWorldImpl = ParaEngine::JoltPhysics::CJoltPhysicsWorld;
#else
using TestPhysicsWorldImpl = ParaEngine::CParaPhysicsWorld;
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

	constexpr int kCF_NO_CONTACT_RESPONSE = 4;

	IParaPhysicsActor* MakeBox(IParaPhysics* world, float hx, float hy, float hz, const PARAVECTOR3& pos, float mass, short group = 1, short mask = -1)
	{
		ParaPhysicsSimpleShapeDesc d;
		d.m_shape = "box";
		d.m_halfWidth = hx;
		d.m_halfHeight = hy;
		d.m_halfLength = hz;
		IParaPhysicsShape* shape = world->CreateSimpleShape(d);
		if (!shape)
			return nullptr;
		ParaPhysicsActorDesc a;
		a.m_origin = pos;
		a.m_mass = mass;
		a.m_group = group;
		a.m_mask = mask;
		a.m_pShape = shape;
		return world->CreateActor(a);
	}

	struct ScopedEnginePhysics
	{
		CPhysicsWorld pw;
		ScopedEnginePhysics()
		{
			pw.m_pPhysicsWorld = new TestPhysicsWorldImpl();
			pw.m_pPhysicsWorld->InitPhysics();
			pw.SetDynamicsSimulationEnabled(true);
		}
		~ScopedEnginePhysics()
		{
			pw.ExitPhysics();
		}
		IParaPhysics* bt() { return pw.m_pPhysicsWorld; }
		IParaPhysicsActor* Track(IParaPhysicsActor* a)
		{
			if (a)
				pw.m_mapDynamicActors.insert(a);
			return a;
		}
		void Step(float dt, int n)
		{
			for (int i = 0; i < n; ++i)
				pw.StepSimulation(dt);
		}
	};

	NPL::NPLObjectProxy ParseTable(const char* s)
	{
		return NPL::NPLHelper::StringToNPLTable(s ? s : "", s ? (int)std::strlen(s) : 0);
	}

#ifdef TEST_USE_JOLT
	void TestAxleTorqueAndAirborneMomentum()
	{
		ScopedEnginePhysics e;
		auto* chassis = e.Track(MakeBox(e.bt(), 1.f, .3f, .75f, PARAVECTOR3(0, 20, 0), 600.f, 0));
		e.pw.SetActorPhysicsProperty(chassis, "{method='CreateVehicle',RightAxis=0,UpAxis=1,ForwardAxis=0}");
		e.pw.SetActorPhysicsProperty(chassis, "{method='AddWheel',WheelRadius=0.4,WheelInertia=2}");
		e.pw.SetActorPhysicsProperty(chassis, "{method='AddWheel',WheelRadius=0.4,WheelInertia=4}");
		auto state = [&]() {
			return ParseTable(e.pw.GetActorPhysicsProperty(chassis, "{method='VehicleState',WheelDynamics=true}"));
		};
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=120}");
		e.Step(1.f / 60.f, 30);
		auto powered = state();
		TEST_CHECK((int)(double)powered["GroundedWheels"] == 0);
		TEST_CHECK(std::fabs((double)powered["Wheel0_DriveTorque"] - 48.) < .001);
		TEST_CHECK(std::fabs((double)powered["Wheel1_Inertia"] - 4.) < .001);
		TEST_CHECK(std::fabs((double)powered["Wheel0_AngularVelocity"] - 12.) < .001);
		TEST_CHECK(std::fabs((double)powered["Wheel1_AngularVelocity"] - 6.) < .001);
		TEST_CHECK(std::fabs(chassis->GetLinearVelocity().x) < .001);
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=0}");
		e.Step(1.f / 60.f, 15);
		auto coast = state();
		TEST_CHECK(std::fabs((double)coast["Wheel0_Rotation"] - (double)powered["Wheel0_Rotation"] - 3.) < .001);
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',BrakeAll=10}");
		e.Step(1.f / 60.f, 15);
		auto stopped = state();
		TEST_CHECK((double)stopped["Wheel0_AngularVelocity"] == 0.);
		TEST_CHECK((double)stopped["Wheel1_AngularVelocity"] == 0.);
	}

	void TestGripLimit(float grip)
	{
		ScopedEnginePhysics e;
		MakeBox(e.bt(), 80.f, .5f, 80.f, PARAVECTOR3(0.f, -.5f, 0.f), 0.f, 15);
		auto* chassis = e.Track(MakeBox(e.bt(), 1.5f, .3f, .8f, PARAVECTOR3(0.f, .9f, 0.f), 600.f, 0));
		e.pw.SetActorPhysicsProperty(chassis, "{method='CreateVehicle',RightAxis=0,UpAxis=1,ForwardAxis=0}");
		auto* vehicle = e.pw.GetVehicleByActor(chassis);
		for (int i = 0; i < 4; ++i)
		{
			ParaPhysicsWheelDesc w;
			w.m_connectionPoint = PARAVECTOR3(i < 2 ? 1.1f : -1.1f, -.15f, i % 2 ? .75f : -.75f);
			w.m_wheelAxle = PARAVECTOR3(0, 0, 1);
			w.m_frictionSlip = grip;
			vehicle->AddWheel(w);
		}
		e.Step(1.f / 60.f, 90);
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=2200}");
		e.Step(1.f / 60.f, 30);
		ParaPhysicsWheelState wheel;
		TEST_CHECK(vehicle->GetWheelState(0, wheel) && wheel.m_isInContact);
		TEST_CHECK(wheel.m_slipRatio > .8f);
		const float driveSpeed = chassis->GetLinearVelocity().x;
		TEST_CHECK(driveSpeed <= grip * 9.81f * .51f + .001f);
		if (grip > 0.f)
		{
			TEST_CHECK(driveSpeed > .5f);
			e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=0,BrakeAll=500}");
			e.Step(1.f / 60.f, 6);
			TEST_CHECK(vehicle->GetWheelState(0, wheel) && wheel.m_angularVelocity == 0.f);
			TEST_CHECK(wheel.m_slipRatio < -.3f && chassis->GetLinearVelocity().x > .3f);
		}
	}
#endif

	void TestParacraftForwardVehicleDriveSteerBrakeAndSensors()
	{
		ScopedEnginePhysics e;

		// Ground slab using IParaPhysicsGroup::BLOCK (15 => signed short bit 1<<15 = -32768)
		IParaPhysicsActor* terrainFloor = MakeBox(e.bt(), 80.f, 0.5f, 80.f, PARAVECTOR3(0.f, -0.5f, 0.f), 0.f, 15, -1);
		TEST_CHECK(terrainFloor != nullptr);

		// Place a sensor arch / trigger box directly across the road at x = 4m, y = 0.6m; wheels MUST NOT bounce off it!
		IParaPhysicsActor* sensorPad = MakeBox(e.bt(), 2.0f, 0.4f, 4.0f, PARAVECTOR3(4.0f, 0.4f, 0.0f), 0.f, 1, -1);
		TEST_CHECK(sensorPad != nullptr);
		sensorPad->SetCollisionFlags(sensorPad->GetCollisionFlags() | kCF_NO_CONTACT_RESPONSE);

		// Chassis: 3.0m long (+X), 0.6m tall (+Y), 1.6m wide (+Z), mass = 600 kg
		// Spawned at y = 0.9m; wheels attach at y = -0.15m in chassis space (inside chassis box to verify self-ignore!)
		IParaPhysicsActor* chassis = e.Track(MakeBox(e.bt(), 1.5f, 0.3f, 0.8f, PARAVECTOR3(0.f, 0.9f, 0.f), 600.f, 0, -1));
		TEST_CHECK(chassis != nullptr);

		TEST_CHECK(std::strstr(CPhysicsWorld::GetPhysicsFeatures(), "vehicle_v2") != nullptr);

		e.pw.SetActorPhysicsProperty(chassis, "{method='CreateVehicle',RightAxis=0,UpAxis=1,ForwardAxis=0}");

		// Add 4 wheels: front (+X = +1.1), rear (-X = -1.1), left (-Z = -0.75), right (+Z = +0.75)
		// WheelAxle = (0, 0, 1) (+Z right in Paracraft when facing = 0) => forward = Up(0,1,0) x Right(0,0,1) = +X(1,0,0)
		const char* wheels[4] = {
			"{method='AddWheel',ConnectionPointX=1.1,ConnectionPointY=-0.15,ConnectionPointZ=-0.75,WheelDirectionX=0,WheelDirectionY=-1,WheelDirectionZ=0,WheelAxleX=0,WheelAxleY=0,WheelAxleZ=1,WheelRadius=0.4,SuspensionRestLength=0.35,SuspensionStiffness=28,WheelsDampingCompression=4.4,WheelsDampingRelaxation=3.2,FrictionSlip=4.0,RollInfluence=0.08,MaxSuspensionForce=12000,IsFrontWheel=true}",
			"{method='AddWheel',ConnectionPointX=1.1,ConnectionPointY=-0.15,ConnectionPointZ=0.75,WheelDirectionX=0,WheelDirectionY=-1,WheelDirectionZ=0,WheelAxleX=0,WheelAxleY=0,WheelAxleZ=1,WheelRadius=0.4,SuspensionRestLength=0.35,SuspensionStiffness=28,WheelsDampingCompression=4.4,WheelsDampingRelaxation=3.2,FrictionSlip=4.0,RollInfluence=0.08,MaxSuspensionForce=12000,IsFrontWheel=true}",
			"{method='AddWheel',ConnectionPointX=-1.1,ConnectionPointY=-0.15,ConnectionPointZ=-0.75,WheelDirectionX=0,WheelDirectionY=-1,WheelDirectionZ=0,WheelAxleX=0,WheelAxleY=0,WheelAxleZ=1,WheelRadius=0.4,SuspensionRestLength=0.35,SuspensionStiffness=28,WheelsDampingCompression=4.4,WheelsDampingRelaxation=3.2,FrictionSlip=4.0,RollInfluence=0.08,MaxSuspensionForce=12000,IsFrontWheel=false}",
			"{method='AddWheel',ConnectionPointX=-1.1,ConnectionPointY=-0.15,ConnectionPointZ=0.75,WheelDirectionX=0,WheelDirectionY=-1,WheelDirectionZ=0,WheelAxleX=0,WheelAxleY=0,WheelAxleZ=1,WheelRadius=0.4,SuspensionRestLength=0.35,SuspensionStiffness=28,WheelsDampingCompression=4.4,WheelsDampingRelaxation=3.2,FrictionSlip=4.0,RollInfluence=0.08,MaxSuspensionForce=12000,IsFrontWheel=false}",
		};
		for (int i = 0; i < 4; ++i)
		{
			e.pw.SetActorPhysicsProperty(chassis, wheels[i]);
		}

		// 1. Settle suspension for 1.5s
		e.Step(1.f / 60.f, 90);
		NPL::NPLObjectProxy st0 = ParseTable(e.pw.GetActorPhysicsProperty(chassis, "{method='VehicleState'}"));
		TEST_CHECK((bool)st0["HasVehicle"]);
		TEST_CHECK((int)(double)st0["WheelCount"] == 4);
		TEST_CHECK((int)(double)st0["GroundedWheels"] == 4);
		TEST_CHECK((bool)st0["Wheel0_InContact"] && (bool)st0["Wheel3_InContact"]);
		float settledY = chassis->GetOrigin().y;
		TEST_CHECK(settledY > 0.45f && settledY < 0.95f);
		TEST_CHECK(std::fabs((float)(double)st0["ForwardX"] - 1.0f) < 0.02f);

#ifdef TEST_USE_JOLT
		// Single-threaded microbenchmark. Hold pose and reset velocity so the
		// exact same four rays hit the same ground throughout both runs.
		if (std::getenv("PARA_BENCH_VEHICLE"))
		{
			auto* vehicle = static_cast<JoltPhysics::JoltPhysicsVehicle*>(e.pw.GetVehicleByActor(chassis));
			chassis->SetLinearVelocity(PARAVECTOR3(8.f, 0.f, 0.f));
			vehicle->ApplyEngineForce(800.f, 2);
			vehicle->ApplyEngineForce(800.f, 3);
			const int count = 100000;
			const auto start = std::clock();
			for (int i = 0; i < count; ++i)
			{
				chassis->SetLinearVelocity(PARAVECTOR3(8.f, 0.f, 0.f));
				chassis->SetAngularVelocity(PARAVECTOR3(0.f, 0.f, 0.f));
				vehicle->StepVehicle(1.f / 60.f);
			}
			std::printf("Vehicle CPU us/step: %.4f\n", 1.e6 * (std::clock() - start) / (CLOCKS_PER_SEC * double(count)));
			return;
		}
#endif

		// 2. Apply AWD engine force -> accelerates straight along +X and passes smoothly through sensorPad at x=4m
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=2400,BrakeAll=0,SteeringFront=0}");
		e.Step(1.f / 60.f, 90); // 1.5s
		NPL::NPLObjectProxy stDrive = ParseTable(e.pw.GetActorPhysicsProperty(chassis, "{method='VehicleState'}"));
		float speedKmH = (float)(double)stDrive["Speed"];
		PARAVECTOR3 posDrive = chassis->GetOrigin();
		TEST_CHECK(posDrive.x > 5.0f); // crossed sensorPad at x=4m without colliding!
		TEST_CHECK(std::fabs(posDrive.z) < 0.1f);
		TEST_CHECK(speedKmH > 15.0f);
		TEST_CHECK((double)stDrive["Wheel0_Rotation"] > 2.0);

		// 3. Steer front wheels -> vehicle yaws and curves laterally in Z
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=1800,SteeringFront=0.35}");
		e.Step(1.f / 60.f, 60); // 1.0s
		PARAVECTOR3 posTurn = chassis->GetOrigin();
		TEST_CHECK(std::fabs(posTurn.z) > 0.5f);

		// 4. Cut throttle and apply full brakes -> vehicle decelerates strongly
		NPL::NPLObjectProxy stPreBrake = ParseTable(e.pw.GetActorPhysicsProperty(chassis, "{method='VehicleState'}"));
		float speedBeforeBrake = std::fabs((float)(double)stPreBrake["Speed"]);
		e.pw.SetActorPhysicsProperty(chassis, "{method='SetVehicleControl',EngineForceAll=0,SteeringFront=0,BrakeAll=40}");
		e.Step(1.f / 60.f, 120); // 2.0s
		NPL::NPLObjectProxy stStop = ParseTable(e.pw.GetActorPhysicsProperty(chassis, "{method='VehicleState'}"));
		float speedAfterBrake = std::fabs((float)(double)stStop["Speed"]);
		std::printf("VehiclePhysicsTest stats: settledY=%.3f driveSpeed=%.2f preBrake=%.2f postBrake=%.2f\n",
			settledY, speedKmH, speedBeforeBrake, speedAfterBrake);
		TEST_CHECK(speedAfterBrake < speedBeforeBrake * 0.25f && speedAfterBrake < 3.0f);

		// 5. ReleaseVehicle cleans up cleanly
		e.pw.SetActorPhysicsProperty(chassis, "{method='ReleaseVehicle'}");
		NPL::NPLObjectProxy stReleased = ParseTable(e.pw.GetActorPhysicsProperty(chassis, "{method='VehicleState'}"));
		TEST_CHECK(!(bool)stReleased["HasVehicle"]);
	}
}

int main()
{
	CParaEngineAppBase application;
	CParaWorldAsset assetManager;

	TestParacraftForwardVehicleDriveSteerBrakeAndSensors();
#ifdef TEST_USE_JOLT
	if (!std::getenv("PARA_BENCH_VEHICLE"))
	{
		TestAxleTorqueAndAirborneMomentum();
		TestGripLimit(0.f);
		TestGripLimit(.25f);
	}
#endif

	std::printf("VehiclePhysicsTest: %d passed, %d failed\n", g_passed, g_failed);
	return (g_failed == 0) ? 0 : 1;
}
