//-----------------------------------------------------------------------------
// Class:	ParaEngine Jolt Physics World wrapper (Jolt v5.7.0)
// Company: ParaEngine
// Date:	2026.11.30
//-----------------------------------------------------------------------------
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Jolt/Jolt.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/PhysicsStepListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>

#include "JoltDebugDraw.h"
#include "IParaPhysics.h"

#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ParaEngine
{
	namespace JoltPhysics
	{
		class CJoltPhysicsWorld;

		/** Broadphase layers:
		* 0 = Static scene meshes
		* 1 = Terrain voxel blocks (IParaPhysicsGroup::BLOCK = 15) -- isolated so non-block raycasts skip the voxel tree in O(1)
		* 2 = Dynamic, kinematic, and sensor bodies
		*/
		namespace BroadPhaseLayers
		{
			static constexpr JPH::BroadPhaseLayer STATIC(0);
			static constexpr JPH::BroadPhaseLayer TERRAIN_BLOCK(1);
			static constexpr JPH::BroadPhaseLayer DYNAMIC(2);
			static constexpr JPH::uint NUM_LAYERS = 3;
		}

		/** Pack 16-bit group bitmask, 16-bit collision mask, and dynamic/block hints into a 32-bit JPH::ObjectLayer.
		* Layout:
		*   bits [0..15]  : group bit (1u << group), where group in [0..15] (bit 15 = BLOCK)
		*   bits [16..31] : collision mask (uint16_t)
		* Broadphase routing uses a dedicated static-vs-dynamic convention: static scene meshes that aren't group 15
		* still use exact (group, mask) bits, while CJoltBroadPhaseLayerInterface inspects group bit 15 vs dynamic flag.
		* Note: To distinguish static vs dynamic with identical (group, mask) in BroadPhaseLayerInterface without extra bits,
		* group 15 (BLOCK) routes to TERRAIN_BLOCK, group 1 (STATIC) routes to STATIC when mask == 0xFFFF, and all others
		* route to DYNAMIC (in Jolt, static bodies may safely reside in any broadphase quadtree).
		*/
		inline JPH::ObjectLayer PackObjectLayer(short group, short mask)
		{
			const uint32_t clampedGroup = (group < 0) ? 0u : ((group > 15) ? 15u : (uint32_t)group);
			const uint32_t groupBit = (1u << clampedGroup) & 0xFFFFu;
			const uint32_t maskBits = ((uint32_t)(uint16_t)mask) & 0xFFFFu;
			return (JPH::ObjectLayer)((maskBits << 16) | groupBit);
		}

		struct JoltPhysicsShape : public IParaPhysicsShape
		{
			JoltPhysicsShape() = default;
			~JoltPhysicsShape() override = default;

			void* get() override { return const_cast<JPH::Shape*>(m_shape.GetPtr()); }
			void Release() override { delete this; }

			JPH::RefConst<JPH::Shape> m_shape;
		};

		struct JoltPhysicsActor : public IParaPhysicsActor
		{
			JoltPhysicsActor(JPH::BodyID bodyId, CJoltPhysicsWorld* pWorld, JoltPhysicsShape* pShape, float mass, short group, short mask);
			~JoltPhysicsActor() override;

			PARAMATRIX* GetWorldTransform(PARAMATRIX* pOut) override;
			void SetWorldTransform(const PARAMATRIX* pMatrix) override;

			void* get() override { return reinterpret_cast<void*>((uintptr_t)m_bodyId.GetIndexAndSequenceNumber()); }
			void Release() override { delete this; }

			void ApplyCentralImpulse(const PARAVECTOR3& impulse) override;
			void ApplyCentralForce(const PARAVECTOR3& force) override;
			void ApplyForce(const PARAVECTOR3& force, const PARAVECTOR3& relPos) override;
			void ApplyImpulse(const PARAVECTOR3& impulse, const PARAVECTOR3& relPos) override;
			void ApplyTorque(const PARAVECTOR3& torque) override;
			void ApplyTorqueImpulse(const PARAVECTOR3& torqueImpulse) override;
			void ClearForces() override;
			void SetKinematic(bool bKinematic) override;
			PARAVECTOR3 GetOrigin() override;

			void Activate() override;
			bool IsActive() override;
			bool IsStaticObject() override;
			bool IsKinematicObject() override;
			bool IsStaticOrKinematicObject() override;

			float GetMass() override;
			void SetMass(float mass) override;
			PARAVECTOR3 GetLocalInertia() override;
			void SetLocalInertia(const PARAVECTOR3& inertia) override;
			PARAVECTOR3 GetGravity() override;
			void SetGravity(const PARAVECTOR3& gravity) override;
			float GetLinearDamping() override;
			void SetLinearDamping(float damping) override;
			float GetAngularDamping() override;
			void SetAngularDamping(float damping) override;
			PARAVECTOR3 GetLinearFactor() override;
			void SetAngularFactor(const PARAVECTOR3& factor) override;
			PARAVECTOR3 GetAngularFactor() override;
			void SetLinearFactor(const PARAVECTOR3& factor) override;
			PARAVECTOR3 GetLinearVelocity() override;
			void SetLinearVelocity(const PARAVECTOR3& velocity) override;
			PARAVECTOR3 GetAngularVelocity() override;
			void SetAngularVelocity(const PARAVECTOR3& velocity) override;
			int GetFlags() override { return m_flags; }
			void SetFlags(int flags) override { m_flags = flags; }
			int GetActivationState() override;
			void SetActivationState(int state) override;
			float GetDeactivationTime() override { return m_deactivationTime; }
			void SetDeactivationTime(float time) override { m_deactivationTime = time; }
			float GetRestitution() override;
			void SetRestitution(float restitution) override;
			float GetFriction() override;
			void SetFriction(float friction) override;
			float GetRollingFriction() override { return m_rollingFriction; }
			void SetRollingFriction(float friction) override { m_rollingFriction = friction; }
			float GetSpinningFriction() override { return m_spinningFriction; }
			void SetSpinningFriction(float friction) override { m_spinningFriction = friction; }
			float GetContactStiffness() override { return m_contactStiffness; }
			void SetContactStiffness(float stiffness) override { m_contactStiffness = stiffness; }
			float GetContactDamping() override { return m_contactDamping; }
			void SetContactDamping(float damping) override { m_contactDamping = damping; }
			int GetIslandTag() override { return m_islandTag; }
			void SetIslandTag(int flags) override { m_islandTag = flags; }
			int GetCompanionId() override { return m_companionId; }
			void SetCompanionId(int id) override { m_companionId = id; }
			float GetHitFraction() override { return m_hitFraction; }
			void SetHitFraction(float fraction) override { m_hitFraction = fraction; }
			int GetCollisionFlags() override { return m_collisionFlags; }
			void SetCollisionFlags(int flags) override;
			float GetCcdSweptSphereRadius() override { return m_ccdRadius; }
			void SetCcdSweptSphereRadius(float radius) override;
			float GetCcdMotionThreshold() override { return m_ccdThreshold; }
			void SetCcdMotionThreshold(float threshold) override;
			void SetCollisionFilter(short group, short mask) override;
			short GetCollisionGroup() override { return m_group; }
			short GetCollisionMask() override { return m_mask; }
			bool GetAabb(PARAVECTOR3& vMin, PARAVECTOR3& vMax) override;

			void UpdateAllowedDOFs();
			void ApplyCustomSubstepEffects(float dt);

			JPH::BodyID m_bodyId;
			CJoltPhysicsWorld* m_pWorld = nullptr;
			JoltPhysicsShape* m_pShape = nullptr;
			float m_mass = 0.0f;
			short m_group = 0;
			short m_mask = -1;
			int m_flags = 0;
			int m_collisionFlags = 0;
			int m_activationState = 1; // 1 = ACTIVE_TAG, 2 = ISLAND_SLEEPING, 4 = DISABLE_DEACTIVATION
			float m_deactivationTime = 0.0f;
			float m_rollingFriction = 0.0f;
			float m_spinningFriction = 0.0f;
			float m_contactStiffness = 1e30f;
			float m_contactDamping = 0.1f;
			int m_islandTag = -1;
			int m_companionId = -1;
			float m_hitFraction = 1.0f;
			float m_ccdRadius = 0.0f;
			float m_ccdThreshold = 0.0f;
			PARAVECTOR3 m_linearFactor = PARAVECTOR3(1.f, 1.f, 1.f);
			PARAVECTOR3 m_angularFactor = PARAVECTOR3(1.f, 1.f, 1.f);
			PARAVECTOR3 m_localInertia = PARAVECTOR3(1.f, 1.f, 1.f);
			PARAVECTOR3 m_gravity = PARAVECTOR3(0.f, -10.f, 0.f);
			bool m_hasCustomGravity = false;
			bool m_isSensor = false;
			bool m_hasTerrainCell = false;
			uint64_t m_terrainCellKey = 0;
			JPH::RVec3 m_kinematicPinnedPos = JPH::RVec3::sZero();
			JPH::Quat m_kinematicPinnedRot = JPH::Quat::sIdentity();
		};

		struct JoltPhysicsConstraint : public IParaPhysicsConstraint
		{
			JoltPhysicsConstraint(JPH::Ref<JPH::TwoBodyConstraint> constraint, CJoltPhysicsWorld* pWorld,
				ParaPhysicsConstraintType type, IParaPhysicsActor* pActorA, IParaPhysicsActor* pActorB);
			~JoltPhysicsConstraint() override;

			void* get() override { return m_constraint.GetPtr(); }
			void Release() override { delete this; }

			ParaPhysicsConstraintType GetType() override { return m_type; }
			bool IsEnabled() override;
			void SetEnabled(bool enabled) override;
			float GetBreakingThreshold() override { return m_breakingThreshold; }
			void SetBreakingThreshold(float threshold) override { m_breakingThreshold = threshold; }

			IParaPhysicsActor* GetActorA() override { return m_pActorA; }
			IParaPhysicsActor* GetActorB() override { return m_pActorB; }

			float GetHingeAngle() override;
			void SetHingeLimit(float low, float high, float softness = 0.9f, float biasFactor = 0.3f, float relaxationFactor = 1.0f) override;
			void EnableHingeMotor(bool enable, float targetVelocity, float maxImpulse) override;

			float GetSliderPosition() override;
			void SetSliderLimit(float lowerLimit, float upperLimit) override;
			void EnableSliderMotor(bool enable, float targetVelocity, float maxForce) override;

			void SetSpringParams(int axis, bool enable, float stiffness, float damping, float equilibriumPoint = 0.0f, bool useCurrentEquilibrium = false) override;
			void SetLinearLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper) override;
			void SetAngularLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper) override;
			void SetConeTwistLimit(float swingSpan1, float swingSpan2, float twistSpan, float softness = 1.0f, float biasFactor = 0.3f, float relaxationFactor = 1.0f) override;
			bool GetLinearLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper) override;
			bool GetAngularLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper) override;

			void CheckBreakage();

			JPH::Ref<JPH::TwoBodyConstraint> m_constraint;
			CJoltPhysicsWorld* m_pWorld = nullptr;
			ParaPhysicsConstraintType m_type;
			IParaPhysicsActor* m_pActorA = nullptr;
			IParaPhysicsActor* m_pActorB = nullptr;
			float m_breakingThreshold = -1.0f;
			uint64_t m_disabledPairKey = 0;
			bool m_addedToSystem = false;
			bool m_enabled = true;
			PARAVECTOR3 m_linearLower = PARAVECTOR3(0.f, 0.f, 0.f);
			PARAVECTOR3 m_linearUpper = PARAVECTOR3(0.f, 0.f, 0.f);
			PARAVECTOR3 m_angularLower = PARAVECTOR3(0.f, 0.f, 0.f);
			PARAVECTOR3 m_angularUpper = PARAVECTOR3(0.f, 0.f, 0.f);
			PARAVECTOR3 m_springEquilibriumLin = PARAVECTOR3(0.f, 0.f, 0.f);
			PARAVECTOR3 m_springEquilibriumAng = PARAVECTOR3(0.f, 0.f, 0.f);
		};

		struct JoltWheelRuntime
		{
			ParaPhysicsWheelDesc m_desc;
			float m_steering = 0.0f;
			float m_engineForce = 0.0f;
			float m_brake = 0.0f;
			float m_rotation = 0.0f;
			float m_deltaRotation = 0.0f;
			float m_suspensionLength = 0.3f;
			float m_clippedInvContactDotSuspension = 1.0f;
			float m_suspensionRelativeVelocity = 0.0f;
			float m_wheelsSuspensionForce = 0.0f;
			float m_inertia = 0.0f;
			float m_angularVelocity = 0.0f;
			float m_driveTorque = 0.0f;
			float m_slipRatio = 0.0f;
			bool m_isInContact = false;
			JPH::Vec3 m_contactPointWS = JPH::Vec3::sZero();
			JPH::Vec3 m_contactNormalWS = JPH::Vec3::sAxisY();
			JPH::Vec3 m_wheelDirectionWS = JPH::Vec3(0.f, -1.f, 0.f);
			JPH::Vec3 m_wheelAxleWS = JPH::Vec3(-1.f, 0.f, 0.f);
			JPH::Vec3 m_hardPointWS = JPH::Vec3::sZero();
			JPH::BodyID m_groundBodyId;
			JPH::Mat44 m_worldTransform = JPH::Mat44::sIdentity();
		};

		struct JoltPhysicsVehicle : public IParaPhysicsVehicle
		{
			JoltPhysicsVehicle(CJoltPhysicsWorld* pWorld, JoltPhysicsActor* pChassisActor);
			~JoltPhysicsVehicle() override = default;

			void* get() override { return this; }
			void Release() override { delete this; }

			IParaPhysicsActor* GetChassisActor() override { return m_pChassisActor; }

			int AddWheel(const ParaPhysicsWheelDesc& wheelDesc) override;
			int GetNumWheels() override { return (int)m_wheels.size(); }

			void SetSteeringValue(float steering, int wheelIndex) override;
			float GetSteeringValue(int wheelIndex) override;
			void ApplyEngineForce(float force, int wheelIndex) override;
			void SetBrake(float brake, int wheelIndex) override;

			PARAMATRIX* GetWheelTransform(int wheelIndex, PARAMATRIX* pOut) override;
			void UpdateWheelTransform(int wheelIndex, bool interpolatedTransform = true) override;

			float GetCurrentSpeedKmHour() override { return m_currentVehicleSpeedKmHour; }
			PARAVECTOR3 GetForwardVector() override;

			void ResetSuspension() override;
			void SetCoordinateSystem(int rightIndex, int upIndex, int forwardIndex) override;
			bool GetWheelState(int wheelIndex, ParaPhysicsWheelState& outState) override;

			void StepVehicle(float dt);

			CJoltPhysicsWorld* m_pWorld = nullptr;
			JoltPhysicsActor* m_pChassisActor = nullptr;
			std::vector<JoltWheelRuntime> m_wheels;
			int m_indexRightAxis = 0;
			int m_indexUpAxis = 1;
			int m_indexForwardAxis = 2;
			float m_currentVehicleSpeedKmHour = 0.0f;
		};

		class CJoltBroadPhaseLayerInterface final : public JPH::BroadPhaseLayerInterface
		{
		public:
			JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }

			JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override
			{
				const uint32_t groupBits = ((uint32_t)inLayer) & 0xFFFFu;
				if ((groupBits & (1u << IParaPhysicsGroup::BLOCK)) != 0)
					return BroadPhaseLayers::TERRAIN_BLOCK;
				if (groupBits == (1u << IParaPhysicsGroup::STATIC))
					return BroadPhaseLayers::STATIC;
				return BroadPhaseLayers::DYNAMIC;
			}

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
			const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
			{
				switch ((JPH::BroadPhaseLayer::Type)inLayer)
				{
				case 0: return "STATIC";
				case 1: return "TERRAIN_BLOCK";
				default: return "DYNAMIC";
				}
			}
