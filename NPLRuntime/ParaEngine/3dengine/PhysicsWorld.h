#pragma once
#include "IParaPhysics.h"

#include <list>
#include <unordered_map>
#include <string>
#include <vector>
#include <deque>
#include <set>
#include <map>

/** different physics engine has different winding order. */
// #define INVERT_PHYSICS_FACE_WINDING

namespace ParaEngine
{
	struct MeshEntity;
	struct ParaXEntity;
	class CShapeAABB;
	class BlockModel;
	class CBipedObject;

	class CPhysicsBlockShape
	{
	public:
		CPhysicsBlockShape(): m_shape(nullptr) {}
		~CPhysicsBlockShape() {  }

		static const char* GetStdCubeHash() { return "std_cube_hash"; }
		bool IsStdCube() { return m_hash == GetStdCubeHash(); }

		IParaPhysicsShape* m_shape; 
		std::string m_hash;
	};

	class CPhysicsBlock
	{
	public:
		CPhysicsBlock(uint64_t id, uint32_t key)
		{
			m_id = id;
			m_key = key;
			m_frameId = 0;
			m_actor = nullptr;
			m_world = nullptr;
		}
		
		~CPhysicsBlock() 
		{
			Unload();
		}

		uint64_t GetID() { return m_id; }

		void SetFrameId(uint32_t frameId) { m_frameId = frameId; }
		uint32_t GetFrameId() const { return m_frameId; }
		void SetKey(uint32_t key) { m_key = key; }
		uint32_t GetKey() { return m_key; }

		static uint64_t PackID(uint16_t bx, int16_t by, uint16_t bz)
		{
			return (uint64_t(uint16_t(by)) << 32) + (((uint64)bx) << 16)  + bz;
		}

		static void UnPackID(uint64_t id, uint16_t& bx, int16_t& by, uint16_t& bz)
		{	
			bz = (uint16_t)(id & 0xffff);
			bx = (uint16_t)((id >> 16) & 0xffff);
			by = (uint16_t)((id >> 32) & 0xffff);
		}

		std::shared_ptr<CPhysicsBlockShape> GetShape(BlockModel& model, IParaPhysics* world,
			std::unordered_map<uint32_t, uint16_t>* shapeIndexMap = nullptr,
			std::vector<std::shared_ptr<CPhysicsBlockShape>>* shapeList = nullptr);

		static std::unordered_map<uint32_t, uint16_t>* GetShapeIndexMap() 
		{
			static std::unordered_map<uint32_t, uint16_t> s_physics_block_shape_index_map;
			return &s_physics_block_shape_index_map;
		}

		static std::vector<std::shared_ptr<CPhysicsBlockShape>>* GetShapeList() 
		{
			static std::vector<std::shared_ptr<CPhysicsBlockShape>> s_physics_block_shape_list;
			return &s_physics_block_shape_list;
		}

		bool IsLoaded() { return m_actor != nullptr; }
		IParaPhysicsActor* GetActor() { return m_actor; }

		void Load(BlockModel& model, IParaPhysics* world,
			std::unordered_map<uint32_t, uint16_t>* shapeIndexMap = nullptr,
			std::vector<std::shared_ptr<CPhysicsBlockShape>>* shapeList = nullptr);
		void Unload();
	private:
		uint64_t m_id;   
		uint32_t m_key;
		IParaPhysicsActor* m_actor;  
		IParaPhysics* m_world;
		uint32_t m_frameId;
	};

	/**
	* The global physics scene (NxScene) and physics SDK is encapsulated in a member object of scene manager. 
	* It is called CPhysicsWorld. The environment simulator can retrieve the physics scene from this object. 
	* Other physics actor scene object can access this global physics objects via the scene manager.
	*/
	class CPhysicsWorld : public IAttributeFields
	{
	public:
		class TriangleMeshShape;
		typedef std::list<TriangleMeshShape*> TriangleMeshShape_Map_Type;

