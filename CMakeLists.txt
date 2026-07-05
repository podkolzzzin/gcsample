cmake_minimum_required(VERSION 3.26)
project(clrgcsample)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

## Configure CLR build environment
## These lines given to CMake by .NET runtime build system
## and they are drive features which GC have if we uncomment
## include(../runtime/src/coreclr/clrdefinitions.cmake)
## line below. 
set(CLR_CMAKE_HOST_ARCH "x64")
set(CLR_CMAKE_TARGET_ARCH "x64")
set(CLR_CMAKE_TARGET_OS "windows")
# set(CLR_CMAKE_HOST_ARCH "arm64")
# set(CLR_CMAKE_TARGET_ARCH "arm64")
# set(CLR_CMAKE_TARGET_OS "linux")
# set(CLR_CMAKE_TARGET_OS "darwin")

set(DOTNET_RUNTIME_REPO ${CMAKE_CURRENT_LIST_DIR}/../runtime)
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

add_subdirectory(${CLR_SRC_NATIVE_DIR}/minipal shared_minipal)
add_subdirectory(${DOTNET_RUNTIME_REPO}/src/coreclr/minipal minipal)

set(CLR_GC_SOURCES ${DOTNET_RUNTIME_REPO}/src/coreclr/gc)

include_directories(${CLR_GC_SOURCES})
include_directories(${CLR_GC_SOURCES}/env)

set(SHARED_GC_SOURCES
    # Sample application source code.
    GCSample.cpp
    # GC environment customizations for your application.
    gcenv.ee.cpp
    # GC sources below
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

if (CLR_CMAKE_TARGET_ARCH_AMD64 AND CLR_CMAKE_TARGET_WIN32)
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
endif (CLR_CMAKE_TARGET_ARCH_AMD64 AND CLR_CMAKE_TARGET_WIN32)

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
    list(APPEND SHARED_GC_SOURCES
        ${CLR_GC_SOURCES}/unix/gcenv.unix.cpp)
endif()

add_subdirectory(minimal)