#endif
		};

		class CJoltObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
			{
				const uint32_t g1 = ((uint32_t)inObject1) & 0xFFFFu;
				const uint32_t m1 = (((uint32_t)inObject1) >> 16) & 0xFFFFu;
				const uint32_t g2 = ((uint32_t)inObject2) & 0xFFFFu;
				const uint32_t m2 = (((uint32_t)inObject2) >> 16) & 0xFFFFu;
				return ((g1 & m2) != 0u) && ((g2 & m1) != 0u);
			}
		};

		class CJoltObjectVsBroadPhaseLayerFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
			{
				const uint32_t mask1 = (((uint32_t)inLayer1) >> 16) & 0xFFFFu;
				if (inLayer2 == BroadPhaseLayers::TERRAIN_BLOCK)
					return (mask1 & (1u << IParaPhysicsGroup::BLOCK)) != 0u;
				return mask1 != 0u;
			}
		};

		class CJoltContactListener final : public JPH::ContactListener
		{
		public:
			explicit CJoltContactListener(CJoltPhysicsWorld* pWorld) : m_pWorld(pWorld) {}

			void ClearContacts();
			void RemoveContactsForActor(const IParaPhysicsActor* pActor);
			void CopyContacts(std::vector<ParaPhysicsContactPair>& outContacts, float minImpulse) const;
			void AddDisabledBodyPair(uint64_t key);
			void RemoveDisabledBodyPair(uint64_t key);
			void ClearDisabledBodyPairs();
			void RegisterTerrainBlockCell(uint64_t cellKey);
			void UnregisterTerrainBlockCell(uint64_t cellKey);
			void ClearTerrainBlockCells();

			JPH::ValidateResult OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2, JPH::RVec3Arg inBaseOffset, const JPH::CollideShapeResult& inCollisionResult) override;
			void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings) override;
			void OnContactPersisted(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings) override;

		private:
			void RecordManifold(const JPH::Body& inBody1, const JPH::Body& inBody2, const JPH::ContactManifold& inManifold, JPH::ContactSettings& ioSettings);

			CJoltPhysicsWorld* m_pWorld = nullptr;
			mutable std::mutex m_mutex;
			std::vector<ParaPhysicsContactPair> m_contacts;
			std::unordered_set<uint64_t> m_disabledPairs;
			std::unordered_map<uint64_t, uint32_t> m_terrainBlockCells;
		};

		class CJoltPhysicsWorld final : public IParaPhysics, public JPH::PhysicsStepListener
		{
		public:
			CJoltPhysicsWorld();
			~CJoltPhysicsWorld() override;

			bool InitPhysics() override;
			bool StepSimulation(float fDeltaTime) override;
			bool ExitPhysics() override;
			void Release() override;

			IParaPhysicsShape* CreateTriangleMeshShape(const ParaPhysicsTriangleMeshDesc& meshDesc) override;
			IParaPhysicsShape* CreateSimpleShape(const ParaPhysicsSimpleShapeDesc& shapeDesc) override;
			IParaPhysicsShape* CreateCompoundShape(const ParaPhysicsCompoundChildDesc* children, int childCount) override;
			IParaPhysicsShape* CreateConvexHullShape(const PARAVECTOR3* points, int numPoints, const PARAVECTOR3& scale) override;
			void ReleaseShape(IParaPhysicsShape* pShape) override;

			IParaPhysicsActor* CreateActor(const ParaPhysicsActorDesc& actorDesc) override;
			void ReleaseActor(IParaPhysicsActor* pActor) override;

			IParaPhysicsActor* RaycastClosestShape(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange) override;
			IParaPhysicsActor* RaycastClosestShapeEx(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange, bool includeBlockGroup) override;
			int GetActiveContacts(std::vector<ParaPhysicsContactPair>& outContacts, float minImpulse = 0.0f) override;

			IParaPhysicsConstraint* CreateConstraint(const ParaPhysicsConstraintDesc& constraintDesc) override;
			void ReleaseConstraint(IParaPhysicsConstraint* pConstraint) override;

			IParaPhysicsVehicle* CreateVehicle(IParaPhysicsActor* pChassisActor) override;
			void ReleaseVehicle(IParaPhysicsVehicle* pVehicle) override;

			void SetDebugDrawer(IParaDebugDraw* debugDrawer) override { m_pDebugDrawer = debugDrawer; }
			IParaDebugDraw* GetDebugDrawer() override { return m_pDebugDrawer; }
			void DebugDrawObject(const PARAVECTOR3& vOrigin, const PARAMATRIX3x3& vRotation, const IParaPhysicsShape* pShape, const PARAVECTOR3& color) override;
			void DebugDrawWorld() override;
			void SetDebugDrawMode(int debugMode) override { m_debugDrawMode = debugMode; }
			int GetDebugDrawMode() override { return m_debugDrawMode; }

			void SetSubstepCallback(ParaPhysicsSubstepCallback pCallback, void* pUserData) override;
			const char* GetBackendName() const override { return "jolt"; }

			void BeginBatchActors() override;
			void EndBatchActors() override;

			// JPH::PhysicsStepListener
			void OnStep(const JPH::PhysicsStepListenerContext& inContext) override;

			JPH::PhysicsSystem* GetPhysicsSystem() { return m_physicsSystem; }
			JPH::BodyInterface& GetBodyInterface() { return m_physicsSystem->GetBodyInterface(); }

		private:
			void FlushPendingStaticBatch();

			JPH::TempAllocatorImpl* m_tempAllocator = nullptr;
			JPH::JobSystem* m_jobSystem = nullptr;
			JPH::PhysicsSystem* m_physicsSystem = nullptr;

			CJoltBroadPhaseLayerInterface m_broadPhaseLayerInterface;
			CJoltObjectVsBroadPhaseLayerFilter m_objectVsBroadPhaseFilter;
			CJoltObjectLayerPairFilter m_objectLayerPairFilter;
			CJoltContactListener m_contactListener;

			IParaPhysicsShape_Array_Type m_collisionShapes;
			IParaPhysicsActor_Map_Type m_actors;
			std::set<JoltPhysicsActor*> m_customStepActors;
			std::set<JoltPhysicsActor*> m_kinematicActors;
			IParaPhysicsConstraint_Set_Type m_constraints;
			IParaPhysicsVehicle_Set_Type m_vehicles;

			int m_batchDepth = 0;
			std::vector<JPH::BodyID> m_pendingStaticAddBatch;

			IParaDebugDraw* m_pDebugDrawer = nullptr;
			int m_debugDrawMode = 0;
			bool m_exit = true;
			bool m_bInvertFaceWinding = false;

			ParaPhysicsSubstepCallback m_pSubstepCallback = nullptr;
			void* m_pSubstepUserData = nullptr;
			float m_fAccumulator = 0.0f;

			friend struct JoltPhysicsActor;
		};
	}
}
