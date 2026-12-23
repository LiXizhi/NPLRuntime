//-----------------------------------------------------------------------------
// Class:	ParaEngine Jolt Physics World wrapper (Jolt v5.7.0)
// Company: ParaEngine
// Date:	2026.11.30
//-----------------------------------------------------------------------------
#include "JoltPhysicsWorld.h"

#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <thread>

namespace ParaEngine
{
	namespace JoltPhysics
	{
		namespace
		{
			// Bullet-compatible collision & activation constants used across CPhysicsWorld / CBipedObject / NPL scripts
			constexpr int kCF_STATIC_OBJECT = 1;
			constexpr int kCF_KINEMATIC_OBJECT = 2;
			constexpr int kCF_NO_CONTACT_RESPONSE = 4;

			constexpr int kACTIVE_TAG = 1;
			constexpr int kISLAND_SLEEPING = 2;
			constexpr int kDISABLE_DEACTIVATION = 4;
			constexpr int kDISABLE_SIMULATION = 5;

			std::mutex g_joltInitMutex;
			int g_joltRefCount = 0;
#ifdef JPH_DEBUG_RENDERER
			CJoltDebugRenderer* g_joltDebugRenderer = nullptr;
#endif

			void JoltTraceImpl(const char* inFMT, ...)
			{
				va_list list;
				va_start(list, inFMT);
				char buffer[1024];
				std::vsnprintf(buffer, sizeof(buffer), inFMT, list);
				va_end(list);
			}

			void AcquireJoltGlobalRuntime()
			{
				std::lock_guard<std::mutex> lock(g_joltInitMutex);
				if (g_joltRefCount++ == 0)
				{
					JPH::RegisterDefaultAllocator();
					JPH::Trace = JoltTraceImpl;
					JPH::Factory::sInstance = new JPH::Factory();
					JPH::RegisterTypes();
#ifdef JPH_DEBUG_RENDERER
					g_joltDebugRenderer = new CJoltDebugRenderer();
#endif
				}
			}

			void ReleaseJoltGlobalRuntime()
			{
				std::lock_guard<std::mutex> lock(g_joltInitMutex);
				if (--g_joltRefCount <= 0)
				{
					g_joltRefCount = 0;
#ifdef JPH_DEBUG_RENDERER
					delete g_joltDebugRenderer;
					g_joltDebugRenderer = nullptr;
#endif
					JPH::UnregisterTypes();
					delete JPH::Factory::sInstance;
					JPH::Factory::sInstance = nullptr;
				}
			}

			/** Convert ParaEngine 3x3 row-vector rotation matrix (rows = local X/Y/Z axes in world space) to JPH::Quat. */
			JPH::Quat ParaMatrix3x3ToJoltQuat(const PARAMATRIX3x3& r)
			{
				JPH::Mat44 m(
					JPH::Vec4(r._11, r._12, r._13, 0.0f),
					JPH::Vec4(r._21, r._22, r._23, 0.0f),
					JPH::Vec4(r._31, r._32, r._33, 0.0f),
					JPH::Vec4(0.0f, 0.0f, 0.0f, 1.0f));
				return m.GetQuaternion().Normalized();
			}

			/** Convert ParaEngine 4x4 row-vector matrix (identical memory layout to OpenGL column-major float[16]) to Jolt pos + rot. */
			void ParaMatrix4x4ToJoltPose(const PARAMATRIX* pMat, JPH::RVec3& outPos, JPH::Quat& outRot)
			{
				const float* f = reinterpret_cast<const float*>(pMat);
				JPH::Vec3 col0(f[0], f[1], f[2]);
				JPH::Vec3 col1(f[4], f[5], f[6]);
				JPH::Vec3 col2(f[8], f[9], f[10]);
				float l0 = col0.Length();
				float l1 = col1.Length();
				float l2 = col2.Length();
				if (l0 > 1e-6f) col0 /= l0; else col0 = JPH::Vec3::sAxisX();
				if (l1 > 1e-6f) col1 /= l1; else col1 = JPH::Vec3::sAxisY();
				if (l2 > 1e-6f) col2 /= l2; else col2 = JPH::Vec3::sAxisZ();
				JPH::Mat44 rotMat(JPH::Vec4(col0, 0.f), JPH::Vec4(col1, 0.f), JPH::Vec4(col2, 0.f), JPH::Vec4(0.f, 0.f, 0.f, 1.f));
				outRot = rotMat.GetQuaternion().Normalized();
				outPos = JPH::RVec3(f[12], f[13], f[14]);
			}

			void JoltMat44ToParaMatrix(const JPH::RMat44& inMat, PARAMATRIX* pOut)
			{
				float* out = reinterpret_cast<float*>(pOut);
				for (int col = 0; col < 4; ++col)
				{
					const JPH::Vec4 c = inMat.GetColumn4(col);
					out[col * 4 + 0] = c.GetX();
					out[col * 4 + 1] = c.GetY();
					out[col * 4 + 2] = c.GetZ();
					out[col * 4 + 3] = c.GetW();
				}
			}

			/** Build orthonormal basis (axisX = normalized rawAxis, axisY = perpendicular) matching Bullet's BuildAxisConstraintFrame. */
			void BuildConstraintBasisFromAxis(const JPH::Vec3& rawAxis, JPH::Vec3& outAxisX, JPH::Vec3& outAxisY)
			{
				JPH::Vec3 dir = rawAxis;
				const float lenSq = dir.LengthSq();
				if (lenSq > 1e-12f)
					dir /= std::sqrt(lenSq);
				else
					dir = JPH::Vec3::sAxisX();

				const JPH::Vec3 unitX = JPH::Vec3::sAxisX();
				const float dot = unitX.Dot(dir);
				JPH::Quat q = JPH::Quat::sIdentity();
				if (dot < -0.9999f)
					q = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), JPH::JPH_PI);
				else if (dot < 0.9999f)
					q = JPH::Quat::sFromTo(unitX, dir);

				outAxisX = (q * JPH::Vec3::sAxisX()).Normalized();
				outAxisY = (q * JPH::Vec3::sAxisY()).Normalized();
			}

			uint64_t MakeBodyPairKey(JPH::BodyID a, JPH::BodyID b)
			{
				const uint32_t ia = a.GetIndexAndSequenceNumber();
				const uint32_t ib = b.GetIndexAndSequenceNumber();
				return (ia < ib) ? ((uint64_t(ia) << 32) | uint64_t(ib)) : ((uint64_t(ib) << 32) | uint64_t(ia));
			}

			/** Pack quantized integer voxel grid coordinates (step = 2 * halfExtent) into a 64-bit spatial key. */
			uint64_t PackTerrainGridCell(int32_t gx, int32_t gy, int32_t gz)
			{
				const uint64_t ux = (uint64_t)(uint32_t)(gx + 524288) & 0xFFFFFu;
				const uint64_t uy = (uint64_t)(uint32_t)(gy + 524288) & 0xFFFFFu;
				const uint64_t uz = (uint64_t)(uint32_t)(gz + 524288) & 0xFFFFFu;
				return (ux << 40) | (uy << 20) | uz;
			}

			bool ComputeBoxBlockGridCoords(const JPH::Shape* shape, const JPH::RVec3& pos, int32_t& gx, int32_t& gy, int32_t& gz)
			{
				if (!shape || shape->GetSubType() != JPH::EShapeSubType::Box)
					return false;
				const auto* box = static_cast<const JPH::BoxShape*>(shape);
				const JPH::Vec3 he = box->GetHalfExtent();
				const float sx = he.GetX() * 2.0f;
				const float sy = he.GetY() * 2.0f;
				const float sz = he.GetZ() * 2.0f;
				if (sx < 0.1f || std::fabs(sx - sy) > 1e-3f || std::fabs(sx - sz) > 1e-3f)
					return false;
				const float invS = 1.0f / sx;
				gx = (int32_t)std::floor((float)pos.GetX() * invS + 1e-3f);
				gy = (int32_t)std::floor((float)pos.GetY() * invS + 1e-3f);
				gz = (int32_t)std::floor((float)pos.GetZ() * invS + 1e-3f);
				return true;
			}

