if((LINUX OR WIN32 OR (APPLE AND NOT IOS)) AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "OHOS")
    include(${PROJECT_SOURCE_DIR}/cmake/ConfigBoost.cmake)
    find_package(Boost COMPONENTS filesystem REQUIRED)
    include_directories("${Boost_INCLUDE_DIRS}")
    add_executable(embed-resource  embedresource.cpp embedresource.h README.md)
    target_link_libraries(embed-resource ${Boost_FILESYSTEM_LIBRARY} ${Boost_SYSTEM_LIBRARY})
    set(EMBED_RES_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR} PARENT_SCOPE)
endif()

## embed with absolute path
function(embed_resources_abs out_var)
    set(result)
    if(ANDROID OR EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "OHOS" OR
       (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CROSSCOMPILING))
        if( ${CMAKE_HOST_SYSTEM_NAME} STREQUAL "Windows")
            set(TOOL ${PROJECT_SOURCE_DIR}/externals/EmbedResource/prebuild/win32/embed-resource.exe)
        elseif (${CMAKE_HOST_SYSTEM_NAME} STREQUAL "Darwin")
            set(TOOL ${PROJECT_SOURCE_DIR}/externals/EmbedResource/prebuild/osx/embed-resource)
        elseif (${CMAKE_HOST_SYSTEM_NAME} STREQUAL "Linux")
            set(TOOL ${PROJECT_SOURCE_DIR}/externals/EmbedResource/prebuild/linux/embed-resource)
        endif()
    elseif(IOS)
        set(TOOL ${PROJECT_SOURCE_DIR}/externals/EmbedResource/prebuild/osx/embed-resource)
    else()
        set(TOOL embed-resource)
    endif()
    #message("Tool:" ${TOOL})
    foreach(in_f ${ARGN})
        set(src_f ${in_f})
		get_filename_component(filename ${src_f} NAME)
        set(out_f "${CMAKE_CURRENT_BINARY_DIR}/resource_embedded/${filename}.cxx")
        add_custom_command(OUTPUT ${out_f}
                COMMAND ${TOOL} ${out_f} ${src_f}
                DEPENDS ${in_f}
                COMMENT "Building binary file for embedding ${out_f}")
        list(APPEND result "${out_f}")
    endforeach()
    set(${out_var} "${result}" PARENT_SCOPE)
endfunction()

IF(MSVC)
	# Statically link MSVC runtime for all configurations 
	# Debug: /MTd (MultiThreadedDebug), Release: /MT (MultiThreaded)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
ENDIF()


# 独立编译
#project(EmbedResource)
#include_directories("/mnt/d/workspace/emscripten/boost_1_70_0")
#add_executable(embed-resource  embedresource.cpp embedresource.h README.md)
#target_link_libraries(embed-resource /mnt/d/workspace/emscripten/boost_1_70_0/stage/lib/libboost_filesystem.a /mnt/d/workspace/emscripten/boost_1_70_0/stage/lib/libboost_system.a)

