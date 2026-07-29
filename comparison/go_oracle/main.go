package main

import (
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"runtime"
	"runtime/debug"
	"strconv"
	"syscall"
	"time"
)

type node struct {
	left   *node
	right  *node
	scalar uint64
}

type pointerFree struct {
	first  uint64
	second uint64
	third  uint64
}

type result struct {
	Collector            string  `json:"collector"`
	Scenario             string  `json:"scenario"`
	Operations           int     `json:"operations"`
	Allocations          int     `json:"allocations"`
	Anchors              int     `json:"anchors"`
	WarmupOperations     int     `json:"warmup_operations"`
	WallNS               int64   `json:"wall_ns"`
	CPUNS                int64   `json:"cpu_ns"`
	PeakRSSBytes         int64   `json:"peak_rss_bytes"`
	OperationsPerSecond  float64 `json:"operations_per_second"`
	AllocationsPerSecond float64 `json:"allocations_per_second"`
	CollectorAllocations uint64  `json:"collector_allocations"`
	Collections          uint32  `json:"collections"`
	PauseNS              uint64  `json:"pause_ns"`
	HeapAllocBytes       uint64  `json:"heap_alloc_bytes"`
	HeapObjects          uint64  `json:"heap_objects"`
	MemoryLimitBytes     int64   `json:"memory_limit_bytes"`
}

func processUsage() (cpuNS int64, peakRSSBytes int64) {
	var usage syscall.Rusage
	if err := syscall.Getrusage(syscall.RUSAGE_SELF, &usage); err != nil {
		return 0, 0
	}
	cpuNS = usage.Utime.Sec*1e9 + usage.Utime.Usec*1e3 +
		usage.Stime.Sec*1e9 + usage.Stime.Usec*1e3
	// Linux reports Maxrss in KiB.
	peakRSSBytes = usage.Maxrss * 1024
	return cpuNS, peakRSSBytes
}

func configuredMemoryLimit() int64 {
	text := os.Getenv("GCSAMPLE_MEMORY_LIMIT")
	if text == "" || text == "0" {
		return 0
	}
	value, err := strconv.ParseInt(text, 10, 64)
	if err != nil || value <= 0 {
		fmt.Fprintf(os.Stderr, "invalid GCSAMPLE_MEMORY_LIMIT: %q\n", text)
		os.Exit(2)
	}
	debug.SetMemoryLimit(value)
	return value
}

func setupScenario(scenario string, anchorCount int) (anchors []*node, oldChainHead *node) {
	if scenario == "replace" || scenario == "write-churn" {
		anchors = make([]*node, anchorCount)
		for i := range anchors {
			anchors[i] = new(node)
		}
	}
	if scenario == "old-chain-churn" {
		for i := 0; i < anchorCount; i++ {
			oldChainHead = &node{left: oldChainHead}
		}
	}
	return anchors, oldChainHead
}

func runScenario(
	scenario string,
	operationCount int,
	anchorCount int,
	anchors []*node,
	oldChainHead *node,
) *node {
	switch scenario {
	case "replace":
		runReplace(operationCount, anchors)
		return nil
	case "old-chain-churn":
		runOldChainChurn(operationCount, oldChainHead)
		return nil
	case "dead-bursts":
		runDeadBursts(operationCount, anchorCount)
		return nil
	case "pointer-free-bursts":
		runPointerFreeBursts(operationCount, anchorCount)
		return nil
	case "growing-chain":
		return runGrowingChain(operationCount)
	case "write-churn":
		runWriteChurn(operationCount, anchors)
		return nil
	}
	panic("unknown scenario")
}

func runReplace(operationCount int, anchors []*node) {
	for i := 0; i < operationCount; i++ {
		value := new(node)
		anchor := anchors[i%len(anchors)]
		if i&1 == 0 {
			anchor.left = value
		} else {
			anchor.right = value
		}
	}
}

func runOldChainChurn(operationCount int, oldChainHead *node) {
	for i := 0; i < operationCount; i++ {
		oldChainHead.right = new(node)
	}
}

func runDeadBursts(operationCount int, anchorCount int) {
	burst := make([]*node, 0, anchorCount)
	for i := 0; i < operationCount; i++ {
		burst = append(burst, new(node))
		if len(burst) == anchorCount {
			clear(burst)
			burst = burst[:0]
		}
	}
	clear(burst)
}

