#include <string.h>
#include "framegpu.h"
#include "gpufree.h"
#include "gpusync.h"
#include "perf.h"
#include <stdio.h>

// citro3d keeps its queue to itself; the linker sends its call to gxCmdQueueRun here (Makefile,
// --wrap), which is where the pointer comes from.
void __real_gxCmdQueueRun(gxCmdQueue_s* queue);
static gxCmdQueue_s* s_queue;
static void (*s_c3d_done)(gxCmdQueue_s*);

static bool s_enabled = true, s_kicked, s_parts, s_in_frame;
static volatile bool s_busy;
static volatile u64 s_busy_from, s_busy_sum, s_done_at;
static volatile u32 s_done_in;       // the refresh s_done_at fell into
static u64 s_begin, s_first;
static float s_gpu_ms, s_span_ms;

// On the GSP event thread, when the queue has run empty: at the end of a frame, or in the middle of
// one when the GPU was quicker than the CPU
static void queue_done(gxCmdQueue_s* queue)
{
	u64 now = svcGetSystemTick();
	if (s_busy) {
		s_busy_sum += now - s_busy_from;
		s_busy = false;
	}
	s_done_at = now;
	s_done_in = C3D_FrameCounter(0);
	if (s_c3d_done)
		s_c3d_done(queue);
}

void __wrap_gxCmdQueueRun(gxCmdQueue_s* queue)
{
	if (queue != s_queue || queue->callback != queue_done) {
		s_queue = queue;
		s_c3d_done = queue->callback;
		queue->callback = queue_done;
	}
	__real_gxCmdQueueRun(queue);
}

static void gpu_starts(void)
{
	if (!s_busy) {
		s_busy_from = svcGetSystemTick();
		s_busy = true;
		if (!s_first)
			s_first = s_busy_from;
	}
}

static void flush_linear(void)
{
	extern u32 __ctru_linear_heap, __ctru_linear_heap_size;
	GSPGPU_FlushDataCache((void*)__ctru_linear_heap, __ctru_linear_heap_size);
}

// citro3d's own splits leave the list in the CPU's cache until the frame's end: C3D_FrameSplit(0) in
// C3D_SyncTextureCopy, in a clear of a render target. Once the queue runs, the GPU starts on such a list as
// soon as it is free and reads what the memory held before: a New 3DS hung on vtxmem.c's copies
// (2026-12-24), and the touch screen's clear splits the same way. Azahar has no cache to show it. So every list
// after a kick goes out flushed.
Result __real_GX_ProcessCommandList(u32* list, u32 size, u8 flags);
Result __wrap_GX_ProcessCommandList(u32* list, u32 size, u8 flags)
{
	if (s_kicked && !(flags & GX_CMDLIST_FLUSH)) {
		flush_linear();
		gpu_starts();
		flags |= GX_CMDLIST_FLUSH;
	}
	return __real_GX_ProcessCommandList(list, size, flags);
}

// How long a frame may take: of those at 60 fps, by its span in half milliseconds from FIT_FROM on, how many
// there were and how many missed the refresh, the CPU having come in time. Missed: done two refreshes after the
// frame before. The next frame starts at once then and may catch up, so its start says nothing.
#define FIT_FROM 13.0f
static u16 s_fit[12][2];

static void fit_count(float cpu)
{
	static u32 last;
	const u32 since = s_done_in - last;
	last = s_done_in;
	int i = (int)floorf((s_span_ms - FIT_FROM) * 2.0f);
	if (i < 0 || i >= 12 || cpu > 15.5f || C3D_FrameRate(0.0f) < 59.0f)
		return;
	s_fit[i][0]++;
	s_fit[i][1] += since > 1;
}

void frame_fit_text(char* out, size_t size)
{
	size_t n = 0;
	*out = 0;
	for (int i = 0; i < 12 && n < size; i++)
		if (s_fit[i][0])
			n += snprintf(out + n, size - n, "  %.1f:%u/%u", FIT_FROM + i * 0.5f, s_fit[i][0], s_fit[i][1]);
	memset(s_fit, 0, sizeof s_fit);
}

void frame_begin(void)
{
	const u64 came = svcGetSystemTick();
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	gpufree_reap();                  // the GPU has done the last frame
	s_in_frame = true;
	const float k = 1000.0f / (float)SYSCLOCK_ARM11;
	s_gpu_ms = (float)s_busy_sum * k;
	s_span_ms = s_begin && s_done_at > s_begin ? (float)(s_done_at - s_begin) * k : 0.0f;
	s_busy_sum = 0;
	s_busy = false;
	s_kicked = false;
	s_first = 0;
	const u64 now = svcGetSystemTick();
	if (s_begin)
		fit_count((float)(came - s_begin) * k);
	s_begin = now;
}

