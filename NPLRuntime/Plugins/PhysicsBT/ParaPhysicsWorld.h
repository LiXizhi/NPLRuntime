#pragma once

#include "btBulletCollisionCommon.h"
#include "btBulletDynamicsCommon.h"
#include "BulletDynamics/Vehicle/btRaycastVehicle.h"
#include "IParaPhysics.h"
#include "PhysicsDebugDraw.h"

#include <set>
#include <list>

#define CONVERT_BTVECTOR3(x) *((btVector3*)&(x))

#define CONVERT_PARAVECTOR3(x) *((PARAVECTOR3*)&(x))



/**
NxScene <--------> m_dynamicsWorld, m_collisionWorld
NxTriangleMeshDesc  <--------> btCollisionShape
NxActor  <--------> btRigidBody
*/
namespace ParaEngine
{
	class CParaPhysicsWorld;

	/** it is represent a shape that can be used to create various actors in the scene. */
	struct BulletPhysicsShape : public IParaPhysicsShape
	{
		BulletPhysicsShape();
		~BulletPhysicsShape();

		virtual void* get() {return m_pShape;};
		virtual void Release();

		/// pointer to the low level physics engine shape object. 
		btCollisionShape* m_pShape;
		btTriangleIndexVertexArray* m_indexVertexArrays;
		int32* m_triangleIndices;
		btScalar* m_vertices;
	};

	struct BulletSimpleShape : public IParaPhysicsShape
	{
		BulletSimpleShape(): m_pShape(NULL) {}
		~BulletSimpleShape() { SAFE_DELETE(m_pShape); }

		virtual void* get() {return m_pShape;};
		virtual void Release() { delete this; }

		btCollisionShape* m_pShape;
	};

	struct BulletCompoundShape : public IParaPhysicsShape
	{
		BulletCompoundShape() : m_pShape(NULL) {}
		~BulletCompoundShape()
		{
			SAFE_DELETE(m_pShape);
			for (size_t i = 0; i < m_childShapes.size(); ++i)
			{
				SAFE_DELETE(m_childShapes[i]);
			}
			m_childShapes.clear();
		}

		virtual void* get() { return m_pShape; }
		virtual void Release() { delete this; }

		btCompoundShape* m_pShape;
		std::vector<btCollisionShape*> m_childShapes;
	};

	/** it is represent a shape that can be used to create various actors in the scene. */
	struct BulletPhysicsActor : public IParaPhysicsActor
	{
		BulletPhysicsActor(btRigidBody* pActor, CParaPhysicsWorld* pWorld = NULL, short group = 0, short mask = -1);
		~BulletPhysicsActor();

		// 设置获取物理矩阵  float[16]
		virtual PARAMATRIX* GetWorldTransform(PARAMATRIX* pOut);
		virtual void SetWorldTransform(const PARAMATRIX* pMatrix);

		virtual void* get() {return m_pActor;};
		virtual void Release();
		virtual void ApplyCentralImpulse(const PARAVECTOR3& impulse);
		virtual void ApplyCentralForce(const PARAVECTOR3& force) override;
		virtual void ApplyForce(const PARAVECTOR3& force, const PARAVECTOR3& relPos) override;
		virtual void ApplyImpulse(const PARAVECTOR3& impulse, const PARAVECTOR3& relPos) override;
		virtual void ApplyTorque(const PARAVECTOR3& torque) override;
		virtual void ApplyTorqueImpulse(const PARAVECTOR3& torqueImpulse) override;
		virtual void ClearForces() override;
		virtual void SetKinematic(bool bKinematic) override;
		virtual PARAVECTOR3 GetOrigin();

		virtual void Activate();
		virtual bool IsActive();
		virtual bool IsStaticObject();
		virtual bool IsKinematicObject();
		virtual bool IsStaticOrKinematicObject();
		