func runPointerFreeBursts(operationCount int, anchorCount int) {
	burst := make([]*pointerFree, 0, anchorCount)
	for i := 0; i < operationCount; i++ {
		burst = append(burst, &pointerFree{first: uint64(i)})
		if len(burst) == anchorCount {
			clear(burst)
			burst = burst[:0]
		}
	}
	runtime.KeepAlive(burst)
}

func runGrowingChain(operationCount int) *node {
	var chainHead *node
	for i := 0; i < operationCount; i++ {
		chainHead = &node{left: chainHead}
	}
	return chainHead
}

func runWriteChurn(operationCount int, anchors []*node) {
	for i := 0; i < operationCount; i++ {
		owner := anchors[i%len(anchors)]
		value := anchors[(i*17+1)%len(anchors)]
		if i&1 == 0 {
			owner.left = value
		} else {
			owner.right = value
		}
	}
}

func main() {
	operations := flag.Int("operations", 0, "number of timed operations")
	allocations := flag.Int("allocations", 1_000_000, "legacy alias for operations")
	anchorCount := flag.Int("anchors", 4096, "retained roots or burst size")
	scenario := flag.String(
		"scenario",
		"replace",
		"replace, old-chain-churn, dead-bursts, pointer-free-bursts, "+
			"growing-chain, or write-churn")
	flag.Parse()
	operationCount := *operations
	if operationCount == 0 {
		operationCount = *allocations
	}
	if operationCount <= 0 || *anchorCount <= 0 {
		fmt.Fprintln(os.Stderr, "operations and anchors must be positive")
		os.Exit(2)
	}
	switch *scenario {
	case "replace", "old-chain-churn", "dead-bursts", "pointer-free-bursts",
		"growing-chain", "write-churn":
	default:
		fmt.Fprintf(os.Stderr, "unknown scenario: %s\n", *scenario)
		os.Exit(2)
	}

	memoryLimit := configuredMemoryLimit()

	warmOperations := min(operationCount, 100_000)
	warmAnchorsCount := min(*anchorCount, 4_096)
	warmAnchors, warmOldChainHead :=
		setupScenario(*scenario, warmAnchorsCount)
	warmResult := runScenario(
		*scenario,
		warmOperations,
		warmAnchorsCount,
		warmAnchors,
		warmOldChainHead)
	runtime.KeepAlive(warmAnchors)
	runtime.KeepAlive(warmOldChainHead)
	runtime.KeepAlive(warmResult)
	runtime.GC()

	anchors, oldChainHead := setupScenario(*scenario, *anchorCount)

	runtime.GC()
	var before runtime.MemStats
	runtime.ReadMemStats(&before)
	cpuBefore, _ := processUsage()
	start := time.Now()

	chainHead := runScenario(
		*scenario,
		operationCount,
		*anchorCount,
		anchors,
		oldChainHead)
	runtime.GC()
	runtime.KeepAlive(anchors)
	runtime.KeepAlive(chainHead)
	runtime.KeepAlive(oldChainHead)
	wallNS := time.Since(start).Nanoseconds()
	cpuAfter, peakRSS := processUsage()
	var after runtime.MemStats
	runtime.ReadMemStats(&after)

	timedAllocations := operationCount
	if *scenario == "write-churn" {
		timedAllocations = 0
	}
	output := result{
		Collector:            runtime.Version() + "-native-oracle",
		Scenario:             *scenario,
		Operations:           operationCount,
		Allocations:          timedAllocations,
		Anchors:              *anchorCount,
		WarmupOperations:     warmOperations,
		WallNS:               wallNS,
		CPUNS:                cpuAfter - cpuBefore,
		PeakRSSBytes:         peakRSS,
		OperationsPerSecond:  float64(operationCount) * 1e9 / float64(wallNS),
		AllocationsPerSecond: float64(timedAllocations) * 1e9 / float64(wallNS),
		CollectorAllocations: after.Mallocs - before.Mallocs,
		Collections:          after.NumGC - before.NumGC,
		PauseNS:              after.PauseTotalNs - before.PauseTotalNs,
		HeapAllocBytes:       after.HeapAlloc,
		HeapObjects:          after.HeapObjects,
		MemoryLimitBytes:     memoryLimit,
	}
	if err := json.NewEncoder(os.Stdout).Encode(output); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
