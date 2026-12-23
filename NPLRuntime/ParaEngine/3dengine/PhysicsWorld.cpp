//-----------------------------------------------------------------------------
// Class:	CPhysicsWorld
// Authors:	Li, Xizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2005.7 revised 2010.2.25(PhysX is replaced by bullet)
// Note: serialization functions for ParaX model.
//-----------------------------------------------------------------------------
/**
current PhysX version is 2.8.1
Ageia now uses a free licence for commercial use of its physics engine since version 2.6.2 in Nov,2006. Below are SDK installation guide and application release notes.
- copy [AgeiaDir]/SDKs/XXX.* to [paraengine]/Physics/ : One can skip ./Docs directory.
- copy [AgeiaDir]/Bin/Win32/PhysXLoader.dll to [paraengine]/
- Some helper cooking files at [paraengine]/Physics/XXX.cpp(h)
- [NX_SUPPORT_MESH_SCALE is not working. This step is skipped] in Nxp.h at the ageia include folder, uncomment a line to define NX_SUPPORT_MESH_SCALE
Release:
- During End User installation. Run the [AgeiaDir]/Redistributable/ in slient mode to install all necessary DLLs to the user's computer.
	since 2.7.0, it has a much smaller installer which can be downloaded at SDK site.
- Add (NVidia)Ageia Copyright Text to about of ParaEngine.
- Send a copy of the commercial product to Ageia.
*/

/**
Currently ParaEngine only supports Ageia/Novodex Physics Engine 2.X ( free license). ODE support is in plan.
Below are the matching concept between these two simulation system.
Novodex				<-> ODE
nxScene				<-> quad-tree based space: space = dQuadTreeSpaceCreate();...;  dSpaceDestroy(space);
TriangleMeshShape	<-> dTriMeshDataID Data = dGeomTriMeshDataCreate();
						dGeomTriMeshDataBuildSimple(Data, (dReal*)Vertices, VertexCount, Indices, IndexCount);
						// another difference is that in ODE, the user needs to keep the memory of Vertices valid; whereas in Novodex it is not.
static actor		<-> TriMesh = dCreateTriMesh(space, Data, 0, 0, 0); // triangle mesh geometry in a space is similar to static actor in a novodex scene
						dGeomSetPosition(TriMesh, 0, 0, 1.0); // one can set position and orientation in it.
ray					<-> Ray = dCreateRay(space, 0.9);
ray collision		<-> dSpaceCollide2(...);
*/
#include "ParaEngine.h"

#include "PluginManager.h"
#include "PluginAPI.h"

#include "SceneObject.h"
#include "ParaWorldAsset.h"
#include "ParaPhysics.h"
#include "PhysicsWorld.h"
#include "BipedObject.h"

#include "IParaEngineApp.h"
#include "memdebug.h"

#include "BaseObject.h"
#include "ShapeAABB.h"

#include "BlockEngine/BlockChunk.h"
#include "BlockEngine/BlockRegion.h"
#include "BlockEngine/BlockWorldClient.h"
#include "util/StringHelper.h"
#include "NPL/NPLHelper.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>

using namespace ParaEngine;

/** physics engine plugin dll file paths */
#if defined(WIN32)
#define DLL_FILE_EXT  "dll"
#define DLL_FILE_PREFIX ""
#elif defined(PLATFORM_MAC)
#define DLL_FILE_EXT "dylib"
#define DLL_FILE_PREFIX "lib"
#else
#define DLL_FILE_EXT "so"
#define DLL_FILE_PREFIX "lib"
#endif


#if defined(_DEBUG) && defined(WIN32)
const char* PHYSICS_DLL_FILE_PATH = ("PhysicsBT_d." DLL_FILE_EXT);
const char* PHYSICS_JOLT_DLL_FILE_PATH = ("PhysicsJolt_d." DLL_FILE_EXT);
#else
const char* PHYSICS_DLL_FILE_PATH = ("PhysicsBT." DLL_FILE_EXT);
const char* PHYSICS_JOLT_DLL_FILE_PATH = ("PhysicsJolt." DLL_FILE_EXT);
#endif

/** btCollisionObject::CF_NO_CONTACT_RESPONSE (the engine does not include bullet headers) */
#define PHYSICS_CF_NO_CONTACT_RESPONSE 4

