#pragma once
#include "PEtypes.h"
#include <set>
#include <list>
#include <vector>
#include <string>

namespace ParaEngine
{
	class IParaDebugDraw;

	enum PhysicsDebugDrawModes
	{
		PDDM_NoDebug=0,
		PDDM_DrawWireframe = 1,
		PDDM_DrawAabb=2,
		PDDM_DrawFeaturesText=4,
		PDDM_DrawContactPoints=8,
		PDDM_NoDeactivation=16,
		PDDM_NoHelpText = 32,
		PDDM_DrawText=64,
		PDDM_ProfileTimings = 128,
		PDDM_EnableSatComparison = 256,
		PDDM_DisableBulletLCP = 512,
		PDDM_EnableCCD = 1024,
		PDDM_DrawConstraints = (1 << 11),
		PDDM_DrawConstraintLimits = (1 << 12),
		PDDM_FastWireframe = (1<<13),
		PDDM_MAX_DEBUG_DRAW_MODE
	};

	/** Create descriptor for triangle mesh shape. so that we can create it.
	*/
	struct ParaPhysicsTriangleMeshDesc
	{
		DWORD m_numVertices;
		DWORD m_numTriangles;
		DWORD m_pointStrideBytes;
		DWORD m_triangleStrideBytes;
		void* m_points;
		void* m_triangles;
		DWORD m_flags;
	};

	struct ParaPhysicsSimpleShapeDesc
	{
		std::string m_shape;
		float m_halfWidth;     // box.x  sphere.r  capsule.r  cylinder.x
		float m_halfHeight;    // box.y	 sphere.r  capsule.h(胶囊圆柱高, 含半球高)  cylinder.y
		float m_halfLength;    // box.z  sphere.r  capsule.r  cylinder.z
	};

	/** Child shape descriptor for compound collision shapes (e.g. concave BMax models). */
	struct ParaPhysicsCompoundChildDesc
	{
		ParaPhysicsCompoundChildDesc()
			: m_shape("box")
		{
			m_halfExtents = PARAVECTOR3(0.5f, 0.5f, 0.5f);
			m_localOrigin = PARAVECTOR3(0.f, 0.f, 0.f);
			m_localRotation = PARAMATRIX3x3();
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					m_localRotation.m[r][c] = (r == c) ? 1.f : 0.f;
		}
		std::string m_shape;
		PARAVECTOR3 m_halfExtents;
		PARAVECTOR3 m_localOrigin;
		PARAMATRIX3x3 m_localRotation;
	};

	struct IParaPhysicsShape;
	struct IParaPhysicsActor;

	/** Contact pair reported by physics world after simulation step. */
	struct ParaPhysicsContactPair
	{
		IParaPhysicsActor* m_pActorA;
		IParaPhysicsActor* m_pActorB;
		PARAVECTOR3 m_hitPointWorld;
		PARAVECTOR3 m_hitNormalWorld;
		float m_appliedImpulse;
	};

	/** it is represent a shape that can be used to create various actors in the scene. */
	struct IParaPhysicsShape
	{
		IParaPhysicsShape()
		{
			m_pUserData = NULL;
		}
		virtual ~IParaPhysicsShape() {}

		/// get user data associated with the shape
		virtual void* GetUserData() { return m_pUserData; }
		virtual void SetUserData(void* pData) { m_pUserData = pData; }
		
		/// return pointer to the low level physics engine shape object. 
		virtual void* get() = 0;
		virtual void Release() = 0;

		void* m_pUserData;
	};

	// 物理模型分组
	enum IParaPhysicsGroup
	{
		// default dynamic objects
		DEFAULT = 0,
		// like static mesh
		STATIC = 1,
		// usually the main biped player character
		KINEMATIC = 2,
		// the global block  engine
		BLOCK = 15,
	};

	/** Create descriptor for a physics actor. so that we can create it.
	*/
	struct ParaPhysicsActorDesc
	{
		ParaPhysicsActorDesc() : m_mass(0.f), m_group(1), m_mask(-1), m_pShape(NULL)
		{
			m_origin = PARAVECTOR3(0.f, 0.f, 0.f);
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					m_rotation.m[r][c] = (r == c) ? 1.f : 0.f;
		}
		///Storage for the translation
		PARAVECTOR3 m_origin;

