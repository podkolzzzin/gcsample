.NET GC Integration sample
==========================

> GitHub mirror of the [original repository on Codeberg](https://codeberg.org/kant2002/gcsample), created by [@kant2002](https://github.com/kant2002).

This is small example how you can use GC from .NET runtime in your applications. It's based on the [GC Sample](https://github.com/dotnet/runtime/tree/main/src/coreclr/gc/sample) from .NET runtime repository, and for now main value is build plumbing which allow you to build and use .NET GC outside of .NET runtime repository.

## Prerequisites

The Linux build needs a C/C++ toolchain, CMake 3.26 or newer, Git, and the
sources of [.NET Runtime](https://github.com/dotnet/runtime/). On Debian or
Ubuntu:

```sh
sudo apt install build-essential cmake git
```

The tested runtime tag is recorded in `.runtime-version`. The bootstrap script
clones that tag beside this repository, builds the host, and runs every test:

```sh
./scripts/bootstrap.sh
```

To use an existing runtime checkout, pass it explicitly:

```sh
./scripts/bootstrap.sh /path/to/runtime
```

## Manual build

```sh
cmake -B build -S .
cmake --build build
ctest --test-dir build --output-on-failure
```

## How to run

Run the full scenario suite or one named scenario:

```sh
./build/minimal/minimal
./build/minimal/minimal shared-subgraph
```

The executable returns nonzero on a failed invariant and prints `PASS` for each
completed scenario.

Current scenarios cover allocation pressure, registered roots and relocation,
chains, deep and wide graphs, shared subgraphs, self-references, unreachable
cycles, deterministic irregular graphs, pointer-dense and pointer-free large
objects, weak handles, an old-to-young write-barrier edge, and four concurrent
mutators. A dedicated pointer-churn scenario performs 20,000 stores while the
collectors are concurrently marking, and a 100,000-object retained set is
collapsed to verify recovery and scavenging. Finalizable objects retain their
referents for one extra cycle on both adapters. The shared scenarios run
unchanged against both collector adapters. Together with the original minimal
host cases, CTest registers 40 correctness tests:

```sh
./build/dotnet_adapter/dotnet_gc_conformance
./build/go_port/go_gc_conformance
```

## Equal-operation benchmark

Use a Release build and run each collector in a fresh process. The runner
alternates process order between repetitions and writes newline-delimited JSON:

```sh
cmake -B build-release -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
./scripts/compare.sh build-release 1000000 4096 5 > comparison.ndjson
```

An optional fifth argument applies one byte budget to Go's soft memory
controller and .NET's heap hard limit:

```sh
./scripts/compare.sh build-release 1000000 4096 5 67108864
```

Both adapters execute the same compiled allocation/store/root operation loop.
Wall time, process CPU time, peak resident memory, and throughput are measured
by the common harness. Collector-specific fields are emitted as `null` when
the host cannot supply them; they are never synthesized as zero. The Go port
also reports fast small allocations, cache hits, and central refills, making
allocator-path changes visible independently of wall-clock noise.

The benchmark accepts six operation shapes:

```sh
./build-release/go_port/go_gc_conformance --benchmark \
    --scenario old-chain-churn --operations 1000000 --anchors 250000
```

`replace` overwrites references in an established live set, `old-chain-churn`
adds short-lived objects around one retained old graph, `dead-bursts` releases
objects in batches, `pointer-free-bursts` allocates 24-byte scalar-only objects,
`growing-chain` retains every timed allocation, and `write-churn` measures
stores without timed allocations. The suite runs `dead-bursts` both with
4,096-object batches and immediate release. Every implementation first runs
100,000 operations of the selected scenario on a separate warm-up state. The
complete eight-profile matrix covers the C++ Go port, standalone .NET, Go
c-shared, native Go, .NET 11 JIT with Tiered PGO, and .NET 11 NativeAOT
optimized for speed:

```sh
./scripts/bootstrap-dotnet11.sh
./scripts/build-dotnet-oracle.sh
cmake -B build-go-cshared -S . -DCMAKE_BUILD_TYPE=Release \
    -DGCSAMPLE_BUILD_GO_CSHARED=ON
cmake --build build-go-cshared
./scripts/benchmark-suite.sh build-go-cshared 7 \
    > benchmark-suite.ndjson
```

The pinned native .NET version is .NET 11 Preview 6. The JIT build disables
ReadyToRun so warmed methods reach Tier1 with Dynamic PGO. The NativeAOT build
uses `OptimizationPreference=Speed`. Both use Workstation GC because it won the
aggregate Server-versus-Workstation sweep for this single-mutator matrix.

The Go implementation is currently an experimental C++ port, not the production
Go runtime. Its results are useful for developing the embedding and workload
contract, but are not yet evidence of production Go-versus-.NET performance.

When an exact Go 1.22.2 toolchain is available, the optional fidelity oracle
runs the equivalent 24-byte, two-pointer allocation/root loop in native Go and
alternates it with the C++ port:

```sh
./scripts/compare-go-oracle.sh build-release 1000000 4096 5 \
    > go-fidelity.ndjson
```

The oracle is a calibration tool rather than a third adapter: it uses Go's
compiler and runtime directly, is not part of the CMake build, and is not needed
for the correctness suite. An optional fifth argument applies
`debug.SetMemoryLimit` and the matching port memory limit.

One million allocations are useful for a quick check but are sensitive to
process-start and scheduler noise. Use ten million or more when comparing
steady-state collector/runtime overhead:

```sh
./scripts/compare-go-oracle.sh build-release 10000000 4096 15 \
    > go-fidelity-steady-state.ndjson
```

## Native Go called from C++

An optional Linux adapter builds a real Go runtime as a C shared library and
calls it from the same C++ benchmark harness. Objects and pointer fields live in
the Go heap; C++ retains only reusable generation-checked integer handles. This
measures a deployment shape that the pure-Go oracle does not: three actual
C++-to-Go ABI crossings for each allocate/store/release iteration.

It is deliberately benchmark-only. Go does not expose the weak-reference and
finalizer-control APIs needed by the complete collector-neutral conformance
contract.

```sh
cmake -B build-go-cshared -S . \
    -DCMAKE_BUILD_TYPE=Release \
    -DGCSAMPLE_BUILD_GO_CSHARED=ON
cmake --build build-go-cshared
ctest --test-dir build-go-cshared -R go-cshared --output-on-failure
./scripts/compare-cshared.sh build-go-cshared 1000000 4096 9 \
    > cshared-comparison.ndjson
```

On the current host, the seven-run `replace` medians with 4,096 old roots were
114.8 ms for the C++ Go port, 122.4 ms for standalone .NET, and 358.2 ms for
native Go through the fine-grained shared-library boundary. The c-shared result
is not a Go GC regression: it includes roughly three million cross-runtime
calls. A practical application should expose coarse batch or domain operations
instead of treating exported Go functions as a replacement for `malloc`.

## How it works

The sample provides three super minimal things which is required to use GC from .NET runtime in your applications.

- Interface between GC and EE (your environment). This is class GCToEEInterface.
- Thread store for storing list of Threads managed by GC. This is class ThreadStore.
- Managed thread abstraction. This is class Thread.

Current minimal EE is intentionally small.

- Application-created managed threads use cooperative safepoints; GC-created
  background threads run as preemptive GC-special threads.
- it exposes the shared comparison memory budget as .NET's `GCHeapHardLimit`,
  but does not provide a general application-configuration system
- it exposes explicit finalizer-queue draining for the comparison adapter but
  does not run a general-purpose asynchronous finalizer thread
- it does not support diagnostic inspecting of the EE
- it supports explicitly registered exact roots, but not compiler-generated
  stack maps
- it does not support producing ETW events from GC

Implemented runtime services include

- getting and enumeration of allocation contexts
- managing preemptive GC
- cooperative stop-the-world suspension and resumption
- software write-watch tracking required by background GC on Unix

Linux x64 is supported and continuously exercised by CTest. Windows remains
supported by the original build path; macOS has not yet been verified.

The infrastructure and fidelity gates required for the planned standalone Go
collector are documented in [docs/go-gc-port.md](docs/go-gc-port.md).
The project’s motivation and original .NET extraction are described in
[Integrating .NET GC in your C++ application](https://kant2002.github.io/en/dotnet/open-source/2026/07/12/dotnet-gc.html).

Data types defined in the environment.

```csharp
class My
{
    public My m_pOther1;
    public int dummy_inbetween;
    public My m_pOther2;
}
```

The code which is run with GC usage if it would be reinterpreted in C#.

```csharp
My pObj = new My();
for (int i = 0; i < 1000000; i++)
{
    var pBefore = pObj.m_pOther1;
    var p = new My();
    var pAfter = pObj.m_pOther1;
    pObj.m_pOther1 = p;
}

var ohWeak = WeakReference.Create(pObj);
pObj = null;
GC.Collect();
Debug.Assert(ohWeak.IsAlive == false);
```
