#pragma once
#include <3ds.h>
#include <citro3d.h>

// The effects a room posts when James enters it (the PC's Effect2 "impact queue" classes; the
// room loader 0x401480 calls 0x4c71b0, which clears every instance and posts the classes the
// table at 0x8942c8 gives the room id, 0x4ca6d0 HH_Effect_Object_AutoPost). Four rooms are ported:
//   0xaa (ru21, the burning stairs, stage 47)  class 46 (0x4e1340): while fire_agl plays it posts
//                flames (classes 47..49, data/pic/effect/fire01.tbn2) and their smoke (class 52,
//                playable0.tbn2) from a timed table, and when the scene is over a fixed set
//   0x0e (the lake, cd01..cd05)               class 56 (0x4dbcd0): the light over the far shore
//                that the boat steers by (flear.tbn2), brighter and larger as the camera nears it
//   0x08 (the town)                           class 54 (0x4e0a10): steam from the car the steel pipe
//                stands in, puffs of class 53 (0x4da630, playable0.tbn2) that fall and spread
//   0x03 (the forest path)                    class 55 (0x4e0780): the same as dust from the logs the
//                chainsaw runs in
// A step in the flooded rooms' water (0x4eb7c0), the falling drops of the wet rooms and the rain of the hospital's garden (0x4ee510) are here too.
// The lake's water surface (class 42) and the cemetery's (class 43) are water.c's; the lake's
// classes 22 and 23 (the boat mask) are too.
// Textures: pack/effect/fire.t3x, smoke.t3x, flare.t3x, sprash.t3x and water40.t3x (tools/sh2conv/ui.py write_room_fx).

// Sets the program for world-space triangles with the vertex colour passed through (main.c).
typedef void (*RoomFxBindFn)(const C3D_Mtx* proj, const C3D_Mtx* view);

bool roomfx_init(const char* pack_dir, RoomFxBindFn bind);   // false: a texture is missing
void roomfx_exit(void);
// A room was loaded (the PC's 0x401480): the next update clears everything and posts the room's
// classes again.
void roomfx_room_loaded(void);
// One game frame (dt 0 while paused): the classes run in steps of 1/30 s as on the PC. room is the
// PC room id (bgm_room_id); a change of it counts as entering a room too.
void roomfx_update(float dt, int room);
// Before roomfx_update: where James stands, and the floor under a place near a height, for the steam and
// the dust (classes 53 to 55; without it they stay out).
typedef bool (*RoomFxFloorFn)(float x, float z, float y_ref, float* y);
void roomfx_world(const float james[3], RoomFxFloorFn floor);
// After the opaque scene, with the light environment unbound: the flames and the smoke, then the
// glow posted for the frame.
void roomfx_draw(const C3D_Mtx* proj, const C3D_Mtx* view);
// Port only (no PC counterpart): a soft additive glow at a world place for the next roomfx_draw,
// a camera-facing quad of these half sizes; rgba 0..255, alpha the strength. Post it every frame.
void roomfx_glow(const float at[3], float half_w, float half_h, const float rgba[4]);
// A gunshot (0x543600 -> 0x4efd70): the flame around the muzzle along the aim and three smoke puffs,
// drawn by roomfx_draw. grip is gWeaponHandGrip (1 handgun, 2 shotgun, 3 rifle).
void roomfx_gunshot(const float muzzle[3], const float aim[3], int grip);
// The gunshot's flash on the lights (0x509f40, 0x509f80): 0.75 in the frame of the shot, 0.15 less in
// each 1/30 s after it, 0 otherwise. 0x47a540 adds twice this to the map's Ambient x 4 and to its
// BaseAmbient, before the shader's 1/8 and 1/16: c19 + 0.25 x, c21 + 0.125 x.
float roomfx_gun_flash(void);
// A step in a flooded room (0x4eb7c0): the spray, the drops and the rings of the water for the PC room
// id; water_step calls it. roomfx_flashlight is what lights them (0x4ca200): James' flashlight's place,
// direction, reach and half angle, once a frame from water_update.
void roomfx_water_step(const float foot[3], int room);
void roomfx_flashlight(bool on, const float pos[3], const float dir[3], float end, float cone);
// The lake's light, drawn in front of everything (the PC puts it at screen depth 0.01).
void roomfx_draw_flare(const C3D_Mtx* proj, const C3D_Mtx* view);
const char* roomfx_status(void);         // debug HUD line