		///Storage for the rotation
		PARAMATRIX3x3 m_rotation;

		/// if mass is zero, it is a static mesh. 
		float m_mass;

		/// group id
		short m_group;

		/// collision mask id, -1 to collide with all meshes. specify (-1 ^ m_group) to exclude collision of the same type. 
		short m_mask;

		/// the collision shape of the actor. it should be the pointer returned by one of the CreateXXXShape() functions. 
		IParaPhysicsShape* m_pShape;
	};

	/** it is represent a shape that can be used to create various actors in the scene. */
	struct IParaPhysicsActor
	{
		IParaPhysicsActor() 
		{
			m_pUserData = NULL;
		}
		virtual ~IParaPhysicsActor() 
		{
		}
		/// get user data associated with the shape
		virtual void* GetUserData() { return m_pUserData; }
		virtual void SetUserData(void* pData) { m_pUserData = pData; }

		// 设置获取物理矩阵
		virtual PARAMATRIX* GetWorldTransform(PARAMATRIX* pOut) { return pOut; }
		virtual void SetWorldTransform(const PARAMATRIX* pMatrix) {}

		/// return pointer to the low level physics engine shape object. 
		virtual void* get() = 0;
		virtual void Release() = 0;
		virtual void ApplyCentralImpulse(const PARAVECTOR3& impulse) {}
		virtual void ApplyCentralForce(const PARAVECTOR3& force) {}
		virtual void ApplyForce(const PARAVECTOR3& force, const PARAVECTOR3& relPos) {}
		virtual void ApplyImpulse(const PARAVECTOR3& impulse, const PARAVECTOR3& relPos) {}
		virtual void ApplyTorque(const PARAVECTOR3& torque) {}
		virtual void ApplyTorqueImpulse(const PARAVECTOR3& torqueImpulse) {}
		virtual void ClearForces() {}
		virtual void SetKinematic(bool bKinematic) {}
		virtual PARAVECTOR3 GetOrigin() { return PARAVECTOR3(); }

		virtual void Activate() = 0;
		virtual bool IsActive() = 0;
		virtual bool IsStaticObject() = 0;
		virtual bool IsKinematicObject() = 0;
		virtual bool IsStaticOrKinematicObject() = 0;
		
		virtual float GetMass() = 0;
		virtual void SetMass(float mass) = 0;
		virtual PARAVECTOR3 GetLocalInertia() = 0;
		virtual void SetLocalInertia(const PARAVECTOR3& inertia) = 0;
		virtual PARAVECTOR3 GetGravity() = 0;
		virtual void SetGravity(const PARAVECTOR3& gravity) = 0;
		virtual float GetLinearDamping() = 0;
		virtual void SetLinearDamping(float damping) = 0;
		virtual float GetAngularDamping() = 0;
		virtual void SetAngularDamping(float damping) = 0;
		virtual PARAVECTOR3 GetLinearFactor() = 0;
		virtual void SetAngularFactor(const PARAVECTOR3& factor) = 0;
		virtual PARAVECTOR3 GetAngularFactor() = 0;
		virtual void SetLinearFactor(const PARAVECTOR3& factor) = 0;
		virtual PARAVECTOR3 GetLinearVelocity() = 0;
		virtual void SetLinearVelocity(const PARAVECTOR3& velocity) = 0;
		virtual PARAVECTOR3 GetAngularVelocity() = 0;
		virtual void SetAngularVelocity(const PARAVECTOR3& velocity) = 0;
		virtual int GetFlags() = 0;
		virtual void SetFlags(int flags) = 0;
		virtual int GetActivationState() = 0;
		virtual void SetActivationState(int state) = 0;
		virtual float GetDeactivationTime() = 0;
		virtual void SetDeactivationTime(float time) = 0;
		virtual float GetRestitution() = 0;
		virtual void SetRestitution(float restitution) = 0;
		virtual float GetFriction() = 0;
		virtual void SetFriction(float friction) = 0; 
		virtual float GetRollingFriction() = 0;
		virtual void SetRollingFriction(float friction) = 0; 
		virtual float GetSpinningFriction() = 0;
		virtual void SetSpinningFriction(float friction) = 0;
		virtual float GetContactStiffness() = 0;
		virtual void SetContactStiffness(float stiffness) = 0;
		virtual float GetContactDamping() = 0;
		virtual void SetContactDamping(float damping) = 0;
		virtual int GetIslandTag() = 0;
		virtual void SetIslandTag(int flags) = 0;
		virtual int GetCompanionId() = 0;
		virtual void SetCompanionId(int id) = 0;
		virtual float GetHitFraction() = 0;
		virtual void SetHitFraction(float fraction) = 0;
		virtual int GetCollisionFlags() = 0;
		virtual void SetCollisionFlags(int flags) = 0;
		virtual float GetCcdSweptSphereRadius() = 0;
		virtual void SetCcdSweptSphereRadius(float radius) = 0;
		virtual float GetCcdMotionThreshold() = 0;
		virtual void SetCcdMotionThreshold(float threshold) = 0;

