#include "vtxmem.h"
#include <citro3d.h>
#include "framegpu.h"
#include "gpufree.h"
#include "perf.h"
#include <stdio.h>

#define COPIES 64
#define SMALLEST 2048                // below it the command list's split costs more than it saves
#define MAP_LEAVES (512 * 1024)      // what the map leaves free, for the models that come later
#define RETRY 60                     // frames until a full VRAM is tried again
#define A_FRAME 4                    // copies made in one frame: each is a list, a transfer and a flush

typedef struct {
	const void* src;
	void* copy;
	u32 size, used;                  // the frame it was last drawn in
	VtxKind kind;
} Copy;

static Copy s_copy[COPIES];
static bool s_off;
static u32 s_made, s_made_in;        // copies made in frame s_made_in
static u32 s_full[2];                // per kind: the frame VRAM had no room, + 1
static u32 s_full_for[2];            // and the smallest size it had none for

static u32 now(void) { return C3D_FrameCounter(0); }

// A copy that found no room is not tried again for a second, nor is a larger one. A smaller one is: in cc53 a
// tile of 1,216 KB that shows a few triangles used to keep out one of 847 that sends four in ten of the map's.
static bool full(VtxKind kind, u32 bytes)
{
	return s_full[kind] && now() + 1 - s_full[kind] < RETRY && bytes >= s_full_for[kind];
}

static void set_full(VtxKind kind, u32 bytes)
{
	const bool still = s_full[kind] && now() + 1 - s_full[kind] < RETRY;
	if (!still || bytes < s_full_for[kind])
		s_full_for[kind] = bytes;
	s_full[kind] = now() + 1;
}

static void drop(Copy* c)
{
	vramFree(c->copy);
	c->src = NULL;
	c->copy = NULL;
	s_full[VTX_MAP] = s_full[VTX_MODEL] = 0;
}

void vtxmem_drop(const void* src)
{
	for (int i = 0; i < COPIES && src; i++)
		if (s_copy[i].src == src)
			drop(&s_copy[i]);
}

void vtxmem_clear(void)
{
	for (int i = 0; i < COPIES; i++)
		if (s_copy[i].src)
			drop(&s_copy[i]);
}

bool vtxmem_has(const void* src)
{
	for (int i = 0; i < COPIES; i++)
		if (src && s_copy[i].src == src)
			return true;
	return false;
}

const char* vtxmem_status(void)
{
	static char text[96];
	int n[2] = { 0 };
	u32 kb[2] = { 0 };
	for (int i = 0; i < COPIES; i++)
		if (s_copy[i].src)
			n[s_copy[i].kind]++, kb[s_copy[i].kind] += s_copy[i].size >> 10;
	snprintf(text, sizeof text, "vram free %lu KB, vertex copies: map %d (%lu KB), models %d (%lu KB)",
	         (unsigned long)(vramSpaceFree() >> 10), n[VTX_MAP], (unsigned long)kb[VTX_MAP], n[VTX_MODEL],
	         (unsigned long)kb[VTX_MODEL]);
	return text;
}

void vtxmem_enable(bool on)
{
	s_off = !on;
	if (s_off)
		vtxmem_clear();
}

// The map's copy drawn longest ago, for a model; for the map one that has not been drawn for a second.
static bool make_room(VtxKind kind)
{
	Copy* old = NULL;
	for (int i = 0; i < COPIES; i++) {
		Copy* c = &s_copy[i];
		if (!c->src || (kind == VTX_MAP ? now() - c->used < RETRY : c->kind == VTX_MODEL && now() - c->used < RETRY))
			continue;
		if (!old || now() - c->used > now() - old->used)
			old = c;
	}
	if (old)
		drop(old);
	return old != NULL;
}

const void* vtxmem(const void* src, u32 size, VtxKind kind)
{
	Copy* place = NULL;
	if (s_off || !src || size < SMALLEST)
		return src;
	for (int i = 0; i < COPIES; i++) {
		Copy* c = &s_copy[i];
		if (c->src == src) {
			c->used = now();
			return c->copy;
		}
		if (!c->src && !place)
			place = c;
	}
	if (s_made_in != now())
		s_made_in = now(), s_made = 0;
	const u32 bytes = (size + 127) & ~127u, leave = kind == VTX_MAP ? MAP_LEAVES : 0;
	if (!place || s_made >= A_FRAME || full(kind, bytes))
		return src;
	while (vramSpaceFree() + gpufree_vram_held() < bytes + leave)
		if (!make_room(kind)) {
			set_full(kind, bytes);
			return src;
		}
	// what make_room dropped is free from the next frame on (gpufree.h), and so is the copy's place
	void* copy = vramSpaceFree() < bytes ? NULL : gpufree_vram_try(bytes);
	if (!copy) {
		if (!gpufree_vram_held() && !make_room(kind))   // enough in all, but in pieces
			set_full(kind, bytes);
		return src;
	}
	if (!frame_split()) {
		vramFree(copy);
		return src;
	}
	s_made++;
	GSPGPU_FlushDataCache(src, size);
	C3D_SyncTextureCopy((u32*)src, 0, (u32*)copy, 0, bytes, 8);   // 8: bytes as they are
	*place = (Copy){ src, copy, size, now(), kind };
	return copy;
}
