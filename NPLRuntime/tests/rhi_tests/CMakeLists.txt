# Automated CTest Verification Suite for ParaRHI & Unified Subsystems

if(NOT EMSCRIPTEN)
    if(TARGET RenderSystemRHICore)
        add_executable(test_backend_fallback test_backend_fallback.cpp)
        target_link_libraries(test_backend_fallback PRIVATE RenderSystemRHICore)
        add_test(NAME rhi_backend_fallback_unit COMMAND test_backend_fallback)
    endif()

    if(TARGET assimp)
        add_executable(FbxPolygonCornerTest "../FbxPolygonCornerTest.cpp")
        target_link_libraries(FbxPolygonCornerTest PRIVATE assimp zlib)
        add_test(NAME fbx_polygon_corner_unit COMMAND FbxPolygonCornerTest)
    endif()

    add_executable(test_webgl_vertex_attrib_cache test_webgl_vertex_attrib_cache.cpp)
    target_include_directories(test_webgl_vertex_attrib_cache PRIVATE
        "${PROJECT_SOURCE_DIR}/RenderSystem/opengl")
    add_test(NAME webgl_vertex_attrib_cache_unit COMMAND test_webgl_vertex_attrib_cache)

    add_executable(test_texture_compression
        test_texture_compression.cpp
        "${PROJECT_SOURCE_DIR}/RenderSystem/rhi_core/RHISoftwareS3TC.cpp")
    target_include_directories(test_texture_compression PRIVATE
        "${PROJECT_SOURCE_DIR}/ParaEngine"
        "${PROJECT_SOURCE_DIR}/RenderSystem/rhi_core")
    add_test(NAME texture_compression_unit COMMAND test_texture_compression)

    add_executable(test_async_device_work test_async_device_work.cpp)
    target_include_directories(test_async_device_work PRIVATE "${PROJECT_SOURCE_DIR}/ParaEngine")
    add_test(NAME async_device_work_unit COMMAND test_async_device_work)

    add_executable(test_web_asset_retry "../WebAssetRetryTest.cpp")
    add_test(NAME web_asset_retry_unit COMMAND test_web_asset_retry)

    if(TARGET luabind)
        get_property(LUABIND_TEST_LUA_LIBS GLOBAL PROPERTY "LUA_LIB_LIST")
        add_executable(LuabindOptimizationTest
            "${PROJECT_SOURCE_DIR}/tests/LuabindOptimizationTest.cpp")
        target_link_libraries(LuabindOptimizationTest PRIVATE
            luabind ${LUABIND_TEST_LUA_LIBS})
        if(UNIX AND NOT APPLE)
            target_link_libraries(LuabindOptimizationTest PRIVATE dl pthread)
        endif()
        add_test(NAME luabind_optimization_unit COMMAND LuabindOptimizationTest)
    endif()
endif()

