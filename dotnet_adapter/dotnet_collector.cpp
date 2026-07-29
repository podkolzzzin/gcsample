#include "dotnet_collector.h"

#include "common.h"
#include "../minimal/gcenv.h"
#include "gc.h"
#include "gcdesc.h"
#include "objecthandle.h"
#include "softwarewritewatch.h"

#include <atomic>
#include <climits>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

#ifdef TARGET_X86
#define LOCALGC_CALLCONV __cdecl
#else
#define LOCALGC_CALLCONV
#endif

extern "C" HRESULT LOCALGC_CALLCONV GC_Initialize(
    IGCToCLR* clrToGC,
    IGCHeap** gcHeap,
    IGCHandleManager** gcHandleManager,
    GcDacVars* gcDacVars);

namespace dotnet_adapter
{
namespace
{

Object* AllocateObject(MethodTable* methodTable)
{
    alloc_context* context = GetThread()->GetAllocContext();
    size_t size = methodTable->GetBaseSize();
    if (size >= g_theGCHeap->GetLOHThreshold())
    {
        Object* large = g_theGCHeap->Alloc(
            context,
            size,
            GC_ALLOC_LARGE_OBJECT_HEAP);
        if (large != NULL)
            large->RawSetMethodTable(methodTable);
        return large;
    }
    uint8_t* result = context->alloc_ptr;
    uint8_t* advance = result + size;
    Object* object;
    if (advance <= context->alloc_limit)
    {
        context->alloc_ptr = advance;
        object = reinterpret_cast<Object*>(result);
    }
    else
    {
        object = g_theGCHeap->Alloc(context, size, 0);
        if (object == NULL)
            return NULL;
    }
    object->RawSetMethodTable(methodTable);
    return object;
}

#if defined(HOST_64BIT)
const size_t kCardByteShift = 11;
#else
const size_t kCardByteShift = 10;
#endif

void WriteBarrier(Object** destination, Object* value)
{
    *destination = value;
    if (reinterpret_cast<uint8_t*>(destination) < g_gc_lowest_address ||
        reinterpret_cast<uint8_t*>(destination) >= g_gc_highest_address)
        return;
    size_t card = reinterpret_cast<size_t>(destination) >> kCardByteShift;
    uint8_t* cardByte =
        (uint8_t*)*(volatile uint8_t**)(&g_gc_card_table) + card;
#ifdef TARGET_UNIX
    __atomic_store_n(cardByte, 0xFF, __ATOMIC_RELAXED);
#else
    *cardByte = 0xFF;
#endif
#ifdef FEATURE_USE_SOFTWARE_WRITE_WATCH_FOR_GC_HEAP
    if (g_gc_sw_ww_enabled_for_gc_heap)
        SoftwareWriteWatch::SetDirty(destination, sizeof(Object*));
#endif
}

OBJECTHANDLE CreateHandle(Object* object, HandleType type)
{
    return HndCreateHandle(
        g_HandleTableMap.pBuckets[0]->pTable[GetCurrentThreadHomeHeapNumber()],
        type,
        object);
}

void DestroyHandle(OBJECTHANDLE handle, HandleType type)
{
    if (handle != NULL)
        HndDestroyHandle(HndGetHandleTable(handle), type, handle);
}

} // namespace

class DotNetCollector::Impl
{
public:
    struct TypeInfo
    {
        comparison::TypeSpec spec;
        size_t objectBytes;
        size_t identityOffset;
        std::unique_ptr<uint8_t[]> storage;
        MethodTable* methodTable;
    };

    struct RootEntry
    {
        OBJECTHANDLE handle;
        uint64_t identity;
    };

    struct WeakEntry
    {
        OBJECTHANDLE handle;
        uint64_t identity;
    };

