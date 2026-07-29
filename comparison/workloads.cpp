#include "workloads.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace comparison
{
namespace
{

#define CHECK(test, expression) \
    do { if (!Check(!!(expression), test, #expression, __LINE__)) return false; } while (0)

class Suite
{
public:
    explicit Suite(Collector& collector) :
        collector_(collector),
        mutator_(collector_.AttachMutator())
    {
        TypeSpec node;
        node.name = "node";
        node.pointerFields = 2;
        node.scalarBytes = sizeof(uint64_t);
        nodeType_ = collector_.DefineType(node);
    }

    ~Suite()
    {
        collector_.DetachMutator(mutator_);
    }

    bool Chain()
    {
        const char* test = "chain";
        RootToken root = collector_.Allocate(mutator_, nodeType_);
        RootToken middle = collector_.Allocate(mutator_, nodeType_);
        RootToken leaf = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, root.value && middle.value && leaf.value);
        CHECK(test, collector_.Store(mutator_, root, 0, middle));
        CHECK(test, collector_.Store(mutator_, middle, 0, leaf));
        WeakToken weakRoot = collector_.MakeWeak(root);
        WeakToken weakMiddle = collector_.MakeWeak(middle);
        WeakToken weakLeaf = collector_.MakeWeak(leaf);
        collector_.ReleaseRoot(mutator_, middle);
        collector_.ReleaseRoot(mutator_, leaf);

        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, collector_.WeakAlive(weakRoot));
        CHECK(test, collector_.WeakAlive(weakMiddle));
        CHECK(test, collector_.WeakAlive(weakLeaf));
        RootToken loadedMiddle = collector_.Load(mutator_, root, 0);
        RootToken loadedLeaf = collector_.Load(mutator_, loadedMiddle, 0);
        CHECK(test, collector_.Identity(loadedMiddle).value == collector_.Identity(weakMiddle).value);
        CHECK(test, collector_.Identity(loadedLeaf).value == collector_.Identity(weakLeaf).value);
        collector_.ReleaseRoot(mutator_, loadedMiddle);
        collector_.ReleaseRoot(mutator_, loadedLeaf);

        collector_.ReleaseRoot(mutator_, root);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakRoot));
        CHECK(test, !collector_.WeakAlive(weakMiddle));
        CHECK(test, !collector_.WeakAlive(weakLeaf));
        collector_.ReleaseWeak(weakRoot);
        collector_.ReleaseWeak(weakMiddle);
        collector_.ReleaseWeak(weakLeaf);
        return Validate(test);
    }

    bool SelfReference()
    {
        const char* test = "self-reference";
        RootToken value = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, value.value);
        CHECK(test, collector_.Store(mutator_, value, 0, value));
        WeakToken weak = collector_.MakeWeak(value);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        RootToken loaded = collector_.Load(mutator_, value, 0);
        CHECK(test, collector_.Identity(loaded).value == collector_.Identity(value).value);
        collector_.ReleaseRoot(mutator_, loaded);
        collector_.ReleaseRoot(mutator_, value);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weak));
        collector_.ReleaseWeak(weak);
        return Validate(test);
    }

    bool UnreachableCycle()
    {
        const char* test = "unreachable-cycle";
        RootToken first = collector_.Allocate(mutator_, nodeType_);
        RootToken second = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, first.value && second.value);
        CHECK(test, collector_.Store(mutator_, first, 0, second));
        CHECK(test, collector_.Store(mutator_, second, 0, first));
        WeakToken weakFirst = collector_.MakeWeak(first);
        WeakToken weakSecond = collector_.MakeWeak(second);
        collector_.ReleaseRoot(mutator_, first);
        collector_.ReleaseRoot(mutator_, second);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakFirst));
        CHECK(test, !collector_.WeakAlive(weakSecond));
        collector_.ReleaseWeak(weakFirst);
        collector_.ReleaseWeak(weakSecond);
        return Validate(test);
    }

    bool SharedSubgraph()
    {
        const char* test = "shared-subgraph";
        RootToken root = collector_.Allocate(mutator_, nodeType_);
        RootToken left = collector_.Allocate(mutator_, nodeType_);
        RootToken right = collector_.Allocate(mutator_, nodeType_);
        RootToken shared = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, root.value && left.value && right.value && shared.value);
        CHECK(test, collector_.Store(mutator_, root, 0, left));
        CHECK(test, collector_.Store(mutator_, root, 1, right));
        CHECK(test, collector_.Store(mutator_, left, 0, shared));
        CHECK(test, collector_.Store(mutator_, right, 1, shared));
        WeakToken weakShared = collector_.MakeWeak(shared);
        collector_.ReleaseRoot(mutator_, left);
        collector_.ReleaseRoot(mutator_, right);
        collector_.ReleaseRoot(mutator_, shared);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, collector_.WeakAlive(weakShared));

        left = collector_.Load(mutator_, root, 0);
        right = collector_.Load(mutator_, root, 1);
        CHECK(test, collector_.Store(mutator_, left, 0, RootToken{0}));
        CHECK(test, collector_.Store(mutator_, right, 1, RootToken{0}));
        collector_.ReleaseRoot(mutator_, left);
        collector_.ReleaseRoot(mutator_, right);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakShared));
        collector_.ReleaseWeak(weakShared);
        collector_.ReleaseRoot(mutator_, root);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        return Validate(test);
    }

    bool DeepGraph()
    {
        const char* test = "deep-graph";
        const size_t nodeCount = 200000;
        RootToken root = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, root.value);
        for (size_t i = 1; i < nodeCount; i++)
        {
            RootToken node = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, node.value);
            CHECK(test, collector_.Store(mutator_, node, 0, root));
            collector_.ReleaseRoot(mutator_, root);
            root = node;
        }

        WeakToken weakRoot = collector_.MakeWeak(root);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        size_t visited = 0;
        RootToken current = root;
        while (!IsNull(current))
        {
            RootToken next = collector_.Load(mutator_, current, 0);
            if (current.value != root.value)
                collector_.ReleaseRoot(mutator_, current);
            current = next;
            visited++;
        }
        CHECK(test, visited == nodeCount);
        collector_.ReleaseRoot(mutator_, root);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakRoot));
        collector_.ReleaseWeak(weakRoot);
        return Validate(test);
    }

    bool WideGraph()
    {
        const char* test = "wide-graph";
        const size_t nodeCount = 32767;
        std::vector<RootToken> nodes;
        nodes.reserve(nodeCount);
        for (size_t i = 0; i < nodeCount; i++)
        {
            RootToken node = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, node.value);
            nodes.push_back(node);
        }
        for (size_t i = 0; i < nodeCount / 2; i++)
        {
            CHECK(test, collector_.Store(mutator_, nodes[i], 0, nodes[2 * i + 1]));
            CHECK(test, collector_.Store(mutator_, nodes[i], 1, nodes[2 * i + 2]));
        }
        WeakToken weakLeaf = collector_.MakeWeak(nodes.back());
        for (size_t i = 1; i < nodes.size(); i++)
            collector_.ReleaseRoot(mutator_, nodes[i]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, collector_.WeakAlive(weakLeaf));

        std::vector<RootToken> pending;
        pending.push_back(collector_.Load(mutator_, nodes[0], 0));
        pending.push_back(collector_.Load(mutator_, nodes[0], 1));
        size_t visited = 1;
        while (!pending.empty())
        {
            RootToken node = pending.back();
            pending.pop_back();
            CHECK(test, node.value);
            visited++;
            RootToken left = collector_.Load(mutator_, node, 0);
            RootToken right = collector_.Load(mutator_, node, 1);
            if (!IsNull(left))
                pending.push_back(left);
            if (!IsNull(right))
                pending.push_back(right);
            collector_.ReleaseRoot(mutator_, node);
        }
        CHECK(test, visited == nodeCount);
        collector_.ReleaseRoot(mutator_, nodes[0]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakLeaf));
        collector_.ReleaseWeak(weakLeaf);
        return Validate(test);
    }

    bool AllocationPressure()
    {
        const char* test = "allocation-pressure";
        const uint64_t collectionsBefore = collector_.GetMetrics().collectionCount;
        RootToken root = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, root.value);
        for (size_t i = 0; i < 500000; i++)
        {
            RootToken value = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, value.value);
            CHECK(test, collector_.Store(mutator_, root, i & 1, value));
            collector_.ReleaseRoot(mutator_, value);
        }
        CHECK(test, collector_.GetMetrics().collectionCount > collectionsBefore);
        WeakToken weakRoot = collector_.MakeWeak(root);
        collector_.ReleaseRoot(mutator_, root);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakRoot));
        collector_.ReleaseWeak(weakRoot);
        return Validate(test);
    }

    bool LargeObjects()
    {
        const char* test = "large-objects";
        TypeSpec scalarSpec = { "large-pointer-free", 0, 128 * 1024 };
        TypeToken scalarType = collector_.DefineType(scalarSpec);
        std::vector<WeakToken> scalarWeaks;
        for (size_t i = 0; i < 64; i++)
        {
            RootToken value = collector_.Allocate(mutator_, scalarType);
            CHECK(test, value.value);
            if ((i & 7) == 0)
                scalarWeaks.push_back(collector_.MakeWeak(value));
            collector_.ReleaseRoot(mutator_, value);
        }
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        for (size_t i = 0; i < scalarWeaks.size(); i++)
        {
            CHECK(test, !collector_.WeakAlive(scalarWeaks[i]));
            collector_.ReleaseWeak(scalarWeaks[i]);
        }

        const size_t pointerCount = 2048;
        TypeSpec denseSpec = { "large-pointer-dense", pointerCount, 0 };
        TypeToken denseType = collector_.DefineType(denseSpec);
        RootToken owner = collector_.Allocate(mutator_, denseType);
        CHECK(test, owner.value);
        WeakToken weakLast = { 0 };
        for (size_t i = 0; i < pointerCount; i++)
        {
            RootToken child = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, child.value);
            CHECK(test, collector_.Store(mutator_, owner, i, child));
            if (i + 1 == pointerCount)
                weakLast = collector_.MakeWeak(child);
            collector_.ReleaseRoot(mutator_, child);
        }
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, collector_.WeakAlive(weakLast));
        CHECK(test, collector_.Store(
            mutator_,
            owner,
            pointerCount - 1,
            RootToken{0}));
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakLast));
        collector_.ReleaseWeak(weakLast);
        collector_.ReleaseRoot(mutator_, owner);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        return Validate(test);
    }

    bool IrregularGraph()
    {
        const char* test = "irregular-graph";
        const size_t nodeCount = 8192;
        std::vector<RootToken> nodes;
        nodes.reserve(nodeCount);
        for (size_t i = 0; i < nodeCount; i++)
        {
            RootToken node = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, node.value);
            nodes.push_back(node);
        }
        uint64_t random = 0x9e3779b97f4a7c15ULL;
        for (size_t i = 0; i + 1 < nodeCount; i++)
        {
            CHECK(test, collector_.Store(mutator_, nodes[i], 0, nodes[i + 1]));
            random = random * 6364136223846793005ULL + 1442695040888963407ULL;
            CHECK(test, collector_.Store(
                mutator_,
                nodes[i],
                1,
                nodes[static_cast<size_t>(random % nodeCount)]));
        }
        CHECK(test, collector_.Store(mutator_, nodes.back(), 1, nodes[0]));
        WeakToken weakTail = collector_.MakeWeak(nodes.back());
        for (size_t i = 1; i < nodes.size(); i++)
            collector_.ReleaseRoot(mutator_, nodes[i]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, collector_.WeakAlive(weakTail));
        collector_.ReleaseRoot(mutator_, nodes[0]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakTail));
        collector_.ReleaseWeak(weakTail);
        return Validate(test);
    }

    bool PointerChurnDuringMark()
    {
        const char* test = "pointer-churn-during-mark";
        RootToken anchor = collector_.Allocate(mutator_, nodeType_);
        RootToken graph = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, anchor.value && graph.value);
        for (size_t i = 1; i < 50000; i++)
        {
            RootToken node = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, node.value);
            CHECK(test, collector_.Store(mutator_, node, 0, graph));
            collector_.ReleaseRoot(mutator_, graph);
            graph = node;
        }
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));

        std::atomic<bool> collectionDone(false);
        std::atomic<bool> collectionPassed(true);
        std::thread collectorThread;
        bool observedConcurrentMark = true;
        if (collector_.GetCapabilities().concurrentMark)
        {
            collectorThread = std::thread([&]() {
                MutatorToken collectorMutator = collector_.AttachMutator();
                if (!collector_.Collect(collectorMutator, CollectionKind::Full))
                    collectionPassed.store(false);
                collector_.DetachMutator(collectorMutator);
                collectionDone.store(true);
            });
            while (!collector_.CollectionInProgress() && !collectionDone.load())
                collector_.Poll(mutator_);
            observedConcurrentMark = collector_.CollectionInProgress();
        }

        RootToken latest = { 0 };
        const size_t churnCount = 20000;
        bool churnPassed = true;
        for (size_t i = 0; i < churnCount; i++)
        {
            collector_.Poll(mutator_);
            RootToken value = collector_.Allocate(mutator_, nodeType_);
            if (value.value == 0 ||
                !collector_.Store(mutator_, anchor, i & 1, value))
            {
                churnPassed = false;
                break;
            }
            if (latest.value != 0)
                collector_.ReleaseRoot(mutator_, latest);
            latest = value;
        }
        if (collectorThread.joinable())
            collectorThread.join();
        else
            CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, observedConcurrentMark);
        CHECK(test, churnPassed);
        CHECK(test, collectionPassed.load());

        RootToken loaded = collector_.Load(mutator_, anchor, (churnCount - 1) & 1);
        CHECK(test, loaded.value);
        CHECK(test, collector_.Identity(loaded).value == collector_.Identity(latest).value);
        collector_.ReleaseRoot(mutator_, loaded);
        collector_.ReleaseRoot(mutator_, latest);
        collector_.ReleaseRoot(mutator_, graph);
        collector_.ReleaseRoot(mutator_, anchor);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        return Validate(test);
    }

    bool LiveSetCollapse()
    {
        const char* test = "live-set-collapse";
        const size_t objectCount = 100000;
        std::vector<RootToken> roots;
        roots.reserve(objectCount);
        for (size_t i = 0; i < objectCount; i++)
        {
            RootToken value = collector_.Allocate(mutator_, nodeType_);
            CHECK(test, value.value);
            roots.push_back(value);
        }
        WeakToken sample = collector_.MakeWeak(roots[objectCount / 2]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, collector_.WeakAlive(sample));
        Metrics retained = collector_.GetMetrics();
        if ((retained.available & MetricLiveObjects) != 0)
            CHECK(test, retained.liveObjects >= objectCount);

        for (size_t i = 0; i < roots.size(); i++)
            collector_.ReleaseRoot(mutator_, roots[i]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(sample));
        Metrics collapsed = collector_.GetMetrics();
        if ((collapsed.available & MetricLiveObjects) != 0)
            CHECK(test, collapsed.liveObjects == 0);
        if ((collapsed.available & MetricScavengedBytes) != 0)
            CHECK(test, collapsed.scavengedBytes != 0);
        collector_.ReleaseWeak(sample);
        return Validate(test);
    }

    bool ConstrainedMemory()
    {
        const char* test = "constrained-memory";
        TypeSpec chunkSpec = { "memory-limit-chunk", 0, 1024 };
        TypeToken chunkType = collector_.DefineType(chunkSpec);
        const size_t retainedCount = 32768;
        std::vector<RootToken> retained;
        retained.reserve(retainedCount);
        for (size_t i = 0; i < retainedCount; i++)
        {
            RootToken value = collector_.Allocate(mutator_, chunkType);
            CHECK(test, value.value);
            retained.push_back(value);
        }
        WeakToken sample = collector_.MakeWeak(retained[retainedCount / 2]);
        uint64_t collectionsBefore = collector_.GetMetrics().collectionCount;
        for (size_t i = 0; i < 100000; i++)
        {
            RootToken transient = collector_.Allocate(mutator_, chunkType);
            CHECK(test, transient.value);
            collector_.ReleaseRoot(mutator_, transient);
        }
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        Metrics pressure = collector_.GetMetrics();
        CHECK(test, pressure.collectionCount > collectionsBefore);
        CHECK(test, collector_.WeakAlive(sample));
        if ((pressure.available & MetricPacerState) != 0 &&
            pressure.memoryLimitBytes != 0)
        {
            CHECK(test, pressure.heapGoalBytes <= pressure.memoryLimitBytes);
            CHECK(test, pressure.triggerBytes <= pressure.heapGoalBytes);
            CHECK(test, pressure.peakHeapBytes <=
                pressure.memoryLimitBytes + 1024 * 1024);
        }

        for (size_t i = 0; i < retained.size(); i++)
            collector_.ReleaseRoot(mutator_, retained[i]);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(sample));
        collector_.ReleaseWeak(sample);
        return Validate(test);
    }

    bool Finalization()
    {
        const char* test = "finalization";
        TypeSpec finalizableSpec("finalizable-node", 1, sizeof(uint64_t), true);
        TypeToken finalizableType = collector_.DefineType(finalizableSpec);
        RootToken parent = collector_.Allocate(mutator_, finalizableType);
        RootToken child = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, parent.value && child.value);
        ObjectIdentity parentIdentity = collector_.Identity(parent);
        CHECK(test, parentIdentity.value != 0);
        CHECK(test, collector_.Store(mutator_, parent, 0, child));
        WeakToken weakChild = collector_.MakeWeak(child);
        collector_.ReleaseRoot(mutator_, child);
        collector_.ReleaseRoot(mutator_, parent);

        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        std::vector<ObjectIdentity> finalized;
        CHECK(test, collector_.DrainFinalizers(&finalized) == 1);
        CHECK(test, finalized.size() == 1);
        CHECK(test, finalized[0].value == parentIdentity.value);
        CHECK(test, collector_.WeakAlive(weakChild));

        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakChild));
        finalized.clear();
        CHECK(test, collector_.DrainFinalizers(&finalized) == 0);
        collector_.ReleaseWeak(weakChild);
        return Validate(test);
    }

    bool RootTokenReuse()
    {
        const char* test = "root-token-reuse";
        RootToken first = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, first.value != 0);
        WeakToken weakFirst = collector_.MakeWeak(first);
        collector_.ReleaseRoot(mutator_, first);

        RootToken second = collector_.Allocate(mutator_, nodeType_);
        CHECK(test, second.value != 0);
        CHECK(test, collector_.Identity(first).value == 0);
        WeakToken weakSecond = collector_.MakeWeak(second);

        // A stale token must not release a newly reused root slot.
        collector_.ReleaseRoot(mutator_, first);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakFirst));
        CHECK(test, collector_.WeakAlive(weakSecond));

        collector_.ReleaseRoot(mutator_, second);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        CHECK(test, !collector_.WeakAlive(weakSecond));
        collector_.ReleaseWeak(weakFirst);
        collector_.ReleaseWeak(weakSecond);
        return Validate(test);
    }

    bool MultiMutator()
    {
        const char* test = "multi-mutator";
        const size_t workerCount = 4;
        const size_t iterations = 100000;
        const Metrics before = collector_.GetMetrics();
        std::vector<WeakToken> weakRoots(workerCount);
        std::atomic<int> failures(0);
        std::vector<std::thread> workers;
        // The orchestrating mutator blocks in join and cannot service a
        // cooperative safepoint. Detach it while workers are active.
        collector_.DetachMutator(mutator_);
        for (size_t workerIndex = 0; workerIndex < workerCount; workerIndex++)
        {
            workers.push_back(std::thread([&, workerIndex]() {
                MutatorToken mutator = collector_.AttachMutator();
                RootToken root = collector_.Allocate(mutator, nodeType_);
                if (!root.value)
                {
                    failures.fetch_add(1);
                    collector_.DetachMutator(mutator);
                    return;
                }
                weakRoots[workerIndex] = collector_.MakeWeak(root);
                for (size_t i = 0; i < iterations; i++)
                {
                    collector_.Poll(mutator);
                    RootToken value = collector_.Allocate(mutator, nodeType_);
                    if (!value.value ||
                        !collector_.Store(mutator, root, i & 1, value))
                    {
                        failures.fetch_add(1);
                        break;
                    }
                    collector_.ReleaseRoot(mutator, value);
                    if (workerIndex == 0 && i != 0 && i % 20000 == 0)
                    {
                        if (!collector_.Collect(mutator, CollectionKind::Full))
                            failures.fetch_add(1);
                    }
                }
                collector_.ReleaseRoot(mutator, root);
                collector_.DetachMutator(mutator);
            }));
        }
        for (size_t i = 0; i < workers.size(); i++)
            workers[i].join();
        mutator_ = collector_.AttachMutator();
        CHECK(test, failures.load() == 0);
        CHECK(test, collector_.Collect(mutator_, CollectionKind::Full));
        for (size_t i = 0; i < weakRoots.size(); i++)
        {
            CHECK(test, !collector_.WeakAlive(weakRoots[i]));
            collector_.ReleaseWeak(weakRoots[i]);
        }
        const Metrics after = collector_.GetMetrics();
        if ((after.available & MetricSmallAllocationCache) != 0)
        {
            CHECK(
                test,
                after.smallAllocationCacheHits >
                    before.smallAllocationCacheHits);
            CHECK(
                test,
                after.smallAllocationRefills >
                    before.smallAllocationRefills);
        }
        if ((after.available & MetricFastAllocation) != 0)
        {
            CHECK(
                test,
                after.fastSmallAllocations >
                    before.fastSmallAllocations);
        }
        return Validate(test);
    }