		struct SubMeshPhysicsShape
		{
		public:
			SubMeshPhysicsShape():m_nPhysicsGroup(0), m_pShape(NULL){};
			SubMeshPhysicsShape(IParaPhysicsShape* pShape, int nPhysicsGroup=0):m_nPhysicsGroup(nPhysicsGroup), m_pShape(pShape){};
			IParaPhysicsShape* m_pShape;
			int m_nPhysicsGroup;
		};
		/**
		* the triangle mesh shape.
		* since we need to create separate physics mesh with different scaling factors even for the same mesh model,
		* we will need the mesh entity plus the scaling vector to fully specify the mesh object
		*/
		class TriangleMeshShape
		{
		public:
			union {
				MeshEntity* m_pMeshEntity;	/// the mesh entity
				ParaXEntity* m_pParaXEntity;	/// the parax entity
			};
			
			Vector3 m_vScale;		/// the scaling factor
			std::vector<SubMeshPhysicsShape> m_pShapes;
		
			TriangleMeshShape ():m_pMeshEntity(NULL), m_vScale (1.f,1.f,1.f){}
		};

		struct CachedDynamicShape
		{
			void* m_pAsset = nullptr;
			std::string m_shapeType;
			Vector3 m_vScale = Vector3(1.f, 1.f, 1.f);
			IParaPhysicsShape* m_pShape = nullptr;
		};

		enum KinematicMotionMode
		{
			KinematicMotion_None = 0,
			KinematicMotion_Rotate = 1,
			KinematicMotion_PingPong = 2,
			KinematicMotion_Pendulum = 3,
			KinematicMotion_Path = 4,
		};

		enum KinematicPathLoop
		{
			KinematicPathLoop_PingPong = 0,
			KinematicPathLoop_Loop = 1,
			KinematicPathLoop_Once = 2,
		};

		enum KinematicEasing
		{
			KinematicEasing_Linear = 0,
			KinematicEasing_Smooth = 1,
			KinematicEasing_Bounce = 2,
		};

		struct KinematicMotionDesc
		{
			KinematicMotionMode m_mode = KinematicMotion_None;
			Vector3 m_baseOrigin = Vector3::ZERO;     // Anchor CoM position in world space
			Quaternion m_baseRot = Quaternion::IDENTITY;
			Vector3 m_axis = Vector3::UNIT_Y;         // Local rotation or pendulum axis
			Vector3 m_localPivot = Vector3::ZERO;     // Pivot offset relative to CoM in local space
			Vector3 m_linearOffset = Vector3::ZERO;   // PingPong travel delta in world space
			float m_speed = 1.0f;                     // Angular speed (rad/s) or linear speed (m/s)
			float m_pauseTime = 0.0f;                 // Pause duration at PingPong endpoints (seconds)
			float m_maxAngle = 0.785398f;             // Pendulum max angle (radians)
			float m_period = 2.0f;                    // Pendulum period (seconds)
			float m_phaseOffset = 0.0f;               // Normalized phase [0..1] or radian offset

			// Path mode: world-space offsets from m_baseOrigin. m_pathPoints[0] is always ZERO (the base pose).
			std::vector<Vector3> m_pathPoints;
			int m_pathLoop = KinematicPathLoop_PingPong;
			int m_pathEasing = KinematicEasing_Smooth;
			float m_segmentPause = 0.0f;              // pause at every path vertex (seconds)

			// Per-controller clock. When m_useLocalClock is false the global m_dSimulationTime drives f(t) (legacy).
			bool m_useLocalClock = false;
			bool m_running = true;                    // only meaningful with m_useLocalClock
			bool m_startOnTrigger = false;            // ResetSimulationTime() re-arms (stops at t=0) these controllers
			double m_clockStart = 0.0;                // global sim time at which local t == 0
			float m_frozenLocalT = 0.0f;              // local time held while stopped
		};

