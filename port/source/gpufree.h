#pragma once
#include <3ds.h>
#include <stdbool.h>

// Memory the GPU may still be reading is not given back at once. 3DS-only: nothing of the PC's.
//
// The GPU draws a frame while the CPU is already in the next one's update, and since frame_kick
// (framegpu.h) also while the frame is still being built. A model freed in an update was read by the
// GPU after its memory had gone to something else: most likely how a New 3DS froze at the end of the
// hospital's lift scene (hp_ele), whose models' triangle indices could become a texture of the room's
// (demo.c scene_end, 2026-12-24). So linearFree and vramFree (the linker's --wrap, citro3d's
// C3D_TexDelete too) hold what is freed in a frame, or before the GPU has done the last one, until
// frame_begin has waited for it. With the GPU idle, as after gpu_sync(), they free at once. An
// allocation that finds no room waits for the GPU, frees what is held and tries again.

void gpufree_reap(void);             // frame_begin, once the GPU has done the last frame
u32 gpufree_vram_held(void);         // bytes of video memory that the next frame_begin gives back
void* gpufree_vram_try(size_t size); // vramAlloc without that wait