private:
    bool Check(bool value, const char* test, const char* expression, int line)
    {
        if (!value)
            std::fprintf(stderr, "FAIL %s:%d: %s\n", test, line, expression);
        return value;
    }

    bool Validate(const char* test)
    {
        std::string error;
        if (!collector_.ValidateHeap(&error))
        {
            std::fprintf(stderr, "FAIL %s: heap validation: %s\n", test, error.c_str());
            return false;
        }
        return true;
    }

    Collector& collector_;
    MutatorToken mutator_;
    TypeToken nodeType_;
};

#undef CHECK

struct Scenario
{
    const char* name;
    bool (Suite::*run)();
};

Scenario scenarios[] = {
    { "chain", &Suite::Chain },
    { "self-reference", &Suite::SelfReference },
    { "unreachable-cycle", &Suite::UnreachableCycle },
    { "shared-subgraph", &Suite::SharedSubgraph },
    { "deep-graph", &Suite::DeepGraph },
    { "wide-graph", &Suite::WideGraph },
    { "allocation-pressure", &Suite::AllocationPressure },
    { "large-objects", &Suite::LargeObjects },
    { "irregular-graph", &Suite::IrregularGraph },
    { "pointer-churn-during-mark", &Suite::PointerChurnDuringMark },
    { "live-set-collapse", &Suite::LiveSetCollapse },
    { "constrained-memory", &Suite::ConstrainedMemory },
    { "finalization", &Suite::Finalization },
    { "root-token-reuse", &Suite::RootTokenReuse },
    { "multi-mutator", &Suite::MultiMutator },
};

} // namespace

