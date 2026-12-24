// The stage code's room sounds (prog_int.h): what each Stage_Data's sound_call_after_load (+0x3c,
// run once a load is over, 0x401fc0 state 3) starts, and the sounds its per-frame function (+0x20,
// alltime_func) plays now and then or moves. The one-shots a flag remembers, the hospital's siren,
// the clock of room 208 and the stairwell's siren are in prog_stagefn.c, with the kept sounds'
// slots (prog_keep_*).
//
// The PC moves some of these while they play (0x515560). sfx.c keeps a sound where it began, so a
// moved one gets the level of where it would be now and pans from where it started.
#include "prog_int.h"
#include "weather.h"
#include "demo.h"
#include "playtest.h"
#include "sfx.h"
#include "radio.h"
#include <math.h>
#include <string.h>

#define PI 3.1415927f
#define PLACE(...) (const float[3]){ __VA_ARGS__ }

static float s_t, s_t2, s_t3;            // the room's timers
static int s_state;
static float s_at[3], s_from[3];         // a moving sound's place now and where it started
static float s_ang, s_r, s_dr, s_da;
static float s_wind_s, s_wind_a, s_wind_t;   // 0x1d8673c, 0x1d86740, 0x1d86744
static int s_rain;                       // 0x1d864a4: the courtyard's drops, 32 at the most
static float s_prev[3], s_speed;         // James' speed in m/s (500 units), +0xa8 on the PC
static bool s_prev_ok;
static float s_retry;

static float frand(void) { return (float)p_rand() * 4.656612873e-10f; }   // 0x448830

static float wrap(float a) { return a - 2.0f * PI * floorf(a / (2.0f * PI) + 0.5f); }   // 0x448420

static void play_at(int id, float level, const float at[3])
{
	if (playtest_active())
		playtest_log("room sound %#x at %.2f, %.0f %.0f %.0f", id, level, at[0], at[1], at[2]);
	sfx_play_at(id, level, at);
}

// Starts a sound the stage code then moves.
static void move_start(int id, float level)
{
	for (int i = 0; i < 3; i++)
		s_from[i] = s_at[i];
	play_at(id, level, s_at);
}

// 0x515560: the level of a sound that is now at s_at
static void move_to(int id, float level)
{
	float was = sfx_distance_level(s_from);
	sfx_set_volume(id, was > 0.02f ? fminf(1.0f, level * sfx_distance_level(s_at) / was) : level);
}

// The rooms with falling drops (0x401480 starts four of them there, task 0x4ee060)
static bool drip_room(int room)
{
	switch (room) {
	case 0x68: case 0x69: case 0x6b: case 0x71: case 0x7a: case 0x7c: case 0x7e: case 0x80:
	case 0x82: case 0x85:
	case 0xae: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb8: case 0xb9:
		return true;
	}
	return false;
}