namespace
{
	/** read {x,y,z} or {x=,y=,z=} NPL table into a vector. */
	bool PhysicsWorld_ReadVector3(NPL::NPLObjectProxy& v, ParaEngine::Vector3& out)
	{
		if (v.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
			return false;
		NPL::NPLObjectProxy x = v.GetField("x");
		if (x.GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			NPL::NPLObjectProxy y = v.GetField("y");
			NPL::NPLObjectProxy z = v.GetField("z");
			out.x = (float)(double)x;
			out.y = (y.GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)y : 0.f;
			out.z = (z.GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)z : 0.f;
			return true;
		}
		float c[3] = { 0.f, 0.f, 0.f };
		int n = 0;
		for (auto it = v.index_begin(); it != v.index_end() && n < 3; ++it)
		{
			if (it->second.GetType() != NPL::NPLObjectBase::NPLObjectType_Number)
				return false;
			c[n++] = (float)(double)it->second;
		}
		if (n == 0)
			return false;
		out = ParaEngine::Vector3(c[0], c[1], c[2]);
		return true;
	}
}


std::shared_ptr<CPhysicsBlockShape> CPhysicsBlock::GetShape(BlockModel& model, IParaPhysics* world,
	std::unordered_map<uint32_t, uint16_t>* shapeIndexMap,
	std::vector<std::shared_ptr<CPhysicsBlockShape>>* shapeList)
{
	uint32_t key = GetKey();
	if (!shapeIndexMap)
		shapeIndexMap = GetShapeIndexMap();
	if (!shapeList)
		shapeList = GetShapeList();
	auto it = shapeIndexMap->find(key);
	if (it != shapeIndexMap->end()) return (*shapeList)[it->second];
	
	std::shared_ptr<CPhysicsBlockShape> pShape = std::make_shared<CPhysicsBlockShape>();

	int pointCount = model.GetVerticesCount();
	int faceCount = model.GetFaceCount();
	int triangleCount = faceCount * 2;
	int pointStrideBytes = sizeof(Vector3);
	BlockVertexCompressed* vertices = model.GetVertices();

	Vector3* pVertices = new Vector3[pointCount];
	for (int i = 0; i < pointCount; i++)
	{
		pVertices[i].x = vertices[i].position[0];
		pVertices[i].y = vertices[i].position[1];
		pVertices[i].z = vertices[i].position[2];
	}

	uint16_t index = 0;
	uint16_t* pIndices = new uint16_t[triangleCount * 3];
	bool stdCubeFaces[6] = { false, false, false, false, false, false }; // x 0, 1, y 0, 1 z 0, 1
	bool isStdCubeShape = faceCount == 6;
	
	for (int i = 0; i < faceCount; i++)
	{
		uint16_t indexOfs = 4 * i;
		const Vector3& pt0 = pVertices[indexOfs + 0];
		const Vector3& pt1 = pVertices[indexOfs + 1];
		const Vector3& pt2 = pVertices[indexOfs + 2];
		const Vector3& pt3 = pVertices[indexOfs + 3];
		
		if (pt0 != pt1 && pt0 != pt3 && pt1 != pt3)
		{
			pIndices[index++] = indexOfs + 0;
			pIndices[index++] = indexOfs + 1;
			pIndices[index++] = indexOfs + 3;
		}
		if (pt1 != pt2 && pt1 != pt3 && pt2 != pt3)
		{
			pIndices[index++] = indexOfs + 1;
			pIndices[index++] = indexOfs + 2;
			pIndices[index++] = indexOfs + 3;
		}
		
		// Check for standard cube shape
		if (isStdCubeShape)
		{
			// Verify all four vertices are unique
			isStdCubeShape = (pt0 != pt1) && (pt0 != pt2) && (pt0 != pt3) && 
			                 (pt1 != pt2) && (pt1 != pt3) && (pt2 != pt3);
			
			if (isStdCubeShape)
			{
				// Check which cube face this represents (optimized with early exit)
				int stdCubeFace = -1;
				if (pt0.x == 0 && pt1.x == 0 && pt2.x == 0 && pt3.x == 0) stdCubeFace = 0;
				else if (pt0.x == 1 && pt1.x == 1 && pt2.x == 1 && pt3.x == 1) stdCubeFace = 1;
				else if (pt0.y == 0 && pt1.y == 0 && pt2.y == 0 && pt3.y == 0) stdCubeFace = 2;
				else if (pt0.y == 1 && pt1.y == 1 && pt2.y == 1 && pt3.y == 1) stdCubeFace = 3;
				else if (pt0.z == 0 && pt1.z == 0 && pt2.z == 0 && pt3.z == 0) stdCubeFace = 4;
				else if (pt0.z == 1 && pt1.z == 1 && pt2.z == 1 && pt3.z == 1) stdCubeFace = 5;
				
				if (stdCubeFace >= 0 && !stdCubeFaces[stdCubeFace])
				{
					stdCubeFaces[stdCubeFace] = true;
				}
				else
				{
					isStdCubeShape = false;
				}
			}
		}
	}
	
	// Verify all 6 faces present for standard cube
	for (int i = 0; i < 6 && isStdCubeShape; i++)
	{
		if (!stdCubeFaces[i]) isStdCubeShape = false;
	}
	triangleCount = index / 3;

	// Compute hash efficiently
	if (isStdCubeShape)
	{
		pShape->m_hash = CPhysicsBlockShape::GetStdCubeHash();
	}
	else
	{
		// Build string for hash only if needed
		std::string source;
		source.reserve(pointCount * pointStrideBytes);
		const char* vertexData = reinterpret_cast<const char*>(pVertices);
		source.assign(vertexData, pointCount * pointStrideBytes);
		pShape->m_hash = StringHelper::md5(source);
	}
	
	// Check for existing shape with same hash
	for (int i = 0; i < shapeList->size(); i++)
	{
		if ((*shapeList)[i]->m_hash == pShape->m_hash)
		{
			shapeIndexMap->insert(std::make_pair(key, i));
			delete[] pVertices;
			delete[] pIndices;
			return (*shapeList)[i];
		}
	}
	
	// Create new shape
	if (isStdCubeShape)
	{
		ParaPhysicsSimpleShapeDesc desc;
		desc.m_shape = "box";
		const float halfSize = BlockCoordinates::Scene().HalfSize();
		desc.m_halfWidth = halfSize;
		desc.m_halfHeight = halfSize;
		desc.m_halfLength = halfSize;
		pShape->m_shape = world->CreateSimpleShape(desc);
	}
	else
	{
		const auto& coordinates = BlockCoordinates::Scene();
		if (coordinates.version && coordinates.blockSize != 1)
		{
			for (int i = 0; i < pointCount; ++i)
				pVertices[i] *= coordinates.BlockSize();
		}
		ParaPhysicsTriangleMeshDesc trimeshDesc;
		trimeshDesc.m_numVertices = pointCount;
		trimeshDesc.m_numTriangles = triangleCount;
		trimeshDesc.m_pointStrideBytes = pointStrideBytes;
		trimeshDesc.m_triangleStrideBytes = 3 * sizeof(uint16_t);
		trimeshDesc.m_points = pVertices;
		trimeshDesc.m_triangles = pIndices;
		trimeshDesc.m_flags = 0;
		pShape->m_shape = world->CreateTriangleMeshShape(trimeshDesc);
	}
	
	shapeIndexMap->insert(std::make_pair(key, (uint16_t)shapeList->size()));
	shapeList->push_back(pShape);
	delete[] pIndices;
	delete[] pVertices;
	return pShape;
}

void CPhysicsBlock::Load(BlockModel& model, IParaPhysics* world,
	std::unordered_map<uint32_t, uint16_t>* shapeIndexMap,
	std::vector<std::shared_ptr<CPhysicsBlockShape>>* shapeList)
{
	if (m_actor) return;
	auto pShape = GetShape(model, world, shapeIndexMap, shapeList);
	if (!pShape->m_shape) return;

	ParaPhysicsActorDesc ActorDesc;
	ActorDesc.m_group = IParaPhysicsGroup::BLOCK;              // 2 字节 地块占用最高为分组
	ActorDesc.m_mask = -1 ^ (1 << ActorDesc.m_group);
	ActorDesc.m_mass = 0.0f;
	ActorDesc.m_pShape = pShape->m_shape;

	uint16_t bx, bz;
	int16_t by;
	UnPackID(GetID(), bx, by, bz);
	const float center = pShape->IsStdCube() ? 0.5f : 0.f;
	const auto& coordinates = BlockCoordinates::Scene();
	if (coordinates.IsUnit())
		ActorDesc.m_origin = PARAVECTOR3(bx + center, by + center, bz + center);
	else
		ActorDesc.m_origin = PARAVECTOR3((bx + center) * coordinates.blockSize,
			(by + center) * coordinates.blockSize + coordinates.offsetY, (bz + center) * coordinates.blockSize);
	Quaternion quat;
	quat.ToRotationMatrix((Matrix3&)ActorDesc.m_rotation);
	m_actor = world->CreateActor(ActorDesc);
	m_world = world;
}

void CPhysicsBlock::Unload()
{
	if (m_actor && m_world)
	{
		m_world->ReleaseActor(m_actor);
		m_world = nullptr;
		m_actor = nullptr;
	}
}

CPhysicsWorld::CPhysicsWorld()
	: m_pPhysicsWorld(NULL), m_bRunDynamicSimulation(true)
{
}

CPhysicsWorld::~CPhysicsWorld(void)
{
	ExitPhysics();

	SAFE_RELEASE(m_pPhysicsWorld);
}

void CPhysicsWorld::SetActorPhysicsProperty(IParaPhysicsActor* actor, const char* property)
{
	if (actor == nullptr) return;

	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(property, (int)strlen(property));
	if (msg.GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
	{
		// Check for method calls (high-level API)
		if (msg["method"].GetType() == NPL::NPLObjectBase::NPLObjectType_String)
		{
			std::string method = msg["method"];
			if (method == "AddWheel")
			{
				IParaPhysicsVehicle* pVehicle = GetVehicleByActor(actor);
				if (pVehicle) AddWheelToVehicle(pVehicle, property);
			}
			else if (method == "CreateVehicle")
			{
				IParaPhysicsVehicle* pVehicle = GetVehicleByActor(actor);
				if (!pVehicle)
					pVehicle = CreateVehicle(actor);
				if (pVehicle)
				{
					// Bullet's updateWheelTransform places wheelAxle in basis column 0, so rightAxis stays 0 unless explicitly overridden.
					if (msg["RightAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
						msg["UpAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
						msg["ForwardAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						int rightAxis = (msg["RightAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (int)(double)msg["RightAxis"] : 0;
						int upAxis = (msg["UpAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (int)(double)msg["UpAxis"] : 1;
						int fwdAxis = (msg["ForwardAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (int)(double)msg["ForwardAxis"] : 0;
						pVehicle->SetCoordinateSystem(rightAxis, upAxis, fwdAxis);
					}
				}
			}
			else if (method == "ReleaseVehicle")
			{
				ReleaseVehicleByActor(actor);
			}
			else if (method == "ResetSuspension")
			{
				IParaPhysicsVehicle* pVehicle = GetVehicleByActor(actor);
				if (pVehicle) pVehicle->ResetSuspension();
			}
			else if (method == "SetVehicleControl")
			{
				IParaPhysicsVehicle* pVehicle = GetVehicleByActor(actor);
				if (pVehicle)
				{
					int wheelCount = pVehicle->GetNumWheels();

					// Process shorthand controls first so per-wheel overrides can refine them
					if (msg["SteeringAll"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["SteeringAll"];
						for (int i = 0; i < wheelCount; ++i) pVehicle->SetSteeringValue(val, i);
					}
					if (msg["SteeringFront"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["SteeringFront"];
						int frontCount = (wheelCount >= 2) ? (wheelCount / 2) : wheelCount;
						for (int i = 0; i < frontCount; ++i) pVehicle->SetSteeringValue(val, i);
					}
					if (msg["EngineForceAll"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["EngineForceAll"];
						for (int i = 0; i < wheelCount; ++i) pVehicle->ApplyEngineForce(val, i);
					}
					if (msg["EngineForceRear"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["EngineForceRear"];
						int frontCount = wheelCount / 2;
						for (int i = frontCount; i < wheelCount; ++i) pVehicle->ApplyEngineForce(val, i);
					}
					if (msg["EngineForceFront"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["EngineForceFront"];
						int frontCount = (wheelCount >= 2) ? (wheelCount / 2) : wheelCount;
						for (int i = 0; i < frontCount; ++i) pVehicle->ApplyEngineForce(val, i);
					}
					if (msg["BrakeAll"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["BrakeAll"];
						for (int i = 0; i < wheelCount; ++i) pVehicle->SetBrake(val, i);
					}
					if (msg["BrakeRear"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["BrakeRear"];
						int frontCount = wheelCount / 2;
						for (int i = frontCount; i < wheelCount; ++i) pVehicle->SetBrake(val, i);
					}
					if (msg["BrakeFront"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						float val = (float)(double)msg["BrakeFront"];
						int frontCount = (wheelCount >= 2) ? (wheelCount / 2) : wheelCount;
						for (int i = 0; i < frontCount; ++i) pVehicle->SetBrake(val, i);
					}

					// Process individual wheel controls
					for (int i = 0; i < wheelCount; ++i)
					{
						char keyBuf[32];
						snprintf(keyBuf, sizeof(keyBuf), "Steering%d", i);
						if (msg[(const char*)keyBuf].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
							pVehicle->SetSteeringValue((float)(double)msg[(const char*)keyBuf], i);

						snprintf(keyBuf, sizeof(keyBuf), "EngineForce%d", i);
						if (msg[(const char*)keyBuf].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
							pVehicle->ApplyEngineForce((float)(double)msg[(const char*)keyBuf], i);

						snprintf(keyBuf, sizeof(keyBuf), "Brake%d", i);
						if (msg[(const char*)keyBuf].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
							pVehicle->SetBrake((float)(double)msg[(const char*)keyBuf], i);
					}
				}
			}
			else if (method == "ConstraintProperty")
			{
				// Delegate to existing logic via a temporary biped wrapper or reimplement
				// Since we have the actor, we can try to find the biped or work on actor directly
				// Reimplementing logic from SetConstraintPropertyForBiped/CreateJointForBipedStr to work with actor
				
				if (msg["Type"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				{
					// Create Joint
					int constraintType = (int)(double)msg["Type"];
					IParaPhysicsActor* pOtherActor = nullptr;
					
					if (msg["OtherObject"].GetType() == NPL::NPLObjectBase::NPLObjectType_String)
					{
						const std::string& sName = msg["OtherObject"];
						CBaseObject* pObj = CGlobals::GetScene()->GetGlobalObject(sName);
						if (pObj) pOtherActor = pObj->GetDynamicPhysicsActor();
					}

					Vector3 pivotA((float)(double)msg["PivotAX"], (float)(double)msg["PivotAY"], (float)(double)msg["PivotAZ"]);
					Vector3 pivotB((float)(double)msg["PivotBX"], (float)(double)msg["PivotBY"], (float)(double)msg["PivotBZ"]);
					Vector3 axisA((float)(double)msg["AxisAX"], (float)(double)msg["AxisAY"], (float)(double)msg["AxisAZ"]);
					Vector3 axisB((float)(double)msg["AxisBX"], (float)(double)msg["AxisBY"], (float)(double)msg["AxisBZ"]);

					// Defaults
					if (msg["AxisAX"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number &&
						msg["AxisAY"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number &&
						msg["AxisAZ"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number)
					{
						axisA = Vector3(0, 1, 0);
					}
					if (msg["AxisBX"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number &&
						msg["AxisBY"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number &&
						msg["AxisBZ"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number)
					{
						axisB = axisA;
					}

					// Auto-populate PivotA and AxisA from BMax BoneBlock joint definition if UseBonePivot is true
					if (msg["UseBonePivot"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool && (bool)msg["UseBonePivot"])
					{
						CBaseObject* pOwner = (CBaseObject*)actor->GetUserData();
						if (pOwner && pOwner->GetPrimaryAsset() && pOwner->GetPrimaryAsset()->GetType() == AssetEntity::parax)
						{
							CParaXModel* pModel = ((ParaXEntity*)pOwner->GetPrimaryAsset())->GetModel();
							if (pModel && !pModel->GetPhysicsJointDefs().empty())
							{
								int boneJointIdx = 0;
								if (msg["BoneJointIndex"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
									boneJointIdx = (int)(double)msg["BoneJointIndex"];
								if (boneJointIdx >= 0 && boneJointIdx < (int)pModel->GetPhysicsJointDefs().size())
								{
									const auto& jd = pModel->GetPhysicsJointDefs()[boneJointIdx];
									float fScale = pOwner->GetScaling();
									float halfModelH = pModel->GetHeader().maxExtent.y * 0.5f;
									pivotA = (jd.m_pivot - Vector3(0.f, halfModelH, 0.f)) * fScale;
									axisA = jd.m_axis;
									if (!pOtherActor)
										axisB = axisA;
								}
							}
						}
					}

					bool disableCol = true;
					if (msg["DisableCollision"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
						disableCol = (bool)msg["DisableCollision"];

					IParaPhysicsConstraint* pConstraint = CreateConstraint(constraintType, actor, pOtherActor, pivotA, axisA, pivotB, axisB, disableCol);
					if (pConstraint)
					{
						SetConstraintProperty(pConstraint, property);
					}
				}
				else if (msg["Index"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				{
					// Set Property
					int index = (int)(double)msg["Index"];
					IParaPhysicsConstraint* pConstraint = GetConstraintByActor(actor, index);
					if (pConstraint)
					{
						SetConstraintProperty(pConstraint, property);
					}
				}
			}
			else if (method == "ReleaseAllJoints")
			{
				ReleaseConstraintsByActor(actor);
			}
			else if (method == "ApplyImpulse")
			{
				PARAVECTOR3 imp((float)(double)msg["X"], (float)(double)msg["Y"], (float)(double)msg["Z"]);
				if (msg["RelX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				{
					PARAVECTOR3 rel((float)(double)msg["RelX"], (float)(double)msg["RelY"], (float)(double)msg["RelZ"]);
					actor->ApplyImpulse(imp, rel);
				}
				else
				{
					actor->ApplyCentralImpulse(imp);
				}
			}
			else if (method == "ApplyForce")
			{
				PARAVECTOR3 f((float)(double)msg["X"], (float)(double)msg["Y"], (float)(double)msg["Z"]);
				if (msg["RelX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				{
					PARAVECTOR3 rel((float)(double)msg["RelX"], (float)(double)msg["RelY"], (float)(double)msg["RelZ"]);
					actor->ApplyForce(f, rel);
				}
				else
				{
					actor->ApplyCentralForce(f);
				}
			}
			else if (method == "ApplyTorque")
			{
				PARAVECTOR3 tq((float)(double)msg["X"], (float)(double)msg["Y"], (float)(double)msg["Z"]);
				if (msg["IsImpulse"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool && (bool)msg["IsImpulse"])
					actor->ApplyTorqueImpulse(tq);
				else
					actor->ApplyTorque(tq);
			}
			else if (method == "ClearForces")
			{
				actor->ClearForces();
			}
			else if (method == "SetKinematic")
			{
				bool bKin = true;
				if (msg["Kinematic"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
					bKin = (bool)msg["Kinematic"];
				actor->SetKinematic(bKin);
				if (!bKin)
				{
					m_mapKinematicMotions.erase(actor);
				}
			}
			else if (method == "SetKinematicTransform")
			{
				CBaseObject* pOwner = (CBaseObject*)actor->GetUserData();
				float dt = 1.f / 60.f;
				if (msg["DeltaTime"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					dt = (std::max)(0.001f, (float)(double)msg["DeltaTime"]);

				PARAVECTOR3 oldOrigin = actor->GetOrigin();
				Matrix4 worldMat;
				worldMat.identity();
				if (pOwner)
				{
					Matrix4 localMat;
					pOwner->GetLocalTransform(&localMat);
					float fScale = pOwner->GetScaling();
					if (fabs(fScale - 1.f) > 1e-4f)
					{
						float invS = 1.f / fScale;
						Matrix4 invScaleMat;
						invScaleMat.makeScale(invS, invS, invS);
						worldMat = localMat * invScaleMat;
					}
					else
					{
						worldMat = localMat;
					}
					float fHalfH = pOwner->GetAssetHeight() * 0.5f;
					Vector3 vCenter(0.f, fHalfH, 0.f);
					vCenter = vCenter * worldMat;
					DVector3 vPos = pOwner->GetPosition();
					worldMat._41 = (float)vPos.x + vCenter.x;
					worldMat._42 = (float)vPos.y + vCenter.y;
					worldMat._43 = (float)vPos.z + vCenter.z;
				}
				else
				{
					Quaternion q;
					q.x = (float)(double)msg["QuatX"];
					q.y = (float)(double)msg["QuatY"];
					q.z = (float)(double)msg["QuatZ"];
					q.w = (msg["QuatW"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["QuatW"] : 1.f;
					q.ToRotationMatrix(worldMat, Vector3((float)(double)msg["X"], (float)(double)msg["Y"], (float)(double)msg["Z"]));
				}

				actor->SetWorldTransform((const PARAMATRIX*)&worldMat);
				PARAVECTOR3 newOrigin(worldMat._41, worldMat._42, worldMat._43);
				actor->SetLinearVelocity(PARAVECTOR3(
					(newOrigin.x - oldOrigin.x) / dt,
					(newOrigin.y - oldOrigin.y) / dt,
					(newOrigin.z - oldOrigin.z) / dt));
			}
			else if (method == "SetKinematicMotion")
			{
				std::string modeStr = (msg["Mode"].GetType() == NPL::NPLObjectBase::NPLObjectType_String) ? (const std::string&)msg["Mode"] : "none";
				if (modeStr == "none" || modeStr.empty())
				{
					m_mapKinematicMotions.erase(actor);
					actor->SetLinearVelocity(PARAVECTOR3(0.f, 0.f, 0.f));
					actor->SetAngularVelocity(PARAVECTOR3(0.f, 0.f, 0.f));
				}
				else
				{
					if (!actor->IsKinematicObject())
						actor->SetKinematic(true);

					KinematicMotionDesc km;
					Matrix4 curMat;
					actor->GetWorldTransform((PARAMATRIX*)&curMat);
					km.m_baseOrigin = curMat.getTrans();
					curMat.setTrans(Vector3::ZERO);
					km.m_baseRot.FromRotationMatrix(curMat);

					if (msg["BaseX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						km.m_baseOrigin = Vector3((float)(double)msg["BaseX"], (float)(double)msg["BaseY"], (float)(double)msg["BaseZ"]);
					}
					if (msg["BaseQuatW"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						km.m_baseRot = Quaternion((float)(double)msg["BaseQuatW"], (float)(double)msg["BaseQuatX"], (float)(double)msg["BaseQuatY"], (float)(double)msg["BaseQuatZ"]);
						km.m_baseRot.normalise();
					}

					if (msg["AxisX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
						msg["AxisY"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
						msg["AxisZ"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						km.m_axis = Vector3((float)(double)msg["AxisX"], (float)(double)msg["AxisY"], (float)(double)msg["AxisZ"]);
						if (km.m_axis.squaredLength() > 1e-6f)
							km.m_axis.normalise();
						else
							km.m_axis = Vector3::UNIT_Y;
					}

					if (msg["PivotX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						km.m_localPivot = Vector3((float)(double)msg["PivotX"], (float)(double)msg["PivotY"], (float)(double)msg["PivotZ"]);
					}
					else if (msg["UseBonePivot"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool && (bool)msg["UseBonePivot"])
					{
						CBaseObject* pOwner = (CBaseObject*)actor->GetUserData();
						if (pOwner && pOwner->GetPrimaryAsset() && pOwner->GetPrimaryAsset()->GetType() == AssetEntity::parax)
						{
							CParaXModel* pModel = ((ParaXEntity*)pOwner->GetPrimaryAsset())->GetModel();
							if (pModel && !pModel->GetPhysicsJointDefs().empty())
							{
								const auto& jd = pModel->GetPhysicsJointDefs()[0];
								float fScale = pOwner->GetScaling();
								float halfModelH = pModel->GetHeader().maxExtent.y * 0.5f;
								km.m_localPivot = (jd.m_pivot - Vector3(0.f, halfModelH, 0.f)) * fScale;
								if (msg["AxisX"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number &&
									msg["AxisY"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number &&
									msg["AxisZ"].GetType() != NPL::NPLObjectBase::NPLObjectType_Number)
								{
									km.m_axis = jd.m_axis;
								}
							}
						}
					}

					if (msg["OffsetX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
						msg["OffsetY"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
						msg["OffsetZ"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						km.m_linearOffset = Vector3((float)(double)msg["OffsetX"], (float)(double)msg["OffsetY"], (float)(double)msg["OffsetZ"]);
					}
					if (msg["Speed"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
						km.m_speed = (float)(double)msg["Speed"];
					if (msg["PauseTime"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
						km.m_pauseTime = (std::max)(0.f, (float)(double)msg["PauseTime"]);
					if (msg["MaxAngle"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
						km.m_maxAngle = (float)(double)msg["MaxAngle"];
					if (msg["Period"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
						km.m_period = (std::max)(0.05f, (float)(double)msg["Period"]);
					if (msg["PhaseOffset"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
						km.m_phaseOffset = (float)(double)msg["PhaseOffset"];

					if (modeStr == "rotate")
						km.m_mode = KinematicMotion_Rotate;
					else if (modeStr == "pingpong")
						km.m_mode = KinematicMotion_PingPong;
					else if (modeStr == "pendulum")
						km.m_mode = KinematicMotion_Pendulum;
					else if (modeStr == "path")
					{
						km.m_mode = KinematicMotion_Path;
						std::vector<Vector3> pts;
						if (msg["Points"].GetType() == NPL::NPLObjectBase::NPLObjectType_String)
						{
							ParsePathPoints(((const std::string&)msg["Points"]).c_str(), pts);
						}
						else if (msg["Points"].GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
						{
							NPL::NPLObjectProxy& tPts = msg["Points"];
							for (auto it = tPts.index_begin(); it != tPts.index_end(); ++it)
							{
								Vector3 v;
								if (PhysicsWorld_ReadVector3(it->second, v))
									pts.push_back(v);
							}
						}
						const size_t kMaxPathPoints = 64;
						km.m_pathPoints.clear();
						km.m_pathPoints.push_back(Vector3::ZERO); // path always starts at the base pose
						for (size_t i = 0; i < pts.size() && km.m_pathPoints.size() < kMaxPathPoints; ++i)
						{
							if (i == 0 && pts[i].squaredLength() < 1e-8f)
								continue; // explicit origin point is not duplicated
							km.m_pathPoints.push_back(pts[i]);
						}
						std::string loopStr = (msg["Loop"].GetType() == NPL::NPLObjectBase::NPLObjectType_String) ? (const std::string&)msg["Loop"] : "pingpong";
						km.m_pathLoop = (loopStr == "loop") ? KinematicPathLoop_Loop : ((loopStr == "once") ? KinematicPathLoop_Once : KinematicPathLoop_PingPong);
						std::string easeStr = (msg["Easing"].GetType() == NPL::NPLObjectBase::NPLObjectType_String) ? (const std::string&)msg["Easing"] : "smooth";
						km.m_pathEasing = (easeStr == "linear") ? KinematicEasing_Linear : ((easeStr == "bounce") ? KinematicEasing_Bounce : KinematicEasing_Smooth);
						if (msg["SegmentPause"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
							km.m_segmentPause = (std::max)(0.f, (float)(double)msg["SegmentPause"]);
						else
							km.m_segmentPause = km.m_pauseTime;
					}

					// per-controller clock: StartOnTrigger / ControllerEnabled=false hold the base (t=0) pose until started
					bool bStartOnTrigger = (msg["StartOnTrigger"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) && (bool)msg["StartOnTrigger"];
					bool bEnabled = (msg["ControllerEnabled"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) ? (bool)msg["ControllerEnabled"] : true;
					if (bStartOnTrigger || !bEnabled)
					{
						km.m_useLocalClock = true;
						km.m_running = false;
						km.m_frozenLocalT = 0.f;
						km.m_clockStart = m_dSimulationTime;
						km.m_startOnTrigger = bStartOnTrigger;
					}

					m_mapKinematicMotions[actor] = km;
					if (m_bRunDynamicSimulation)
					{
						bool bFrozen = false;
						float tNow = GetKinematicLocalTime(km, m_dSimulationTime, &bFrozen);
						Vector3 o, lv, av;
						Quaternion q;
						if (EvaluateKinematicMotion(km, tNow, o, q, lv, av))
						{
							if (bFrozen)
							{
								lv = Vector3::ZERO;
								av = Vector3::ZERO;
							}
							Matrix4 worldMat;
							q.ToRotationMatrix(worldMat, o);
							actor->SetWorldTransform((const PARAMATRIX*)&worldMat);
							actor->SetLinearVelocity(PARAVECTOR3(lv.x, lv.y, lv.z));
							actor->SetAngularVelocity(PARAVECTOR3(av.x, av.y, av.z));
							CBaseObject* pOwner = (CBaseObject*)actor->GetUserData();
							if (pOwner)
								SyncActorTransformToObject(actor, pOwner);
						}
					}
				}
			}
			else if (method == "StartKinematicMotion" || method == "StopKinematicMotion" || method == "SetKinematicControllerEnabled")
			{
				auto itKm = m_mapKinematicMotions.find(actor);
				if (itKm != m_mapKinematicMotions.end())
				{
					KinematicMotionDesc& km = itKm->second;
					bool bStart = (method == "StartKinematicMotion");
					if (method == "SetKinematicControllerEnabled")
						bStart = (msg["Enabled"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) ? (bool)msg["Enabled"] : true;
					if (bStart)
					{
						bool bRestart = (msg["Restart"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) && (bool)msg["Restart"];
						if (!km.m_useLocalClock)
						{
							// legacy global-clock controller already running: only an explicit restart switches clocks
							if (bRestart)
							{
								km.m_useLocalClock = true;
								km.m_running = true;
								km.m_clockStart = m_dSimulationTime;
							}
						}
						else if (!km.m_running || bRestart)
						{
							float resumeT = bRestart ? 0.f : km.m_frozenLocalT;
							km.m_clockStart = m_dSimulationTime - (double)resumeT;
							km.m_running = true;
						}
					}
					else
					{
						bool bReset = (msg["Reset"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) && (bool)msg["Reset"];
						float curT = GetKinematicLocalTime(km, m_dSimulationTime);
						km.m_useLocalClock = true;
						km.m_running = false;
						km.m_frozenLocalT = bReset ? 0.f : curT;
					}
					// apply immediately so raycasts/visuals reflect the new state this frame
					bool bFrozen = false;
					float t = GetKinematicLocalTime(km, m_dSimulationTime, &bFrozen);
					Vector3 o, lv, av;
					Quaternion q;
					if (EvaluateKinematicMotion(km, t, o, q, lv, av))
					{
						if (bFrozen)
						{
							lv = Vector3::ZERO;
							av = Vector3::ZERO;
						}
						Matrix4 worldMat;
						q.ToRotationMatrix(worldMat, o);
						actor->SetWorldTransform((const PARAMATRIX*)&worldMat);
						actor->SetLinearVelocity(PARAVECTOR3(lv.x, lv.y, lv.z));
						actor->SetAngularVelocity(PARAVECTOR3(av.x, av.y, av.z));
					}
				}
			}
			else if (method == "ResetSimulationTime")
			{
				double t = 0.0;
				if (msg["Time"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					t = (double)msg["Time"];
				ResetSimulationTime(t);
			}
			return; // Handled method
		}

		// Existing property handling
		if (msg["Mass"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetMass((float)(double)msg["Mass"]);
		if (msg["LocalInertiaX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetLocalInertia(PARAVECTOR3((float)(double)msg["LocalInertiaX"], (float)(double)msg["LocalInertiaY"], (float)(double)msg["LocalInertiaZ"]));
		if (msg["GravityX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetGravity(PARAVECTOR3((float)(double)msg["GravityX"], (float)(double)msg["GravityY"], (float)(double)msg["GravityZ"]));
		if (msg["LinearDamping"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetLinearDamping((float)(double)msg["LinearDamping"]);
		if (msg["AngularDamping"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetAngularDamping((float)(double)msg["AngularDamping"]);
		if (msg["LinearFactorX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetLinearFactor(PARAVECTOR3((float)(double)msg["LinearFactorX"], (float)(double)msg["LinearFactorY"], (float)(double)msg["LinearFactorZ"]));
		if (msg["AngularFactorX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetAngularFactor(PARAVECTOR3((float)(double)msg["AngularFactorX"], (float)(double)msg["AngularFactorY"], (float)(double)msg["AngularFactorZ"]));
		if (msg["LinearVelocityX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetLinearVelocity(PARAVECTOR3((float)(double)msg["LinearVelocityX"], (float)(double)msg["LinearVelocityY"], (float)(double)msg["LinearVelocityZ"]));
		if (msg["AngularVelocityX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetAngularVelocity(PARAVECTOR3((float)(double)msg["AngularVelocityX"], (float)(double)msg["AngularVelocityY"], (float)(double)msg["AngularVelocityZ"]));
		if (msg["Flags"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetFlags((int)(double)msg["Flags"]);
		if (msg["ActivationState"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetActivationState((int)(double)msg["ActivationState"]);
		if (msg["DeactivationTime"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetDeactivationTime((float)(double)msg["DeactivationTime"]);
		if (msg["Restitution"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetRestitution((float)(double)msg["Restitution"]);
		if (msg["Friction"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetFriction((float)(double)msg["Friction"]);
		if (msg["RollingFriction"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetRollingFriction((float)(double)msg["RollingFriction"]);
		if (msg["SpinningFriction"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetSpinningFriction((float)(double)msg["SpinningFriction"]);
		if (msg["ContactStiffness"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetContactStiffness((float)(double)msg["ContactStiffness"]);
		if (msg["ContactDamping"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetContactDamping((float)(double)msg["ContactDamping"]);
		if (msg["IslandTag"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetIslandTag((int)(double)msg["IslandTag"]);
		if (msg["CompanionId"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetCompanionId((int)(double)msg["CompanionId"]);
		if (msg["HitFraction"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetHitFraction((float)(double)msg["HitFraction"]);
		if (msg["CollisionFlags"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetCollisionFlags((int)(double)msg["CollisionFlags"]);
		if (msg["CcdSweptSphereRadius"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetCcdSweptSphereRadius((float)(double)msg["CcdSweptSphereRadius"]);
		if (msg["CcdMotionThreshold"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) actor->SetCcdMotionThreshold((float)(double)msg["CcdMotionThreshold"]);

		// contraption v2: sensors, collision filtering and automatic CCD
		if (msg["Sensor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		{
			int flags = actor->GetCollisionFlags();
			if ((bool)msg["Sensor"])
				flags |= PHYSICS_CF_NO_CONTACT_RESPONSE;
			else
				flags &= ~PHYSICS_CF_NO_CONTACT_RESPONSE;
			actor->SetCollisionFlags(flags);
		}
		if (msg["CollisionGroup"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
			msg["CollisionMask"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			short group = actor->GetCollisionGroup();
			short mask = actor->GetCollisionMask();
			if (msg["CollisionGroup"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				group = (short)(std::min)(15, (std::max)(0, (int)(double)msg["CollisionGroup"]));
			if (msg["CollisionMask"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				mask = (short)(((int64_t)(double)msg["CollisionMask"]) & 0xffff);
			actor->SetCollisionFilter(group, mask);
		}
		if (msg["AutoCCD"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		{
			ApplyAutoCCD(actor, (bool)msg["AutoCCD"]);
		}
		UpdateSensorRegistration(actor);
	}
}

const char* CPhysicsWorld::GetActorPhysicsProperty(IParaPhysicsActor* actor, const char* inputTable)
{
	if (actor == nullptr) return "";

	static std::string sCode;
	NPL::NPLObjectProxy msg;

	if (inputTable && inputTable[0])
	{
		NPL::NPLObjectProxy inputMsg = NPL::NPLHelper::StringToNPLTable(inputTable, (int)strlen(inputTable));
		if (inputMsg.GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
		{
			if (inputMsg["method"].GetType() == NPL::NPLObjectBase::NPLObjectType_String)
			{
				std::string method = inputMsg["method"];
				if (method == "ConstraintProperty")
				{
					if (inputMsg["Index"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					{
						int index = (int)(double)inputMsg["Index"];
						IParaPhysicsConstraint* pConstraint = GetConstraintByActor(actor, index);
						if (pConstraint) return GetConstraintProperty(pConstraint);
					}
				}
				else if (method == "VehicleState")
				{
					IParaPhysicsVehicle* pVehicle = GetVehicleByActor(actor);
					msg["HasVehicle"] = (pVehicle != nullptr);
					int wheelCount = pVehicle ? pVehicle->GetNumWheels() : 0;
					msg["WheelCount"] = (double)wheelCount;
					msg["Speed"] = (double)(pVehicle ? pVehicle->GetCurrentSpeedKmHour() : 0.0f);
					if (pVehicle)
					{
						PARAVECTOR3 fwd = pVehicle->GetForwardVector();
						msg["ForwardX"] = (double)fwd.x;
						msg["ForwardY"] = (double)fwd.y;
						msg["ForwardZ"] = (double)fwd.z;
						const bool dynamics = inputMsg["WheelDynamics"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool && (bool)inputMsg["WheelDynamics"];
						int groundedCount = 0;
						for (int i = 0; i < wheelCount; ++i)
						{
							ParaPhysicsWheelState ws;
							if (pVehicle->GetWheelState(i, ws))
							{
								if (ws.m_isInContact)
									++groundedCount;
								char keyBuf[40];
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_InContact", i);
								msg[(const char*)keyBuf] = ws.m_isInContact;
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_Suspension", i);
								msg[(const char*)keyBuf] = (double)ws.m_suspensionLength;
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_Rotation", i);
								msg[(const char*)keyBuf] = (double)ws.m_rotation;
								if (dynamics && ws.m_inertia > 0.f)
								{
									snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_Inertia", i);
									msg[(const char*)keyBuf] = (double)ws.m_inertia;
									snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_AngularVelocity", i);
									msg[(const char*)keyBuf] = (double)ws.m_angularVelocity;
									snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_DriveTorque", i);
									msg[(const char*)keyBuf] = (double)ws.m_driveTorque;
									snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_SlipRatio", i);
									msg[(const char*)keyBuf] = (double)ws.m_slipRatio;
								}
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_Steering", i);
								msg[(const char*)keyBuf] = (double)ws.m_steering;
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_CenterX", i);
								msg[(const char*)keyBuf] = (double)ws.m_centerWorld.x;
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_CenterY", i);
								msg[(const char*)keyBuf] = (double)ws.m_centerWorld.y;
								snprintf(keyBuf, sizeof(keyBuf), "Wheel%d_CenterZ", i);
								msg[(const char*)keyBuf] = (double)ws.m_centerWorld.z;
							}
						}
						msg["GroundedWheels"] = (double)groundedCount;
					}
					NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
					return sCode.c_str();
				}
				else if (method == "Transform")
				{
					Matrix4 mat;
					actor->GetWorldTransform((PARAMATRIX*)&mat);
					Vector3 origin = mat.getTrans();
					mat.setTrans(Vector3::ZERO);
					Quaternion q;
					q.FromRotationMatrix(mat);
					PARAVECTOR3 lv = actor->GetLinearVelocity();
					PARAVECTOR3 av = actor->GetAngularVelocity();
					msg["OriginX"] = (double)origin.x;
					msg["OriginY"] = (double)origin.y;
					msg["OriginZ"] = (double)origin.z;
					msg["QuatX"] = (double)q.x;
					msg["QuatY"] = (double)q.y;
					msg["QuatZ"] = (double)q.z;
					msg["QuatW"] = (double)q.w;
					msg["LinVelX"] = (double)lv.x;
					msg["LinVelY"] = (double)lv.y;
					msg["LinVelZ"] = (double)lv.z;
					msg["AngVelX"] = (double)av.x;
					msg["AngVelY"] = (double)av.y;
					msg["AngVelZ"] = (double)av.z;
					msg["IsKinematic"] = actor->IsKinematicObject();
					msg["IsStatic"] = actor->IsStaticObject();
					NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
					return sCode.c_str();
				}
				else if (method == "KinematicState")
				{
					auto itKm = m_mapKinematicMotions.find(actor);
					msg["HasController"] = (itKm != m_mapKinematicMotions.end());
					if (itKm != m_mapKinematicMotions.end())
					{
						const KinematicMotionDesc& km = itKm->second;
						static const char* s_modeNames[] = { "none", "rotate", "pingpong", "pendulum", "path" };
						int nMode = (int)km.m_mode;
						msg["Mode"] = (nMode >= 0 && nMode <= 4) ? s_modeNames[nMode] : "none";
						bool bFrozen = false;
						msg["LocalTime"] = (double)GetKinematicLocalTime(km, m_dSimulationTime, &bFrozen);
						msg["Running"] = !bFrozen;
						msg["UseLocalClock"] = km.m_useLocalClock;
						msg["StartOnTrigger"] = km.m_startOnTrigger;
						msg["PathPointCount"] = (double)km.m_pathPoints.size();
					}
					NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
					return sCode.c_str();
				}
				else if (method == "ModelPhysicsInfo")
				{
					CBaseObject* pOwner = (CBaseObject*)actor->GetUserData();
					if (pOwner && pOwner->GetPrimaryAsset() && pOwner->GetPrimaryAsset()->GetType() == AssetEntity::parax)
					{
						CParaXModel* pModel = ((ParaXEntity*)pOwner->GetPrimaryAsset())->GetModel();
						if (pModel)
						{
							float fScale = pOwner->GetScaling();
							float halfModelH = pModel->GetHeader().maxExtent.y * 0.5f;
							msg["BoxCount"] = (double)pModel->GetPhysicsBoxes().size();
							msg["JointCount"] = (double)pModel->GetPhysicsJointDefs().size();
							if (!pModel->GetDefaultPhysicsProperty().empty())
								msg["DefaultProperty"] = pModel->GetDefaultPhysicsProperty();
							for (size_t i = 0; i < pModel->GetPhysicsJointDefs().size(); ++i)
							{
								const auto& jd = pModel->GetPhysicsJointDefs()[i];
								Vector3 localPivot = (jd.m_pivot - Vector3(0.f, halfModelH, 0.f)) * fScale;
								char keyBuf[48];
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dName", (int)i);
								msg[(const char*)keyBuf] = jd.m_name;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dType", (int)i);
								msg[(const char*)keyBuf] = (double)jd.m_constraintType;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dPivotX", (int)i);
								msg[(const char*)keyBuf] = (double)localPivot.x;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dPivotY", (int)i);
								msg[(const char*)keyBuf] = (double)localPivot.y;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dPivotZ", (int)i);
								msg[(const char*)keyBuf] = (double)localPivot.z;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dAxisX", (int)i);
								msg[(const char*)keyBuf] = (double)jd.m_axis.x;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dAxisY", (int)i);
								msg[(const char*)keyBuf] = (double)jd.m_axis.y;
								snprintf(keyBuf, sizeof(keyBuf), "Joint%dAxisZ", (int)i);
								msg[(const char*)keyBuf] = (double)jd.m_axis.z;
							}
						}
					}
					NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
					return sCode.c_str();
				}
			}
		}
	}

	PARAVECTOR3 vec3;
	msg["Mass"] = actor->GetMass();
	vec3 = actor->GetLocalInertia();
	msg["LocalInertiaX"] = vec3.x;
	msg["LocalInertiaY"] = vec3.y;
	msg["LocalInertiaZ"] = vec3.z;
	vec3 = actor->GetGravity();
	msg["GravityX"] = vec3.x;
	msg["GravityY"] = vec3.y;
	msg["GravityZ"] = vec3.z;
	msg["LinearDamping"] = actor->GetLinearDamping();
	msg["AngularDamping"] = actor->GetAngularDamping();
	vec3 = actor->GetLinearFactor();
	msg["LinearFactorX"] = vec3.x;
	msg["LinearFactorY"] = vec3.y;
	msg["LinearFactorZ"] = vec3.z;
	vec3 = actor->GetAngularFactor();
	msg["AngularFactorX"] = vec3.x;
	msg["AngularFactorY"] = vec3.y;
	msg["AngularFactorZ"] = vec3.z;
	vec3 = actor->GetLinearVelocity();
	msg["LinearVelocityX"] = vec3.x;
	msg["LinearVelocityY"] = vec3.y;
	msg["LinearVelocityZ"] = vec3.z;
	vec3 = actor->GetAngularVelocity();
	msg["AngularVelocityX"] = vec3.x;
	msg["AngularVelocityY"] = vec3.y;
	msg["AngularVelocityZ"] = vec3.z;
	msg["Flags"] = (double)actor->GetFlags();
	msg["ActivationState"] = (double)actor->GetActivationState();
	msg["DeactivationTime"] = actor->GetDeactivationTime();
	msg["Restitution"] = actor->GetRestitution();
	msg["Friction"] = actor->GetFriction();
	msg["RollingFriction"] = actor->GetRollingFriction();
	msg["SpinningFriction"] = actor->GetSpinningFriction();
	msg["ContactStiffness"] = actor->GetContactStiffness();
	msg["ContactDamping"] = actor->GetContactDamping();
	msg["IslandTag"] = (double)actor->GetIslandTag();
	msg["CompanionId"] = (double)actor->GetCompanionId();
	msg["HitFraction"] = actor->GetHitFraction();
	msg["CollisionFlags"] = (double)actor->GetCollisionFlags();
	msg["CcdSweptSphereRadius"] = actor->GetCcdSweptSphereRadius();
	msg["CcdMotionThreshold"] = actor->GetCcdMotionThreshold();
	msg["Sensor"] = ((actor->GetCollisionFlags() & PHYSICS_CF_NO_CONTACT_RESPONSE) != 0);
	msg["CollisionGroup"] = (double)actor->GetCollisionGroup();
	msg["CollisionMask"] = (double)actor->GetCollisionMask();
	NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
	return sCode.c_str();
}

void CPhysicsWorld::InitPhysics()
{
	IParaPhysics* pPhysics = GetPhysicsInterface();
	if (pPhysics == 0)
	{
		OUTPUT_LOG("error: failed loading physics lib (%s) \n", GetPhysicsEngine());
		return;
	}
	pPhysics->InitPhysics();
	if (CGlobals::GetScene())
	{
		pPhysics->SetDebugDrawer(CGlobals::GetScene()->GetDebugDrawer());
	}
}


void CPhysicsWorld::ExitPhysics()
{
	// Release block actor wrappers first while m_pPhysicsWorld is still alive (or let ExitPhysics bulk-reclaim)
	m_mapPhysicsBlocks.clear();
	m_blockShapeIndexMap.clear();
	m_blockShapeList.clear();
	m_blockTemplatePropCache.clear();
	CPhysicsBlock::GetShapeIndexMap()->clear();
	CPhysicsBlock::GetShapeList()->clear();

	if (m_pPhysicsWorld)
	{
		// Release vehicles first (they depend on actors)
		m_vehicles.clear();
		
		// Release constraints (they depend on actors)
		m_constraints.clear();

		m_pPhysicsWorld->ExitPhysics();
	}

	// clear all shapes
	TriangleMeshShape_Map_Type::iterator itCurCP, itEndCP = m_listMeshShapes.end();

	for (itCurCP = m_listMeshShapes.begin(); itCurCP != itEndCP; ++itCurCP)
	{
		delete* itCurCP;
	}
	m_listMeshShapes.clear();
	m_listDynamicShapes.clear();
	m_mapKinematicMotions.clear();
	m_mapActorFramePoses.clear();
	m_mapDynamicActors.clear();
	m_brokenConstraints.clear();
	m_sensorActors.clear();
	m_sensorOverlaps.clear();
	m_contactPairs.clear();
	m_physicsEvents.clear();
	m_fLastStepTimeMs = 0.0f;
}

void CPhysicsWorld::ResetPhysics()
{
	ExitPhysics();
	InitPhysics();
}

void CPhysicsWorld::SyncActorTransformToObject(IParaPhysicsActor* actor, CBaseObject* obj)
{
	if (!actor || !obj)
		return;
	alignas(16) Matrix4 matrix;
	actor->GetWorldTransform((PARAMATRIX*)&matrix);
	Vector3 pos = matrix.getTrans();
	float fCenterHeight = obj->GetAssetHeight() * 0.5f;

	matrix.setTrans(Vector3(0, 0, 0));
	obj->SetPosition(DVector3(pos.x, pos.y - fCenterHeight, pos.z));

	Matrix4 matOffset;
	float fScaling = obj->GetScaling();
	if (fabs(fScaling) > 1e-5f)
		fCenterHeight = fCenterHeight / fScaling;
	matOffset.makeTrans(Vector3(0, -fCenterHeight, 0));
	matOffset = matOffset * matrix;
	matOffset.offsetTrans(Vector3(0, fCenterHeight, 0));

	obj->SetLocalTransform(matOffset);
	obj->SetYaw(0);
	obj->SetRoll(0);
	obj->SetPitch(0);
}

namespace
{
	/** easing u(s) and du/ds for s in [0,1] */
	void EvaluateKinematicEasing(int easing, float s, float& u, float& duDs)
	{
		if (s <= 0.f) { s = 0.f; }
		if (s >= 1.f) { s = 1.f; }
		if (easing == ParaEngine::CPhysicsWorld::KinematicEasing_Linear)
		{
			u = s;
			duDs = 1.f;
		}
		else if (easing == ParaEngine::CPhysicsWorld::KinematicEasing_Bounce)
		{
			// standard easeOutBounce (Penner)
			const float n1 = 7.5625f;
			const float d1 = 2.75f;
			if (s < 1.f / d1)
			{
				u = n1 * s * s;
				duDs = 2.f * n1 * s;
			}
			else if (s < 2.f / d1)
			{
				float x = s - 1.5f / d1;
				u = n1 * x * x + 0.75f;
				duDs = 2.f * n1 * x;
			}
			else if (s < 2.5f / d1)
			{
				float x = s - 2.25f / d1;
				u = n1 * x * x + 0.9375f;
				duDs = 2.f * n1 * x;
			}
			else
			{
				float x = s - 2.625f / d1;
				u = n1 * x * x + 0.984375f;
				duDs = 2.f * n1 * x;
			}
		}
		else
		{
			// smooth cosine ease-in-out (same curve as legacy pingpong)
			u = 0.5f * (1.f - std::cos(s * MATH_PI));
			duDs = 0.5f * MATH_PI * std::sin(s * MATH_PI);
		}
	}

	/** Analytic multi-waypoint path: returns offset and velocity relative to base origin. */
	void EvaluateKinematicPath(const ParaEngine::CPhysicsWorld::KinematicMotionDesc& km, float t, ParaEngine::Vector3& outOffset, ParaEngine::Vector3& outVel)
	{
		using namespace ParaEngine;
		outOffset = Vector3::ZERO;
		outVel = Vector3::ZERO;
		const std::vector<Vector3>& pts = km.m_pathPoints;
		const int n = (int)pts.size();
		if (n < 2 || km.m_speed <= 1e-4f)
		{
			if (n > 0)
				outOffset = pts[0];
			return;
		}
		const float pause = (std::max)(0.f, km.m_segmentPause);
		const float invSpeed = 1.f / km.m_speed;

		// Build the leg sequence for one cycle as index pairs into pts.
		// loop: 0->1->...->n-1->0 ; pingpong: 0->...->n-1->...->0 ; once: 0->...->n-1 then hold.
		int legCount = 0;
		if (km.m_pathLoop == CPhysicsWorld::KinematicPathLoop_Loop)
			legCount = n;
		else if (km.m_pathLoop == CPhysicsWorld::KinematicPathLoop_Once)
			legCount = n - 1;
		else
			legCount = 2 * (n - 1);

		auto legEndpoints = [&](int leg, int& ia, int& ib) {
			if (km.m_pathLoop == CPhysicsWorld::KinematicPathLoop_Loop)
			{
				ia = leg;
				ib = (leg + 1) % n;
			}
			else if (leg < n - 1)
			{
				ia = leg;
				ib = leg + 1;
			}
			else
			{
				// returning half of pingpong
				int back = leg - (n - 1);
				ia = (n - 1) - back;
				ib = ia - 1;
			}
		};

		float cycle = 0.f;
		for (int leg = 0; leg < legCount; ++leg)
		{
			int ia, ib;
			legEndpoints(leg, ia, ib);
			cycle += (pts[ib] - pts[ia]).length() * invSpeed + pause;
		}
		if (cycle <= 1e-5f)
		{
			outOffset = pts[0];
			return;
		}

		float localT = t + km.m_phaseOffset * cycle;
		if (km.m_pathLoop == CPhysicsWorld::KinematicPathLoop_Once)
		{
			if (localT <= 0.f)
			{
				outOffset = pts[0];
				return;
			}
			if (localT >= cycle)
			{
				outOffset = pts[n - 1];
				return;
			}
		}
		else
		{
			localT = std::fmod(localT, cycle);
			if (localT < 0.f)
				localT += cycle;
		}

		for (int leg = 0; leg < legCount; ++leg)
		{
			int ia, ib;
			legEndpoints(leg, ia, ib);
			Vector3 delta = pts[ib] - pts[ia];
			float dur = delta.length() * invSpeed;
			if (localT < dur)
			{
				float s = localT / dur;
				float u = 0.f, duDs = 0.f;
				EvaluateKinematicEasing(km.m_pathEasing, s, u, duDs);
				outOffset = pts[ia] + delta * u;
				outVel = delta * (duDs / dur);
				return;
			}
			localT -= dur;
			if (localT < pause)
			{
				outOffset = pts[ib];
				return;
			}
			localT -= pause;
		}
		// numerical fall-through: end of cycle
		int ia, ib;
		legEndpoints(legCount - 1, ia, ib);
		outOffset = pts[ib];
	}
}

float CPhysicsWorld::GetKinematicLocalTime(const KinematicMotionDesc& km, double simTime, bool* pFrozen)
{
	if (pFrozen)
		*pFrozen = false;
	if (!km.m_useLocalClock)
		return (float)simTime;
	if (km.m_running)
		return (float)(simTime - km.m_clockStart);
	if (pFrozen)
		*pFrozen = true;
	return km.m_frozenLocalT;
}

int CPhysicsWorld::ParsePathPoints(const char* str, std::vector<Vector3>& outPoints)
{
	outPoints.clear();
	if (!str)
		return 0;
	const char* p = str;
	while (*p)
	{
		float v[3] = { 0.f, 0.f, 0.f };
		int nComp = 0;
		while (*p && *p != ';' && nComp < 3)
		{
			while (*p == ' ' || *p == '\t' || *p == ',' || *p == '{' || *p == '}')
				++p;
			if (!*p || *p == ';')
				break;
			char* pEnd = nullptr;
			float f = (float)strtod(p, &pEnd);
			if (pEnd == p)
			{
				++p; // skip garbage
				continue;
			}
			v[nComp++] = f;
			p = pEnd;
		}
		// skip to the end of this point record
		while (*p && *p != ';')
			++p;
		if (*p == ';')
			++p;
		if (nComp == 3)
			outPoints.push_back(Vector3(v[0], v[1], v[2]));
	}
	return (int)outPoints.size();
}

bool CPhysicsWorld::EvaluateKinematicMotion(const KinematicMotionDesc& km, float t, Vector3& outOrigin, Quaternion& outRot, Vector3& outLinVel, Vector3& outAngVel)
{
	{
		Vector3 newOrigin = km.m_baseOrigin;
		Quaternion newRot = km.m_baseRot;
		Vector3 linVel = Vector3::ZERO;
		Vector3 angVel = Vector3::ZERO;
		if (km.m_mode == KinematicMotion_None)
		{
			outOrigin = newOrigin;
			outRot = newRot;
			outLinVel = linVel;
			outAngVel = angVel;
			return false;
		}

		if (km.m_mode == KinematicMotion_Rotate)
		{
			float angle = km.m_speed * t + km.m_phaseOffset;
			Quaternion deltaQ;
			deltaQ.FromAngleAxis(Radian(angle), km.m_axis);
			newRot = km.m_baseRot * deltaQ;
			newRot.normalise();

			Matrix4 baseRotMat, newRotMat;
			km.m_baseRot.ToRotationMatrix(baseRotMat, Vector3::ZERO);
			newRot.ToRotationMatrix(newRotMat, Vector3::ZERO);
			Vector3 worldAxis = km.m_axis * baseRotMat;
			angVel = worldAxis * km.m_speed;

			if (km.m_localPivot.squaredLength() > 1e-6f)
			{
				Vector3 worldAnchor = km.m_baseOrigin + (km.m_localPivot * baseRotMat);
				Vector3 rNow = -(km.m_localPivot * newRotMat);
				newOrigin = worldAnchor + rNow;
				linVel = angVel.crossProduct(rNow);
			}
		}
		else if (km.m_mode == KinematicMotion_PingPong)
		{
			float dist = km.m_linearOffset.length();
			if (dist > 1e-4f && km.m_speed > 1e-4f)
			{
				float moveDur = dist / km.m_speed;
				float halfCycle = moveDur + km.m_pauseTime;
				float fullCycle = 2.f * halfCycle;
				float localT = std::fmod(t + km.m_phaseOffset * fullCycle, fullCycle);
				if (localT < 0.f)
					localT += fullCycle;

				float u = 0.f;
				float duDt = 0.f;
				if (localT < moveDur)
				{
					float s = localT / moveDur;
					// Smooth cosine easing near endpoints for comfortable player platform carry
					u = 0.5f * (1.f - std::cos(s * MATH_PI));
					duDt = (0.5f * MATH_PI / moveDur) * std::sin(s * MATH_PI);
				}
				else if (localT < halfCycle)
				{
					u = 1.f;
					duDt = 0.f;
				}
				else if (localT < halfCycle + moveDur)
				{
					float s = (localT - halfCycle) / moveDur;
					u = 0.5f * (1.f + std::cos(s * MATH_PI));
					duDt = -(0.5f * MATH_PI / moveDur) * std::sin(s * MATH_PI);
				}
				else
				{
					u = 0.f;
					duDt = 0.f;
				}
				newOrigin = km.m_baseOrigin + km.m_linearOffset * u;
				linVel = km.m_linearOffset * duDt;
			}
		}
		else if (km.m_mode == KinematicMotion_Pendulum)
		{
			float omegaFreq = (2.f * MATH_PI) / (std::max)(0.05f, km.m_period);
			float phase = omegaFreq * t + km.m_phaseOffset * 2.f * MATH_PI;
			float angle = km.m_maxAngle * std::sin(phase);
			float dAngleDt = km.m_maxAngle * omegaFreq * std::cos(phase);

			Quaternion deltaQ;
			deltaQ.FromAngleAxis(Radian(angle), km.m_axis);
			newRot = km.m_baseRot * deltaQ;
			newRot.normalise();

			Matrix4 baseRotMat, newRotMat;
			km.m_baseRot.ToRotationMatrix(baseRotMat, Vector3::ZERO);
			newRot.ToRotationMatrix(newRotMat, Vector3::ZERO);
			Vector3 worldAxis = km.m_axis * baseRotMat;
			angVel = worldAxis * dAngleDt;

			Vector3 worldAnchor = km.m_baseOrigin + (km.m_localPivot * baseRotMat);
			Vector3 rNow = -(km.m_localPivot * newRotMat);
			newOrigin = worldAnchor + rNow;
			linVel = angVel.crossProduct(rNow);
		}
		else if (km.m_mode == KinematicMotion_Path)
		{
			Vector3 offset, vel;
			EvaluateKinematicPath(km, t, offset, vel);
			newOrigin = km.m_baseOrigin + offset;
			linVel = vel;
		}

		outOrigin = newOrigin;
		outRot = newRot;
		outLinVel = linVel;
		outAngVel = angVel;
		return true;
	}
}

void CPhysicsWorld::StepKinematicControllers(double dTime)
{
	if (m_mapKinematicMotions.empty())
		return;

	for (auto& kv : m_mapKinematicMotions)
	{
		IParaPhysicsActor* actor = kv.first;
		const KinematicMotionDesc& km = kv.second;
		if (!actor || km.m_mode == KinematicMotion_None)
			continue;

		// legacy controllers (no local clock) evaluate at exactly (float)m_dSimulationTime as before
		bool bFrozen = false;
		const float t = GetKinematicLocalTime(km, m_dSimulationTime, &bFrozen);
		Vector3 newOrigin, linVel, angVel;
		Quaternion newRot;
		EvaluateKinematicMotion(km, t, newOrigin, newRot, linVel, angVel);
		if (bFrozen)
		{
			linVel = Vector3::ZERO;
			angVel = Vector3::ZERO;
		}

		Matrix4 worldMat;
		newRot.ToRotationMatrix(worldMat, newOrigin);
		actor->SetWorldTransform((const PARAMATRIX*)&worldMat);
		actor->SetLinearVelocity(PARAVECTOR3(linVel.x, linVel.y, linVel.z));
		actor->SetAngularVelocity(PARAVECTOR3(angVel.x, angVel.y, angVel.z));

		CBaseObject* obj = (CBaseObject*)(actor->GetUserData());
		if (obj)
		{
			SyncActorTransformToObject(actor, obj);
		}
	}
}

namespace
{
	void CPhysicsWorld_OnPhysicsSubstep(void* pUserData, float fFixedTimeStep, float fTimeOffsetFromStepEnd, int /*nIndex*/, int /*nCount*/)
	{
		if (pUserData)
			((ParaEngine::CPhysicsWorld*)pUserData)->OnPhysicsSubstep(fFixedTimeStep, fTimeOffsetFromStepEnd);
	}

	void ExtractPhysicsActorWorldPose(ParaEngine::IParaPhysicsActor* actor, ParaEngine::Vector3& outOrigin, ParaEngine::Quaternion& outRot)
	{
		alignas(16) ParaEngine::Matrix4 mat;
		mat.identity();
		actor->GetWorldTransform((ParaEngine::PARAMATRIX*)&mat);
		outOrigin = mat.getTrans();
		mat.setTrans(ParaEngine::Vector3::ZERO);
		outRot.FromRotationMatrix(mat);
		outRot.normalise();
	}
}

void CPhysicsWorld::ResetSimulationTime(double t)
{
	m_dSimulationTime = t;
	for (auto& kv : m_mapActorFramePoses)
	{
		kv.second.m_hasPrev = false;
	}
	// Re-arm per-controller clocks: trigger-started controllers wait for StartKinematicMotion again,
	// other running local-clock controllers restart from local t = 0.
	for (auto& kv : m_mapKinematicMotions)
	{
		KinematicMotionDesc& km = kv.second;
		if (!km.m_useLocalClock)
			continue;
		if (km.m_startOnTrigger)
		{
			km.m_running = false;
			km.m_frozenLocalT = 0.f;
		}
		else if (km.m_running)
		{
			km.m_clockStart = t;
		}
	}
	m_physicsEvents.clear();
}

bool CPhysicsWorld::IsValidDynamicActor(IParaPhysicsActor* actor, uint64_t* outUid) const
{
	if (!actor || m_mapDynamicActors.find(actor) == m_mapDynamicActors.end())
		return false;
	if (outUid)
	{
		auto it = m_mapActorFramePoses.find(actor);
		*outUid = (it != m_mapActorFramePoses.end()) ? it->second.m_uid : 0;
	}
	return true;
}

bool CPhysicsWorld::GetActorFrameDelta(IParaPhysicsActor* actor, uint64_t expectedUid,
	Vector3& prevOrigin, Quaternion& prevRot, Vector3& curOrigin, Quaternion& curRot) const
{
	if (!actor || m_mapDynamicActors.find(actor) == m_mapDynamicActors.end())
		return false;
	auto it = m_mapActorFramePoses.find(actor);
	if (it == m_mapActorFramePoses.end() || !it->second.m_hasPrev)
		return false;
	if (expectedUid != 0 && it->second.m_uid != expectedUid)
		return false;
	prevOrigin = it->second.m_prevOrigin;
	prevRot = it->second.m_prevRot;
	curOrigin = it->second.m_curOrigin;
	curRot = it->second.m_curRot;
	return true;
}

bool CPhysicsWorld::GetActorPointVelocity(IParaPhysicsActor* actor, const Vector3& worldPoint, Vector3& outVel,
	bool* pIsKinematic, bool* pIsStatic) const
{
	outVel = Vector3::ZERO;
	if (!actor || m_mapDynamicActors.find(actor) == m_mapDynamicActors.end())
		return false;
	if (pIsKinematic)
		*pIsKinematic = actor->IsKinematicObject();
	if (pIsStatic)
		*pIsStatic = actor->IsStaticObject();

	PARAVECTOR3 o = actor->GetOrigin();
	PARAVECTOR3 lv = actor->GetLinearVelocity();
	PARAVECTOR3 av = actor->GetAngularVelocity();
	Vector3 origin(o.x, o.y, o.z);
	Vector3 linVel(lv.x, lv.y, lv.z);
	Vector3 angVel(av.x, av.y, av.z);
	Vector3 relPos = worldPoint - origin;
	outVel = linVel + angVel.crossProduct(relPos);
	return true;
}

void CPhysicsWorld::StepSimulation(double dTime)
{
	++m_nBlockFrameId;
	
	if (IsDynamicsSimulationEnabled())
	{
		const auto stepClockStart = std::chrono::steady_clock::now();

		// Snapshot pre-step poses from last completed step so both kinematic controllers,
		// script SetKinematicTransform calls, and physics dynamic substeps yield exact frame deltas.
		for (IParaPhysicsActor* actor : m_mapDynamicActors)
		{
			if (!actor)
				continue;
			ActorFramePose& pose = m_mapActorFramePoses[actor];
			if (pose.m_uid == 0)
				pose.m_uid = m_nextActorPoseUid++;
			if (pose.m_hasPrev)
			{
				pose.m_prevOrigin = pose.m_curOrigin;
				pose.m_prevRot = pose.m_curRot;
			}
			else
			{
				ExtractPhysicsActorWorldPose(actor, pose.m_prevOrigin, pose.m_prevRot);
				pose.m_curOrigin = pose.m_prevOrigin;
				pose.m_curRot = pose.m_prevRot;
			}
		}

		m_dSimulationTime += dTime;
		StepKinematicControllers(dTime);

		IParaPhysicsActor_Map_Type::iterator itCurCP = m_mapDynamicActors.begin();
		IParaPhysicsActor_Map_Type::iterator itEndCP = m_mapDynamicActors.end();

		// check load terrain physics blocks near all dynamic actors
		BlockWorldClient* pWorld = BlockWorldClient::GetInstance();
		bool isAutoPhysicsBlock = pWorld ? pWorld->IsAutoPhysics() : false;
		
		if (isAutoPhysicsBlock)
		{
			if (m_pPhysicsWorld)
				m_pPhysicsWorld->BeginBatchActors();

			CShapeAABB aabb;
			for (itCurCP = m_mapDynamicActors.begin(); itCurCP != itEndCP; itCurCP++)
			{
				IParaPhysicsActor* actor = *itCurCP;
				CBaseObject* obj = (CBaseObject*)(actor->GetUserData());
				
				if (obj && !actor->IsStaticOrKinematicObject())
				{
					// Stream terrain around the physics pose, including the chassis corners.
					// The rendered object may still have the previous frame's bounds.
					PARAVECTOR3 boundsMin, boundsMax;
					if (actor->GetAabb(boundsMin, boundsMax))
						aabb.SetMinMax(Vector3(boundsMin.x, boundsMin.y, boundsMin.z),
							Vector3(boundsMax.x, boundsMax.y, boundsMax.z));
					else
						obj->GetAABB(&aabb);
					PARAVECTOR3 lv = actor->GetLinearVelocity();
					float speed = std::sqrt(lv.x * lv.x + lv.y * lv.y + lv.z * lv.z);
					bool isVehicle = (GetVehicleByActor(actor) != nullptr);
					if (isVehicle || speed > 5.0f)
					{
						Vector3 vMin, vMax;
						aabb.GetMin(vMin);
						aabb.GetMax(vMax);
						float horizPad = (std::min)(4.0f, 0.75f + speed * (float)(std::max)(0.016, dTime) * 1.5f);
						float downPad = isVehicle ? 1.75f : horizPad;
						vMin.x -= horizPad;
						vMin.y -= downPad;
						vMin.z -= horizPad;
						vMax.x += horizPad;
						vMax.y += horizPad;
						vMax.z += horizPad;
						aabb.SetMinMax(vMin, vMax);
						LoadPhysicsBlock(&aabb, m_nBlockFrameId, 0.25f);
					}
					else
					{
						LoadPhysicsBlock(&aabb, m_nBlockFrameId);
					}
				}
			}

			if (m_pPhysicsWorld)
				m_pPhysicsWorld->EndBatchActors();
		}

		if (m_pPhysicsWorld)
		{
			PERF1("Dynamic Physics");
			// pre-tick hook: per-substep kinematic poses (anti-tunnelling) and force zones
			m_pPhysicsWorld->SetSubstepCallback(&CPhysicsWorld_OnPhysicsSubstep, this);
			m_pPhysicsWorld->StepSimulation((float)dTime);
		}

		// Re-lock kinematic controllers to exact render-frame m_dSimulationTime pose after substeps
		// so visual mesh, raycast broadphase AABB, and platform delta carry agree to sub-millimeter precision.
		StepKinematicControllers(0.0);

		// Update transforms for active dynamic actors and record post-step poses
		std::vector<IParaPhysicsActor*> fallenActors;
		const bool bCheckMinY = (m_fPhysicsMinY > -1e8f);
		for (itCurCP = m_mapDynamicActors.begin(); itCurCP != itEndCP; itCurCP++)
		{
			IParaPhysicsActor* actor = *itCurCP;
			if (!actor)
				continue;
			
			const bool bIsDynamicBody = !actor->IsStaticOrKinematicObject();
			if (bIsDynamicBody)
			{
				int activationState = actor->GetActivationState();
				if (activationState != 2) // Skip ISLAND_SLEEPING actors
				{
					CBaseObject* obj = (CBaseObject*)(actor->GetUserData());
					if (obj)
					{
						SyncActorTransformToObject(actor, obj);
					}
				}
			}

			ActorFramePose& pose = m_mapActorFramePoses[actor];
			if (pose.m_uid == 0)
				pose.m_uid = m_nextActorPoseUid++;
			Vector3 curO;
			Quaternion curQ;
			ExtractPhysicsActorWorldPose(actor, curO, curQ);
			float qDot = pose.m_prevRot.x * curQ.x + pose.m_prevRot.y * curQ.y + pose.m_prevRot.z * curQ.z + pose.m_prevRot.w * curQ.w;
			if (qDot < 0.f)
			{
				// Keep the same rotation when crossing quaternion hemispheres.
				// Reordering components here would also rotate the platform rider.
				curQ = -curQ;
			}
			pose.m_curOrigin = curO;
			pose.m_curRot = curQ;
			pose.m_hasPrev = true;

			if (bCheckMinY && bIsDynamicBody && curO.y < m_fPhysicsMinY)
			{
				fallenActors.push_back(actor);
			}
		}

		// Remove stale physics blocks using wrap-safe unsigned age arithmetic (fixes int16_t 9-minute wrap spike)
		if (isAutoPhysicsBlock)
		{
			auto it = m_mapPhysicsBlocks.begin();
			while (it != m_mapPhysicsBlocks.end())
			{
				if ((uint32_t)(m_nBlockFrameId - it->second->GetFrameId()) > m_nBlockUnloadGraceFrames)
				{
					it = m_mapPhysicsBlocks.erase(it);
				}
				else
				{
					++it;
				}
			}
		}

		UpdatePhysicsEvents();

		// Unload dynamic bodies that fell below PhysicsMinY so they do not fall forever or stretch broadphase trees
		if (!fallenActors.empty())
		{
			CSceneObject* pScene = CGlobals::GetScene();
			const bool bIsGlobalSceneWorld = (pScene != nullptr && pScene->GetPhysicsWorld() == this);
			for (IParaPhysicsActor* fallenActor : fallenActors)
			{
				if (!fallenActor || m_mapDynamicActors.find(fallenActor) == m_mapDynamicActors.end())
					continue;
				const std::string actorName = GetActorName(fallenActor);
				const float finalY = fallenActor->GetOrigin().y;
				PushPhysicsEvent("fallOut", actorName, "", finalY);

				CBaseObject* obj = (CBaseObject*)(fallenActor->GetUserData());
				if (bIsGlobalSceneWorld && obj && obj->GetDynamicPhysicsActor() == fallenActor)
				{
					obj->EnableDynamicPhysics(false);
				}
				if (m_mapDynamicActors.find(fallenActor) != m_mapDynamicActors.end())
				{
					ReleaseActor(fallenActor);
				}
			}
		}

		const auto stepClockEnd = std::chrono::steady_clock::now();
		m_fLastStepTimeMs = std::chrono::duration<float, std::milli>(stepClockEnd - stepClockStart).count();
	}
}

IParaPhysicsActor* ParaEngine::CPhysicsWorld::CreateDynamicMesh(CBaseObject* obj)
{
	if (!obj)
		return NULL;
	GetPhysicsInterface();
	if (!m_pPhysicsWorld)
		return NULL;

	ParaPhysicsSimpleShapeDesc desc;
	desc.m_shape = obj->GetPhysicsShape();
	if (desc.m_shape.empty())
		desc.m_shape = "box";

	bool bHasModel = false;
	CParaXModel* pParaXModel = NULL;
	auto pAsset = obj->GetPrimaryAsset();
	float fScale = obj->GetScaling();
	Vector3 vScaleVec(fScale, fScale, fScale);
	float halfHeightUnscaled = 0.5f;

	if (pAsset && pAsset->GetType() == AssetEntity::parax)
	{
		pParaXModel = ((ParaXEntity*)pAsset)->GetModel();
		if (pParaXModel != 0)
		{
			Vector3 vMin = pParaXModel->GetHeader().minExtent;
			Vector3 vMax = pParaXModel->GetHeader().maxExtent;
			halfHeightUnscaled = vMax.y * 0.5f;
			desc.m_halfWidth = max(abs(vMax.x), abs(vMin.x)) * fScale;
			desc.m_halfHeight = halfHeightUnscaled * fScale;
			desc.m_halfLength = max(abs(vMax.z), abs(vMin.z)) * fScale;
			bHasModel = true;
		}
	}
	if (!bHasModel)
		return NULL; // model is not ready, such as not loaded from disk. 

	IParaPhysicsShape* pShape = NULL;
	std::string requestedShape = desc.m_shape;
	if (requestedShape == "auto")
	{
		requestedShape = (!pParaXModel->GetPhysicsBoxes().empty()) ? "compound" : "box";
	}

	// Look up cached dynamic shape for compound / convex shapes
	if (requestedShape == "compound" || requestedShape == "convex")
	{
		for (const auto& cached : m_listDynamicShapes)
		{
			if (cached.m_pAsset == pAsset && cached.m_shapeType == requestedShape &&
				(cached.m_vScale - vScaleVec).squaredLength() < FLT_TOLERANCE)
			{
				pShape = cached.m_pShape;
				break;
			}
		}

		if (!pShape)
		{
			if (requestedShape == "compound" && !pParaXModel->GetPhysicsBoxes().empty())
			{
				const auto& boxes = pParaXModel->GetPhysicsBoxes();
				std::vector<ParaPhysicsCompoundChildDesc> children;
				children.reserve(boxes.size());
				for (const auto& b : boxes)
				{
					ParaPhysicsCompoundChildDesc cd;
					cd.m_shape = "box";
					cd.m_halfExtents = PARAVECTOR3(b.m_halfExtents.x * fScale, b.m_halfExtents.y * fScale, b.m_halfExtents.z * fScale);
					Vector3 shifted = (b.m_center - Vector3(0.f, halfHeightUnscaled, 0.f)) * fScale;
					cd.m_localOrigin = PARAVECTOR3(shifted.x, shifted.y, shifted.z);
					children.push_back(cd);
				}
				pShape = m_pPhysicsWorld->CreateCompoundShape(children.data(), (int)children.size());
			}
			else if (pParaXModel->m_origVertices && pParaXModel->GetObjectNum().nVertices > 0)
			{
				int nVerts = (int)pParaXModel->GetObjectNum().nVertices;
				int step = (nVerts > 512) ? (nVerts / 512) : 1;
				std::vector<PARAVECTOR3> pts;
				pts.reserve(nVerts / step + 1);
				for (int i = 0; i < nVerts; i += step)
				{
					const Vector3& vp = pParaXModel->m_origVertices[i].pos;
					pts.push_back(PARAVECTOR3(vp.x, vp.y - halfHeightUnscaled, vp.z));
				}
				pShape = m_pPhysicsWorld->CreateConvexHullShape(pts.data(), (int)pts.size(), PARAVECTOR3(fScale, fScale, fScale));
			}

			if (pShape)
			{
				CachedDynamicShape entry;
				entry.m_pAsset = pAsset;
				entry.m_shapeType = requestedShape;
				entry.m_vScale = vScaleVec;
				entry.m_pShape = pShape;
				m_listDynamicShapes.push_back(entry);
			}
		}
	}

	if (!pShape)
	{
		desc.m_shape = (requestedShape == "compound" || requestedShape == "convex") ? "box" : requestedShape;
		pShape = m_pPhysicsWorld->CreateSimpleShape(desc);
	}
	if (!pShape)
		return NULL;
	ParaPhysicsActorDesc ActorDesc;
	ActorDesc.m_group = obj->GetPhysicsGroup();
	// honor per-object PhysicsGroupMask (default 0xffffffff => -1, collide with everything as before)
	ActorDesc.m_mask = (short)(obj->GetPhysicsGroupMask() & 0xffff);
	ActorDesc.m_mass = 1.0f;
	ActorDesc.m_pShape = pShape;

	// set world position
	Matrix4 localMat;
	Vector3 vCenter(0, desc.m_halfHeight / obj->GetScaling(), 0);
	obj->GetLocalTransform(&localMat);
	vCenter = vCenter * localMat;
	auto vPos = obj->GetPosition();
	ActorDesc.m_origin = PARAVECTOR3((float)(vPos.x + vCenter.x), (float)(vPos.y + vCenter.y), (float)(vPos.z + vCenter.z));

	// set world local rotation matrix
	Vector3 vScale, vTrans;
	Quaternion quat;
	ParaMatrixDecompose(&vScale, &quat, &vTrans, &localMat);
	quat.ToRotationMatrix((Matrix3&)ActorDesc.m_rotation);

	IParaPhysicsActor* pActor = m_pPhysicsWorld->CreateActor(ActorDesc);
	if (!pActor)
		return NULL;
	pActor->SetUserData(obj);
	m_mapDynamicActors.insert(pActor);
	{
		ActorFramePose& pose = m_mapActorFramePoses[pActor];
		pose.m_uid = m_nextActorPoseUid++;
		ExtractPhysicsActorWorldPose(pActor, pose.m_prevOrigin, pose.m_prevRot);
		pose.m_curOrigin = pose.m_prevOrigin;
		pose.m_curRot = pose.m_prevRot;
		pose.m_hasPrev = true;
	}
	// default auto-CCD for small fast bodies (min extent < 0.5m); model default property may override it
	ApplyAutoCCD(pActor, true, true);
	if (pParaXModel && !pParaXModel->GetDefaultPhysicsProperty().empty())
	{
		SetActorPhysicsProperty(pActor, pParaXModel->GetDefaultPhysicsProperty().c_str());
	}
	return pActor;
}

IParaPhysicsActor* ParaEngine::CPhysicsWorld::CreateDynamicShape(CBaseObject* obj)
{
	ParaPhysicsSimpleShapeDesc desc;
	desc.m_shape = obj->GetPhysicsShape();

	float fRadius = obj->GetPhysicsRadius();
	float fHeight = obj->GetPhysicsHeight();
	
	if (fRadius <= 0.f || fHeight <= 0.f)
		return NULL; // invalid dimensions
	
	float fScale = obj->GetScaling();
	desc.m_halfWidth = fRadius; // without scaling
	desc.m_halfHeight = fHeight * 0.5f;
	desc.m_halfLength = fRadius;

	IParaPhysicsShape* pShape = m_pPhysicsWorld->CreateSimpleShape(desc);
	if (!pShape)
		return NULL;
	
	ParaPhysicsActorDesc ActorDesc;
	ActorDesc.m_group = obj->GetPhysicsGroup();
	ActorDesc.m_mask = (short)(obj->GetPhysicsGroupMask() & 0xffff);
	ActorDesc.m_mass = 1.0f;
	ActorDesc.m_pShape = pShape;

	// set world position
	Matrix4 localMat;
	Vector3 vCenter(0, desc.m_halfHeight / obj->GetScaling(), 0);
	obj->GetLocalTransform(&localMat);
	vCenter = vCenter * localMat;
	auto vPos = obj->GetPosition();
	ActorDesc.m_origin = PARAVECTOR3((float)(vPos.x + vCenter.x), (float)(vPos.y + vCenter.y), (float)(vPos.z + vCenter.z));

	// set world local rotation matrix
	Vector3 vScale, vTrans;
	Quaternion quat;
	ParaMatrixDecompose(&vScale, &quat, &vTrans, &localMat);
	quat.ToRotationMatrix((Matrix3&)ActorDesc.m_rotation);

	IParaPhysicsActor* pActor = m_pPhysicsWorld->CreateActor(ActorDesc);
	if (!pActor)
		return NULL;
	pActor->SetUserData(obj);
	m_mapDynamicActors.insert(pActor);
	{
		ActorFramePose& pose = m_mapActorFramePoses[pActor];
		pose.m_uid = m_nextActorPoseUid++;
		ExtractPhysicsActorWorldPose(pActor, pose.m_prevOrigin, pose.m_prevRot);
		pose.m_curOrigin = pose.m_prevOrigin;
		pose.m_curRot = pose.m_prevRot;
		pose.m_hasPrev = true;
	}
	ApplyAutoCCD(pActor, true, true);
	return pActor;
}

namespace
{
	inline bool IsSolidFullCubeObstruction(CBlockWorld* pWorld, uint16_t bx, int16_t by, uint16_t bz)
	{
		if (by < BlockConfig::MinBlockY || by > BlockConfig::MaxBlockY)
			return false;
		Block* nb = pWorld->GetBlock(bx, by, bz);
		if (!nb)
			return false;
		const BlockTemplate* tpl = nb->GetTemplate();
		if (!tpl)
			return false;
		constexpr uint32_t kRequired = BlockTemplate::batt_obstruction | BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel;
		constexpr uint32_t kMask = kRequired | BlockTemplate::batt_customModel | BlockTemplate::batt_invisible;
		return tpl->IsMatchAttributes(kMask, kRequired);
	}
}

void ParaEngine::CPhysicsWorld::ApplyCachedBlockTemplateProperty(IParaPhysicsActor* actor, uint16_t tplId, const std::string& rawProp)
{
	if (!actor || rawProp.empty())
		return;

	auto it = m_blockTemplatePropCache.find(tplId);
	if (it == m_blockTemplatePropCache.end() || it->second.m_rawProperty != rawProp)
	{
		CachedBlockTemplatePhysProp entry;
		entry.m_rawProperty = rawProp;
		entry.m_isEmpty = rawProp.empty();
		if (!entry.m_isEmpty)
		{
			NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(rawProp.c_str(), (int)rawProp.size());
			if (msg.GetType() == NPL::NPLObjectBase::NPLObjectType_Table)
			{
				int fieldCount = 0;
				for (auto fIt = msg.begin(); fIt != msg.end(); ++fIt)
					++fieldCount;

				int recognizedCount = 0;
				if (msg["Friction"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				{
					entry.m_hasFriction = true;
					entry.m_friction = (float)(double)msg["Friction"];
					++recognizedCount;
				}
				if (msg["Restitution"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				{
					entry.m_hasRestitution = true;
					entry.m_restitution = (float)(double)msg["Restitution"];
					++recognizedCount;
				}
				entry.m_isSimpleMaterialOnly = (recognizedCount == fieldCount);
			}
			else
			{
				entry.m_isEmpty = true;
			}
		}
		it = m_blockTemplatePropCache.insert_or_assign(tplId, std::move(entry)).first;
	}

	const CachedBlockTemplatePhysProp& cached = it->second;
	if (cached.m_isEmpty)
		return;
	if (cached.m_isSimpleMaterialOnly)
	{
		if (cached.m_hasFriction)
			actor->SetFriction(cached.m_friction);
		if (cached.m_hasRestitution)
			actor->SetRestitution(cached.m_restitution);
	}
	else
	{
		SetActorPhysicsProperty(actor, cached.m_rawProperty.c_str());
	}
}

void ParaEngine::CPhysicsWorld::LoadPhysicsBlock(CShapeAABB* aabb, uint32_t frameId, float extend)
{
	Vector3 min, max;
	aabb->GetMin(min);
	aabb->GetMax(max);
	min -= extend;  // extend for next frame's possible distance
	max += extend;
	
	CBlockWorld* pBlockWorld = BlockWorldClient::GetInstance();
	if (!pBlockWorld)
		return;
	const auto& coordinates = pBlockWorld->GetCoordinates();
	if (!coordinates.IsUnit())
	{
		min.y -= coordinates.offsetY;
		max.y -= coordinates.offsetY;
		const float inverse = float(coordinates.inverse);
		min *= inverse;
		max *= inverse;
	}

	int16_t min_x = (int16_t)std::floor(min.x);
	int min_y = (std::max<int>)(BlockConfig::MinBlockY, (int)std::floor(min.y));
	int16_t min_z = (int16_t)std::floor(min.z);
	int16_t max_x = (int16_t)std::floor(max.x);
	int max_y = (std::min<int>)(BlockConfig::MaxBlockY, (int)std::floor(max.y));
	int16_t max_z = (int16_t)std::floor(max.z);
	
	if (min_x < 0 || min_z < 0) return;

	for (int16_t bx = min_x; bx <= max_x; bx++)
	{
		for (int16_t by = min_y; by <= max_y; by++)
		{
			for (int16_t bz = min_z; bz <= max_z; bz++)
			{
				// Skip completely buried interior blocks sealed on all 6 faces by solid full cubes
				if (bx > 0 && bz > 0 && by > BlockConfig::MinBlockY && by < BlockConfig::MaxBlockY &&
					IsSolidFullCubeObstruction(pBlockWorld, (uint16_t)bx, (int16_t)(by + 1), (uint16_t)bz) &&
					IsSolidFullCubeObstruction(pBlockWorld, (uint16_t)bx, (int16_t)(by - 1), (uint16_t)bz) &&
					IsSolidFullCubeObstruction(pBlockWorld, (uint16_t)(bx - 1), by, (uint16_t)bz) &&
					IsSolidFullCubeObstruction(pBlockWorld, (uint16_t)(bx + 1), by, (uint16_t)bz) &&
					IsSolidFullCubeObstruction(pBlockWorld, (uint16_t)bx, by, (uint16_t)(bz - 1)) &&
					IsSolidFullCubeObstruction(pBlockWorld, (uint16_t)bx, by, (uint16_t)(bz + 1)))
				{
					continue;
				}

				std::shared_ptr<CPhysicsBlock> pBlock = LoadPhysicsBlock(bx, by, bz);
				if (pBlock != nullptr)
				{
					pBlock->SetFrameId(frameId);
				}
			}
		}
	}
}

std::shared_ptr<CPhysicsBlock> ParaEngine::CPhysicsWorld::LoadPhysicsBlock(uint16_t bx, int16_t by, uint16_t bz)
{
	CBlockWorld* pWorld = BlockWorldClient::GetInstance();
	if (!pWorld)
		return nullptr;
	
	Block* pBlock = pWorld->GetBlock(bx, by, bz);
	
	if (!pBlock)
	{
		uint64_t id = CPhysicsBlock::PackID(bx, by, bz);
		m_mapPhysicsBlocks.erase(id);
		return nullptr;
	}
	BlockTemplate* pTemplate = pBlock->GetTemplate();

	// Early rejection: check if block template allows physics before expensive lookups
	if (!pTemplate || !pTemplate->IsMatchAttribute(BlockTemplate::batt_obstruction))
	{
		return nullptr;
	}
	

	uint16_t blockData = pBlock->GetUserData();
	uint16_t tplId = pTemplate->GetID();
	uint32_t key = (blockData << 16) + tplId;
	uint64_t id = CPhysicsBlock::PackID(bx, by, bz);

	auto it = m_mapPhysicsBlocks.find(id);
	if (it != m_mapPhysicsBlocks.end())
	{
		std::shared_ptr<CPhysicsBlock>& pBlock = it->second;
		if (pBlock->GetKey() == key)
		{
			// Block exists and hasn't changed
			if (!pBlock->IsLoaded())
			{
				BlockModel& model = pTemplate->GetBlockModel(pWorld, bx, by, bz, blockData);
				pBlock->Load(model, m_pPhysicsWorld, &m_blockShapeIndexMap, &m_blockShapeList);
				ApplyCachedBlockTemplateProperty(pBlock->GetActor(), tplId, pTemplate->GetPhysicsProperty());
			}
			return pBlock;
		}
		// Block changed, remove old one
		m_mapPhysicsBlocks.erase(it);
	}

	// Create new physics block
	BlockModel& model = pTemplate->GetBlockModel(pWorld, bx, by, bz, blockData);
	std::shared_ptr<CPhysicsBlock> newBlock = std::make_shared<CPhysicsBlock>(id, key);
	newBlock->Load(model, m_pPhysicsWorld, &m_blockShapeIndexMap, &m_blockShapeList);
	ApplyCachedBlockTemplateProperty(newBlock->GetActor(), tplId, pTemplate->GetPhysicsProperty());
	m_mapPhysicsBlocks.insert(std::make_pair(id, newBlock));

	return newBlock;
}

/**
* please note that multiple mesh actor may be created.
*/
IParaPhysicsActor* ParaEngine::CPhysicsWorld::CreateStaticMesh(MeshEntity* ppMesh, const Matrix4& globalMat, uint32 nShapeGroup /*= 0*/, vector<IParaPhysicsActor*>* pOutputPhysicsActor /*= NULL*/, void* pUserData/*=NULL*/)
{
	if (!ppMesh->IsValid() || ppMesh->GetMesh() == 0 || m_pPhysicsWorld == 0)
		return NULL;
	TriangleMeshShape* MeshShape = NULL;

	/** Get the scaling factor from globalMat.
	* since we need to create separate physics mesh with different scaling factors even for the same mesh model.
	* it is assumed that components of globalMat satisfies the following equation:
	* |(globalMat._11, globalMat._12, globalMat._13)| = 1;
	* |(globalMat._21, globalMat._22, globalMat._23)| = 1;
	* |(globalMat._31, globalMat._32, globalMat._33)| = 1;
	*/
	float fScalingX, fScalingY, fScalingZ;
	Math::GetMatrixScaling(globalMat, &fScalingX, &fScalingY, &fScalingZ);

	// TODO: use a sorted set to store the shape list. it is more efficient
	TriangleMeshShape_Map_Type::iterator itCurCP, itEndCP = m_listMeshShapes.end();

	for (itCurCP = m_listMeshShapes.begin(); itCurCP != itEndCP; ++itCurCP)
	{
		if ((*itCurCP)->m_pMeshEntity == ppMesh)
		{
			// keep mesh for every scale level
			Vector3 vScale = (*itCurCP)->m_vScale;
			if (Vector3(vScale.x - fScalingX, vScale.y - fScalingY, vScale.z - fScalingZ).squaredLength() < FLT_TOLERANCE)
			{
				MeshShape = (*itCurCP);
				break;
			}
		}
	}

	if (MeshShape == NULL)
	{
		// get physics mesh data to pSysMesh with only vertex position vector
		DWORD dwNumVx = 0;
		Vector3* verts = NULL;
		DWORD dwNumFaces = 0;
		WORD* indices = NULL;
		if (ppMesh->GetMesh() == 0)
			return NULL;
		int nMeshGroup = -1;

		while ((nMeshGroup = ppMesh->GetMesh()->GetNextPhysicsGroupID(nMeshGroup)) >= 0)
		{
			SAFE_DELETE_ARRAY(indices);
			if (!SUCCEEDED(ppMesh->GetMesh()->ClonePhysicsMesh((verts == NULL) ? &dwNumVx : NULL, (verts == NULL) ? (&verts) : NULL, &dwNumFaces, &indices, &nMeshGroup))
				|| dwNumFaces == 0)
			{
				if (MeshShape == NULL)
				{
					SAFE_DELETE_ARRAY(verts);
					SAFE_DELETE_ARRAY(indices);
					// physics mesh can not be loaded either because of an internal error or the mesh does not contain any physics faces.
					return NULL;
				}
				else
					continue;
			}

			/// if the shape has not been created from MeshEntity, we will create it, and add to the shape list for reuse later
			if (MeshShape == NULL)
			{
				MeshShape = new TriangleMeshShape();
				MeshShape->m_pMeshEntity = ppMesh;
				MeshShape->m_vScale = Vector3(fScalingX, fScalingY, fScalingZ);
				m_listMeshShapes.push_back(MeshShape);

				// scale the vertex if necessary
				if (Vector3(fScalingX - 1.0f, fScalingY - 1.0f, fScalingZ - 1.0f).squaredLength() > FLT_TOLERANCE)
				{
					for (DWORD i = 0; i < dwNumVx; ++i)
					{
						// scale each vertex before hand
						verts[i].x *= fScalingX;
						verts[i].y *= fScalingY;
						verts[i].z *= fScalingZ;
					}
				}
			}

			// Create descriptor for triangle mesh
			ParaPhysicsTriangleMeshDesc trimeshDesc;
			trimeshDesc.m_numVertices = dwNumVx;
			trimeshDesc.m_numTriangles = dwNumFaces;
			trimeshDesc.m_pointStrideBytes = sizeof(PARAVECTOR3);
			trimeshDesc.m_triangleStrideBytes = 3 * sizeof(int16);
			trimeshDesc.m_points = verts;
			trimeshDesc.m_triangles = indices;
			trimeshDesc.m_flags = 0;

			// Cooking from memory

			MeshShape->m_pShapes.push_back(SubMeshPhysicsShape(m_pPhysicsWorld->CreateTriangleMeshShape(trimeshDesc), nMeshGroup));
		}
		SAFE_DELETE_ARRAY(verts);
		SAFE_DELETE_ARRAY(indices);
	}
	/// Create the static actor
	if (MeshShape != NULL && !(MeshShape->m_pShapes.empty()))
	{
		// Generate report
		if (CGlobals::WillGenReport())
		{
			CGlobals::GetReport()->SetValue("physics counts", CGlobals::GetReport()->GetValue("physics counts") + 1);
		}
		IParaPhysicsActor* pFirstActor = NULL;
		int nMeshCount = (int)MeshShape->m_pShapes.size();
		for (int i = 0; i < nMeshCount; ++i)
		{
			ParaPhysicsActorDesc ActorDesc;
			int nPhysicsGroup = MeshShape->m_pShapes[i].m_nPhysicsGroup;
			ActorDesc.m_group = (int16)((nPhysicsGroup == 0) ? (nShapeGroup) : nPhysicsGroup);
			ActorDesc.m_mask = -1;
			// this ensures a static object. 
			ActorDesc.m_mass = 0.f;
			ActorDesc.m_pShape = MeshShape->m_pShapes[i].m_pShape;
			// set global world position
			ActorDesc.m_origin = PARAVECTOR3(globalMat._41, globalMat._42, globalMat._43);

			// remove the scaling factor from the rotation matrix
			for (int i = 0; i < 3; ++i)
			{
				ActorDesc.m_rotation.m[0][i] = globalMat.m[0][i] / fScalingX;
				ActorDesc.m_rotation.m[1][i] = globalMat.m[1][i] / fScalingY;
				ActorDesc.m_rotation.m[2][i] = globalMat.m[2][i] / fScalingZ;
			}

			IParaPhysicsActor* pActor = m_pPhysicsWorld->CreateActor(ActorDesc);
			if (pActor != 0)
			{
				if (pUserData != NULL)
				{
					pActor->SetUserData(pUserData);
				}
				if (pOutputPhysicsActor != NULL)
				{
					pOutputPhysicsActor->push_back(pActor);
				}
				if (pFirstActor == NULL)
				{
					pFirstActor = pActor;
				}
			}
		}
		return pFirstActor;
	}

	return NULL;
}

IParaPhysicsActor* ParaEngine::CPhysicsWorld::CreateStaticMesh(ParaXEntity* ppMesh, const Matrix4& globalMat, uint32 nShapeGroup /*= 0*/, vector<IParaPhysicsActor*>* pOutputPhysicsActor /*= NULL*/, void* pUserData /*= NULL*/)
{
	if (!ppMesh->IsValid() || ppMesh->GetModel() == 0 || m_pPhysicsWorld == 0)
		return NULL;
	TriangleMeshShape* MeshShape = NULL;

	/** Get the scaling factor from globalMat.
	* since we need to create separate physics mesh with different scaling factors even for the same mesh model.
	* it is assumed that components of globalMat satisfies the following equation:
	* |(globalMat._11, globalMat._12, globalMat._13)| = 1;
	* |(globalMat._21, globalMat._22, globalMat._23)| = 1;
	* |(globalMat._31, globalMat._32, globalMat._33)| = 1;
	*/
	float fScalingX, fScalingY, fScalingZ;
	Math::GetMatrixScaling(globalMat, &fScalingX, &fScalingY, &fScalingZ);

	// TODO: use a sorted set to store the shape list. it is more efficient
	TriangleMeshShape_Map_Type::iterator itCurCP, itEndCP = m_listMeshShapes.end();

	for (itCurCP = m_listMeshShapes.begin(); itCurCP != itEndCP; ++itCurCP)
	{
		if ((*itCurCP)->m_pParaXEntity == ppMesh)
		{
			// keep mesh for every scale level
			Vector3 vScale = (*itCurCP)->m_vScale;
			if (Vector3(vScale.x - fScalingX, vScale.y - fScalingY, vScale.z - fScalingZ).squaredLength() < FLT_TOLERANCE)
			{
				MeshShape = (*itCurCP);
				break;
			}
		}
	}

	if (MeshShape == NULL)
	{
		// get physics mesh data to pSysMesh with only vertex position vector
		DWORD dwNumVx = 0;
		Vector3* verts = NULL;
		DWORD dwNumFaces = 0;
		DWORD* indices = NULL;
		if (ppMesh->GetModel() == 0)
			return NULL;
		int nMeshGroup = -1;

		while ((nMeshGroup = ppMesh->GetModel()->GetNextPhysicsGroupID(nMeshGroup)) >= 0)
		{
			SAFE_DELETE_ARRAY(indices);
			if (!SUCCEEDED(ppMesh->GetModel()->ClonePhysicsMesh((verts == NULL) ? &dwNumVx : NULL, (verts == NULL) ? (&verts) : NULL, &dwNumFaces, &indices, &nMeshGroup))
				|| dwNumFaces == 0)
			{
				if (MeshShape == NULL)
				{
					SAFE_DELETE_ARRAY(verts);
					SAFE_DELETE_ARRAY(indices);
					// physics mesh can not be loaded either because of an internal error or the mesh does not contain any physics faces.
					return NULL;
				}
				else
					continue;
			}

			/// if the shape has not been created from MeshEntity, we will create it, and add to the shape list for reuse later
			if (MeshShape == NULL)
			{
				MeshShape = new TriangleMeshShape();
				MeshShape->m_pParaXEntity = ppMesh;
				MeshShape->m_vScale = Vector3(fScalingX, fScalingY, fScalingZ);
				m_listMeshShapes.push_back(MeshShape);

				// scale the vertex if necessary
				if (Vector3(fScalingX - 1.0f, fScalingY - 1.0f, fScalingZ - 1.0f).squaredLength() > FLT_TOLERANCE)
				{
					for (DWORD i = 0; i < dwNumVx; ++i)
					{
						// scale each vertex before hand
						verts[i].x *= fScalingX;
						verts[i].y *= fScalingY;
						verts[i].z *= fScalingZ;
					}
				}
			}

			// Create descriptor for triangle mesh
			ParaPhysicsTriangleMeshDesc trimeshDesc;
			trimeshDesc.m_numVertices = dwNumVx;
			trimeshDesc.m_numTriangles = dwNumFaces;
			trimeshDesc.m_pointStrideBytes = sizeof(PARAVECTOR3);
			trimeshDesc.m_triangleStrideBytes = 3 * sizeof(int32);
			trimeshDesc.m_points = verts;
			trimeshDesc.m_triangles = indices;
			trimeshDesc.m_flags = 0;

			// Cooking from memory

			MeshShape->m_pShapes.push_back(SubMeshPhysicsShape(m_pPhysicsWorld->CreateTriangleMeshShape(trimeshDesc), nMeshGroup));
		}
		SAFE_DELETE_ARRAY(verts);
		SAFE_DELETE_ARRAY(indices);
	}
	/// Create the static actor
	if (MeshShape != NULL && !(MeshShape->m_pShapes.empty()))
	{
		// Generate report
		if (CGlobals::WillGenReport())
		{
			CGlobals::GetReport()->SetValue("physics counts", CGlobals::GetReport()->GetValue("physics counts") + 1);
		}
		IParaPhysicsActor* pFirstActor = NULL;
		int nMeshCount = (int)MeshShape->m_pShapes.size();
		for (int i = 0; i < nMeshCount; ++i)
		{
			ParaPhysicsActorDesc ActorDesc;
			int nPhysicsGroup = MeshShape->m_pShapes[i].m_nPhysicsGroup;
			ActorDesc.m_group = (int16)((nPhysicsGroup == 0) ? (nShapeGroup) : nPhysicsGroup);
			ActorDesc.m_mask = -1;
			// this ensures a static object. 
			ActorDesc.m_mass = 0.f;
			ActorDesc.m_pShape = MeshShape->m_pShapes[i].m_pShape;
			// set global world position
			ActorDesc.m_origin = PARAVECTOR3(globalMat._41, globalMat._42, globalMat._43);

			// remove the scaling factor from the rotation matrix
			for (int i = 0; i < 3; ++i)
			{
				ActorDesc.m_rotation.m[0][i] = globalMat.m[0][i] / fScalingX;
				ActorDesc.m_rotation.m[1][i] = globalMat.m[1][i] / fScalingY;
				ActorDesc.m_rotation.m[2][i] = globalMat.m[2][i] / fScalingZ;
			}

			IParaPhysicsActor* pActor = m_pPhysicsWorld->CreateActor(ActorDesc);
			if (pActor != 0)
			{
				if (pUserData != NULL)
				{
					pActor->SetUserData(pUserData);
				}
				if (pOutputPhysicsActor != NULL)
				{
					pOutputPhysicsActor->push_back(pActor);
				}
				if (pFirstActor == NULL)
				{
					pFirstActor = pActor;
				}
			}
		}
		return pFirstActor;
	}

	return NULL;
}

void CPhysicsWorld::ReleaseActor(IParaPhysicsActor* pActor)
{
	if (m_pPhysicsWorld)
	{
		ReleaseConstraintsByActor(pActor);
		ReleaseVehicleByActor(pActor);
		ForgetActorInEvents(pActor);
		m_mapKinematicMotions.erase(pActor);
		m_mapActorFramePoses.erase(pActor);
		m_mapDynamicActors.erase(pActor);
		m_pPhysicsWorld->ReleaseActor(pActor);
		if (CGlobals::WillGenReport())
		{
			CGlobals::GetReport()->SetValue("physics counts", CGlobals::GetReport()->GetValue("physics counts") - 1);
		}
	}
}

// Static plugin descriptors for platforms without dynamic DLL loading (WASM, mobile, static desktop)
#if defined(PHYSICS_STATICLIB)
#if defined(PHYSICS_HAS_BT) || !defined(PHYSICS_HAS_JOLT)
extern ClassDescriptor* PhysicsBT_GetClassDesc();
#endif
#if defined(PHYSICS_HAS_JOLT)
extern ClassDescriptor* PhysicsJolt_GetClassDesc();
#endif
#endif

namespace
{
	std::string NormalizePhysicsEngineName(const char* raw)
	{
		if (!raw || !raw[0])
			return std::string();
		std::string s(raw);
		for (char& ch : s)
			ch = (char)std::tolower((unsigned char)ch);
		if (s == "jolt" || s == "physicsjolt" || s == "joltphysics")
			return "jolt";
		if (s == "bt" || s == "bullet" || s == "physicsbt")
			return "bt";
		return std::string();
	}

#if !defined(PHYSICS_STATICLIB)
	IParaPhysics* TryCreatePhysicsFromDLL(const char* dllPath)
	{
		if (!dllPath || !CGlobals::GetPluginManager())
			return nullptr;
		DLLPlugInEntity* pPluginEntity = CGlobals::GetPluginManager()->GetPluginEntity(dllPath);
		if (pPluginEntity == nullptr)
		{
			pPluginEntity = ParaEngine::CGlobals::GetPluginManager()->LoadDLL("", dllPath);
#if !defined(WIN32)
			if (pPluginEntity == nullptr)
			{
				std::string prefixed = std::string(DLL_FILE_PREFIX) + dllPath;
				pPluginEntity = ParaEngine::CGlobals::GetPluginManager()->LoadDLL("", prefixed.c_str());
			}
#endif
		}
		if (pPluginEntity != nullptr)
		{
			for (int i = 0; i < pPluginEntity->GetNumberOfClasses(); ++i)
			{
				ClassDescriptor* pClassDesc = pPluginEntity->GetClassDescriptor(i);
				if (pClassDesc && (strcmp(pClassDesc->ClassName(), "IParaPhysics") == 0))
				{
					return (IParaPhysics*)pClassDesc->Create();
				}
			}
		}
		return nullptr;
	}
#endif
}

const char* CPhysicsWorld::GetPhysicsEngine() const
{
	if (m_sPreferredEngine.empty())
	{
		std::string resolved;
		if (CGlobals::GetApp())
		{
			const char* cliVal = CGlobals::GetApp()->GetAppCommandLineByParam("physics", nullptr);
			resolved = NormalizePhysicsEngineName(cliVal);
		}
		if (resolved.empty())
		{
			const char* envVal = std::getenv("PARAENGINE_PHYSICS");
			resolved = NormalizePhysicsEngineName(envVal);
		}
		if (resolved.empty())
		{
#if defined(NPLRUNTIME_PHYSICS_DEFAULT_BT)
			resolved = "bt";
#else
			resolved = "jolt";
#endif
		}
		m_sPreferredEngine = resolved;
	}
	return m_sPreferredEngine.c_str();
}

const char* CPhysicsWorld::GetActivePhysicsBackendName() const
{
	return m_pPhysicsWorld ? m_pPhysicsWorld->GetBackendName() : "none";
}

void CPhysicsWorld::SetPhysicsEngine(const char* sEngine)
{
	std::string normalized = NormalizePhysicsEngineName(sEngine);
	if (normalized.empty())
		return;
	const bool hadWorld = (m_pPhysicsWorld != nullptr);
	const std::string activeBackend = hadWorld ? m_pPhysicsWorld->GetBackendName() : std::string();
	m_sPreferredEngine = normalized;
	if (hadWorld && activeBackend != normalized)
	{
		ExitPhysics();
		SAFE_RELEASE(m_pPhysicsWorld);
		InitPhysics();
	}
}

IParaPhysics* CPhysicsWorld::GetPhysicsInterface()
{
	if (m_pPhysicsWorld)
		return m_pPhysicsWorld;

	const bool wantJolt = (strcmp(GetPhysicsEngine(), "jolt") == 0);

#ifdef PHYSICS_STATICLIB
	ClassDescriptor* pClassDesc = nullptr;
	if (wantJolt)
	{
#if defined(PHYSICS_HAS_JOLT)
		pClassDesc = PhysicsJolt_GetClassDesc();
#elif defined(PHYSICS_HAS_BT)
		pClassDesc = PhysicsBT_GetClassDesc();
#endif
	}
	else
	{
#if defined(PHYSICS_HAS_BT) || !defined(PHYSICS_HAS_JOLT)
		pClassDesc = PhysicsBT_GetClassDesc();
#elif defined(PHYSICS_HAS_JOLT)
		pClassDesc = PhysicsJolt_GetClassDesc();
#endif
	}
	if (pClassDesc && (strcmp(pClassDesc->ClassName(), "IParaPhysics") == 0))
	{
		m_pPhysicsWorld = (IParaPhysics*)pClassDesc->Create();
		OUTPUT_LOG("physics engine '%s' loaded statically\n", m_pPhysicsWorld ? m_pPhysicsWorld->GetBackendName() : "unknown");
	}
#else
	const char* primaryDll = wantJolt ? PHYSICS_JOLT_DLL_FILE_PATH : PHYSICS_DLL_FILE_PATH;
	const char* fallbackDll = wantJolt ? PHYSICS_DLL_FILE_PATH : PHYSICS_JOLT_DLL_FILE_PATH;
	m_pPhysicsWorld = TryCreatePhysicsFromDLL(primaryDll);
	if (m_pPhysicsWorld == nullptr)
	{
		m_pPhysicsWorld = TryCreatePhysicsFromDLL(fallbackDll);
	}
	if (m_pPhysicsWorld != nullptr)
	{
		OUTPUT_LOG("physics engine '%s' loaded dynamically\n", m_pPhysicsWorld->GetBackendName());
	}
#endif
	if (m_pPhysicsWorld == nullptr)
	{
		OUTPUT_LOG("note: no physics engine found, null physics is used \n");
		m_pPhysicsWorld = new CParaPhysicsImp();
	}
	return m_pPhysicsWorld;
}

void ParaEngine::CPhysicsWorld::SetDynamicsSimulationEnabled(bool bEnable)
{
	m_bRunDynamicSimulation = bEnable;
}

bool ParaEngine::CPhysicsWorld::IsDynamicsSimulationEnabled()
{
	return m_bRunDynamicSimulation;
}

//////////////////////////////////////////////////////////////////////////
// Constraint/Joint Implementation
//////////////////////////////////////////////////////////////////////////

IParaPhysicsConstraint* ParaEngine::CPhysicsWorld::CreateConstraint(int constraintType, IParaPhysicsActor* pActorA, IParaPhysicsActor* pActorB,
	const Vector3& pivotInA, const Vector3& axisInA, const Vector3& pivotInB, const Vector3& axisInB, bool disableCollision)
{
	IParaPhysics* pPhysics = GetPhysicsInterface();
	if (!pPhysics || !pActorA)
		return nullptr;

	ParaPhysicsConstraintDesc desc;
	desc.m_type = (ParaPhysicsConstraintType)constraintType;
	desc.m_pActorA = pActorA;
	desc.m_pActorB = pActorB;
	desc.m_pivotInA = PARAVECTOR3(pivotInA.x, pivotInA.y, pivotInA.z);
	desc.m_axisInA = PARAVECTOR3(axisInA.x, axisInA.y, axisInA.z);
	desc.m_pivotInB = PARAVECTOR3(pivotInB.x, pivotInB.y, pivotInB.z);
	desc.m_axisInB = PARAVECTOR3(axisInB.x, axisInB.y, axisInB.z);
	desc.m_disableCollisionsBetweenBodies = disableCollision;

	IParaPhysicsConstraint* pConstraint = pPhysics->CreateConstraint(desc);
	if (pConstraint)
	{
		m_constraints.insert(pConstraint);
	}
	return pConstraint;
}

void ParaEngine::CPhysicsWorld::ReleaseConstraint(IParaPhysicsConstraint* pConstraint)
{
	if (!pConstraint)
		return;

	auto it = m_constraints.find(pConstraint);
	if (it != m_constraints.end())
	{
		m_constraints.erase(it);
		m_brokenConstraints.erase(pConstraint);
		if (m_pPhysicsWorld)
		{
			m_pPhysicsWorld->ReleaseConstraint(pConstraint);
		}
	}
}

void ParaEngine::CPhysicsWorld::SetConstraintProperty(IParaPhysicsConstraint* pConstraint, const char* property)
{
	if (!pConstraint || !property)
		return;

	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(property, (int)strlen(property));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return;

	if (msg["Enabled"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
	{
		bool bEnabled = (bool)msg["Enabled"];
		pConstraint->SetEnabled(bEnabled);
		// user-driven enable/disable never produces a jointBreak event
		if (bEnabled)
			m_brokenConstraints.erase(pConstraint);
		else
			m_brokenConstraints.insert(pConstraint);
	}
	if (msg["BreakingThreshold"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		pConstraint->SetBreakingThreshold((float)(double)msg["BreakingThreshold"]);
	else if (msg["BreakForce"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		pConstraint->SetBreakingThreshold((float)(double)msg["BreakForce"]);

	// ConeTwist limits (radians)
	if (pConstraint->GetType() == ConstraintType_ConeTwist)
	{
		if (msg["SwingSpan1"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
			msg["SwingSpan2"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
			msg["TwistSpan"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			const float kDefaultSpan = 3.4028e+38f; // BT_LARGE_FLOAT => unlimited
			float swing1 = (msg["SwingSpan1"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["SwingSpan1"] : kDefaultSpan;
			float swing2 = (msg["SwingSpan2"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["SwingSpan2"] : swing1;
			float twist = (msg["TwistSpan"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["TwistSpan"] : kDefaultSpan;
			float softness = (msg["Softness"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["Softness"] : 1.0f;
			float biasFactor = (msg["BiasFactor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["BiasFactor"] : 0.3f;
			float relaxationFactor = (msg["RelaxationFactor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["RelaxationFactor"] : 1.0f;
			pConstraint->SetConeTwistLimit(swing1, swing2, twist, softness, biasFactor, relaxationFactor);
		}
	}

	// 6DoF / Spring full 3D limits. lower == upper locks an axis, lower > upper frees it.
	if (pConstraint->GetType() == ConstraintType_Generic6Dof || pConstraint->GetType() == ConstraintType_Spring)
	{
		static const char* s_linKeys[2][3] = { { "LinearLowerX", "LinearLowerY", "LinearLowerZ" }, { "LinearUpperX", "LinearUpperY", "LinearUpperZ" } };
		static const char* s_angKeys[2][3] = { { "AngularLowerX", "AngularLowerY", "AngularLowerZ" }, { "AngularUpperX", "AngularUpperY", "AngularUpperZ" } };
		for (int kind = 0; kind < 2; ++kind)
		{
			const char* (*keys)[3] = (kind == 0) ? s_linKeys : s_angKeys;
			bool bAny = false;
			for (int lu = 0; lu < 2 && !bAny; ++lu)
				for (int i = 0; i < 3 && !bAny; ++i)
					bAny = (msg[keys[lu][i]].GetType() == NPL::NPLObjectBase::NPLObjectType_Number);
			if (!bAny)
				continue;
			PARAVECTOR3 lower(0.f, 0.f, 0.f), upper(0.f, 0.f, 0.f);
			if (kind == 0)
				pConstraint->GetLinearLimits3D(lower, upper);
			else
				pConstraint->GetAngularLimits3D(lower, upper);
			float* pLo[3] = { &lower.x, &lower.y, &lower.z };
			float* pHi[3] = { &upper.x, &upper.y, &upper.z };
			for (int i = 0; i < 3; ++i)
			{
				if (msg[keys[0][i]].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					*pLo[i] = (float)(double)msg[keys[0][i]];
				if (msg[keys[1][i]].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
					*pHi[i] = (float)(double)msg[keys[1][i]];
			}
			if (kind == 0)
				pConstraint->SetLinearLimits3D(lower, upper);
			else
				pConstraint->SetAngularLimits3D(lower, upper);
		}
	}

	// Per-axis springs for ConstraintType_Spring: LinearStiffnessX..Z / AngularStiffnessX..Z (+ Damping, Equilibrium)
	if (pConstraint->GetType() == ConstraintType_Spring)
	{
		static const char* s_axisSuffix[3] = { "X", "Y", "Z" };
		for (int kind = 0; kind < 2; ++kind)
		{
			const char* prefix = (kind == 0) ? "Linear" : "Angular";
			for (int i = 0; i < 3; ++i)
			{
				std::string kStiff = std::string(prefix) + "Stiffness" + s_axisSuffix[i];
				std::string kDamp = std::string(prefix) + "Damping" + s_axisSuffix[i];
				std::string kEq = std::string(prefix) + "Equilibrium" + s_axisSuffix[i];
				bool hasStiff = (msg[kStiff].GetType() == NPL::NPLObjectBase::NPLObjectType_Number);
				bool hasDamp = (msg[kDamp].GetType() == NPL::NPLObjectBase::NPLObjectType_Number);
				if (!hasStiff && !hasDamp)
					continue;
				float stiffness = hasStiff ? (float)(double)msg[kStiff] : 50.f;
				float damping = hasDamp ? (float)(double)msg[kDamp] : 0.5f;
				bool hasEq = (msg[kEq].GetType() == NPL::NPLObjectBase::NPLObjectType_Number);
				float eq = hasEq ? (float)(double)msg[kEq] : 0.f;
				pConstraint->SetSpringParams(kind * 3 + i, stiffness > 0.f, stiffness, damping, eq, false);
			}
		}
	}

	// Hinge-specific properties
	if (pConstraint->GetType() == ConstraintType_Hinge)
	{
		if (msg["LowLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			float low = (float)(double)msg["LowLimit"];
			float high = msg["HighLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ? (float)(double)msg["HighLimit"] : low;
			float softness = msg["Softness"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ? (float)(double)msg["Softness"] : 0.9f;
			float biasFactor = msg["BiasFactor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ? (float)(double)msg["BiasFactor"] : 0.3f;
			float relaxationFactor = msg["RelaxationFactor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ? (float)(double)msg["RelaxationFactor"] : 1.0f;
			pConstraint->SetHingeLimit(low, high, softness, biasFactor, relaxationFactor);
		}
		if (msg["EnableMotor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		{
			bool enable = (bool)msg["EnableMotor"];
			float targetVelocity = msg["MotorTargetVelocity"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ? (float)(double)msg["MotorTargetVelocity"] : 0.0f;
			float maxImpulse = msg["MaxMotorImpulse"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ? (float)(double)msg["MaxMotorImpulse"] : 1.0f;
			pConstraint->EnableHingeMotor(enable, targetVelocity, maxImpulse);
		}
	}

	// Slider-specific properties
	if (pConstraint->GetType() == ConstraintType_Slider)
	{
		if (msg["LowerLinLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
			msg["LowLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			float lower = (msg["LowerLinLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				? (float)(double)msg["LowerLinLimit"] : (float)(double)msg["LowLimit"];
			float upper = lower;
			if (msg["UpperLinLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				upper = (float)(double)msg["UpperLinLimit"];
			else if (msg["HighLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				upper = (float)(double)msg["HighLimit"];
			pConstraint->SetSliderLimit(lower, upper);
		}
		if (msg["EnableLinMotor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool ||
			msg["EnableMotor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		{
			bool enable = (msg["EnableLinMotor"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
				? (bool)msg["EnableLinMotor"] : (bool)msg["EnableMotor"];
			float targetVelocity = 0.0f;
			if (msg["TargetLinMotorVelocity"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				targetVelocity = (float)(double)msg["TargetLinMotorVelocity"];
			else if (msg["MotorTargetVelocity"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				targetVelocity = (float)(double)msg["MotorTargetVelocity"];
			float maxForce = 10.0f;
			if (msg["MaxLinMotorForce"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				maxForce = (float)(double)msg["MaxLinMotorForce"];
			else if (msg["MaxMotorImpulse"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
				maxForce = (float)(double)msg["MaxMotorImpulse"];
			pConstraint->EnableSliderMotor(enable, targetVelocity, maxForce);
		}
	}

	// Spring-specific properties
	if (pConstraint->GetType() == ConstraintType_Spring)
	{
		if (msg["LowLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
			msg["HighLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			float low = (msg["LowLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["LowLimit"] : -1.f;
			float high = (msg["HighLimit"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["HighLimit"] : 1.f;
			pConstraint->SetLinearLimits3D(PARAVECTOR3(low, 0.f, 0.f), PARAVECTOR3(high, 0.f, 0.f));
		}
		if (msg["SpringStiffness"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number ||
			msg["SpringDamping"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			int axis = (msg["SpringAxis"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (int)(double)msg["SpringAxis"] : 0;
			bool enable = (msg["EnableSpring"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) ? (bool)msg["EnableSpring"] : true;
			float stiffness = (msg["SpringStiffness"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["SpringStiffness"] : 50.f;
			float damping = (msg["SpringDamping"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["SpringDamping"] : 0.5f;
			bool hasEq = (msg["Equilibrium"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number);
			float eq = hasEq ? (float)(double)msg["Equilibrium"] : 0.f;
			pConstraint->SetSpringParams(axis, enable, stiffness, damping, eq, !hasEq);
		}
	}
}

const char* ParaEngine::CPhysicsWorld::GetConstraintProperty(IParaPhysicsConstraint* pConstraint)
{
	if (!pConstraint)
		return "";

	static std::string sCode;
	NPL::NPLObjectProxy msg;
	msg["Type"] = (double)pConstraint->GetType();
	msg["Enabled"] = pConstraint->IsEnabled();
	msg["BreakingThreshold"] = (double)pConstraint->GetBreakingThreshold();
	{
		float thr = pConstraint->GetBreakingThreshold();
		msg["Broken"] = (!pConstraint->IsEnabled() && thr > 0.f && thr < 1e30f);
	}
	if (pConstraint->GetType() == ConstraintType_Generic6Dof || pConstraint->GetType() == ConstraintType_Spring)
	{
		PARAVECTOR3 lo, hi;
		if (pConstraint->GetLinearLimits3D(lo, hi))
		{
			msg["LinearLowerX"] = (double)lo.x; msg["LinearLowerY"] = (double)lo.y; msg["LinearLowerZ"] = (double)lo.z;
			msg["LinearUpperX"] = (double)hi.x; msg["LinearUpperY"] = (double)hi.y; msg["LinearUpperZ"] = (double)hi.z;
		}
		if (pConstraint->GetAngularLimits3D(lo, hi))
		{
			msg["AngularLowerX"] = (double)lo.x; msg["AngularLowerY"] = (double)lo.y; msg["AngularLowerZ"] = (double)lo.z;
			msg["AngularUpperX"] = (double)hi.x; msg["AngularUpperY"] = (double)hi.y; msg["AngularUpperZ"] = (double)hi.z;
		}
	}

	if (pConstraint->GetType() == ConstraintType_Hinge)
	{
		msg["HingeAngle"] = (double)pConstraint->GetHingeAngle();
	}
	else if (pConstraint->GetType() == ConstraintType_Slider)
	{
		msg["SliderPosition"] = (double)pConstraint->GetSliderPosition();
	}

	NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
	return sCode.c_str();
}

const char* ParaEngine::CPhysicsWorld::RaycastWorldStr(const char* queryTableStr)
{
	static std::string sResult;
	NPL::NPLObjectProxy outMsg;
	outMsg["Hit"] = false;

	IParaPhysics* pPhysics = GetPhysicsInterface();
	if (!pPhysics || !queryTableStr || !queryTableStr[0])
	{
		NPL::NPLHelper::NPLTableToString(NULL, outMsg, sResult);
		return sResult.c_str();
	}

	NPL::NPLObjectProxy q = NPL::NPLHelper::StringToNPLTable(queryTableStr, (int)strlen(queryTableStr));
	if (q.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
	{
		NPL::NPLHelper::NPLTableToString(NULL, outMsg, sResult);
		return sResult.c_str();
	}

	PARAVECTOR3 orig((float)(double)q["FromX"], (float)(double)q["FromY"], (float)(double)q["FromZ"]);
	Vector3 dir((float)(double)q["DirX"], (float)(double)q["DirY"], (float)(double)q["DirZ"]);
	if (dir.squaredLength() < 1e-8f)
		dir = Vector3(0.f, -1.f, 0.f);
	else
		dir.normalise();

	float maxDist = (q["MaxDist"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)q["MaxDist"] : 50.f;
	short groupMask = (q["GroupMask"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (short)(int)(double)q["GroupMask"] : (short)-1;
	bool includeBlocks = (q["IncludeBlocks"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool) ? (bool)q["IncludeBlocks"] : true;

	return RaycastWorldStr(orig, dir, maxDist, groupMask, includeBlocks);
}

const char* ParaEngine::CPhysicsWorld::RaycastWorldStr(const PARAVECTOR3& orig, const Vector3& dir, float maxDist, short groupMask, bool includeBlocks)
{
	IParaPhysics* pPhysics = GetPhysicsInterface();
	if (!pPhysics) return "{Hit=false,}";
	RayCastHitResult hit;
	IParaPhysicsActor* hitActor = pPhysics->RaycastClosestShapeEx(orig, PARAVECTOR3(dir.x, dir.y, dir.z), 0, hit, groupMask, maxDist, includeBlocks);
	if (!hitActor || !(hit.m_fDistance <= maxDist)) return "{Hit=false,}";
	static std::string sResult;
	NPL::NPLObjectProxy outMsg;
	{
		outMsg["Hit"] = true;
		outMsg["Distance"] = (double)hit.m_fDistance;
		outMsg["HitX"] = (double)hit.m_vHitPointWorld.x;
		outMsg["HitY"] = (double)hit.m_vHitPointWorld.y;
		outMsg["HitZ"] = (double)hit.m_vHitPointWorld.z;
		outMsg["NormalX"] = (double)hit.m_vHitNormalWorld.x;
		outMsg["NormalY"] = (double)hit.m_vHitNormalWorld.y;
		outMsg["NormalZ"] = (double)hit.m_vHitNormalWorld.z;
		CBaseObject* pObj = (CBaseObject*)hitActor->GetUserData();
		if (pObj)
		{
			outMsg["ObjectName"] = pObj->GetIdentifier();
		}
	}

	NPL::NPLHelper::NPLTableToString(NULL, outMsg, sResult);
	return sResult.c_str();
}

const char* ParaEngine::CPhysicsWorld::GetActiveContactsStr(const char* queryTableStr)
{
	static std::string sResult;
	NPL::NPLObjectProxy outMsg;
	outMsg["Count"] = 0.0;

	if (!m_pPhysicsWorld)
	{
		NPL::NPLHelper::NPLTableToString(NULL, outMsg, sResult);
		return sResult.c_str();
	}

	float minImpulse = 0.0f;
	if (queryTableStr && queryTableStr[0])
	{
		NPL::NPLObjectProxy q = NPL::NPLHelper::StringToNPLTable(queryTableStr, (int)strlen(queryTableStr));
		if (q.GetType() == NPL::NPLObjectBase::NPLObjectType_Table && q["MinImpulse"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		{
			minImpulse = (float)(double)q["MinImpulse"];
		}
	}

	std::vector<ParaPhysicsContactPair> pairs;
	m_pPhysicsWorld->GetActiveContacts(pairs, minImpulse);
	int validCount = 0;
	for (size_t i = 0; i < pairs.size() && validCount < 64; ++i)
	{
		const auto& cp = pairs[i];
		CBaseObject* objA = cp.m_pActorA ? (CBaseObject*)cp.m_pActorA->GetUserData() : nullptr;
		CBaseObject* objB = cp.m_pActorB ? (CBaseObject*)cp.m_pActorB->GetUserData() : nullptr;
		if (!objA && !objB)
			continue; // skip pure block-block contacts

		++validCount;
		NPL::NPLObjectProxy item;
		item["NameA"] = objA ? objA->GetIdentifier() : "";
		item["NameB"] = objB ? objB->GetIdentifier() : "";
		item["HitX"] = (double)cp.m_hitPointWorld.x;
		item["HitY"] = (double)cp.m_hitPointWorld.y;
		item["HitZ"] = (double)cp.m_hitPointWorld.z;
		item["NormalX"] = (double)cp.m_hitNormalWorld.x;
		item["NormalY"] = (double)cp.m_hitNormalWorld.y;
		item["NormalZ"] = (double)cp.m_hitNormalWorld.z;
		item["Impulse"] = (double)cp.m_appliedImpulse;
		outMsg[validCount] = item;
	}
	outMsg["Count"] = (double)validCount;
	NPL::NPLHelper::NPLTableToString(NULL, outMsg, sResult);
	return sResult.c_str();
}

//////////////////////////////////////////////////////////////////////////
// Vehicle/Wheel Implementation
//////////////////////////////////////////////////////////////////////////

IParaPhysicsVehicle* ParaEngine::CPhysicsWorld::CreateVehicle(IParaPhysicsActor* pChassisActor)
{
	IParaPhysics* pPhysics = GetPhysicsInterface();
	if (!pPhysics || !pChassisActor)
		return nullptr;

	IParaPhysicsVehicle* pVehicle = pPhysics->CreateVehicle(pChassisActor);
	if (pVehicle)
	{
		m_vehicles.insert(pVehicle);
	}
	return pVehicle;
}

void ParaEngine::CPhysicsWorld::ReleaseVehicle(IParaPhysicsVehicle* pVehicle)
{
	if (!pVehicle)
		return;

	auto it = m_vehicles.find(pVehicle);
	if (it != m_vehicles.end())
	{
		m_vehicles.erase(it);
		if (m_pPhysicsWorld)
		{
			m_pPhysicsWorld->ReleaseVehicle(pVehicle);
		}
	}
}

int ParaEngine::CPhysicsWorld::AddWheelToVehicle(IParaPhysicsVehicle* pVehicle, const char* wheelConfig)
{
	if (!pVehicle || !wheelConfig)
		return -1;

	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(wheelConfig, (int)strlen(wheelConfig));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return -1;

	ParaPhysicsWheelDesc desc;

	// Connection point
	if (msg["ConnectionPointX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		desc.m_connectionPoint.x = (float)(double)msg["ConnectionPointX"];
		desc.m_connectionPoint.y = (float)(double)msg["ConnectionPointY"];
		desc.m_connectionPoint.z = (float)(double)msg["ConnectionPointZ"];
	}

	// Wheel direction (usually down)
	if (msg["WheelDirectionX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		desc.m_wheelDirection.x = (float)(double)msg["WheelDirectionX"];
		desc.m_wheelDirection.y = (float)(double)msg["WheelDirectionY"];
		desc.m_wheelDirection.z = (float)(double)msg["WheelDirectionZ"];
	}
	else
	{
		desc.m_wheelDirection = PARAVECTOR3(0, -1, 0); // Default down
	}

	// Wheel axle (usually left or right)
	if (msg["WheelAxleX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		desc.m_wheelAxle.x = (float)(double)msg["WheelAxleX"];
		desc.m_wheelAxle.y = (float)(double)msg["WheelAxleY"];
		desc.m_wheelAxle.z = (float)(double)msg["WheelAxleZ"];
	}
	else
	{
		desc.m_wheelAxle = PARAVECTOR3(-1, 0, 0); // Default left
	}

	// Other properties with defaults
	if (msg["WheelRadius"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_wheelRadius = (float)(double)msg["WheelRadius"];
	if (msg["WheelInertia"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_wheelInertia = (float)(double)msg["WheelInertia"];
	if (msg["WheelWidth"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_wheelWidth = (float)(double)msg["WheelWidth"];
	if (msg["SuspensionRestLength"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_suspensionRestLength = (float)(double)msg["SuspensionRestLength"];
	if (msg["SuspensionStiffness"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_suspensionStiffness = (float)(double)msg["SuspensionStiffness"];
	if (msg["WheelsDampingCompression"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_wheelsDampingCompression = (float)(double)msg["WheelsDampingCompression"];
	if (msg["WheelsDampingRelaxation"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_wheelsDampingRelaxation = (float)(double)msg["WheelsDampingRelaxation"];
	if (msg["FrictionSlip"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_frictionSlip = (float)(double)msg["FrictionSlip"];
	if (msg["RollInfluence"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_rollInfluence = (float)(double)msg["RollInfluence"];
	if (msg["MaxSuspensionTravelCm"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_maxSuspensionTravelCm = (float)(double)msg["MaxSuspensionTravelCm"];
	if (msg["MaxSuspensionForce"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		desc.m_maxSuspensionForce = (float)(double)msg["MaxSuspensionForce"];
	if (msg["IsFrontWheel"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		desc.m_isFrontWheel = (bool)msg["IsFrontWheel"];

	return pVehicle->AddWheel(desc);
}

//////////////////////////////////////////////////////////////////////////
// Actor-based Lookup Implementation
//////////////////////////////////////////////////////////////////////////

int ParaEngine::CPhysicsWorld::GetConstraintsByActor(IParaPhysicsActor* pActor, std::vector<IParaPhysicsConstraint*>& outConstraints)
{
	outConstraints.clear();
	if (!pActor)
		return 0;

	for (auto pConstraint : m_constraints)
	{
		if (pConstraint->GetActorA() == pActor || pConstraint->GetActorB() == pActor)
		{
			outConstraints.push_back(pConstraint);
		}
	}
	return (int)outConstraints.size();
}

IParaPhysicsConstraint* ParaEngine::CPhysicsWorld::GetConstraintByActor(IParaPhysicsActor* pActor, int index)
{
	if (!pActor || index < 0)
		return nullptr;

	int count = 0;
	for (auto pConstraint : m_constraints)
	{
		if (pConstraint->GetActorA() == pActor || pConstraint->GetActorB() == pActor)
		{
			if (count == index)
				return pConstraint;
			++count;
		}
	}
	return nullptr;
}

int ParaEngine::CPhysicsWorld::GetConstraintCountByActor(IParaPhysicsActor* pActor)
{
	if (!pActor)
		return 0;

	int count = 0;
	for (auto pConstraint : m_constraints)
	{
		if (pConstraint->GetActorA() == pActor || pConstraint->GetActorB() == pActor)
		{
			++count;
		}
	}
	return count;
}

void ParaEngine::CPhysicsWorld::ReleaseConstraintsByActor(IParaPhysicsActor* pActor)
{
	if (!pActor)
		return;

	// Collect constraints to remove (can't modify set while iterating)
	std::vector<IParaPhysicsConstraint*> toRemove;
	for (auto pConstraint : m_constraints)
	{
		if (pConstraint->GetActorA() == pActor || pConstraint->GetActorB() == pActor)
		{
			toRemove.push_back(pConstraint);
		}
	}

	// Release collected constraints
	for (auto pConstraint : toRemove)
	{
		m_constraints.erase(pConstraint);
		m_brokenConstraints.erase(pConstraint);
		if (m_pPhysicsWorld)
		{
			m_pPhysicsWorld->ReleaseConstraint(pConstraint);
		}
	}
}

IParaPhysicsVehicle* ParaEngine::CPhysicsWorld::GetVehicleByActor(IParaPhysicsActor* pChassisActor)
{
	if (!pChassisActor)
		return nullptr;

	for (auto pVehicle : m_vehicles)
	{
		if (pVehicle->GetChassisActor() == pChassisActor)
		{
			return pVehicle;
		}
	}
	return nullptr;
}

void ParaEngine::CPhysicsWorld::ReleaseVehicleByActor(IParaPhysicsActor* pChassisActor)
{
	if (!pChassisActor)
		return;

	IParaPhysicsVehicle* pVehicle = GetVehicleByActor(pChassisActor);
	if (pVehicle)
	{
		ReleaseVehicle(pVehicle);
	}
}
//////////////////////////////////////////////////////////////////////////
// Biped-oriented Constraint/Vehicle Implementation
//////////////////////////////////////////////////////////////////////////

IParaPhysicsConstraint* ParaEngine::CPhysicsWorld::CreateJointForBiped(CBipedObject* pBiped, int constraintType, CBipedObject* pOtherBiped,
	const Vector3& pivotInA, const Vector3& pivotInB,
	const Vector3& axisInA, const Vector3& axisInB)
{
	if (!pBiped)
		return nullptr;

	// Ensure this biped has a dynamic physics actor
	IParaPhysicsActor* pActorA = pBiped->GetDynamicPhysicsActor();
	if (!pActorA)
	{
		pBiped->LoadDynamicPhysics();
		pActorA = pBiped->GetDynamicPhysicsActor();
		if (!pActorA)
			return nullptr;
	}

	// Get the other actor if specified
	IParaPhysicsActor* pActorB = nullptr;
	if (pOtherBiped)
	{
		pActorB = pOtherBiped->GetDynamicPhysicsActor();
		if (!pActorB)
		{
			pOtherBiped->LoadDynamicPhysics();
			pActorB = pOtherBiped->GetDynamicPhysicsActor();
		}
	}

	IParaPhysicsConstraint* pConstraint = CreateConstraint(
		constraintType, pActorA, pActorB,
		pivotInA, axisInA, pivotInB, axisInB, true);

	if (pConstraint)
	{
		pConstraint->SetUserData(pBiped);
	}

	return pConstraint;
}

void ParaEngine::CPhysicsWorld::CreateJointForBipedStr(CBipedObject* pBiped, const char* config)
{
	if (!pBiped || !config)
		return;

	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(config, (int)strlen(config));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return;

	int constraintType = 1; // Default to hinge
	if (msg["Type"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		constraintType = (int)(double)msg["Type"];

	Vector3 pivotInA(0, 0, 0), pivotInB(0, 0, 0);
	Vector3 axisInA(0, 1, 0), axisInB(0, 1, 0);

	if (msg["PivotAX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		pivotInA.x = (float)(double)msg["PivotAX"];
		pivotInA.y = (float)(double)msg["PivotAY"];
		pivotInA.z = (float)(double)msg["PivotAZ"];
	}
	if (msg["PivotBX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		pivotInB.x = (float)(double)msg["PivotBX"];
		pivotInB.y = (float)(double)msg["PivotBY"];
		pivotInB.z = (float)(double)msg["PivotBZ"];
	}
	if (msg["AxisAX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		axisInA.x = (float)(double)msg["AxisAX"];
		axisInA.y = (float)(double)msg["AxisAY"];
		axisInA.z = (float)(double)msg["AxisAZ"];
	}
	if (msg["AxisBX"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		axisInB.x = (float)(double)msg["AxisBX"];
		axisInB.y = (float)(double)msg["AxisBY"];
		axisInB.z = (float)(double)msg["AxisBZ"];
	}

	// Find other object by name if specified
	CBipedObject* pOtherBiped = nullptr;
	if (msg["OtherObject"].GetType() == NPL::NPLObjectBase::NPLObjectType_String)
	{
		std::string otherName = (const std::string&)msg["OtherObject"];
		if (!otherName.empty())
		{
			CBaseObject* pObj = CGlobals::GetScene()->GetGlobalObject(otherName);
			if (pObj && pObj->GetType() == CBaseObject::BipedObject)
			{
				pOtherBiped = static_cast<CBipedObject*>(pObj);
			}
		}
	}

	IParaPhysicsConstraint* pConstraint = CreateJointForBiped(pBiped, constraintType, pOtherBiped, pivotInA, pivotInB, axisInA, axisInB);
	
	// Apply additional properties from the same config
	if (pConstraint)
	{
		SetConstraintProperty(pConstraint, config);
	}
}

void ParaEngine::CPhysicsWorld::SetJointPropertyByIndexForBiped(CBipedObject* pBiped, const char* config)
{
	if (!pBiped || !config)
		return;

	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	if (!pActor)
		return;

	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(config, (int)strlen(config));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return;

	int index = 0;
	if (msg["Index"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		index = (int)(double)msg["Index"];

	IParaPhysicsConstraint* pConstraint = GetConstraintByActor(pActor, index);
	if (pConstraint)
	{
		SetConstraintProperty(pConstraint, config);
	}
}

const char* ParaEngine::CPhysicsWorld::GetJointPropertyByIndexForBiped(CBipedObject* pBiped, int nSelectedIndex)
{
	if (!pBiped)
		return "";

	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	if (!pActor)
		return "";

	IParaPhysicsConstraint* pConstraint = GetConstraintByActor(pActor, nSelectedIndex);
	if (pConstraint)
	{
		return GetConstraintProperty(pConstraint);
	}
	return "";
}

bool ParaEngine::CPhysicsWorld::CreateVehicleForBiped(CBipedObject* pBiped)
{
	if (!pBiped)
		return false;

	// Check if we already have a vehicle
	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	if (pActor && GetVehicleByActor(pActor))
		return true;

	// Ensure this biped has a dynamic physics actor
	if (!pActor)
	{
		pBiped->LoadDynamicPhysics();
		pActor = pBiped->GetDynamicPhysicsActor();
		if (!pActor)
			return false;
	}

	IParaPhysicsVehicle* pVehicle = CreateVehicle(pActor);
	if (pVehicle)
	{
		pVehicle->SetUserData(pBiped);
	}
	return pVehicle != nullptr;
}

void ParaEngine::CPhysicsWorld::SetVehicleControlForBipedStr(CBipedObject* pBiped, const char* config)
{
	if (!pBiped || !config)
		return;

	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	IParaPhysicsVehicle* pVehicle = pActor ? GetVehicleByActor(pActor) : nullptr;
	if (!pVehicle)
		return;

	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(config, (int)strlen(config));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return;

	int wheelCount = pVehicle->GetNumWheels();

	// Process individual wheel controls: Steering0, Steering1, EngineForce0, Brake0, etc.
	for (int i = 0; i < wheelCount; ++i)
	{
		char keyBuf[32];

		snprintf(keyBuf, sizeof(keyBuf), "Steering%d", i);
		if (msg[(const char*)keyBuf].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
			pVehicle->SetSteeringValue((float)(double)msg[(const char*)keyBuf], i);

		snprintf(keyBuf, sizeof(keyBuf), "EngineForce%d", i);
		if (msg[(const char*)keyBuf].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
			pVehicle->ApplyEngineForce((float)(double)msg[(const char*)keyBuf], i);

		snprintf(keyBuf, sizeof(keyBuf), "Brake%d", i);
		if (msg[(const char*)keyBuf].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
			pVehicle->SetBrake((float)(double)msg[(const char*)keyBuf], i);
	}

	// Process shorthand controls: SteeringFront, SteeringAll, EngineForceRear, etc.
	if (msg["SteeringAll"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["SteeringAll"];
		for (int i = 0; i < wheelCount; ++i)
			pVehicle->SetSteeringValue(val, i);
	}
	if (msg["SteeringFront"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["SteeringFront"];
		// Assume first half are front wheels
		int frontCount = wheelCount / 2;
		for (int i = 0; i < frontCount; ++i)
			pVehicle->SetSteeringValue(val, i);
	}

	if (msg["EngineForceAll"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["EngineForceAll"];
		for (int i = 0; i < wheelCount; ++i)
			pVehicle->ApplyEngineForce(val, i);
	}
	if (msg["EngineForceRear"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["EngineForceRear"];
		// Assume last half are rear wheels
		int frontCount = wheelCount / 2;
		for (int i = frontCount; i < wheelCount; ++i)
			pVehicle->ApplyEngineForce(val, i);
	}
	if (msg["EngineForceFront"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["EngineForceFront"];
		int frontCount = wheelCount / 2;
		for (int i = 0; i < frontCount; ++i)
			pVehicle->ApplyEngineForce(val, i);
	}

	if (msg["BrakeAll"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["BrakeAll"];
		for (int i = 0; i < wheelCount; ++i)
			pVehicle->SetBrake(val, i);
	}
	if (msg["BrakeRear"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["BrakeRear"];
		int frontCount = wheelCount / 2;
		for (int i = frontCount; i < wheelCount; ++i)
			pVehicle->SetBrake(val, i);
	}
	if (msg["BrakeFront"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		float val = (float)(double)msg["BrakeFront"];
		int frontCount = wheelCount / 2;
		for (int i = 0; i < frontCount; ++i)
			pVehicle->SetBrake(val, i);
	}
}

const char* ParaEngine::CPhysicsWorld::GetVehicleStateForBiped(CBipedObject* pBiped)
{
	static std::string sCode;
	NPL::NPLObjectProxy msg;

	if (!pBiped)
	{
		msg["HasVehicle"] = false;
		msg["WheelCount"] = 0.0;
		msg["Speed"] = 0.0;
		NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
		return sCode.c_str();
	}

	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	IParaPhysicsVehicle* pVehicle = pActor ? GetVehicleByActor(pActor) : nullptr;
	
	msg["HasVehicle"] = (pVehicle != nullptr);
	msg["WheelCount"] = (double)(pVehicle ? pVehicle->GetNumWheels() : 0);
	msg["Speed"] = (double)(pVehicle ? pVehicle->GetCurrentSpeedKmHour() : 0.0f);

	if (pVehicle)
	{
		PARAVECTOR3 fwd = pVehicle->GetForwardVector();
		msg["ForwardX"] = (double)fwd.x;
		msg["ForwardY"] = (double)fwd.y;
		msg["ForwardZ"] = (double)fwd.z;
	}

	NPL::NPLHelper::NPLTableToString(NULL, msg, sCode);
	return sCode.c_str();
}

void ParaEngine::CPhysicsWorld::SetConstraintPropertyForBiped(CBipedObject* pBiped, const char* property)
{
	if (!pBiped || !property)
		return;
	
	// Parse to check if this is a joint creation or property modification
	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(property, (int)strlen(property));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return;

	// If Type is specified, this is a joint creation request
	if (msg["Type"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
	{
		CreateJointForBipedStr(pBiped, property);
	}
	else
	{
		// Otherwise it's a property modification
		SetJointPropertyByIndexForBiped(pBiped, property);
	}
}

const char* ParaEngine::CPhysicsWorld::GetConstraintPropertyForBiped(CBipedObject* pBiped, int nIndex)
{
	if (!pBiped)
		return "";
	return GetJointPropertyByIndexForBiped(pBiped, nIndex);
}

bool ParaEngine::CPhysicsWorld::HasVehicleForBiped(CBipedObject* pBiped)
{
	if (!pBiped)
		return false;
	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	return pActor && GetVehicleByActor(pActor) != nullptr;
}

int ParaEngine::CPhysicsWorld::AddWheelForBiped(CBipedObject* pBiped, const char* wheelConfig)
{
	if (!pBiped || !wheelConfig)
		return -1;
	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	IParaPhysicsVehicle* pVehicle = pActor ? GetVehicleByActor(pActor) : nullptr;
	if (!pVehicle)
		return -1;
	return AddWheelToVehicle(pVehicle, wheelConfig);
}

int ParaEngine::CPhysicsWorld::GetWheelCountForBiped(CBipedObject* pBiped)
{
	if (!pBiped)
		return 0;
	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	IParaPhysicsVehicle* pVehicle = pActor ? GetVehicleByActor(pActor) : nullptr;
	return pVehicle ? pVehicle->GetNumWheels() : 0;
}

float ParaEngine::CPhysicsWorld::GetVehicleSpeedForBiped(CBipedObject* pBiped)
{
	if (!pBiped)
		return 0.0f;
	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	IParaPhysicsVehicle* pVehicle = pActor ? GetVehicleByActor(pActor) : nullptr;
	return pVehicle ? pVehicle->GetCurrentSpeedKmHour() : 0.0f;
}

void ParaEngine::CPhysicsWorld::ResetVehicleSuspensionForBiped(CBipedObject* pBiped)
{
	if (!pBiped)
		return;
	IParaPhysicsActor* pActor = pBiped->GetDynamicPhysicsActor();
	IParaPhysicsVehicle* pVehicle = pActor ? GetVehicleByActor(pActor) : nullptr;
	if (pVehicle)
	{
		pVehicle->ResetSuspension();
	}
}

//////////////////////////////////////////////////////////////////////////
// Contraption v2: substep kinematics, force zones, event queue, features
//////////////////////////////////////////////////////////////////////////

void ParaEngine::CPhysicsWorld::OnPhysicsSubstep(float fFixedTimeStep, float fTimeOffsetFromStepEnd)
{
	// Re-pose kinematic controllers at the end time of this fixed substep, so a fast sweeper advances
	// 1/60 s per substep instead of teleporting a whole render frame at once (prevents tunnelling).
	// The render-frame pose is re-locked after the step by StepKinematicControllers(0.0), so the
	// final pose of legacy controllers stays bit-identical.
	if (m_bKinematicSubstep && !m_mapKinematicMotions.empty())
	{
		const double simT = m_dSimulationTime + (double)fTimeOffsetFromStepEnd;
		for (auto& kv : m_mapKinematicMotions)
		{
			IParaPhysicsActor* actor = kv.first;
			const KinematicMotionDesc& km = kv.second;
			if (!actor || km.m_mode == KinematicMotion_None)
				continue;
			bool bFrozen = false;
			const float t = GetKinematicLocalTime(km, simT, &bFrozen);
			Vector3 o, lv, av;
			Quaternion q;
			EvaluateKinematicMotion(km, t, o, q, lv, av);
			if (bFrozen)
			{
				lv = Vector3::ZERO;
				av = Vector3::ZERO;
			}
			Matrix4 worldMat;
			q.ToRotationMatrix(worldMat, o);
			actor->SetWorldTransform((const PARAMATRIX*)&worldMat);
			actor->SetLinearVelocity(PARAVECTOR3(lv.x, lv.y, lv.z));
			actor->SetAngularVelocity(PARAVECTOR3(av.x, av.y, av.z));
		}
	}
	ApplyForceZonesToBodies(fFixedTimeStep);
}

void ParaEngine::CPhysicsWorld::SetForceZoneStr(const char* sCmd)
{
	if (!sCmd || !sCmd[0])
		return;
	NPL::NPLObjectProxy msg = NPL::NPLHelper::StringToNPLTable(sCmd, (int)strlen(sCmd));
	if (msg.GetType() != NPL::NPLObjectBase::NPLObjectType_Table)
		return;
	std::string method = (msg["method"].GetType() == NPL::NPLObjectBase::NPLObjectType_String) ? (const std::string&)msg["method"] : "add";
	if (method == "clear")
	{
		m_forceZones.clear();
		return;
	}
	std::string name = (msg["name"].GetType() == NPL::NPLObjectBase::NPLObjectType_String) ? (const std::string&)msg["name"] : "";
	if (method == "remove")
	{
		for (auto it = m_forceZones.begin(); it != m_forceZones.end();)
		{
			if (it->m_name == name)
				it = m_forceZones.erase(it);
			else
				++it;
		}
		return;
	}
	if (method != "add" && method != "update")
		return;

	ForceZoneDesc z;
	z.m_name = name;
	Vector3 v;
	if (PhysicsWorld_ReadVector3(msg["center"], v))
		z.m_center = v;
	if (PhysicsWorld_ReadVector3(msg["halfSize"], v))
		z.m_halfSize = Vector3(std::fabs(v.x), std::fabs(v.y), std::fabs(v.z));
	if (msg["yaw"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		z.m_yaw = (float)(double)msg["yaw"];
	z.m_cosYaw = std::cos(z.m_yaw);
	z.m_sinYaw = std::sin(z.m_yaw);
	std::string mode = (msg["mode"].GetType() == NPL::NPLObjectBase::NPLObjectType_String) ? (const std::string&)msg["mode"] : "wind";
	z.m_mode = (mode == "buoyancy") ? ForceZoneDesc::Mode_Buoyancy : ((mode == "radial") ? ForceZoneDesc::Mode_Radial : ForceZoneDesc::Mode_Wind);
	bool bHasForce = PhysicsWorld_ReadVector3(msg["force"], v);
	if (bHasForce)
		z.m_force = v;
	else if (z.m_mode == ForceZoneDesc::Mode_Buoyancy)
		z.m_force = Vector3(0.f, 12.f, 0.f);
	if (msg["falloff"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		z.m_falloff = (std::min)(1.f, (std::max)(0.f, (float)(double)msg["falloff"]));
	z.m_strength = (msg["strength"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number) ? (float)(double)msg["strength"] : z.m_force.length();
	if (msg["drag"].GetType() == NPL::NPLObjectBase::NPLObjectType_Number)
		z.m_drag = (std::max)(0.f, (float)(double)msg["drag"]);
	else
		z.m_drag = (z.m_mode == ForceZoneDesc::Mode_Buoyancy) ? 1.5f : 0.f;
	if (msg["affectBodies"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		z.m_affectBodies = (bool)msg["affectBodies"];
	if (msg["affectPlayer"].GetType() == NPL::NPLObjectBase::NPLObjectType_Bool)
		z.m_affectPlayer = (bool)msg["affectPlayer"];

	if (!name.empty())
	{
		for (auto& existing : m_forceZones)
		{
			if (existing.m_name == name)
			{
				existing = z;
				return;
			}
		}
	}
	const size_t kMaxForceZones = 256;
	if (m_forceZones.size() < kMaxForceZones)
		m_forceZones.push_back(z);
}

const char* ParaEngine::CPhysicsWorld::GetForceZonesStr()
{
	static std::string sResult;
	NPL::NPLObjectProxy out;
	out["count"] = (double)m_forceZones.size();
	static const char* s_modeNames[] = { "wind", "buoyancy", "radial" };
	int i = 0;
	for (const auto& z : m_forceZones)
	{
		NPL::NPLObjectProxy item;
		item["name"] = z.m_name;
		item["mode"] = s_modeNames[(z.m_mode >= 0 && z.m_mode <= 2) ? z.m_mode : 0];
		item["center"][1] = (double)z.m_center.x; item["center"][2] = (double)z.m_center.y; item["center"][3] = (double)z.m_center.z;
		item["halfSize"][1] = (double)z.m_halfSize.x; item["halfSize"][2] = (double)z.m_halfSize.y; item["halfSize"][3] = (double)z.m_halfSize.z;
		item["force"][1] = (double)z.m_force.x; item["force"][2] = (double)z.m_force.y; item["force"][3] = (double)z.m_force.z;
		item["yaw"] = (double)z.m_yaw;
		item["falloff"] = (double)z.m_falloff;
		item["strength"] = (double)z.m_strength;
		item["drag"] = (double)z.m_drag;
		item["affectBodies"] = z.m_affectBodies;
		item["affectPlayer"] = z.m_affectPlayer;
		out[++i] = item;
	}
	NPL::NPLHelper::NPLTableToString(NULL, out, sResult);
	return sResult.c_str();
}

bool ParaEngine::CPhysicsWorld::ComputeForceZoneAcceleration(const Vector3& pos, float halfHeight, bool bForPlayer, Vector3& outAccel, float& outDrag) const
{
	outAccel = Vector3::ZERO;
	outDrag = 0.f;
	bool bInside = false;
	for (const auto& z : m_forceZones)
	{
		if (bForPlayer ? !z.m_affectPlayer : !z.m_affectBodies)
			continue;
		const Vector3 d = pos - z.m_center;
		// world -> zone local (inverse yaw). zone local +X maps to world (cos(yaw), 0, -sin(yaw)).
		const float lx = d.x * z.m_cosYaw - d.z * z.m_sinYaw;
		const float lz = d.x * z.m_sinYaw + d.z * z.m_cosYaw;
		const float ly = d.y;
		const float extraY = (z.m_mode == ForceZoneDesc::Mode_Buoyancy) ? (std::max)(0.f, halfHeight) : 0.f;
		if (std::fabs(lx) > z.m_halfSize.x || std::fabs(lz) > z.m_halfSize.z || std::fabs(ly) > z.m_halfSize.y + extraY)
			continue;
		bInside = true;
		outDrag += z.m_drag;
		if (z.m_mode == ForceZoneDesc::Mode_Wind)
		{
			float scale = 1.f;
			float flen = z.m_force.length();
			if (z.m_falloff > 0.f && flen > 1e-6f)
			{
				Vector3 dirW = z.m_force / flen;
				float dlx = dirW.x * z.m_cosYaw - dirW.z * z.m_sinYaw;
				float dly = dirW.y;
				float dlz = dirW.x * z.m_sinYaw + dirW.z * z.m_cosYaw;
				float ext = std::fabs(dlx) * z.m_halfSize.x + std::fabs(dly) * z.m_halfSize.y + std::fabs(dlz) * z.m_halfSize.z;
				if (ext > 1e-6f)
				{
					float proj = lx * dlx + ly * dly + lz * dlz;
					float s = (proj + ext) / (2.f * ext);
					s = (std::min)(1.f, (std::max)(0.f, s));
					scale = 1.f - z.m_falloff * s;
				}
			}
			outAccel += z.m_force * scale;
		}
		else if (z.m_mode == ForceZoneDesc::Mode_Buoyancy)
		{
			float top = z.m_center.y + z.m_halfSize.y;
			float depth = 1.f;
			if (halfHeight > 1e-4f)
			{
				depth = (top - (pos.y - halfHeight)) / (2.f * halfHeight);
				depth = (std::min)(1.f, (std::max)(0.f, depth));
			}
			outAccel += z.m_force * depth;
		}
		else
		{
			float r = d.length();
			if (r < 1e-5f)
				continue;
			float rmax = (std::max)(1e-4f, z.m_halfSize.length());
			float rn = (std::min)(1.f, r / rmax);
			float mag = z.m_strength * (1.f - z.m_falloff * rn);
			outAccel += d * (mag / r);
		}
	}
	return bInside;
}

void ParaEngine::CPhysicsWorld::ApplyForceZonesToBodies(float fTimeStep)
{
	if (m_forceZones.empty() || fTimeStep <= 0.f)
		return;
	for (IParaPhysicsActor* actor : m_mapDynamicActors)
	{
		if (!actor || actor->IsStaticOrKinematicObject())
			continue;
		float mass = actor->GetMass();
		if (mass <= 0.f)
			continue;
		PARAVECTOR3 o = actor->GetOrigin();
		float halfHeight = 0.f;
		PARAVECTOR3 mn, mx;
		if (actor->GetAabb(mn, mx))
			halfHeight = 0.5f * (mx.y - mn.y);
		Vector3 accel;
		float drag = 0.f;
		if (!ComputeForceZoneAcceleration(Vector3(o.x, o.y, o.z), halfHeight, false, accel, drag))
			continue;
		PARAVECTOR3 lv = actor->GetLinearVelocity();
		float dragFrac = (std::min)(1.f, drag * fTimeStep);
		Vector3 dv = accel * fTimeStep - Vector3(lv.x, lv.y, lv.z) * dragFrac;
		if (dv.squaredLength() < 1e-12f)
			continue;
		actor->ApplyCentralImpulse(PARAVECTOR3(dv.x * mass, dv.y * mass, dv.z * mass));
	}
}

std::string ParaEngine::CPhysicsWorld::GetActorName(IParaPhysicsActor* actor) const
{
	if (!actor)
		return std::string();
	CBaseObject* obj = (CBaseObject*)actor->GetUserData();
	return obj ? obj->GetIdentifier() : std::string();
}

void ParaEngine::CPhysicsWorld::PushPhysicsEvent(const char* type, const std::string& a, const std::string& b, float impulse)
{
	const size_t kMaxEvents = 64;
	PhysicsEventDesc e;
	e.m_type = type ? type : "";
	e.m_a = a;
	e.m_b = b;
	e.m_impulse = impulse;
	e.m_time = m_dSimulationTime;
	m_physicsEvents.push_back(e);
	while (m_physicsEvents.size() > kMaxEvents)
		m_physicsEvents.pop_front();
}

const char* ParaEngine::CPhysicsWorld::PopPhysicsEventsStr()
{
	static std::string sResult;
	NPL::NPLObjectProxy out;
	out["count"] = (double)m_physicsEvents.size();
	int i = 0;
	for (const auto& e : m_physicsEvents)
	{
		NPL::NPLObjectProxy item;
		item["type"] = e.m_type;
		item["a"] = e.m_a;
		item["b"] = e.m_b;
		item["impulse"] = (double)e.m_impulse;
		item["time"] = e.m_time;
		out[++i] = item;
	}
	m_physicsEvents.clear();
	NPL::NPLHelper::NPLTableToString(NULL, out, sResult);
	return sResult.c_str();
}

void ParaEngine::CPhysicsWorld::UpdateSensorRegistration(IParaPhysicsActor* actor)
{
	if (!actor)
		return;
	bool bSensor = (m_mapDynamicActors.find(actor) != m_mapDynamicActors.end()) &&
		((actor->GetCollisionFlags() & PHYSICS_CF_NO_CONTACT_RESPONSE) != 0);
	if (bSensor)
	{
		m_sensorActors.insert(actor);
	}
	else if (m_sensorActors.erase(actor) > 0)
	{
		for (auto it = m_sensorOverlaps.begin(); it != m_sensorOverlaps.end();)
		{
			if (it->first.first == (void*)actor)
				it = m_sensorOverlaps.erase(it);
			else
				++it;
		}
	}
}

void ParaEngine::CPhysicsWorld::ForgetActorInEvents(IParaPhysicsActor* actor)
{
	if (!actor)
		return;
	m_sensorActors.erase(actor);
	for (auto it = m_sensorOverlaps.begin(); it != m_sensorOverlaps.end();)
	{
		if (it->first.first == (void*)actor)
			it = m_sensorOverlaps.erase(it);
		else
			++it;
	}
	for (auto it = m_contactPairs.begin(); it != m_contactPairs.end();)
	{
		if (it->first.first == (void*)actor || it->first.second == (void*)actor)
			it = m_contactPairs.erase(it);
		else
			++it;
	}
}

void ParaEngine::CPhysicsWorld::UpdatePhysicsEvents()
{
	// 1. joint break: a breakable constraint that Bullet disabled during this step
	for (IParaPhysicsConstraint* c : m_constraints)
	{
		if (!c)
			continue;
		if (c->IsEnabled())
		{
			m_brokenConstraints.erase(c);
			continue;
		}
		float thr = c->GetBreakingThreshold();
		if (thr <= 0.f || thr >= 1e30f)
			continue;
		if (m_brokenConstraints.insert(c).second)
			PushPhysicsEvent("jointBreak", GetActorName(c->GetActorA()), GetActorName(c->GetActorB()), thr);
	}

	// 2. sensor overlaps (Bullet contacts + current player AABB) and impacts
	std::map<std::pair<void*, void*>, std::pair<std::string, std::string> > curOverlaps;
	const bool bNeedContacts = (!m_sensorActors.empty() || m_fImpactEventThreshold > 0.f) && m_pPhysicsWorld;
	if (bNeedContacts)
	{
		std::vector<ParaPhysicsContactPair> pairs;
		m_pPhysicsWorld->GetActiveContacts(pairs, 0.f);
		std::map<std::pair<void*, void*>, float> curContacts;
		for (const auto& cp : pairs)
		{
			IParaPhysicsActor* a = cp.m_pActorA;
			IParaPhysicsActor* b = cp.m_pActorB;
			if (!a || !b)
				continue;
			bool sa = m_sensorActors.find(a) != m_sensorActors.end();
			bool sb = m_sensorActors.find(b) != m_sensorActors.end();
			if (sa && sb)
				continue;
			if (sa || sb)
			{
				IParaPhysicsActor* s = sa ? a : b;
				IParaPhysicsActor* o = sa ? b : a;
				void* otherKey = o->GetUserData();
				if (!otherKey)
					continue; // ignore terrain block actors
				curOverlaps[std::make_pair((void*)s, otherKey)] = std::make_pair(GetActorName(s), GetActorName(o));
				continue;
			}
			if (m_fImpactEventThreshold > 0.f)
			{
				if (!a->GetUserData() && !b->GetUserData())
					continue;
				std::pair<void*, void*> key = ((void*)a < (void*)b) ? std::make_pair((void*)a, (void*)b) : std::make_pair((void*)b, (void*)a);
				float imp = cp.m_appliedImpulse;
				curContacts[key] = imp;
				if (imp >= m_fImpactEventThreshold)
				{
					auto itPrev = m_contactPairs.find(key);
					// new contact, or an impulse spike on an existing contact
					if (itPrev == m_contactPairs.end() || itPrev->second < m_fImpactEventThreshold * 0.5f)
						PushPhysicsEvent("impact", GetActorName(a), GetActorName(b), imp);
				}
			}
		}
		m_contactPairs.swap(curContacts);
	}
	else
	{
		m_contactPairs.clear();
	}

	if (!m_sensorActors.empty())
	{
		CSceneObject* pScene = CGlobals::GetScene();
		CBipedObject* pPlayer = pScene ? pScene->GetCurrentPlayer() : nullptr;
		if (pPlayer)
		{
			DVector3 p = pPlayer->GetPosition();
			float r = (std::max)(0.2f, pPlayer->GetPhysicsRadius());
			float h = (std::max)(0.5f, pPlayer->GetPhysicsHeight());
			Vector3 pmin((float)p.x - r, (float)p.y, (float)p.z - r);
			Vector3 pmax((float)p.x + r, (float)p.y + h, (float)p.z + r);
			for (IParaPhysicsActor* s : m_sensorActors)
			{
				PARAVECTOR3 mn, mx;
				if (!s->GetAabb(mn, mx))
					continue;
				if (pmax.x < mn.x || pmin.x > mx.x || pmax.y < mn.y || pmin.y > mx.y || pmax.z < mn.z || pmin.z > mx.z)
					continue;
				curOverlaps[std::make_pair((void*)s, (void*)pPlayer)] = std::make_pair(GetActorName(s), pPlayer->GetIdentifier());
			}
		}
	}

	for (const auto& kv : curOverlaps)
	{
		if (m_sensorOverlaps.find(kv.first) == m_sensorOverlaps.end())
			PushPhysicsEvent("sensorEnter", kv.second.first, kv.second.second, 0.f);
	}
	for (const auto& kv : m_sensorOverlaps)
	{
		if (curOverlaps.find(kv.first) == curOverlaps.end())
			PushPhysicsEvent("sensorExit", kv.second.first, kv.second.second, 0.f);
	}
	m_sensorOverlaps.swap(curOverlaps);
}

const char* ParaEngine::CPhysicsWorld::GetPhysicsFeatures()
{
	return "path,sensor,mask,forcezone,events,substep,limits3d,autoccd,localclock,vehicle_v2,jolt,miny";
}

void ParaEngine::CPhysicsWorld::ApplyAutoCCD(IParaPhysicsActor* actor, bool bEnable, bool bOnlyIfSmall)
{
	if (!actor)
		return;
	if (!bEnable)
	{
		actor->SetCcdMotionThreshold(0.f);
		actor->SetCcdSweptSphereRadius(0.f);
		return;
	}
	if (bOnlyIfSmall && actor->GetCcdMotionThreshold() > 0.f)
		return; // already configured
	PARAVECTOR3 mn, mx;
	if (!actor->GetAabb(mn, mx))
		return;
	float rawMin = (std::min)((std::min)(mx.x - mn.x, mx.y - mn.y), mx.z - mn.z);
	if (rawMin <= 1e-3f)
		return;
	// the bullet AABB includes ~0.04 collision margin on each side
	float minExtent = (std::max)(rawMin - 0.08f, rawMin * 0.5f);
	if (bOnlyIfSmall && minExtent >= 0.5f)
		return;
	actor->SetCcdMotionThreshold(minExtent * 0.5f);
	actor->SetCcdSweptSphereRadius(minExtent * 0.4f);
}
