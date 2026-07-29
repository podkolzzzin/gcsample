#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace comparison
{

struct MutatorToken
{
    uint64_t value;
};

struct TypeToken
{
    uint64_t value;
};

struct RootToken
{
    uint64_t value;
};

struct WeakToken
{
    uint64_t value;
};

struct ObjectIdentity
{
    uint64_t value;
};

struct TypeSpec
{
    std::string name;
    size_t pointerFields;
    size_t scalarBytes;
    bool finalizable;

    TypeSpec() :
        pointerFields(0),
        scalarBytes(0),
        finalizable(false)
    {
    }

    TypeSpec(
        const std::string& typeName,
        size_t pointers,
        size_t scalars,
        bool hasFinalizer = false) :
        name(typeName),
        pointerFields(pointers),
        scalarBytes(scalars),
        finalizable(hasFinalizer)
    {
    }
};

enum class CollectionKind
{
    Full,
    Young
};

struct Capabilities
{
    bool movesObjects;
    bool generations;
    bool concurrentMark;
    bool weakReferences;
    bool finalization;
};

struct Metrics
{
    uint64_t available;
    uint64_t allocationCount;
    uint64_t allocatedBytes;
    uint64_t collectionCount;
    uint64_t reclaimedObjects;
    uint64_t reclaimedBytes;
    uint64_t liveObjects;
    uint64_t liveBytes;
    uint64_t markWorkBytes;
    uint64_t assistWorkBytes;
    uint64_t totalAssistNanoseconds;
    uint64_t totalPauseNanoseconds;
    uint64_t scavengedBytes;
    uint64_t markStealCount;
    uint64_t heapGoalBytes;
    uint64_t triggerBytes;
    uint64_t memoryLimitBytes;
    uint64_t peakHeapBytes;
    uint64_t smallAllocationCacheHits;
    uint64_t smallAllocationRefills;
    uint64_t fastSmallAllocations;
};

enum MetricAvailability : uint64_t
{
    MetricAllocationCount = uint64_t(1) << 0,
    MetricAllocatedBytes = uint64_t(1) << 1,
    MetricCollectionCount = uint64_t(1) << 2,
    MetricReclaimedObjects = uint64_t(1) << 3,
    MetricReclaimedBytes = uint64_t(1) << 4,
    MetricLiveObjects = uint64_t(1) << 5,
    MetricLiveBytes = uint64_t(1) << 6,
    MetricMarkWorkBytes = uint64_t(1) << 7,
    MetricAssistWorkBytes = uint64_t(1) << 8,
    MetricAssistTime = uint64_t(1) << 9,
    MetricPauseTime = uint64_t(1) << 10,
    MetricScavengedBytes = uint64_t(1) << 11,
    MetricMarkStealCount = uint64_t(1) << 12,
    MetricPacerState = uint64_t(1) << 13,
    MetricPeakHeapBytes = uint64_t(1) << 14,
    MetricMemoryLimit = uint64_t(1) << 15,
    MetricSmallAllocationCache = uint64_t(1) << 16,
    MetricFastAllocation = uint64_t(1) << 17
};

// Stable root and weak tokens are deliberately distinct from object addresses.
// This lets one operation stream target both compacting and non-moving heaps.
class Collector
{
public:
    virtual ~Collector() {}

    virtual const char* Name() const = 0;
    virtual Capabilities GetCapabilities() const = 0;

    virtual TypeToken DefineType(const TypeSpec& spec) = 0;
    // Mutator tokens are thread-affine. Poll is the cooperative safepoint at
    // which an adapter may relinquish per-thread allocator/GC ownership.
    virtual MutatorToken AttachMutator() = 0;
    virtual void DetachMutator(MutatorToken mutator) = 0;
    virtual void Poll(MutatorToken mutator) = 0;

    // Allocation returns an explicitly rooted object. Root tokens belong to
    // the mutator that created them; generation checking keeps released tokens
    // stale even when an implementation reuses the underlying root slot.
    virtual RootToken Allocate(MutatorToken mutator, TypeToken type) = 0;
    virtual RootToken Load(
        MutatorToken mutator,
        RootToken owner,
        size_t pointerField) = 0;
    virtual bool Store(
        MutatorToken mutator,
        RootToken owner,
        size_t pointerField,
        RootToken value) = 0;
    virtual void ReleaseRoot(MutatorToken mutator, RootToken root) = 0;

    virtual WeakToken MakeWeak(RootToken root) = 0;
    virtual bool WeakAlive(WeakToken weak) const = 0;
    virtual void ReleaseWeak(WeakToken weak) = 0;
    virtual size_t DrainFinalizers(
        std::vector<ObjectIdentity>* finalized) = 0;

    virtual ObjectIdentity Identity(RootToken root) const = 0;
    virtual ObjectIdentity Identity(WeakToken weak) const = 0;
    virtual bool Collect(MutatorToken mutator, CollectionKind kind) = 0;
    // Diagnostic synchronization hook used only by concurrent correctness
    // workloads, not by timed measurements.
    virtual bool CollectionInProgress() const = 0;
    virtual Metrics GetMetrics() const = 0;
    virtual bool ValidateHeap(std::string* error) const = 0;
};

inline bool IsNull(RootToken value)
{
    return value.value == 0;
}

} // namespace comparison