		virtual float GetMass();
		virtual void SetMass(float mass);
		virtual PARAVECTOR3 GetLocalInertia();
		virtual void SetLocalInertia(const PARAVECTOR3& inertia);
		virtual PARAVECTOR3 GetGravity();
		virtual void SetGravity(const PARAVECTOR3& gravity);
		virtual float GetLinearDamping();
		virtual void SetLinearDamping(float damping);
		virtual float GetAngularDamping();
		virtual void SetAngularDamping(float damping);
		virtual PARAVECTOR3 GetLinearFactor();
		virtual void SetAngularFactor(const PARAVECTOR3& factor);
		virtual PARAVECTOR3 GetAngularFactor();
		virtual void SetLinearFactor(const PARAVECTOR3& factor);
		virtual PARAVECTOR3 GetLinearVelocity();
		virtual void SetLinearVelocity(const PARAVECTOR3& velocity);
		virtual PARAVECTOR3 GetAngularVelocity();
		virtual void SetAngularVelocity(const PARAVECTOR3& velocity);
		virtual int GetFlags();
		virtual void SetFlags(int flags);
		virtual int GetActivationState();
		virtual void SetActivationState(int state);
		virtual float GetDeactivationTime();
		virtual void SetDeactivationTime(float time);
		virtual float GetRestitution();
		virtual void SetRestitution(float restitution);
		virtual float GetFriction();
		virtual void SetFriction(float friction); 
		virtual float GetRollingFriction();
		virtual void SetRollingFriction(float friction); 
		virtual float GetSpinningFriction();
		virtual void SetSpinningFriction(float friction);
		virtual float GetContactStiffness();
		virtual void SetContactStiffness(float stiffness);
		virtual float GetContactDamping();
		virtual void SetContactDamping(float damping);
		virtual int GetIslandTag();
		virtual void SetIslandTag(int flags);
		virtual int GetCompanionId();
		virtual void SetCompanionId(int id);
		virtual float GetHitFraction();
		virtual void SetHitFraction(float fraction);
		virtual int GetCollisionFlags();
		virtual void SetCollisionFlags(int flags);
		virtual float GetCcdSweptSphereRadius();
		virtual void SetCcdSweptSphereRadius(float radius);
		virtual float GetCcdMotionThreshold();
		virtual void SetCcdMotionThreshold(float threshold);
		virtual void SetCollisionFilter(short group, short mask) override;
		virtual short GetCollisionGroup() override { return m_group; }
		virtual short GetCollisionMask() override { return m_mask; }
		virtual bool GetAabb(PARAVECTOR3& vMin, PARAVECTOR3& vMax) override;
		
		btRigidBody* m_pActor;
		CParaPhysicsWorld* m_pWorld;
		short m_group;
		short m_mask;
	};

	/** Bullet physics constraint wrapper */
	struct BulletPhysicsConstraint : public IParaPhysicsConstraint
	{
		BulletPhysicsConstraint(btTypedConstraint* pConstraint, ParaPhysicsConstraintType type, 
			IParaPhysicsActor* pActorA, IParaPhysicsActor* pActorB);
		~BulletPhysicsConstraint();

		virtual void* get() override { return m_pConstraint; }
		virtual void Release() override;

		virtual ParaPhysicsConstraintType GetType() override { return m_type; }
		virtual bool IsEnabled() override;
		virtual void SetEnabled(bool enabled) override;
		virtual float GetBreakingThreshold() override;
		virtual void SetBreakingThreshold(float threshold) override;

		// Get connected actors
		virtual IParaPhysicsActor* GetActorA() override { return m_pActorA; }
		virtual IParaPhysicsActor* GetActorB() override { return m_pActorB; }

		// Hinge-specific
		virtual float GetHingeAngle() override;
		virtual void SetHingeLimit(float low, float high, float softness = 0.9f, float biasFactor = 0.3f, float relaxationFactor = 1.0f) override;
		virtual void EnableHingeMotor(bool enable, float targetVelocity, float maxImpulse) override;

		// Slider-specific  
		virtual float GetSliderPosition() override;
		virtual void SetSliderLimit(float lowerLimit, float upperLimit) override;
		virtual void EnableSliderMotor(bool enable, float targetVelocity, float maxForce) override;