    Impl() :
        heap_(NULL),
        handleManager_(NULL),
        initialized_(false),
        nextType_(1),
        nextMutator_(1),
        nextRoot_(1),
        nextWeak_(1),
        nextIdentity_(1)
    {
        std::memset(&metrics_, 0, sizeof(metrics_));
        metrics_.available =
            comparison::MetricAllocationCount |
            comparison::MetricAllocatedBytes |
            comparison::MetricCollectionCount |
            comparison::MetricPauseTime;
        if (!GCToOSInterface::Initialize())
            return;
        GcDacVars dacVars;
        if (GC_Initialize(NULL, &heap_, &handleManager_, &dacVars) != S_OK)
            return;
        if (FAILED(heap_->Initialize()) || !handleManager_->Initialize())
            return;
        if (GetConfiguredGCMemoryLimitBytes() != 0)
            metrics_.available |= comparison::MetricMemoryLimit;
        initialized_ = true;
    }

    ~Impl()
    {
        for (std::unordered_map<uint64_t, RootEntry>::iterator it = roots_.begin();
             it != roots_.end();
             ++it)
            DestroyHandle(it->second.handle, HNDTYPE_DEFAULT);
        for (std::unordered_map<uint64_t, WeakEntry>::iterator it = weaks_.begin();
             it != weaks_.end();
             ++it)
            DestroyHandle(it->second.handle, HNDTYPE_WEAK_DEFAULT);
    }

    comparison::TypeToken DefineType(const comparison::TypeSpec& spec)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t pointerBytes = spec.pointerFields * sizeof(Object*);
        if (pointerBytes > static_cast<size_t>(-1) - spec.scalarBytes - sizeof(Object) - sizeof(uint64_t))
            return comparison::TypeToken{0};
        std::unique_ptr<TypeInfo> info(new TypeInfo());
        info->spec = spec;
        info->identityOffset = sizeof(Object) + pointerBytes + spec.scalarBytes;
        info->objectBytes = info->identityOffset + sizeof(uint64_t);
        size_t baseSize = info->objectBytes + sizeof(ObjHeader);
        baseSize = (baseSize + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
        if (baseSize > UINT_MAX)
            return comparison::TypeToken{0};

        size_t seriesCount = spec.pointerFields == 0 ? 0 : 1;
        size_t prefixBytes = seriesCount * sizeof(CGCDescSeries) + sizeof(size_t);
        info->storage.reset(new uint8_t[prefixBytes + sizeof(MethodTable)]);
        std::memset(info->storage.get(), 0, prefixBytes + sizeof(MethodTable));
        *reinterpret_cast<size_t*>(info->storage.get() + seriesCount * sizeof(CGCDescSeries)) =
            seriesCount;
        info->methodTable =
            reinterpret_cast<MethodTable*>(info->storage.get() + prefixBytes);
        info->methodTable->m_baseSize = static_cast<uint32_t>(baseSize);
        info->methodTable->m_componentSize = 0;
        info->methodTable->m_flags =
            (spec.pointerFields == 0 ? 0 : MTFlag_ContainsGCPointers) |
            (spec.finalizable ? MTFlag_HasFinalizer : 0);
        if (seriesCount != 0)
        {
            CGCDescSeries* series = reinterpret_cast<CGCDescSeries*>(info->storage.get());
            series[0].SetSeriesOffset(sizeof(Object));
            series[0].SetSeriesCount(spec.pointerFields);
            series[0].seriessize -= info->methodTable->m_baseSize;
        }

        uint64_t token = nextType_++;
        methodTables_[info->methodTable] = info.get();
        types_[token] = std::move(info);
        return comparison::TypeToken{token};
    }

    comparison::MutatorToken AttachMutator()
    {
        if (!initialized_)
            return comparison::MutatorToken{0};
        if (GetThread() == NULL)
            ThreadStore::AttachCurrentThread();
        else
            ThreadStore::DisablePreemptiveGC(GetThread());
        std::lock_guard<std::mutex> lock(mutex_);
        uint64_t token = nextMutator_++;
        mutators_.insert(token);
        return comparison::MutatorToken{token};
    }

