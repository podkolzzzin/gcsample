// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

//
// GCSample.cpp
//

//
//  This sample demonstrates:
//
//  * How to initialize GC without the rest of CoreCLR
//  * How to create a type layout information in format that the GC expects
//  * How to implement fast object allocator and write barrier
//  * How to allocate objects and work with GC handles
//
//  An important part of the sample is the GC environment (gcenv.*) that provides methods for GC to interact
//  with the OS and execution engine.
//
// The methods to interact with the OS should be no surprise - block memory allocation, synchronization primitives, etc.
//
// The important methods that the execution engine needs to provide to GC are:
//
// * Thread suspend/resume:
//      static void SuspendEE(SUSPEND_REASON reason);
//      static void RestartEE(bool bFinishedGC); //resume threads.
//
// * Enumeration of thread-local allocators:
//      static void GcEnumAllocContexts (enum_alloc_context_func* fn, void* param);
//
// * Scanning of stack roots:
//      static void GcScanRoots(promote_func* fn,  int condemned, int max_gen, ScanContext* sc);
//
//  The sample has trivial implementation for these methods. It is single threaded, and there are no stack roots to
//  be reported. There are number of other callbacks that GC calls to optionally allow the execution engine to do its
//  own bookkeeping.
//
//  For now, the sample GC environment has some cruft in it to decouple the GC from Windows and rest of CoreCLR.
//  It is something we would like to clean up.
//

#include "common.h"

#include "gcenv.h"

#include "gc.h"
#include "objecthandle.h"
#include "softwarewritewatch.h"
#include "gcdesc.h"

#include <atomic>
#include <thread>
#include <vector>

#ifdef TARGET_X86
#define LOCALGC_CALLCONV __cdecl
#else
#define LOCALGC_CALLCONV
#endif

//
// The fast paths for object allocation and write barriers is performance critical. They are often
// hand written in assembly code, etc.
//
Object * AllocateObject(MethodTable * pMT)
{
    alloc_context * acontext = GetThread()->GetAllocContext();
    Object * pObject;

    size_t size = pMT->GetBaseSize();

    uint8_t* result = acontext->alloc_ptr;
    uint8_t* advance = result + size;
    if (advance <= acontext->alloc_limit)
    {
        acontext->alloc_ptr = advance;
        pObject = (Object *)result;
    }
    else
    {
        pObject = g_theGCHeap->Alloc(acontext, size, 0);
        if (pObject == NULL)
            return NULL;
    }

    pObject->RawSetMethodTable(pMT);

    return pObject;
}

#if defined(HOST_64BIT)
// Card byte shift is different on 64bit.
#define card_byte_shift     11
#else
#define card_byte_shift     10
#endif

#define card_byte(addr) (((size_t)(addr)) >> card_byte_shift)

inline void ErectWriteBarrier(Object ** dst, Object * ref)
{
    // if the dst is outside of the heap (unboxed value classes) then we
    //      simply exit
    if (((uint8_t*)dst < g_gc_lowest_address) || ((uint8_t*)dst >= g_gc_highest_address))
        return;

    // volatile is used here to prevent fetch of g_card_table from being reordered
    // with g_lowest/highest_address check above. See comments in StompWriteBarrier
    uint8_t* pCardByte = (uint8_t *)*(volatile uint8_t **)(&g_gc_card_table) + card_byte((uint8_t *)dst);
#ifdef TARGET_UNIX
    if (__atomic_load_n(pCardByte, __ATOMIC_RELAXED) != 0xFF)
        __atomic_store_n(pCardByte, 0xFF, __ATOMIC_RELAXED);
#else
    if(*pCardByte != 0xFF)
        *pCardByte = 0xFF;
#endif
#ifdef FEATURE_USE_SOFTWARE_WRITE_WATCH_FOR_GC_HEAP
    if (g_gc_sw_ww_enabled_for_gc_heap)
        SoftwareWriteWatch::SetDirty(dst, sizeof(Object*));
#endif
}

void WriteBarrier(Object ** dst, Object * ref)
{
    *dst = ref;
    ErectWriteBarrier(dst, ref);
}

extern "C" HRESULT LOCALGC_CALLCONV GC_Initialize(IGCToCLR* clrToGC, IGCHeap** gcHeap, IGCHandleManager** gcHandleManager, GcDacVars* gcDacVars);

class My : public Object
{
public:
    Object* m_pOther1;
    int dummy_inbetween;
    Object* m_pOther2;
};

static struct My_MethodTable
{
    CGCDescSeries m_series[2];
    size_t m_numSeries;
    MethodTable m_MT;
} g_myMethodTable;

