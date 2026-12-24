#pragma once
#include <3ds.h>
#include <citro3d.h>

// Frames that let the GPU start before the CPU has finished them. 3DS-only: how citro3d hands over its
// work, nothing of the PC's.
//
// C3D_FrameBegin waits until the GPU has done the last frame, the frame is built, and only
// C3D_FrameEnd starts the GPU on it, so each of the two waits for the other: in the town 6 to 10 ms of
// building (fog, shadows, the lake) and 10 to 20 of drawing came one after the other. frame_kick()
// closes the command list so far and starts the GPU on it, and the rest of the frame is built while it
// draws. It costs a flush of the data cache and a framebuffer flush, so it belongs after a part that
// gives the GPU a few milliseconds of work.
//
// What a kicked part reads (vertices, textures, uniforms' sources in linear memory) must not change
// until the next frame_begin, as with C3D_FrameEnd.

void frame_begin(void);              // C3D_FrameBegin(C3D_FRAME_SYNCDRAW)
void frame_kick(void);               // inside a frame
// Ends the list drawn so far, flushed, so that a transfer can go between two draws: before every
// C3D_SyncTextureCopy inside a frame. False: the GPU's queue has no room for one in this frame.
bool frame_split(void);
void frame_end(void);                // C3D_FrameEnd
bool frame_gpu_reads(void);          // the GPU may still read what was drawn (gpufree.c)
void frame_wait_gpu(void);           // until it has done all of it, inside a frame too
void frame_stall_text(const char* pack, char* out, size_t size);   // the GPU's queue, for stall.txt; stalllist.bin
void frame_kick_enable(bool on);     // debug.txt "framekick 0": one list a frame, as before
// debug.txt "gputime 1": the frame stops at each of these, runs what was drawn since the last one and
// waits for it, so perf.txt's parts get the GPU's own time for it under this name. The frame as a whole
// is slower for it. Nothing without the switch.
void frame_gpu_part(const char* name);
void frame_gpu_parts_enable(bool on);
// Of the last frame the GPU has finished, in ms: how long it was busy (without its gaps), and how long
// the whole frame took from the end of frame_begin's wait to the GPU's last command, which is what has
// to fit between two refreshes.
float frame_gpu_ms(void);
float frame_span_ms(void);
// perf.txt's "fit" lines: "  15.5:40/2" is 40 frames that took 15.5 to 16 ms, 2 of which missed the refresh
void frame_fit_text(char* out, size_t size);

// Texture units 1 and 2 off again after a pass that bound a texture to them, t0 and t1 being what
// units 0 and 1 hold. citro3d 1.7.1 cannot: C3D_TexBind(1, NULL) reads the texture's type, and a unit
// left on is sampled by every draw after it.
void tex_units_off(C3D_Tex* t0, C3D_Tex* t1);

// What the draws from here on do with the buffers of the target. citro3d has the GPU read and write
// both the colour and the depth for every draw; a solid wall needs no colour read, a fog sprite writes no
// depth, and each costs memory traffic. A pass that needs less says so and sets FA_ALL after it (another
// target sets it too). The colour is always written.
enum { FA_COLOR_READ = 1, FA_DEPTH_READ = 2, FA_DEPTH_WRITE = 4, FA_ALL = 7 };
void frame_access(int what);

// debug.txt "gputest <bits>", to see what a pass costs without its pixels: 1 the map, 2 the characters,
// 4 the fog drawn into one corner of 8 x 8 only. Call with the pass's bit before it and with 0 after.
void frame_test_corner(int bit);
void frame_test_set(int bits);

// debug.txt "gpuopt <bits>": the shortcuts that save the GPU work, each to be left out for a comparison.
enum {
	GPUOPT_MAP = 1,                  // no fragment light unit on the map while no flashlight shines
	GPUOPT_SOFT = 2,                 // the Picture's soft pass in one draw, not five
	GPUOPT_FADE = 4,                 // the fog sprites' fade from a small texture, not the procedural one
	GPUOPT_RIM = 8,                  // the fog sprites without the rim whose alpha comes to nothing
	GPUOPT_ACCESS = 16,              // frame_access below
	GPUOPT_ORDER = 64,               // the map's triangles ordered by place as a room loads (room.c)
	GPUOPT_WALLS = 128,              // the shadow volumes without the walls that cancel in pairs (shadow.c)
};
bool frame_opt(int bit);
void frame_opt_set(int bits);
int frame_opt_get(void);