		/** A box shaped force field volume (fan, wind tunnel, water). */
		struct ForceZoneDesc
		{
			enum Mode { Mode_Wind = 0, Mode_Buoyancy = 1, Mode_Radial = 2 };
			std::string m_name;
			Vector3 m_center = Vector3::ZERO;
			Vector3 m_halfSize = Vector3(0.5f, 0.5f, 0.5f);
			float m_yaw = 0.f;
			float m_cosYaw = 1.f;
			float m_sinYaw = 0.f;
			Vector3 m_force = Vector3::ZERO;          // acceleration in m/s^2 (mass independent), world space
			int m_mode = Mode_Wind;
			float m_falloff = 0.f;                    // 0..1
			float m_strength = 0.f;                   // radial mode magnitude (defaults to |force|)
			float m_drag = 0.f;                       // linear drag (1/s) inside the zone
			bool m_affectBodies = true;
			bool m_affectPlayer = true;
		};

		/** queued script-visible physics event */
		struct PhysicsEventDesc
		{
			std::string m_type;
			std::string m_a;
			std::string m_b;
			float m_impulse = 0.f;
			double m_time = 0.0;
		};

		struct ActorFramePose
		{
			uint64_t m_uid = 0;
			Vector3 m_prevOrigin = Vector3::ZERO;
			Quaternion m_prevRot = Quaternion::IDENTITY;
			Vector3 m_curOrigin = Vector3::ZERO;
			Quaternion m_curRot = Quaternion::IDENTITY;
			bool m_hasPrev = false;
		};

	public:
		/** set actor physics property from a NPL table string.
		* @param actor: the physics actor
		* @param property: NPL table string. 
		* Support setting single property: {Mass=1.0, LinearDamping=0.1, ...}
		* Support calling methods: 
		*   {method="AddWheel", ConnectionPointX=1, ...}
		*   {method="CreateVehicle"}
		*   {method="ResetSuspension"}
		*   {method="SetVehicleControl", Steering0=0.1, ...}
		*   {method="ConstraintProperty", Type=1, Index=0, ...} (Create or Set Joint)
		*   {method="ReleaseAllJoints"}
		*/
		void SetActorPhysicsProperty(IParaPhysicsActor* actor, const char* property);

		/** get actor physics property. 
		* @param actor: the physics actor
		* @param inputTable: (optional) NPL table string {method="", index=...}
		* if inputTable is NULL or empty, it returns all standard properties.
		* if inputTable contains:
		*   {method="ConstraintProperty", Index=0}: returns property of the constraint at index
		*   {method="VehicleState"}: returns vehicle state
		*/
		const char* GetActorPhysicsProperty(IParaPhysicsActor* actor, const char* inputTable = nullptr);

	public:
		CPhysicsWorld(void);
		virtual ~CPhysicsWorld(void);
	
		ATTRIBUTE_DEFINE_CLASS(CPhysicsWorld);

		/**
		* Init the physics scene
		*/
		void InitPhysics();

		/** 
		* ExitPhysics() calls NxPhysicsSDK::releaseScene() which deletes all the objects in the scene and then 
		* deletes the scene itself.  It then calls NxPhysicsSDK::release() which shuts down the SDK.
		* ExitPhysics() is also called after glutMainLoop() to shut down the SDK before exiting.
		*/
		void ExitPhysics();

		/** First call ExitPhysics(), then InitPhysics() */
		void ResetPhysics();

		/** Start the physics for some time advances
		* @params dTime: advances in seconds */
		void StepSimulation(double dTime);

