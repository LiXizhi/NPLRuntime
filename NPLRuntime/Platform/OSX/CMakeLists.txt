# Title: Mac Cmake Lists
# Author(s): kkvskkkk, big
# CreateDate: 2018.11.02
# ModifyDate: 2021.10.09

include(${PROJECT_SOURCE_DIR}/cmake/ucm.cmake)

# set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
# set(CMAKE_BUILD "@executable_path/../Frameworks")

ucm_add_dirs(src TO OSX_SRC RECURSIVE ADDITIONAL_EXT mm m)
ucm_add_dirs(xib TO XIB_FILES RECURSIVE ADDITIONAL_EXT xib)

set(channel_id $ENV{channel_id})
message("current channel id is: ${channel_id}")

set(RESOURCE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/res)
set(ASSETS_FILES ${CMAKE_CURRENT_SOURCE_DIR}/assets)

if (channel_id STREQUAL "papa")
    set(INFO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/papa_Info.plist)
    set(ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/papa_icon/icon.icns)
elseif(channel_id STREQUAL "431")
    set(INFO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/edu_Info.plist)
    set(ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/edu_icon/icon.icns)
elseif(channel_id STREQUAL "universal")
    set(INFO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist)
    set(ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/icon/icon.icns)
elseif(channel_id STREQUAL "universal_papa")
    set(INFO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/papa_Info.plist)
    set(ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/papa_icon/icon.icns)
else()
    set(INFO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist)
    set(ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/icon/icon.icns)
endif()

set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Deployment target for OSX" FORCE)
set(CMAKE_XCODE_ATTRIBUTE_STRIP_STYLE "non-global" CACHE STRING "Non-Global Symbols" FORCE)
# set(IMAGES_FILE ${CMAKE_CURRENT_SOURCE_DIR}/Images.xcassets)

add_executable(Paracraft ${OSX_SRC}
    ${RESOURCE_FILES}
    ${ASSETS_FILES}
    ${IMAGES_FILE}
    ${XIB_FILES}
    ${ICON_FILE}
)

