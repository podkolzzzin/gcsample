#include "benchmark.h"
#include "go_cshared_collector.h"

#include <cstdio>
#include <cstring>

int main(int argc, char** argv)
{
    if (argc <= 1 || std::strcmp(argv[1], "--benchmark") != 0)
    {
        std::fprintf(
            stderr,
            "go_cshared_conformance currently supports --benchmark only\n");
        return 2;
    }
    go_cshared_adapter::GoCSharedCollector collector;
    return comparison::RunBenchmark(collector, argc - 1, argv + 1);
}
