#include "go_collector.h"
#include "benchmark.h"
#include "workloads.h"

#include <cstring>

int main(int argc, char** argv)
{
    go_port::GoCollector collector;
    if (argc > 1 && std::strcmp(argv[1], "--benchmark") == 0)
        return comparison::RunBenchmark(collector, argc - 1, argv + 1);
    return comparison::RunConformance(collector, argc, argv);
}