    void DetachMutator(comparison::MutatorToken mutator)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            mutators_.erase(mutator.value);
        }
        ThreadStore::EnablePreemptiveGC(GetThread());
    }

    comparison::RootToken Allocate(
        comparison::MutatorToken mutator,
        comparison::TypeToken type)
    {
        TypeInfo* typeInfo;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!ValidMutator(mutator))
                return comparison::RootToken{0};
            std::unordered_map<uint64_t, std::unique_ptr<TypeInfo> >::iterator it =
                types_.find(type.value);
            if (it == types_.end())
                return comparison::RootToken{0};
            typeInfo = it->second.get();
        }

        Object* object = AllocateObject(typeInfo->methodTable);
        if (object == NULL)
            return comparison::RootToken{0};
        std::memset(
            reinterpret_cast<uint8_t*>(object) + sizeof(Object),
            0,
            typeInfo->objectBytes - sizeof(Object));
        uint64_t identity = nextIdentity_.fetch_add(1);
        *reinterpret_cast<uint64_t*>(
            reinterpret_cast<uint8_t*>(object) + typeInfo->identityOffset) = identity;
        if (typeInfo->spec.finalizable &&
            !heap_->RegisterForFinalization(-1, object))
            return comparison::RootToken{0};
        OBJECTHANDLE handle = CreateHandle(object, HNDTYPE_DEFAULT);
        if (handle == NULL)
            return comparison::RootToken{0};

        std::lock_guard<std::mutex> lock(mutex_);
        uint64_t root = nextRoot_++;
        roots_[root] = RootEntry{handle, identity};
        metrics_.allocationCount++;
        metrics_.allocatedBytes += typeInfo->methodTable->GetBaseSize();
        return comparison::RootToken{root};
    }

    comparison::RootToken Load(
        comparison::MutatorToken mutator,
        comparison::RootToken owner,
        size_t pointerField)
    {
        RootEntry ownerEntry;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!ValidMutator(mutator) || !FindRoot(owner, &ownerEntry))
                return comparison::RootToken{0};
        }
        Object* ownerObject = HndFetchHandle(ownerEntry.handle);
        TypeInfo* ownerType = FindType(ownerObject);
        if (ownerType == NULL || pointerField >= ownerType->spec.pointerFields)
            return comparison::RootToken{0};
        Object* value = reinterpret_cast<Object**>(
            reinterpret_cast<uint8_t*>(ownerObject) + sizeof(Object))[pointerField];
        if (value == NULL)
            return comparison::RootToken{0};
        TypeInfo* valueType = FindType(value);
        if (valueType == NULL)
            return comparison::RootToken{0};
        uint64_t identity = *reinterpret_cast<uint64_t*>(
            reinterpret_cast<uint8_t*>(value) + valueType->identityOffset);
        OBJECTHANDLE handle = CreateHandle(value, HNDTYPE_DEFAULT);
        if (handle == NULL)
            return comparison::RootToken{0};
        std::lock_guard<std::mutex> lock(mutex_);
        uint64_t root = nextRoot_++;
        roots_[root] = RootEntry{handle, identity};
        return comparison::RootToken{root};
    }

    bool Store(
        comparison::MutatorToken mutator,
        comparison::RootToken owner,
        size_t pointerField,
        comparison::RootToken value)
    {
        RootEntry ownerEntry;
        RootEntry valueEntry;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!ValidMutator(mutator) || !FindRoot(owner, &ownerEntry))
                return false;
            if (value.value != 0 && !FindRoot(value, &valueEntry))
                return false;
        }
        Object* ownerObject = HndFetchHandle(ownerEntry.handle);
        TypeInfo* ownerType = FindType(ownerObject);
        if (ownerType == NULL || pointerField >= ownerType->spec.pointerFields)
            return false;
        Object* valueObject =
            value.value == 0 ? NULL : HndFetchHandle(valueEntry.handle);
        Object** slot = reinterpret_cast<Object**>(
            reinterpret_cast<uint8_t*>(ownerObject) + sizeof(Object)) + pointerField;
        WriteBarrier(slot, valueObject);
        return true;
    }

    comparison::WeakToken MakeWeak(comparison::RootToken root)
    {
        RootEntry rootEntry;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!FindRoot(root, &rootEntry))
                return comparison::WeakToken{0};
        }
        OBJECTHANDLE handle =
            CreateHandle(HndFetchHandle(rootEntry.handle), HNDTYPE_WEAK_DEFAULT);
        if (handle == NULL)
            return comparison::WeakToken{0};
        std::lock_guard<std::mutex> lock(mutex_);
        uint64_t weak = nextWeak_++;
        weaks_[weak] = WeakEntry{handle, rootEntry.identity};
        return comparison::WeakToken{weak};
    }

    size_t DrainFinalizers(
        std::vector<comparison::ObjectIdentity>* finalized)
    {
        size_t count = 0;
        for (;;)
        {
            Object* object = heap_->GetNextFinalizable();
            if (object == NULL)
                break;
            std::lock_guard<std::mutex> lock(mutex_);
            TypeInfo* type = FindType(object);
            if (type == NULL)
                continue;
            uint64_t identity = *reinterpret_cast<uint64_t*>(
                reinterpret_cast<uint8_t*>(object) + type->identityOffset);
            if (finalized != NULL)
                finalized->push_back(comparison::ObjectIdentity{identity});
            count++;
        }
        return count;
    }

    bool Collect(
        comparison::MutatorToken mutator,
        comparison::CollectionKind kind)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!ValidMutator(mutator))
                return false;
        }
        int generation = kind == comparison::CollectionKind::Young ? 0 : -1;
        return SUCCEEDED(heap_->GarbageCollect(generation));
    }

    bool Validate(std::string* error) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::unordered_map<uint64_t, RootEntry>::const_iterator it = roots_.begin();
             it != roots_.end();
             ++it)
        {
            Object* object = HndFetchHandle(it->second.handle);
            if (object == NULL)
                return Fail(error, "strong root handle was cleared");
            TypeInfo* type = FindType(object);
            if (type == NULL)
                return Fail(error, "root object has an unknown method table");
            uint64_t identity = *reinterpret_cast<uint64_t*>(
                reinterpret_cast<uint8_t*>(object) + type->identityOffset);
            if (identity != it->second.identity)
                return Fail(error, "root identity changed during relocation");
        }
        return true;
    }

    mutable std::mutex mutex_;
    IGCHeap* heap_;
    IGCHandleManager* handleManager_;
    bool initialized_;
    std::unordered_map<uint64_t, std::unique_ptr<TypeInfo> > types_;
    std::unordered_map<MethodTable*, TypeInfo*> methodTables_;
    std::set<uint64_t> mutators_;
    std::unordered_map<uint64_t, RootEntry> roots_;
    std::unordered_map<uint64_t, WeakEntry> weaks_;
    uint64_t nextType_;
    uint64_t nextMutator_;
    uint64_t nextRoot_;
    uint64_t nextWeak_;
    std::atomic<uint64_t> nextIdentity_;
    comparison::Metrics metrics_;