static IGCHeap* g_gcHeap;

static void InitMethodTable()
{
    uint32_t baseSize = sizeof(My) + sizeof(ObjHeader);
    g_myMethodTable.m_MT.m_baseSize = max(baseSize, (uint32_t)MIN_OBJECT_SIZE);
    g_myMethodTable.m_MT.m_componentSize = 0;
    g_myMethodTable.m_MT.m_flags = MTFlag_ContainsGCPointers;
    g_myMethodTable.m_numSeries = 2;

    g_myMethodTable.m_series[0].SetSeriesOffset(offsetof(My, m_pOther2));
    g_myMethodTable.m_series[0].SetSeriesCount(1);
    g_myMethodTable.m_series[0].seriessize -= g_myMethodTable.m_MT.m_baseSize;

    g_myMethodTable.m_series[1].SetSeriesOffset(offsetof(My, m_pOther1));
    g_myMethodTable.m_series[1].SetSeriesCount(1);
    g_myMethodTable.m_series[1].seriessize -= g_myMethodTable.m_MT.m_baseSize;
}

static My* NewMy()
{
    My* value = (My*)AllocateObject(&g_myMethodTable.m_MT);
    if (value != NULL)
    {
        value->m_pOther1 = NULL;
        value->dummy_inbetween = 0;
        value->m_pOther2 = NULL;
    }
    return value;
}

static OBJECTHANDLE NewHandle(Object* value, HandleType type)
{
    return HndCreateHandle(
        g_HandleTableMap.pBuckets[0]->pTable[GetCurrentThreadHomeHeapNumber()],
        type,
        value);
}

static void DestroyHandle(OBJECTHANDLE handle, HandleType type)
{
    if (handle != NULL)
        HndDestroyHandle(HndGetHandleTable(handle), type, handle);
}

static bool Check(bool condition, const char* scenario, const char* expression, int line)
{
    if (!condition)
    {
        fprintf(stderr, "FAIL %s:%d: %s\n", scenario, line, expression);
        return false;
    }
    return true;
}