		/** Change collision filtering of a live actor.
		* @param group: group index (0..15). The broadphase group bit is (1 << group).
		* @param mask: bitwise mask of group bits this actor collides with (-1 = all). */
		virtual void SetCollisionFilter(short group, short mask) {}
		virtual short GetCollisionGroup() { return 0; }
		virtual short GetCollisionMask() { return -1; }
		/** Get world-space axis aligned bounding box of the actor's collision shape. */
		virtual bool GetAabb(PARAVECTOR3& vMin, PARAVECTOR3& vMax) { return false; }

		void* m_pUserData;
	};

	struct RayCastHitResult
	{
		float m_fDistance;
		PARAVECTOR3 m_vHitPointWorld;
		PARAVECTOR3 m_vHitNormalWorld;
	};

	/** Constraint/Joint types supported by the physics engine */
	enum ParaPhysicsConstraintType
	{
		ConstraintType_PointToPoint = 0,  // Ball-and-socket joint
		ConstraintType_Hinge = 1,          // Hinge joint (rotating door)
		ConstraintType_Slider = 2,         // Slider joint (linear motion)
		ConstraintType_ConeTwist = 3,      // Cone twist (ragdoll joints)
		ConstraintType_Generic6Dof = 4,    // 6 degrees of freedom
		ConstraintType_Fixed = 5,          // Fixed joint (welding)
		ConstraintType_Spring = 6,         // 6DoF Spring joint (bouncy/damped linear or angular spring)
	};

	/** Descriptor for creating physics constraints/joints */
	struct ParaPhysicsConstraintDesc
	{
		ParaPhysicsConstraintDesc() : m_type(ConstraintType_Hinge), m_pActorA(nullptr), m_pActorB(nullptr),
			m_pivotInA(0.0f, 0.0f, 0.0f), m_axisInA(0.0f, 1.0f, 0.0f),
			m_pivotInB(0.0f, 0.0f, 0.0f), m_axisInB(0.0f, 1.0f, 0.0f),
			m_disableCollisionsBetweenBodies(true), m_breakingThreshold(-1.0f),
			m_lowLimit(0.0f), m_highLimit(0.0f), m_softness(0.9f), m_biasFactor(0.3f), m_relaxationFactor(1.0f),
			m_enableMotor(false), m_motorTargetVelocity(0.0f), m_maxMotorImpulse(0.0f),
			m_springStiffness(50.0f), m_springDamping(0.5f) {}

		ParaPhysicsConstraintType m_type;
		IParaPhysicsActor* m_pActorA;       // First body (required)
		IParaPhysicsActor* m_pActorB;       // Second body (optional, nullptr for world constraint)
		
		// Pivot point and axis in local space of body A
		PARAVECTOR3 m_pivotInA;
		PARAVECTOR3 m_axisInA;
		
		// Pivot point and axis in local space of body B (or world space if B is nullptr)
		PARAVECTOR3 m_pivotInB;
		PARAVECTOR3 m_axisInB;

		bool m_disableCollisionsBetweenBodies;
		float m_breakingThreshold;  // -1 means unbreakable

		// For hinge/slider joints
		float m_lowLimit;           // Lower angular/linear limit
		float m_highLimit;          // Upper angular/linear limit
		float m_softness;
		float m_biasFactor;
		float m_relaxationFactor;