private:
    bool ValidMutator(comparison::MutatorToken mutator) const
    {
        return mutators_.find(mutator.value) != mutators_.end();
    }

    bool FindRoot(comparison::RootToken root, RootEntry* entry) const
    {
        std::unordered_map<uint64_t, RootEntry>::const_iterator it = roots_.find(root.value);
        if (it == roots_.end())
            return false;
        *entry = it->second;
        return true;
    }

    TypeInfo* FindType(Object* object) const
    {
        if (object == NULL)
            return NULL;
        MethodTable* methodTable = object->RawGetMethodTable();
        std::unordered_map<MethodTable*, TypeInfo*>::const_iterator it =
            methodTables_.find(methodTable);
        return it == methodTables_.end() ? NULL : it->second;
    }

    static bool Fail(std::string* error, const char* message)
    {
        if (error != NULL)
            *error = message;
        return false;
    }
};

DotNetCollector::DotNetCollector() : impl_(new Impl()) {}
DotNetCollector::~DotNetCollector() {}

const char* DotNetCollector::Name() const
{
    return "dotnet-10.0.1-standalone";
}

comparison::Capabilities DotNetCollector::GetCapabilities() const
{
    bool concurrent = impl_->heap_ != NULL && impl_->heap_->IsConcurrentGCEnabled();
    comparison::Capabilities result = { true, true, concurrent, true, true };
    return result;
}

comparison::TypeToken DotNetCollector::DefineType(const comparison::TypeSpec& spec)
{
    return impl_->DefineType(spec);
}

