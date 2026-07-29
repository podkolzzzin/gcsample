cmake_minimum_required(VERSION 3.26)
project(clrgcsample)

option(
    GCSAMPLE_BUILD_GO_CSHARED
    "Build the optional benchmark-only native Go c-shared adapter"
    OFF)

## Configure CLR build environment
## The runtime build scripts detect the native host OS and architecture. Cross
## compilation remains possible by passing CLR_CMAKE_TARGET_OS and
## CLR_CMAKE_TARGET_ARCH explicitly.
set(
    DOTNET_RUNTIME_REPO
    "${CMAKE_CURRENT_LIST_DIR}/../runtime"
    CACHE PATH
    "Path to a dotnet/runtime checkout (tested with v10.0.1)"
)

if(NOT EXISTS "${DOTNET_RUNTIME_REPO}/src/coreclr/gc/gc.cpp")
    message(FATAL_ERROR
        "dotnet/runtime was not found at ${DOTNET_RUNTIME_REPO}. "
        "Clone tag v10.0.1 beside this repository or pass "
        "-DDOTNET_RUNTIME_REPO=/path/to/runtime.")
endif()

set(CLR_ENG_NATIVE_DIR ${DOTNET_RUNTIME_REPO}/eng/native)
set(CLR_SRC_NATIVE_DIR ${DOTNET_RUNTIME_REPO}/src/coreclr/native)
include(${CLR_ENG_NATIVE_DIR}/configurepaths.cmake)
include(${CLR_ENG_NATIVE_DIR}/configurecompiler.cmake)

# For these definition to works, sample should be improved to
# contain custom heap implementation.
#include(${DOTNET_RUNTIME_REPO}/src/coreclr/clrdefinitions.cmake)
#set_target_definitions_to_custom_os_and_arch("win_x64")

include_directories("${CLR_SRC_NATIVE_DIR}")
include_directories("${CLR_SRC_NATIVE_DIR}/inc")

if(CLR_CMAKE_TARGET_UNIX)
    # clock_gettime, nanosleep, pthread extensions, and related declarations
    # used by the runtime's native PAL are hidden under strict C11 otherwise.
    add_compile_definitions(_GNU_SOURCE)
endif()

add_subdirectory(${CLR_SRC_NATIVE_DIR}/minipal shared_minipal)
add_subdirectory(${DOTNET_RUNTIME_REPO}/src/coreclr/minipal minipal)

set(CLR_GC_SOURCES ${DOTNET_RUNTIME_REPO}/src/coreclr/gc)

include_directories(${CLR_GC_SOURCES})
include_directories(${CLR_GC_SOURCES}/env)
add_compile_definitions(FEATURE_NATIVEAOT)
add_compile_definitions(FEATURE_USE_SOFTWARE_WRITE_WATCH_FOR_GC_HEAP)

set(SHARED_GC_SOURCES
    # GC sources
    ${CLR_GC_SOURCES}/gceventstatus.cpp
    ${CLR_GC_SOURCES}/gcconfig.cpp
    ${CLR_GC_SOURCES}/gccommon.cpp
    ${CLR_GC_SOURCES}/gceewks.cpp
    ${CLR_GC_SOURCES}/gchandletable.cpp
    ${CLR_GC_SOURCES}/gcscan.cpp
    ${CLR_GC_SOURCES}/gcwks.cpp
    ${CLR_GC_SOURCES}/gcload.cpp
    ${CLR_GC_SOURCES}/handletable.cpp
    ${CLR_GC_SOURCES}/handletablecache.cpp
    ${CLR_GC_SOURCES}/handletablecore.cpp
    ${CLR_GC_SOURCES}/handletablescan.cpp
    ${CLR_GC_SOURCES}/objecthandle.cpp
    ${CLR_GC_SOURCES}/softwarewritewatch.cpp
)

if (CLR_CMAKE_TARGET_ARCH_AMD64)
  set ( SHARED_GC_SOURCES
    ${SHARED_GC_SOURCES}
    ${CLR_GC_SOURCES}/vxsort/isa_detection.cpp
    ${CLR_GC_SOURCES}/vxsort/do_vxsort_avx2.cpp
    ${CLR_GC_SOURCES}/vxsort/do_vxsort_avx512.cpp
    ${CLR_GC_SOURCES}/vxsort/machine_traits.avx2.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/bitonic_sort.AVX2.int64_t.generated.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/bitonic_sort.AVX2.int32_t.generated.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/bitonic_sort.AVX512.int64_t.generated.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/bitonic_sort.AVX512.int32_t.generated.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/avx2_load_mask_tables.cpp
)
  if(CLR_CMAKE_TARGET_UNIX)
    foreach(vxsort_source IN LISTS SHARED_GC_SOURCES)
      if(vxsort_source MATCHES "/vxsort/")
        set_source_files_properties(${vxsort_source} PROPERTIES COMPILE_FLAGS -mavx2)
      endif()
    endforeach()
  endif()
endif (CLR_CMAKE_TARGET_ARCH_AMD64)

if(CLR_CMAKE_TARGET_ARCH_ARM64 AND CLR_CMAKE_TARGET_WIN32)
  set ( SHARED_GC_SOURCES
    ${SHARED_GC_SOURCES}
    ${CLR_GC_SOURCES}/vxsort/isa_detection.cpp
    ${CLR_GC_SOURCES}/vxsort/do_vxsort_neon.cpp
    ${CLR_GC_SOURCES}/vxsort/machine_traits.neon.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/bitonic_sort.NEON.uint32_t.generated.cpp
    ${CLR_GC_SOURCES}/vxsort/smallsort/bitonic_sort.scalar.uint64_t.generated.cpp
)
endif(CLR_CMAKE_TARGET_ARCH_ARM64 AND CLR_CMAKE_TARGET_WIN32)

if(CLR_CMAKE_TARGET_WIN32)
  set (GC_LINK_LIBRARIES
    ${STATIC_MT_CRT_LIB}
    ${STATIC_MT_VCRT_LIB}
    kernel32.lib
    advapi32.lib
    minipal
  )
endif(CLR_CMAKE_TARGET_WIN32)

add_definitions(-DVERIFY_HEAP)

if(CLR_CMAKE_TARGET_WIN32)
    list(APPEND SHARED_GC_SOURCES
        ${CLR_GC_SOURCES}/windows/gcenv.windows.cpp)
    add_definitions(-DUNICODE)
    add_compile_definitions(NOMINMAX)
else()
    # Probe Unix facilities and generate config.gc.h in this build tree.
    include(${CLR_GC_SOURCES}/unix/configure.cmake)
    include_directories(${CMAKE_CURRENT_BINARY_DIR})
    list(APPEND SHARED_GC_SOURCES
        ${CLR_GC_SOURCES}/unix/gcenv.unix.cpp
        ${CLR_GC_SOURCES}/unix/numasupport.cpp
        ${CLR_GC_SOURCES}/unix/events.cpp
        ${CLR_GC_SOURCES}/unix/cgroup.cpp)
endif()

include(CTest)
find_package(Threads REQUIRED)
add_subdirectory(comparison)
add_subdirectory(minimal)
add_subdirectory(dotnet_adapter)
add_subdirectory(go_port)
if(GCSAMPLE_BUILD_GO_CSHARED)
    add_subdirectory(go_cshared_adapter)
endif()
