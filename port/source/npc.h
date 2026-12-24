// The characters the stages and programs place in play, outside any scene: Angela at the graves,
// Eddie, Laura, Maria in her cell and in the day room bed, Mary at the window or on the bed before
// the last boss. The PC makes them with CharaWorkCreate (0x48fcc0, 0x48fd40) and a motion setter by
// id, and they stay until a program deletes them (0x53a350, 0x4917b0) or the stage changes.
#ifndef NPC_H
#define NPC_H

#include <citro3d.h>
#include <stdbool.h>

// Places (or moves) the stage's one character of this kind with the motion `motion` (the PC's id,
// e.g. 0xf3e) at pos, turned yaw about Y. Replaces the one already there, like the room functions'
// shCharacterGetSubCharacter (0x537950) then motion setter.
void npc_place(int kind, int motion, const float pos[3], float yaw);
void npc_behind_fade(bool black);   // black screen: a model is read at once; else by the reader thread first
void npc_delete(int kind);           // 0x53a350 / 0x4917b0
bool npc_here(int kind);
int npc_frame(int kind, int motion);  // the frame that motion is at (0x539510), -1 when it does not play
bool npc_ended(int kind);            // 0x5394c0: a motion that plays once is at its last frame
void npc_clear(void);
void npc_tick(float dt);             // their motions go on, in play and during a scene
// Draws them, from stagemdl_draw; one the running scene has a copy of is left to the scene.
void npc_draw(const C3D_Mtx* view, int uModelView, int uBones);

#endif