void prog_stagesnd_enter(int stage, int room)
{
	s_prev_ok = false;
	s_speed = 0.0f;
	s_state = 0;
	s_t = s_t2 = s_t3 = 0.0f;
	s_retry = 0.0f;
	if (drip_room(room))
		weather_rain(4, RAIN_LIGHT);
	// what the room functions (+0x1c) set for the sounds
	switch (stage) {
	case 4:                              // 0x59fd30
		s_t = s_t2 = -1.0f;
		s_t3 = frand() * 120.0f + 30.0f;
		break;
	case 22:                             // 0x58bf90
		s_rain = p_flag(216) ? 32 : 0;
		if (room == 0x49)
			weather_rain(s_rain, RAIN_LIGHT);
		break;
	case 28:                             // 0x587c20
		s_t = (frand() + 1.0f) * 2.0f;
		break;
	case 30:                             // 0x587690
		if (room == 0x63)
			s_t = frand() * 9.0f + 3.0f;
		else if (room == 0x65)
			s_t = ev_have_item(0x37) ? 0.0f : 1.0f;
		break;
	case 32:                             // 0x5847c0
		if (room == 0x72)
			s_t = frand() * 5.0f + 10.0f;
		break;
	case 41:                             // 0x57a410 (flag 541, one time in four, in prog_stagefn.c)
		if (room == 0x9f) {
			s_at[0] = 18750.0f, s_at[1] = -250.0f, s_at[2] = -22350.0f;
			s_t2 = (frand() * 32.0f + 431.0f) * -50.0f;
		}
		break;
	}
	// sound_call_after_load (+0x3c)
	switch (stage) {
	case 4:                              // 0x59fe40: the wind until Angela's part is over (618), and
		if (!p_flag(618)) {              // the chainsaw in its log after a clear (12) until it is taken (38)
			prog_keep_play(0x2742, 0.0f, NULL, false);
			s_wind_s = frand(), s_wind_a = frand(), s_wind_t = 0.0f;
			if (p_flag(12) && !p_flag(38))
				prog_keep_play(0x4268, 1.0f, PLACE(-61271.492f, -508.48743f, -577.02716f), false);   // 0x8ea28c
		}
		break;
	case 6:                              // 0x59d1b0: Eddie being sick behind the door of room 0x1d
		if (room == 0x1d && !p_flag(85))
			prog_keep_play(0x3e90, 0.8f, PLACE(-20250.0f, -250.0f, 101550.0f), false);   // 0x8e6798
		break;
	case 14:                             // 0x593c90: the car with the pipe in it, until it is taken (168)
		if (!p_flag(168))
			prog_keep_play(0x4269, 1.0f, PLACE(-70640.0f, -250.0f, 61850.0f), false);   // 0x8e09f8
		break;
	case 22:                             // 0x58bff0: the rain in the courtyard, unheard the first time (216)
		if (room == 0x49) {
			prog_keep_play(0x4db8, p_flag(216) ? 1.0f : 0.0f, NULL, false);
			p_set(216);
		}
		break;
	case 30:                             // 0x587690 starts this one itself
		if (room == 0x65 && !ev_have_item(0x37))
			prog_keep_play(0x4278, 1.0f, NULL, false);
		break;
	case 34:                             // 0x582ee0: the fan (0x8d43c8), the panel's sparks (0x8d43d8)
		if (room == 0x88)
			prog_keep_play(0x465a, 1.0f, PLACE(20000.0f, -2500.0f, -100000.0f), false);
		else if (room == 0x87 && p_flag(327))
			prog_keep_play(0x42cb, 1.0f, PLACE(19656.1f, -602.5f, -25420.5f), false);
		break;
	case 38:                             // 0x57e840: the lake. The PC pans it to the shore's side while
		prog_keep_play(0x3cf0, 1.0f, NULL, false);   // z >= -10000 (0x5167e0); in the middle here
		break;
	case 39:                             // 0x57dab0: heard in full in its own room, faint in the next one
		if (room == 0xa7)
			prog_keep_play(0x44c6, 1.0f, PLACE(-100000.0f, -500.0f, -60500.0f), true);    // 0x8cf3b8
		else if (room == 0xa9)
			prog_keep_play(0x44c6, 0.2f, PLACE(-58009.996f, -500.0f, -63187.5f), false);  // 0x8cf3c8
		break;
	case 48: case 49: case 50: case 51:  // 0x440410, 0x441190, 0x43f5c0, 0x574d40: the rain until 505
		if (!p_flag(505))
			prog_keep_play(0x4db8, 1.0f, NULL, false);
		break;
	}
}