		// Spring / 6DoF specific
		virtual void SetSpringParams(int axis, bool enable, float stiffness, float damping, float equilibriumPoint = 0.0f, bool useCurrentEquilibrium = false) override;
		virtual void SetLinearLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper) override;
		virtual void SetAngularLimits3D(const PARAVECTOR3& lower, const PARAVECTOR3& upper) override;
		virtual void SetConeTwistLimit(float swingSpan1, float swingSpan2, float twistSpan, float softness = 1.0f, float biasFactor = 0.3f, float relaxationFactor = 1.0f) override;
		virtual bool GetLinearLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper) override;
		virtual bool GetAngularLimits3D(PARAVECTOR3& lower, PARAVECTOR3& upper) override;

		btTypedConstraint* m_pConstraint;
		ParaPhysicsConstraintType m_type;
		IParaPhysicsActor* m_pActorA;
		IParaPhysicsActor* m_pActorB;
	};

	/** Bullet raycast vehicle wrapper */
	struct BulletPhysicsVehicle : public IParaPhysicsVehicle
	{
		BulletPhysicsVehicle(btRaycastVehicle* pVehicle, btVehicleRaycaster* pRaycaster, IParaPhysicsActor* pChassisActor);
		~BulletPhysicsVehicle();

		virtual void* get() override { return m_pVehicle; }
		virtual void Release() override;

		// Get chassis actor
		virtual IParaPhysicsActor* GetChassisActor() override { return m_pChassisActor; }

		virtual int AddWheel(const ParaPhysicsWheelDesc& wheelDesc) override;
		virtual int GetNumWheels() override;

		virtual void SetSteeringValue(float steering, int wheelIndex) override;
		virtual float GetSteeringValue(int wheelIndex) override;
		virtual void ApplyEngineForce(float force, int wheelIndex) override;
		virtual void SetBrake(float brake, int wheelIndex) override;

		virtual PARAMATRIX* GetWheelTransform(int wheelIndex, PARAMATRIX* pOut) override;
		virtual void UpdateWheelTransform(int wheelIndex, bool interpolatedTransform = true) override;

		virtual float GetCurrentSpeedKmHour() override;
		virtual PARAVECTOR3 GetForwardVector() override;

		virtual void ResetSuspension() override;
		virtual void SetCoordinateSystem(int rightIndex, int upIndex, int forwardIndex) override;
		virtual bool GetWheelState(int wheelIndex, ParaPhysicsWheelState& outState) override;

		btRaycastVehicle* m_pVehicle;
		btVehicleRaycaster* m_pRaycaster;
		btRaycastVehicle::btVehicleTuning m_tuning;
		IParaPhysicsActor* m_pChassisActor;
	};

	using namespace std;

	class CParaPhysicsWorld :public IParaPhysics
	{
	public:
		// typedef std::set<BulletPhysicsActor*> BulletPhysicsActor_Map_Type;
		// typedef std::set<BulletPhysicsShape*> BulletPhysicsShape_Array_Type;
		CParaPhysicsWorld();
		virtual ~CParaPhysicsWorld();

		/** create and initialize all physics lib and create the default scene(world) */
		virtual bool InitPhysics();

		/** step simulation 
		* @param fDeltaTime: in seconds. 
		*/
		virtual bool StepSimulation(float fDeltaTime);

		/** cleanup all physics entities. 
		*/
		virtual bool ExitPhysics();

		/** all this to unload the IPhysics. Pointer to this class will be invalid after the call
		*/
		virtual void Release();

		/** create a triangle shape.
		* @return: the triangle shape pointer is returned. 
		*/
		virtual IParaPhysicsShape* CreateTriangleMeshShape(const ParaPhysicsTriangleMeshDesc& meshDesc);
		virtual IParaPhysicsShape* CreateSimpleShape(const ParaPhysicsSimpleShapeDesc& shapeDesc);
		virtual IParaPhysicsShape* CreateCompoundShape(const ParaPhysicsCompoundChildDesc* children, int childCount) override;
		virtual IParaPhysicsShape* CreateConvexHullShape(const PARAVECTOR3* points, int numPoints, const PARAVECTOR3& scale) override;

		/** release a physics shape */
		virtual void ReleaseShape(IParaPhysicsShape* pShape);

		/** create an physics actor(rigid body) in the current world.*/
		virtual IParaPhysicsActor* CreateActor(const ParaPhysicsActorDesc& meshDesc);

		/** release a physics actor. */
		virtual void ReleaseActor(IParaPhysicsActor* pActor);
		

		/** ray cast a given group. */
		virtual IParaPhysicsActor* RaycastClosestShape(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange);
		virtual IParaPhysicsActor* RaycastClosestShapeEx(const PARAVECTOR3& vOrigin, const PARAVECTOR3& vDirection, DWORD dwType, RayCastHitResult& hit, short dwGroupMask, float fSensorRange, bool includeBlockGroup) override;
		virtual int GetActiveContacts(std::vector<ParaPhysicsContactPair>& outContacts, float minImpulse = 0.0f) override;

		//////////////////////////////////////////////////////////////////////////
		// Constraint/Joint APIs
		//////////////////////////////////////////////////////////////////////////

		/** Create a constraint/joint between two actors */
		virtual IParaPhysicsConstraint* CreateConstraint(const ParaPhysicsConstraintDesc& constraintDesc) override;

		/** Release a constraint */
		virtual void ReleaseConstraint(IParaPhysicsConstraint* pConstraint) override;

		//////////////////////////////////////////////////////////////////////////
		// Vehicle APIs
		//////////////////////////////////////////////////////////////////////////

		/** Create a ray cast vehicle attached to a chassis rigid body */
		virtual IParaPhysicsVehicle* CreateVehicle(IParaPhysicsActor* pChassisActor) override;

		/** Release a vehicle */
		virtual void ReleaseVehicle(IParaPhysicsVehicle* pVehicle) override;

		/** set the debug draw object for debugging physics world. */
		virtual void	SetDebugDrawer(IParaDebugDraw*	debugDrawer);

		/** Get the debug draw object for debugging physics world. */
		virtual IParaDebugDraw*	GetDebugDrawer();

		/** draw a given object. */
		virtual void DebugDrawObject(const PARAVECTOR3& vOrigin, const PARAMATRIX3x3& vRotation, const IParaPhysicsShape* pShape, const PARAVECTOR3& color);

		/** draw the entire physics debug world.*/
		virtual void DebugDrawWorld();

		/** bitwise of PhysicsDebugDrawModes */
		virtual void	SetDebugDrawMode(int debugMode);

		/** bitwise of PhysicsDebugDrawModes */
		virtual int		GetDebugDrawMode();

		/** register a pre-tick callback invoked before each fixed 1/60 substep. */
		virtual void SetSubstepCallback(ParaPhysicsSubstepCallback pCallback, void* pUserData) override;

		virtual const char* GetBackendName() const override { return "bt"; }

	public:
		/** get a pointer to physics scene object */
		virtual btDynamicsWorld* GetScene()
		{
			return m_dynamicsWorld;
		}

	protected:
		static void InternalPreTickCallback(btDynamicsWorld* world, btScalar timeStep);

		btBroadphaseInterface*	m_broadphase;
		btCollisionDispatcher*	m_dispatcher;
		btConstraintSolver*	m_solver;
		btDefaultCollisionConfiguration* m_collisionConfiguration;

		btDiscreteDynamicsWorld* m_dynamicsWorld;
		btCollisionWorld* m_collisionWorld;

		///keep the collision shapes, for deletion/cleanup
		IParaPhysicsShape_Array_Type	m_collisionShapes;

		// keep all actors
		IParaPhysicsActor_Map_Type m_actors;

		// keep all constraints
		IParaPhysicsConstraint_Set_Type m_constraints;

		// keep all vehicles
		IParaPhysicsVehicle_Set_Type m_vehicles;

		CPhysicsDebugDraw m_physics_debug_draw;
		bool m_bInvertFaceWinding;
		bool m_exit;

		// substep (pre-tick) callback state. m_fLocalTimeMirror mirrors btDiscreteDynamicsWorld::m_localTime
		ParaPhysicsSubstepCallback m_pSubstepCallback;
		void* m_pSubstepUserData;
		btScalar m_fLocalTimeMirror;
		btScalar m_fFixedTimeStep;
		btScalar m_fSubstepRemainder;
		int m_nSubstepIndex;
		int m_nSubstepCount;
	};

	class CParaContactResultCallback: public btCollisionWorld::ContactResultCallback
	{
	public:
		virtual	btScalar addSingleResult(btManifoldPoint& cp,	const btCollisionObjectWrapper* colObj0Wrap,int partId0,int index0,const btCollisionObjectWrapper* colObj1Wrap,int partId1,int index1)
		{
			const btCollisionObject* colObj0 = colObj0Wrap->getCollisionObject();
			const btCollisionObject* colObj1 = colObj1Wrap->getCollisionObject();
			m_colObj0List.push_back(colObj0);
			m_colObj1List.push_back(colObj1);
			return btScalar(0.f);
		}

		std::vector<const btCollisionObject*> m_colObj0List;
		std::vector<const btCollisionObject*> m_colObj1List;
	};
}