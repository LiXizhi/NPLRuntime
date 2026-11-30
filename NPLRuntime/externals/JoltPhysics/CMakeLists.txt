# Jolt Physics v5.7.0 wrapper for NPLRuntimeUnified
# Targets: Windows, Linux, macOS, Headless Server, Emscripten WASM, Android, iOS, HarmonyOS

cmake_minimum_required(VERSION 3.16)
project(JoltPhysics VERSION 5.7.0 LANGUAGES CXX)

set(PHYSICS_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

# Core Jolt configuration tailored for ParaEngine / NPLRuntime:
# - Pure CPU C++17 static library (no external DXC/glslc/Metal shader compilation)
# - 32-bit ObjectLayer so (group, mask) 16-bit pairs pack directly into JPH::ObjectLayer
# - DebugRenderer always compiled in so IParaDebugDraw wireframe/constraint drawing works in all configs
# - Floating-point traps disabled so host LuaJIT / NPL VM NaN/FP operations are never trapped
set(JPH_BUILD_SHARED_LIBS OFF)
set(USE_ASSERTS OFF)
set(DOUBLE_PRECISION OFF)
set(CROSS_PLATFORM_DETERMINISTIC OFF)
set(INTERPROCEDURAL_OPTIMIZATION OFF)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF)
set(CPP_EXCEPTIONS_ENABLED OFF)
set(CPP_RTTI_ENABLED OFF)
set(OBJECT_LAYER_BITS 32)
set(DEBUG_RENDERER_IN_DISTRIBUTION ON)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE ON)
set(PROFILER_IN_DISTRIBUTION OFF)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
set(JPH_USE_EXTERNAL_PROFILE OFF)
set(DISABLE_CUSTOM_ALLOCATOR OFF)
set(ENABLE_OBJECT_STREAM OFF)
set(TRACK_BROADPHASE_STATS OFF)
set(TRACK_NARROWPHASE_STATS OFF)
set(JPH_TRACK_SIMULATION_STATS OFF)

# Disable GPU compute shaders (hair/cloth GPU compute not needed; avoids dxc/Vulkan/Metal SDK build deps)
set(JPH_USE_DX12 OFF)
set(JPH_USE_VK OFF)
set(JPH_USE_MTL OFF)
set(JPH_USE_CPU_COMPUTE OFF)

# Baseline portable SIMD: SSE4.2 on x86/x64 (runs on older student PCs without AVX2 illegal-instruction faults),
# ARM NEON auto-detected by Jolt on ARM64, and WASM SIMD128 on Emscripten.
set(USE_SSE4_1 ON)
set(USE_SSE4_2 ON)
set(USE_AVX OFF)
set(USE_AVX2 OFF)
set(USE_AVX512 OFF)
set(USE_LZCNT OFF)
set(USE_TZCNT OFF)
set(USE_F16C OFF)
set(USE_FMADD OFF)
if (EMSCRIPTEN)
	option(USE_WASM_SIMD "Enable WASM SIMD128 for Jolt" ON)
else()
	set(USE_WASM_SIMD OFF)
endif()
set(JPH_USE_WASM64 OFF)

if (MSVC)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/Jolt/Jolt.cmake)

set_target_properties(Jolt PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
)

if (MSVC)
	target_compile_options(Jolt PRIVATE /MP /GR- /wd4577 /wd4244 /wd4267 /fp:fast)
else()
	target_compile_options(Jolt PRIVATE -fno-rtti $<$<NOT:$<PLATFORM_ID:Emscripten>>:-fno-exceptions> -Wno-unused-parameter)
endif()