			JPH::RefConst<JPH::Shape> MakePrimitiveShape(const std::string& shapeType, float hx, float hy, float hz)
			{
				hx = std::max(hx, 0.005f);
				hy = std::max(hy, 0.005f);
				hz = std::max(hz, 0.005f);

				if (shapeType == "sphere")
				{
					return new JPH::SphereShape(hx);
				}
				if (shapeType == "capsule")
				{
					const float radius = hx;
					const float halfCyl = (hy > radius) ? (hy - radius) : 0.0f;
					if (halfCyl <= 1e-4f)
						return new JPH::SphereShape(radius);
					return new JPH::CapsuleShape(halfCyl, radius);
				}
				if (shapeType == "cylinder")
				{
					const float radius = std::max(0.005f, 0.5f * (hx + hz));
					const float convexR = std::min(0.05f, 0.25f * std::min(hy, radius));
					return new JPH::CylinderShape(hy, radius, convexR);
				}
				if (shapeType == "cylinderX")
				{
					const float radius = std::max(0.005f, 0.5f * (hy + hz));
					const float convexR = std::min(0.05f, 0.25f * std::min(hx, radius));
					JPH::RefConst<JPH::Shape> cylY = new JPH::CylinderShape(hx, radius, convexR);
					return new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), -0.5f * JPH::JPH_PI), cylY);
				}
				if (shapeType == "cylinderZ")
				{
					const float radius = std::max(0.005f, 0.5f * (hx + hy));
					const float convexR = std::min(0.05f, 0.25f * std::min(hz, radius));
					JPH::RefConst<JPH::Shape> cylY = new JPH::CylinderShape(hz, radius, convexR);
					return new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI), cylY);
				}
				if (shapeType == "cone")
				{
					JPH::Array<JPH::Vec3> pts;
					pts.reserve(17);
					pts.push_back(JPH::Vec3(0.f, hy, 0.f)); // apex
					const int kSegs = 16;
					for (int i = 0; i < kSegs; ++i)
					{
						const float a = (2.0f * JPH::JPH_PI * (float)i) / (float)kSegs;
						pts.push_back(JPH::Vec3(hx * std::cos(a), -hy, hx * std::sin(a)));
					}
					const float minDim = std::min(hx, hy);
					JPH::ConvexHullShapeSettings hullSettings(pts, std::min(0.02f, 0.2f * minDim));
					auto res = hullSettings.Create();
					if (res.IsValid())
						return res.Get();
				}
				if (shapeType == "box")
				{
					return new JPH::BoxShape(JPH::Vec3(hx, hy, hz), 0.0f);
				}
				return nullptr;
			}
		}

		//////////////////////////////////////////////////////////////////////////
		// CJoltContactListener
		//////////////////////////////////////////////////////////////////////////

		void CJoltContactListener::ClearContacts()
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_contacts.clear();
		}

		void CJoltContactListener::RemoveContactsForActor(const IParaPhysicsActor* pActor)
		{
			if (!pActor)
				return;
			std::lock_guard<std::mutex> lock(m_mutex);
			m_contacts.erase(
				std::remove_if(m_contacts.begin(), m_contacts.end(),
					[pActor](const ParaPhysicsContactPair& c)
					{
						return c.m_pActorA == pActor || c.m_pActorB == pActor;
					}),
				m_contacts.end());
		}

		void CJoltContactListener::CopyContacts(std::vector<ParaPhysicsContactPair>& outContacts, float minImpulse) const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			outContacts.clear();
			outContacts.reserve(m_contacts.size());
			for (const auto& c : m_contacts)
			{
				if (c.m_appliedImpulse >= minImpulse)
					outContacts.push_back(c);
			}
		}

		void CJoltContactListener::AddDisabledBodyPair(uint64_t key)
		{
			if (key != 0)
				m_disabledPairs.insert(key);
		}

		void CJoltContactListener::RemoveDisabledBodyPair(uint64_t key)
		{
			if (key != 0)
				m_disabledPairs.erase(key);
		}

		void CJoltContactListener::ClearDisabledBodyPairs()
		{
			m_disabledPairs.clear();
		}

		void CJoltContactListener::RegisterTerrainBlockCell(uint64_t cellKey)
		{
			++m_terrainBlockCells[cellKey];
		}

		void CJoltContactListener::UnregisterTerrainBlockCell(uint64_t cellKey)
		{
			auto it = m_terrainBlockCells.find(cellKey);
			if (it != m_terrainBlockCells.end())
			{
				if (it->second <= 1u)
					m_terrainBlockCells.erase(it);
				else
					--it->second;
			}
		}

		void CJoltContactListener::ClearTerrainBlockCells()
		{
			m_terrainBlockCells.clear();
		}

		JPH::ValidateResult CJoltContactListener::OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2, JPH::RVec3Arg /*inBaseOffset*/, const JPH::CollideShapeResult& inCollisionResult)
		{
			// 1. Reject contacts between bodies connected by a joint with m_disableCollisionsBetweenBodies = true
			if (!m_disabledPairs.empty())
			{
				const uint64_t key = MakeBodyPairKey(inBody1.GetID(), inBody2.GetID());
				if (m_disabledPairs.find(key) != m_disabledPairs.end())
					return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
			}

			// 2. Reject internal voxel seam/edge ghost collisions against adjacent TERRAIN_BLOCK static cubes
			if (!m_terrainBlockCells.empty())
			{
				const bool b2Block = inBody2.IsStatic() && (inBody2.GetBroadPhaseLayer() == BroadPhaseLayers::TERRAIN_BLOCK);
				const bool b1Block = !b2Block && inBody1.IsStatic() && (inBody1.GetBroadPhaseLayer() == BroadPhaseLayers::TERRAIN_BLOCK);
				if (b2Block || b1Block)
				{
					const JPH::Body& blockBody = b2Block ? inBody2 : inBody1;
					int32_t gx = 0, gy = 0, gz = 0;
					if (ComputeBoxBlockGridCoords(blockBody.GetShape(), blockBody.GetPosition(), gx, gy, gz))
					{
						// Outward normal pointing from blockBody toward the dynamic body
						JPH::Vec3 n = b2Block ? -inCollisionResult.mPenetrationAxis : inCollisionResult.mPenetrationAxis;
						const float lenSq = n.LengthSq();
						if (lenSq > 1e-12f)
						{
							n /= std::sqrt(lenSq);
							// If any significant normal component points directly into an occupied neighbor block cell,
							// this contact hit a buried internal seam face or rounded seam edge rather than an exposed surface!
							if (std::fabs(n.GetX()) > 0.01f &&
								m_terrainBlockCells.find(PackTerrainGridCell(gx + (n.GetX() > 0.f ? 1 : -1), gy, gz)) != m_terrainBlockCells.end())
							{
								return JPH::ValidateResult::RejectContact;
							}
							if (std::fabs(n.GetZ()) > 0.01f &&
								m_terrainBlockCells.find(PackTerrainGridCell(gx, gy, gz + (n.GetZ() > 0.f ? 1 : -1))) != m_terrainBlockCells.end())
							{
								return JPH::ValidateResult::RejectContact;
							}
							if (std::fabs(n.GetY()) > 0.01f &&
								m_terrainBlockCells.find(PackTerrainGridCell(gx, gy + (n.GetY() > 0.f ? 1 : -1), gz)) != m_terrainBlockCells.end())
							{
								return JPH::ValidateResult::RejectContact;
							}
						}
					}
				}
			}

			return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
		}

		void CJoltContactListener::OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings)
		{
			RecordManifold(inBody1, inBody2, inManifold, ioSettings);
		}

		void CJoltContactListener::OnContactPersisted(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings)
		{
			RecordManifold(inBody1, inBody2, inManifold, ioSettings);
		}

		void CJoltContactListener::RecordManifold(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings)
		{
			if (inManifold.mRelativeContactPointsOn2.empty())
				return;

			auto* actorA = reinterpret_cast<IParaPhysicsActor*>((uintptr_t)inBody1.GetUserData());
			auto* actorB = reinterpret_cast<IParaPhysicsActor*>((uintptr_t)inBody2.GetUserData());
			if (!actorA || !actorB)
				return;

			float maxImpulse = 0.0f;
			JPH::uint bestIdx = 0;

			if (!ioSettings.mIsSensor && !inBody1.IsSensor() && !inBody2.IsSensor())
			{
				JPH::CollisionEstimationResult est;
				JPH::EstimateCollisionResponse(inBody1, inBody2, inManifold, est, ioSettings, 1.0f, 4);
				for (JPH::uint i = 0; i < est.mContactImpulse.size(); ++i)
				{
					if (est.mContactImpulse[i] > maxImpulse)
					{
						maxImpulse = est.mContactImpulse[i];
						bestIdx = i;
					}
				}
				// Resting contact fallback: if bodies are resting under gravity with near-zero relative pre-step velocity,
				// EstimateCollisionResponse yields ~0, whereas Bullet reports normal support impulse m * g * dt.
				if (maxImpulse < 1e-4f && inManifold.mPenetrationDepth >= -0.02f)
				{
					float dynMass = 0.0f;
					if (inBody1.IsDynamic())
						dynMass = 1.0f / std::max(1e-6f, inBody1.GetMotionPropertiesUnchecked()->GetInverseMass());
					if (inBody2.IsDynamic())
					{
						float m2 = 1.0f / std::max(1e-6f, inBody2.GetMotionPropertiesUnchecked()->GetInverseMass());
						dynMass = (dynMass > 0.f) ? std::min(dynMass, m2) : m2;
					}
					maxImpulse = dynMass * 10.0f * (1.0f / 60.0f);
				}
			}

			if (bestIdx >= (JPH::uint)inManifold.mRelativeContactPointsOn2.size())
				bestIdx = 0;
			const JPH::RVec3 ptWorld = inManifold.GetWorldSpaceContactPointOn2(bestIdx);
			ParaPhysicsContactPair pair;
			pair.m_pActorA = actorA;
			pair.m_pActorB = actorB;
			pair.m_hitPointWorld = PARAVECTOR3((float)ptWorld.GetX(), (float)ptWorld.GetY(), (float)ptWorld.GetZ());
			pair.m_hitNormalWorld = PARAVECTOR3(inManifold.mWorldSpaceNormal.GetX(), inManifold.mWorldSpaceNormal.GetY(), inManifold.mWorldSpaceNormal.GetZ());
			pair.m_appliedImpulse = maxImpulse;

			std::lock_guard<std::mutex> lock(m_mutex);
			m_contacts.push_back(pair);
		}

		//////////////////////////////////////////////////////////////////////////
		// JoltPhysicsActor
		//////////////////////////////////////////////////////////////////////////

		JoltPhysicsActor::JoltPhysicsActor(JPH::BodyID bodyId, CJoltPhysicsWorld* pWorld, JoltPhysicsShape* pShape, float mass, short group, short mask)
			: m_bodyId(bodyId), m_pWorld(pWorld), m_pShape(pShape), m_mass(mass), m_group(group), m_mask(mask)
		{
			m_collisionFlags = (mass > 0.0f) ? 0 : kCF_STATIC_OBJECT;
			if (m_pShape && m_pShape->m_shape && mass > 0.0f)
			{
				JPH::MassProperties mp = m_pShape->m_shape->GetMassProperties();
				mp.ScaleToMass(mass);
				const JPH::Vec3 diag = mp.mInertia.GetDiagonal3();
				m_localInertia = PARAVECTOR3(diag.GetX(), diag.GetY(), diag.GetZ());
			}
			if (m_pWorld && m_pWorld->GetPhysicsSystem() && !m_bodyId.IsInvalid())
			{
				JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
				m_kinematicPinnedPos = bi.GetPosition(m_bodyId);
				m_kinematicPinnedRot = bi.GetRotation(m_bodyId);
			}
		}

		JoltPhysicsActor::~JoltPhysicsActor() = default;

		PARAMATRIX* JoltPhysicsActor::GetWorldTransform(PARAMATRIX* pOut)
		{
			static PARAMATRIX s_OutputMatrix;
			if (!pOut)
				pOut = &s_OutputMatrix;
			if (m_pWorld && m_pWorld->GetPhysicsSystem() && !m_bodyId.IsInvalid())
			{
				const JPH::RMat44 worldMat = m_pWorld->GetBodyInterface().GetWorldTransform(m_bodyId);
				JoltMat44ToParaMatrix(worldMat, pOut);
			}
			return pOut;
		}

		PARAVECTOR3 JoltPhysicsActor::GetOrigin()
		{
			if (m_pWorld && m_pWorld->GetPhysicsSystem() && !m_bodyId.IsInvalid())
			{
				const JPH::RVec3 p = m_pWorld->GetBodyInterface().GetPosition(m_bodyId);
				return PARAVECTOR3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ());
			}
			return PARAVECTOR3(0.f, 0.f, 0.f);
		}

		void JoltPhysicsActor::SetWorldTransform(const PARAMATRIX* pMatrix)
		{
			if (!pMatrix || !m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::RVec3 pos;
			JPH::Quat rot;
			ParaMatrix4x4ToJoltPose(pMatrix, pos, rot);
			m_kinematicPinnedPos = pos;
			m_kinematicPinnedRot = rot;
			m_pWorld->GetBodyInterface().SetPositionAndRotation(m_bodyId, pos, rot,
				IsStaticObject() ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
		}

		void JoltPhysicsActor::ApplyCentralImpulse(const PARAVECTOR3& impulse)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticOrKinematicObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			const JPH::Vec3 imp(impulse.x * m_linearFactor.x, impulse.y * m_linearFactor.y, impulse.z * m_linearFactor.z);
			m_pWorld->GetBodyInterface().AddImpulse(m_bodyId, imp);
		}

		void JoltPhysicsActor::ApplyCentralForce(const PARAVECTOR3& force)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticOrKinematicObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			const JPH::Vec3 f(force.x * m_linearFactor.x, force.y * m_linearFactor.y, force.z * m_linearFactor.z);
			m_pWorld->GetBodyInterface().AddForce(m_bodyId, f);
		}

		void JoltPhysicsActor::ApplyForce(const PARAVECTOR3& force, const PARAVECTOR3& relPos)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticOrKinematicObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			const JPH::RVec3 worldPt = bi.GetCenterOfMassPosition(m_bodyId) + JPH::Vec3(relPos.x, relPos.y, relPos.z);
			const JPH::Vec3 f(force.x * m_linearFactor.x, force.y * m_linearFactor.y, force.z * m_linearFactor.z);
			bi.AddForce(m_bodyId, f, worldPt);
		}

		void JoltPhysicsActor::ApplyImpulse(const PARAVECTOR3& impulse, const PARAVECTOR3& relPos)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticOrKinematicObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			const JPH::RVec3 worldPt = bi.GetCenterOfMassPosition(m_bodyId) + JPH::Vec3(relPos.x, relPos.y, relPos.z);
			const JPH::Vec3 imp(impulse.x * m_linearFactor.x, impulse.y * m_linearFactor.y, impulse.z * m_linearFactor.z);
			bi.AddImpulse(m_bodyId, imp, worldPt);
		}

		void JoltPhysicsActor::ApplyTorque(const PARAVECTOR3& torque)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticOrKinematicObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			const JPH::Vec3 t(torque.x * m_angularFactor.x, torque.y * m_angularFactor.y, torque.z * m_angularFactor.z);
			m_pWorld->GetBodyInterface().AddTorque(m_bodyId, t);
		}

		void JoltPhysicsActor::ApplyTorqueImpulse(const PARAVECTOR3& torqueImpulse)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticOrKinematicObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			const JPH::Vec3 ti(torqueImpulse.x * m_angularFactor.x, torqueImpulse.y * m_angularFactor.y, torqueImpulse.z * m_angularFactor.z);
			m_pWorld->GetBodyInterface().AddAngularImpulse(m_bodyId, ti);
		}

		void JoltPhysicsActor::ClearForces()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded())
			{
				JPH::Body& b = lock.GetBody();
				if ((b.GetMotionPropertiesUnchecked() != nullptr))
				{
					b.GetMotionPropertiesUnchecked()->ResetForce();
					b.GetMotionPropertiesUnchecked()->ResetTorque();
				}
			}
		}

		void JoltPhysicsActor::SetKinematic(bool bKinematic)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			if (bKinematic)
			{
				m_collisionFlags = (m_collisionFlags & ~kCF_STATIC_OBJECT) | kCF_KINEMATIC_OBJECT;
				m_activationState = kDISABLE_DEACTIVATION;
				m_kinematicPinnedPos = bi.GetPosition(m_bodyId);
				m_kinematicPinnedRot = bi.GetRotation(m_bodyId);
				bi.SetMotionType(m_bodyId, JPH::EMotionType::Kinematic, JPH::EActivation::Activate);
				m_pWorld->m_kinematicActors.insert(this);
				JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
				if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
					lock.GetBody().SetAllowSleeping(false);
			}
			else
			{
				m_pWorld->m_kinematicActors.erase(this);
				m_collisionFlags &= ~kCF_KINEMATIC_OBJECT;
				if (m_mass > 0.0f)
				{
					m_collisionFlags &= ~kCF_STATIC_OBJECT;
					m_activationState = kACTIVE_TAG;
					SetMass(m_mass);
				}
				else
				{
					m_collisionFlags |= kCF_STATIC_OBJECT;
					bi.SetMotionType(m_bodyId, JPH::EMotionType::Static, JPH::EActivation::DontActivate);
				}
			}
		}

		void JoltPhysicsActor::Activate()
		{
			if (m_pWorld && m_pWorld->GetPhysicsSystem() && !m_bodyId.IsInvalid() && !IsStaticObject())
			{
				m_pWorld->FlushPendingStaticBatch();
				m_pWorld->GetBodyInterface().ActivateBody(m_bodyId);
			}
		}

		bool JoltPhysicsActor::IsActive()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return false;
			return m_pWorld->GetBodyInterface().IsActive(m_bodyId);
		}

		bool JoltPhysicsActor::IsStaticObject()
		{
			return (m_collisionFlags & kCF_STATIC_OBJECT) != 0 && (m_collisionFlags & kCF_KINEMATIC_OBJECT) == 0;
		}

		bool JoltPhysicsActor::IsKinematicObject()
		{
			return (m_collisionFlags & kCF_KINEMATIC_OBJECT) != 0;
		}

		bool JoltPhysicsActor::IsStaticOrKinematicObject()
		{
			return (m_collisionFlags & (kCF_STATIC_OBJECT | kCF_KINEMATIC_OBJECT)) != 0;
		}

		float JoltPhysicsActor::GetMass()
		{
			return IsStaticOrKinematicObject() ? 0.0f : m_mass;
		}

		void JoltPhysicsActor::SetMass(float mass)
		{
			m_mass = (mass > 0.0f) ? mass : 0.0f;
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();

			if (m_mass > 0.0f)
			{
				m_pWorld->m_kinematicActors.erase(this);
				m_collisionFlags &= ~(kCF_STATIC_OBJECT | kCF_KINEMATIC_OBJECT);
				{
					JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
					if (lock.Succeeded())
					{
						JPH::Body& b = lock.GetBody();
						if ((b.GetMotionPropertiesUnchecked() != nullptr) && m_pShape && m_pShape->m_shape)
						{
							JPH::MassProperties mp = m_pShape->m_shape->GetMassProperties();
							mp.ScaleToMass(m_mass);
							const JPH::Vec3 diag = mp.mInertia.GetDiagonal3();
							m_localInertia = PARAVECTOR3(diag.GetX(), diag.GetY(), diag.GetZ());
							b.GetMotionPropertiesUnchecked()->SetMassProperties(JPH::EAllowedDOFs::All, mp);
							if (m_activationState != kDISABLE_DEACTIVATION)
							{
								m_activationState = kACTIVE_TAG;
								b.SetAllowSleeping(true);
							}
						}
					}
				}
				bi.SetMotionType(m_bodyId, JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
				UpdateAllowedDOFs();
			}
			else if (!IsKinematicObject())
			{
				m_collisionFlags |= kCF_STATIC_OBJECT;
				bi.SetMotionType(m_bodyId, JPH::EMotionType::Static, JPH::EActivation::DontActivate);
			}
		}

		PARAVECTOR3 JoltPhysicsActor::GetLocalInertia()
		{
			return m_localInertia;
		}

		void JoltPhysicsActor::SetLocalInertia(const PARAVECTOR3& inertia)
		{
			m_localInertia = inertia;
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || m_mass <= 0.0f)
				return;
			JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
			{
				JPH::MassProperties mp;
				mp.mMass = m_mass;
				mp.mInertia = JPH::Mat44::sScale(JPH::Vec3(
					std::max(1e-4f, inertia.x),
					std::max(1e-4f, inertia.y),
					std::max(1e-4f, inertia.z)));
				lock.GetBody().GetMotionPropertiesUnchecked()->SetMassProperties(JPH::EAllowedDOFs::All, mp);
			}
			UpdateAllowedDOFs();
		}

		PARAVECTOR3 JoltPhysicsActor::GetGravity()
		{
			return m_gravity;
		}

		void JoltPhysicsActor::SetGravity(const PARAVECTOR3& gravity)
		{
			m_gravity = gravity;
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->FlushPendingStaticBatch();
			// World gravity is (0, -10, 0). If X==0 and Z==0, use Jolt's zero-overhead GravityFactor directly!
			if (std::fabs(gravity.x) < 1e-5f && std::fabs(gravity.z) < 1e-5f)
			{
				m_hasCustomGravity = false;
				m_pWorld->m_customStepActors.erase(this);
				m_pWorld->GetBodyInterface().SetGravityFactor(m_bodyId, gravity.y / -10.0f);
			}
			else
			{
				m_hasCustomGravity = true;
				m_pWorld->GetBodyInterface().SetGravityFactor(m_bodyId, 0.0f);
				m_pWorld->m_customStepActors.insert(this);
			}
		}

		float JoltPhysicsActor::GetLinearDamping()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return 0.0f;
			JPH::BodyLockRead lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
				return lock.GetBody().GetMotionPropertiesUnchecked()->GetLinearDamping();
			return 0.0f;
		}

		void JoltPhysicsActor::SetLinearDamping(float damping)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
				lock.GetBody().GetMotionPropertiesUnchecked()->SetLinearDamping(std::max(0.0f, damping));
		}

		float JoltPhysicsActor::GetAngularDamping()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return 0.0f;
			JPH::BodyLockRead lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
				return lock.GetBody().GetMotionPropertiesUnchecked()->GetAngularDamping();
			return 0.0f;
		}

		void JoltPhysicsActor::SetAngularDamping(float damping)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
				lock.GetBody().GetMotionPropertiesUnchecked()->SetAngularDamping(std::max(0.0f, damping));
		}

		void JoltPhysicsActor::UpdateAllowedDOFs()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || m_mass <= 0.0f)
				return;
			uint8_t dofs = 0;
			if (std::fabs(m_linearFactor.x) > 1e-5f)  dofs |= (uint8_t)JPH::EAllowedDOFs::TranslationX;
			if (std::fabs(m_linearFactor.y) > 1e-5f)  dofs |= (uint8_t)JPH::EAllowedDOFs::TranslationY;
			if (std::fabs(m_linearFactor.z) > 1e-5f)  dofs |= (uint8_t)JPH::EAllowedDOFs::TranslationZ;
			if (std::fabs(m_angularFactor.x) > 1e-5f) dofs |= (uint8_t)JPH::EAllowedDOFs::RotationX;
			if (std::fabs(m_angularFactor.y) > 1e-5f) dofs |= (uint8_t)JPH::EAllowedDOFs::RotationY;
			if (std::fabs(m_angularFactor.z) > 1e-5f) dofs |= (uint8_t)JPH::EAllowedDOFs::RotationZ;
			if (dofs == 0)
				return; // Jolt requires at least one DOF on a dynamic body

			JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr) && m_pShape && m_pShape->m_shape)
			{
				JPH::MassProperties mp;
				mp.mMass = m_mass;
				mp.mInertia = JPH::Mat44::sScale(JPH::Vec3(
					std::max(1e-4f, m_localInertia.x),
					std::max(1e-4f, m_localInertia.y),
					std::max(1e-4f, m_localInertia.z)));
				lock.GetBody().GetMotionPropertiesUnchecked()->SetMassProperties((JPH::EAllowedDOFs)dofs, mp);
			}
		}

		void JoltPhysicsActor::ApplyCustomSubstepEffects(float dt)
		{
			if (!m_hasCustomGravity || IsStaticOrKinematicObject() || m_mass <= 0.0f)
				return;
			ApplyCentralImpulse(PARAVECTOR3(m_gravity.x * m_mass * dt, m_gravity.y * m_mass * dt, m_gravity.z * m_mass * dt));
		}

		PARAVECTOR3 JoltPhysicsActor::GetLinearFactor() { return m_linearFactor; }
		void JoltPhysicsActor::SetLinearFactor(const PARAVECTOR3& factor)
		{
			m_linearFactor = factor;
			UpdateAllowedDOFs();
		}

		PARAVECTOR3 JoltPhysicsActor::GetAngularFactor() { return m_angularFactor; }
		void JoltPhysicsActor::SetAngularFactor(const PARAVECTOR3& factor)
		{
			m_angularFactor = factor;
			UpdateAllowedDOFs();
		}

		PARAVECTOR3 JoltPhysicsActor::GetLinearVelocity()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return PARAVECTOR3(0.f, 0.f, 0.f);
			const JPH::Vec3 v = m_pWorld->GetBodyInterface().GetLinearVelocity(m_bodyId);
			return PARAVECTOR3(v.GetX(), v.GetY(), v.GetZ());
		}

		void JoltPhysicsActor::SetLinearVelocity(const PARAVECTOR3& velocity)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			const JPH::Vec3 v(velocity.x, velocity.y, velocity.z);
			bi.SetLinearVelocity(m_bodyId, v);
			if (!v.IsNearZero())
				bi.ActivateBody(m_bodyId);
		}

		PARAVECTOR3 JoltPhysicsActor::GetAngularVelocity()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return PARAVECTOR3(0.f, 0.f, 0.f);
			const JPH::Vec3 w = m_pWorld->GetBodyInterface().GetAngularVelocity(m_bodyId);
			return PARAVECTOR3(w.GetX(), w.GetY(), w.GetZ());
		}

		void JoltPhysicsActor::SetAngularVelocity(const PARAVECTOR3& velocity)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			const JPH::Vec3 w(velocity.x, velocity.y, velocity.z);
			bi.SetAngularVelocity(m_bodyId, w);
			if (!w.IsNearZero())
				bi.ActivateBody(m_bodyId);
		}

		int JoltPhysicsActor::GetActivationState()
		{
			if (m_activationState == kDISABLE_DEACTIVATION || m_activationState == kDISABLE_SIMULATION)
				return m_activationState;
			return IsActive() ? kACTIVE_TAG : kISLAND_SLEEPING;
		}

		void JoltPhysicsActor::SetActivationState(int state)
		{
			m_activationState = state;
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			{
				JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
				if (lock.Succeeded() && (lock.GetBody().GetMotionPropertiesUnchecked() != nullptr))
					lock.GetBody().SetAllowSleeping(state != kDISABLE_DEACTIVATION);
			}
			if (state == kACTIVE_TAG || state == kDISABLE_DEACTIVATION)
				bi.ActivateBody(m_bodyId);
			else if (state == kISLAND_SLEEPING)
				bi.DeactivateBody(m_bodyId);
		}

		float JoltPhysicsActor::GetRestitution()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return 0.0f;
			return m_pWorld->GetBodyInterface().GetRestitution(m_bodyId);
		}

		void JoltPhysicsActor::SetRestitution(float restitution)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->GetBodyInterface().SetRestitution(m_bodyId, std::max(0.0f, restitution));
		}

		float JoltPhysicsActor::GetFriction()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return 0.5f;
			return m_pWorld->GetBodyInterface().GetFriction(m_bodyId);
		}

		void JoltPhysicsActor::SetFriction(float friction)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->GetBodyInterface().SetFriction(m_bodyId, std::max(0.0f, friction));
		}

		void JoltPhysicsActor::SetCollisionFlags(int flags)
		{
			const int prevFlags = m_collisionFlags;
			m_collisionFlags = flags;
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->FlushPendingStaticBatch();

			// Handle kinematic bit changes (e.g. CBipedObject sets "{Mass=0,CollisionFlags=2,ActivationState=4}")
			const bool wasKin = (prevFlags & kCF_KINEMATIC_OBJECT) != 0;
			const bool nowKin = (flags & kCF_KINEMATIC_OBJECT) != 0;
			if (wasKin != nowKin)
				SetKinematic(nowKin);

			// Handle sensor (CF_NO_CONTACT_RESPONSE = 4)
			const bool nowSensor = (flags & kCF_NO_CONTACT_RESPONSE) != 0;
			if (m_isSensor != nowSensor)
			{
				m_isSensor = nowSensor;
				JPH::BodyLockWrite lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
				if (lock.Succeeded())
					lock.GetBody().SetIsSensor(nowSensor);
			}
		}

		void JoltPhysicsActor::SetCcdSweptSphereRadius(float radius)
		{
			m_ccdRadius = std::max(0.0f, radius);
		}

		void JoltPhysicsActor::SetCcdMotionThreshold(float threshold)
		{
			m_ccdThreshold = std::max(0.0f, threshold);
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid() || IsStaticObject())
				return;
			m_pWorld->FlushPendingStaticBatch();
			m_pWorld->GetBodyInterface().SetMotionQuality(m_bodyId,
				(m_ccdThreshold > 0.0f) ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete);
		}

		void JoltPhysicsActor::SetCollisionFilter(short group, short mask)
		{
			if (group < 0) group = 0;
			if (group > 15) group = 15;
			if (m_group == group && m_mask == mask)
				return;
			m_group = group;
			m_mask = mask;
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return;
			m_pWorld->FlushPendingStaticBatch();
			JPH::BodyInterface& bi = m_pWorld->GetBodyInterface();
			bi.SetObjectLayer(m_bodyId, PackObjectLayer(m_group, m_mask));
			if (!IsStaticObject())
				bi.ActivateBody(m_bodyId);
		}

		bool JoltPhysicsActor::GetAabb(PARAVECTOR3& vMin, PARAVECTOR3& vMax)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || m_bodyId.IsInvalid())
				return false;
			JPH::BodyLockRead lock(m_pWorld->GetPhysicsSystem()->GetBodyLockInterface(), m_bodyId);
			if (!lock.Succeeded())
				return false;
			const JPH::AABox& box = lock.GetBody().GetWorldSpaceBounds();
			vMin = PARAVECTOR3(box.mMin.GetX(), box.mMin.GetY(), box.mMin.GetZ());
			vMax = PARAVECTOR3(box.mMax.GetX(), box.mMax.GetY(), box.mMax.GetZ());
			return true;
		}

		//////////////////////////////////////////////////////////////////////////
		// JoltPhysicsConstraint
		//////////////////////////////////////////////////////////////////////////

		JoltPhysicsConstraint::JoltPhysicsConstraint(JPH::Ref<JPH::TwoBodyConstraint> constraint, CJoltPhysicsWorld* pWorld,
			ParaPhysicsConstraintType type, IParaPhysicsActor* pActorA, IParaPhysicsActor* pActorB)
			: m_constraint(std::move(constraint)), m_pWorld(pWorld), m_type(type), m_pActorA(pActorA), m_pActorB(pActorB)
		{
			if (type == ConstraintType_Generic6Dof)
			{
				// Match Bullet btGeneric6DofConstraint default: linear locked (0,0,0), angular free (lo > hi)
				m_angularLower = PARAVECTOR3(1.f, 1.f, 1.f);
				m_angularUpper = PARAVECTOR3(-1.f, -1.f, -1.f);
			}
		}

		JoltPhysicsConstraint::~JoltPhysicsConstraint() = default;

		bool JoltPhysicsConstraint::IsEnabled()
		{
			return m_enabled && m_constraint != nullptr;
		}

		void JoltPhysicsConstraint::SetEnabled(bool enabled)
		{
			m_enabled = enabled;
			if (m_constraint)
			{
				m_constraint->SetEnabled(enabled);
				if (enabled)
				{
					if (m_pActorA) m_pActorA->Activate();
					if (m_pActorB) m_pActorB->Activate();
				}
			}
		}

		void JoltPhysicsConstraint::CheckBreakage()
		{
			if (!m_enabled || !m_constraint || m_breakingThreshold <= 0.0f || m_breakingThreshold >= 1e30f)
				return;

			float totalImpulse = 0.0f;
			switch (m_type)
			{
			case ConstraintType_PointToPoint:
				totalImpulse = static_cast<JPH::PointConstraint*>(m_constraint.GetPtr())->GetTotalLambdaPosition().Length();
				break;
			case ConstraintType_Hinge:
			{
				auto* c = static_cast<JPH::HingeConstraint*>(m_constraint.GetPtr());
				totalImpulse = c->GetTotalLambdaPosition().Length() + std::fabs(c->GetTotalLambdaRotationLimits()) + std::fabs(c->GetTotalLambdaMotor());
				break;
			}
			case ConstraintType_Slider:
			{
				auto* c = static_cast<JPH::SliderConstraint*>(m_constraint.GetPtr());
				const auto lp = c->GetTotalLambdaPosition();
				totalImpulse = std::sqrt(lp[0] * lp[0] + lp[1] * lp[1]) + c->GetTotalLambdaRotation().Length() + std::fabs(c->GetTotalLambdaPositionLimits());
				break;
			}
			case ConstraintType_Fixed:
			{
				auto* c = static_cast<JPH::FixedConstraint*>(m_constraint.GetPtr());
				totalImpulse = c->GetTotalLambdaPosition().Length() + c->GetTotalLambdaRotation().Length();
				break;
			}
			case ConstraintType_ConeTwist:
			{
				auto* c = static_cast<JPH::SwingTwistConstraint*>(m_constraint.GetPtr());
				totalImpulse = c->GetTotalLambdaPosition().Length() + std::fabs(c->GetTotalLambdaTwist());
				break;
			}
			case ConstraintType_Generic6Dof:
			case ConstraintType_Spring:
			{
				auto* c = static_cast<JPH::SixDOFConstraint*>(m_constraint.GetPtr());
				totalImpulse = c->GetTotalLambdaPosition().Length() + c->GetTotalLambdaRotation().Length();
				break;
			}
			default:
				break;
			}

			if (totalImpulse > m_breakingThreshold)
			{
				SetEnabled(false);
			}
		}

		float JoltPhysicsConstraint::GetHingeAngle()
		{
			if (m_type == ConstraintType_Hinge && m_constraint)
				return static_cast<JPH::HingeConstraint*>(m_constraint.GetPtr())->GetCurrentAngle();
			return 0.0f;
		}

		void JoltPhysicsConstraint::SetHingeLimit(float low, float high, float /*softness*/, float /*biasFactor*/, float /*relaxationFactor*/)
		{
			if (m_type != ConstraintType_Hinge || !m_constraint)
				return;
			auto* hinge = static_cast<JPH::HingeConstraint*>(m_constraint.GetPtr());
			if (low > high)
			{
				hinge->SetLimits(-JPH::JPH_PI, JPH::JPH_PI);
			}
			else
			{
				const float clampedLo = JPH::Clamp(std::min(0.0f, low), -JPH::JPH_PI, 0.0f);
				const float clampedHi = JPH::Clamp(std::max(0.0f, high), 0.0f, JPH::JPH_PI);
				hinge->SetLimits(clampedLo, clampedHi);
			}
		}

		void JoltPhysicsConstraint::EnableHingeMotor(bool enable, float targetVelocity, float maxImpulse)
		{
			if (m_type != ConstraintType_Hinge || !m_constraint)
				return;
			auto* hinge = static_cast<JPH::HingeConstraint*>(m_constraint.GetPtr());
			if (enable)
			{
				// Bullet enableAngularMotor takes maxImpulse per substep (N*m*s); Jolt SetTorqueLimit takes torque (N*m = impulse * 60Hz)
				const float maxTorque = std::max(0.0f, maxImpulse) * 60.0f;
				hinge->GetMotorSettings().SetTorqueLimit(maxTorque);
				hinge->SetTargetAngularVelocity(targetVelocity);
				hinge->SetMotorState(JPH::EMotorState::Velocity);
				if (m_pActorA) m_pActorA->Activate();
				if (m_pActorB) m_pActorB->Activate();
			}
			else
			{
				hinge->SetMotorState(JPH::EMotorState::Off);
			}
		}

		float JoltPhysicsConstraint::GetSliderPosition()
		{
			if (m_type == ConstraintType_Slider && m_constraint)
				return static_cast<JPH::SliderConstraint*>(m_constraint.GetPtr())->GetCurrentPosition();
			return 0.0f;
		}

		void JoltPhysicsConstraint::SetSliderLimit(float lowerLimit, float upperLimit)
		{
			if (m_type != ConstraintType_Slider || !m_constraint)
				return;
			auto* slider = static_cast<JPH::SliderConstraint*>(m_constraint.GetPtr());
			if (lowerLimit > upperLimit)
				slider->SetLimits(-FLT_MAX, FLT_MAX);
			else
				slider->SetLimits(std::min(0.0f, lowerLimit), std::max(0.0f, upperLimit));
		}

		void JoltPhysicsConstraint::EnableSliderMotor(bool enable, float targetVelocity, float maxForce)
		{
			if (m_type != ConstraintType_Slider || !m_constraint)
				return;
			auto* slider = static_cast<JPH::SliderConstraint*>(m_constraint.GetPtr());
			if (enable)
			{
				// Bullet setMaxLinMotorForce is already Force in Newtons (divides by fps internally)
				slider->GetMotorSettings().SetForceLimit(std::max(0.0f, maxForce));
				slider->SetTargetVelocity(targetVelocity);
				slider->SetMotorState(JPH::EMotorState::Velocity);
				if (m_pActorA) m_pActorA->Activate();
				if (m_pActorB) m_pActorB->Activate();
			}
			else
			{
				slider->SetMotorState(JPH::EMotorState::Off);
			}
		}

		void JoltPhysicsConstraint::SetSpringParams(int axis, bool enable, float stiffness, float damping, float equilibriumPoint, bool useCurrentEquilibrium)
		{
			if (m_type != ConstraintType_Spring || !m_constraint || axis < 0 || axis >= 6)
				return;
			auto* dof = static_cast<JPH::SixDOFConstraint*>(m_constraint.GetPtr());
			const auto joltAxis = static_cast<JPH::SixDOFConstraint::EAxis>(axis);

			if (!enable || stiffness <= 0.0f)
			{
				dof->SetMotorState(joltAxis, JPH::EMotorState::Off);
				return;
			}

			// Compute physical critical-damping scaling so ParaEngine's [0..1] damping ratio behaves naturally
			float effMassOrInertia = 1.0f;
			if (m_pActorA)
			{
				if (axis < 3)
				{
					const float mA = m_pActorA->GetMass();
					const float mB = m_pActorB ? m_pActorB->GetMass() : 0.0f;
					if (mA > 0.f && mB > 0.f)
						effMassOrInertia = (mA * mB) / (mA + mB);
					else if (mA > 0.f)
						effMassOrInertia = mA;
					else if (mB > 0.f)
						effMassOrInertia = mB;
				}
				else
				{
					const PARAVECTOR3 inA = m_pActorA->GetLocalInertia();
					const float comp = (axis == 3) ? inA.x : ((axis == 4) ? inA.y : inA.z);
					if (comp > 1e-4f)
						effMassOrInertia = comp;
				}
			}

			const float dampRatio = JPH::Clamp(damping, 0.0f, 1.0f);
			const float cCoef = dampRatio * 2.0f * std::sqrt(stiffness * effMassOrInertia);

			JPH::MotorSettings& ms = dof->GetMotorSettings(joltAxis);
			ms.mSpringSettings.mMode = JPH::ESpringMode::StiffnessAndDamping;
			ms.mSpringSettings.mStiffness = stiffness;
			ms.mSpringSettings.mDamping = cCoef;
			ms.SetForceLimit(FLT_MAX);
			ms.SetTorqueLimit(FLT_MAX);
			dof->SetMotorState(joltAxis, JPH::EMotorState::Position);

			if (!useCurrentEquilibrium)
			{
				if (axis < 3)
				{
					float* eq[3] = { &m_springEquilibriumLin.x, &m_springEquilibriumLin.y, &m_springEquilibriumLin.z };
					*eq[axis] = equilibriumPoint;
					dof->SetTargetPositionCS(JPH::Vec3(m_springEquilibriumLin.x, m_springEquilibriumLin.y, m_springEquilibriumLin.z));
				}
				else
				{
					float* eq[3] = { &m_springEquilibriumAng.x, &m_springEquilibriumAng.y, &m_springEquilibriumAng.z };
					*eq[axis - 3] = equilibriumPoint;
					dof->SetTargetOrientationCS(JPH::Quat::sEulerAngles(JPH::Vec3(m_springEquilibriumAng.x, m_springEquilibriumAng.y, m_springEquilibriumAng.z)));
				}
			}
			if (m_pActorA) m_pActorA->Activate();
			if (m_pActorB) m_pActorB->Activate();
		}

		void JoltPhysicsConstraint::SetLinearLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper)
		{
			if ((m_type != ConstraintType_Generic6Dof && m_type != ConstraintType_Spring) || !m_constraint)
				return;
			m_linearLower = lower;
			m_linearUpper = upper;

			auto mapLin = [](float lo, float hi, float& outLo, float& outHi) {
				if (lo > hi) { outLo = -FLT_MAX; outHi = FLT_MAX; }         // Bullet: lo > hi => free
				else if (std::fabs(lo - hi) <= 1e-6f) { outLo = FLT_MAX; outHi = -FLT_MAX; } // locked at 0
				else { outLo = lo; outHi = hi; }
			};
			float lx0, lx1, ly0, ly1, lz0, lz1;
			mapLin(lower.x, upper.x, lx0, lx1);
			mapLin(lower.y, upper.y, ly0, ly1);
			mapLin(lower.z, upper.z, lz0, lz1);
			static_cast<JPH::SixDOFConstraint*>(m_constraint.GetPtr())->SetTranslationLimits(JPH::Vec3(lx0, ly0, lz0), JPH::Vec3(lx1, ly1, lz1));
		}

		void JoltPhysicsConstraint::SetAngularLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper)
		{
			if ((m_type != ConstraintType_Generic6Dof && m_type != ConstraintType_Spring) || !m_constraint)
				return;
			m_angularLower = lower;
			m_angularUpper = upper;

			auto mapAng = [](float lo, float hi, float& outLo, float& outHi) {
				if (lo > hi) { outLo = -JPH::JPH_PI; outHi = JPH::JPH_PI; } // Bullet: lo > hi => free
				else if (std::fabs(lo - hi) <= 1e-6f) { outLo = JPH::JPH_PI; outHi = -JPH::JPH_PI; } // locked at 0
				else { outLo = JPH::Clamp(lo, -JPH::JPH_PI, JPH::JPH_PI); outHi = JPH::Clamp(hi, -JPH::JPH_PI, JPH::JPH_PI); }
			};
			float ax0, ax1, ay0, ay1, az0, az1;
			mapAng(lower.x, upper.x, ax0, ax1);
			mapAng(lower.y, upper.y, ay0, ay1);
			mapAng(lower.z, upper.z, az0, az1);
			static_cast<JPH::SixDOFConstraint*>(m_constraint.GetPtr())->SetRotationLimits(JPH::Vec3(ax0, ay0, az0), JPH::Vec3(ax1, ay1, az1));
		}

		void JoltPhysicsConstraint::SetConeTwistLimit(float swingSpan1, float swingSpan2, float twistSpan, float /*softness*/, float /*biasFactor*/, float /*relaxationFactor*/)
		{
			if (m_type != ConstraintType_ConeTwist || !m_constraint)
				return;
			auto* cone = static_cast<JPH::SwingTwistConstraint*>(m_constraint.GetPtr());
			const float s1 = (swingSpan1 > JPH::JPH_PI) ? JPH::JPH_PI : std::max(0.0f, swingSpan1);
			const float s2 = (swingSpan2 > JPH::JPH_PI) ? JPH::JPH_PI : std::max(0.0f, swingSpan2);
			const float tw = (twistSpan > JPH::JPH_PI) ? JPH::JPH_PI : std::max(0.0f, twistSpan);
			cone->SetNormalHalfConeAngle(s1);
			cone->SetPlaneHalfConeAngle(s2);
			cone->SetTwistMinAngle(-tw);
			cone->SetTwistMaxAngle(tw);
		}

		bool JoltPhysicsConstraint::GetLinearLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper)
		{
			if (m_type != ConstraintType_Generic6Dof && m_type != ConstraintType_Spring)
				return false;
			lower = m_linearLower;
			upper = m_linearUpper;
			return true;
		}

		bool JoltPhysicsConstraint::GetAngularLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper)
		{
			if (m_type != ConstraintType_Generic6Dof && m_type != ConstraintType_Spring)
				return false;
			lower = m_angularLower;
			upper = m_angularUpper;
			return true;
		}

		//////////////////////////////////////////////////////////////////////////
		// JoltPhysicsVehicle (Direct Raycast Suspension & Tire Impulse Model)
		//////////////////////////////////////////////////////////////////////////

		JoltPhysicsVehicle::JoltPhysicsVehicle(CJoltPhysicsWorld* pWorld, JoltPhysicsActor* pChassisActor)
			: m_pWorld(pWorld), m_pChassisActor(pChassisActor)
		{
		}

		int JoltPhysicsVehicle::AddWheel(const ParaPhysicsWheelDesc& wheelDesc)
		{
			JoltWheelRuntime w;
			w.m_desc = wheelDesc;
			w.m_suspensionLength = wheelDesc.m_suspensionRestLength;
			m_wheels.push_back(w);
			UpdateWheelTransform((int)m_wheels.size() - 1, true);
			return (int)m_wheels.size() - 1;
		}

		void JoltPhysicsVehicle::SetSteeringValue(float steering, int wheelIndex)
		{
			if (wheelIndex >= 0 && wheelIndex < (int)m_wheels.size())
				m_wheels[wheelIndex].m_steering = steering;
		}

		float JoltPhysicsVehicle::GetSteeringValue(int wheelIndex)
		{
			return (wheelIndex >= 0 && wheelIndex < (int)m_wheels.size()) ? m_wheels[wheelIndex].m_steering : 0.0f;
		}

		void JoltPhysicsVehicle::ApplyEngineForce(float force, int wheelIndex)
		{
			if (wheelIndex >= 0 && wheelIndex < (int)m_wheels.size())
				m_wheels[wheelIndex].m_engineForce = force;
		}

		void JoltPhysicsVehicle::SetBrake(float brake, int wheelIndex)
		{
			if (wheelIndex >= 0 && wheelIndex < (int)m_wheels.size())
				m_wheels[wheelIndex].m_brake = brake;
		}

		void JoltPhysicsVehicle::SetCoordinateSystem(int rightIndex, int upIndex, int forwardIndex)
		{
			m_indexRightAxis = JPH::Clamp(rightIndex, 0, 2);
			m_indexUpAxis = JPH::Clamp(upIndex, 0, 2);
			m_indexForwardAxis = JPH::Clamp(forwardIndex, 0, 2);
		}

		PARAVECTOR3 JoltPhysicsVehicle::GetForwardVector()
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || !m_pChassisActor || m_pChassisActor->m_bodyId.IsInvalid())
				return PARAVECTOR3(0.f, 0.f, 1.f);
			//Note: StepVehicle runs inside OnStep (bodies locked), whereas GetForwardVector is called from main thread outside Update
			const JPH::RMat44 trans = m_pWorld->GetBodyInterface().GetWorldTransform(m_pChassisActor->m_bodyId);
			const JPH::Vec3 col = trans.GetColumn3(m_indexForwardAxis);
			return PARAVECTOR3(col.GetX(), col.GetY(), col.GetZ());
		}

		void JoltPhysicsVehicle::ResetSuspension()
		{
			for (auto& w : m_wheels)
			{
				w.m_suspensionLength = w.m_desc.m_suspensionRestLength;
				w.m_suspensionRelativeVelocity = 0.0f;
				w.m_wheelsSuspensionForce = 0.0f;
				w.m_clippedInvContactDotSuspension = 1.0f;
				w.m_isInContact = false;
			}
		}

		void JoltPhysicsVehicle::UpdateWheelTransform(int wheelIndex, bool /*interpolatedTransform*/)
		{
			if (wheelIndex < 0 || wheelIndex >= (int)m_wheels.size() || !m_pWorld || !m_pWorld->GetPhysicsSystem() || !m_pChassisActor)
				return;

			JoltWheelRuntime& w = m_wheels[wheelIndex];
			const JPH::RMat44 chassisTrans = m_pWorld->GetBodyInterface().GetWorldTransform(m_pChassisActor->m_bodyId);
			const JPH::Vec3 connCS(w.m_desc.m_connectionPoint.x, w.m_desc.m_connectionPoint.y, w.m_desc.m_connectionPoint.z);
			const JPH::Vec3 dirCS(w.m_desc.m_wheelDirection.x, w.m_desc.m_wheelDirection.y, w.m_desc.m_wheelDirection.z);
			const JPH::Vec3 axleCS(w.m_desc.m_wheelAxle.x, w.m_desc.m_wheelAxle.y, w.m_desc.m_wheelAxle.z);

			w.m_hardPointWS = JPH::Vec3(chassisTrans * connCS);
			w.m_wheelDirectionWS = chassisTrans.Multiply3x3(dirCS).NormalizedOr(-JPH::Vec3::sAxisY());
			const JPH::Vec3 right = chassisTrans.Multiply3x3(axleCS).NormalizedOr(JPH::Vec3::sAxisX());

			const JPH::Vec3 up = -w.m_wheelDirectionWS;
			const JPH::Quat steeringOrn = JPH::Quat::sRotation(up, w.m_steering);
			const JPH::Vec3 steeredRight = steeringOrn * right;
			const JPH::Quat rotatingOrn = JPH::Quat::sRotation(steeredRight, -w.m_rotation);

			const JPH::Vec3 fwd = up.Cross(right).NormalizedOr(JPH::Vec3::sAxisZ());
			const JPH::Mat44 basis0(JPH::Vec4(right, 0.f), JPH::Vec4(up, 0.f), JPH::Vec4(fwd, 0.f), JPH::Vec4(0.f, 0.f, 0.f, 1.f));
			const JPH::Mat44 rotMat = JPH::Mat44::sRotation(steeringOrn * rotatingOrn) * basis0;
			const JPH::Vec3 wheelOrigin = w.m_hardPointWS + w.m_wheelDirectionWS * w.m_suspensionLength;

			w.m_worldTransform = JPH::Mat44(rotMat.GetColumn4(0), rotMat.GetColumn4(1), rotMat.GetColumn4(2), JPH::Vec4(wheelOrigin, 1.0f));
			w.m_wheelAxleWS = steeredRight;
		}

		PARAMATRIX* JoltPhysicsVehicle::GetWheelTransform(int wheelIndex, PARAMATRIX* pOut)
		{
			static PARAMATRIX s_OutputMatrix;
			if (!pOut)
				pOut = &s_OutputMatrix;
			if (wheelIndex >= 0 && wheelIndex < (int)m_wheels.size())
			{
				UpdateWheelTransform(wheelIndex, true);
				JoltMat44ToParaMatrix(m_wheels[wheelIndex].m_worldTransform, pOut);
			}
			return pOut;
		}

		bool JoltPhysicsVehicle::GetWheelState(int wheelIndex, ParaPhysicsWheelState& outState)
		{
			if (wheelIndex < 0 || wheelIndex >= (int)m_wheels.size())
				return false;
			const JoltWheelRuntime& w = m_wheels[wheelIndex];
			outState.m_isInContact = w.m_isInContact;
			outState.m_suspensionLength = w.m_suspensionLength;
			outState.m_rotation = w.m_rotation;
			outState.m_deltaRotation = w.m_deltaRotation;
			outState.m_inertia = w.m_inertia;
			outState.m_angularVelocity = w.m_angularVelocity;
			outState.m_driveTorque = w.m_driveTorque;
			outState.m_slipRatio = w.m_slipRatio;
			outState.m_steering = w.m_steering;
			const JPH::Vec3 center = w.m_hardPointWS + w.m_wheelDirectionWS * w.m_suspensionLength;
			outState.m_centerWorld = PARAVECTOR3(center.GetX(), center.GetY(), center.GetZ());
			outState.m_hitPointWorld = PARAVECTOR3(w.m_contactPointWS.GetX(), w.m_contactPointWS.GetY(), w.m_contactPointWS.GetZ());
			outState.m_hitNormalWorld = PARAVECTOR3(w.m_contactNormalWS.GetX(), w.m_contactNormalWS.GetY(), w.m_contactNormalWS.GetZ());
			return true;
		}

		void JoltPhysicsVehicle::StepVehicle(float dt)
		{
			if (!m_pWorld || !m_pWorld->GetPhysicsSystem() || !m_pChassisActor || m_wheels.empty() || dt <= 0.0f)
				return;

			JPH::PhysicsSystem* sys = m_pWorld->GetPhysicsSystem();
			// Inside OnStep(), all bodies are already locked by PhysicsSystem::Update, so use NoLock interfaces!
			const JPH::BodyLockInterfaceNoLock& lockIface = sys->GetBodyLockInterfaceNoLock();
			JPH::Body* chassis = lockIface.TryGetBody(m_pChassisActor->m_bodyId);
			if (!chassis || !chassis->IsDynamic())
				return;

			const JPH::RMat44 chassisWorld = chassis->GetWorldTransform();
			const JPH::RVec3 chassisCOM = chassis->GetCenterOfMassPosition();
			const float chassisInvMass = chassis->GetMotionPropertiesUnchecked()->GetInverseMass();
			if (chassisInvMass <= 0.0f)
				return;
			const float chassisMass = 1.0f / chassisInvMass;

			const JPH::Vec3 fwdW = chassisWorld.GetColumn3(m_indexForwardAxis).NormalizedOr(JPH::Vec3::sAxisX());
			m_currentVehicleSpeedKmHour = 3.6f * chassis->GetLinearVelocity().Dot(fwdW);

			// Custom body filter skipping chassis itself and any sensor trigger volumes
			class VehicleRayBodyFilter final : public JPH::BodyFilter
			{
			public:
				VehicleRayBodyFilter(JPH::BodyID ignoreId, const JPH::BodyLockInterfaceNoLock& li)
					: m_ignoreId(ignoreId), m_li(li) {}

				bool ShouldCollide(const JPH::BodyID& inBodyID) const override
				{
					return inBodyID != m_ignoreId;
				}
				bool ShouldCollideLocked(const JPH::Body& inBody) const override
				{
					return inBody.GetID() != m_ignoreId && !inBody.IsSensor();
				}
			private:
				JPH::BodyID m_ignoreId;
				const JPH::BodyLockInterfaceNoLock& m_li;
			};

			VehicleRayBodyFilter bodyFilter(m_pChassisActor->m_bodyId, lockIface);
			const JPH::NarrowPhaseQuery& npq = sys->GetNarrowPhaseQueryNoLock();

			// 1. Update wheel raycasts & suspension forces (matching btRaycastVehicle equations)
			for (size_t i = 0; i < m_wheels.size(); ++i)
			{
				JoltWheelRuntime& w = m_wheels[i];
				const JPH::Vec3 connCS(w.m_desc.m_connectionPoint.x, w.m_desc.m_connectionPoint.y, w.m_desc.m_connectionPoint.z);
				const JPH::Vec3 dirCS(w.m_desc.m_wheelDirection.x, w.m_desc.m_wheelDirection.y, w.m_desc.m_wheelDirection.z);
				const JPH::Vec3 axleCS(w.m_desc.m_wheelAxle.x, w.m_desc.m_wheelAxle.y, w.m_desc.m_wheelAxle.z);

				w.m_hardPointWS = JPH::Vec3(chassisWorld * connCS);
				w.m_wheelDirectionWS = chassisWorld.Multiply3x3(dirCS).NormalizedOr(-JPH::Vec3::sAxisY());
				const JPH::Vec3 right = chassisWorld.Multiply3x3(axleCS).NormalizedOr(JPH::Vec3::sAxisZ());
				const JPH::Vec3 up = -w.m_wheelDirectionWS;
				w.m_wheelAxleWS = (JPH::Quat::sRotation(up, w.m_steering) * right).Normalized();

				const float maxTravel = w.m_desc.m_maxSuspensionTravelCm * 0.01f;
				const float minSuspLen = std::max(0.0f, w.m_desc.m_suspensionRestLength - maxTravel);
				const float maxSuspLen = w.m_desc.m_suspensionRestLength + maxTravel;
				const float rayLen = w.m_desc.m_suspensionRestLength + w.m_desc.m_wheelRadius;

				JPH::RRayCast ray(JPH::RVec3(w.m_hardPointWS), w.m_wheelDirectionWS * rayLen);
				JPH::RayCastSettings raySettings;
				raySettings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
				JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
				npq.CastRay(ray, raySettings, collector, JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter(), bodyFilter);

				if (collector.HadHit())
				{
					const JPH::RayCastResult& hit = collector.mHit;
					const JPH::Body* hitBody = lockIface.TryGetBody(hit.mBodyID);
					if (hitBody && !hitBody->IsSensor())
					{
						w.m_isInContact = true;
						w.m_groundBodyId = hit.mBodyID;
						const JPH::RVec3 hitPtR = ray.GetPointOnRay(hit.mFraction);
						w.m_contactPointWS = JPH::Vec3(hitPtR);
						w.m_contactNormalWS = hitBody->GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, hitPtR).NormalizedOr(JPH::Vec3::sAxisY());

						const float hitDist = hit.mFraction * rayLen;
						w.m_suspensionLength = JPH::Clamp(hitDist - w.m_desc.m_wheelRadius, minSuspLen, maxSuspLen);

						const float denom = w.m_contactNormalWS.Dot(w.m_wheelDirectionWS);
						JPH::Vec3 chassisVelAtContact = chassis->GetPointVelocity(hitPtR);
						JPH::Vec3 groundVelAtContact = hitBody->IsStatic() ? JPH::Vec3::sZero() : hitBody->GetPointVelocity(hitPtR);
						const float projVel = w.m_contactNormalWS.Dot(chassisVelAtContact - groundVelAtContact);

						if (denom >= -0.1f)
						{
							w.m_suspensionRelativeVelocity = 0.0f;
							w.m_clippedInvContactDotSuspension = 10.0f;
						}
						else
						{
							const float inv = -1.0f / denom;
							w.m_suspensionRelativeVelocity = projVel * inv;
							w.m_clippedInvContactDotSuspension = std::min(inv, 10.0f);
						}

						// Spring + asymmetric compression/relaxation damper
						float force = w.m_desc.m_suspensionStiffness * (w.m_desc.m_suspensionRestLength - w.m_suspensionLength) * w.m_clippedInvContactDotSuspension;
						const float damp = (w.m_suspensionRelativeVelocity < 0.0f) ? w.m_desc.m_wheelsDampingCompression : w.m_desc.m_wheelsDampingRelaxation;
						force -= damp * w.m_suspensionRelativeVelocity;
						force *= chassisMass;
						w.m_wheelsSuspensionForce = JPH::Clamp(force, 0.0f, w.m_desc.m_maxSuspensionForce);
					}
					else
					{
						w.m_isInContact = false;
						w.m_wheelsSuspensionForce = 0.0f;
						w.m_suspensionLength = w.m_desc.m_suspensionRestLength;
					}
				}
				else
				{
					w.m_isInContact = false;
					w.m_wheelsSuspensionForce = 0.0f;
					w.m_suspensionLength = w.m_desc.m_suspensionRestLength;
					w.m_clippedInvContactDotSuspension = 1.0f;
					w.m_suspensionRelativeVelocity = 0.0f;
				}
			}

			// 2. Apply normal suspension impulses symmetrically (summed force & torque) so left/right order never biases roll
			{
				JPH::Vec3 totalSuspImpulse = JPH::Vec3::sZero();
				JPH::Vec3 totalSuspAngImpulse = JPH::Vec3::sZero();
				for (const auto& w : m_wheels)
				{
					if (!w.m_isInContact || w.m_wheelsSuspensionForce <= 0.0f)
						continue;
					const float suspImpulse = std::min(w.m_wheelsSuspensionForce * dt, chassisMass * 20.0f);
					const JPH::Vec3 imp = w.m_contactNormalWS * suspImpulse;
					totalSuspImpulse += imp;
					totalSuspAngImpulse += JPH::Vec3(JPH::RVec3(w.m_contactPointWS) - chassisCOM).Cross(imp);
				}
				if (!totalSuspImpulse.IsNearZero())
					chassis->AddImpulse(totalSuspImpulse);
				if (!totalSuspAngImpulse.IsNearZero())
					chassis->AddAngularImpulse(totalSuspAngImpulse);
			}

			// 3. Each wheel carries angular momentum, even with no ground contact.
			// Solve all contacts against the same chassis state for left/right symmetry.
			JPH::Vec3 totalTireImpulse = JPH::Vec3::sZero();
			JPH::Vec3 totalTireAngImpulse = JPH::Vec3::sZero();
			const float wheelCount = static_cast<float>(m_wheels.size());
			// Estimate 12% of vehicle mass in wheels, between a disk and a thin hoop.
			const float effectiveRimMass = 0.7f * 0.12f * chassisMass / wheelCount;

			for (auto& w : m_wheels)
			{
				const float radius = std::max(w.m_desc.m_wheelRadius, 1.e-4f);
				w.m_inertia = w.m_desc.m_wheelInertia > 0.f ? w.m_desc.m_wheelInertia : effectiveRimMass * radius * radius;
				const float invI = 1.f / w.m_inertia;
				// The API supplies equivalent drive force (N) and a brake impulse
				// limit (N s at 60 Hz). Convert both to axle torque before stepping.
				// The input is force at the road speed. Beyond that speed the
				// motor supplies constant power to limit unloaded wheelspin.
				const float rimSpeed = w.m_angularVelocity * radius;
				const float baseSpeed = std::max(8.f, std::fabs(m_currentVehicleSpeedKmHour) / 3.6f);
				w.m_driveTorque = w.m_engineForce * radius * (baseSpeed / std::max(baseSpeed, std::fabs(rimSpeed)));
				float momentum = w.m_inertia * w.m_angularVelocity + w.m_driveTorque * dt;
				const float brakeLimit = std::max(0.f, w.m_brake) * 60.f * radius * dt;
				w.m_slipRatio = 0.f;
				if (w.m_isInContact)
				{
					// Project axle onto contact plane and compute forward = surfNormal x axle (matching btRaycastVehicle::updateFriction:
					// Up(0,1,0) x Right(0,0,1) = +X(1,0,0) in Paracraft's +X-forward vehicle convention!)
					JPH::Vec3 axleProj = w.m_wheelAxleWS - w.m_contactNormalWS * w.m_wheelAxleWS.Dot(w.m_contactNormalWS);
					if (axleProj.LengthSq() > 1e-8f)
						axleProj = axleProj.Normalized();
					else
						axleProj = w.m_wheelAxleWS;

					JPH::Vec3 fwd = w.m_contactNormalWS.Cross(axleProj);
					if (fwd.LengthSq() > 1e-8f)
						fwd = fwd.Normalized();
					else
						fwd = fwdW;

					JPH::Body* groundBody = lockIface.TryGetBody(w.m_groundBodyId);
					const JPH::RVec3 contactR(w.m_contactPointWS);
					const JPH::Vec3 relVel = chassis->GetPointVelocity(contactR) -
						((groundBody && !groundBody->IsStatic()) ? groundBody->GetPointVelocity(contactR) : JPH::Vec3::sZero());

					const float vFwd = relVel.Dot(fwd);
					const float vLat = relVel.Dot(axleProj);
					// Signed slip at the start of the contact solve. Regularize near rest.
					const float reference = std::max(1.f, std::fabs(vFwd));
					w.m_slipRatio = (rimSpeed - vFwd) / std::max(reference, std::fabs(rimSpeed));

					const JPH::Vec3 r = JPH::Vec3(contactR - chassisCOM);
					auto inverseMassAtContact = [&](const JPH::Vec3& axis) {
						const JPH::Vec3 arm = r.Cross(axis);
						return chassisInvMass + arm.Dot(chassis->GetMotionPropertiesUnchecked()
							->MultiplyWorldSpaceInverseInertiaByVector(chassis->GetRotation(), arm));
					};

					// Legacy FrictionSlip is a grip tuning value (often 4-5, default
					// 1000). Saturate high values while preserving a frictionless tire.
					const float grip = std::max(0.f, w.m_desc.m_frictionSlip);
					const float mu = grip / (1.f + 0.5f * grip);
					const float maxImpulse = mu * w.m_wheelsSuspensionForce * dt;
					float fwdImpulse = 0.f;
					float sideImpulse = 0.f;
					if (maxImpulse > 0.f)
					{
						// Implicit linear slip law up to the friction circle. Solve for
						// the impulse J with both chassis response and -J*r/I wheel
						// feedback included. This avoids explicit tire spring substeps.
						const float compliance = reference / (10.f * maxImpulse);
						const float response = inverseMassAtContact(fwd) + (wheelCount - 1.f) * chassisInvMass + compliance;
						const float lockedImpulse = -vFwd / response;
						const float brake = JPH::Clamp(momentum - radius * lockedImpulse, -brakeLimit, brakeLimit);
						fwdImpulse = ((momentum - brake) * invI * radius - vFwd) / (response + radius * radius * invI);
						sideImpulse = -vLat / (2.f * inverseMassAtContact(axleProj) + compliance);

						// Acceleration, braking and cornering share the same grip budget,
						// including straight-line wheelspin and full brake lock.
						const float combinedSq = fwdImpulse * fwdImpulse + sideImpulse * sideImpulse;
						if (combinedSq > maxImpulse * maxImpulse)
						{
							const float scale = maxImpulse / std::sqrt(combinedSq);
							fwdImpulse *= scale;
							sideImpulse *= scale;
						}
						momentum -= radius * fwdImpulse;
					}

					// Roll influence: shift lateral force application point toward chassis CoM to prevent arcade rollover
					JPH::Vec3 relPos = JPH::Vec3(contactR - chassisCOM);
					const JPH::Vec3 chassisUp = chassisWorld.GetColumn3(m_indexUpAxis).NormalizedOr(JPH::Vec3::sAxisY());
					const JPH::Vec3 latRelPos = relPos - chassisUp * (chassisUp.Dot(relPos) * (1.0f - w.m_desc.m_rollInfluence));

					if (std::fabs(fwdImpulse) > 1e-6f)
					{
						const JPH::Vec3 fImp = fwd * fwdImpulse;
						totalTireImpulse += fImp;
						totalTireAngImpulse += JPH::Vec3(contactR - chassisCOM).Cross(fImp);
					}
					if (std::fabs(sideImpulse) > 1e-6f)
					{
						const JPH::Vec3 sImp = axleProj * sideImpulse;
						totalTireImpulse += sImp;
						totalTireAngImpulse += latRelPos.Cross(sImp);
					}
				}

				// Static brakes absorb only the remaining momentum, never reverse it.
				momentum -= JPH::Clamp(momentum, -brakeLimit, brakeLimit);
				w.m_angularVelocity = momentum * invI;
				w.m_deltaRotation = w.m_angularVelocity * dt;
				w.m_rotation += w.m_deltaRotation;
			}

			if (!totalTireImpulse.IsNearZero())
				chassis->AddImpulse(totalTireImpulse);
			if (!totalTireAngImpulse.IsNearZero())
				chassis->AddAngularImpulse(totalTireAngImpulse);
		}

		//////////////////////////////////////////////////////////////////////////
		// CJoltPhysicsWorld
		//////////////////////////////////////////////////////////////////////////

		CJoltPhysicsWorld::CJoltPhysicsWorld()
			: m_contactListener(this)
		{
		}

		CJoltPhysicsWorld::~CJoltPhysicsWorld()
		{
			ExitPhysics();
		}

		void CJoltPhysicsWorld::Release()
		{
			delete this;
		}

		bool CJoltPhysicsWorld::InitPhysics()
		{
			if (m_physicsSystem)
				return true;

			AcquireJoltGlobalRuntime();

			// 16 MB preallocated scratch arena for lock-free broadphase/solver jobs
			m_tempAllocator = new JPH::TempAllocatorImpl(16 * 1024 * 1024);

#ifdef EMSCRIPTEN_SINGLE_THREAD
			m_jobSystem = new JPH::JobSystemSingleThreaded(JPH::cMaxPhysicsJobs);
#else
			const unsigned int hwThreads = std::thread::hardware_concurrency();
			const unsigned int numWorkerThreads = (hwThreads > 2) ? std::min(4u, hwThreads - 1u) : 1u;
			m_jobSystem = new JPH::JobSystemThreadPool(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, (int)numWorkerThreads);
#endif

			const JPH::uint kMaxBodies = 65536;
			const JPH::uint kNumBodyMutexes = 0; // auto
			const JPH::uint kMaxBodyPairs = 65536;
			const JPH::uint kMaxContactConstraints = 16384;

			m_physicsSystem = new JPH::PhysicsSystem();
			m_physicsSystem->Init(kMaxBodies, kNumBodyMutexes, kMaxBodyPairs, kMaxContactConstraints,
				m_broadPhaseLayerInterface, m_objectVsBroadPhaseFilter, m_objectLayerPairFilter);

			// Match Bullet's (0, -10, 0) world gravity so Paracraft jump arcs, buoyancy, and vehicles match 1:1
			m_physicsSystem->SetGravity(JPH::Vec3(0.0f, -10.0f, 0.0f));
			m_physicsSystem->SetContactListener(&m_contactListener);
			m_physicsSystem->AddStepListener(this);

			m_fAccumulator = 0.0f;
			m_batchDepth = 0;
			m_pendingStaticAddBatch.clear();
			m_exit = false;
			return true;
		}

		void CJoltPhysicsWorld::SetSubstepCallback(ParaPhysicsSubstepCallback pCallback, void* pUserData)
		{
			m_pSubstepCallback = pCallback;
			m_pSubstepUserData = pUserData;
		}

		void CJoltPhysicsWorld::BeginBatchActors()
		{
			++m_batchDepth;
		}

		void CJoltPhysicsWorld::EndBatchActors()
		{
			if (m_batchDepth > 0 && --m_batchDepth == 0)
			{
				FlushPendingStaticBatch();
			}
		}

		void CJoltPhysicsWorld::FlushPendingStaticBatch()
		{
			if (m_pendingStaticAddBatch.empty() || !m_physicsSystem)
				return;

			JPH::BodyInterface& bi = m_physicsSystem->GetBodyInterface();
			const int count = (int)m_pendingStaticAddBatch.size();
			if (count == 1)
			{
				bi.AddBody(m_pendingStaticAddBatch[0], JPH::EActivation::DontActivate);
			}
			else
			{
				JPH::BodyInterface::AddState state = bi.AddBodiesPrepare(m_pendingStaticAddBatch.data(), count);
				bi.AddBodiesFinalize(m_pendingStaticAddBatch.data(), count, state, JPH::EActivation::DontActivate);
			}
			m_pendingStaticAddBatch.clear();
		}

		void CJoltPhysicsWorld::OnStep(const JPH::PhysicsStepListenerContext& inContext)
		{
			for (IParaPhysicsVehicle* v : m_vehicles)
			{
				if (v)
					static_cast<JoltPhysicsVehicle*>(v)->StepVehicle(inContext.mDeltaTime);
			}
		}

		bool CJoltPhysicsWorld::StepSimulation(float fDeltaTime)
		{
			if (!m_physicsSystem)
				return false;

			FlushPendingStaticBatch();

			const int maxSubSteps = 8;
			const float fixedTimeStep = 1.0f / 60.0f;
			m_fAccumulator += fDeltaTime;

			int numSubSteps = 0;
			if (m_fAccumulator >= fixedTimeStep)
			{
				numSubSteps = (int)(m_fAccumulator / fixedTimeStep);
				m_fAccumulator -= (float)numSubSteps * fixedTimeStep;
			}
			const float remainder = m_fAccumulator;
			const int clampedSteps = (numSubSteps > maxSubSteps) ? maxSubSteps : numSubSteps;

			if (clampedSteps > 0)
			{
				m_contactListener.ClearContacts();
			}

			for (int idx = 0; idx < clampedSteps; ++idx)
			{
				if (m_pSubstepCallback)
				{
					float offset = -(remainder + (float)(clampedSteps - 1 - idx) * fixedTimeStep);
					if (offset > 0.0f)
						offset = 0.0f;
					m_pSubstepCallback(m_pSubstepUserData, fixedTimeStep, offset, idx, clampedSteps);
					FlushPendingStaticBatch();
				}

				for (JoltPhysicsActor* ca : m_customStepActors)
				{
					ca->ApplyCustomSubstepEffects(fixedTimeStep);
				}

				if (idx < clampedSteps - 1)
					m_contactListener.ClearContacts();

				m_physicsSystem->Update(fixedTimeStep, 1, m_tempAllocator, m_jobSystem);

				// Keep kinematic bodies anchored at their explicit SetWorldTransform pose (so stationary conveyor belts
				// with non-zero surface velocity never drift, and substep controllers match Bullet's pose semantics)
				if (!m_kinematicActors.empty())
				{
					JPH::BodyInterface& bi = m_physicsSystem->GetBodyInterface();
					for (JoltPhysicsActor* ka : m_kinematicActors)
					{
						if (ka && !ka->m_bodyId.IsInvalid() && ka->IsKinematicObject())
						{
							bi.SetPositionAndRotationWhenChanged(ka->m_bodyId, ka->m_kinematicPinnedPos, ka->m_kinematicPinnedRot, JPH::EActivation::DontActivate);
						}
					}
				}

				// Evaluate breakable constraints after solver step
				for (IParaPhysicsConstraint* c : m_constraints)
				{
					if (c)
						static_cast<JoltPhysicsConstraint*>(c)->CheckBreakage();
				}
			}

			// Refresh wheel world transforms for main-thread queries
			for (IParaPhysicsVehicle* v : m_vehicles)
			{
				if (v)
				{
					auto* jv = static_cast<JoltPhysicsVehicle*>(v);
					for (int w = 0; w < jv->GetNumWheels(); ++w)
						jv->UpdateWheelTransform(w, true);
				}
			}

			return true;
		}

		bool CJoltPhysicsWorld::ExitPhysics()
		{
			m_exit = true;
			if (!m_physicsSystem)
				return true;

			m_pendingStaticAddBatch.clear();
			m_batchDepth = 0;

			while (!m_vehicles.empty())
				ReleaseVehicle(*m_vehicles.begin());

			while (!m_constraints.empty())
				ReleaseConstraint(*m_constraints.begin());

			while (!m_actors.empty())
				ReleaseActor(*m_actors.begin());

			m_customStepActors.clear();
			m_kinematicActors.clear();

			for (IParaPhysicsShape* shape : m_collisionShapes)
			{
				if (shape)
					shape->Release();
			}
			m_collisionShapes.clear();
			m_contactListener.ClearContacts();
			m_contactListener.ClearDisabledBodyPairs();
			m_contactListener.ClearTerrainBlockCells();

			m_physicsSystem->RemoveStepListener(this);
			delete m_physicsSystem;
			m_physicsSystem = nullptr;

			delete m_jobSystem;
			m_jobSystem = nullptr;

			delete m_tempAllocator;
			m_tempAllocator = nullptr;

			ReleaseJoltGlobalRuntime();
			return true;
		}

		IParaPhysicsShape* CJoltPhysicsWorld::CreateSimpleShape(const ParaPhysicsSimpleShapeDesc& shapeDesc)
		{
			JPH::RefConst<JPH::Shape> joltShape = MakePrimitiveShape(
				shapeDesc.m_shape, shapeDesc.m_halfWidth, shapeDesc.m_halfHeight, shapeDesc.m_halfLength);
			if (!joltShape)
				return nullptr;

			auto* pShape = new JoltPhysicsShape();
			pShape->m_shape = std::move(joltShape);
			m_collisionShapes.insert(pShape);
			return pShape;
		}

		IParaPhysicsShape* CJoltPhysicsWorld::CreateCompoundShape(const ParaPhysicsCompoundChildDesc* children, int childCount)
		{
			if (!children || childCount <= 0)
				return nullptr;

			JPH::StaticCompoundShapeSettings compoundSettings;
			for (int i = 0; i < childCount; ++i)
			{
				const ParaPhysicsCompoundChildDesc& desc = children[i];
				const std::string kind = (desc.m_shape == "sphere" || desc.m_shape == "cylinder" || desc.m_shape == "capsule")
					? desc.m_shape : std::string("box");
				JPH::RefConst<JPH::Shape> child = MakePrimitiveShape(kind, desc.m_halfExtents.x, desc.m_halfExtents.y, desc.m_halfExtents.z);
				if (!child)
					continue;
				const JPH::Vec3 pos(desc.m_localOrigin.x, desc.m_localOrigin.y, desc.m_localOrigin.z);
				const JPH::Quat rot = ParaMatrix3x3ToJoltQuat(desc.m_localRotation);
				compoundSettings.AddShape(pos, rot, child);
			}

			if (compoundSettings.mSubShapes.empty())
				return nullptr;

			if (compoundSettings.mSubShapes.size() == 1)
			{
				const auto& s = compoundSettings.mSubShapes[0];
				auto* pShape = new JoltPhysicsShape();
				if (s.mPosition.IsNearZero() && s.mRotation.IsClose(JPH::Quat::sIdentity()))
					pShape->m_shape = s.mShapePtr;
				else
					pShape->m_shape = new JPH::RotatedTranslatedShape(s.mPosition, s.mRotation, s.mShapePtr);
				m_collisionShapes.insert(pShape);
				return pShape;
			}

			auto res = compoundSettings.Create();
			if (res.HasError())
				return nullptr;

			auto* pShape = new JoltPhysicsShape();
			pShape->m_shape = res.Get();
			m_collisionShapes.insert(pShape);
			return pShape;
		}

		IParaPhysicsShape* CJoltPhysicsWorld::CreateConvexHullShape(const PARAVECTOR3* points, int numPoints, const PARAVECTOR3& scale)
		{
			if (!points || numPoints <= 0)
				return nullptr;

			JPH::Array<JPH::Vec3> joltPts;
			const int step = (numPoints > 256) ? (numPoints / 256) : 1;
			joltPts.reserve((size_t)(numPoints / step + 1));
			for (int i = 0; i < numPoints; i += step)
			{
				joltPts.push_back(JPH::Vec3(points[i].x * scale.x, points[i].y * scale.y, points[i].z * scale.z));
			}

			JPH::ConvexHullShapeSettings hullSettings(joltPts, 0.02f);
			auto res = hullSettings.Create();
			if (res.HasError())
				return nullptr;

			auto* pShape = new JoltPhysicsShape();
			pShape->m_shape = res.Get();
			m_collisionShapes.insert(pShape);
			return pShape;
		}

		IParaPhysicsShape* CJoltPhysicsWorld::CreateTriangleMeshShape(const ParaPhysicsTriangleMeshDesc& meshDesc)
		{
			if (!meshDesc.m_points || !meshDesc.m_triangles || meshDesc.m_numVertices == 0 || meshDesc.m_numTriangles == 0)
				return nullptr;

			JPH::VertexList vertices;
			vertices.resize(meshDesc.m_numVertices);
			const auto* rawVerts = static_cast<const uint8_t*>(meshDesc.m_points);
			const size_t stride = (meshDesc.m_pointStrideBytes > 0) ? meshDesc.m_pointStrideBytes : sizeof(float) * 3;
			for (DWORD i = 0; i < meshDesc.m_numVertices; ++i)
			{
				const auto* vf = reinterpret_cast<const float*>(rawVerts + i * stride);
				vertices[i] = JPH::Float3(vf[0], vf[1], vf[2]);
			}

			JPH::IndexedTriangleList triangles;
			triangles.reserve(meshDesc.m_numTriangles);
			if (meshDesc.m_triangleStrideBytes == 12)
			{
				const auto* idx = static_cast<const uint32_t*>(meshDesc.m_triangles);
				for (DWORD i = 0; i < meshDesc.m_numTriangles; ++i)
				{
					const uint32_t i0 = idx[i * 3 + 0];
					const uint32_t i1 = m_bInvertFaceWinding ? idx[i * 3 + 2] : idx[i * 3 + 1];
					const uint32_t i2 = m_bInvertFaceWinding ? idx[i * 3 + 1] : idx[i * 3 + 2];
					if (i0 != i1 && i0 != i2 && i1 != i2)
						triangles.emplace_back(i0, i1, i2);
				}
			}
			else
			{
				const auto* idx = static_cast<const uint16_t*>(meshDesc.m_triangles);
				for (DWORD i = 0; i < meshDesc.m_numTriangles; ++i)
				{
					const uint32_t i0 = idx[i * 3 + 0];
					const uint32_t i1 = m_bInvertFaceWinding ? idx[i * 3 + 2] : idx[i * 3 + 1];
					const uint32_t i2 = m_bInvertFaceWinding ? idx[i * 3 + 1] : idx[i * 3 + 2];
					if (i0 != i1 && i0 != i2 && i1 != i2)
						triangles.emplace_back(i0, i1, i2);
				}
			}

			if (triangles.empty())
				return nullptr;

			JPH::MeshShapeSettings meshSettings(std::move(vertices), std::move(triangles));
			auto res = meshSettings.Create();
			if (res.HasError())
				return nullptr;

			auto* pShape = new JoltPhysicsShape();
			pShape->m_shape = res.Get();
			m_collisionShapes.insert(pShape);
			return pShape;
		}

		void CJoltPhysicsWorld::ReleaseShape(IParaPhysicsShape* pShape)
		{
			if (!pShape)
				return;
			m_collisionShapes.erase(pShape);
			pShape->Release();
		}

		IParaPhysicsActor* CJoltPhysicsWorld::CreateActor(const ParaPhysicsActorDesc& actorDesc)
		{
			if (!m_physicsSystem || !actorDesc.m_pShape)
				return nullptr;

			auto* joltShape = static_cast<JoltPhysicsShape*>(actorDesc.m_pShape);
			if (!joltShape->m_shape)
				return nullptr;

			const bool isDynamic = (actorDesc.m_mass > 0.0f);
			const JPH::RVec3 pos(actorDesc.m_origin.x, actorDesc.m_origin.y, actorDesc.m_origin.z);
			const JPH::Quat rot = ParaMatrix3x3ToJoltQuat(actorDesc.m_rotation);
			const JPH::ObjectLayer layer = PackObjectLayer(actorDesc.m_group, actorDesc.m_mask);

			JPH::BodyCreationSettings bcs(joltShape->m_shape, pos, rot,
				isDynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static, layer);

			if (isDynamic)
			{
				bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
				bcs.mMassPropertiesOverride.mMass = actorDesc.m_mass;
				// Eliminate ghost-edge bounces when dynamic bodies slide across flush 1x1x1 voxel blocks or mesh seams!
				bcs.mEnhancedInternalEdgeRemoval = true;
			}
			bcs.mFriction = 0.5f;
			bcs.mRestitution = 0.0f;

			JPH::BodyInterface& bi = m_physicsSystem->GetBodyInterface();
			JPH::Body* body = bi.CreateBody(bcs);
			if (!body)
				return nullptr;

			const JPH::BodyID bodyId = body->GetID();
			auto* pActor = new JoltPhysicsActor(bodyId, this, joltShape, actorDesc.m_mass, actorDesc.m_group, actorDesc.m_mask);
			body->SetUserData((JPH::uint64)(uintptr_t)static_cast<IParaPhysicsActor*>(pActor));

			if (!isDynamic && actorDesc.m_group == IParaPhysicsGroup::BLOCK)
			{
				int32_t gx = 0, gy = 0, gz = 0;
				if (ComputeBoxBlockGridCoords(joltShape->m_shape.GetPtr(), pos, gx, gy, gz))
				{
					pActor->m_hasTerrainCell = true;
					pActor->m_terrainCellKey = PackTerrainGridCell(gx, gy, gz);
					m_contactListener.RegisterTerrainBlockCell(pActor->m_terrainCellKey);
				}
			}

			if (!isDynamic && m_batchDepth > 0)
			{
				m_pendingStaticAddBatch.push_back(bodyId);
			}
			else
			{
				FlushPendingStaticBatch();
				bi.AddBody(bodyId, isDynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
			}

			m_actors.insert(pActor);
			return pActor;
		}

		void CJoltPhysicsWorld::ReleaseActor(IParaPhysicsActor* pActor)
		{
			auto it = m_actors.find(pActor);
			if (it == m_actors.end())
				return;

			auto* ja = static_cast<JoltPhysicsActor*>(pActor);

			// Purge any cached contact manifolds referencing this actor so post-step GetActiveContacts / QueryPhysicsWorld
			// can never observe a freed IParaPhysicsActor* or destroyed CBaseObject* user pointer.
			m_contactListener.RemoveContactsForActor(pActor);
			ja->SetUserData(nullptr);

			// Detach any constraints or vehicles still referencing this actor before destroying its JPH::Body
			for (IParaPhysicsConstraint* c : m_constraints)
			{
				if (!c)
					continue;
				auto* jc = static_cast<JoltPhysicsConstraint*>(c);
				if (jc->m_pActorA == pActor || jc->m_pActorB == pActor)
				{
					if (jc->m_disabledPairKey != 0)
					{
						m_contactListener.RemoveDisabledBodyPair(jc->m_disabledPairKey);
						jc->m_disabledPairKey = 0;
					}
					if (jc->m_addedToSystem && jc->m_constraint && m_physicsSystem)
					{
						m_physicsSystem->RemoveConstraint(jc->m_constraint);
						jc->m_addedToSystem = false;
					}
					jc->m_constraint = nullptr;
					jc->m_enabled = false;
					if (jc->m_pActorA == pActor)
						jc->m_pActorA = nullptr;
					if (jc->m_pActorB == pActor)
						jc->m_pActorB = nullptr;
				}
			}

			for (IParaPhysicsVehicle* v : m_vehicles)
			{
				if (!v)
					continue;
				auto* jv = static_cast<JoltPhysicsVehicle*>(v);
				if (jv->m_pChassisActor == ja)
					jv->m_pChassisActor = nullptr;
			}

			if (ja->m_hasTerrainCell)
				m_contactListener.UnregisterTerrainBlockCell(ja->m_terrainCellKey);
			m_actors.erase(it);
			m_customStepActors.erase(ja);
			m_kinematicActors.erase(ja);

			if (m_physicsSystem && !ja->m_bodyId.IsInvalid())
			{
				JPH::BodyInterface& bi = m_physicsSystem->GetBodyInterface();
				auto pendingIt = std::find(m_pendingStaticAddBatch.begin(), m_pendingStaticAddBatch.end(), ja->m_bodyId);
				if (pendingIt != m_pendingStaticAddBatch.end())
				{
					m_pendingStaticAddBatch.erase(pendingIt);
					bi.SetUserData(ja->m_bodyId, 0);
					bi.DestroyBody(ja->m_bodyId);
				}
				else
				{
					if (!m_exit)
					{
						// Wake nearby dynamic bodies resting on this actor (same contract as PhysicsBT::ReleaseActor)
						PARAVECTOR3 mn, mx;
						if (ja->GetAabb(mn, mx))
						{
							JPH::AABox wakeBox(
								JPH::Vec3(mn.x - 0.1f, mn.y - 0.1f, mn.z - 0.1f),
								JPH::Vec3(mx.x + 0.1f, mx.y + 0.25f, mx.z + 0.1f));
							bi.ActivateBodiesInAABox(wakeBox, JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter());
						}
					}
					bi.SetUserData(ja->m_bodyId, 0);
					if (bi.IsAdded(ja->m_bodyId))
						bi.RemoveBody(ja->m_bodyId);
					bi.DestroyBody(ja->m_bodyId);
				}
			}

			ja->Release();
		}

		IParaPhysicsActor* CJoltPhysicsWorld::RaycastClosestShape(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange)
		{
			return RaycastClosestShapeEx(vOrigin, vDirection, dwType, hit, dwGroupMask, fSensorRange, false);
		}

		IParaPhysicsActor* CJoltPhysicsWorld::RaycastClosestShapeEx(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD /*dwType*/, RayCastHitResult& hit, short dwGroupMask, float fSensorRange, bool includeBlockGroup)
		{
			if (!m_physicsSystem)
				return nullptr;

			FlushPendingStaticBatch();

			if (!includeBlockGroup)
				dwGroupMask = (short)(dwGroupMask & ~(1 << IParaPhysicsGroup::BLOCK));
			if (fSensorRange < 0.0f)
				fSensorRange = 200.0f;

			const JPH::RVec3 from(vOrigin.x, vOrigin.y, vOrigin.z);
			const JPH::Vec3 dir(vDirection.x, vDirection.y, vDirection.z);
			const JPH::Vec3 rayVec = dir * fSensorRange;

			// Skip the entire TERRAIN_BLOCK quadtree in O(1) when includeBlockGroup is false!
			class RayBroadPhaseFilter final : public JPH::BroadPhaseLayerFilter
			{
			public:
				explicit RayBroadPhaseFilter(bool includeBlocks) : m_includeBlocks(includeBlocks) {}
				bool ShouldCollide(JPH::BroadPhaseLayer inLayer) const override
				{
					return m_includeBlocks || (inLayer != BroadPhaseLayers::TERRAIN_BLOCK);
				}
			private:
				bool m_includeBlocks;
			};

			class RayObjectLayerFilter final : public JPH::ObjectLayerFilter
			{
			public:
				explicit RayObjectLayerFilter(uint32_t mask) : m_mask(mask) {}
				bool ShouldCollide(JPH::ObjectLayer inLayer) const override
				{
					const uint32_t g = ((uint32_t)inLayer) & 0xFFFFu;
					return (g & m_mask) != 0u;
				}
			private:
				uint32_t m_mask;
			};

			class IgnoreSensorsBodyFilter final : public JPH::BodyFilter
			{
			public:
				bool ShouldCollideLocked(const JPH::Body& inBody) const override
				{
					return !inBody.IsSensor();
				}
			};

			RayBroadPhaseFilter bpFilter(includeBlockGroup && ((dwGroupMask & (1 << IParaPhysicsGroup::BLOCK)) != 0));
			RayObjectLayerFilter objFilter(((uint32_t)(uint16_t)dwGroupMask) & 0xFFFFu);
			IgnoreSensorsBodyFilter bodyFilter;

			JPH::RRayCast ray(from, rayVec);
			JPH::RayCastSettings raySettings;
			raySettings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
			JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
			m_physicsSystem->GetNarrowPhaseQuery().CastRay(ray, raySettings, collector, bpFilter, objFilter, bodyFilter);

			if (collector.HadHit())
			{
				const JPH::RayCastResult& res = collector.mHit;
				JPH::BodyLockRead lock(m_physicsSystem->GetBodyLockInterface(), res.mBodyID);
				if (lock.Succeeded())
				{
					const JPH::Body& body = lock.GetBody();
					const JPH::RVec3 hitPt = ray.GetPointOnRay(res.mFraction);
					const JPH::Vec3 hitNormal = body.GetWorldSpaceSurfaceNormal(res.mSubShapeID2, hitPt).NormalizedOr(JPH::Vec3::sAxisY());
					hit.m_vHitPointWorld = PARAVECTOR3((float)hitPt.GetX(), (float)hitPt.GetY(), (float)hitPt.GetZ());
					hit.m_vHitNormalWorld = PARAVECTOR3(hitNormal.GetX(), hitNormal.GetY(), hitNormal.GetZ());
					hit.m_fDistance = (float)(hitPt - from).Length();
					return reinterpret_cast<IParaPhysicsActor*>((uintptr_t)body.GetUserData());
				}
			}

			const JPH::RVec3 endPt = from + rayVec;
			hit.m_vHitPointWorld = PARAVECTOR3((float)endPt.GetX(), (float)endPt.GetY(), (float)endPt.GetZ());
			hit.m_vHitNormalWorld = PARAVECTOR3(1.0f, 1.0f, 1.0f);
			return nullptr;
		}

		int CJoltPhysicsWorld::GetActiveContacts(std::vector<ParaPhysicsContactPair>& outContacts, float minImpulse)
		{
			std::vector<ParaPhysicsContactPair> rawContacts;
			m_contactListener.CopyContacts(rawContacts, minImpulse);
			outContacts.clear();
			outContacts.reserve(rawContacts.size());
			for (const auto& c : rawContacts)
			{
				if (c.m_pActorA && c.m_pActorB &&
					m_actors.find(c.m_pActorA) != m_actors.end() &&
					m_actors.find(c.m_pActorB) != m_actors.end())
				{
					outContacts.push_back(c);
				}
			}
			return (int)outContacts.size();
		}

		void CJoltPhysicsWorld::DebugDrawObject(const PARAVECTOR3& /*vOrigin*/, const PARAMATRIX3x3& /*vRotation*/, const IParaPhysicsShape* /*pShape*/, const PARAVECTOR3& /*color*/)
		{
		}

		void CJoltPhysicsWorld::DebugDrawWorld()
		{
#ifdef JPH_DEBUG_RENDERER
			if (!m_physicsSystem || !m_pDebugDrawer || m_debugDrawMode == PDDM_NoDebug || !g_joltDebugRenderer)
				return;

			g_joltDebugRenderer->SetTarget(m_pDebugDrawer);
			JPH::BodyManager::DrawSettings ds;
			ds.mDrawShape = (m_debugDrawMode & (PDDM_DrawWireframe | PDDM_FastWireframe)) != 0;
			ds.mDrawShapeWireframe = true;
			ds.mDrawBoundingBox = (m_debugDrawMode & PDDM_DrawAabb) != 0;
			m_physicsSystem->DrawBodies(ds, g_joltDebugRenderer);

			if (m_debugDrawMode & PDDM_DrawConstraints)
				m_physicsSystem->DrawConstraints(g_joltDebugRenderer);
			if (m_debugDrawMode & PDDM_DrawConstraintLimits)
				m_physicsSystem->DrawConstraintLimits(g_joltDebugRenderer);

			g_joltDebugRenderer->SetTarget(nullptr);
#endif
		}

		IParaPhysicsConstraint* CJoltPhysicsWorld::CreateConstraint(const ParaPhysicsConstraintDesc& cd)
		{
			if (!m_physicsSystem || !cd.m_pActorA)
				return nullptr;

			FlushPendingStaticBatch();

			auto* actorA = static_cast<JoltPhysicsActor*>(cd.m_pActorA);
			auto* actorB = cd.m_pActorB ? static_cast<JoltPhysicsActor*>(cd.m_pActorB) : nullptr;

			JPH::Vec3 pivotShapeA(cd.m_pivotInA.x, cd.m_pivotInA.y, cd.m_pivotInA.z);
			JPH::Vec3 axisShapeA(cd.m_axisInA.x, cd.m_axisInA.y, cd.m_axisInA.z);
			JPH::Vec3 pivotShapeB(cd.m_pivotInB.x, cd.m_pivotInB.y, cd.m_pivotInB.z);
			JPH::Vec3 axisShapeB(cd.m_axisInB.x, cd.m_axisInB.y, cd.m_axisInB.z);

			if (axisShapeA.LengthSq() < 1e-12f)
				axisShapeA = JPH::Vec3::sAxisY();
			if (axisShapeB.LengthSq() < 1e-12f)
				axisShapeB = axisShapeA;

			const JPH::BodyLockInterface& bli = m_physicsSystem->GetBodyLockInterface();
			JPH::Body* bodyA = nullptr;
			JPH::Body* bodyB = nullptr;
			{
				JPH::BodyLockWrite lockA(bli, actorA->m_bodyId);
				if (!lockA.Succeeded())
					return nullptr;
				bodyA = &lockA.GetBody();
			}
			if (actorB)
			{
				JPH::BodyLockWrite lockB(bli, actorB->m_bodyId);
				if (!lockB.Succeeded())
					return nullptr;
				bodyB = &lockB.GetBody();
			}

			// Convert local pivots from ParaEngine shape-origin space to Jolt Center-of-Mass (CoM) local space
			const JPH::Vec3 comA = bodyA->GetShape() ? bodyA->GetShape()->GetCenterOfMass() : JPH::Vec3::sZero();
			const JPH::Vec3 pivotComA = pivotShapeA - comA;
			const JPH::RMat44 worldShapeA = bodyA->GetWorldTransform();

			// When actorB is nullptr (world-anchored constraint), place Body::sFixedToWorld as Body 1 and bodyA as Body 2
			// (matching Bullet's btSliderConstraint/btGeneric6DofConstraint single-body convention so +velocity and [low, high]
			// move bodyA along +axisA in world space!)
			JPH::Body* joltBody1 = bodyB ? bodyA : &JPH::Body::sFixedToWorld;
			JPH::Body* joltBody2 = bodyB ? bodyB : bodyA;

			JPH::Vec3 p1, p2, ax1, ay1, ax2, ay2;
			if (bodyB)
			{
				const JPH::Vec3 comB = bodyB->GetShape() ? bodyB->GetShape()->GetCenterOfMass() : JPH::Vec3::sZero();
				p1 = pivotComA;
				p2 = pivotShapeB - comB;
				BuildConstraintBasisFromAxis(axisShapeA, ax1, ay1);
				BuildConstraintBasisFromAxis(axisShapeB, ax2, ay2);
			}
			else
			{
				// World anchor point/frame derived from bodyA's current pose * local frameA
				const JPH::RVec3 worldAnchor = worldShapeA * pivotShapeA;
				JPH::Vec3 localAx, localAy;
				BuildConstraintBasisFromAxis(axisShapeA, localAx, localAy);
				p1 = JPH::Vec3(worldAnchor);
				ax1 = worldShapeA.Multiply3x3(localAx).Normalized();
				ay1 = worldShapeA.Multiply3x3(localAy).Normalized();
				p2 = pivotComA;
				ax2 = localAx;
				ay2 = localAy;
			}

			JPH::Ref<JPH::TwoBodyConstraint> joltConstraint;
			PARAVECTOR3 initLinLo(0.f, 0.f, 0.f), initLinHi(0.f, 0.f, 0.f);
			PARAVECTOR3 initAngLo(0.f, 0.f, 0.f), initAngHi(0.f, 0.f, 0.f);

			switch (cd.m_type)
			{
			case ConstraintType_PointToPoint:
			{
				JPH::PointConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mPoint1 = JPH::RVec3(p1);
				s.mPoint2 = JPH::RVec3(p2);
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				break;
			}
			case ConstraintType_Hinge:
			{
				JPH::HingeConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mPoint1 = JPH::RVec3(p1);
				s.mHingeAxis1 = ax1;
				s.mNormalAxis1 = ay1;
				s.mPoint2 = JPH::RVec3(p2);
				s.mHingeAxis2 = ax2;
				s.mNormalAxis2 = ay2;
				if (cd.m_lowLimit != 0.0f || cd.m_highLimit != 0.0f)
				{
					s.mLimitsMin = JPH::Clamp(std::min(0.0f, cd.m_lowLimit), -JPH::JPH_PI, 0.0f);
					s.mLimitsMax = JPH::Clamp(std::max(0.0f, cd.m_highLimit), 0.0f, JPH::JPH_PI);
				}
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				if (cd.m_enableMotor && joltConstraint)
				{
					auto* h = static_cast<JPH::HingeConstraint*>(joltConstraint.GetPtr());
					h->GetMotorSettings().SetTorqueLimit(std::max(0.0f, cd.m_maxMotorImpulse) * 60.0f);
					h->SetTargetAngularVelocity(cd.m_motorTargetVelocity);
					h->SetMotorState(JPH::EMotorState::Velocity);
				}
				break;
			}
			case ConstraintType_Slider:
			{
				JPH::SliderConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mAutoDetectPoint = false;
				s.mPoint1 = JPH::RVec3(p1);
				s.mSliderAxis1 = ax1;
				s.mNormalAxis1 = ay1;
				s.mPoint2 = JPH::RVec3(p2);
				s.mSliderAxis2 = ax2;
				s.mNormalAxis2 = ay2;
				if (cd.m_lowLimit > cd.m_highLimit)
				{
					s.mLimitsMin = -FLT_MAX;
					s.mLimitsMax = FLT_MAX;
				}
				else
				{
					s.mLimitsMin = std::min(0.0f, cd.m_lowLimit);
					s.mLimitsMax = std::max(0.0f, cd.m_highLimit);
				}
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				if (cd.m_enableMotor && joltConstraint)
				{
					auto* sl = static_cast<JPH::SliderConstraint*>(joltConstraint.GetPtr());
					sl->GetMotorSettings().SetForceLimit(std::max(0.0f, cd.m_maxMotorImpulse));
					sl->SetTargetVelocity(cd.m_motorTargetVelocity);
					sl->SetMotorState(JPH::EMotorState::Velocity);
				}
				break;
			}
			case ConstraintType_ConeTwist:
			{
				JPH::SwingTwistConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mPosition1 = JPH::RVec3(p1);
				s.mTwistAxis1 = ax1;
				s.mPlaneAxis1 = ay1;
				s.mPosition2 = JPH::RVec3(p2);
				s.mTwistAxis2 = ax2;
				s.mPlaneAxis2 = ay2;
				s.mNormalHalfConeAngle = JPH::JPH_PI;
				s.mPlaneHalfConeAngle = JPH::JPH_PI;
				s.mTwistMinAngle = -JPH::JPH_PI;
				s.mTwistMaxAngle = JPH::JPH_PI;
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				break;
			}
			case ConstraintType_Generic6Dof:
			{
				JPH::SixDOFConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mSwingType = JPH::ESwingType::Pyramid; // supports asymmetric angular limits
				s.mPosition1 = JPH::RVec3(p1);
				s.mAxisX1 = ax1;
				s.mAxisY1 = ay1;
				s.mPosition2 = JPH::RVec3(p2);
				s.mAxisX2 = ax2;
				s.mAxisY2 = ay2;
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::TranslationX);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::TranslationY);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::TranslationZ);
				s.MakeFreeAxis(JPH::SixDOFConstraintSettings::RotationX);
				s.MakeFreeAxis(JPH::SixDOFConstraintSettings::RotationY);
				s.MakeFreeAxis(JPH::SixDOFConstraintSettings::RotationZ);
				initAngLo = PARAVECTOR3(1.f, 1.f, 1.f);
				initAngHi = PARAVECTOR3(-1.f, -1.f, -1.f);
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				break;
			}
			case ConstraintType_Fixed:
			{
				JPH::FixedConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mAutoDetectPoint = false;
				s.mPoint1 = JPH::RVec3(p1);
				s.mAxisX1 = ax1;
				s.mAxisY1 = ay1;
				s.mPoint2 = JPH::RVec3(p2);
				s.mAxisX2 = ax2;
				s.mAxisY2 = ay2;
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				break;
			}
			case ConstraintType_Spring:
			{
				JPH::SixDOFConstraintSettings s;
				s.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
				s.mSwingType = JPH::ESwingType::Pyramid;
				s.mPosition1 = JPH::RVec3(p1);
				s.mAxisX1 = ax1;
				s.mAxisY1 = ay1;
				s.mPosition2 = JPH::RVec3(p2);
				s.mAxisX2 = ax2;
				s.mAxisY2 = ay2;
				float low = cd.m_lowLimit;
				float high = cd.m_highLimit;
				if (low == 0.0f && high == 0.0f)
				{
					low = -1.0f;
					high = 1.0f;
				}
				s.SetLimitedAxis(JPH::SixDOFConstraintSettings::TranslationX, low, high);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::TranslationY);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::TranslationZ);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::RotationX);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::RotationY);
				s.MakeFixedAxis(JPH::SixDOFConstraintSettings::RotationZ);
				initLinLo = PARAVECTOR3(low, 0.f, 0.f);
				initLinHi = PARAVECTOR3(high, 0.f, 0.f);
				joltConstraint = s.Create(*joltBody1, *joltBody2);
				break;
			}
			default:
				return nullptr;
			}

			if (!joltConstraint)
				return nullptr;

			m_physicsSystem->AddConstraint(joltConstraint);

			auto* pConstraint = new JoltPhysicsConstraint(joltConstraint, this, cd.m_type, cd.m_pActorA, cd.m_pActorB);
			pConstraint->m_addedToSystem = true;
			if (cd.m_disableCollisionsBetweenBodies && actorB && actorA->m_bodyId != actorB->m_bodyId)
			{
				pConstraint->m_disabledPairKey = MakeBodyPairKey(actorA->m_bodyId, actorB->m_bodyId);
				m_contactListener.AddDisabledBodyPair(pConstraint->m_disabledPairKey);
			}
			pConstraint->m_linearLower = initLinLo;
			pConstraint->m_linearUpper = initLinHi;
			pConstraint->m_angularLower = initAngLo;
			pConstraint->m_angularUpper = initAngHi;
			if (cd.m_breakingThreshold > 0.0f)
				pConstraint->SetBreakingThreshold(cd.m_breakingThreshold);
			if (cd.m_type == ConstraintType_Spring)
				pConstraint->SetSpringParams(0, true, cd.m_springStiffness, cd.m_springDamping, 0.0f, true);

			actorA->Activate();
			if (actorB)
				actorB->Activate();

			m_constraints.insert(pConstraint);
			return pConstraint;
		}

		void CJoltPhysicsWorld::ReleaseConstraint(IParaPhysicsConstraint* pConstraint)
		{
			if (!pConstraint)
				return;
			auto it = m_constraints.find(pConstraint);
			if (it != m_constraints.end())
			{
				auto* jc = static_cast<JoltPhysicsConstraint*>(pConstraint);
				if (jc->m_disabledPairKey != 0)
					m_contactListener.RemoveDisabledBodyPair(jc->m_disabledPairKey);
				if (jc->m_addedToSystem && jc->m_constraint && m_physicsSystem)
				{
					m_physicsSystem->RemoveConstraint(jc->m_constraint);
					jc->m_addedToSystem = false;
				}
				m_constraints.erase(it);
				jc->Release();
			}
		}

		IParaPhysicsVehicle* CJoltPhysicsWorld::CreateVehicle(IParaPhysicsActor* pChassisActor)
		{
			if (!m_physicsSystem || !pChassisActor)
				return nullptr;
			FlushPendingStaticBatch();

			auto* chassis = static_cast<JoltPhysicsActor*>(pChassisActor);
			chassis->SetActivationState(kDISABLE_DEACTIVATION);

			auto* pVehicle = new JoltPhysicsVehicle(this, chassis);
			m_vehicles.insert(pVehicle);
			return pVehicle;
		}

		void CJoltPhysicsWorld::ReleaseVehicle(IParaPhysicsVehicle* pVehicle)
		{
			if (!pVehicle)
				return;
			auto it = m_vehicles.find(pVehicle);
			if (it != m_vehicles.end())
			{
				m_vehicles.erase(it);
				pVehicle->Release();
			}
		}
	}
}
