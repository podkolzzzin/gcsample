#include "benchmark.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace comparison
{
namespace
{

enum class BenchmarkScenario
{
    Replace,
    OldChainChurn,
    DeadBursts,
    PointerFreeBursts,
    GrowingChain,
    WriteChurn
};

bool ParseCount(const char* text, size_t* value)
{
    char* end = NULL;
    unsigned long long parsed = std::strtoull(text, &end, 10);
    if (text == end || *end != '\0' || parsed == 0 || parsed > SIZE_MAX)
        return false;
    *value = static_cast<size_t>(parsed);
    return true;
}

bool ParseScenario(const char* text, BenchmarkScenario* scenario)
{
    const std::string value(text);
    if (value == "replace")
        *scenario = BenchmarkScenario::Replace;
    else if (value == "old-chain-churn")
        *scenario = BenchmarkScenario::OldChainChurn;
    else if (value == "dead-bursts")
        *scenario = BenchmarkScenario::DeadBursts;
    else if (value == "pointer-free-bursts")
        *scenario = BenchmarkScenario::PointerFreeBursts;
    else if (value == "growing-chain")
        *scenario = BenchmarkScenario::GrowingChain;
    else if (value == "write-churn")
        *scenario = BenchmarkScenario::WriteChurn;
    else
        return false;
    return true;
}

const char* ScenarioName(BenchmarkScenario scenario)
{
    switch (scenario)
    {
        case BenchmarkScenario::Replace:
            return "replace";
        case BenchmarkScenario::OldChainChurn:
            return "old-chain-churn";
        case BenchmarkScenario::DeadBursts:
            return "dead-bursts";
        case BenchmarkScenario::PointerFreeBursts:
            return "pointer-free-bursts";
        case BenchmarkScenario::GrowingChain:
            return "growing-chain";
        case BenchmarkScenario::WriteChurn:
            return "write-churn";
    }
    return "unknown";
}

struct ScenarioState
{
    std::vector<RootToken> anchors;
    RootToken oldChainHead;
    RootToken growingChainHead;

    ScenarioState() :
        oldChainHead{0},
        growingChainHead{0}
    {
    }
};

bool SetupScenario(
    Collector& collector,
    MutatorToken mutator,
    TypeToken nodeType,
    BenchmarkScenario scenario,
    size_t anchorCount,
    ScenarioState* state)
{
    if (scenario == BenchmarkScenario::Replace ||
        scenario == BenchmarkScenario::WriteChurn)
    {
        state->anchors.reserve(anchorCount);
        for (size_t i = 0; i < anchorCount; i++)
        {
            RootToken root = collector.Allocate(mutator, nodeType);
            if (root.value == 0)
                return false;
            state->anchors.push_back(root);
        }
    }
    else if (scenario == BenchmarkScenario::OldChainChurn)
    {
        for (size_t i = 0; i < anchorCount; i++)
        {
            RootToken value = collector.Allocate(mutator, nodeType);
            if (value.value == 0)
                return false;
            if (state->oldChainHead.value != 0)
            {
                if (!collector.Store(
                        mutator,
                        value,
                        0,
                        state->oldChainHead))
                    return false;
                collector.ReleaseRoot(mutator, state->oldChainHead);
            }
            state->oldChainHead = value;
        }
    }
    return true;
}

bool ExecuteScenario(
    Collector& collector,
    MutatorToken mutator,
    TypeToken nodeType,
    BenchmarkScenario scenario,
    size_t operationCount,
    size_t anchorCount,
    ScenarioState* state)
{
    std::vector<RootToken> burst;
    if (scenario == BenchmarkScenario::DeadBursts ||
        scenario == BenchmarkScenario::PointerFreeBursts)
        burst.reserve(anchorCount);

    for (size_t i = 0; i < operationCount; i++)
    {
        if (scenario == BenchmarkScenario::WriteChurn)
        {
            const size_t owner = i % anchorCount;
            const size_t target = (i * size_t(17) + 1) % anchorCount;
            if (!collector.Store(
                    mutator,
                    state->anchors[owner],
                    i & 1,
                    state->anchors[target]))
                return false;
            continue;
        }

        RootToken value = collector.Allocate(mutator, nodeType);
        if (value.value == 0)
            return false;

        if (scenario == BenchmarkScenario::Replace ||
            scenario == BenchmarkScenario::OldChainChurn)
        {
            const RootToken owner =
                scenario == BenchmarkScenario::Replace
                ? state->anchors[i % anchorCount]
                : state->oldChainHead;
            const size_t field =
                scenario == BenchmarkScenario::Replace ? i & 1 : 1;
            if (!collector.Store(mutator, owner, field, value))
                return false;
            collector.ReleaseRoot(mutator, value);
        }
        else if (scenario == BenchmarkScenario::DeadBursts ||
            scenario == BenchmarkScenario::PointerFreeBursts)
        {
            burst.push_back(value);
            if (burst.size() == anchorCount)
            {
                for (size_t j = 0; j < burst.size(); j++)
                    collector.ReleaseRoot(mutator, burst[j]);
                burst.clear();
            }
        }
        else
        {
            if (state->growingChainHead.value != 0)
            {
                if (!collector.Store(
                        mutator,
                        value,
                        0,
                        state->growingChainHead))
                    return false;
                collector.ReleaseRoot(mutator, state->growingChainHead);
            }
            state->growingChainHead = value;
        }
    }

    for (size_t i = 0; i < burst.size(); i++)
        collector.ReleaseRoot(mutator, burst[i]);
    return true;
}

void ReleaseScenario(
    Collector& collector,
    MutatorToken mutator,
    ScenarioState* state)
{
    for (size_t i = 0; i < state->anchors.size(); i++)
        collector.ReleaseRoot(mutator, state->anchors[i]);
    state->anchors.clear();
    if (state->growingChainHead.value != 0)
        collector.ReleaseRoot(mutator, state->growingChainHead);
    if (state->oldChainHead.value != 0)
        collector.ReleaseRoot(mutator, state->oldChainHead);
    state->growingChainHead.value = 0;
    state->oldChainHead.value = 0;
}

uint64_t PeakResidentBytes()
{
#ifdef _WIN32
    return 0;
#else
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0;
#ifdef __APPLE__
    return static_cast<uint64_t>(usage.ru_maxrss);
#else
    return static_cast<uint64_t>(usage.ru_maxrss) * 1024;
#endif
#endif
}

void PrintMetric(const char* name, const Metrics& metrics, uint64_t flag, uint64_t value)
{
    std::printf(",\"%s\":", name);
    if ((metrics.available & flag) != 0)
        std::printf("%llu", static_cast<unsigned long long>(value));
    else
        std::printf("null");
}

} // namespace

int RunBenchmark(Collector& collector, int argc, char** argv)
{
    size_t operationCount = 1000000;
    size_t anchorCount = 4096;
    BenchmarkScenario scenario = BenchmarkScenario::Replace;
    for (int i = 1; i < argc; i++)
    {
        if (std::string(argv[i]) == "--allocations" &&
            i + 1 < argc &&
            ParseCount(argv[++i], &operationCount))
            continue;
        if (std::string(argv[i]) == "--operations" &&
            i + 1 < argc &&
            ParseCount(argv[++i], &operationCount))
            continue;
        if (std::string(argv[i]) == "--anchors" &&
            i + 1 < argc &&
            ParseCount(argv[++i], &anchorCount))
            continue;
        if (std::string(argv[i]) == "--scenario" &&
            i + 1 < argc &&
            ParseScenario(argv[++i], &scenario))
            continue;
        std::fprintf(
            stderr,
            "usage: --benchmark [--scenario replace|old-chain-churn|dead-bursts|"
            "pointer-free-bursts|growing-chain|write-churn] "
            "[--operations N] [--anchors N]\n");
        return 2;
    }

    MutatorToken mutator = collector.AttachMutator();
    TypeSpec node = { "benchmark-node", 2, sizeof(uint64_t) };
    TypeToken nodeType = collector.DefineType(node);
    if (nodeType.value == 0)
        return 1;
    TypeSpec pointerFree = { "benchmark-pointer-free", 0, 3 * sizeof(uint64_t) };
    TypeToken pointerFreeType = collector.DefineType(pointerFree);
    if (pointerFreeType.value == 0)
        return 1;
    const TypeToken benchmarkType =
        scenario == BenchmarkScenario::PointerFreeBursts
        ? pointerFreeType
        : nodeType;

    const size_t warmOperations = std::min(operationCount, size_t(100000));
    const size_t warmAnchors = std::min(anchorCount, size_t(4096));
    ScenarioState warmState;
    if (!SetupScenario(
            collector,
            mutator,
            benchmarkType,
            scenario,
            warmAnchors,
            &warmState) ||
        !ExecuteScenario(
            collector,
            mutator,
            benchmarkType,
            scenario,
            warmOperations,
            warmAnchors,
            &warmState))
        return 1;
    ReleaseScenario(collector, mutator, &warmState);
    if (!collector.Collect(mutator, CollectionKind::Full))
        return 1;

    ScenarioState state;
    if (!SetupScenario(
            collector,
            mutator,
            benchmarkType,
            scenario,
            anchorCount,
            &state))
        return 1;

    // Normalize the starting generation/heap state. In particular, the replace
    // and write-churn scenarios model an established live set rather than
    // timing its promotion.
    if (!collector.Collect(mutator, CollectionKind::Full))
        return 1;

    const Metrics before = collector.GetMetrics();
    const std::clock_t cpuStart = std::clock();
    const std::chrono::steady_clock::time_point wallStart =
        std::chrono::steady_clock::now();

    if (!ExecuteScenario(
            collector,
            mutator,
            benchmarkType,
            scenario,
            operationCount,
            anchorCount,
            &state))
        return 1;

    if (!collector.Collect(mutator, CollectionKind::Full))
        return 1;
    const std::chrono::steady_clock::time_point wallEnd =
        std::chrono::steady_clock::now();
    const std::clock_t cpuEnd = std::clock();
    const Metrics after = collector.GetMetrics();

    const uint64_t wallNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            wallEnd - wallStart).count();
    const uint64_t cpuNanoseconds = static_cast<uint64_t>(
        (static_cast<double>(cpuEnd - cpuStart) / CLOCKS_PER_SEC) * 1000000000.0);
    const double throughput =
        wallNanoseconds == 0 ? 0 :
        static_cast<double>(operationCount) * 1000000000.0 / wallNanoseconds;
    const size_t timedAllocations =
        scenario == BenchmarkScenario::WriteChurn ? 0 : operationCount;
    const double allocationThroughput =
        wallNanoseconds == 0 ? 0 :
        static_cast<double>(timedAllocations) * 1000000000.0 / wallNanoseconds;
    const Capabilities capabilities = collector.GetCapabilities();

    std::printf(
        "{\"collector\":\"%s\",\"scenario\":\"%s\","
        "\"concurrent_mark\":%s,\"finalization\":%s,"
        "\"operations\":%llu,\"allocations\":%llu,\"anchors\":%llu,"
        "\"warmup_operations\":%llu,"
        "\"wall_ns\":%llu,\"cpu_ns\":%llu,\"peak_rss_bytes\":%llu,"
        "\"operations_per_second\":%.3f,\"allocations_per_second\":%.3f",
        collector.Name(),
        ScenarioName(scenario),
        capabilities.concurrentMark ? "true" : "false",
        capabilities.finalization ? "true" : "false",
        static_cast<unsigned long long>(operationCount),
        static_cast<unsigned long long>(timedAllocations),
        static_cast<unsigned long long>(anchorCount),
        static_cast<unsigned long long>(warmOperations),
        static_cast<unsigned long long>(wallNanoseconds),
        static_cast<unsigned long long>(cpuNanoseconds),
        static_cast<unsigned long long>(PeakResidentBytes()),
        throughput,
        allocationThroughput);
    PrintMetric(
        "collector_allocations",
        after,
        MetricAllocationCount,
        after.allocationCount - before.allocationCount);
    PrintMetric(
        "collections",
        after,
        MetricCollectionCount,
        after.collectionCount - before.collectionCount);
    PrintMetric(
        "reclaimed_objects",
        after,
        MetricReclaimedObjects,
        after.reclaimedObjects - before.reclaimedObjects);
    PrintMetric(
        "mark_work_bytes",
        after,
        MetricMarkWorkBytes,
        after.markWorkBytes - before.markWorkBytes);
    PrintMetric(
        "assist_work_bytes",
        after,
        MetricAssistWorkBytes,
        after.assistWorkBytes - before.assistWorkBytes);
    PrintMetric(
        "assist_ns",
        after,
        MetricAssistTime,
        after.totalAssistNanoseconds - before.totalAssistNanoseconds);
    PrintMetric(
        "pause_ns",
        after,
        MetricPauseTime,
        after.totalPauseNanoseconds - before.totalPauseNanoseconds);
    PrintMetric(
        "scavenged_bytes",
        after,
        MetricScavengedBytes,
        after.scavengedBytes - before.scavengedBytes);
    PrintMetric(
        "mark_steals",
        after,
        MetricMarkStealCount,
        after.markStealCount - before.markStealCount);
    PrintMetric(
        "heap_goal_bytes",
        after,
        MetricPacerState,
        after.heapGoalBytes);
    PrintMetric(
        "trigger_bytes",
        after,
        MetricPacerState,
        after.triggerBytes);
    PrintMetric(
        "memory_limit_bytes",
        after,
        MetricMemoryLimit,
        after.memoryLimitBytes);
    PrintMetric(
        "peak_heap_bytes",
        after,
        MetricPeakHeapBytes,
        after.peakHeapBytes);
    PrintMetric(
        "small_allocation_cache_hits",
        after,
        MetricSmallAllocationCache,
        after.smallAllocationCacheHits - before.smallAllocationCacheHits);
    PrintMetric(
        "small_allocation_refills",
        after,
        MetricSmallAllocationCache,
        after.smallAllocationRefills - before.smallAllocationRefills);
    PrintMetric(
        "fast_small_allocations",
        after,
        MetricFastAllocation,
        after.fastSmallAllocations - before.fastSmallAllocations);
    std::printf("}\n");

    ReleaseScenario(collector, mutator, &state);
    collector.Collect(mutator, CollectionKind::Full);
    collector.DetachMutator(mutator);
    return 0;
}

} // namespace comparison
