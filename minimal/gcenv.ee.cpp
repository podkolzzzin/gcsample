// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#include "common.h"

#include "gcenv.h"
#include "gc.h"

#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

thread_local Thread * pCurrentThread;
thread_local bool t_createdByGC = false;

Thread * GetThread()
{
    return pCurrentThread;
}

Thread * g_pThreadList = NULL;
static std::mutex g_threadStoreLock;
static std::condition_variable g_suspendChanged;
static bool g_suspendRequested = false;
static Thread* g_suspendingThread = NULL;
static std::atomic<int64_t> g_suspendStartNanoseconds(0);
static std::atomic<uint64_t> g_totalPauseNanoseconds(0);
static uint64_t ParseConfiguredMemoryLimit()
{
    const char* configured = std::getenv("GCSAMPLE_MEMORY_LIMIT");
    if (configured == NULL || *configured == '\0')
        return 0;

    char* end = NULL;
    unsigned long long parsed = std::strtoull(configured, &end, 10);
    if (end == configured || *end != '\0' || parsed == 0 || parsed > LLONG_MAX)
        return 0;
    return static_cast<uint64_t>(parsed);
}

uint64_t GetTotalGCPauseNanoseconds()
{
    return g_totalPauseNanoseconds.load(std::memory_order_relaxed);
}

uint64_t GetConfiguredGCMemoryLimitBytes()
{
    // GC configuration is queried during static initialization in another
    // translation unit. Read the process setting directly here instead of
    // depending on cross-translation-unit initialization order.
    return ParseConfiguredMemoryLimit();
}

Thread * ThreadStore::GetThreadList(Thread * pThread)
{
    if (pThread == NULL)
        return g_pThreadList;

    return pThread->m_pNext;
}

void ThreadStore::AttachCurrentThread()
{
    Thread * pThread = new Thread();
    pThread->GetAllocContext()->init();
    pCurrentThread = pThread;

    {
        std::lock_guard<std::mutex> lock(g_threadStoreLock);
        pThread->m_pNext = g_pThreadList;
        g_pThreadList = pThread;
    }
    g_suspendChanged.notify_all();
    PollForGC();
}

void ThreadStore::PollForGC()
{
    Thread* thread = ::GetThread();
    if (thread == NULL)
        return;

    std::unique_lock<std::mutex> lock(g_threadStoreLock);
    while (g_suspendRequested &&
           thread != g_suspendingThread &&
           thread->m_fPreemptiveGCDisabled)
    {
        thread->m_fParkedForGC = true;
        g_suspendChanged.notify_all();
        g_suspendChanged.wait(lock);
    }
    thread->m_fParkedForGC = false;
}

bool ThreadStore::EnablePreemptiveGC(Thread* thread)
{
    if (thread == NULL)
        return false;

    bool changed;
    {
        std::lock_guard<std::mutex> lock(g_threadStoreLock);
        changed = thread->m_fPreemptiveGCDisabled;
        thread->m_fPreemptiveGCDisabled = false;
    }
    g_suspendChanged.notify_all();
    return changed;
}

void ThreadStore::DisablePreemptiveGC(Thread* thread)
{
    if (thread == NULL)
        return;

    {
        std::lock_guard<std::mutex> lock(g_threadStoreLock);
        thread->m_fPreemptiveGCDisabled = true;
    }
    PollForGC();
}

bool ThreadStore::RegisterRoot(Object** root)
{
    Thread* thread = ::GetThread();
    if (thread == NULL || root == NULL)
        return false;

    std::lock_guard<std::mutex> lock(g_threadStoreLock);
    bool added = false;
    if (thread->m_rootCount < sizeof(thread->m_roots) / sizeof(thread->m_roots[0]))
    {
        thread->m_roots[thread->m_rootCount++] = root;
        added = true;
    }
    return added;
}

void ThreadStore::UnregisterRoot(Object** root)
{
    Thread* thread = ::GetThread();
    if (thread == NULL || root == NULL)
        return;

    std::lock_guard<std::mutex> lock(g_threadStoreLock);
    for (size_t i = 0; i < thread->m_rootCount; i++)
    {
        if (thread->m_roots[i] == root)
        {
            thread->m_roots[i] = thread->m_roots[--thread->m_rootCount];
            break;
        }
    }
}

