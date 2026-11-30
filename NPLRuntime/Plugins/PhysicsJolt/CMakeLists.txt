# Author: ParaEngine Team
# Date: 2026.11.30
# Desc: ParaEngine plugin for Jolt Physics v5.7.0 implementing IParaPhysics across all platforms.

project(PhysicsJolt)

set(PhysicsJolt_SRCS
	JoltPhysicsWorld.cpp
	JoltPhysicsWorld.h
	JoltDebugDraw.cpp
	JoltDebugDraw.h
	PhysicsJolt.cpp
	PhysicsJolt.def
)

set(NPLRUNTIME_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../ParaEngine)

if (MSVC)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if (WIN32)
	set(CMAKE_DEBUG_POSTFIX "_d")
endif()

if (PHYSICS_STATICLIB)
	set(PHYSICS_LIB_MODE "STATIC")
else()
	set(PHYSICS_LIB_MODE "SHARED")
endif()

add_library(PhysicsJolt ${PHYSICS_LIB_MODE} ${PhysicsJolt_SRCS})

set_target_properties(PhysicsJolt PROPERTIES
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
	POSITION_INDEPENDENT_CODE ON
)

target_include_directories(PhysicsJolt PRIVATE
	"${PROJECT_SOURCE_DIR}"
	"${NPLRUNTIME_ROOT}"
	"${NPLRUNTIME_ROOT}/Core"
	"${NPLRUNTIME_ROOT}/util"
	"${NPLRUNTIME_ROOT}/Framework/Interface"
)

if (PHYSICS_STATICLIB)
	target_compile_definitions(PhysicsJolt PRIVATE PHYSICS_STATICLIB)
endif()

if (MSVC)
	target_compile_options(PhysicsJolt PRIVATE /MP /GR- /Zi /wd4577 /wd4244 /wd4267)
else()
	target_compile_options(PhysicsJolt PRIVATE -fno-rtti $<$<NOT:$<PLATFORM_ID:Emscripten>>:-fno-exceptions>)
endif()

target_link_libraries(PhysicsJolt PRIVATE Jolt)

if (NOT PHYSICS_STATICLIB)
	add_custom_command(
		TARGET PhysicsJolt
		POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E make_directory ${OUTPUT_BIN_DIR}
		COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:PhysicsJolt> ${OUTPUT_BIN_DIR}
	)
endif()
