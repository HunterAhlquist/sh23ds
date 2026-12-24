#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdbool.h>
#include "collide.h"

// The PC's rain (its Effect task 0x4edcc0, and 0x4ee060 for the light one): clusters of falling
// lines around the camera, each of which splashes where its last drop meets the floor. The hospital's
// courtyard and the four last fights have it, and the wet rooms of the labyrinth and the prison a few
// drops. prog_stagefn.c and prog_stagesnd.c start it where the PC does, on entering a room.

#define RAIN_HEAVY 15                  // drops a cluster: 0x4ee470
#define RAIN_LIGHT 3                   // 0x4ee510

void weather_rain(int clusters, int drops);   // so many clusters more, 64 at the most
void weather_clear(void);              // 0x4ed6f0 and 0x4ed740: no rain, the memory back
void weather_tick(float dt);           // outside the frame, every tick of play or of a scene

// Inside the frame, for each eye at the end of the scene: moves the drops by the ticks since the last
// frame (first eye) and draws them. col: the floors they splash on, or NULL. Changes the program and
// the draw state.
void weather_draw(const C3D_Mtx* proj, const C3D_Mtx* view, const Collision* col);