// 0x59fec0, stage 4: the wind's level swings by up to a fifth about 0.8 and dies down towards the
// east end of the path (x and z past -20000); and what is heard in the woods: a gurgle from the lake
// now and then with a splash after it, once 0x1d86760 runs out, and steps behind James on the path
// west of x -20000 while he walks north-west, that stop when he does.
static void forest(const float* me, float yaw, float dt)
{
	if (!p_flag(512)) {
		s_wind_t += (s_wind_s * 1.5f + 0.5f) * dt * 1.5707964f;
		if (s_wind_t > 2.0f * PI) {
			s_wind_t -= 2.0f * PI;
			s_wind_s = frand(), s_wind_a = frand();
		}
		float v = sinf(s_wind_t) * s_wind_a * 0.2f + 0.8f;
		if (me[0] > -20000.0f && me[2] > -20000.0f) {
			v *= 1.0f - (fminf(me[0], me[2]) + 20000.0f) * 5e-5f;
			if (v <= 0.0f)
				v = 0.001f;
		}
		prog_keep_level(0x2742, v);
	}
	if ((s_t -= dt) < 0.0f) {            // 0x1d86754
		s_t = frand() * 25.0f + 3.0f;
		if (!sfx_playing(0x9c87) && me[0] > 0.0f && me[2] < -30000.0f && me[2] > -90000.0f)
			play_at(0x9c88, 1.0f, PLACE(me[0] + 2000.0f, me[1], me[2] + frand() * 2000.0f - 1000.0f));
	}
	bool west = yaw < -0.7853982f && yaw > -2.3561945f;
	if ((s_t2 -= dt) < 0.0f) {           // 0x1d86758
		s_t2 = frand() * 15.0f + 5.0f;
		if (me[0] < -20000.0f && west) {
			// 1500 away at the angle yaw + pi, up to 11 degrees either way (cos for x and sin for z,
			// as the PC has it), and kept there while it plays: always in full, so it stays as it began
			float a = wrap(frand() * 0.39269876f + yaw + PI - 0.19634938f);
			play_at(0x9c86, 1.0f, PLACE(me[0] + cosf(a) * 1500.0f, me[1], me[2] + sinf(a) * 1500.0f));
		}
	}
	if (sfx_playing(0x9c86) && (s_speed < 1.2f || !west))
		sfx_stop(0x9c86);
	if (!sfx_playing(0x9c88) && s_t3 > 0.0f && me[0] > 0.0f && me[2] < -25000.0f && (s_t3 -= dt) < 0.0f) {
		s_at[0] = me[0] - 1000.0f, s_at[1] = me[1], s_at[2] = me[2] - 2000.0f;   // 0x1d86764
		move_start(0x9c87, 1.0f);
	} else if (sfx_playing(0x9c87)) {
		s_at[0] += dt * 1500.0f;
		move_to(0x9c87, 1.0f);
	}
}

// 0x587140, stage 30 room 0x63: something flying round James in the dark. It starts 250..2250 away,
// 750 up, turning and closing in or drawing off, and fades over two seconds from the fourth.
static void flying(const float* me, float dt)
{
	bool on = sfx_playing(0x9c78);
	if (!on && s_state) {                // it has gone: the next one in 3 to 12 seconds
		s_state = 0;
		s_t = frand() * 9.0f + 3.0f;
		return;
	}
	if (on) {
		s_t += dt;
		s_r += dt * s_dr;
		s_ang = wrap(s_ang + dt * s_da);
	} else {
		if ((s_t -= dt) >= 0.0f)
			return;
		s_r = frand() * 2000.0f + 250.0f;
		s_dr = frand() * 1000.0f - 500.0f;
		s_ang = frand() * 2.0f * PI;
		s_da = frand() * 1.5707964f - 0.7853982f;
	}
	s_at[0] = me[0] + cosf(s_ang) * s_r;
	s_at[1] = me[1] - 750.0f;
	s_at[2] = me[2] + sinf(s_ang) * s_r;
	if (on) {
		move_to(0x9c78, s_t <= 4.0f ? 1.0f : fmaxf(0.0f, 1.0f - (s_t - 4.0f) * 0.5f));
		return;
	}
	move_start(0x9c78, 1.0f);
	s_state = 1;
	s_t = frand() * 4.5f;
}

// 0x588bf0, stage 26 room 0x47: the pigs under the hole, louder the lower James is (y to 2000)
static void pigs(const float* me, float dt)
{
	float v = fmaxf(0.0001f, me[1] * 0.0005f);
	if (sfx_playing(0x9cc7)) {
		s_at[0] += dt * sinf(s_ang) * 1000.0f;
		s_at[2] += dt * cosf(s_ang) * 1000.0f;
		move_to(0x9cc7, v);
	} else if (me[1] > 0.0f && frand() < dt * 30.0f / 128.0f) {   // one of the PC's frames in 128
		s_at[0] = frand() * 4000.0f - 62000.0f;
		s_at[1] = 2000.0f;
		s_at[2] = -219000.0f - sinf(frand() * 1.5707964f) * 3000.0f;
		move_start(0x9cc7, v);
		s_ang = frand() * 2.0f * PI;
	}
}