#define CHECK(scenario, expression) \
    do { if (!Check((expression), (scenario), #expression, __LINE__)) return false; } while (0)

static bool TestChain()
{
    const char* scenario = "chain";
    My* root = NewMy();
    My* middle = NewMy();
    My* leaf = NewMy();
    CHECK(scenario, root != NULL && middle != NULL && leaf != NULL);

    WriteBarrier(&root->m_pOther1, middle);
    WriteBarrier(&middle->m_pOther1, leaf);

    OBJECTHANDLE strongRoot = NewHandle(root, HNDTYPE_DEFAULT);
    OBJECTHANDLE weakRoot = NewHandle(root, HNDTYPE_WEAK_DEFAULT);
    OBJECTHANDLE weakMiddle = NewHandle(middle, HNDTYPE_WEAK_DEFAULT);
    OBJECTHANDLE weakLeaf = NewHandle(leaf, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, strongRoot && weakRoot && weakMiddle && weakLeaf);

    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    root = (My*)HndFetchHandle(strongRoot);
    middle = (My*)HndFetchHandle(weakMiddle);
    leaf = (My*)HndFetchHandle(weakLeaf);
    CHECK(scenario, root && middle && leaf);
    CHECK(scenario, root->m_pOther1 == middle);
    CHECK(scenario, middle->m_pOther1 == leaf);

    DestroyHandle(strongRoot, HNDTYPE_DEFAULT);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakRoot) == NULL);
    CHECK(scenario, HndFetchHandle(weakMiddle) == NULL);
    CHECK(scenario, HndFetchHandle(weakLeaf) == NULL);

    DestroyHandle(weakRoot, HNDTYPE_WEAK_DEFAULT);
    DestroyHandle(weakMiddle, HNDTYPE_WEAK_DEFAULT);
    DestroyHandle(weakLeaf, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestRegisteredRoot()
{
    const char* scenario = "registered-root";
    Object* rootSlot = NewMy();
    My* child = NewMy();
    CHECK(scenario, rootSlot != NULL && child != NULL);
    WriteBarrier(&((My*)rootSlot)->m_pOther1, child);

    OBJECTHANDLE weakRoot = NewHandle(rootSlot, HNDTYPE_WEAK_DEFAULT);
    OBJECTHANDLE weakChild = NewHandle(child, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, weakRoot && weakChild);
    CHECK(scenario, ThreadStore::RegisterRoot(&rootSlot));

    Object* before = rootSlot;
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, rootSlot != NULL);
    CHECK(scenario, HndFetchHandle(weakRoot) == rootSlot);
    CHECK(scenario, ((My*)rootSlot)->m_pOther1 == HndFetchHandle(weakChild));
    CHECK(scenario, before != rootSlot);

    ThreadStore::UnregisterRoot(&rootSlot);
    rootSlot = NULL;
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakRoot) == NULL);
    CHECK(scenario, HndFetchHandle(weakChild) == NULL);

    DestroyHandle(weakRoot, HNDTYPE_WEAK_DEFAULT);
    DestroyHandle(weakChild, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestSelfReference()
{
    const char* scenario = "self-reference";
    My* value = NewMy();
    CHECK(scenario, value != NULL);
    WriteBarrier(&value->m_pOther1, value);

    OBJECTHANDLE strong = NewHandle(value, HNDTYPE_DEFAULT);
    OBJECTHANDLE weak = NewHandle(value, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, strong && weak);

    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    value = (My*)HndFetchHandle(strong);
    CHECK(scenario, value != NULL);
    CHECK(scenario, value->m_pOther1 == value);

    DestroyHandle(strong, HNDTYPE_DEFAULT);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weak) == NULL);
    DestroyHandle(weak, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestUnreachableCycle()
{
    const char* scenario = "unreachable-cycle";
    My* first = NewMy();
    My* second = NewMy();
    CHECK(scenario, first && second);
    WriteBarrier(&first->m_pOther1, second);
    WriteBarrier(&second->m_pOther1, first);

    OBJECTHANDLE weakFirst = NewHandle(first, HNDTYPE_WEAK_DEFAULT);
    OBJECTHANDLE weakSecond = NewHandle(second, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, weakFirst && weakSecond);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakFirst) == NULL);
    CHECK(scenario, HndFetchHandle(weakSecond) == NULL);

    DestroyHandle(weakFirst, HNDTYPE_WEAK_DEFAULT);
    DestroyHandle(weakSecond, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestSharedSubgraph()
{
    const char* scenario = "shared-subgraph";
    My* root = NewMy();
    My* left = NewMy();
    My* right = NewMy();
    My* shared = NewMy();
    CHECK(scenario, root && left && right && shared);

    WriteBarrier(&root->m_pOther1, left);
    WriteBarrier(&root->m_pOther2, right);
    WriteBarrier(&left->m_pOther1, shared);
    WriteBarrier(&right->m_pOther2, shared);

    OBJECTHANDLE strongRoot = NewHandle(root, HNDTYPE_DEFAULT);
    OBJECTHANDLE weakShared = NewHandle(shared, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, strongRoot && weakShared);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));

    root = (My*)HndFetchHandle(strongRoot);
    left = (My*)root->m_pOther1;
    right = (My*)root->m_pOther2;
    shared = (My*)HndFetchHandle(weakShared);
    CHECK(scenario, left && right && shared);
    CHECK(scenario, left->m_pOther1 == shared);
    CHECK(scenario, right->m_pOther2 == shared);

    WriteBarrier(&left->m_pOther1, NULL);
    WriteBarrier(&right->m_pOther2, NULL);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakShared) == NULL);

    DestroyHandle(strongRoot, HNDTYPE_DEFAULT);
    DestroyHandle(weakShared, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestDeepGraph()
{
    const char* scenario = "deep-graph";
    const int nodeCount = 200000;
    Object* rootSlot = NewMy();
    CHECK(scenario, rootSlot != NULL);
    CHECK(scenario, ThreadStore::RegisterRoot(&rootSlot));

    for (int i = 1; i < nodeCount; i++)
    {
        My* node = NewMy();
        CHECK(scenario, node != NULL);
        WriteBarrier(&node->m_pOther1, rootSlot);
        rootSlot = node;
    }

    OBJECTHANDLE weakRoot = NewHandle(rootSlot, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, weakRoot != NULL);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));

    int visited = 0;
    for (My* node = (My*)rootSlot; node != NULL; node = (My*)node->m_pOther1)
        visited++;
    CHECK(scenario, visited == nodeCount);

    ThreadStore::UnregisterRoot(&rootSlot);
    rootSlot = NULL;
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakRoot) == NULL);
    DestroyHandle(weakRoot, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestWideGraph()
{
    const char* scenario = "wide-graph";
    const size_t nodeCount = 32767;
    std::vector<OBJECTHANDLE> nodes;
    nodes.reserve(nodeCount);

    for (size_t i = 0; i < nodeCount; i++)
    {
        My* node = NewMy();
        CHECK(scenario, node != NULL);
        OBJECTHANDLE handle = NewHandle(node, HNDTYPE_DEFAULT);
        CHECK(scenario, handle != NULL);
        nodes.push_back(handle);
    }

    for (size_t i = 0; i < nodeCount / 2; i++)
    {
        My* parent = (My*)HndFetchHandle(nodes[i]);
        WriteBarrier(&parent->m_pOther1, HndFetchHandle(nodes[2 * i + 1]));
        WriteBarrier(&parent->m_pOther2, HndFetchHandle(nodes[2 * i + 2]));
    }

    OBJECTHANDLE weakLeaf = NewHandle(HndFetchHandle(nodes.back()), HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, weakLeaf != NULL);
    for (size_t i = 1; i < nodes.size(); i++)
        DestroyHandle(nodes[i], HNDTYPE_DEFAULT);

    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    std::vector<Object*> pending;
    pending.push_back(HndFetchHandle(nodes[0]));
    size_t visited = 0;
    while (!pending.empty())
    {
        My* node = (My*)pending.back();
        pending.pop_back();
        CHECK(scenario, node != NULL);
        visited++;
        if (node->m_pOther1)
            pending.push_back(node->m_pOther1);
        if (node->m_pOther2)
            pending.push_back(node->m_pOther2);
    }
    CHECK(scenario, visited == nodeCount);
    CHECK(scenario, HndFetchHandle(weakLeaf) != NULL);

    DestroyHandle(nodes[0], HNDTYPE_DEFAULT);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakLeaf) == NULL);
    DestroyHandle(weakLeaf, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestGenerationalWriteBarrier()
{
    const char* scenario = "generational-write-barrier";
    My* parent = NewMy();
    CHECK(scenario, parent != NULL);
    OBJECTHANDLE strongParent = NewHandle(parent, HNDTYPE_DEFAULT);
    CHECK(scenario, strongParent != NULL);

    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    parent = (My*)HndFetchHandle(strongParent);
    CHECK(scenario, g_gcHeap->WhichGeneration(parent) >= 1);

    My* child = NewMy();
    CHECK(scenario, child != NULL);
    OBJECTHANDLE weakChild = NewHandle(child, HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, weakChild != NULL);
    WriteBarrier(&parent->m_pOther1, child);

    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect(0)));
    parent = (My*)HndFetchHandle(strongParent);
    child = (My*)HndFetchHandle(weakChild);
    CHECK(scenario, child != NULL);
    CHECK(scenario, parent->m_pOther1 == child);

    WriteBarrier(&parent->m_pOther1, NULL);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakChild) == NULL);

    DestroyHandle(strongParent, HNDTYPE_DEFAULT);
    DestroyHandle(weakChild, HNDTYPE_WEAK_DEFAULT);
    return true;
}

