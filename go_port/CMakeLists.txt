add_library(go_gc_port STATIC
    go_collector.cpp)

target_include_directories(go_gc_port PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/comparison)
target_compile_features(go_gc_port PUBLIC cxx_std_11)

add_executable(go_gc_conformance
    main.cpp)
target_link_libraries(go_gc_conformance PRIVATE
    go_gc_port
    gc_comparison_workloads)

if(BUILD_TESTING)
    set(GO_GC_SCENARIOS
        chain
        self-reference
        unreachable-cycle
        shared-subgraph
        deep-graph
        wide-graph
        allocation-pressure
        large-objects
        irregular-graph
        pointer-churn-during-mark
        live-set-collapse
        constrained-memory
        finalization
        root-token-reuse
        multi-mutator)
    foreach(scenario IN LISTS GO_GC_SCENARIOS)
        add_test(NAME "go-port.${scenario}" COMMAND go_gc_conformance "${scenario}")
        set_tests_properties("go-port.${scenario}" PROPERTIES
            PASS_REGULAR_EXPRESSION "PASS ${scenario}.*Done")
    endforeach()
    set_tests_properties("go-port.constrained-memory" PROPERTIES
        ENVIRONMENT "GCSAMPLE_MEMORY_LIMIT=67108864")

    foreach(scenario IN ITEMS
            replace old-chain-churn dead-bursts pointer-free-bursts
            growing-chain write-churn)
        add_test(
            NAME "go-port.benchmark-${scenario}"
            COMMAND go_gc_conformance --benchmark
                --scenario "${scenario}" --operations 10000 --anchors 128)
        set_tests_properties("go-port.benchmark-${scenario}" PROPERTIES
            PASS_REGULAR_EXPRESSION
                "\"scenario\":\"${scenario}\"")
    endforeach()
endif()
