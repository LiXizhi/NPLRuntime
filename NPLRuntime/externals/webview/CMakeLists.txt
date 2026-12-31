set(NPLRUNTIME_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")

if(NOT Boost_INCLUDE_DIRS)
	set(PROJECT_SOURCE_DIR "${NPLRUNTIME_ROOT_DIR}")
	include("${NPLRUNTIME_ROOT_DIR}/cmake/ConfigBoost.cmake")
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
	set(webview_arch x64)
else()
	set(webview_arch x86)
endif()

################################
# Developer sample. Build the webview target explicitly, outside the client bin directory.
################################
add_executable(webview EXCLUDE_FROM_ALL
	${CMAKE_CURRENT_SOURCE_DIR}/webview.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/main.cpp
)
set_target_properties(webview PROPERTIES
	WIN32_EXECUTABLE true
	EXCLUDE_FROM_DEFAULT_BUILD TRUE
	DEBUG_OUTPUT_NAME "webview_d"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>"
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/Debug"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/Release"
)
target_compile_definitions(webview PRIVATE
	_HAS_STD_BYTE=0
	_SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
)
if(MSVC)
	target_compile_options(webview PRIVATE /MP $<$<CONFIG:Release>:/GR->)
endif()
target_include_directories(webview PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/${webview_arch}/include")
target_link_libraries(webview PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/${webview_arch}/lib/WebView2LoaderStatic.lib"
	urlmon.lib
)

################################
# ParaWebView DLL for ParaEngine
################################
set(ParaEngineClient_SOURCE_DIR "${NPLRUNTIME_ROOT_DIR}/ParaEngine")
set(JSONCPP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../jsoncpp")
file(GLOB jsoncpp_headers "${JSONCPP_ROOT}/include/json/*.h")
file(GLOB jsoncpp_sources
	"${JSONCPP_ROOT}/src/lib_json/*.cpp"
	"${JSONCPP_ROOT}/src/lib_json/*.h"
	"${JSONCPP_ROOT}/src/lib_json/*.inl"
)

add_library(ParaWebView SHARED
	${jsoncpp_headers}
	${jsoncpp_sources}
	${CMAKE_CURRENT_SOURCE_DIR}/webview.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/paramain.cpp
)
set_target_properties(ParaWebView PROPERTIES DEBUG_POSTFIX "_d")
target_compile_definitions(ParaWebView PRIVATE
	_HAS_STD_BYTE=0
	_SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
)
if(MSVC)
	target_compile_options(ParaWebView PRIVATE /MP $<$<CONFIG:Release>:/GR->)
endif()
target_include_directories(ParaWebView PRIVATE
	"${ParaEngineClient_SOURCE_DIR}"
	"${ParaEngineClient_SOURCE_DIR}/Core"
	"${ParaEngineClient_SOURCE_DIR}/NPL"
	"${ParaEngineClient_SOURCE_DIR}/math"
	"${ParaEngineClient_SOURCE_DIR}/Framework/Interface"
	"${ParaEngineClient_SOURCE_DIR}/util"
	${Boost_INCLUDE_DIRS}
	"${JSONCPP_ROOT}/include"
	"${CMAKE_CURRENT_SOURCE_DIR}/${webview_arch}/include"
)
target_link_libraries(ParaWebView PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/${webview_arch}/lib/WebView2LoaderStatic.lib"
	urlmon.lib
)

# The bundled WebView2 loader imports an optional Windows 8 ETW API.
# Resolve it at first use so Windows 7 can still load and probe the plugin.
if(MSVC)
	foreach(target IN ITEMS webview ParaWebView)
		target_link_libraries(${target} PRIVATE delayimp)
		target_link_options(${target} PRIVATE /DELAYLOAD:advapi32.dll)
	endforeach()
endif()

ADD_CUSTOM_COMMAND(
	TARGET ParaWebView
	POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E make_directory ${OUTPUT_BIN_DIR}
	COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ParaWebView> ${OUTPUT_BIN_DIR}
)
