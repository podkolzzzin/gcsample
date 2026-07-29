using System.Diagnostics;
using System.Globalization;
using System.Runtime;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

#pragma warning disable CS0649 // Scalar is layout payload shared by every oracle.
internal sealed class Node
{
    internal Node? Left;
    internal Node? Right;
    internal ulong Scalar;
}

internal sealed class PointerFree
{
    internal ulong First;
    internal ulong Second;
    internal ulong Third;
}
#pragma warning restore CS0649

internal sealed class Options
{
    internal string Scenario = "replace";
    internal int Operations = 1_000_000;
    internal int Anchors = 4_096;
}

internal static class Program
{
    private static readonly string[] Scenarios =
    [
        "replace",
        "old-chain-churn",
        "dead-bursts",
        "pointer-free-bursts",
        "growing-chain",
        "write-churn"
    ];

    private static int Main(string[] args)
    {
        CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
        CultureInfo.CurrentUICulture = CultureInfo.InvariantCulture;

        if (!TryParse(args, out Options options))
            return 2;

        // The JIT variant is a peak-throughput comparison. Warm-up happens
        // outside the measured interval so Tiered PGO and loop OSR can publish
        // optimized code. AOT executes the same path for workload parity.
        int warmOperations = Math.Min(options.Operations, 100_000);
        int warmAnchors = Math.Min(options.Anchors, 4_096);
        object? warmState = Setup(options.Scenario, warmAnchors);
        object? warmResult =
            RunScenario(options.Scenario, warmOperations, warmAnchors, warmState);
        GC.KeepAlive(warmState);
        GC.KeepAlive(warmResult);
        FullCollection();

        object? state = Setup(options.Scenario, options.Anchors);
        FullCollection();

        long allocatedBefore = GC.GetTotalAllocatedBytes(precise: true);
        int gen0Before = GC.CollectionCount(0);
        int gen1Before = GC.CollectionCount(1);
        int gen2Before = GC.CollectionCount(2);
        TimeSpan pauseBefore = GC.GetTotalPauseDuration();
        using Process process = Process.GetCurrentProcess();
        TimeSpan cpuBefore = process.TotalProcessorTime;

        long wallStart = Stopwatch.GetTimestamp();
        object? result =
            RunScenario(options.Scenario, options.Operations, options.Anchors, state);
        FullCollection();
        GC.KeepAlive(state);
        GC.KeepAlive(result);
        long wallEnd = Stopwatch.GetTimestamp();

        process.Refresh();
        TimeSpan cpuAfter = process.TotalProcessorTime;
        long allocatedAfter = GC.GetTotalAllocatedBytes(precise: true);
        int gen0 = GC.CollectionCount(0) - gen0Before;
        int gen1 = GC.CollectionCount(1) - gen1Before;
        int gen2 = GC.CollectionCount(2) - gen2Before;
        long pauseNanoseconds =
            (GC.GetTotalPauseDuration() - pauseBefore).Ticks * 100;
        long wallNanoseconds = (long)(
            (wallEnd - wallStart) *
            (1_000_000_000.0 / Stopwatch.Frequency));
        long cpuNanoseconds = (cpuAfter - cpuBefore).Ticks * 100;
        int timedAllocations =
            options.Scenario == "write-churn" ? 0 : options.Operations;
        double operationsPerSecond =
            options.Operations * 1_000_000_000.0 / wallNanoseconds;
        double allocationsPerSecond =
            timedAllocations * 1_000_000_000.0 / wallNanoseconds;
        string mode = RuntimeFeature.IsDynamicCodeSupported
            ? "dotnet-11-preview6-jit-tieredpgo"
            : "dotnet-11-preview6-nativeaot-speed";

        Console.WriteLine(
            $"{{\"collector\":\"{mode}\"," +
            $"\"scenario\":\"{options.Scenario}\"," +
            $"\"runtime\":\"{RuntimeInformation.FrameworkDescription}\"," +
            $"\"server_gc\":{GCSettings.IsServerGC.ToString().ToLowerInvariant()}," +
            $"\"operations\":{options.Operations}," +
            $"\"allocations\":{timedAllocations}," +
            $"\"anchors\":{options.Anchors}," +
            $"\"warmup_operations\":{warmOperations}," +
            $"\"wall_ns\":{wallNanoseconds}," +
            $"\"cpu_ns\":{cpuNanoseconds}," +
            $"\"peak_rss_bytes\":{process.PeakWorkingSet64}," +
            $"\"operations_per_second\":{operationsPerSecond:F3}," +
            $"\"allocations_per_second\":{allocationsPerSecond:F3}," +
            $"\"collector_allocations\":{timedAllocations}," +
            $"\"allocated_bytes\":{allocatedAfter - allocatedBefore}," +
            $"\"collections\":{gen0}," +
            $"\"gen0_collections\":{gen0}," +
            $"\"gen1_collections\":{gen1}," +
            $"\"gen2_collections\":{gen2}," +
            $"\"pause_ns\":{pauseNanoseconds}}}");
        return 0;
    }

