#pragma once
#include <3ds.h>
#include "envlight.h"

// The fog and clip parts of the stages' PreDraw functions (PC Stage_Data gfw_func, PS2 _anon0
// { SpecDraw, PreDraw, PostDraw, CharaDraw_Hook }, at +0x34 of each Stage_Data). The PC runs PreDraw
// every frame before the draw; several stages use it to set the fog distances (0x47cc10 end, 0x47cc20
// start, 0x47cc30 / 0x47cc40 the factors at end and start) and the clip planes (far 0x945558, near
// 0x94554c) by the cutscene that is running, which is how a scene sees further than the room's record
// allows (the hotel from the lake, demo 0x4d). The light overrides those functions also make
// (0x47b6c0) are not ported; see port/STATUS.md.

// After the room record is loaded: the values a stage falls back to when a scene ends.
void stagefog_record(const RoomEnv* rec);

// EvProgAngelaInGrave (0x5a0740) calls the forest's fog function 0x5a0480(dist, add) every frame its
// scene plays (dist 0: the far view of the graves); the next stagefog_frame applies it, ahead of the
// stage's PreDraw as the event runs ahead of the draw on the PC. The only event program that sets
// the fog (a scan of every call to 0x47cc10..0x47cc40 and 0x5a0480).
void stagefog_event_forest(float dist, float add);

typedef struct {
	int stage;              // the PC stage number
	int demo;               // the running scene's number (demo_number(), -1 when none)
	float timer;            // the scene frame (gCutsceneTimer)
	const float* cam;       // the camera position (0x51f950)
	const float* james;     // James' position (DAT_01fba880 +0x1c)
	float james_depth;      // James' depth in front of the camera (his position through the view matrix)
	bool dark;              // a dark room (0x47b1f0: gFlashlightAvailable != 1)
	int glb;                // Stage_Data.glb_crd
} StageFogIn;

// Once per frame before the projection is built. Writes the PC globals' counterparts in e and
// returns true when a fog or clip value changed.
bool stagefog_frame(RoomEnv* e, const StageFogIn* in);