// SeCallPosDistanceF with flags 6: at its level whatever the distance, panned by where it is
static void play_panned(int id, float level, const float at[3])
{
	if (playtest_active())
		playtest_log("room sound %#x at %.2f, %d degrees", id, level, sfx_source_angle(at));
	sfx_play(id, level, sinf((float)sfx_source_angle(at) * 0.017453292f));
}

void prog_stagesnd_tick(int stage, int room, const float* me, float yaw, float dt)
{
	if (s_prev_ok) {
		float dx = me[0] - s_prev[0], dz = me[2] - s_prev[2];
		float v = sqrtf(dx * dx + dz * dz) / (dt * 500.0f);
		s_speed += (v - s_speed) * fminf(1.0f, dt * 6.0f);
	}
	s_prev[0] = me[0], s_prev[1] = me[1], s_prev[2] = me[2], s_prev_ok = true;

	// 0x4ee060: the drops' own sound, begun again whenever it has run out (not in the courtyard,
	// which has the rain's). weather.c draws the drops.
	if (drip_room(room) && !sfx_playing(0x427b) && (s_retry -= dt) <= 0.0f) {
		s_retry = 1.0f;                  // a pack without the sample is not asked every frame
		prog_keep_play(0x427b, 0.5f, NULL, false);
	}

	switch (stage) {
	case 4: forest(me, yaw, dt); break;
	case 22:
		// 0x58c040, the courtyard once the hospital has turned (214): the rain comes up by a drop and
		// a 32nd of its level each half second
		if (room == 0x49 && p_flag(214) && s_rain < 32 && prog_keep_time(0x4db8) > 0.5f) {
			prog_keep_level(0x4db8, (float)s_rain * 0.03125f);
			prog_keep_rewind(0x4db8);
			weather_rain(1, RAIN_LIGHT);
			s_rain++;
		}
		break;
	case 25:                             // 0x589fa0, room 0x55 until 224: breathing somewhere near
		if (room == 0x55 && !p_flag(224) && (s_t -= dt) < 0.0f) {
			float a = frand() * 2.0f * PI;
			play_panned(0x9cb3, 0.8f, PLACE(me[0] + sinf(a) * 1000.0f, me[1] - 500.0f, me[2] + cosf(a) * 1000.0f));
			s_t = frand() * 0.6f + 3.2f;
		}
		break;
	case 26:
		if (room == 0x47)
			pigs(me, dt);
		break;
	case 28:                             // 0x587c40, room 0x5d, the long stairs: a horn from the bottom, louder
		if (room == 0x5d && (s_t -= dt) < 0.0f) {   // and more often the further down (y to 35000)
			float at[3] = { frand() * 2500.0f - 12770.0f, 42670.0f, frand() * 2500.0f + 38901.7f };
			float v = fminf(1.0f, fmaxf(0.2f, 1.0f - (35000.0f - me[1]) * 2.857143e-5f));
			play_panned(0x9c73, v * 0.5f, at);
			s_t = ((1.0f - v) * 12.5f + 2.0f) * frand() + 1.5f;
		}
		break;
	case 30:
		if (room == 0x63) {
			flying(me, dt);
		} else if (room == 0x65 && !ev_have_item(0x37)) {
			// 0x587780: the creepers' noise comes up in a second once the dry cell is used
			// (EvProgUseDryCell starts it unheard)
			s_t = fminf(1.0f, s_t + dt);
			prog_keep_level(0x4278, s_t);
		}
		break;
	case 32:                             // 0x5847f0, room 0x72: a cry from somewhere in the yard
		if (room == 0x72) {
			sfx_set_volume(0x4682, 1.0f);    // by where he stands now (0x516640)
			if ((s_t -= dt) < 0.0f) {
				float x = frand() * 12000.0f - 146000.0f;
				play_at(0x4682, 1.0f, PLACE(x, -500.0f, frand() * 21600.0f + 10400.0f));
				s_t = frand() * 10.0f + 5.0f;
			}
		}
		break;
	case 38:                             // 0x57eeb0: the lake by James' z; under 0 it ends (0x5169a0)
		prog_keep_level(0x3cf0, me[1] <= 10000.0f ? 1.0f - (me[2] + 10000.0f) * 2.5e-5f : 1.0f);
		break;
	case 39:                             // 0x57db00: it swells and falls once in 6.3 seconds
		if (room == 0xa7)
			prog_keep_level(0x44c6, cosf(prog_keep_time(0x44c6)) * 0.15f + 0.85f);
		break;
	case 41:                             // 0x57a4a0
		if (room == 0x9f) {              // the crying in the corridor, past James' first 50 units of a spot
			if (p_flag(541) && !p_flag(542) && fabsf(me[2] - s_t2) < 50.0f) {
				move_start(0x9cef, 1.0f);
				p_set(542);
			} else if (sfx_playing(0x9cef)) {
				s_at[0] += dt * 750.0f;
				move_to(0x9cef, 1.0f);
			}
		} else if (room == 0x9d) {       // the lift's buzzer each second and a half while it is too heavy (401)
			if (p_flag(401)) {
				if (s_t == 0.0f) {
					sfx_play(0x44c4, 1.0f, 0.0f);
					s_t = 1.5f;
				}
				s_t = fmaxf(0.0f, s_t - dt);
			} else {
				s_t = 0.0f;
			}
		}
		break;
	case 42:                             // 0x578950, room 0xa3: Mary's voice behind the doors of 312
		if (room == 0xa3 && !p_flag(550) && me[2] > 20750.0f && me[0] < 16800.0f && yaw > -0.7853982f &&
		    yaw < 0.7853982f && s_speed > 0.4f) {
			p_set(550);
			play_at(0x9cf8, 0.3f, PLACE(17600.0f, -500.0f, 18800.0f));   // 0x8cc2e0
		}
		break;
	}
}

