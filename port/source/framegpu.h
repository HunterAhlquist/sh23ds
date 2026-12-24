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
void frame_end(void);                // C3D_FrameEnd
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

// Texture units 1 and 2 off again after a pass that bound a texture to them, t0 and t1 being what
// units 0 and 1 hold. citro3d 1.7.1 cannot: C3D_TexBind(1, NULL) reads the texture's type, and a unit
// left on is sampled by every draw after it.
void tex_units_off(C3D_Tex* t0, C3D_Tex* t1);

// debug.txt "gpuopt <bits>": the shortcuts that save the GPU work, each to be left out for a comparison.
enum {
	GPUOPT_MAP = 1,                  // no fragment light unit on the map while no flashlight shines
	GPUOPT_SOFT = 2,                 // the Picture's soft pass in one draw, not five
	GPUOPT_FADE = 4,                 // the fog sprites' fade from a small texture, not the procedural one
	GPUOPT_RIM = 8,                  // the fog sprites without the rim whose alpha comes to nothing
};
bool frame_opt(int bit);
void frame_opt_set(int bits);