static bool TestAllocationPressure()
{
    const char* scenario = "allocation-pressure";
    My* root = NewMy();
    CHECK(scenario, root != NULL);
    OBJECTHANDLE strongRoot = NewHandle(root, HNDTYPE_DEFAULT);
    CHECK(scenario, strongRoot != NULL);

    for (int i = 0; i < 1000000; i++)
    {
        My* value = NewMy();
        CHECK(scenario, value != NULL);
        root = (My*)HndFetchHandle(strongRoot);
        WriteBarrier(&root->m_pOther1, value);
    }

    OBJECTHANDLE weakRoot = NewHandle(HndFetchHandle(strongRoot), HNDTYPE_WEAK_DEFAULT);
    CHECK(scenario, weakRoot != NULL);
    DestroyHandle(strongRoot, HNDTYPE_DEFAULT);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    CHECK(scenario, HndFetchHandle(weakRoot) == NULL);
    DestroyHandle(weakRoot, HNDTYPE_WEAK_DEFAULT);
    return true;
}

struct ConcurrentWorkerArgs
{
    int workerIndex;
    int iterations;
    std::atomic<int>* failures;
    OBJECTHANDLE weakRoot;
};

static void ConcurrentWorker(ConcurrentWorkerArgs* args)
{
    ThreadStore::AttachCurrentThread();

    Object* rootSlot = NewMy();
    My* root = (My*)rootSlot;
    args->weakRoot = root ? NewHandle(root, HNDTYPE_WEAK_DEFAULT) : NULL;
    bool registered = root && ThreadStore::RegisterRoot(&rootSlot);
    if (root == NULL || args->weakRoot == NULL || !registered)
    {
        args->failures->fetch_add(1);
        if (registered)
            ThreadStore::UnregisterRoot(&rootSlot);
        ThreadStore::EnablePreemptiveGC(GetThread());
        return;
    }

    for (int i = 0; i < args->iterations; i++)
    {
        ThreadStore::PollForGC();
        My* value = NewMy();
        if (value == NULL)
        {
            args->failures->fetch_add(1);
            break;
        }

        root = (My*)rootSlot;
        Object** slot = (i & 1) ? &root->m_pOther1 : &root->m_pOther2;
        WriteBarrier(slot, value);

        if (args->workerIndex == 0 && i != 0 && i % 20000 == 0)
        {
            if (FAILED(g_gcHeap->GarbageCollect(0)))
                args->failures->fetch_add(1);
        }
    }

    ThreadStore::PollForGC();
    ThreadStore::UnregisterRoot(&rootSlot);
    rootSlot = NULL;
    ThreadStore::EnablePreemptiveGC(GetThread());
}