set_source_files_properties(${RESOURCE_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/res)
set_source_files_properties(${ASSETS_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/assets)
set_source_files_properties(${XIB_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/xib)
set_source_files_properties(${ICON_FILE} PROPERTIES MACOSX_PACKAGE_LOCATION .)
# set_source_files_properties(${IMAGES_FILE} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Images.cassets)

target_compile_definitions(Paracraft PUBLIC PLATFORM_MAC)

set(RESOURCE_LIST ${RESOURCE_FILES} ${ASSETS_FILES} ${XIB_FILES} ${ICON_FILE})

if (channel_id STREQUAL "universal")
    set(development_team "3FHAD7P7A5")
    set(entitlements ${CMAKE_CURRENT_SOURCE_DIR}/universal_Paracraft.entitlements)
    set(product_name "Paracraft")
elseif (channel_id STREQUAL "universal_papa")
    set(development_team "5QLPT4C3EB")
    set(entitlements ${CMAKE_CURRENT_SOURCE_DIR}/universal_Paracraft.entitlements)
    set(product_name "帕帕奇遇记")
elseif (channel_id STREQUAL "papa")
    set(development_team "5QLPT4C3EB")
    set(entitlements ${CMAKE_CURRENT_SOURCE_DIR}/papa_Paracraft.entitlements)
    set(product_name "帕帕奇遇记")
elseif (channel_id STREQUAL "431")
    set(development_team "5QLPT4C3EB")
    set(entitlements ${CMAKE_CURRENT_SOURCE_DIR}/papa_Paracraft.entitlements)
    set(product_name "帕拉卡智慧教育客户端")
else()
    set(development_team "3FHAD7P7A5")
    set(entitlements ${CMAKE_CURRENT_SOURCE_DIR}/Paracraft.entitlements)
    set(product_name "Paracraft")
endif()

# Inherit the toolchain's Release flags. Forcing -O0 into the global cache here
# also disables optimization in ParaEngine and the renderer targets.

# Share the developer's certificate across clean build trees and generators.
set(identity_file "$ENV{HOME}/.config/paracraft/macos-signing-identity")
if (NOT DEFINED PARACRAFT_MACOS_SIGN_IDENTITY AND EXISTS "${identity_file}")
    file(READ "${identity_file}" local_identity)
    string(STRIP "${local_identity}" local_identity)
    string(LENGTH "${local_identity}" identity_length)
    if (NOT identity_length EQUAL 40 OR NOT local_identity MATCHES "^[0-9A-Fa-f]+$")
        message(FATAL_ERROR "Expected a certificate SHA-1 fingerprint in ${identity_file}")
    endif()
endif()
set(PARACRAFT_MACOS_SIGN_IDENTITY "${local_identity}" CACHE STRING
    "Desktop development signing identity (empty uses the generator's default)")

if(NPL_OSX_ARCHS)
    string(REPLACE ";" " " OSX_XCODE_ARCHS "${CMAKE_OSX_ARCHITECTURES}")
else()
    set(OSX_XCODE_ARCHS "arm64 x86_64")
endif()

set_target_properties(Paracraft PROPERTIES 
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST ${INFO_FILE}
    # MACOSX_BUNDLE_ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/icon.icns
    XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "Mac Developer"
    XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
    XCODE_ATTRIBUTE_DEVELOPMENT_TEAM ${development_team}
    XCODE_ATTRIBUTE_PRODUCT_NAME ${product_name}
    # XCODE_ATTRIBUTE_OTHER_CODE_SIGNING_FLAGS "--deep" [DO THIS MANUTALLY IN SETTINGS IF SANDBOX IS ENABLED!]
    XCODE_ATTRIBUTE_INSTALL_PATH "$(LOCAL_APPS_DIR)"
    XCODE_ATTRIBUTE_SKIP_INSTALL "No"
    # XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
    RESOURCE "${RESOURCE_LIST}"
    INSTALL_RPATH "@executable_path/../Frameworks/"
    XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS ${entitlements}
    BUILD_WITH_INSTALL_RPATH TRUE
    XCODE_ATTRIBUTE_ARCHS "${OSX_XCODE_ARCHS}"
)

if (PARACRAFT_MACOS_SIGN_IDENTITY)
    set_target_properties(Paracraft PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Manual"
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "${PARACRAFT_MACOS_SIGN_IDENTITY}"
        XCODE_ATTRIBUTE_DEVELOPMENT_TEAM ""
    )
endif()

target_include_directories(Paracraft PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_library(COCOA_LIBRARY Cocoa required)
find_library(OPENGL_LIBRARY OpenGL)
find_library(METAL_LIBRARY Metal)
find_library(QUARTZCORE_LIBRARY QuartzCore)
find_library(WebView WebKit)
# find_library(AUTHENTICATION_SERVICES AuthenticationServices)
find_library(AVFAudio AVFAudio)
find_library(IOKit IOKit)
find_library(CoreBluetooth CoreBluetooth)

set(OSX_RHI_LIBS RenderSystemRHICore RenderSystemNull RenderSystemOpenGL)
if(NPLRUNTIME_ENABLE_METAL AND TARGET RenderSystemMetal)
    list(APPEND OSX_RHI_LIBS RenderSystemMetal ${METAL_LIBRARY} ${QUARTZCORE_LIBRARY})
    target_compile_definitions(Paracraft PRIVATE PARA_RHI_HAS_METAL)
endif()

target_link_libraries(Paracraft PUBLIC
    ${OSX_RHI_LIBS}
    ParaEngine
    ${COCOA_LIBRARY}
    ${OPENGL_LIBRARY}
    ${WebView}
    ${AVFAudio}
    # ${AUTHENTICATION_SERVICES}
    ${IOKit}
    ${CoreBluetooth}
)

# no longer needed for luajit2.1, only needed or luajit 2.0
#set(CMAKE_EXE_LINKER_FLAGS "-pagezero_size 10000 -image_base 100000000 ${CMAKE_EXE_LINKER_FLAGS}")

set(APP_PATH "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIGURATION>/Paracraft.app")
set(DYLIB_PATH "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/$<CONFIGURATION>")
set(DEST_FRAMEWORK_PATH "${APP_PATH}/Contents/Frameworks")

if (NOT SQLITE_STATICLIB)
    add_dependencies(Paracraft ParaSqlite)
	set(LIBSQLITE_DYPATH "${DYLIB_PATH}/libParaSqlite.dylib")
    set(LIBSQLITE_DYNAME "libParaSqlite.dylib")

	add_custom_command(TARGET Paracraft POST_BUILD
        COMMAND ${CMAKE_COMMAND} ARGS -E copy "${LIBSQLITE_DYPATH}" "${DEST_FRAMEWORK_PATH}/${LIBSQLITE_DYNAME}"
		MAIN_DEPENDENCY Paracraft
		DEPENDS "${LIBSQLITE_DYPATH}"
	)
endif ()

if (NPLRUNTIME_AUDIO AND NOT AUDIO_STATICLIB)
    add_dependencies(Paracraft cAudioEngine)

    set(LIBSAUDIO_DYPATH "${DYLIB_PATH}/libcAudioEngine.dylib")
    set(LIBSAUDIO_DYNAME "libcAudioEngine.dylib")

    add_custom_command(TARGET Paracraft POST_BUILD
        COMMAND ${CMAKE_COMMAND} ARGS -E copy "${LIBSAUDIO_DYPATH}" "${DEST_FRAMEWORK_PATH}/${LIBSAUDIO_DYNAME}"
        MAIN_DEPENDENCY Paracraft
        DEPENDS "${LIBSAUDIO_DYPATH}" cAudioEngine
    )
endif ()

if (NPLRUNTIME_PHYSICS AND NOT PHYSICS_STATICLIB)
    if (TARGET PhysicsBT)
        add_dependencies(Paracraft PhysicsBT)
        set(LIBSPHYSICS_DYPATH "${DYLIB_PATH}/libPhysicsBT.dylib")
        set(LIBSPHYSICS_DYNAME "libPhysicsBT.dylib")
        add_custom_command(TARGET Paracraft POST_BUILD
            COMMAND ${CMAKE_COMMAND} ARGS -E copy "${LIBSPHYSICS_DYPATH}" "${DEST_FRAMEWORK_PATH}/${LIBSPHYSICS_DYNAME}"
            MAIN_DEPENDENCY Paracraft
            DEPENDS "${LIBSPHYSICS_DYPATH}" PhysicsBT
        )
    endif ()
    if (TARGET PhysicsJolt)
        add_dependencies(Paracraft PhysicsJolt)
        set(LIBSPHYSICS_JOLT_DYPATH "${DYLIB_PATH}/libPhysicsJolt.dylib")
        set(LIBSPHYSICS_JOLT_DYNAME "libPhysicsJolt.dylib")
        add_custom_command(TARGET Paracraft POST_BUILD
            COMMAND ${CMAKE_COMMAND} ARGS -E copy "${LIBSPHYSICS_JOLT_DYPATH}" "${DEST_FRAMEWORK_PATH}/${LIBSPHYSICS_JOLT_DYNAME}"
            MAIN_DEPENDENCY Paracraft
            DEPENDS "${LIBSPHYSICS_JOLT_DYPATH}" PhysicsJolt
        )
    endif ()
endif ()

if (NPL_HAS_DESKTOP_MUJOCO)
    add_custom_command(TARGET Paracraft POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:mujoco::mujoco>"
            "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Frameworks/$<TARGET_SONAME_FILE_NAME:mujoco::mujoco>"
        COMMAND /bin/ln -sf
            "$<TARGET_SONAME_FILE_NAME:mujoco::mujoco>"
            "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Frameworks/$<TARGET_LINKER_FILE_NAME:mujoco::mujoco>"
        COMMENT "Bundling MuJoCo dylib into Paracraft.app/Contents/Frameworks"
    )
endif ()

if (NPL_HAS_DESKTOP_ONNXRUNTIME)
    add_custom_command(TARGET Paracraft POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:onnxruntime::onnxruntime>"
            "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Frameworks/$<TARGET_FILE_NAME:onnxruntime::onnxruntime>"
        COMMAND /bin/sh -c "cd '$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Frameworks' && if [ '$<TARGET_FILE_NAME:onnxruntime::onnxruntime>' != 'libonnxruntime$<$<CONFIG:Debug>:_d>.dylib' ]; then ln -sf '$<TARGET_FILE_NAME:onnxruntime::onnxruntime>' 'libonnxruntime$<$<CONFIG:Debug>:_d>.dylib'; fi && if [ '$<TARGET_FILE_NAME:onnxruntime::onnxruntime>' != 'libonnxruntime$<$<CONFIG:Debug>:_d>.1.dylib' ]; then ln -sf '$<TARGET_FILE_NAME:onnxruntime::onnxruntime>' 'libonnxruntime$<$<CONFIG:Debug>:_d>.1.dylib'; fi"
        COMMENT "Bundling ONNX Runtime dylib into Paracraft.app/Contents/Frameworks"
    )
endif ()

if (NOT CMAKE_GENERATOR STREQUAL "Xcode")
    # CMake can regenerate the bundle plist without rebuilding any object files.
    # Run the post-link plist updates and signing step when that happens, too.
    set_property(TARGET Paracraft APPEND PROPERTY LINK_DEPENDS
        "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Info.plist")
    set(sign_identity "${PARACRAFT_MACOS_SIGN_IDENTITY}")
    if (NOT sign_identity)
        set(sign_identity "-")
    endif()
    add_custom_command(TARGET Paracraft POST_BUILD
        COMMAND /usr/bin/plutil -replace CFBundleExecutable -string "Paracraft" "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Info.plist"
        COMMAND /usr/bin/plutil -replace CFBundleName -string "${product_name}" "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Info.plist"
        COMMAND /usr/bin/plutil -replace LSMinimumSystemVersion -string "${CMAKE_OSX_DEPLOYMENT_TARGET}" "$<TARGET_BUNDLE_DIR:Paracraft>/Contents/Info.plist"
        COMMAND /usr/bin/codesign --force --deep --sign "${sign_identity}" "$<TARGET_BUNDLE_DIR:Paracraft>"
        COMMENT "Updating Info.plist and signing Paracraft.app for macOS"
        VERBATIM
    )
endif ()

# if (NOT LUA_STATICLIB)
# 	get_property(LUA_LIB_LIST GLOBAL PROPERTY "LUA_LIB_LIST" )

# 	foreach(luaLibName ${LUA_LIB_LIST})
# 		set(LIBLUA_DYPATH "${DYLIB_PATH}/lib${luaLibName}.dylib")
# 		add_custom_command(TARGET Paracraft POST_BUILD 
# 			COMMAND ${CMAKE_COMMAND} ARGS -E copy "${LIBLUA_DYPATH}" "${DEST_FRAMEWORK_PATH}/lib${luaLibName}.dylib"
# 			DEPENDS "${LIBLUA_DYPATH}"  
# 		)
# 	endforeach(luaLibName ${LUA_LIB_LIST})

# endif()