// False: nothing had been drawn since the last one
static bool kick(void)
{
	// the flush first: once the queue is running, a list starts the moment it is added
	flush_linear();
	bool was = s_busy;
	u16 n = s_queue->numEntries;
	gpu_starts();
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	const bool list = s_queue->numEntries != n;
	if (!was && !list)
		s_busy = false;              // no list, and no end to wait for
	__real_gxCmdQueueRun(s_queue);
	s_kicked = true;
	return list;
}

void frame_kick(void)
{
	// A kick costs the CPU a flush of the caches (0.35 ms): while the GPU still has work from the last
	// one it gains nothing by more, so the list just goes on.
	if (s_enabled && s_queue && !s_parts && !(s_kicked && s_busy))
		kick();
}

bool frame_split(void)
{
	if (s_queue && s_queue->numEntries > s_queue->maxEntries / 2)
		return false;                // the rest is for the frame's own lists and transfers: a full queue panics
	if (s_kicked) {
		flush_linear();
		gpu_starts();
	}
	C3D_FrameSplit(GX_CMDLIST_FLUSH);
	return true;
}

void frame_gpu_part(const char* name)
{
	if (!s_parts || !s_queue)
		return;
	if (!kick()) {
		perf_part(name, svcGetSystemTick());
		return;
	}
	u64 t = s_busy_from;
	gxCmdQueueWait(s_queue, -1);
	perf_part(name, svcGetSystemTick() - (s_done_at > t ? s_done_at - t : 0));
}

void frame_end(void)
{
	if (s_kicked)
		flush_linear();              // citro3d flushes after it has added the last list
	gpu_starts();
	perf_part("r_first", svcGetSystemTick() - (s_first - s_begin));   // how long the GPU stood still for the frame's first list
	C3D_FrameEnd(s_kicked ? GX_CMDLIST_FLUSH : 0);
	s_in_frame = false;
}

// Whether the GPU may still read what has been drawn: always inside a frame, and after it until the queue
// has run empty.
bool frame_gpu_reads(void)
{
	return s_in_frame || (s_queue && s_queue->lastEntry < s_queue->numEntries);
}

void frame_wait_gpu(void)
{
	if (!s_in_frame) {
		gpu_sync();
	} else if (s_queue) {
		kick();
		gxCmdQueueWait(s_queue, -1);
	}
}

// For a console freeze (perf.c's watchdog): what the GPU's queue was at, and where in the list
void frame_stall_text(const char* pack, char* out, size_t size)
{
	size_t n = 0;
	*out = 0;
	if (!s_queue)
		return;
	n += snprintf(out + n, size - n, "gpu queue: %u entries, %u submitted, %u done, kicked %d\n", s_queue->numEntries,
	              s_queue->curEntry, s_queue->lastEntry, s_kicked);
	for (int i = 0; i < s_queue->numEntries && n < size; i++) {
		const gxCmdEntry_s* e = &s_queue->entries[i];
		n += snprintf(out + n, size - n, " %c%2d type %u: %08lx %08lx %08lx %08lx %08lx %08lx\n",
		              i == s_queue->lastEntry ? '>' : ' ', i, e->type, (unsigned long)e->args[0], (unsigned long)e->args[1],
		              (unsigned long)e->args[2], (unsigned long)e->args[3], (unsigned long)e->args[4], (unsigned long)e->args[5]);
	}
	// the list it stands at, whole, to be read on a computer
	const gxCmdEntry_s* at = &s_queue->entries[s_queue->lastEntry];
	if (s_queue->lastEntry < s_queue->numEntries && at->type == 1) {
		char path[128];
		snprintf(path, sizeof path, "%s/stalllist.bin", pack);
		FILE* f = fopen(path, "wb");
		if (f) {
			fwrite(at->args, 4, 2, f);
			fwrite((void*)at->args[0], 1, at->args[1], f);
			fclose(f);
		}
	}
	// not the GPU's own registers: reading them while it hung stopped the whole console, Wi-Fi and all
}

void frame_kick_enable(bool on) { s_enabled = on; }
void frame_gpu_parts_enable(bool on) { s_parts = on; }
float frame_gpu_ms(void) { return s_gpu_ms; }
float frame_span_ms(void) { return s_span_ms; }

static int s_opt = GPUOPT_MAP | GPUOPT_SOFT | GPUOPT_FADE | GPUOPT_RIM | GPUOPT_ACCESS | GPUOPT_ORDER | GPUOPT_WALLS;
bool frame_opt(int bit) { return (s_opt & bit) != 0; }
void frame_opt_set(int bits) { s_opt = bits; }
int frame_opt_get(void) { return s_opt; }

