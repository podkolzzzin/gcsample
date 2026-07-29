project(minimal)

set(SOURCES
    # Sample application source code.
    GCSample.cpp
    # GC environment customizations for your application.
    gcenv.ee.cpp
    # GC sources below
    ${SHARED_GC_SOURCES}
)

add_executable(minimal
    ${SOURCES}
)

find_package(Threads REQUIRED)
target_link_libraries(minimal PRIVATE Threads::Threads)

if(CLR_CMAKE_TARGET_WIN32)
    target_link_libraries(minimal PRIVATE ${GC_LINK_LIBRARIES})
else()
    target_link_libraries(minimal PRIVATE minipal coreclrminipal ${CMAKE_DL_LIBS})
endif()

if(BUILD_TESTING)
    set(GC_SCENARIOS
        chain
        registered-root
        self-reference
        unreachable-cycle
        shared-subgraph
        deep-graph
        wide-graph
        generational-write-barrier
        allocation-pressure
        concurrent-mutators)
    foreach(scenario IN LISTS GC_SCENARIOS)
        add_test(NAME "minimal.${scenario}" COMMAND minimal "${scenario}")
        set_tests_properties("minimal.${scenario}" PROPERTIES
            PASS_REGULAR_EXPRESSION "PASS ${scenario}[\r\n]+Done")
    endforeach()
endif()
