#pragma once
#include <3ds.h>
#include "envlight.h"
#include "chrlight.h"

// The fog, clip and map light parts of the stages' PreDraw functions (PC Stage_Data gfw_func, PS2 _anon0
// { SpecDraw, PreDraw, PostDraw, CharaDraw_Hook }, at +0x34 of each Stage_Data). The PC runs PreDraw
// every frame before the draw; several stages use it to set the fog distances (0x47cc10 end, 0x47cc20
// start, 0x47cc30 / 0x47cc40 the factors at end and start) and the clip planes (far 0x945558, near
// 0x94554c) by the cutscene that is running, which is how a scene sees further than the room's record
// allows (the hotel from the lake, demo 0x4d). They also set the lights 1 and 2 of the map and of the
// characters (0x47b6c0; with a negative number the characters' alone), the map's ambient terms
// (0x945650..0x945680) and how many of the record's point lights the characters get (pointLNum).

// After the room record is loaded: the values a stage falls back to when a scene ends.
void stagefog_record(const RoomEnv* rec);

// EvProgAngelaInGrave (0x5a0740) calls the forest's fog function 0x5a0480(dist, add) every frame its
// scene plays (dist 0: the far view of the graves); the next stagefog_frame applies it, ahead of the
// stage's PreDraw as the event runs ahead of the draw on the PC. The only event program that sets
// the fog (a scan of every call to 0x47cc10..0x47cc40 and 0x5a0480).
void stagefog_event_forest(float dist, float add);
// An event program's call of 0x47b6c0(dir, col, n) this frame, n 1 or 2: applied as the one above.
void stagefog_event_light(int n, const float dir[3], const float col[3]);
// The time a frame of play took: the swinging lights of stage 47 step at the PC's 30 fps.
void stagefog_tick(float dt);
// Bit n set: something replaced the map's light n this frame (0x47ade0). The PC then puts no grey
// fill light in a dark room with the flashlight off, and leaves its level alone (0x50a7d0).
int stagefog_lights(void);
// The spot light an event or a scene has set this frame (0x47b040), NULL when none. In a dark room it
// takes the flashlight's place on the map, whether that is on or not (0x47b100), with its own colour,
// falloff and cone.
const ChrSpot* stagefog_spot(void);
// The direction the grey light of a dark room travels (0x8a2c00): the camera's view, a little behind.
const float* stagefog_view(void);

typedef struct {
	int stage;              // the PC stage number
	int demo;               // the running scene's number (demo_number(), -1 when none)
	float timer;            // the scene frame (gCutsceneTimer)
	const float* cam;       // the camera position (0x51f950)
	const float* james;     // James' position (DAT_01fba880 +0x1c)
	float james_depth;      // James' depth in front of the camera (his position through the view matrix)
	bool dark;              // a dark room (0x47b1f0: gFlashlightAvailable != 1)
	int glb;                // Stage_Data.glb_crd
	float view[3];          // the camera's direction (0x47dd90); 0 0 0: taken from the camera to James
} StageFogIn;

// CharaDraw_Hook, which the PC calls for each character once its lights are gathered (0x50e6d0, 0x50e690):
// map_id: the room's (glb << 16 | number); pos: where the character stands; amb: its ambient light;
// col: the colours of its n parallel lights. Two stages have one:
// 5 (0x59eea0): characters far down the tunnel darken in the scenes 6 and 7;
// 11 (0x596b30): Blue Creek 208/209 (ap72), whose window light fades with the way from the window. Its
// second half, the tunnel's rule for a scene 6, is left out: stage 11 has no such scene.
void stagefog_chara(int map_id, const float pos[3], float amb[3], float (*col)[3], int n);

// Once per frame before the projection is built. Writes the PC globals' counterparts in e and
// returns true when a fog or clip value changed (the lights and ambient terms are read each frame).
bool stagefog_frame(RoomEnv* e, const StageFogIn* in);