void tex_units_off(C3D_Tex* t0, C3D_Tex* t1)
{
	extern u32 __C3D_Context[];      // citro3d's state; tex[3] is somewhere in its 0x2d0 bytes
	static int at = -1;
	for (int i = 0; at < 0 && i + 2 < 0x2d0 / 4; i++)
		if (__C3D_Context[i] == (u32)t0 && __C3D_Context[i + 1] == (u32)t1)
			at = i;
	if (at < 0)
		return;
	__C3D_Context[at + 1] = __C3D_Context[at + 2] = 0;
	C3D_TexBind(0, t0);              // has citro3d set the units again before the next draw
}

// ---------------------------------------------------------------- the fragment settings, sent twice
//
// A New 3DS' GPU sometimes draws with the blending of the draw before, although the new one's settings
// were in the list: the smoke at the gun with the blood's subtraction, so black for one frame
// (2026-12-24: the lists and vertices of right and wrong frames were the same bit for bit, and with the
// blood set to add the wrong puff was bright). Sent a second time they arrive: port/PERFORMANCE.md,
// "Settings the GPU misses". Azahar never misses one. So a draw whose blending, depth, stencil or culling
// changed (citro3d sends them together, C3Di_EffectBind) has them sent twice, for every draw of the port
// (the Makefile's --wrap).

extern u32 __C3D_Context[];              // citro3d's state, 0x2d0 bytes
extern void C3Di_UpdateContext(void);
static int s_fx_at = -1;                 // the word and the bit in it that mark these settings as changed
static u32 s_fx_bit;

static void find_fx_flag(void)
{
	enum { WORDS = 0x2d0 / 4 };
	u32 was[WORDS];
	C3D_BlendingColor(0);                // nothing in the port blends with the constant colour
	C3Di_UpdateContext();
	memcpy(was, __C3D_Context, sizeof was);
	C3D_BlendingColor(0);
	for (int i = 0; i < WORDS; i++)
		if (__C3D_Context[i] != was[i]) {
			s_fx_at = i;
			s_fx_bit = __C3D_Context[i] ^ was[i];
			return;
		}
	s_fx_at = 0;                         // not found: s_fx_bit stays 0 and everything goes out once
}

static bool fx_changed(void)
{
	if (s_fx_at < 0)
		find_fx_flag();
	return __C3D_Context[s_fx_at] & s_fx_bit;
}

// What is set so far goes out, the fragment settings again with the next draw
static void send_state(void)
{
	u32 fx = fx_changed() ? s_fx_bit : 0;
	C3Di_UpdateContext();
	__C3D_Context[s_fx_at] |= fx;
}

void __real_C3D_DrawArrays(GPU_Primitive_t primitive, int first, int size);
void __wrap_C3D_DrawArrays(GPU_Primitive_t primitive, int first, int size)
{
	if (fx_changed())
		send_state();
	__real_C3D_DrawArrays(primitive, first, size);
}

void __real_C3D_DrawElements(GPU_Primitive_t primitive, int count, int type, const void* indices);
void __wrap_C3D_DrawElements(GPU_Primitive_t primitive, int count, int type, const void* indices)
{
	if (fx_changed())
		send_state();
	__real_C3D_DrawElements(primitive, count, type, indices);
}

void frame_access(int what)
{
	static int now = FA_ALL;
	C3D_FrameBuf* fb = C3D_GetFrameBuf();
	if (!frame_opt(GPUOPT_ACCESS) || !fb || (what == FA_ALL && now == FA_ALL))
		return;
	now = what;
	// what is set so far goes out first, a new target's own access bits among it (citro3d's
	// C3Di_FrameBufBind, before the first draw on it), then the caches are written back and emptied
	send_state();
	u32 depth = fb->depthBuf ? fb->depthMask : 0;
	u32 p[4] = { what & FA_COLOR_READ ? fb->colorMask : 0, fb->colorMask, what & FA_DEPTH_READ ? depth : 0,
	             what & FA_DEPTH_WRITE ? depth : 0 };
	GPUCMD_AddWrite(GPUREG_FRAMEBUFFER_FLUSH, 1);
	GPUCMD_AddWrite(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	GPUCMD_AddIncrementalWrites(GPUREG_COLORBUFFER_READ, p, 4);
}

static int s_test;
void frame_test_set(int bits) { s_test = bits; }

void frame_test_corner(int bit)
{
	if (!s_test)
		return;
	if (bit & s_test)
		C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, 0, 8, 8);
	else
		C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}