		/**
		* create a static actor in the physical world from a mesh entity.
		* @params ppMesh: the mesh entity, it must contain non-material faces. 
		* @params globalMat: the facing around the y axis.
		* @params nShapeGroup: default to 0, must be smaller than 32. 
			please see groups Mask used to filter shape objects. See #NxShape::setGroup
			group 0 means physics object that will block the player, but not the camera, such as small stones, thin posts, trees, etc. 
			group 1 means physics object that will block the camera and player, such as building walls, big tree trunks, etc. 
			group 2 means physics object that will block the camera only. 
		* @params pOutputPhysicsActor: in case the ppMesh contains multiple actors, it will be returned and added to pOutputPhysicsActor. if this is NULL, only the first physics actor will be added and returned. 
		* @params pUserData: the user data associated with each physics actor, this is usually its parent BaseObject. 
		* @return the first physics actor that is added in ppMesh. 
		*/
		IParaPhysicsActor* CreateStaticMesh(MeshEntity* ppMesh, const Matrix4& globalMat, uint32 nShapeGroup = 0, vector<IParaPhysicsActor*>* pOutputPhysicsActor = NULL, void* pUserData=NULL);
		IParaPhysicsActor* CreateStaticMesh(ParaXEntity* ppMesh, const Matrix4& globalMat, uint32 nShapeGroup = 0, vector<IParaPhysicsActor*>* pOutputPhysicsActor = NULL, void* pUserData = NULL);

		IParaPhysicsActor* CreateDynamicMesh(CBaseObject* obj);
		IParaPhysicsActor* CreateDynamicShape(CBaseObject* obj);
		
		std::shared_ptr<CPhysicsBlock> LoadPhysicsBlock(uint16_t bx, int16_t by, uint16_t bz);
		void LoadPhysicsBlock(CShapeAABB* aabb, uint32_t frameId = 0, float extend = 0.5f);

		/** release an actor by calling this function. */
		void ReleaseActor(IParaPhysicsActor* pActor);

		//////////////////////////////////////////////////////////////////////////
		// Constraint/Joint APIs
		//////////////////////////////////////////////////////////////////////////

		/** Create a constraint/joint between two physics actors
		* @param constraintType: type of constraint (see ParaPhysicsConstraintType)
		* @param pActorA: first rigid body (required)
		* @param pActorB: second rigid body (optional, nullptr for world constraint)
		* @param pivotInA: pivot point in local space of body A
		* @param axisInA: axis in local space of body A (for hinge/slider)
		* @param pivotInB: pivot point in local space of body B
		* @param axisInB: axis in local space of body B (for hinge/slider)
		* @param disableCollision: whether to disable collision between connected bodies
		* @return: pointer to the created constraint, or nullptr on failure
		*/
		IParaPhysicsConstraint* CreateConstraint(int constraintType, IParaPhysicsActor* pActorA, IParaPhysicsActor* pActorB,
			const Vector3& pivotInA, const Vector3& axisInA, const Vector3& pivotInB, const Vector3& axisInB,
			bool disableCollision = true);

		/** Release a constraint */
		void ReleaseConstraint(IParaPhysicsConstraint* pConstraint);

		/** Set constraint properties from a Lua table string */
		void SetConstraintProperty(IParaPhysicsConstraint* pConstraint, const char* property);

		/** Get constraint properties as a Lua table string */
		const char* GetConstraintProperty(IParaPhysicsConstraint* pConstraint);

		//////////////////////////////////////////////////////////////////////////
		// Vehicle/Wheel APIs
		//////////////////////////////////////////////////////////////////////////

		/** Create a ray cast vehicle attached to a dynamic physics actor
		* @param pChassisActor: the rigid body to use as chassis (must be dynamic)
		* @return: pointer to the created vehicle, or nullptr on failure
		*/
		IParaPhysicsVehicle* CreateVehicle(IParaPhysicsActor* pChassisActor);

		/** Release a vehicle */
		void ReleaseVehicle(IParaPhysicsVehicle* pVehicle);

		/** Add a wheel to a vehicle from a Lua table string configuration */
		int AddWheelToVehicle(IParaPhysicsVehicle* pVehicle, const char* wheelConfig);

		//////////////////////////////////////////////////////////////////////////
		// Actor-based Lookup APIs (for game objects to query their physics)
		//////////////////////////////////////////////////////////////////////////

		/** Get all constraints associated with a given actor
		* @param pActor: the physics actor to query
		* @param outConstraints: output vector to receive constraint pointers
		* @return: number of constraints found
		*/
		int GetConstraintsByActor(IParaPhysicsActor* pActor, std::vector<IParaPhysicsConstraint*>& outConstraints);

