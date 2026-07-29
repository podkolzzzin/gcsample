#include "go_cshared_collector.h"

#include "libgcsample_native_go.h"

#include <cstdlib>
#include <cstring>
#include <limits>

namespace go_cshared_adapter
{
namespace
{

uint64_t ReadMemoryLimit()
{
    const char* text = std::getenv("GCSAMPLE_MEMORY_LIMIT");
    if (text == NULL || *text == '\0')
        return 0;
    char* end = NULL;
    unsigned long long value = std::strtoull(text, &end, 10);
    return end == text || *end != '\0'
        ? 0
        : static_cast<uint64_t>(value);
}

} // namespace

GoCSharedCollector::GoCSharedCollector()
{
    GoGCConfigure(ReadMemoryLimit());
}

const char* GoCSharedCollector::Name() const
{
    return "native-go-c-shared-handle-adapter";
}

comparison::Capabilities GoCSharedCollector::GetCapabilities() const
{
    comparison::Capabilities result = {
        false,
        false,
        true,
        false,
        false
    };
    return result;
}

comparison::TypeToken GoCSharedCollector::DefineType(
    const comparison::TypeSpec& spec)
{
    if (spec.pointerFields == 2 &&
        spec.scalarBytes == sizeof(uint64_t) &&
        !spec.finalizable)
        return comparison::TypeToken{1};
    if (spec.pointerFields == 0 &&
        spec.scalarBytes == 3 * sizeof(uint64_t) &&
        !spec.finalizable)
        return comparison::TypeToken{2};
    return comparison::TypeToken{0};
}

comparison::MutatorToken GoCSharedCollector::AttachMutator()
{
    return comparison::MutatorToken{1};
}

void GoCSharedCollector::DetachMutator(comparison::MutatorToken)
{
}

void GoCSharedCollector::Poll(comparison::MutatorToken)
{
    GoGCPoll();
}

comparison::RootToken GoCSharedCollector::Allocate(
    comparison::MutatorToken mutator,
    comparison::TypeToken type)
{
    if (mutator.value != 1)
        return comparison::RootToken{0};
    if (type.value == 1)
        return comparison::RootToken{
            static_cast<uint64_t>(GoGCNodeNew())};
    if (type.value == 2)
        return comparison::RootToken{
            static_cast<uint64_t>(GoGCPointerFreeNew())};
    return comparison::RootToken{0};
}

comparison::RootToken GoCSharedCollector::Load(
    comparison::MutatorToken mutator,
    comparison::RootToken owner,
    size_t pointerField)
{
    if (mutator.value != 1 ||
        pointerField > std::numeric_limits<uint32_t>::max())
        return comparison::RootToken{0};
    return comparison::RootToken{
        static_cast<uint64_t>(GoGCNodeLoad(
            static_cast<uintptr_t>(owner.value),
            static_cast<uint32_t>(pointerField)))
    };
}

bool GoCSharedCollector::Store(
    comparison::MutatorToken mutator,
    comparison::RootToken owner,
    size_t pointerField,
    comparison::RootToken value)
{
    return mutator.value == 1 &&
        pointerField <= std::numeric_limits<uint32_t>::max() &&
        GoGCNodeStore(
            static_cast<uintptr_t>(owner.value),
            static_cast<uint32_t>(pointerField),
            static_cast<uintptr_t>(value.value)) != 0;
}

void GoCSharedCollector::ReleaseRoot(
    comparison::MutatorToken mutator,
    comparison::RootToken root)
{
    if (mutator.value == 1)
        GoGCHandleRelease(static_cast<uintptr_t>(root.value));
}

comparison::WeakToken GoCSharedCollector::MakeWeak(comparison::RootToken)
{
    return comparison::WeakToken{0};
}

bool GoCSharedCollector::WeakAlive(comparison::WeakToken) const
{
    return false;
}

void GoCSharedCollector::ReleaseWeak(comparison::WeakToken)
{
}

size_t GoCSharedCollector::DrainFinalizers(
    std::vector<comparison::ObjectIdentity>*)
{
    return 0;
}

comparison::ObjectIdentity GoCSharedCollector::Identity(
    comparison::RootToken) const
{
    return comparison::ObjectIdentity{0};
}

comparison::ObjectIdentity GoCSharedCollector::Identity(
    comparison::WeakToken) const
{
    return comparison::ObjectIdentity{0};
}

bool GoCSharedCollector::Collect(
    comparison::MutatorToken mutator,
    comparison::CollectionKind kind)
{
    if (mutator.value != 1 || kind != comparison::CollectionKind::Full)
        return false;
    GoGCCollect();
    return true;
}

bool GoCSharedCollector::CollectionInProgress() const
{
    return false;
}

comparison::Metrics GoCSharedCollector::GetMetrics() const
{
    GoGCMetrics native;
    std::memset(&native, 0, sizeof(native));
    GoGCReadMetrics(&native);
    comparison::Metrics result;
    std::memset(&result, 0, sizeof(result));
    result.available =
        comparison::MetricAllocationCount |
        comparison::MetricAllocatedBytes |
        comparison::MetricCollectionCount |
        comparison::MetricLiveObjects |
        comparison::MetricLiveBytes |
        comparison::MetricPauseTime |
        comparison::MetricPacerState |
        comparison::MetricMemoryLimit;
    result.allocationCount = native.mallocs;
    result.allocatedBytes = native.total_alloc;
    result.collectionCount = native.num_gc;
    result.liveObjects = native.heap_objects;
    result.liveBytes = native.heap_alloc;
    result.totalPauseNanoseconds = native.pause_total_ns;
    result.heapGoalBytes = native.next_gc;
    result.triggerBytes = 0;
    result.memoryLimitBytes = native.memory_limit;
    return result;
}

bool GoCSharedCollector::ValidateHeap(std::string*) const
{
    return true;
}

} // namespace go_cshared_adapter