if(WIN32)
    if(MSVC AND TARGET ParaWebView)
        add_executable(test_webview_compat test_webview_compat.cpp)
        target_include_directories(test_webview_compat PRIVATE "${PROJECT_SOURCE_DIR}/externals/webview")
        add_test(NAME windows_webview_compat_unit COMMAND test_webview_compat)
    endif()

    find_program(NPL_POWERSHELL_EXE NAMES powershell pwsh REQUIRED)
    if(TARGET ParaApplyWaiter)
        find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME windows_apply_waiter
                COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/../tests/windows/test_apply_waiter.py"
                    --waiter "$<TARGET_FILE:ParaApplyWaiter>")
            set_tests_properties(windows_apply_waiter PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
        endif()
    endif()

    add_executable(test_active_app_count test_active_app_count.cpp)
    # The counter matches by executable name. RUN_SERIAL only covers one
    # CTest invocation, so simultaneous build trees need distinct fixtures.
    string(SHA256 app_count_id "${CMAKE_CURRENT_BINARY_DIR}")
    string(SUBSTRING "${app_count_id}" 0 10 app_count_id)
    set_target_properties(test_active_app_count PROPERTIES
        OUTPUT_NAME "test_active_app_count_${app_count_id}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/client-cleanup"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/client-cleanup/Release")
    target_include_directories(test_active_app_count PRIVATE "${PROJECT_SOURCE_DIR}/ParaEngine")
    target_link_libraries(test_active_app_count PRIVATE user32 advapi32)
    add_test(NAME active_app_count_windows COMMAND test_active_app_count)
    set_tests_properties(active_app_count_windows PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

    add_test(
        NAME rhi_static_macro_audit
        COMMAND "${NPL_POWERSHELL_EXE}" -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/test_macro_audit.ps1"
                -ParaEngineDir "${PROJECT_SOURCE_DIR}/ParaEngine"
    )
    set_tests_properties(rhi_static_macro_audit PROPERTIES TIMEOUT 60)

    if(TARGET parafxc)
        add_test(
            NAME rhi_shader_verify_all_37
            COMMAND "$<TARGET_FILE:parafxc>" --verify-dir "${PROJECT_SOURCE_DIR}/ParaEngine/shaders/fx"
        )
        # Compiling the full shader set is slower on shared Windows CI workers.
        set_tests_properties(rhi_shader_verify_all_37 PROPERTIES TIMEOUT 600)
    endif()

    if(NOT NPLRUNTIME_SERVER AND TARGET ParaEngine)
        add_executable(test_world_perf_optimizations
            "${CMAKE_CURRENT_SOURCE_DIR}/test_world_perf_optimizations.cpp"
        )
        target_link_libraries(test_world_perf_optimizations PRIVATE
            ParaEngine
            gdiplus.lib
            comctl32.lib
            Dbghelp.lib
            wsock32.lib
            VFW32.lib
            SHLWAPI.lib
            Psapi.lib
            Ws2_32
            winmm
            Dnsapi
            Secur32
            Crypt32
            Wldap32
        )
        add_test(
            NAME world_perf_optimizations_unit
            COMMAND "$<TARGET_FILE:test_world_perf_optimizations>"
        )
        set_tests_properties(world_perf_optimizations_unit PROPERTIES TIMEOUT 60)
    endif()

    if(NOT NPLRUNTIME_SERVER AND TARGET WindowsApplication)
        add_executable(test_windows_asset_cdn test_windows_asset_cdn.cpp)
        target_include_directories(test_windows_asset_cdn PRIVATE "${PROJECT_SOURCE_DIR}/Platform/Windows/src")
        target_link_libraries(test_windows_asset_cdn PRIVATE libcurl)
        target_compile_features(test_windows_asset_cdn PRIVATE cxx_std_17)
        add_test(NAME windows_asset_cdn_unit COMMAND test_windows_asset_cdn)

        add_executable(test_windows_single_instance test_windows_single_instance.cpp)
        target_include_directories(test_windows_single_instance PRIVATE "${PROJECT_SOURCE_DIR}/Platform/Windows/src")
        add_test(NAME windows_single_instance_unit COMMAND test_windows_single_instance)

        add_executable(test_windows_graphics_recovery test_windows_graphics_recovery.cpp
            "${PROJECT_SOURCE_DIR}/Platform/Windows/src/WindowsGraphicsRecovery.cpp")
        target_include_directories(test_windows_graphics_recovery PRIVATE "${PROJECT_SOURCE_DIR}/Platform/Windows/src")
        target_link_libraries(test_windows_graphics_recovery PRIVATE setupapi)
        add_test(NAME windows_graphics_recovery_unit COMMAND test_windows_graphics_recovery)
    endif()
else()
    if(TARGET parafxc)
        add_test(
            NAME rhi_shader_verify_all_37
            COMMAND "$<TARGET_FILE:parafxc>" --verify-dir "${PROJECT_SOURCE_DIR}/ParaEngine/shaders/fx"
        )
        set_tests_properties(rhi_shader_verify_all_37 PROPERTIES TIMEOUT 120)
    endif()

    if(NOT NPLRUNTIME_SERVER AND NOT EMSCRIPTEN AND TARGET ParaEngine)
        add_executable(test_world_perf_optimizations
            "${CMAKE_CURRENT_SOURCE_DIR}/test_world_perf_optimizations.cpp"
        )
        target_link_libraries(test_world_perf_optimizations PRIVATE ParaEngine)
        add_test(
            NAME world_perf_optimizations_unit
            COMMAND "$<TARGET_FILE:test_world_perf_optimizations>"
        )
        set_tests_properties(world_perf_optimizations_unit PROPERTIES TIMEOUT 60)
    endif()
endif()

if(TARGET test_world_perf_optimizations OR (NPLRUNTIME_SERVER AND CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    add_executable(test_service_stability test_service_stability.cpp)
    target_include_directories(test_service_stability PRIVATE "${PROJECT_SOURCE_DIR}/ParaEngine")
    add_test(NAME service_stability_unit COMMAND test_service_stability)
endif()

if(TARGET test_world_perf_optimizations)
    target_sources(test_world_perf_optimizations PRIVATE headless_platform_stubs.cpp)
    add_executable(test_texture_upload test_texture_upload.cpp headless_platform_stubs.cpp)
    get_target_property(texture_test_libraries test_world_perf_optimizations LINK_LIBRARIES)
    if(WIN32)
        add_executable(test_windows_file_io test_windows_file_io.cpp headless_platform_stubs.cpp
            "${PROJECT_SOURCE_DIR}/Platform/Windows/src/ParaFileUtilsWin32.cpp"
            "${PROJECT_SOURCE_DIR}/Platform/Windows/src/ReadFileWin32.cpp")
        target_compile_definitions(test_windows_file_io PRIVATE NPL_TEST_PLATFORM_FILE_UTILS WIN32_LEAN_AND_MEAN)
        target_include_directories(test_windows_file_io PRIVATE "${PROJECT_SOURCE_DIR}/Platform/Windows/src")
        target_link_libraries(test_windows_file_io PRIVATE ${texture_test_libraries} shell32)

        # Keep the simulated installation and its signature out of the shared DLL directory.
        foreach(output IN ITEMS RUNTIME_OUTPUT_DIRECTORY RUNTIME_OUTPUT_DIRECTORY_DEBUG
                RUNTIME_OUTPUT_DIRECTORY_RELEASE RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO)
            set_property(TARGET test_windows_file_io PROPERTY ${output} "${CMAKE_CURRENT_BINARY_DIR}/windows-file-io/$<CONFIG>")
        endforeach()
        add_custom_command(TARGET test_windows_file_io POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E touch "$<TARGET_FILE_DIR:test_windows_file_io>/ParaEngine.sig" VERBATIM)
        add_test(NAME windows_file_io_unit COMMAND test_windows_file_io WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
        set_tests_properties(windows_file_io_unit PROPERTIES TIMEOUT 45)
    endif()
    if(NOT EMSCRIPTEN)
        add_executable(test_npl_server test_npl_server.cpp headless_platform_stubs.cpp)
        target_link_libraries(test_npl_server PRIVATE ${texture_test_libraries})
        add_test(NAME npl_server_unit COMMAND test_npl_server)
        set_tests_properties(npl_server_unit PROPERTIES TIMEOUT 25)
    endif()
    if(WIN32)
        add_executable(test_file_system_watcher test_file_system_watcher.cpp headless_platform_stubs.cpp)
        target_link_libraries(test_file_system_watcher PRIVATE ${texture_test_libraries})
        add_test(NAME file_system_watcher_unit COMMAND test_file_system_watcher)
        set_tests_properties(file_system_watcher_unit PROPERTIES TIMEOUT 30)
        if(TARGET RenderSystemShaderCompiler)
            add_executable(test_glsl_cache test_glsl_cache.cpp)
            target_link_libraries(test_glsl_cache PRIVATE RenderSystemShaderCompiler zlib)
            add_test(NAME glsl_cache_unit COMMAND test_glsl_cache)
        endif()
        add_executable(test_user_data_paths test_user_data_paths.cpp headless_platform_stubs.cpp
            "${PROJECT_SOURCE_DIR}/Platform/Windows/src/ParaFileUtilsWin32.cpp"
            "${PROJECT_SOURCE_DIR}/Platform/Windows/src/ReadFileWin32.cpp")
        target_compile_definitions(test_user_data_paths PRIVATE NPL_TEST_PLATFORM_FILE_UTILS WIN32_LEAN_AND_MEAN)
        target_include_directories(test_user_data_paths PRIVATE "${PROJECT_SOURCE_DIR}/Platform/Windows/src")
        target_link_libraries(test_user_data_paths PRIVATE ${texture_test_libraries} shell32)
        add_test(NAME user_data_paths_unit COMMAND test_user_data_paths)
        add_test(NAME windows_restricted_save_unit
            COMMAND "${NPL_POWERSHELL_EXE}" -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/test_restricted_save.ps1"
                -Executable "$<TARGET_FILE:test_user_data_paths>")
        set_tests_properties(windows_restricted_save_unit PROPERTIES TIMEOUT 60)
        add_executable(test_windows_storage test_windows_storage.cpp)
        target_include_directories(test_windows_storage PRIVATE "${PROJECT_SOURCE_DIR}/Platform/Windows/src")
        target_link_libraries(test_windows_storage PRIVATE shell32)
        add_test(NAME windows_storage_unit COMMAND test_windows_storage)
        add_executable(test_runtime_capabilities test_runtime_capabilities.cpp)
        target_include_directories(test_runtime_capabilities PRIVATE "${PROJECT_SOURCE_DIR}/ParaEngine")
        add_test(NAME runtime_capabilities_unit COMMAND test_runtime_capabilities)
        # Exercise the actual Windows DLL loader, including optional exports.
        foreach(kind IN ITEMS activation legacy incomplete)
            add_library(test_plugin_${kind} MODULE test_plugin_fixture.cpp)
            target_compile_definitions(test_plugin_${kind} PRIVATE PLUGIN_${kind})
        endforeach()
        add_executable(test_plugin_runtime test_plugin_runtime.cpp headless_platform_stubs.cpp)
        target_link_libraries(test_plugin_runtime PRIVATE ${texture_test_libraries})
        add_dependencies(test_plugin_runtime test_plugin_activation test_plugin_legacy test_plugin_incomplete)
        add_test(NAME plugin_runtime_unit COMMAND test_plugin_runtime
            "$<TARGET_FILE:test_plugin_activation>" "$<TARGET_FILE:test_plugin_legacy>"
            "$<TARGET_FILE:test_plugin_incomplete>")
        add_executable(test_robotics_runtime test_robotics_runtime.cpp headless_platform_stubs.cpp)
        target_link_libraries(test_robotics_runtime PRIVATE ${texture_test_libraries})
        add_test(NAME robotics_runtime_unit COMMAND test_robotics_runtime)
        if(TARGET WindowsApplication AND TARGET RenderSystemRHICore)
            add_executable(test_backend_switch test_backend_switch.cpp headless_platform_stubs.cpp)
            target_link_libraries(test_backend_switch PRIVATE RenderSystemRHICore RenderSystemNull ${texture_test_libraries})
            foreach(backend IN ITEMS D3D11 D3D12 Vulkan WebGPU)
                if(TARGET RenderSystem${backend})
                    string(TOUPPER "${backend}" backend_id)
                    target_compile_definitions(test_backend_switch PRIVATE TEST_${backend_id})
                    target_link_libraries(test_backend_switch PRIVATE RenderSystem${backend})
                endif()
            endforeach()
            if(TARGET RenderSystemOpenGL AND TARGET glad_ext_wgl)
                set(wgl_dir "${PROJECT_SOURCE_DIR}/Platform/Windows/src/Render/context/wgl")
                target_sources(test_backend_switch PRIVATE "${wgl_dir}/RenderContextWGL.cpp" "${wgl_dir}/RenderDeviceWGL.cpp")
                target_include_directories(test_backend_switch PRIVATE "${wgl_dir}")
                target_compile_definitions(test_backend_switch PRIVATE TEST_OPENGL)
                target_link_libraries(test_backend_switch PRIVATE RenderSystemOpenGL glad_ext_wgl opengl32)
            endif()
            add_test(NAME rhi_backend_switch_gpu COMMAND test_backend_switch)
            set_tests_properties(rhi_backend_switch_gpu PROPERTIES TIMEOUT 10 SKIP_RETURN_CODE 77)
        endif()
        if(TARGET RenderSystemWebGPU)
            add_executable(test_webgpu_startup test_webgpu_startup.cpp headless_platform_stubs.cpp)
            target_include_directories(test_webgpu_startup PRIVATE "${PROJECT_SOURCE_DIR}/RenderSystem")
            target_link_libraries(test_webgpu_startup PRIVATE RenderSystemWebGPU ${texture_test_libraries})
            add_test(NAME webgpu_startup_gpu COMMAND test_webgpu_startup)
            set_tests_properties(webgpu_startup_gpu PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
        endif()
        if(TARGET RenderSystemVulkan)
            foreach(case IN ITEMS draw recovery)
                add_executable(test_vulkan_${case} test_vulkan_${case}.cpp headless_platform_stubs.cpp)
                target_include_directories(test_vulkan_${case} PRIVATE "${PROJECT_SOURCE_DIR}/RenderSystem")
                target_link_libraries(test_vulkan_${case} PRIVATE RenderSystemVulkan ${texture_test_libraries})
                add_test(NAME vulkan_${case}_gpu COMMAND test_vulkan_${case})
                set_tests_properties(vulkan_${case}_gpu PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
            endforeach()
        endif()
        if(TARGET RenderSystemD3D11)
            add_executable(test_d3d11_compat test_d3d11_compat.cpp headless_platform_stubs.cpp)
            target_include_directories(test_d3d11_compat PRIVATE "${PROJECT_SOURCE_DIR}/RenderSystem")
            target_link_libraries(test_d3d11_compat PRIVATE RenderSystemD3D11 ${texture_test_libraries} d3dcompiler)
            foreach(mode IN ITEMS hardware warp prefer-vram)
                add_test(NAME d3d11_compat_${mode} COMMAND test_d3d11_compat --${mode})
                set_tests_properties(d3d11_compat_${mode} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
            endforeach()
            if(TARGET WindowsApplication AND TARGET parafxc AND NOT CMAKE_CROSSCOMPILING)
                add_dependencies(test_d3d11_compat WindowsApplication)
                set(fx_dir "${PROJECT_SOURCE_DIR}/ParaEngine/shaders/fx")
                file(GLOB fl93_effects RELATIVE "${fx_dir}" CONFIGURE_DEPENDS "${fx_dir}/*.fx")
                foreach(mode IN ITEMS hardware warp)
                    add_test(NAME d3d11_fl93_${mode} COMMAND test_d3d11_compat --d3d11-fl93 --${mode}
                        "$<TARGET_FILE:WindowsApplication>" ${fl93_effects})
                    set_tests_properties(d3d11_fl93_${mode} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
                endforeach()
            endif()
        endif()
    endif()
    add_executable(NPLQuotationTest "${PROJECT_SOURCE_DIR}/tests/NPLQuotationTest.cpp" headless_platform_stubs.cpp)
    target_link_libraries(NPLQuotationTest PRIVATE ${texture_test_libraries})
    add_test(NAME npl_quotation_unit COMMAND NPLQuotationTest)
    add_executable(ArchiveLookupTest "${PROJECT_SOURCE_DIR}/tests/ArchiveLookupTest.cpp" headless_platform_stubs.cpp)
    target_link_libraries(ArchiveLookupTest PRIVATE ${texture_test_libraries})
    add_test(NAME archive_lookup_unit COMMAND ArchiveLookupTest)
    add_executable(AssetManifestIndexTest "${PROJECT_SOURCE_DIR}/tests/AssetManifestIndexTest.cpp" headless_platform_stubs.cpp)
    target_link_libraries(AssetManifestIndexTest PRIVATE ${texture_test_libraries})
    add_test(NAME asset_manifest_index_unit COMMAND AssetManifestIndexTest)
    target_link_libraries(test_texture_upload PRIVATE ${texture_test_libraries})
    add_test(NAME texture_upload_unit COMMAND test_texture_upload)
    add_test(NAME async_texture_upload_unit COMMAND test_texture_upload --async)
    set_tests_properties(async_texture_upload_unit PROPERTIES TIMEOUT 30
        ENVIRONMENT "PE_ASYNC_TEXTURE_PREPARE=1;PE_ASYNC_DEVICE_BUDGET_MS=2;PE_ASYNC_LOADER_TRACE=1")
    add_executable(ParticleAndParaxTest "${PROJECT_SOURCE_DIR}/tests/ParticleAndParaxTest.cpp" headless_platform_stubs.cpp)
    target_link_libraries(ParticleAndParaxTest PRIVATE ${texture_test_libraries})
    add_executable(WaterSurfaceTest "${PROJECT_SOURCE_DIR}/tests/WaterSurfaceTest.cpp" headless_platform_stubs.cpp)
    target_link_libraries(WaterSurfaceTest PRIVATE ${texture_test_libraries})
    add_test(NAME water_surface_unit COMMAND WaterSurfaceTest)
    add_test(NAME particle_and_parax_unit COMMAND ParticleAndParaxTest)
    if(TARGET PhysicsBT)
        if(PHYSICS_STATICLIB)
            add_executable(PhysicsContraptionTest
                "${PROJECT_SOURCE_DIR}/tests/PhysicsContraptionTest.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(PhysicsContraptionTest PRIVATE
                ${texture_test_libraries}
                PhysicsBT BulletDynamics BulletCollision LinearMath BulletSoftBody)
        else()
            add_executable(PhysicsContraptionTest
                "${PROJECT_SOURCE_DIR}/tests/PhysicsContraptionTest.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT/ParaPhysicsWorld.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT/PhysicsDebugDraw.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(PhysicsContraptionTest PRIVATE
                ${texture_test_libraries}
                BulletDynamics BulletCollision LinearMath BulletSoftBody)
        endif()
        target_include_directories(PhysicsContraptionTest PRIVATE
            "${PROJECT_SOURCE_DIR}/ParaEngine"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Core"
            "${PROJECT_SOURCE_DIR}/ParaEngine/util"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Framework/Interface"
            "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT"
            "${BULLET_PHYSICS_SOURCE_DIR}/src")
        add_test(NAME physics_contraption_unit COMMAND PhysicsContraptionTest)

        if(PHYSICS_STATICLIB)
            add_executable(VehiclePhysicsTest
                "${PROJECT_SOURCE_DIR}/tests/VehiclePhysicsTest.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(VehiclePhysicsTest PRIVATE
                ${texture_test_libraries}
                PhysicsBT BulletDynamics BulletCollision LinearMath BulletSoftBody)
        else()
            add_executable(VehiclePhysicsTest
                "${PROJECT_SOURCE_DIR}/tests/VehiclePhysicsTest.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT/ParaPhysicsWorld.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT/PhysicsDebugDraw.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(VehiclePhysicsTest PRIVATE
                ${texture_test_libraries}
                BulletDynamics BulletCollision LinearMath BulletSoftBody)
        endif()
        target_include_directories(VehiclePhysicsTest PRIVATE
            "${PROJECT_SOURCE_DIR}/ParaEngine"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Core"
            "${PROJECT_SOURCE_DIR}/ParaEngine/util"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Framework/Interface"
            "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT"
            "${BULLET_PHYSICS_SOURCE_DIR}/src")
        add_test(NAME vehicle_physics_unit COMMAND VehiclePhysicsTest)
    endif()
    if(TARGET PhysicsJolt)
        if(PHYSICS_STATICLIB)
            add_executable(PhysicsContraptionJoltTest
                "${PROJECT_SOURCE_DIR}/tests/PhysicsContraptionTest.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(PhysicsContraptionJoltTest PRIVATE
                ${texture_test_libraries}
                PhysicsJolt Jolt)
        else()
            add_executable(PhysicsContraptionJoltTest
                "${PROJECT_SOURCE_DIR}/tests/PhysicsContraptionTest.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt/JoltPhysicsWorld.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt/JoltDebugDraw.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(PhysicsContraptionJoltTest PRIVATE
                ${texture_test_libraries}
                Jolt)
        endif()
        set_target_properties(PhysicsContraptionJoltTest PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        target_compile_definitions(PhysicsContraptionJoltTest PRIVATE TEST_USE_JOLT)
        target_include_directories(PhysicsContraptionJoltTest PRIVATE
            "${PROJECT_SOURCE_DIR}/ParaEngine"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Core"
            "${PROJECT_SOURCE_DIR}/ParaEngine/util"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Framework/Interface"
            "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt")
        add_test(NAME physics_contraption_jolt_unit COMMAND PhysicsContraptionJoltTest)

        if(PHYSICS_STATICLIB)
            add_executable(VehiclePhysicsJoltTest
                "${PROJECT_SOURCE_DIR}/tests/VehiclePhysicsTest.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(VehiclePhysicsJoltTest PRIVATE
                ${texture_test_libraries}
                PhysicsJolt Jolt)
        else()
            add_executable(VehiclePhysicsJoltTest
                "${PROJECT_SOURCE_DIR}/tests/VehiclePhysicsTest.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt/JoltPhysicsWorld.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt/JoltDebugDraw.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(VehiclePhysicsJoltTest PRIVATE
                ${texture_test_libraries}
                Jolt)
        endif()
        set_target_properties(VehiclePhysicsJoltTest PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        target_compile_definitions(VehiclePhysicsJoltTest PRIVATE TEST_USE_JOLT)
        target_include_directories(VehiclePhysicsJoltTest PRIVATE
            "${PROJECT_SOURCE_DIR}/ParaEngine"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Core"
            "${PROJECT_SOURCE_DIR}/ParaEngine/util"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Framework/Interface"
            "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt")
        add_test(NAME vehicle_physics_jolt_unit COMMAND VehiclePhysicsJoltTest)
    endif()
    if(TARGET PhysicsBT AND TARGET PhysicsJolt)
        if(PHYSICS_STATICLIB)
            add_executable(PhysicsBenchmarkAndSeamTest
                "${PROJECT_SOURCE_DIR}/tests/PhysicsBenchmarkAndSeamTest.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(PhysicsBenchmarkAndSeamTest PRIVATE
                ${texture_test_libraries}
                PhysicsBT BulletDynamics BulletCollision LinearMath BulletSoftBody
                PhysicsJolt Jolt)
        else()
            add_executable(PhysicsBenchmarkAndSeamTest
                "${PROJECT_SOURCE_DIR}/tests/PhysicsBenchmarkAndSeamTest.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT/ParaPhysicsWorld.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT/PhysicsDebugDraw.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt/JoltPhysicsWorld.cpp"
                "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt/JoltDebugDraw.cpp"
                headless_platform_stubs.cpp)
            target_link_libraries(PhysicsBenchmarkAndSeamTest PRIVATE
                ${texture_test_libraries}
                BulletDynamics BulletCollision LinearMath BulletSoftBody
                Jolt)
        endif()
        set_target_properties(PhysicsBenchmarkAndSeamTest PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        target_include_directories(PhysicsBenchmarkAndSeamTest PRIVATE
            "${PROJECT_SOURCE_DIR}/ParaEngine"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Core"
            "${PROJECT_SOURCE_DIR}/ParaEngine/util"
            "${PROJECT_SOURCE_DIR}/ParaEngine/Framework/Interface"
            "${PROJECT_SOURCE_DIR}/Plugins/PhysicsBT"
            "${PROJECT_SOURCE_DIR}/Plugins/PhysicsJolt"
            "${BULLET_PHYSICS_SOURCE_DIR}/src")
        add_test(NAME physics_benchmark_seam_unit COMMAND PhysicsBenchmarkAndSeamTest)
    endif()
    # Pull in the registry before its null factory on single-pass static linkers.
    if(UNIX AND NOT APPLE AND TARGET RenderSystemNull AND TARGET RenderSystemRHICore)
        foreach(test_target VehiclePhysicsJoltTest VehiclePhysicsTest PhysicsContraptionJoltTest)
            if(TARGET ${test_target})
                target_link_libraries(${test_target} PRIVATE RenderSystemRHICore RenderSystemNull)
            endif()
        endforeach()
    endif()
    if(WIN32 AND TARGET RenderSystemD3D12)
        add_executable(test_d3d12_dynamic_buffer test_d3d12_dynamic_buffer.cpp headless_platform_stubs.cpp)
        target_include_directories(test_d3d12_dynamic_buffer PRIVATE "${PROJECT_SOURCE_DIR}/RenderSystem")
        target_link_libraries(test_d3d12_dynamic_buffer PRIVATE RenderSystemD3D12 ${texture_test_libraries} d3dcompiler)
        if(TARGET RenderSystemD3D11)
            target_compile_definitions(test_d3d12_dynamic_buffer PRIVATE TEST_D3D11_FALLBACK)
            target_link_libraries(test_d3d12_dynamic_buffer PRIVATE RenderSystemD3D11)
            add_test(NAME d3d12_incomplete_pack_fallback COMMAND test_d3d12_dynamic_buffer --test-incomplete-pack)
            add_test(NAME d3d11_forced_warp COMMAND test_d3d12_dynamic_buffer --d3d11-warp)
            set_tests_properties(d3d12_incomplete_pack_fallback d3d11_forced_warp PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
        endif()
        add_test(NAME d3d12_dynamic_buffer_gpu COMMAND test_d3d12_dynamic_buffer)
        add_test(NAME d3d12_hdr_warmup_unit COMMAND test_d3d12_dynamic_buffer --test-hdr-warmup)
        add_test(NAME d3d12_texture_upload_gpu COMMAND test_d3d12_dynamic_buffer --test-texture-upload)
        add_test(NAME d3d12_texture_upload_warp COMMAND test_d3d12_dynamic_buffer --test-texture-upload --d3d12-warp)
        set_tests_properties(d3d12_texture_upload_gpu d3d12_texture_upload_warp PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
        add_test(NAME d3d12_sm6_gpu COMMAND test_d3d12_dynamic_buffer --test-sm6)
        add_test(NAME d3d12_sm6_warp COMMAND test_d3d12_dynamic_buffer --test-sm6 --d3d12-warp)
        set_tests_properties(d3d12_sm6_gpu d3d12_sm6_warp PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
        foreach(phase IN ITEMS reclaim texture submit resize)
            add_test(NAME d3d12_hardware_loss_${phase}
                COMMAND test_d3d12_dynamic_buffer --test-hardware-loss ${phase})
            set_tests_properties(d3d12_hardware_loss_${phase} PROPERTIES
                SKIP_RETURN_CODE 77 TIMEOUT 60 RESOURCE_LOCK d3d12_device_loss_log)
        endforeach()
        add_test(NAME d3d12_device_removed_warp COMMAND test_d3d12_dynamic_buffer --test-device-removed --d3d12-warp)
        set_tests_properties(d3d12_device_removed_warp PROPERTIES RESOURCE_LOCK d3d12_device_loss_log)
        set_tests_properties(d3d12_dynamic_buffer_gpu d3d12_device_removed_warp PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    endif()
    if(WIN32 AND TARGET RenderSystemD3D12 AND BLOCK_SKY_DXC)
        add_executable(test_block_sky_dxr test_block_sky_dxr.cpp headless_platform_stubs.cpp)
        target_include_directories(test_block_sky_dxr PRIVATE "${PROJECT_SOURCE_DIR}/RenderSystem")
        target_link_libraries(test_block_sky_dxr PRIVATE RenderSystemD3D12 ${texture_test_libraries})
        add_test(NAME block_sky_dxr_gpu COMMAND test_block_sky_dxr)
        set_tests_properties(block_sky_dxr_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    endif()
elseif(NPLRUNTIME_SERVER AND NOT EMSCRIPTEN AND TARGET ParaEngine)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(test_npl_server test_npl_server.cpp headless_platform_stubs.cpp)
        target_link_libraries(test_npl_server PRIVATE RenderSystemRHICore RenderSystemNull ParaEngine dl)
        add_test(NAME npl_server_unit COMMAND test_npl_server)
        set_tests_properties(npl_server_unit PROPERTIES TIMEOUT 25)
        if(TARGET ParaEngineServer AND NOT CMAKE_CROSSCOMPILING)
            find_package(Python3 3.7 QUIET COMPONENTS Interpreter)
            if(Python3_Interpreter_FOUND)
                add_test(NAME linux_server_lifecycle
                    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/../tests/linux/test_server_lifecycle.py"
                            "$<TARGET_FILE:ParaEngineServer>")
                set_tests_properties(linux_server_lifecycle PROPERTIES TIMEOUT 180)
            endif()
        endif()
    endif()
    add_executable(ParticleAndParaxTest "${PROJECT_SOURCE_DIR}/tests/ParticleAndParaxTest.cpp" headless_platform_stubs.cpp)
    target_link_libraries(ParticleAndParaxTest PRIVATE RenderSystemRHICore RenderSystemNull ParaEngine)
    if(MAC_SERVER)
        target_link_libraries(ParticleAndParaxTest PRIVATE "-framework CoreFoundation" "-framework CoreServices")
    elseif(UNIX AND NOT APPLE)
        target_link_libraries(ParticleAndParaxTest PRIVATE dl)
    endif()
    add_test(NAME particle_and_parax_unit COMMAND ParticleAndParaxTest)
endif()