		// Motor settings
		bool m_enableMotor;
		float m_motorTargetVelocity;
		float m_maxMotorImpulse;

		// Spring settings (for ConstraintType_Spring)
		float m_springStiffness;
		float m_springDamping;
	};

	/** Interface for physics constraints/joints */
	struct IParaPhysicsConstraint
	{
		IParaPhysicsConstraint() : m_pUserData(nullptr) {}
		virtual ~IParaPhysicsConstraint() {}

		virtual void* GetUserData() { return m_pUserData; }
		virtual void SetUserData(void* pData) { m_pUserData = pData; }

		virtual void* get() = 0;
		virtual void Release() = 0;

		virtual ParaPhysicsConstraintType GetType() = 0;
		virtual bool IsEnabled() = 0;
		virtual void SetEnabled(bool enabled) = 0;
		virtual float GetBreakingThreshold() = 0;
		virtual void SetBreakingThreshold(float threshold) = 0;

		// Get the actors connected by this constraint
		virtual IParaPhysicsActor* GetActorA() = 0;
		virtual IParaPhysicsActor* GetActorB() = 0;

		// Hinge-specific methods
		virtual float GetHingeAngle() { return 0.0f; }
		virtual void SetHingeLimit(float low, float high, float softness = 0.9f, float biasFactor = 0.3f, float relaxationFactor = 1.0f) {}
		virtual void EnableHingeMotor(bool enable, float targetVelocity, float maxImpulse) {}

		// Slider-specific methods
		virtual float GetSliderPosition() { return 0.0f; }
		virtual void SetSliderLimit(float lowerLimit, float upperLimit) {}
		virtual void EnableSliderMotor(bool enable, float targetVelocity, float maxForce) {}

