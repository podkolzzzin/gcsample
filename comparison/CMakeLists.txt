add_library(gc_comparison_workloads STATIC
    benchmark.cpp
    workloads.cpp)

target_include_directories(gc_comparison_workloads PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR})

target_compile_features(gc_comparison_workloads PUBLIC cxx_std_11)
target_link_libraries(gc_comparison_workloads PUBLIC Threads::Threads)
