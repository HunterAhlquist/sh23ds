#include "gpufree.h"
#include "framegpu.h"
#include "gpusync.h"

void __real_linearFree(void* p);
void* __real_linearAlloc(size_t size);
void* __real_linearMemAlign(size_t size, size_t align);
void __real_vramFree(void* p);
void* __real_vramAlloc(size_t size);
void* __real_vramAllocAt(size_t size, vramAllocPos pos);

#define HELD 1024                    // a room has up to 300 blocks, a model 40
static void* s_held[HELD];
static int s_n;
static u32 s_vram;

static bool is_vram(const void* p) { return (u32)p >= OS_VRAM_VADDR && (u32)p < OS_VRAM_VADDR + OS_VRAM_SIZE; }

void gpufree_reap(void)
{
	for (int i = 0; i < s_n; i++)
		if (is_vram(s_held[i]))
			__real_vramFree(s_held[i]);
		else
			__real_linearFree(s_held[i]);
	s_n = 0;
	s_vram = 0;
}

// Waits for the GPU and frees what is held; false when there was nothing, or no waiting any more
static bool wait_and_reap(void)
{
	if (!s_n || threadGetCurrent() || app_closing || aptShouldClose())
		return false;
	perf_crumb("gpufree: waits for the GPU");
	frame_wait_gpu();
	gpufree_reap();
	return true;
}

// The allocator has no lock, so all of this is the main thread's (threadGetCurrent is NULL there)
static bool hold(void* p)
{
	if (!p || threadGetCurrent())
		return false;
	if (!frame_gpu_reads()) {
		gpufree_reap();              // a door: the old room's memory is all there for the new one
		return false;
	}
	if (s_n == HELD)
		return !wait_and_reap();     // closing: lost, the process ends
	s_held[s_n++] = p;
	if (is_vram(p))
		s_vram += vramGetSize(p);
	return true;
}

void __wrap_linearFree(void* p)
{
	if (!hold(p))
		__real_linearFree(p);
}

void __wrap_vramFree(void* p)
{
	if (!hold(p))
		__real_vramFree(p);
}

void* __wrap_linearAlloc(size_t size)
{
	void* p = __real_linearAlloc(size);
	return p || !wait_and_reap() ? p : __real_linearAlloc(size);
}

void* __wrap_linearMemAlign(size_t size, size_t align)
{
	void* p = __real_linearMemAlign(size, align);
	return p || !wait_and_reap() ? p : __real_linearMemAlign(size, align);
}

void* __wrap_vramAlloc(size_t size)
{
	void* p = __real_vramAlloc(size);
	return p || !s_vram || !wait_and_reap() ? p : __real_vramAlloc(size);
}

void* __wrap_vramAllocAt(size_t size, vramAllocPos pos)
{
	void* p = __real_vramAllocAt(size, pos);
	return p || !s_vram || !wait_and_reap() ? p : __real_vramAllocAt(size, pos);
}

u32 gpufree_vram_held(void) { return s_vram; }
void* gpufree_vram_try(size_t size) { return __real_vramAlloc(size); }
