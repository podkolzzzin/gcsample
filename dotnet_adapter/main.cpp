#include "dotnet_collector.h"
#include "benchmark.h"
#include "workloads.h"

#include <cstring>

int main(int argc, char** argv)
{
    dotnet_adapter::DotNetCollector collector;
    if (argc > 1 && std::strcmp(argv[1], "--benchmark") == 0)
        return comparison::RunBenchmark(collector, argc - 1, argv + 1);
    return comparison::RunConformance(collector, argc, argv);
}