comparison::MutatorToken DotNetCollector::AttachMutator()
{
    return impl_->AttachMutator();
}

void DotNetCollector::DetachMutator(comparison::MutatorToken mutator)
{
    impl_->DetachMutator(mutator);
}

void DotNetCollector::Poll(comparison::MutatorToken)
{
    ThreadStore::PollForGC();
}

comparison::RootToken DotNetCollector::Allocate(
    comparison::MutatorToken mutator,
    comparison::TypeToken type)
{
    return impl_->Allocate(mutator, type);
}

comparison::RootToken DotNetCollector::Load(
    comparison::MutatorToken mutator,
    comparison::RootToken owner,
    size_t pointerField)
{
    return impl_->Load(mutator, owner, pointerField);
}

bool DotNetCollector::Store(
    comparison::MutatorToken mutator,
    comparison::RootToken owner,
    size_t pointerField,
    comparison::RootToken value)
{
    return impl_->Store(mutator, owner, pointerField, value);
}

void DotNetCollector::ReleaseRoot(
    comparison::MutatorToken,
    comparison::RootToken root)
{
    Impl::RootEntry entry;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        std::unordered_map<uint64_t, Impl::RootEntry>::iterator it =
            impl_->roots_.find(root.value);
        if (it == impl_->roots_.end())
            return;
        entry = it->second;
        impl_->roots_.erase(it);
    }
    DestroyHandle(entry.handle, HNDTYPE_DEFAULT);
}

comparison::WeakToken DotNetCollector::MakeWeak(comparison::RootToken root)
{
    return impl_->MakeWeak(root);
}

bool DotNetCollector::WeakAlive(comparison::WeakToken weak) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    std::unordered_map<uint64_t, Impl::WeakEntry>::const_iterator it =
        impl_->weaks_.find(weak.value);
    return it != impl_->weaks_.end() && HndFetchHandle(it->second.handle) != NULL;
}

void DotNetCollector::ReleaseWeak(comparison::WeakToken weak)
{
    Impl::WeakEntry entry;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex_);
        std::unordered_map<uint64_t, Impl::WeakEntry>::iterator it =
            impl_->weaks_.find(weak.value);
        if (it == impl_->weaks_.end())
            return;
        entry = it->second;
        impl_->weaks_.erase(it);
    }
    DestroyHandle(entry.handle, HNDTYPE_WEAK_DEFAULT);
}

size_t DotNetCollector::DrainFinalizers(
    std::vector<comparison::ObjectIdentity>* finalized)
{
    return impl_->DrainFinalizers(finalized);
}

comparison::ObjectIdentity DotNetCollector::Identity(comparison::RootToken root) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    std::unordered_map<uint64_t, Impl::RootEntry>::const_iterator it =
        impl_->roots_.find(root.value);
    return comparison::ObjectIdentity{
        it == impl_->roots_.end() ? 0 : it->second.identity
    };
}

comparison::ObjectIdentity DotNetCollector::Identity(comparison::WeakToken weak) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    std::unordered_map<uint64_t, Impl::WeakEntry>::const_iterator it =
        impl_->weaks_.find(weak.value);
    return comparison::ObjectIdentity{
        it == impl_->weaks_.end() ? 0 : it->second.identity
    };
}

bool DotNetCollector::Collect(
    comparison::MutatorToken mutator,
    comparison::CollectionKind kind)
{
    return impl_->Collect(mutator, kind);
}

bool DotNetCollector::CollectionInProgress() const
{
    return impl_->heap_ != NULL && impl_->heap_->IsGCInProgressHelper(true);
}

comparison::Metrics DotNetCollector::GetMetrics() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex_);
    comparison::Metrics result = impl_->metrics_;
    if (impl_->heap_ != NULL)
        result.collectionCount = impl_->heap_->CollectionCount(0);
    result.totalPauseNanoseconds = GetTotalGCPauseNanoseconds();
    result.memoryLimitBytes = GetConfiguredGCMemoryLimitBytes();
    return result;
}

bool DotNetCollector::ValidateHeap(std::string* error) const
{
    return impl_->Validate(error);
}

} // namespace dotnet_adapter