		/** Get constraint by actor and index
		* @param pActor: the physics actor
		* @param index: index among constraints associated with this actor
		* @return: constraint pointer or nullptr
		*/
		IParaPhysicsConstraint* GetConstraintByActor(IParaPhysicsActor* pActor, int index);

		/** Get number of constraints associated with an actor */
		int GetConstraintCountByActor(IParaPhysicsActor* pActor);

		/** Release all constraints associated with an actor */
		void ReleaseConstraintsByActor(IParaPhysicsActor* pActor);

		/** Get vehicle associated with an actor (actor is the chassis)
		* @param pChassisActor: the chassis rigid body
		* @return: vehicle pointer or nullptr
		*/
		IParaPhysicsVehicle* GetVehicleByActor(IParaPhysicsActor* pChassisActor);

		/** Release vehicle by chassis actor */
		void ReleaseVehicleByActor(IParaPhysicsActor* pChassisActor);

		/**	whether to do dynamic simulation. It is turned off by default, which only provide basic collision detection. 
		*/
		void SetDynamicsSimulationEnabled(bool bEnable);
		bool IsDynamicsSimulationEnabled();

		//////////////////////////////////////////////////////////////////////////
		// Biped-oriented Constraint/Vehicle APIs (string-based, high-level)
		// These methods work with biped objects directly
		//////////////////////////////////////////////////////////////////////////

		/** Create a joint between a biped and another biped (or world)
		* @param pBiped: the biped creating the joint (its dynamic physics actor will be used)
		* @param constraintType: type of constraint (0=P2P, 1=Hinge, 2=Slider, 3=ConeTwist, 4=6DoF, 5=Fixed)
		* @param pOtherBiped: the other biped to connect to, or nullptr for world constraint
		* @param pivotInA: pivot point in local space of this biped
		* @param pivotInB: pivot point in local space of other biped (or world position if pOtherBiped is nullptr)
		* @param axisInA: axis in local space of this biped (for hinge/slider joints)
		* @param axisInB: axis in local space of other biped (for hinge/slider joints)
		* @return: pointer to the created constraint, or nullptr on failure
		*/
		IParaPhysicsConstraint* CreateJointForBiped(CBipedObject* pBiped, int constraintType, CBipedObject* pOtherBiped,
			const Vector3& pivotInA, const Vector3& pivotInB,
			const Vector3& axisInA = Vector3(0, 1, 0), const Vector3& axisInB = Vector3(0, 1, 0));

		/** Create a joint from NPL table config string for a biped
		* Config: {Type=1, OtherObject="name", PivotAX=0, PivotAY=0.5, PivotAZ=0, PivotBX=0, PivotBY=0.5, PivotBZ=0, 
		*          AxisAX=0, AxisAY=1, AxisAZ=0, AxisBX=0, AxisBY=1, AxisBZ=0, ...property}
		* @param pBiped: the biped creating the joint
		* @param config: NPL table string with joint configuration
		*/
		void CreateJointForBipedStr(CBipedObject* pBiped, const char* config);

		/** Set joint property by index for a biped
		* @param pBiped: the biped that owns the joint
		* @param config: NPL table string: {Index=0, ...property}
		*/
		void SetJointPropertyByIndexForBiped(CBipedObject* pBiped, const char* config);

		/** Get joint property by index for a biped
		* @param pBiped: the biped that owns the joint
		* @param nSelectedIndex: the joint index to query
		* @return: NPL table string with joint properties
		*/
		const char* GetJointPropertyByIndexForBiped(CBipedObject* pBiped, int nSelectedIndex);

		/** Create a vehicle for a biped (using biped as chassis)
		* @param pBiped: the biped to create vehicle for
		* @return: true if vehicle was created successfully
		*/
		bool CreateVehicleForBiped(CBipedObject* pBiped);

