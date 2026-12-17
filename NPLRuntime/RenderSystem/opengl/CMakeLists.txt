include(${PROJECT_SOURCE_DIR}/cmake/ucm.cmake)

if(ANDROID)
    set(LIBGL GLESv3 GLESv2 EGL)
    set(PLATFORM_SRC gl_android_spec.c gl_android_spec.h)
elseif(HARMONY_OS)
    set(LIBGL GLESv3 EGL)
    set(PLATFORM_SRC gl_harmonyos_spec.c gl_harmonyos_spec.h)
elseif(IOS)
    find_library(OPENGL_LIBRARY OpenGLES)
    set(LIBGL ${OPENGL_LIBRARY})
    set(PLATFORM_SRC gl_ios_spec.c gl_ios_spec.h)
elseif(EMSCRIPTEN)
    set(PLATFORM_SRC gl_glad_spec.c)
elseif(WIN32 OR LINUX)
    set(LIBGL glad_core)
    set(PLATFORM_SRC gl_glad_spec.c)
elseif(APPLE)
    find_library(OPENGL_LIBRARY OpenGL)
    set(LIBGL glad_core ${OPENGL_LIBRARY})
    set(PLATFORM_SRC gl_osx_spec.c gl_osx_spec.h)
endif()

add_library(RenderSystemOpenGL
    RenderDeviceOpenGL.cpp
    RenderDeviceOpenGL.h
    OpenGL.h
    ${PLATFORM_SRC}
)

target_include_directories(RenderSystemOpenGL PUBLIC
    ${PROJECT_SOURCE_DIR}/ParaEngine/
    ${PROJECT_SOURCE_DIR}/ParaEngine/renderer/
    ${PROJECT_SOURCE_DIR}/externals/freetype-2.14.1/include/
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(RenderSystemOpenGL PUBLIC
    RenderSystemRHICore
    ${LIBGL}
    ParaEngine
    freetype
    GLSLCodeGen
    fxParser
)

target_compile_definitions(RenderSystemOpenGL PUBLIC PARA_ENABLE_OPENGL)

# Linux SDL retains its GL context. Vulkan is loaded on demand for ray queries.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT NPLRUNTIME_SERVER)
    option(NPLRUNTIME_VULKAN_BLOCK_TRACING "Enable Vulkan ray queries with the Linux GL client" ON)
    if(NPLRUNTIME_VULKAN_BLOCK_TRACING)
        set(rt_deps "${PROJECT_SOURCE_DIR}/../../deps/vulkan-rt")
        find_path(VULKAN_HPP_INCLUDE_DIR vulkan/vulkan_raii.hpp
            HINTS "$ENV{VULKAN_SDK}/include" "${rt_deps}/include")
        find_program(NPLRUNTIME_DXC NAMES dxc HINTS "$ENV{VULKAN_SDK}/bin" "${rt_deps}/dxc/bin")
        if(VULKAN_HPP_INCLUDE_DIR AND NPLRUNTIME_DXC)
            function(compile_ray_query name source)
                set(input "${CMAKE_CURRENT_SOURCE_DIR}/../d3d12/${source}.hlsl")
                set(output "${CMAKE_CURRENT_BINARY_DIR}/${name}.spv.h")
                add_custom_command(OUTPUT "${output}"
                    COMMAND "${NPLRUNTIME_DXC}" -spirv -T cs_6_5 -E main -fspv-target-env=vulkan1.2
                            ${ARGN} -Vn "${name}Spirv" -Fh "${output}" "${input}"
                    DEPENDS "${input}" "${NPLRUNTIME_DXC}" VERBATIM)
                target_sources(RenderSystemOpenGL PRIVATE "${output}")
            endfunction()
            compile_ray_query(BlockSky BlockSky -fvk-u-shift 1 0)
            compile_ray_query(RealWorldReflection BlockReflection -DREALWORLD_DETAIL=1 -fvk-s-shift 24 0 -fvk-u-shift 25 0 -fvk-b-shift 26 0)
            compile_ray_query(BlockReflection BlockReflection -fvk-s-shift 24 0 -fvk-u-shift 25 0 -fvk-b-shift 26 0)
            target_sources(RenderSystemOpenGL PRIVATE VulkanBlockTracer.cpp)
            target_include_directories(RenderSystemOpenGL PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${VULKAN_HPP_INCLUDE_DIR}")
            target_compile_definitions(RenderSystemOpenGL PUBLIC PARA_VULKAN_BLOCK_TRACING)
            target_link_libraries(RenderSystemOpenGL PRIVATE ${CMAKE_DL_LIBS})
            message(STATUS "Linux Vulkan block tracing enabled with ${NPLRUNTIME_DXC}")
        else()
            message(STATUS "Linux Vulkan block tracing unavailable (requires Vulkan-Hpp and DXC)")
        endif()
    endif()
endif()
