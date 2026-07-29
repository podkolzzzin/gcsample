find_program(GCSAMPLE_GO_EXECUTABLE go REQUIRED)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR
        "The optional Go c-shared adapter is currently validated on Linux only.")
endif()

set(GO_CSHARED_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/native_go")
set(GO_CSHARED_LIBRARY
    "${CMAKE_CURRENT_BINARY_DIR}/libgcsample_native_go${CMAKE_SHARED_LIBRARY_SUFFIX}")
set(GO_CSHARED_HEADER
    "${CMAKE_CURRENT_BINARY_DIR}/libgcsample_native_go.h")

add_custom_command(
    OUTPUT "${GO_CSHARED_LIBRARY}" "${GO_CSHARED_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -E env
        CGO_ENABLED=1
        "${GCSAMPLE_GO_EXECUTABLE}" build
        -buildmode=c-shared
        -o "${GO_CSHARED_LIBRARY}"
        .
    WORKING_DIRECTORY "${GO_CSHARED_SOURCE_DIR}"
    DEPENDS
        "${GO_CSHARED_SOURCE_DIR}/go.mod"
        "${GO_CSHARED_SOURCE_DIR}/main.go"
    VERBATIM)

add_custom_target(go_cshared_runtime
    DEPENDS "${GO_CSHARED_LIBRARY}" "${GO_CSHARED_HEADER}")

add_executable(go_cshared_conformance
    main.cpp
    go_cshared_collector.cpp
    "${GO_CSHARED_HEADER}")
add_dependencies(go_cshared_conformance go_cshared_runtime)
target_include_directories(go_cshared_conformance PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${PROJECT_SOURCE_DIR}/comparison")
target_compile_features(go_cshared_conformance PRIVATE cxx_std_11)
target_link_libraries(go_cshared_conformance PRIVATE
    gc_comparison_workloads
    "${GO_CSHARED_LIBRARY}")
set_target_properties(go_cshared_conformance PROPERTIES
    BUILD_RPATH "$ORIGIN")

if(BUILD_TESTING)
    foreach(scenario IN ITEMS
            replace old-chain-churn dead-bursts pointer-free-bursts
            growing-chain write-churn)
        add_test(
            NAME "go-cshared.benchmark-${scenario}"
            COMMAND go_cshared_conformance --benchmark
                --scenario "${scenario}" --operations 10000 --anchors 128)
        set_tests_properties("go-cshared.benchmark-${scenario}" PROPERTIES
            PASS_REGULAR_EXPRESSION
                "\"scenario\":\"${scenario}\"")
    endforeach()
endif()