		/** Set vehicle controls for a biped from NPL table config string
		* Config: {Steering0=0.3, Steering1=0.3, EngineForce2=1000, EngineForce3=1000, Brake0=0, Brake1=0, ...}
		* Or: {SteeringAll=0.3, EngineForceRear=1000, BrakeAll=100}
		* @param pBiped: the biped that owns the vehicle
		* @param config: NPL table string with vehicle controls
		*/
		void SetVehicleControlForBipedStr(CBipedObject* pBiped, const char* config);

		/** Get vehicle state for a biped as NPL table string
		* Returns: {Speed=50.5, WheelCount=4, HasVehicle=true, ForwardX=..., ForwardY=..., ForwardZ=...}
		* @param pBiped: the biped that owns the vehicle
		* @return: NPL table string with vehicle state
		*/
		const char* GetVehicleStateForBiped(CBipedObject* pBiped);

		/** Set constraint property for a biped (creates or modifies joint)
		* @param pBiped: the biped
		* @param property: NPL table string with constraint configuration
		*/
		void SetConstraintPropertyForBiped(CBipedObject* pBiped, const char* property);

		/** Get constraint property for a biped
		* @param pBiped: the biped
		* @param nIndex: the constraint index
		* @return: NPL table string with constraint properties
		*/
		const char* GetConstraintPropertyForBiped(CBipedObject* pBiped, int nIndex);

		/** Check if biped has a vehicle */
		bool HasVehicleForBiped(CBipedObject* pBiped);

		/** Add wheel to vehicle for a biped */
		int AddWheelForBiped(CBipedObject* pBiped, const char* wheelConfig);

		/** Get wheel count for a biped */
		int GetWheelCountForBiped(CBipedObject* pBiped);

		/** Get vehicle speed for a biped */
		float GetVehicleSpeedForBiped(CBipedObject* pBiped);

		/** Reset vehicle suspension for a biped */
		void ResetVehicleSuspensionForBiped(CBipedObject* pBiped);

	public:
		/** get the physics interface. create one if one does not exist. */
		IParaPhysics* GetPhysicsInterface();

		/** Step built-in C++ kinematic controllers (elevators, turntables, pendulums). */
		void StepKinematicControllers(double dTime);

		/** Sync Bullet actor world transform back to scene CBaseObject. */
		void SyncActorTransformToObject(IParaPhysicsActor* actor, CBaseObject* obj);

		/** Reset deterministic simulation clock for kinematic contraptions. */
		void ResetSimulationTime(double t = 0.0);
		double GetSimulationTime() const { return m_dSimulationTime; }

		/** Check whether actor is a live dynamic/kinematic actor and optionally retrieve its unique generation ID. */
		bool IsValidDynamicActor(IParaPhysicsActor* actor, uint64_t* outUid = nullptr) const;

		/** Retrieve exact per-frame rigid transform delta (prev -> cur) recorded across StepSimulation. */
		bool GetActorFrameDelta(IParaPhysicsActor* actor, uint64_t expectedUid,
			Vector3& prevOrigin, Quaternion& prevRot, Vector3& curOrigin, Quaternion& curRot) const;

		/** Compute instantaneous world velocity at a contact point on a dynamic or kinematic actor. */
		bool GetActorPointVelocity(IParaPhysicsActor* actor, const Vector3& worldPoint, Vector3& outVel,
			bool* pIsKinematic = nullptr, bool* pIsStatic = nullptr) const;

		/** Script-friendly raycast against physics world (returns NPL table string). */
		const char* RaycastWorldStr(const char* queryTableStr);
		const char* RaycastWorldStr(const PARAVECTOR3& origin, const Vector3& direction, float distance, short mask, bool blocks);

		/** Script-friendly active contact query after StepSimulation (returns NPL table string). */
		const char* GetActiveContactsStr(const char* queryTableStr = nullptr);

		//////////////////////////////////////////////////////////////////////////
		// Contraption v2 extensions
		//////////////////////////////////////////////////////////////////////////

