project(minimal)

set(SOURCES
    # Sample application source code.
    GCSample.cpp
    # GC environment customizations for your application.
    gcenv.ee.cpp
    # GC sources below
    ${SHARED_GC_SOURCES}
)

add_executable_clr(minimal
    ${SOURCES}
)

if(CLR_CMAKE_TARGET_WIN32)
    target_link_libraries(minimal PRIVATE ${GC_LINK_LIBRARIES})
endif()