// The sounds three programs play over their scenes, by the scene's own clock (gCutsceneTimer):
// EvProgTryMoveClock (0x59a6b0) the clock's slide past frame 30, EvProgVideoReplay (0x577fa0) the
// tape going in past 295, and EvProgGetLightbulb (0x57d570) the can opener each second.
static bool clock_slides(void)            // it only moves with the hands at 9:10
{
	u16 v;
	memcpy(&v, p_puzzle() + PZ_CLOCK, sizeof v);
	return v >= 0x88c1 && v <= 0x8a3f;
}

static int s_scene = -1;
static float s_scene_t;
void prog_stagesnd_scene(int stage, float dt)
{
	int no = demo_number();
	if (no != s_scene) {
		s_scene = no;
		s_scene_t = 0.0f;
		if (stage == 39 && no == 0x4f)
			play_at(0x44c5, 0.8f, PLACE(-60360.0f, -595.5f, -18637.0f));   // 0x8cf388
	}
	float was = s_scene_t;
	if (stage == 7 && no == 0xc) {
		s_scene_t = demo_timer();
		if (was <= 30.0f && s_scene_t > 30.0f && clock_slides())
			play_at(0x3e84, 1.0f, PLACE(-58722.55f, 0.0f, 23009.684f));    // 0x8e5cf8
	} else if (stage == 42 && no == 0x51) {
		s_scene_t = demo_timer();
		if (was <= 295.0f && s_scene_t > 295.0f)
			play_at(0x44c9, 1.0f, PLACE(59596.75f, -26.75f, 18650.0f));    // 0x8cc13c
	} else if (stage == 42 && no == 0x52) {
		// EvProgVideoReplay (0x577fa0): past frame 5950 (0x712f48) of the scene after the tape the
		// radio's static is forced (DAT_01f7d584 = 3)
		if (demo_timer() > 5950.0f)
			radio_set_mode(RADIO_FORCED);
	} else if (stage == 39 && no == 0x4f && (s_scene_t += dt) > 1.0f) {
		s_scene_t -= 1.0f;
		play_at(0x44c5, 0.8f, PLACE(-60360.0f, -595.5f, -18637.0f));
	}
}