		/** Analytic, deterministic kinematic controller pose at local time t (seconds).
		* @return false if mode is none. */
		static bool EvaluateKinematicMotion(const KinematicMotionDesc& km, float t, Vector3& outOrigin, Quaternion& outRot, Vector3& outLinVel, Vector3& outAngVel);

		/** controller local time at global simulation time simTime. pFrozen receives true if the controller is stopped. */
		static float GetKinematicLocalTime(const KinematicMotionDesc& km, double simTime, bool* pFrozen = nullptr);

		/** Parse "x,y,z;x,y,z;..." into vector list. returns number of points parsed. */
		static int ParsePathPoints(const char* str, std::vector<Vector3>& outPoints);

		/** Called by the physics plugin before each fixed substep. */
		void OnPhysicsSubstep(float fFixedTimeStep, float fTimeOffsetFromStepEnd);

		/** whether kinematic controllers are re-posed at every internal 1/60 substep (default true). */
		void SetKinematicSubstepEnabled(bool bEnable) { m_bKinematicSubstep = bEnable; }
		bool IsKinematicSubstepEnabled() const { return m_bKinematicSubstep; }

		/** Force zones: {method='add'|'remove'|'clear', name=..., center={x,y,z}, halfSize={x,y,z}, yaw=0,
		* force={x,y,z}, mode='wind'|'buoyancy'|'radial', falloff=0..1, strength=, drag=, affectBodies=true, affectPlayer=true} */
		void SetForceZoneStr(const char* sCmd);
		const char* GetForceZonesStr();
		int GetForceZoneCount() const { return (int)m_forceZones.size(); }

		/** Sum of force zone accelerations (m/s^2) at a world position.
		* @param halfHeight: half height of the object (used by buoyancy depth).
		* @param bForPlayer: if true, only zones with affectPlayer are considered, otherwise affectBodies.
		* @param outDrag: summed linear drag coefficient (1/s) of the containing zones.
		* @return true if pos is inside at least one zone. */
		bool ComputeForceZoneAcceleration(const Vector3& pos, float halfHeight, bool bForPlayer, Vector3& outAccel, float& outDrag) const;

		/** Apply force zone impulses to all dynamic actors for a given time step. */
		void ApplyForceZonesToBodies(float fTimeStep);

		/** Pop all queued physics events as NPL table string: {count=N, {type=, a=, b=, impulse=, time=}, ...} */
		const char* PopPhysicsEventsStr();
		int GetPhysicsEventCount() const { return (int)m_physicsEvents.size(); }
		void PushPhysicsEvent(const char* type, const std::string& a, const std::string& b, float impulse);
		void SetImpactEventThreshold(float fImpulse) { m_fImpactEventThreshold = fImpulse; }
		float GetImpactEventThreshold() const { return m_fImpactEventThreshold; }

		/** comma separated list of supported physics extensions. */
		static const char* GetPhysicsFeatures();

		/** Select preferred physics engine backend ("bt" for Bullet, "jolt" for Jolt Physics).
		* If a world is already initialized with a different backend, this cleanly resets and reloads the requested plugin. */
		void SetPhysicsEngine(const char* sEngine);
		const char* GetPhysicsEngine() const;
		const char* GetActivePhysicsBackendName() const;

		/** Number of non-overlapping frames before an auto-streamed terrain block collider is unloaded (default 30 = 0.5s). */
		void SetBlockUnloadGraceFrames(int nFrames) { m_nBlockUnloadGraceFrames = (nFrames < 2) ? 2u : (uint32_t)nFrames; }
		int GetBlockUnloadGraceFrames() const { return (int)m_nBlockUnloadGraceFrames; }

		/** Minimum world Y kill-plane for dynamic physics bodies (default -500.0f; set <= -1e8f to disable).
		* Dynamic actors falling below PhysicsMinY are cleanly unloaded from the physics engine and emit a "fallOut" event. */
		void SetPhysicsMinY(float fMinY) { m_fPhysicsMinY = fMinY; }
		float GetPhysicsMinY() const { return m_fPhysicsMinY; }