    private static object? Setup(string scenario, int anchors)
    {
        if (scenario is "replace" or "write-churn")
        {
            Node[] roots = new Node[anchors];
            for (int i = 0; i < roots.Length; i++)
                roots[i] = new Node();
            return roots;
        }

        if (scenario == "old-chain-churn")
        {
            Node? head = null;
            for (int i = 0; i < anchors; i++)
                head = new Node { Left = head };
            return head;
        }

        return null;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object? RunScenario(
        string scenario,
        int operations,
        int anchors,
        object? state)
    {
        return scenario switch
        {
            "replace" => Replace(operations, (Node[])state!),
            "old-chain-churn" => OldChainChurn(operations, (Node)state!),
            "dead-bursts" => DeadBursts(operations, anchors),
            "pointer-free-bursts" => PointerFreeBursts(operations, anchors),
            "growing-chain" => GrowingChain(operations),
            "write-churn" => WriteChurn(operations, (Node[])state!),
            _ => throw new ArgumentOutOfRangeException(nameof(scenario))
        };
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object Replace(int operations, Node[] anchors)
    {
        for (int i = 0; i < operations; i++)
        {
            Node value = new();
            Node owner = anchors[i % anchors.Length];
            if ((i & 1) == 0)
                owner.Left = value;
            else
                owner.Right = value;
        }
        return anchors;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object OldChainChurn(int operations, Node head)
    {
        for (int i = 0; i < operations; i++)
            head.Right = new Node();
        return head;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object DeadBursts(int operations, int batchSize)
    {
        Node?[] burst = new Node?[batchSize];
        int index = 0;
        for (int i = 0; i < operations; i++)
        {
            burst[index++] = new Node();
            if (index == burst.Length)
            {
                Array.Clear(burst);
                index = 0;
            }
        }
        Array.Clear(burst);
        return burst;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object PointerFreeBursts(int operations, int batchSize)
    {
        PointerFree?[] burst = new PointerFree?[batchSize];
        int index = 0;
        for (int i = 0; i < operations; i++)
        {
            burst[index++] = new PointerFree { First = (ulong)i };
            if (index == burst.Length)
            {
                Array.Clear(burst);
                index = 0;
            }
        }
        Array.Clear(burst);
        return burst;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object? GrowingChain(int operations)
    {
        Node? head = null;
        for (int i = 0; i < operations; i++)
            head = new Node { Left = head };
        return head;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static object WriteChurn(int operations, Node[] anchors)
    {
        for (int i = 0; i < operations; i++)
        {
            Node owner = anchors[i % anchors.Length];
            Node value = anchors[(int)(((long)i * 17 + 1) % anchors.Length)];
            if ((i & 1) == 0)
                owner.Left = value;
            else
                owner.Right = value;
        }
        return anchors;
    }

    private static void FullCollection()
    {
        GC.Collect(
            GC.MaxGeneration,
            GCCollectionMode.Forced,
            blocking: true,
            compacting: true);
        GC.WaitForPendingFinalizers();
    }

    private static bool TryParse(string[] args, out Options options)
    {
        options = new Options();
        for (int i = 0; i < args.Length; i++)
        {
            if (i + 1 >= args.Length)
                return Usage();
            string value = args[++i];
            switch (args[i - 1])
            {
                case "--scenario":
                    if (!Scenarios.Contains(value, StringComparer.Ordinal))
                        return Usage();
                    options.Scenario = value;
                    break;
                case "--operations":
                case "--allocations":
                    if (!int.TryParse(
                            value,
                            NumberStyles.None,
                            CultureInfo.InvariantCulture,
                            out options.Operations) ||
                        options.Operations <= 0)
                        return Usage();
                    break;
                case "--anchors":
                    if (!int.TryParse(
                            value,
                            NumberStyles.None,
                            CultureInfo.InvariantCulture,
                            out options.Anchors) ||
                        options.Anchors <= 0)
                        return Usage();
                    break;
                default:
                    return Usage();
            }
        }
        return true;
    }

    private static bool Usage()
    {
        Console.Error.WriteLine(
            "usage: [--scenario replace|old-chain-churn|dead-bursts|" +
            "pointer-free-bursts|growing-chain|write-churn] " +
            "[--operations N] [--anchors N]");
        return false;
    }
}