		// Spring-specific methods (axis 0..2 linear XYZ, 3..5 angular XYZ)
		virtual void SetSpringParams(int axis, bool enable, float stiffness, float damping, float equilibriumPoint = 0.0f, bool useCurrentEquilibrium = false) {}
		virtual void SetLinearLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper) {}
		virtual void SetAngularLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper) {}

		// ConeTwist-specific limits (radians)
		virtual void SetConeTwistLimit(float swingSpan1, float swingSpan2, float twistSpan, float softness = 1.0f, float biasFactor = 0.3f, float relaxationFactor = 1.0f) {}
		// 6DoF / Spring limit queries. Return false if the constraint type does not support them.
		virtual bool GetLinearLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper) { return false; }
		virtual bool GetAngularLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper) { return false; }

		void* m_pUserData;
	};

	/** Descriptor for vehicle wheel */
	struct ParaPhysicsWheelDesc
	{
		ParaPhysicsWheelDesc() : m_connectionPoint(0.0f, 0.0f, 0.0f), m_wheelDirection(0.0f, -1.0f, 0.0f), m_wheelAxle(-1.0f, 0.0f, 0.0f),
			m_wheelRadius(0.5f), m_wheelWidth(0.2f), m_suspensionRestLength(0.3f),
			m_suspensionStiffness(20.0f), m_wheelsDampingCompression(4.4f), m_wheelsDampingRelaxation(2.3f),
			m_frictionSlip(1000.0f), m_rollInfluence(0.1f), m_maxSuspensionTravelCm(500.0f), m_maxSuspensionForce(6000.0f),
			m_isFrontWheel(false) {}

		PARAVECTOR3 m_connectionPoint;      // Where the wheel connects to chassis in local space
		PARAVECTOR3 m_wheelDirection;       // Usually (0, -1, 0)
		PARAVECTOR3 m_wheelAxle;            // Usually (-1, 0, 0) or (0, 0, 1)

		float m_wheelRadius;
		float m_wheelWidth;
		float m_suspensionRestLength;
		float m_suspensionStiffness;
		float m_wheelsDampingCompression;
		float m_wheelsDampingRelaxation;
		float m_frictionSlip;
		float m_rollInfluence;
		float m_maxSuspensionTravelCm;
		float m_maxSuspensionForce;
		bool m_isFrontWheel;
		float m_wheelInertia = 0.0f; // kg m^2, zero selects the vehicle mass estimate (Jolt)
	};

	/** Runtime state of an individual raycast vehicle wheel */
	struct ParaPhysicsWheelState
	{
		bool m_isInContact = false;
		float m_suspensionLength = 0.0f;
		float m_rotation = 0.0f;
		float m_deltaRotation = 0.0f;
		float m_steering = 0.0f;
		PARAVECTOR3 m_centerWorld = PARAVECTOR3(0.0f, 0.0f, 0.0f);
		PARAVECTOR3 m_hitPointWorld = PARAVECTOR3(0.0f, 0.0f, 0.0f);
		PARAVECTOR3 m_hitNormalWorld = PARAVECTOR3(0.0f, 1.0f, 0.0f);
		// Optional wheel dynamics. Zero inertia means unavailable.
		float m_inertia = 0.0f;
		float m_angularVelocity = 0.0f; // rad/s
		float m_driveTorque = 0.0f; // N m at this wheel
		float m_slipRatio = 0.0f; // signed longitudinal slip, zero off ground
	};

	/** Interface for ray cast vehicle */
	struct IParaPhysicsVehicle
	{
		IParaPhysicsVehicle() : m_pUserData(nullptr) {}
		virtual ~IParaPhysicsVehicle() {}

		virtual void* GetUserData() { return m_pUserData; }
		virtual void SetUserData(void* pData) { m_pUserData = pData; }

		virtual void* get() = 0;
		virtual void Release() = 0;

		// Get the chassis actor this vehicle is attached to
		virtual IParaPhysicsActor* GetChassisActor() = 0;

		virtual int AddWheel(const ParaPhysicsWheelDesc& wheelDesc) = 0;
		virtual int GetNumWheels() = 0;

		virtual void SetSteeringValue(float steering, int wheelIndex) = 0;
		virtual float GetSteeringValue(int wheelIndex) = 0;
		virtual void ApplyEngineForce(float force, int wheelIndex) = 0;
		virtual void SetBrake(float brake, int wheelIndex) = 0;

		virtual PARAMATRIX* GetWheelTransform(int wheelIndex, PARAMATRIX* pOut) = 0;
		virtual void UpdateWheelTransform(int wheelIndex, bool interpolatedTransform = true) = 0;
		
		virtual float GetCurrentSpeedKmHour() = 0;
		virtual PARAVECTOR3 GetForwardVector() = 0;
		
		virtual void ResetSuspension() = 0;

		virtual void SetCoordinateSystem(int rightIndex, int upIndex, int forwardIndex) {}
		virtual bool GetWheelState(int wheelIndex, ParaPhysicsWheelState& outState) { return false; }

		void* m_pUserData;
	};

	/** Callback invoked before each fixed physics substep.
	* @param pUserData: user data passed to SetSubstepCallback
	* @param fFixedTimeStep: substep duration in seconds (usually 1/60)
	* @param fTimeOffsetFromStepEnd: (<= 0) time of the END of this substep relative to the end of the
	*   current StepSimulation() call, i.e. the substep ends at (frameEndTime + fTimeOffsetFromStepEnd).
	* @param nSubstepIndex, nSubstepCount: zero-based index and number of substeps in this StepSimulation() call.
	*/
	typedef void (*ParaPhysicsSubstepCallback)(void* pUserData, float fFixedTimeStep, float fTimeOffsetFromStepEnd, int nSubstepIndex, int nSubstepCount);

	/** ParaPhysics core interface. 
	*/
	class IParaPhysics
	{
	public:
		/** create and initialize all physics lib and create the default scene(world) */
		virtual bool InitPhysics() = 0;

		/** step simulation 
		* @param fDeltaTime: in seconds. 
		*/
		virtual bool StepSimulation(float fDeltaTime) = 0;

		/** cleanup all physics entities. 
		*/
		virtual bool ExitPhysics() = 0;

		/** all this to unload the IPhysics. Pointer to this class will be invalid after the call
		*/
		virtual void Release() = 0;

		/** create a triangle shape.
		* @return: the triangle shape pointer is returned. 
		*/
		virtual IParaPhysicsShape* CreateTriangleMeshShape(const ParaPhysicsTriangleMeshDesc& meshDesc) = 0;

		virtual IParaPhysicsShape* CreateSimpleShape(const ParaPhysicsSimpleShapeDesc& shapeDesc) { return NULL; }

		/** Create a compound collision shape composed of multiple primitive child shapes. */
		virtual IParaPhysicsShape* CreateCompoundShape(const ParaPhysicsCompoundChildDesc* children, int childCount) { return NULL; }

		/** Create a convex hull shape from point cloud vertices. */
		virtual IParaPhysicsShape* CreateConvexHullShape(const PARAVECTOR3* points, int numPoints, const PARAVECTOR3& scale) { return NULL; }

		/** release a physics shape */
		virtual void ReleaseShape(IParaPhysicsShape *pShape) = 0;

		/** create an physics actor(rigid body) in the current world.*/
		virtual IParaPhysicsActor* CreateActor(const ParaPhysicsActorDesc& meshDesc) = 0;

		/** release a physics actor */
		virtual void ReleaseActor(IParaPhysicsActor* pActor) = 0;

		/** ray cast a given group. */
		virtual IParaPhysicsActor* RaycastClosestShape(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange) = 0;

		/** ray cast with explicit control over whether terrain block group is included. */
		virtual IParaPhysicsActor* RaycastClosestShapeEx(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange, bool includeBlockGroup)
		{
			return RaycastClosestShape(vOrigin, vDirection, dwType, hit, dwGroupMask, fSensorRange);
		}

		/** Collect active contact pairs from the narrowphase dispatcher after StepSimulation. */
		virtual int GetActiveContacts(std::vector<ParaPhysicsContactPair>& outContacts, float minImpulse = 0.0f) { return 0; }

		//////////////////////////////////////////////////////////////////////////
		// Constraint/Joint APIs
		//////////////////////////////////////////////////////////////////////////

		/** Create a constraint/joint between two actors */
		virtual IParaPhysicsConstraint* CreateConstraint(const ParaPhysicsConstraintDesc& constraintDesc) { return nullptr; }

		/** Release a constraint */
		virtual void ReleaseConstraint(IParaPhysicsConstraint* pConstraint) {}

		//////////////////////////////////////////////////////////////////////////
		// Vehicle APIs  
		//////////////////////////////////////////////////////////////////////////

		/** Create a ray cast vehicle attached to a chassis rigid body */
		virtual IParaPhysicsVehicle* CreateVehicle(IParaPhysicsActor* pChassisActor) { return nullptr; }

		/** Release a vehicle */
		virtual void ReleaseVehicle(IParaPhysicsVehicle* pVehicle) {}

		/** set the debug draw object for debugging physics world. */
		virtual void	SetDebugDrawer(IParaDebugDraw*	debugDrawer) = 0;
		
		/** Get the debug draw object for debugging physics world. */
		virtual IParaDebugDraw*	GetDebugDrawer() = 0;

		/** draw a given object. */
		virtual void DebugDrawObject(const PARAVECTOR3& vOrigin, const PARAMATRIX3x3& vRotation, const IParaPhysicsShape* pShape, const PARAVECTOR3& color) = 0;

		/** draw the entire physics debug world.*/
		virtual void DebugDrawWorld() = 0;

		/** bitwise of PhysicsDebugDrawModes */
		virtual void	SetDebugDrawMode(int debugMode) = 0;

		/** bitwise of PhysicsDebugDrawModes */
		virtual int		GetDebugDrawMode() = 0;

		/** Register a callback that is invoked before every internal fixed substep (Bullet pre-tick).
		* Pass nullptr to unregister. Physics engines that do not substep may ignore this. */
		virtual void SetSubstepCallback(ParaPhysicsSubstepCallback pCallback, void* pUserData) {}

		/** Short backend identifier, e.g. "bt", "jolt", or "null". */
		virtual const char* GetBackendName() const { return "bt"; }

		/** Optional batch bracket around bulk static actor creation/removal (e.g. Jolt broadphase quadtree batching). */
		virtual void BeginBatchActors() {}
		virtual void EndBatchActors() {}
	};

	typedef std::set<IParaPhysicsActor*> IParaPhysicsActor_Map_Type;
	typedef std::set<IParaPhysicsShape*> IParaPhysicsShape_Array_Type;
	typedef std::set<IParaPhysicsConstraint*> IParaPhysicsConstraint_Set_Type;
	typedef std::set<IParaPhysicsVehicle*> IParaPhysicsVehicle_Set_Type;
}