package main

/*
#include <stdint.h>

typedef struct {
	uint64_t mallocs;
	uint64_t total_alloc;
	uint64_t num_gc;
	uint64_t pause_total_ns;
	uint64_t heap_alloc;
	uint64_t heap_objects;
	uint64_t next_gc;
	uint64_t memory_limit;
} GoGCMetrics;
*/
import "C"

import (
	"runtime"
	"runtime/debug"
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

var configuredMemoryLimit uint64

type rootSlot struct {
	node        *node
	pointerFree *pointerFree
	generation  uint32
}

var roots = []rootSlot{{}}
var freeRoots []uint32

func makeHandle(value *node) uint64 {
	var index uint32
	if len(freeRoots) != 0 {
		index = freeRoots[len(freeRoots)-1]
		freeRoots = freeRoots[:len(freeRoots)-1]
		slot := &roots[index]
		slot.generation++
		slot.node = value
		slot.pointerFree = nil
	} else {
		if uint64(len(roots)) > uint64(^uint32(0)) {
			return 0
		}
		index = uint32(len(roots))
		roots = append(roots, rootSlot{node: value, generation: 1})
	}
	return uint64(roots[index].generation)<<32 | uint64(index)
}

func makePointerFreeHandle(value *pointerFree) uint64 {
	var index uint32
	if len(freeRoots) != 0 {
		index = freeRoots[len(freeRoots)-1]
		freeRoots = freeRoots[:len(freeRoots)-1]
		slot := &roots[index]
		slot.generation++
		slot.node = nil
		slot.pointerFree = value
	} else {
		if uint64(len(roots)) > uint64(^uint32(0)) {
			return 0
		}
		index = uint32(len(roots))
		roots = append(
			roots,
			rootSlot{pointerFree: value, generation: 1})
	}
	return uint64(roots[index].generation)<<32 | uint64(index)
}

func nodeFromHandle(raw uint64) *node {
	if raw == 0 {
		return nil
	}
	index := uint32(raw)
	generation := uint32(raw >> 32)
	if index == 0 || int(index) >= len(roots) {
		return nil
	}
	slot := &roots[index]
	if slot.generation != generation {
		return nil
	}
	return slot.node
}

//export GoGCConfigure
func GoGCConfigure(memoryLimit C.uint64_t) {
	configuredMemoryLimit = uint64(memoryLimit)
	if memoryLimit != 0 {
		debug.SetMemoryLimit(int64(memoryLimit))
	}
}

//export GoGCNodeNew
func GoGCNodeNew() C.uintptr_t {
	return C.uintptr_t(makeHandle(new(node)))
}

//export GoGCPointerFreeNew
func GoGCPointerFreeNew() C.uintptr_t {
	return C.uintptr_t(makePointerFreeHandle(new(pointerFree)))
}

//export GoGCNodeLoad
func GoGCNodeLoad(owner C.uintptr_t, field C.uint32_t) C.uintptr_t {
	object := nodeFromHandle(uint64(owner))
	if object == nil {
		return 0
	}
	var value *node
	switch field {
	case 0:
		value = object.left
	case 1:
		value = object.right
	default:
		return 0
	}
	if value == nil {
		return 0
	}
	return C.uintptr_t(makeHandle(value))
}

//export GoGCNodeStore
func GoGCNodeStore(owner C.uintptr_t, field C.uint32_t, value C.uintptr_t) C.int {
	object := nodeFromHandle(uint64(owner))
	if object == nil {
		return 0
	}
	reference := nodeFromHandle(uint64(value))
	switch field {
	case 0:
		object.left = reference
	case 1:
		object.right = reference
	default:
		return 0
	}
	return 1
}

//export GoGCHandleRelease
func GoGCHandleRelease(raw C.uintptr_t) {
	releaseHandle(uint64(raw))
}

func releaseHandle(raw uint64) {
	index := uint32(raw)
	generation := uint32(raw >> 32)
	if index == 0 || int(index) >= len(roots) {
		return
	}
	slot := &roots[index]
	if (slot.node == nil && slot.pointerFree == nil) ||
		slot.generation != generation {
		return
	}
	slot.node = nil
	slot.pointerFree = nil
	if slot.generation != ^uint32(0) {
		freeRoots = append(freeRoots, index)
	}
}

//export GoGCCollect
func GoGCCollect() {
	runtime.GC()
}

//export GoGCPoll
func GoGCPoll() {
	runtime.Gosched()
}

//export GoGCReadMetrics
func GoGCReadMetrics(output *C.GoGCMetrics) {
	if output == nil {
		return
	}
	var stats runtime.MemStats
	runtime.ReadMemStats(&stats)
	output.mallocs = C.uint64_t(stats.Mallocs)
	output.total_alloc = C.uint64_t(stats.TotalAlloc)
	output.num_gc = C.uint64_t(stats.NumGC)
	output.pause_total_ns = C.uint64_t(stats.PauseTotalNs)
	output.heap_alloc = C.uint64_t(stats.HeapAlloc)
	output.heap_objects = C.uint64_t(stats.HeapObjects)
	output.next_gc = C.uint64_t(stats.NextGC)
	output.memory_limit = C.uint64_t(configuredMemoryLimit)
}

func main() {}
