cmake_minimum_required(VERSION 3.20)
project(NplOceWin64 LANGUAGES C CXX)
get_filename_component(OCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
get_filename_component(RT_ROOT "${OCE_ROOT}/../../.." ABSOLUTE)
set(DEP "${OCE_ROOT}/NplOce-Deps/libs")
set(SRC "${OCE_ROOT}/NplOce")
if(MSVC AND MSVC_CXX_ARCHITECTURE_ID STREQUAL "x64")
    set(client_build build-win64)
    set(plugin_dir bin64)
elseif(MSVC AND MSVC_CXX_ARCHITECTURE_ID STREQUAL "X86")
    set(client_build build-win32)
    set(plugin_dir plugins)
else()
    message(FATAL_ERROR "Windows x86 or x64 MSVC is required")
endif()
set(LUA_LIB "${RT_ROOT}/${client_build}/lib/Release/lua.lib" CACHE FILEPATH "Matching client import library")
if(NOT EXISTS "${DEP}/oce/CMakeLists.txt" OR NOT EXISTS "${SRC}/src/NplOceScripting.cpp")
    message(FATAL_ERROR "Clone NplOce and NplOce-Deps under ${OCE_ROOT} before building")
endif()
if(NOT EXISTS "${LUA_LIB}")
    message(FATAL_ERROR "Build the ${MSVC_CXX_ARCHITECTURE_ID} client first or provide -DLUA_LIB=<path to its lua.lib>")
endif()
find_path(BOOST_INCLUDE_DIR boost/version.hpp
    HINTS "${BOOST_ROOT}" ENV BOOST_ROOT "${RT_ROOT}/bin/boost"
    PATH_SUFFIXES include REQUIRED)

# NplOce-Deps disables optimization for OCE release builds to avoid crashes.
# MSVC ignores the upstream -O0 flag, so supply its equivalent here.
set(CMAKE_C_FLAGS_RELEASE "/Od /DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "/Od /DNDEBUG")
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
set(OCE_USE_STATIC_MSVC_RUNTIME ON CACHE BOOL "")
foreach(opt OCE_VISUALISATION OCE_DATAEXCHANGE OCE_OCAF OCE_ENABLE_DEB_FLAG OCE_TESTING OCE_BUILD_SHARED_LIB OCE_MULTITHREADED_BUILD OCE_USE_PCH OCE_DRAW)
    set(${opt} OFF CACHE BOOL "")
endforeach()
set(OCE_COPY_HEADERS_BUILD ON CACHE BOOL "")
set(OCE_NO_LIBRARY_VERSION ON CACHE BOOL "")
add_compile_definitions(_CRT_SECURE_NO_WARNINGS _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS)
add_compile_options(/bigobj /wd4819 /wd4996 /wd4244 /wd4267)
add_subdirectory("${DEP}/oce" oce EXCLUDE_FROM_ALL)

# Text primitives use HarfBuzz and FreeType. Avoid machine-specific optional codecs.
foreach(pkg ZLIB BZip2 PNG HarfBuzz)
    set(CMAKE_DISABLE_FIND_PACKAGE_${pkg} ON)
endforeach()
set(BUILD_SHARED_LIBS OFF)
add_subdirectory("${DEP}/freetype2" freetype EXCLUDE_FROM_ALL)
set(CROSS_PLATFORM ON)
set(FREETYPE_INCLUDE_DIRS "${DEP}/freetype2/include")
set(HB_HAVE_FREETYPE ON CACHE BOOL "")
add_subdirectory("${DEP}/harfbuzz" harfbuzz EXCLUDE_FROM_ALL)

set(ENGINE "${RT_ROOT}/NPLRuntime/ParaEngine")
file(GLOB_RECURSE bindings CONFIGURE_DEPENDS "${SRC}/src/*.cpp" "${SRC}/tolua/*.c")
list(REMOVE_ITEM bindings "${SRC}/src/main.cpp")
add_library(nploce SHARED "${CMAKE_CURRENT_LIST_DIR}/Plugin.cpp" ${bindings})
# ByteBuffer.h defines a byte macro. Parse std::byte before that header.
set_source_files_properties("${SRC}/src/nploce/ByteBuffer.cpp"
    "${SRC}/src/nploce/scene/io/ByteBufferChecker.cpp" PROPERTIES COMPILE_OPTIONS /FIcstddef)
target_compile_features(nploce PRIVATE cxx_std_17)
target_compile_definitions(nploce PRIVATE THREE_SEPARATE_COMPILATION BOOST_ALL_NO_LIB)
target_include_directories(nploce PRIVATE
    "${SRC}" "${SRC}/src" "${SRC}/tolua"
    "${BOOST_INCLUDE_DIR}" "${RT_ROOT}/NPLRuntime/externals/LuaJIT2_1/include"
    "${ENGINE}/Core" "${ENGINE}/Framework/Interface" "${ENGINE}/NPL"
    "${ENGINE}/renderer" "${ENGINE}/math" "${ENGINE}/util" "${ENGINE}/IO"
    "${CMAKE_BINARY_DIR}/oce/include" "${CMAKE_BINARY_DIR}/oce/build_inc"
    "${DEP}/oce/inc" "${DEP}/harfbuzz/src" "${DEP}/freetype2/include")
foreach(dir . shapes features scene scene/io json test math base sketcher)
    target_include_directories(nploce PRIVATE "${SRC}/src/nploce/${dir}")
endforeach()
target_link_libraries(nploce PRIVATE
    "${LUA_LIB}"
    harfbuzz freetype TKBO TKBool TKBRep TKernel TKFeat TKFillet TKG2d TKG3d TKGeomAlgo
    TKGeomBase TKHLR TKMath TKMesh TKOffset TKPrim TKShHealing TKTopAlgo TKXMesh)
install(TARGETS nploce RUNTIME DESTINATION ${plugin_dir} COMPONENT CAD)