int RunConformance(Collector& collector, int argc, char** argv)
{
    Suite suite(collector);
    bool passed = true;
    if (argc <= 1)
    {
        for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++)
        {
            bool result = (suite.*scenarios[i].run)();
            std::printf("%s %s\n", result ? "PASS" : "FAIL", scenarios[i].name);
            passed = result && passed;
        }
    }
    else
    {
        for (int argument = 1; argument < argc; argument++)
        {
            bool found = false;
            for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++)
            {
                if (std::strcmp(argv[argument], scenarios[i].name) == 0)
                {
                    bool result = (suite.*scenarios[i].run)();
                    std::printf("%s %s\n", result ? "PASS" : "FAIL", scenarios[i].name);
                    passed = result && passed;
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                std::fprintf(stderr, "Unknown scenario: %s\n", argv[argument]);
                passed = false;
            }
        }
    }

    Metrics metrics = collector.GetMetrics();
    Capabilities capabilities = collector.GetCapabilities();
    std::printf(
        "collector=%s concurrent_mark=%s allocations=%llu collections=%llu",
        collector.Name(),
        capabilities.concurrentMark ? "true" : "false",
        (unsigned long long)metrics.allocationCount,
        (unsigned long long)metrics.collectionCount);
    if ((metrics.available & MetricReclaimedObjects) != 0)
        std::printf(" reclaimed=%llu", (unsigned long long)metrics.reclaimedObjects);
    else
        std::printf(" reclaimed=n/a");
    if ((metrics.available & MetricLiveObjects) != 0)
        std::printf(" live=%llu", (unsigned long long)metrics.liveObjects);
    else
        std::printf(" live=n/a");
    if ((metrics.available & MetricMarkStealCount) != 0)
        std::printf(" mark_steals=%llu\n",
            (unsigned long long)metrics.markStealCount);
    else
        std::printf(" mark_steals=n/a\n");
    std::printf("%s\n", passed ? "Done" : "Failed");
    return passed ? 0 : 1;
}

} // namespace comparison
