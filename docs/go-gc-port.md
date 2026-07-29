# Go GC port boundary

The comparison target is the GC from Go 1.22.2, matching the Go toolchain
currently used to derive the port. The version must remain pinned: Go runtime
internals are not a stable embedding API.

This is not equivalent to calling Go through cgo. The final collector must be
compiled as C/C++ and expose the same collector-neutral workload interface as
the standalone .NET GC host.

The comparison motivation follows the distinction made in
[Integrating .NET GC in your C++ application](https://kant2002.github.io/en/dotnet/open-source/2026/07/12/dotnet-gc.html):
runtime-level comparisons otherwise conflate the collector with the surrounding
language runtime. This repository therefore makes the host boundary explicit.

## Current implementation status

The C++ port currently implements:

- the Go 1.22.2 8 KiB page geometry and generated 68-entry size-class table;
- page-aligned spans, large-object spans, zeroing, slot reuse, and off-object
  allocation and mark bitmaps;
- P-like thread-affine mutator leases and ownership of size-class spans, with
  off-phase fast allocation, stores, and root release outside the central heap
  mutex; `Poll` is the cooperative lease handoff/safepoint;
- a page-to-span heap index, replacing the earlier per-object hash index, plus
  dense type/mutator tables and reusable generation-checked root slots with
  cached fast-store descriptors;
- exact scanning from collector-neutral type descriptors and stable root/weak
  tokens;
- buffered iterative marking with a four-thread marker pool, worker-local
  queues, 64-object scan batches, global root/barrier injection, and work
  stealing;
- concurrent mark phases and hybrid Yuasa deletion/Dijkstra insertion barriers;
- 256-entry per-mutator write-barrier buffers, including mandatory flushing
  during distributed termination;
- black allocation during marking, proportional allocation assists, and
  assist-or-park behavior at the hard heap goal;
- a Go-style bounded trigger derived from a four-cycle allocation/scan feedback
  estimate and a 25% background-utilization target;
- `GCSAMPLE_MEMORY_LIMIT`, used as a soft Go heap goal and the .NET heap hard
  limit for equal-budget process runs;
- sweep jobs split by span, allowing mutators to run between sweep jobs;
- empty-span page discard on Unix, reported separately as scavenged bytes;
- explicit full collections that finish an automatic cycle and then run a
  fresh forced cycle, matching the conformance contract.
- finalizable types, f-reachable referent marking, explicit queue draining, and
  reclamation after the post-finalization collection.
- compact 32-bit per-slot type tokens plus lazy finalization and test-contract
  object identities, so ordinary allocations do not carry metadata that
  production Go does not need.

The common correctness suite now covers chains, self edges, cycles, shared and
irregular subgraphs, 200,000-object depth, 32,767-object width, allocation
pressure, pointer-dense and pointer-free large objects, weak liveness, and four
mutators. A dedicated workload observes the concurrent mark phase and performs
20,000 pointer updates during it. The same source drives the .NET and Go
adapters. The standalone .NET host now supports GC-created background threads,
so both adapters advertise and exercise concurrent marking. A separate
100,000-object live-set-collapse case verifies reclamation and page discard
after retained memory becomes unreachable. A 64 MiB constrained-memory test
exercises both adapters, and a finalization test verifies one-cycle referent
retention. A stale-root test verifies that slot reuse cannot make an old token
refer to or release a newer object.

This is not yet a faithful performance substitute for Go's production runtime:

- central-list refills, large allocations, and GC-phase operations still use a
  global heap mutex; the thread-affine lease is cooperatively handed off rather
  than preempted through Go scheduler Ps and compiler/runtime safepoints;
- worker queues are tied to host threads rather than Go Ps and lack scheduler
  preemption, fractional/idle worker modes, and the production CPU limiter;
- the feedback controller uses host-observable allocation/scan timing rather
  than Go's complete per-P CPU accounting;
- scavenging only discards completely empty spans; it lacks Go's background
  retained-span scavenger, utilization policy, and memory-pressure controller;
- assists consume background scan credit and over-assist in 64 KiB batches, but
  the accounting is process-wide rather than Go's per-P slack batches;
- finalizer draining is explicit and lacks Go's asynchronous finalizer
  goroutine, resurrection API, and full special-record ordering;
- compiler stack maps, huge-page policy, and runtime diagnostics remain absent.

Consequently, conformance results are meaningful today, while benchmark results
remain engineering measurements of this port and must be labeled experimental.

## What must be ported

Go's collector is a precise, non-generational, non-compacting, concurrent
mark-and-sweep collector. The collector is inseparable from several runtime
services, so copying only `mgc.go` cannot produce a meaningful port.

| Go runtime area | Standalone replacement |
| --- | --- |
| `malloc.go`, `mcache.go`, `mcentral.go`, `mheap.go`, `msize.go` | Arenas, pages, size-class spans, per-mutator caches, central lists, large-object allocation |
| `mbitmap.go` | Allocation and mark bitmaps plus exact object pointer masks |
| compiler-emitted type metadata | Explicit type descriptors supplied by the common workload |
| stack maps and global maps | Registered root slots; later, exact suspended-thread root maps |
| `mbarrier.go`, `mwbbuf.go` | Yuasa/Dijkstra hybrid write barrier and per-mutator barrier buffers |
| `mgcwork.go`, `mgcmark.go` | Local/global grey-object work buffers, root jobs, object scanning, work stealing |
| `mgc.go` | Sweep termination, concurrent mark, mark termination, and concurrent sweep phase machine |
| `mgcpacer.go` | Heap goal, CPU utilization target, assist ratio, and memory-limit controller |
| `mgcsweep.go`, `mgcscavenge.go` | Span sweeping and physical-page scavenging |
| `proc.go`, goroutine/P scheduler | Mutator registration, safepoints, stop-the-world handshake, background worker pool, mutator assists |
| `mfinal.go`, specials in `mheap.go` | Weak references, finalizable-type metadata, f-reachable marking, and an explicit finalizer-drain contract shared by both hosts |

The authoritative algorithm overview is in
[`runtime/mgc.go`](https://github.com/golang/go/blob/go1.22.2/src/runtime/mgc.go).
The exact scanning path is in
[`runtime/mgcmark.go`](https://github.com/golang/go/blob/go1.22.2/src/runtime/mgcmark.go),
work buffers in
[`runtime/mgcwork.go`](https://github.com/golang/go/blob/go1.22.2/src/runtime/mgcwork.go),
and pacing in
[`runtime/mgcpacer.go`](https://github.com/golang/go/blob/go1.22.2/src/runtime/mgcpacer.go).

## Port sequence and fidelity gates

1. Implement the span allocator and precise type/mark bitmaps. Verify size
   classes, alignment, zeroing, interior-pointer rejection, and reuse.
2. Add stop-the-world mark/sweep using the real bitmap and work-buffer
   structures. Run graph, subgraph, alias, cycle, deep-chain, and weak-root
   conformance tests.
3. Add registered mutators and a safepoint handshake. No concurrent marking is
   permitted until every pointer mutation goes through the barrier.
4. Port the hybrid write barrier and buffer flushing. Stress deletion,
   insertion, stack-to-heap, heap-to-stack, and black-to-white mutations.
5. Port parallel workers and distributed mark termination. Validate with
   randomized schedules and ThreadSanitizer.
6. Port concurrent sweeping, allocation assists, the pacer, and the memory
   limit. Only after this gate may performance results be described as a Go GC
   comparison.
7. Add finalization, weak references, scavenging, huge objects, and optional
   conservative diagnostics as separately reported feature groups.

Each phase retains the BSD license notices from the corresponding Go sources
and records the source tag and source function beside translated code.

## Equal-condition workload contract

Both collectors must consume the same deterministic operation stream:

- declare a type by object size and pointer-field offsets;
- register/unregister a mutator and root slot;
- allocate an object and return a stable workload ID;
- store a reference through the collector's required write barrier;
- clear a reference;
- force a collection and wait for the requested completion point;
- query liveness and collector counters;
- start/join mutator phases using a seeded schedule.

Stable workload IDs must not expose addresses because .NET moves objects and Go
does not. Correctness checks use root/weak handles and graph relationships.
Timed results exclude trace parsing, setup, verification, and logging.

The current common suite is:

1. allocation pressure with fixed live-set ratios;
2. chains, wide graphs, shared subgraphs, self references, and unreachable cycles;
3. old-to-young mutation (important to .NET even though Go is non-generational);
4. pointer churn during collection;
5. deep graphs that overflow naive recursive markers;
6. large pointer-rich and pointer-free objects;
7. multiple mutators with skewed allocation rates;
8. weak references and finalizers, reported separately;
9. constrained-memory pacing and recovery after live-set collapse.

Report wall time, CPU time, maximum committed/resident bytes, allocation
throughput, live bytes, collection count, total pause time, pause percentiles,
mark-assist time, and bytes returned to the OS. Unsupported or semantically
different counters must be marked unavailable rather than approximated.

The common benchmark harness already reports wall time, process CPU time, peak
RSS, throughput, collection count, mark/assist work, assist time, and pause time
as newline-delimited JSON. The port also reports empty-span scavenged bytes on
Unix, along with fast small allocations, cache hits, and refills. Availability
bits cause unsupported counters to be serialized as `null`. Pause percentiles
and committed bytes remain pending because neither adapter currently exposes
equivalent event streams for them.

ThreadSanitizer is a required fidelity gate, but the current development
container cannot initialize its shadow address space (`unexpected memory
mapping`). AddressSanitizer/UBSan and repeated concurrent-mutator stress are
clean; TSan still needs to run on a compatible host before the concurrency gate
can be considered closed.

## Current validation

The Linux x64 Release build against .NET Runtime v10.0.1 currently passes all
40 registered CTest cases. Both adapters also pass their complete shared suite
in a single process, including constrained-memory and finalization state carried
across scenarios. The Go port passes its complete suite under AddressSanitizer
and UndefinedBehaviorSanitizer, builds without `-Wall -Wextra -Wpedantic`
warnings. The new P-like fast path passed 100 consecutive combined
pointer-churn, root-reuse, and multi-mutator stress runs. The alternating
benchmark has also been exercised with a 64 MiB setting, with both NDJSON
records reporting the same configured memory limit.

The allocator changes were measured with fifteen alternating Release runs of
one million allocations and 4,096 retained anchors. On this development host,
the median Go-port/.NET wall-time ratio fell from 2.83 to 1.03
(366.9/129.6 ms before, 129.4/126.0 ms after), while the Go-port peak RSS fell
from about 19.6 MiB to 12.4 MiB. The Go records report about 997,060 cache hits
and 2,940 refills per run, with roughly 994,800 allocations completing on the
P-like fast path. Test-contract object identities are allocated lazily only for
weak, finalizable, or explicitly inspected objects, rather than adding metadata
work to every allocation. These numbers characterize this host and experimental
port; they are not production Go benchmark claims.

An additional native-Go oracle removes the .NET adapter from the comparison and
runs the equivalent loop as compiled Go 1.22.2 code. Across 31 alternating
fresh-process runs of one million allocations on this host, native Go's median
was 69.8 ms versus 128.0 ms for the C++ port, a 1.83 ratio. This short run is
sensitive to process-start and scheduler noise.

The steadier measurement uses 31 alternating runs of ten million allocations.
The port's median was 1.024 s versus 0.899 s for native Go, reducing the
wall-time ratio to 1.14; process CPU time was 1.218 versus 1.082 s, a 1.13
ratio. The port's wall-time interquartile range was 1.010-1.055 s. Median peak
RSS was about 12.8 MiB for the port and 7.5 MiB for native
Go. They reported 63 and 69 collections and similar total stop-the-world pause
time (4.49 and 4.76 ms). The remaining gap is therefore dominated by compiler
stack maps, direct pointers, the scheduler/P integration, and the neutral
virtual root-token API rather than pauses or basic mark/sweep throughput. The
native oracle has different compiler and scheduler integration by design; it
is a reality check, not an equal-host collector comparison.

Run it with an exact Go 1.22.2 toolchain:

```sh
./scripts/compare-go-oracle.sh build-release 10000000 4096 15 \
    > go-fidelity.ndjson
```

The oracle is optional, builds into a temporary directory, and does not add Go
as a dependency of the CMake targets or correctness tests. Its fifth argument
sets the same byte memory limit for both processes.

## Native Go shared-library boundary

`GCSAMPLE_BUILD_GO_CSHARED=ON` adds a separate benchmark-only adapter. The
common C++ harness calls a Go `c-shared` library, while the two-pointer,
24-byte node and its graph remain entirely in the native Go heap. A Go-owned
root table exposes reusable generation-checked 64-bit handles, so released
handles do not retain objects and stale handles cannot resolve after slot reuse.

This variant answers a different question from the pure-Go oracle: whether a
C++ application can delegate ownership to native Go without porting the
collector. It can, but a fine-grained ABI is expensive. Nine alternating 1M
runs measured 362.3 ms for c-shared Go, compared with 115.1 ms for the C++ port
and 126.3 ms for standalone .NET. The Go runtime reported about 1,000,056
allocations and seven collections, confirming that root-slot reuse avoids the
five-allocation-per-operation overhead of `runtime/cgo.Handle`; the remaining
cost is dominated by three cross-runtime calls per iteration.

The adapter intentionally rejects the graph conformance scenarios. Native Go
does not publish the weak-handle, finalizer scheduling, exact liveness query,
or dynamic type-descriptor APIs required by that suite. Production integration
should expose batched operations or Go-owned domain methods rather than one ABI
call per pointer operation.
