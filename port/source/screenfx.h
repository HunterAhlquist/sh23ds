#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>

// The PC's 2D filters over the finished scene (0x479840, run by 0x476ef0) and the stages' PostDraw
// functions that choose them (Stage_Data +0x34, the struct's third entry): the motion blur of the
// nightmare scenes and the bosses' deaths, the glow of the tunnel's end and room 312's window, the
// closet's soft slats and the opening's change of focus. screenfx.c keeps the state and draws what
// the filters read from the scene's alpha; picture.c draws the filters themselves, in place of its
// soft pass. The PC's option for them (0xa36004 and 0xa36008) counts as on.

typedef enum {
	SFX_NONE = 0,
	SFX_MOTION = 2,     // 0x478740 (and mode 3, 0x478790): the picture mixed with the ones before
	SFX_SLATS = 5,      // 0x4787e0: blurred where the scene's alpha is not 0
	SFX_GLOW = 6,       // the blurred picture times its alpha added on top
	SFX_FOCUS = 8,      // one blur over everything, another by the alpha
} ScreenFxMode;

// Outside the frame, every tick of play or of a scene: the stage's PostDraw.
void screenfx_tick(int stage, int room, float dt);
void screenfx_reset(void);             // a save loaded: nothing on, the memory back
// 0x4a7d80 enSetBlur (0x478740 with 0x60) and 0x4a7db0 (0x478710), for the enemies' death functions
void screenfx_death_blur(bool on);

// Inside the frame, at the end of the scene drawn into a texture (PictureTarget.tex): the alpha the
// glow, the slats and the focus read, and the closet's slats. near and far: the PC's clip planes.
// Changes the program and the draw state.
void screenfx_scene(const C3D_Mtx* proj, const C3D_Mtx* view, float near, float far);

// ---- for picture.c
bool screenfx_on(void);                // a filter runs: the scene has to go into a texture
ScreenFxMode screenfx_mode(void);      // what this eye's pass draws; the masked ones only after screenfx_scene
void screenfx_radii(float* near, float* far);   // SFX_FOCUS: 0x477a60's radii, in pixels of 480 rows
// SFX_MOTION: the eye's accumulated picture (256 x 512, the scene from its origin) and the share of
// the new one, 0..1; NULL: no memory for it, and the picture is drawn as it is
C3D_RenderTarget* screenfx_accum(int eye, C3D_Tex** tex, float* share);
