#pragma once
#include <3ds.h>
#include <citro3d.h>
#include "collide.h"
#include "enemy.h"

// Maria as James' companion (chr/mar lll_mar), ported from the PC follower code (m3_maria_sub.c in
// the PS2 beta's names, 0x529480..0x52df40 in sh2pc.exe). She is there while game flag 15 is set
// (gGameFlag 0x8000, raised and cleared by the stage programs), walks after James along a trail of
// his recent positions, can be hurt by the enemies' blows and, if she dies, the game is over.
// enemy.c drives the whole module, so it needs no hooks of its own in main.c.

void maria_init(const char* pack);
void maria_exit(void);
void maria_reset(void);                       // new game or loaded save: full health, no room yet
void maria_room_enter(const Collision* col);  // a room was loaded (MariaInitOnConnect)
void maria_update(const EnPlayer* p, float dt);
void maria_draw(const C3D_Mtx* view, int uModelView, int uBones);

// An enemy blow from (x, z) facing yaw, reaching `reach` within `arc` radians to either side:
// true if it caught her (she takes `ap`).
bool maria_hit(float x, float z, float yaw, float reach, float arc, float ap);
// The same with the blow's attack id (0x2a..0x39), which picks her motion (0x52c940) and whether it
// kills her at once (0x32 and 0x33, the great knife's); maria_hit passes 0x2a.
bool maria_hit_id(int id, float x, float z, float yaw, float reach, float arc, float ap);
bool maria_present(void);
// Whether the room is dark (main.c s_env.dark): how far she sees (0x52ba80). Until it is called she
// goes by James' flashlight.
void maria_set_dark(bool dark);
// James' attacks: where his shot along d from o (between t0 and t1) enters her, < 0 for a miss;
// and the blow itself (attack id, damage, from where), as her damage step 0x52d280 takes it.
float maria_ray(const float o[3], const float d[3], float t0, float t1);
bool maria_attacked(int id, float ap, float x, float z);
// Her column in the characters' push (enemy_push_apart, 0x525ed0; MariaSetHitColumn 0x52b330 and
// weight 2 from 0x53a170): centre, feet and top heights (y grows downwards), radius. False while she
// is not about. maria_push_place takes where the push left her.
bool maria_push_column(float* x, float* z, float* feet, float* top, float* r);
void maria_push_place(float x, float z);
// The ending counters' distance to James (0x1fb3b14): 0 before she first comes along, her last
// distance after she has left.
float maria_distance(void);
// Maria as an enemy's target (0x542ad0: an enemy goes for whichever of the two is closer). False
// when she is not following James or is down.
bool maria_target(const EnPlayer* james, EnPlayer* out);                    // to James, < 0 when she is not with him (ending score)
bool maria_dead(void);                         // her death has played out: game over
const char* maria_status(void);
