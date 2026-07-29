add_executable(dotnet_gc_conformance
    main.cpp
    dotnet_collector.cpp
    ${PROJECT_SOURCE_DIR}/minimal/gcenv.ee.cpp
    ${SHARED_GC_SOURCES})

target_include_directories(dotnet_gc_conformance PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/comparison
    ${PROJECT_SOURCE_DIR}/minimal)
target_compile_features(dotnet_gc_conformance PRIVATE cxx_std_11)
target_link_libraries(dotnet_gc_conformance PRIVATE
    gc_comparison_workloads
    Threads::Threads)

if(CLR_CMAKE_TARGET_WIN32)
    target_link_libraries(dotnet_gc_conformance PRIVATE ${GC_LINK_LIBRARIES})
else()
    target_link_libraries(dotnet_gc_conformance PRIVATE
        minipal
        coreclrminipal
        ${CMAKE_DL_LIBS})
endif()

if(BUILD_TESTING)
    set(DOTNET_COMMON_SCENARIOS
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
    foreach(scenario IN LISTS DOTNET_COMMON_SCENARIOS)
        add_test(NAME "dotnet-common.${scenario}" COMMAND dotnet_gc_conformance "${scenario}")
        set_tests_properties("dotnet-common.${scenario}" PROPERTIES
            PASS_REGULAR_EXPRESSION "PASS ${scenario}")
    endforeach()
    set_tests_properties("dotnet-common.constrained-memory" PROPERTIES
        ENVIRONMENT "GCSAMPLE_MEMORY_LIMIT=67108864")

    foreach(scenario IN ITEMS
            replace old-chain-churn dead-bursts pointer-free-bursts
            growing-chain write-churn)
        add_test(
            NAME "dotnet-common.benchmark-${scenario}"
            COMMAND dotnet_gc_conformance --benchmark
                --scenario "${scenario}" --operations 10000 --anchors 128)
        set_tests_properties("dotnet-common.benchmark-${scenario}" PROPERTIES
            PASS_REGULAR_EXPRESSION
                "\"scenario\":\"${scenario}\"")
    endforeach()
endif()