void GCToEEInterface::SuspendEE(SUSPEND_REASON reason)
{
    g_suspendStartNanoseconds.store(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count(),
        std::memory_order_relaxed);
    g_theGCHeap->SetGCInProgress(true);

    std::unique_lock<std::mutex> lock(g_threadStoreLock);
    g_suspendRequested = true;
    g_suspendingThread = ::GetThread();
    g_suspendChanged.notify_all();

    bool allSuspended;
    do
    {
        allSuspended = true;
        for (Thread* thread = g_pThreadList; thread != NULL; thread = thread->m_pNext)
        {
            if (thread != g_suspendingThread &&
                thread->m_fPreemptiveGCDisabled &&
                !thread->m_fParkedForGC)
            {
                allSuspended = false;
                break;
            }
        }

        if (!allSuspended)
            g_suspendChanged.wait(lock);
    } while (!allSuspended);
}

void GCToEEInterface::RestartEE(bool bFinishedGC)
{
    const int64_t suspendEndNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    {
        std::lock_guard<std::mutex> lock(g_threadStoreLock);
        g_suspendRequested = false;
        g_suspendingThread = NULL;
    }
    g_suspendChanged.notify_all();

    g_theGCHeap->SetGCInProgress(false);
    g_totalPauseNanoseconds.fetch_add(
        suspendEndNanoseconds -
            g_suspendStartNanoseconds.load(std::memory_order_relaxed),
        std::memory_order_relaxed);
}

void GCToEEInterface::GcScanRoots(promote_func* fn,  int condemned, int max_gen, ScanContext* sc)
{
    std::lock_guard<std::mutex> lock(g_threadStoreLock);
    for (Thread* thread = g_pThreadList; thread != NULL; thread = thread->m_pNext)
    {
        for (size_t i = 0; i < thread->m_rootCount; i++)
            fn(thread->m_roots[i], sc, 0);
    }
}

void GCToEEInterface::GcStartWork(int condemned, int max_gen)
{
}

void GCToEEInterface::BeforeGcScanRoots(int condemned, bool is_bgc, bool is_concurrent)
{
}

void GCToEEInterface::AfterGcScanRoots(int condemned, int max_gen, ScanContext* sc)
{
}

void GCToEEInterface::GcDone(int condemned)
{
}

bool GCToEEInterface::RefCountedHandleCallbacks(Object * pObject)
{
    return false;
}

void GCToEEInterface::TriggerClientBridgeProcessing(MarkCrossReferencesArgs* args)
{
}

bool GCToEEInterface::IsPreemptiveGCDisabled()
{
    Thread* pThread = ::GetThread();
    return pThread->PreemptiveGCDisabled();
}

bool GCToEEInterface::EnablePreemptiveGC()
{
    return ThreadStore::EnablePreemptiveGC(::GetThread());
}

void GCToEEInterface::DisablePreemptiveGC()
{
    ThreadStore::DisablePreemptiveGC(::GetThread());
}

Thread* GCToEEInterface::GetThread()
{
    return ::GetThread();
}

gc_alloc_context * GCToEEInterface::GetAllocContext()
{
    Thread* pThread = ::GetThread();
    return pThread->GetAllocContext();
}

void GCToEEInterface::GcEnumAllocContexts (enum_alloc_context_func* fn, void* param)
{
    // A new OS thread may attach while an existing mutator is suspended.
    // Serialize enumeration with insertion even though active mutators are at
    // safepoints.
    std::lock_guard<std::mutex> lock(g_threadStoreLock);
    Thread * pThread = NULL;
    while ((pThread = ThreadStore::GetThreadList(pThread)) != NULL)
    {
        fn(pThread->GetAllocContext(), param);
    }
}

uint8_t* GCToEEInterface::GetLoaderAllocatorObjectForGC(Object* pObject)
{
    return NULL;
}

void GCToEEInterface::SyncBlockCacheWeakPtrScan(HANDLESCANPROC /*scanProc*/, uintptr_t /*lp1*/, uintptr_t /*lp2*/)
{
}

void GCToEEInterface::SyncBlockCacheDemote(int /*max_gen*/)
{
}

void GCToEEInterface::SyncBlockCachePromotionsGranted(int /*max_gen*/)
{
}

void GCToEEInterface::DiagGCStart(int gen, bool isInduced)
{
}

void GCToEEInterface::DiagUpdateGenerationBounds()
{
}

void GCToEEInterface::DiagGCEnd(size_t index, int gen, int reason, bool fConcurrent)
{
}

void GCToEEInterface::DiagWalkFReachableObjects(void* gcContext)
{
}

