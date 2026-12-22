#Boost
################################



set(Boost_Version 1.73.0)

if (NOT DEFINED BOOST_ROOT)
	if ("$ENV{BOOST_ROOT}" STRGREATER "")
		set(BOOST_ROOT $ENV{BOOST_ROOT})
		string(REPLACE "\\" "/" BOOST_ROOT ${BOOST_ROOT})
	else()
		set(Boost_Path boost_1_73_0)
		set(BOOST_ROOT ${PROJECT_SOURCE_DIR}/externals/boost/prebuild/src/${Boost_Path})
	endif()
endif()

if(IOS)
	if (PLATFORM STREQUAL "SIMULATOR")
		set(BOOST_LIBRARYDIR ${BOOST_ROOT}/iphonesim-build/stage/lib)
	elseif(PLATFORM STREQUAL "OS")
		set(BOOST_LIBRARYDIR ${BOOST_ROOT}/iphone-build/stage/lib)
	endif() 
	
	set(Boost_INCLUDE_DIR ${BOOST_ROOT})
	set(Boost_LIBRARY_DIR ${BOOST_LIBRARYDIR})
elseif(APPLE)
	set(BOOST_LIBRARYDIR ${BOOST_ROOT}/macos-build/stage/lib)
	
	set(Boost_INCLUDE_DIR ${BOOST_ROOT})
	set(Boost_LIBRARY_DIR ${BOOST_LIBRARYDIR})
elseif(WIN32 AND NOT ANDROID)
	if( CMAKE_SIZEOF_VOID_P EQUAL 8 )
		set(BOOST_LIBRARYDIR ${BOOST_ROOT}/build_win32/stage/x64/lib)	
	else()
		set(BOOST_LIBRARYDIR ${BOOST_ROOT}/build_win32/stage/x86/lib)	
	endif()
elseif(ANDROID)
	set(BOOST_LIBRARYDIR ${BOOST_ROOT}/android-build/stage/${CMAKE_ANDROID_ARCH_ABI}/lib)
	
	set(Boost_INCLUDE_DIR ${BOOST_ROOT})
	set(Boost_LIBRARY_DIR ${BOOST_LIBRARYDIR})
elseif(EMSCRIPTEN)
	if(NOT BOOST_LIBRARYDIR)
		set(BOOST_LIBRARYDIR ${BOOST_ROOT}/stage/lib)
	endif()
	
	set(Boost_INCLUDE_DIR ${BOOST_ROOT})
	set(Boost_LIBRARY_DIR ${BOOST_LIBRARYDIR})
else()
	message(STATUS "BOOST_ROOT  is at: ${BOOST_ROOT}")
endif()


set(Boost_USE_MULTITHREADED ON)
if (NPL_LINUX_ARM64_CLIENT)
    # openKylin ships non-PIC static Boost archives that cannot be linked into
    # a position-independent executable. Allow custom PIC builds to opt in.
    option(Boost_USE_STATIC_LIBS "Link a locally built PIC static Boost" OFF)
else()
    set(Boost_USE_STATIC_LIBS ON)
endif()
# set(Boost_DEBUG ON)

if (MSVC)
	set(Boost_USE_STATIC_RUNTIME ON)
else()
	set(Boost_USE_STATIC_RUNTIME OFF)
endif()

# Add more boost components here. Boost 1.65.1 or above is recommended. 1.55 is minimum for server build

if(IOS)
	find_host_package(
		Boost 1.74.0 REQUIRED
		COMPONENTS thread date_time filesystem chrono regex serialization iostreams log 
	)
elseif(APPLE)
	find_package(
		Boost 1.74.0 REQUIRED 
		COMPONENTS thread date_time filesystem chrono regex serialization iostreams log
	)
elseif(EMSCRIPTEN)
	# For Emscripten, we only need headers, not libraries, so skip find_package
	# Just ensure Boost_INCLUDE_DIR is set above
	if (NOT Boost_INCLUDE_DIR)
		message(FATAL_ERROR "BOOST_ROOT must be defined for Emscripten builds")
	endif()
else()
	# Galaxy Kylin Desktop V10.1 ships the 1.71 ARM64 libraries.
	set(_npl_boost_min 1.74.0)
	if(NPL_LINUX_ARM64_CLIENT)
		set(_npl_boost_min 1.71.0)
	endif()
	find_package(
		Boost ${_npl_boost_min} REQUIRED
		COMPONENTS thread date_time filesystem chrono regex serialization iostreams log locale
	) 
	unset(_npl_boost_min)
endif()

# message(STATUS "BOOST_INCLUDE_DIR:" ${Boost_INCLUDE_DIR})
# message(STATUS "BOOST_LIBS:" ${Boost_LIBRARIES} )