		/** Diagnostics & telemetry queries. */
		int GetLoadedPhysicsBlockCount() const { return (int)m_mapPhysicsBlocks.size(); }
		int GetDynamicActorCount() const { return (int)m_mapDynamicActors.size(); }
		float GetLastStepTimeMs() const { return m_fLastStepTimeMs; }

		/** apply automatic CCD settings (from actor AABB) to a dynamic actor.
		* @param bOnlyIfSmall: only enable when the smallest extent < 0.5m and no CCD threshold is configured yet. */
		void ApplyAutoCCD(IParaPhysicsActor* actor, bool bEnable, bool bOnlyIfSmall = false);

		struct CachedBlockTemplatePhysProp
		{
			bool m_isEmpty = true;
			bool m_isSimpleMaterialOnly = false;
			bool m_hasFriction = false;
			bool m_hasRestitution = false;
			float m_friction = 0.5f;
			float m_restitution = 0.0f;
			std::string m_rawProperty;
		};

	protected:
		void ApplyCachedBlockTemplateProperty(IParaPhysicsActor* actor, uint16_t tplId, const std::string& rawProp);
		/** collect joint break / sensor / impact events after a simulation step. */
		void UpdatePhysicsEvents();
		void ForgetActorInEvents(IParaPhysicsActor* actor);
		void UpdateSensorRegistration(IParaPhysicsActor* actor);
		std::string GetActorName(IParaPhysicsActor* actor) const;

	public:
		/** the main physic interface. */
		IParaPhysics*     m_pPhysicsWorld;

		/// all shapes used to composed the physical world. There may be multiple object using the same shape
		TriangleMeshShape_Map_Type  m_listMeshShapes;
		std::vector<CachedDynamicShape> m_listDynamicShapes;
		IParaPhysicsActor_Map_Type m_mapDynamicActors;
		std::unordered_map<IParaPhysicsActor*, KinematicMotionDesc> m_mapKinematicMotions;
		std::unordered_map<IParaPhysicsActor*, ActorFramePose> m_mapActorFramePoses;
		std::unordered_map<uint64_t, std::shared_ptr<CPhysicsBlock>> m_mapPhysicsBlocks;
		std::unordered_map<uint32_t, uint16_t> m_blockShapeIndexMap;
		std::vector<std::shared_ptr<CPhysicsBlockShape>> m_blockShapeList;
		std::unordered_map<uint16_t, CachedBlockTemplatePhysProp> m_blockTemplatePropCache;

		/// all constraints/joints created in the physics world
		IParaPhysicsConstraint_Set_Type m_constraints;

		/// all vehicles created in the physics world
		IParaPhysicsVehicle_Set_Type m_vehicles;

		/// whether to do dynamic simulation. It is turned off by default, which only provide basic collision detection. 
		bool m_bRunDynamicSimulation;
		double m_dSimulationTime = 0.0;
		uint64_t m_nextActorPoseUid = 1;
		uint32_t m_nBlockFrameId = 0;
		uint32_t m_nBlockUnloadGraceFrames = 30;
		float m_fPhysicsMinY = -500.0f;
		float m_fLastStepTimeMs = 0.0f;
		mutable std::string m_sPreferredEngine;

		/// contraption v2 state
		bool m_bKinematicSubstep = true;
		std::vector<ForceZoneDesc> m_forceZones;
		std::deque<PhysicsEventDesc> m_physicsEvents;
		std::set<IParaPhysicsConstraint*> m_brokenConstraints;
		std::set<IParaPhysicsActor*> m_sensorActors;
		/// (sensor actor, other key) -> (sensor name, other name)
		std::map<std::pair<void*, void*>, std::pair<std::string, std::string> > m_sensorOverlaps;
		/// (min, max) actor pair -> applied impulse last frame (impact event detection)
		std::map<std::pair<void*, void*>, float> m_contactPairs;
		float m_fImpactEventThreshold = 0.f;
	};
}
