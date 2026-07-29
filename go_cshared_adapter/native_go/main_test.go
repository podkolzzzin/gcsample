package main

import "testing"

func resetRootsForTest() {
	roots = []rootSlot{{}}
	freeRoots = nil
}

func TestReleasedHandleStaysStaleAfterSlotReuse(t *testing.T) {
	resetRootsForTest()
	first := makeHandle(new(node))
	releaseHandle(first)
	second := makeHandle(new(node))
	if first == second {
		t.Fatal("slot reuse did not advance the handle generation")
	}
	if nodeFromHandle(first) != nil {
		t.Fatal("released handle resolved after slot reuse")
	}
	if nodeFromHandle(second) == nil {
		t.Fatal("new handle did not resolve")
	}
}

func TestTransientHandleSlotIsReused(t *testing.T) {
	resetRootsForTest()
	for i := 0; i < 10000; i++ {
		handle := makeHandle(new(node))
		releaseHandle(handle)
	}
	if len(roots) != 2 {
		t.Fatalf("root table grew to %d slots", len(roots))
	}
}

func TestPointerFreeHandleReleasesAndReusesSlot(t *testing.T) {
	resetRootsForTest()
	first := makePointerFreeHandle(new(pointerFree))
	index := uint32(first)
	if roots[index].pointerFree == nil {
		t.Fatal("pointer-free value was not retained")
	}
	releaseHandle(first)
	if roots[index].pointerFree != nil {
		t.Fatal("released pointer-free value remains rooted")
	}

	second := makeHandle(new(node))
	if uint32(second) != index {
		t.Fatal("released pointer-free root slot was not reused")
	}
	if second == first {
		t.Fatal("slot reuse did not advance the handle generation")
	}
}
