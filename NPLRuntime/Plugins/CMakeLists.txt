# Title: Plugins Cmake Lists
# Author(s): kkvskkkk, big
# CreateDate: 2018.11.02
# ModifyDate: 2021.10.28

if (NPLRUNTIME_PHYSICS)
	if (TARGET BulletDynamics AND (NOT DEFINED NPLRUNTIME_PHYSICS_BT OR NPLRUNTIME_PHYSICS_BT))
		add_subdirectory(PhysicsBT ${PROJECT_BINARY_DIR}/PhysicsBT)
	endif ()
	if (TARGET Jolt AND (NOT DEFINED NPLRUNTIME_PHYSICS_JOLT OR NPLRUNTIME_PHYSICS_JOLT))
		add_subdirectory(PhysicsJolt ${PROJECT_BINARY_DIR}/PhysicsJolt)
	endif ()
endif ()

if (NPLRUNTIME_SERVER)
else ()
	if (NPLRUNTIME_AUDIO)
		add_subdirectory(cAudioEngine ${PROJECT_BINARY_DIR}/cAudioEngine)
	endif ()
endif ()

add_subdirectory(sqlite3)

if (NPLRUNTIME_NPLMono2)
	add_subdirectory(NPLMono/NPLMono2)
endif ()

if (NPLRUNTIME_OCE)
	add_subdirectory(NplOce)
endif ()