static bool TestConcurrentMutators()
{
    const char* scenario = "concurrent-mutators";
    const int workerCount = 4;
    const int iterations = 150000;
    std::thread workers[workerCount];
    ConcurrentWorkerArgs args[workerCount];
    std::atomic<int> failures(0);

    CHECK(scenario, ThreadStore::EnablePreemptiveGC(GetThread()));
    for (int i = 0; i < workerCount; i++)
    {
        args[i].workerIndex = i;
        args[i].iterations = iterations;
        args[i].failures = &failures;
        args[i].weakRoot = NULL;
        workers[i] = std::thread(ConcurrentWorker, &args[i]);
    }

    for (int i = 0; i < workerCount; i++)
        workers[i].join();
    ThreadStore::DisablePreemptiveGC(GetThread());

    CHECK(scenario, failures.load() == 0);
    CHECK(scenario, SUCCEEDED(g_gcHeap->GarbageCollect()));
    for (int i = 0; i < workerCount; i++)
    {
        CHECK(scenario, args[i].weakRoot != NULL);
        CHECK(scenario, HndFetchHandle(args[i].weakRoot) == NULL);
        DestroyHandle(args[i].weakRoot, HNDTYPE_WEAK_DEFAULT);
    }
    return true;
}

struct Scenario
{
    const char* name;
    bool (*run)();
};

static Scenario g_scenarios[] = {
    { "chain", TestChain },
    { "registered-root", TestRegisteredRoot },
    { "self-reference", TestSelfReference },
    { "unreachable-cycle", TestUnreachableCycle },
    { "shared-subgraph", TestSharedSubgraph },
    { "deep-graph", TestDeepGraph },
    { "wide-graph", TestWideGraph },
    { "generational-write-barrier", TestGenerationalWriteBarrier },
    { "allocation-pressure", TestAllocationPressure },
    { "concurrent-mutators", TestConcurrentMutators },
};

static bool RunScenario(const char* name)
{
    for (size_t i = 0; i < sizeof(g_scenarios) / sizeof(g_scenarios[0]); i++)
    {
        if (strcmp(name, g_scenarios[i].name) == 0)
        {
            bool passed = g_scenarios[i].run();
            printf("%s %s\n", passed ? "PASS" : "FAIL", name);
            return passed;
        }
    }
    fprintf(stderr, "Unknown scenario: %s\n", name);
    return false;
}

int main(int argc, char* argv[])
{
    //
    // Initialize system info
    //
    if (!GCToOSInterface::Initialize())
    {
        return -1;
    }

    //
    // Initialize GC heap
    //
    GcDacVars dacVars;
    IGCHeap *pGCHeap;
    IGCHandleManager *pGCHandleManager;
    if (GC_Initialize(nullptr, &pGCHeap, &pGCHandleManager, &dacVars) != S_OK)
    {
        return -1;
    }

    if (FAILED(pGCHeap->Initialize()))
        return -1;

    //
    // Initialize handle manager
    //
    if (!pGCHandleManager->Initialize())
        return -1;

    //
    // Initialize current thread
    //
    ThreadStore::AttachCurrentThread();

    g_gcHeap = pGCHeap;
    InitMethodTable();

    bool passed = true;
    if (argc > 1)
    {
        for (int i = 1; i < argc; i++)
            passed = RunScenario(argv[i]) && passed;
    }
    else
    {
        for (size_t i = 0; i < sizeof(g_scenarios) / sizeof(g_scenarios[0]); i++)
            passed = RunScenario(g_scenarios[i].name) && passed;
    }

    printf("%s\n", passed ? "Done" : "Failed");
    return passed ? 0 : 1;
}