void GCToEEInterface::DiagWalkSurvivors(void* gcContext, bool fCompacting)
{
}

void GCToEEInterface::DiagWalkUOHSurvivors(void* gcContext, int gen)
{
}

void GCToEEInterface::DiagWalkBGCSurvivors(void* gcContext)
{
}

void GCToEEInterface::StompWriteBarrier(WriteBarrierParameters* args)
{
}

void GCToEEInterface::EnableFinalization(bool gcHasWorkForFinalizerThread)
{
    // The comparison adapter drains the GC's finalization queue explicitly.
    // This minimal host intentionally has no asynchronous finalizer thread.
    (void)gcHasWorkForFinalizerThread;
}

void GCToEEInterface::HandleFatalError(unsigned int exitCode)
{
    abort();
}

bool GCToEEInterface::EagerFinalized(Object* obj)
{
    // The sample does not finalize anything eagerly.
    return false;
}

bool GCToEEInterface::GetBooleanConfigValue(const char* privateKey, const char* publicKey, bool* value)
{
    return false;
}

bool GCToEEInterface::GetIntConfigValue(const char* privateKey, const char* publicKey, int64_t* value)
{
    if (privateKey != NULL &&
        std::strcmp(privateKey, "GCHeapHardLimit") == 0)
    {
        uint64_t parsed = ParseConfiguredMemoryLimit();
        if (parsed == 0)
            return false;
        *value = static_cast<int64_t>(parsed);
        return true;
    }
    return false;
}

bool GCToEEInterface::GetStringConfigValue(const char* privateKey, const char* publicKey, const char** value)
{
    return false;
}

void GCToEEInterface::FreeStringConfigValue(const char *value)
{
}

void GCToEEInterface::LogStressMsg(unsigned level, unsigned facility, const StressLogMsg& msg)
{
}

bool GCToEEInterface::IsGCThread()
{
    return t_createdByGC;
}

bool GCToEEInterface::WasCurrentThreadCreatedByGC()
{
    return t_createdByGC;
}

static MethodTable freeObjectMT;

MethodTable* GCToEEInterface::GetFreeObjectMethodTable()
{
    //
    // Initialize free object methodtable. The GC uses a special array-like methodtable as placeholder
    // for collected free space.
    //
    freeObjectMT.InitializeFreeObject();
    return &freeObjectMT;
}

bool GCToEEInterface::CreateThread(void (*threadStart)(void*), void* arg, bool is_suspendable, const char* name)
{
    if (threadStart == NULL)
        return false;
    try
    {
        std::string threadName = name == NULL ? "standalone-gc" : name;
        std::thread([threadStart, arg, is_suspendable, threadName]() {
            (void)is_suspendable;
            (void)threadName;
            t_createdByGC = true;
            ThreadStore::AttachCurrentThread();
            ::GetThread()->SetGCSpecial();
            ThreadStore::EnablePreemptiveGC(::GetThread());
            threadStart(arg);
        }).detach();
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void GCToEEInterface::WalkAsyncPinnedForPromotion(Object* object, ScanContext* sc, promote_func* callback)
{
    // No longer needed starting from .NET 8
}

void GCToEEInterface::WalkAsyncPinned(Object* object, void* context, void (*callback)(Object*, Object*, void*))
{
    // No longer needed starting from .NET 8
}

uint32_t GCToEEInterface::GetTotalNumSizedRefHandles()
{
    return -1;
}

inline bool GCToEEInterface::AnalyzeSurvivorsRequested(int condemnedGeneration)
{
    return false;
}

inline void GCToEEInterface::AnalyzeSurvivorsFinished(size_t gcIndex, int condemnedGeneration, uint64_t promoted_bytes, void (*reportGenerationBounds)())
{
}

void GCToEEInterface::VerifySyncTableEntry()
{
}

void GCToEEInterface::UpdateGCEventStatus(int currentPublicLevel, int currentPublicKeywords, int currentPrivateLevel, int currentPrivateKeywords)
{
}

uint32_t GCToEEInterface::GetCurrentProcessCpuCount()
{
    return GCToOSInterface::GetTotalProcessorCount();
}

void GCToEEInterface::DiagAddNewRegion(int generation, uint8_t* rangeStart, uint8_t* rangeEnd, uint8_t* rangeEndReserved)
{
}

void GCToEEInterface::LogErrorToHost(const char *message)
{
}

uint64_t GCToEEInterface::GetThreadOSThreadId(Thread* thread)
{
    return 0;
}
