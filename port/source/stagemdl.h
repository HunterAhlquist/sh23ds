#pragma once
#include <3ds.h>
#include <citro3d.h>

// Models a stage places in its rooms (the PC's mdl_list) that the port draws: so far the hotel
// lobby's music box (stage 40, model kind 0x524, data/chr/item/org.mdl converted by chr.py to
// pack/chr/item/org.s3c) with its cylinder and figures turning while it plays (0x57b5c0).

void stagemdl_update(int stage);                     // sets up or frees the stage's models (stagemdl_draw does)
// A door's read ahead (main.c warp_prefetch): asks the reader thread for the models placed within
// range of where James arrives.
void stagemdl_prefetch(int stage, float x, float z, void (*want)(const char* path));
// The same for the pickups lying near there. False: the stage's file is not in yet, so ask again.
bool stagemdl_prefetch_pickups(int stage, float x, float z, void (*want)(const char* path));
// The room load, behind the fade: loads the models in range of James there, from what the read
// ahead brought, so none has to load in a frame of play.
void stagemdl_preload(int stage, float x, float z);
void stagemdl_draw(const C3D_Mtx* view, int uModelView, int uBones);   // skin program and lights bound
// 0x57b5c0 FUN(1, 15.0): one frame of the tune that opens the box (the right order); seconds is
// the time since it started, or < 0 to put the parts back.
void stagemdl_music_box(float seconds);
// Stage code turning a placed model (the cube in the labyrinth, 0x582bd0): the angles are added to
// the place's turn of every model of that kind, until set again (0, 0, 0 puts it back).
void stagemdl_turn(int kind, float rx, float ry, float rz);
// Stage code moving one bone of a placed model (the labyrinth lift's gates, 0x5831aa): the offset is
// added to the bone's own place, until set again.
void stagemdl_bone_move(int kind, int bone, float dx, float dy, float dz);
// Stage code moving one placed model up or down (the gallows' ropes, 0x5803c0): dy is added to the
// place of the nth model of that kind in the stage's list, until set again.
void stagemdl_lift(int kind, int nth, float dy);
