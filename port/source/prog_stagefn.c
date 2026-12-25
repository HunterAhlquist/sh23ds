// The stages' own code besides the event programs: each PC Stage_Data (PS2 Stage_Data) has a room
// function (+0x1c room_init, run when James enters another room of the stage) and a per-frame
// function (+0x20 alltime_func); the draw hooks at +0x34 (gfw_func) are stagefog.c's.
// They mostly set up models, lights and sounds; the parts that set or clear game flags the story
// depends on are here (the hotel 2F weight check stays in prog_hotel.c). Room numbers are the PC's
// (FUN_00494db0, bgm_room_id in the port).
#include "demo.h"
#include "playtest.h"
#include "prog_int.h"
#include "stageparts.h"
#include "stagewalls.h"
#include "bgm.h"
#include "combat.h"
#include "collide.h"
#include "stagemdl.h"
#include "npc.h"
#include "sfx.h"
#include "radio.h"
#include "stagefog.h"
#include "enemy.h"
#include "game/view/sh2cam.h"
#include "room.h"
#include "screenfx.h"
#include "weather.h"
#include <math.h>
#include <string.h>

static int s_room = -1, s_room_stage = -1;

// ---------------------------------------------------------------- keep sounds
//
// SeCallPosDistanceF (0x516ae0) with flag 8 puts a sound in one of four slots (0x1d817d8) that
// remember the room it began in: the sound manager (0x5167e0) counts each slot's clock, which the
// stage code reads (0x515510) to set the sound's level (0x5169a0), and stops the sound when James
// is in another room. The port keeps the clock and the room rule; the levels come from the stage
// code below and from prog_stagesnd.c.
typedef struct {
	int id;
	float t;
	bool full;               // flag 4: at its level whatever the distance, panned by its place
	float level, at[3];
} Keep;
static Keep s_keep[4];
static float frand(void);

static Keep* keep_find(int id)
{
	for (int i = 0; i < 4; i++)
		if (s_keep[i].id == id)
			return &s_keep[i];
	return NULL;
}

// sfx.c takes the distance off a sound that has a place, so a full one's level is raised by as much
static float keep_out(const Keep* k)
{
	return k->full ? k->level / fmaxf(0.02f, sfx_distance_level(k->at)) : k->level;
}

void prog_keep_play(int id, float level, const float* at, bool full)
{
	Keep* k = keep_find(id);
	if (!k)
		k = keep_find(0);
	if (!k)
		return;
	k->id = id, k->t = 0.0f, k->level = level, k->full = at && full;
	if (playtest_active())
		playtest_log("keep sound %#x at %.2f", id, level);
	if (!at) {
		sfx_play(id, level, 0.0f);
		return;
	}
	memcpy(k->at, at, sizeof k->at);
	sfx_play_at(id, keep_out(k), at);
}

void prog_keep_sound(int id, float level) { prog_keep_play(id, level, NULL, false); }

// 0x515510: the seconds a kept sound has had, -1 when it is not kept
float prog_keep_time(int id)
{
	const Keep* k = keep_find(id);
	return k ? k->t : -1.0f;
}

void prog_keep_rewind(int id)            // 0x515510 with 1: its clock from nothing again
{
	Keep* k = keep_find(id);
	if (k)
		k->t = 0.0f;
}

// 0x515b60 for a kept sound
void prog_keep_stop(int id)
{
	Keep* k = keep_find(id);
	if (k)
		k->id = 0;
	sfx_stop(id);
}

// 0x5169a0: a kept sound's level, 1 at the most; under 0 stops it
void prog_keep_level(int id, float v)
{
	Keep* k = keep_find(id);
	if (!k)
		return;
	if (v < 0.0f) {
		prog_keep_stop(id);
		return;
	}
	k->level = v > 1.0f ? 1.0f : v;
	sfx_set_volume(id, keep_out(k));
}

static void keep_clear(void)
{
	for (int i = 0; i < 4; i++)
		if (s_keep[i].id)
			prog_keep_stop(s_keep[i].id);
}

// ---------------------------------------------------------------- stage 22, the hospital's siren
//
// EvProgLauraDeceive3rd (0x58b750) starts the siren (0x2716) silent as the three Flesh Lips come
// down, and the stage's frame function (0x58c040) sets its level (0x1d864a8) with 0x516640: in
// their room (0x30) up to a sixth for each Flesh Lip's lost health, a quarter a second (flag 209),
// then to full at 0.4 a second once they are dead (210); in room 0x49 on to full until the
// hospital has turned (214) and then down by a quarter a second. Room 0x4c has a sound (0x9c8a)
// 2000 from James every few seconds (0x1d864ac) while no enemy is left in play. Room 0x49's rain
// (0x4db8, flag 216) and its drops (0x4ee510) are in prog_stagesnd.c. The port stops
// the siren when it has faded out, where the PC leaves it playing unheard.
static float s_siren22, s_h22_t;

void prog_siren22_start(void)
{
	s_siren22 = 0.0f;
	sfx_play(0x2716, 0.0f, 0.0f);       // 0x5151d0 (0x2716, 0, 0)
}

static void hospital22_tick(int room, const float* me, float dt)
{
	// A Story Point or a state saved in the fight begins after the program that starts the siren,
	// so it is started here too wherever its level is about to be raised (a port addition).
	if (((room == 0x30 && (p_flag(209) || p_flag(210))) || (room == 0x49 && !p_flag(214))) && !sfx_playing(0x2716))
		sfx_play(0x2716, s_siren22, 0.0f);
	if (room == 0x30) {
		if (p_flag(210)) {
			s_siren22 = fminf(1.0f, s_siren22 + dt * 0.4f);
		} else if (p_flag(209)) {
			float most = (3.0f - enemy_ike_health()) * 0.16666667f;   // 0x6bcd7c
			s_siren22 = fminf(most, s_siren22 + dt * 0.25f);
		} else {
			return;
		}
		sfx_set_volume(0x2716, s_siren22);
	} else if (room == 0x49) {
		if (p_flag(214)) {
			bool was = s_siren22 > 0.0f;
			s_siren22 = fmaxf(0.0f, s_siren22 - dt * 0.25f);
			if (was && s_siren22 <= 0.0f)
				sfx_stop(0x2716);
		} else {
			s_siren22 = fminf(1.0f, s_siren22 + dt * 0.4f);
		}
		sfx_set_volume(0x2716, s_siren22);
	} else if (room == 0x4c && !enemy_within(me[0], me[2], 1e9f)) {
		if ((s_h22_t -= dt) < 0.0f) {
			float a = frand() * 6.2831855f;
			float at[3] = { me[0] + sinf(a) * 2000.0f, me[1] - 750.0f, me[2] + cosf(a) * 2000.0f };
			// flags 6: at its full level whatever the distance, panned by where it is
			sfx_play(0x9c8a, 1.0f, sinf((float)sfx_source_angle(at) * 0.017453292f));
			float r = frand() * 20.0f;
			s_h22_t = r < 4.0f ? r + 1.0f : r < 18.0f ? r + 8.0f : r + r;
		}
	}
}

// ---------------------------------------------------------------- stage 34, the labyrinth's first part

static float s_lift_gate = 450.0f, s_lift_gv, s_lift_t, s_lift_y, s_lift_step, s_lift_accel_end;
static float s_lift_sx, s_lift_sz;       // 0x1d861f4, 0x1d861fc
static float s_lift_arr_t, s_lift_open, s_lift_ov, s_fan;   // 0x1d8621c, 0x1d86210, 0x1d86214

static int ring_outer(void) { return p_flag(317) | p_flag(318) << 1; }   // EvProgControlCube's rings
static int ring_inner(void) { return p_flag(319) | p_flag(320) << 1; }

// 0x582bd0, the room function: the cube room (0x87) turns its models to the rings (0x521 about x by
// the outer and about y by the inner ring, 0x522 about y by both) and works out which of its two
// doors are open (table 0x8d41a4: 325 the south one, 326 the north one, as EvProgControlCube does);
// the lift room (0x78) starts its timers again, or shows the lift at the bottom once it has gone down
// (flag 653); the room behind the bars (0x89) has Maria there once she is found alive (327, until
// 368; flag 328; and character 0x106 behind the bars, room_npcs).
static void labyrinth_room(int room)
{
	static const u8 table[16] = { 2, 1, 2, 0, 1, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0 };
	if (room == 0x87) {
		int a = ring_outer(), b = ring_inner();
		const float q = 1.5707964f;
		stagemdl_turn(0x521, a * q, b * q, 0.0f);
		stagemdl_turn(0x522, 0.0f, b * q, 0.0f);
		ev_flag_set(325, table[a * 4 + b] != 0);
		ev_flag_set(326, table[a * 4 + b] > 1);
	} else if (room == 0x78) {
		s_lift_gv = s_lift_step = s_lift_accel_end = s_lift_t = 0.0f;
		s_lift_arr_t = s_lift_open = s_lift_ov = s_lift_sx = s_lift_sz = 0.0f;
		vcSetCamNoise(0);
		if (p_flag(314)) {
			p_set(653);                 // 0x1f7d630 |= 0x2000: the lift is down, 0x582f30 leaves it be
			s_lift_y = -45600.0f;
			s_lift_gate = 450.0f;
			s_lift_arr_t = 2.0f, s_lift_open = 450.0f;
		} else {
			s_lift_y = 0.0f;
		}
	} else if (room == 0x89) {
		if (p_flag(327) && !p_flag(368))
			p_set(328);                 // FLAGW_320 |= 0x100
	}
}

// Room 0x89 after EvProgMariaIsAlive (0x582750): Maria's motion there (0xd4a) plays once, with eight
// steps heard at the frames of 0x540b10 (0x4a57 at 0.5; the PC's list ends after them and its next
// read is past it). When it is over 0x583960 puts her at 0x8d43e8 with 0xd4b and sets 328.
static int s_cell_step;

static void cell_maria_tick(void)
{
	static const s8 at[8] = { 0x24, 0x2a, 0x2e, 0x32, 0x37, 0x3c, 0x41, 0x46 };
	static const float where[3] = { 19985.1699f, 236.209991f, 20228.7012f };   // 0x8d4184
	static const float m[3] = { 19558.5098f, 161.695007f, 21320.5f };          // 0x8d43e8
	int f = npc_frame(0x106, 0xd4a);
	if (f < 0)
		s_cell_step = 0;
	else if (s_cell_step < 8 && f >= at[s_cell_step]) {
		sfx_play_at(0x4a57, 0.5f, where);
		s_cell_step++;
	}
	if (p_flag(327) && !p_flag(328) && npc_ended(0x106)) {
		npc_place(0x106, 0xd4b, m, 3.1415927f);
		p_set(328);                     // FLAGW_320 |= 0x100
	}
}

// 0x583960 case 0x87: the cube room's collision. The walls across its two ways while they are shut
// (0x5228e0 with 0x8d3a28, the south one, without 325, and 0x8d3ac8, the north one, without 326), and
// the covers level with the floor over the four gutters, 75 deep, that run out from the cube: which
// of them lie there goes by the rings (0x522910 with 0x8d3d48 north, 0x8d3c08 east, 0x8d3ca8 south,
// 0x8d3b68 west), and in the others James steps down.
static void cube_room_collision(void)
{
	static const float north[4][3] = { { 20285, 0, -19210 }, { 19715, 0, -19210 }, { 19715, 0, -18125 }, { 20285, 0, -18125 } };
	static const float east[4][3] = { { 20790, 0, -20285 }, { 20790, 0, -19715 }, { 21975, 0, -19715 }, { 21975, 0, -20285 } };
	static const float south[4][3] = { { 19715, 0, -20790 }, { 20285, 0, -20790 }, { 20285, 0, -21825 }, { 19715, 0, -21825 } };
	static const float west[4][3] = { { 19210, 0, -19715 }, { 19210, 0, -20285 }, { 18075, 0, -20285 }, { 18075, 0, -19715 } };
	if (!p_flag(325))
		stagewalls_add(0x8d3a28);
	if (!p_flag(326))
		stagewalls_add(0x8d3ac8);
	int outer = p_flag(317) | p_flag(318) << 1, inner = p_flag(319) | p_flag(320) << 1;
	bool two_one = outer == 2 && inner == 1, two_two = outer == 2 && inner == 2;
	if (outer == 0 || two_one)
		col_extra_floor(north, 4);
	if (!two_one)
		col_extra_floor(east, 4);
	if (!two_two)
		col_extra_floor(south, 4);
	if (!two_one)
		col_extra_floor(west, 4);
}

// ---------------------------------------------------------------- stage inits (Stage_Data +0x18)
//
// Run once when a stage loads (the map marks one stage leaves for another, flags the stage expects).
static void stage_init(int stage)
{
	room_clear_offsets();                // the lift's maps load in place again (0x47d7a0)
	switch (stage) {
	case 5:                              // 0x59e190: map marks carried over from town west
		if (p_flag(1534)) p_set(1497);
		if (p_flag(1533)) p_set(1496);
		if (p_flag(1494)) p_set(1526);
		break;
	case 12:                             // 0x596650
		p_clear(87);
		break;
	case 14:                             // 0x593cc0: the marks back the other way, and Maria with James
		if (p_flag(1497)) p_set(1534);
		if (p_flag(1496)) p_set(1533);
		if (p_flag(1526)) p_set(1494);
		if (p_flag(152) && (!p_flag(162) || p_flag(163)) && !p_flag(251))
			p_set(15);
		break;
	case 15:                             // 0x591da0
		p_clear(15);
		break;
	case 46:                             // 0x575b00: the static EvProgVideoReplay forced ends here
		radio_set_mode(RADIO_ENEMIES);
		break;
	// The last boss's stages hold the music they load (0x1f837d0) until EvProgMaryBeforeBattle lets
	// it start with the scene (prog_hotel.c), so the boss theme opens on its intro there.
	case 48:                             // 0x440320 (the glb_crd it also sets stays with the stage data)
	case 50:                             // 0x43f4d0
	case 51:                             // 0x574c50
		p_bgm_hold(true);
		break;
	case 49:                             // 0x4410a0
		p_set(45);
		p_set(168);
		p_bgm_hold(true);
		break;
	case 53:                             // 0x5745a0: until EvProgWishStart's scene ends (flag 668)
		if (!p_flag(668))
			p_bgm_hold(true);
		break;
	}
}

static float frand(void) { return (float)p_rand() * 4.656612873e-10f; }   // 0x448830

// ---------------------------------------------------------------- one-shot sounds of the per-frame code
//
// Stages whose per-frame code plays a sound once where James passes (and a flag remembers it); the
// PC's sounds that move or fade after they start are kept where they start.
static float s_thr;                      // a room's threshold (picked by its room function)
static bool s_armed;
static int s_after_load_sfx;             // a room's looping sound, stopped when James leaves it

static void frame_sounds(int stage, int room, const float* me)
{
	switch (stage) {
	case 9:                              // 0x5994f0, room 0x1f: steps in the hallway west of James
		if (room == 0x1f && !p_flag(552) && me[2] < 17000.0f) {
			static const float at[3] = { 60000.0f, 0.0f, 11350.0f };
			sfx_play_at(0x9c51, 1.0f, at);
			p_set(552);
		}
		break;
	case 11:                             // 0x5974d0
		if (room == 0x28 && !p_flag(547) && me[0] < s_thr) {
			float a = frand() * 0.7853982f + 1.5707964f;   // somewhere round James, 2500 away
			float at[3] = { me[0] + sinf(a) * 2500.0f, me[1], me[2] + cosf(a) * 2500.0f };
			sfx_play_at(0x9c70, 1.0f, at);
			p_set(547);
		} else if (room == 0x26) {
			if (!s_armed && me[2] > -6500.0f)
				s_armed = true;
			else if (s_armed && me[2] < -6800.0f && !p_flag(553) && !p_flag(114)) {
				static const float at[3] = { 100807.1f, -500.0f, -6053.485f };   // 0x8e27f4
				sfx_play_at(0x9c6c, 1.0f, at);
				p_set(553);
			}
		}
		break;
	case 15:                             // 0x591f20, room 0xa: the voice through the wall
		if (room == 0xa && !p_flag(161)) {
			demo_voice_free("sdmc:/3ds/sh23ds", "voice_591f20");   // 0x49fe30: 60136, 0x8ddbbc
			p_set(161);
		}
		break;
	case 28:                             // 0x587c40, room 0x5c
		if (room == 0x5c && !p_flag(551) && me[0] > -19600.0f) {
			static const float at[3] = { -22000.0f, -500.0f, -18900.0f };   // 0x8d7664
			sfx_play_at(0x4982, 1.0f, at);
			p_set(551);
		}
		break;
	case 31:                             // 0x585bb0, room 0x73: a sound now and then past a spot
		if (room == 0x73 && p_flag(648) && !p_flag(649) && me[2] > s_thr) {
			if (frand() > 0.4f) {
				static const float at[3] = { -138700.0f, -50.0f, -21000.0f };   // 0x8d6424
				sfx_play_at(0x427d, 1.0f, at);
				p_set(649);
			} else {
				p_clear(648);
			}
		}
		break;
	case 39:                             // 0x57db00, room 0xa8
		if (room == 0xa8 && me[0] > -15455.0f) {
			p_set(2070);
			if (!p_flag(549) && !p_flag(384)) {   // unheard, and done, with an enemy in play
				float at[3] = { me[0] + frand() * 1500.0f, me[1], me[2] - frand() * 1500.0f };
				if (!enemy_within(me[0], me[2], 1e9f))
					sfx_play_at(0x9cfe, 1.0f, at);
				p_set(549);
			}
		}
		break;
	case 55:                             // 0x572ce0: the present (model 0x752, after 721) is in James' room
		{
			bool here = p_flag(721) && room == bgm_room_id(ev_glb_crd(), -18827.5f, 20410.0f);
			ev_flag_set(729, here);
		}
		break;
	}
}

// ---------------------------------------------------------------- room functions

// The characters the room functions place (CharaWorkCreate 0x48fcc0, then the kind's motion setter;
// npc.c). Each faces pi (the rotation (0, pi, 0) they pass, 0x40490fdb).
static void room_npcs(int stage, int room)
{
	static const float pi = 3.1415927f;
	switch (stage) {
	case 4:
		// 0x59fd30: Angela at the graves until the stage is left for good (512), before the mirror
		// scene (36) by the grave she kneels at (0x8ea24c, motion 0xf3d), after it at 0x8ea26c (0xf3e)
		if (!p_flag(512)) {
			static const float a[3] = { 2430.61646f, 2636.63135f, -1708.84473f }, b[3] = { 781.121277f, 2505.67407f, -394.283203f };
			if (p_flag(36))
				npc_place(0x107, 0xf3e, b, pi);
			else
				npc_place(0x107, 0xf3d, a, pi);
		}
		break;
	case 6:
		// 0x59d120: Eddie in Wood Side's room 0x1e (motion 0x12c1, 0x8e6614) once 85 is set, until 88
		if (room == 0x1e && !p_flag(88) && p_flag(85)) {
			static const float e[3] = { 19376.4316f, 357.80011f, 101908.867f };
			npc_place(0x108, 0x12c1, e, pi);
		}
		break;
	case 14:
		// 0x593d70: Laura (motion 0xb55, 0x8e1048) until 150, unless 510, with the letter she reads
		// (0x408, 0x8e1068, motion 0x282b)
		if (!p_flag(510) && !p_flag(150)) {
			static const float l[3] = { 21431.5254f, 639.424255f, 49436.8984f };
			npc_place(0x104, 0xb55, l, pi);
			static const float letter[3] = { 21570.7109f, 600.974976f, 49437.6016f };
			npc_place(0x408, 0x282b, letter, 0.0f);
		}
		// 0x594e10: once Laura has gone (150) and until Maria joins (152), the stage's first frame runs
		// EvProgMariaMeetingStandby, so she waits in the park after a load too. (0x593fa0 would put a
		// missing 0x106 back at 0x1d86630, which nothing writes.)
		if (p_flag(150) && !p_flag(152))
			prog_maria_standby();
		break;
	case 15:
		// 0x591dd0: Eddie in room 0xb (motion 0x12c2, 0x8dd8f4) once 159 is set, until 251, and
		// the pizza (0x42e, 0x8dd934, motion 0x282d). The table and the ball (0x431, 0x42f) are in the
		// stage's own list (stagemdl.c)
		if (room == 0xb && p_flag(159) && !p_flag(251)) {
			static const float e[3] = { 15148.0098f, 167.173523f, 17269.3691f };
			npc_place(0x108, 0x12c2, e, pi);
			static const float pizza[3] = { 15094.127f, -441.493835f, 17609.9648f };
			npc_place(0x42e, 0x282d, pizza, pi);
		}
		break;
	case 20:
		// 0x58ef90: Maria lying in the day room S3's bed (0x8db2cc, motion 0xd49)
		if (room == 0x41) {
			static const float m[3] = { 99742.5625f, 203.282562f, 58623.1211f };
			npc_place(0x106, 0xd49, m, pi);
		}
		break;
	case 34:
		// 0x582bd0: Maria behind the bars in room 0x89 (motion 0xd4b, 0x8d43a8), 327 until 368
		if (room == 0x89 && p_flag(327) && !p_flag(368)) {
			static const float m[3] = { 19558.5098f, 161.695007f, 21320.5f };
			npc_place(0x106, 0xd4b, m, pi);
		}
		break;
	case 37:
		// 0x57f480: Eddie lying in room 0x90 after the fight (378; motion 0x12c3, 0x8cfd0c) and his
		// gun (0x42a, 0x8cfd2c)
		if (room == 0x90 && p_flag(378)) {
			static const float e[3] = { 140814.766f, 424.165009f, -100284.82f };
			npc_place(0x108, 0x12c3, e, pi);
			static const float gun[3] = { 140490.766f, -7.185046f, -100389.664f };
			npc_place(0x42a, 0, gun, 0.0f);
		}
		break;
	case 48: case 50: case 51:
		// 0x440350, 0x43f500, 0x574c80: Mary at the window (motion 0xffb, 0x7b4024) until 505
		if (!p_flag(505)) {
			static const float m[3] = { 56532.3242f, -15972.3398f, 57998.4766f };
			npc_place(0x109, 0xffb, m, pi);
		}
		break;
	case 49:
		// 0x4410d0: Mary on the bed (motion 0xffc, 0x7b4c34) until 505
		if (!p_flag(505)) {
			static const float m[3] = { 59175.082f, -15822.8672f, 59013.1367f };
			npc_place(0x109, 0xffc, m, pi);
		}
		break;
	}
}

static void room_enter(int stage, int room)
{
	weather_clear();                    // 0x401480; the room's own rain begins below and in prog_stagesnd_enter
	if (stage >= 48 && stage <= 51 && !p_flag(505))
		weather_rain(64, RAIN_HEAVY);   // 0x440350, 0x4410d0, 0x43f500, 0x574c80
	room_npcs(stage, room);
	s_armed = false;
	if (s_after_load_sfx) {             // the PC's keep sounds belong to the room that started them
		sfx_stop(s_after_load_sfx);
		s_after_load_sfx = 0;
	}
	keep_clear();
	prog_hotel_room_enter(stage, room);
	if (stage == 22 && room == 0x4c)    // 0x58bf90
		s_h22_t = frand() * 8.0f + 2.0f;
	switch (stage) {
	case 7:
		// 0x59bc50, the stage's sound_call_after_load (Stage_Data +0x3c): room 208 (0x18) once
		// "What was that!?" has played (69) starts sound 16000 at 0.3 by the clock (0x8e5a9c) and
		// sets 70, which takes Pyramid Head from behind the bars (Enemy_List condition 0x180,
		// 0x48f5b0) and lets the hallway's 0x1c0 enemies back in. 0x59bca0 then sets the sound's
		// volume by where James stands in the room (prog_stagefn_tick).
		if (room == 0x18 && p_flag(69)) {
			static const float at[3] = { -58082.375f, -356.5f, 19011.39f };
			s_after_load_sfx = 16000;
			sfx_play_at(16000, 0.3f, at);
			p_set(70);
		}
		break;
	case 11:
		if (room == 0x28)                // 0x5974a0
			s_thr = 21200.0f - frand() * 1200.0f;
		break;
	case 15:                             // 0x591dd0: everywhere but room 9
		if (room != 9)
			p_set(530);
		break;
	case 31:                             // 0x585b70
		if (room == 0x73) {
			s_thr = frand() * 800.0f - 20000.0f;
			if (frand() > 0.3f) {
				p_clear(648);
				p_clear(649);
			}
		}
		break;
	case 41:                             // 0x57a410: one time in four
		if (room == 0x9f && (p_rand() & 3) == 0)
			p_set(541);
		break;
	case 16:
		// 0x591340: back at Heaven's Night after Maria's second wait at the bowling alley (163)
		// Laura has gone: 164 keeps the "Laura can't go" scene (stage 14 event 35) from coming
		if (p_flag(163))
			p_set(164);
		break;
	case 20:
		// 0x58ef90: the day room S3 (0x41). Maria lies down there: she stops following (15), the
		// PC places her in the bed (character 0x106); 188 is set, and once she has rested (186)
		// every visit sets 629, which counts for the Maria ending
		if (room == 0x41) {
			if (p_flag(15))
				p_clear(15);
			p_set(188);
			if (p_flag(186))
				p_set(629);
		}
		break;
	case 34:
		labyrinth_room(room);
		break;
	case 35:
		// 0x5814f0: room 0x79 before the Abstract Daddy (332): Angela's scream plays again (633)
		if (room == 0x79 && !p_flag(332))
			p_clear(633);
		break;
	case 36:
		// 0x5803c0. The gallows room (0x8c): the pulled ropes (355..360) hang 155.5 lower
		if (room == 0x8c)
			for (int i = 0; i < 6; i++)
				stagemdl_lift(0x41c, i, p_flag(355 + i) ? 155.5f : 0.0f);
		// The corpses' room (0x8b) after a rope that was not the innocent man's (343..348 all clear):
		// each pulled rope's flag goes, 365 lets the four Lying Figures into the manacles' room (0x86;
		// Enemy_List condition 0x280, 0x48f5b0), and the dead among them (ids 205..208, 0x1f7d9f8 &=
		// 0xfffe1fff) are back
		if (room == 0x8b) {
			bool innocent = false, pulled = false;
			for (int i = 343; i <= 348; i++)
				innocent |= p_flag(i);
			for (int i = 355; i <= 360 && !innocent; i++)
				if (p_flag(i))
					p_clear(i), pulled = true;
			if (pulled) {
				u8 dead[ENEMY_KILLED_BYTES];
				enemy_killed_get(dead);
				for (int i = 205; i <= 208; i++)
					dead[i >> 3] &= (u8)~(1 << (i & 7));
				enemy_killed_set(dead);
				p_set(365);
			}
		}
		// The room with the manacles (0x86): the rack stays up once the key has turned them (367)
		if (room == 0x86)
			stagemdl_lift(0x43a, 0, p_flag(367) ? -1000.0f : 0.0f);
		break;
	case 56:
		// 0x571a30: leaving the candle's light (710) for another room puts it out, and the attic
		// room (0xc7) stops a voice still speaking (0x49fe30 with nothing)
		if (room == 0xc7)
			demo_voice_free_stop();
		if (p_flag(710))
			p_clear(710);
		break;
	default:
		break;
	}
	prog_stagesnd_enter(stage, room);
}

// ---------------------------------------------------------------- per-frame functions

// Stage 30 (0x587780): at the bottom of the well (room 0x62) the soft part of the wall has 250
// points (the room function 0x587690 sets them); every blow of James' that strikes the room
// (0x544fd0) takes its ap from them, a handgun or shotgun shot a fiftieth and a rifle shot a tenth
// of it, and at 0 flag 267 lets EvProgBreakWellWall run. The PC does not look at where in the room
// the blow lands.
static float s_well_wall = 250.0f;

static void well_wall_tick(int room)
{
	if (p_flag(268) || p_flag(267)) {
		s_well_wall = 250.0f;
		return;
	}
	int weapon;
	float ap = combat_wall_hit(&weapon);
	if (ap <= 0.0f || room != 0x62)
		return;
	ap *= weapon == 4 || weapon == 6 ? 0.02f : weapon == 8 ? 0.1f : 1.0f;
	s_well_wall -= ap;
	if (s_well_wall <= 0.0f)
		p_set(267);                     // FLAGW_256 |= 0x800
}

// Stage 34 (0x582ee0 with the model code 0x5832f6): the lift in the labyrinth's first room. Once
// James has stepped onto it (flag 312, an enter event in ps66) the gate closes (450 units at a
// speed rising by 800 a second to 1000), two seconds later the ride starts (313) and goes down
// 45600 units, speeding up by 6 units a frame each second to 500 a second plus a random 0..300
// (600 at full speed) and slowing the same way near the bottom; at the bottom flag 314 opens the
// way out and the save point, and with the prison map the labyrinth map's flag 29 is set too. The
// PC moves the room's maps (0x582f30 through 0x47d710: ps67..ps69, the prison room above, the shaft
// and the labyrinth room below, by the ride's y), and so does the port (room_set_offset).
//
// Its sounds (0x582f30): 0x4653 at the gate (0x8d4408) as it starts to close, with the ride's
// sound 0x4654 begun unheard; that one's level is the lift's speed over its full speed x 0.8
// every frame (0x516640; the Enhanced Edition's LabyrinthElevatorVolumeFix drops the 0.8, not
// taken here) and it is stopped at the bottom, where 0x4656 sounds at the floor (0x8d4418) and
// the camera shakes for half a second (0x51cc70 with 3; 1 while the lift goes faster than a third
// of its full speed); 0x4655 at the gate as it opens again. The sample of 0x4654 is 4.5 seconds
// long and does not loop, on the PC either.
static const float LIFT_GATE_AT[3] = { -19050.0f, -600.0f, -100000.0f };    // 0x8d4408
static const float LIFT_FLOOR_AT[3] = { -20000.0f, 0.0f, -100000.0f };      // 0x8d4418
static void lift_tick(float dt)
{
	if (p_flag(653))                    // came in with the lift down (0x582bd0)
		return;
	if (p_flag(314)) {
		// 0x582f41: at the bottom, 2 s later the gate goes up again (accelerating 800 a second to
		// 1000) and lets James out (315) once it is 292.5 open, until 450
		s_lift_y = -45600.0f;
		if (s_lift_arr_t == 0.0f) {
			sfx_play_at(0x4656, 1.0f, LIFT_FLOOR_AT);
			vcSetCamNoise(3);
		}
		s_lift_arr_t += dt;
		if (s_lift_arr_t > 0.5f)
			vcSetCamNoise(0);
		if (s_lift_arr_t > 2.0f && s_lift_open < 450.0f) {
			if (s_lift_open == 0.0f)
				sfx_play_at(0x4655, 1.0f, LIFT_GATE_AT);
			s_lift_ov = s_lift_ov + dt * 800.0f > 1000.0f ? 1000.0f : s_lift_ov + dt * 800.0f;
			s_lift_open = fminf(450.0f, s_lift_open + dt * s_lift_ov);
			if (s_lift_open >= 292.5f)
				p_set(315);             // FLAGW_288 |= 0x8000000
		}
		return;
	}
	if (!p_flag(312)) {
		s_lift_gate = 450.0f, s_lift_gv = s_lift_t = s_lift_y = s_lift_step = s_lift_accel_end = 0.0f;
		s_lift_arr_t = s_lift_open = s_lift_ov = 0.0f;
		return;
	}
	if (s_lift_gate == 450.0f) {
		sfx_play_at(0x4653, 1.0f, LIFT_GATE_AT);
		sfx_play(0x4654, 0.0f, 0.0f);   // 0x5151d0 (0x4654, 0, 0)
	}
	sfx_set_volume(0x4654, s_lift_step / (dt * 500.0f) * 0.8f);
	if (!p_flag(313)) {
		if (s_lift_gate > 0.0f) {
			s_lift_gv = s_lift_gv + dt * 800.0f > 1000.0f ? 1000.0f : s_lift_gv + dt * 800.0f;
			s_lift_gate -= dt * s_lift_gv;
			if (s_lift_gate < 0.0f)
				s_lift_gate = 0.0f;
		} else if ((s_lift_t += dt) >= 2.0f) {
			p_set(313);                 // FLAGW_288 |= 0x2000000
		}
		return;
	}
	// 0x5834ec: the step per frame (in units per frame at the frame time dt)
	float jitter = (float)(p_rand() % (s_lift_step >= 500.0f * dt ? 600 : 300)) * dt;
	s_lift_y -= jitter + s_lift_step;
	if (-45600.0f - s_lift_accel_end < s_lift_y)
		s_lift_step += dt * 6.0f;
	else
		s_lift_step -= dt * 6.0f;
	if (s_lift_step >= 500.0f * dt) {
		s_lift_step = 500.0f * dt;
		if (s_lift_accel_end == 0.0f)
			s_lift_accel_end = s_lift_y;
	}
	if (s_lift_step < 0.0f)
		s_lift_step = 0.0f;
	if (s_lift_step > dt * 500.0f * 0.33333334f)    // 0x6315e4
		vcSetCamNoise(1);
	if (s_lift_y <= -45600.0f) {
		s_lift_y = -45600.0f;
		p_set(314);                     // 0x583345: FLAGW_288 |= 0x4000000
		if (p_flag(28))
			p_set(29);
		sfx_stop(0x4654);
	}
}

// Stage 44 (0x5769b0): in the corridor before the last door (room 0xba) Mary's voice starts after
// 3.5 seconds (0x49fe30 with voice 60120 and its subtitle table 0x8cb100; flag 623); once it has
// played for 2400 frames (80 seconds, 0x49fe70) flag 624 counts for the In Water and Leave
// endings. Both only advance while James stays in the corridor. The voice plays while he walks
// (demo_voice_free, pack/demo/voice_5769b0.voc with its 26 subtitles).
static float s_hall_t, s_hall_voice;

static void hall_voice_tick(int room, float dt)
{
	if (room != 0xba)
		return;
	if (!p_flag(623)) {
		s_hall_t += dt;
		if (s_hall_t > 3.5f) {
			p_set(623);                 // FLAGW_608 |= 0x8000
			s_hall_voice = 0.0f;
			bool on = demo_voice_free("sdmc:/3ds/sh23ds", "voice_5769b0");   // 0x49fe30: 60120, table 0x8cb100
			if (playtest_active())
				playtest_log("corridor voice %s", on ? "started" : "could not start");
		}
		return;
	}
	if (p_flag(624))
		return;
	s_hall_voice += dt;
	if (s_hall_voice * 30.0f > 2400.0f)
		p_set(624);                     // FLAGW_608 |= 0x10000
}

// 0x5847f0, the south prison's per-frame function: the bars of the Oppressor's cell, shut by the
// tablet (288), open again 20 s after James first tries them (289, event 25); each later try (290,
// event 26) brings it 10 s closer (timer 0x1d86250).
static float s_bars_t;
static void prison_bars_tick(float dt)
{
	if (!p_flag(288) || !p_flag(289))
		return;
	s_bars_t += dt;
	if (p_flag(290)) {
		p_clear(290);
		s_bars_t += 10.0f;
	}
	if (s_bars_t > 20.0f) {
		p_clear(288);
		s_bars_t = 0.0f;
	}
}

// The endings' last stairwell (stages 48..51; 0x440ad0 with 0x440470 for Leave, 0x441ac0 /
// 0x4411f0, 0x43fc80 / 0x43f620 and 0x575450 / 0x574da0 for the others, each with its own copy of
// the same data). The stairs are model 0x517 (lsi), put up by the room loader (stagemdl.txt). Once
// James climbs above y -11200 (503) its lower flights fall away, and above -16000 outside the
// landing at x 61400..62700, z 55000..56250 (504) the upper ones: each frame the falling bones'
// places drop by t * t * 1000 more, t the seconds since (0x9355a8 / 0x9355a4; frames of the PC's
// 30). The walls (0x5228e0) close the gaps the flights leave (0x7b3830 with 503, 0x7b3b50 with
// 504) and the roof edge after Mary's fall (0x7b3bf0 with 507). Each is one-sided, its ends in the
// order that puts its front where col_wall_side is >= 0 (n = (p2 - p1) x (p1 - p0) of the plane,
// as for every wall: collide.h). The list at 0x7b3830 ends after one plane: the four planes stored
// after it (0x7b38d0, 0x7b3970, 0x7b3a10, 0x7b3ab0) are referenced by nothing in the exe.
typedef struct { float x0, z0, x1, z1, top, bottom; } EndWall;
static const EndWall s_end_walls_503[1] = { { 60800.0f, 62250.0f, 60800.0f, 62850.0f, -10150.0f, -8750.0f } };
static const EndWall s_end_walls_504[1] = { { 61700.0f, 55120.0f, 61701.0f, 56080.0f, -16502.6f, -16000.0f } };
static const EndWall s_end_walls_507[3] = {
	{ 57526.0f, 58449.5f, 56395.0f, 58450.0f, -16300.0f, -16000.0f },
	{ 56395.0f, 57226.0f, 57591.0f, 57292.5f, -16300.0f, -16000.0f },
	{ 57591.0f, 57292.5f, 57526.0f, 58449.5f, -16300.0f, -16000.0f },
};
static float s_fall_t[2], s_fall_y[2];

static void end_walls(const EndWall* w, int n)
{
	for (int i = 0; i < n; i++)
		col_extra_wall(w[i].x0, w[i].z0, w[i].x1, w[i].z1, w[i].top, w[i].bottom, true);
}

static void end_stairs_tick(const float* me, float dt)
{
	if (p_flag(507))
		end_walls(s_end_walls_507, 3);
	if (p_flag(503))
		end_walls(s_end_walls_503, 1);
	if (p_flag(504))
		end_walls(s_end_walls_504, 1);
	static const int bones[2][4] = { { 0x12, 0x13, 0x32, 0x33 }, { 0x1e, 0x1f, 0x3e, 0x3f } };
	for (int g = 0; g < 2; g++) {
		if (p_flag(503 + g)) {
			s_fall_t[g] += dt;
			s_fall_y[g] += s_fall_t[g] * s_fall_t[g] * 1000.0f * dt * 30.0f;   // _DAT_006388a8
		}
		for (int k = 0; k < 4; k++)
			stagemdl_bone_move(0x517, bones[g][k], 0.0f, s_fall_y[g], 0.0f);
	}
	if (me[1] < -11200.0f)                                   // _DAT_006388a4
		p_set(503);
	if (me[1] < -16000.0f && (me[0] < 61400.0f || me[0] > 62700.0f || me[2] > 56250.0f || me[2] < 55000.0f))
		p_set(504);
	if (!p_flag(503))
		s_fall_t[0] = s_fall_t[1] = s_fall_y[0] = s_fall_y[1] = 0.0f;
}

// A save loaded: the PC loads the stage again, so its stage and room functions run again
void prog_stagefn_reload(void)
{
	s_room_stage = -1;
	npc_clear();
	keep_clear();
	sfx_stop(0x2716);
	s_siren22 = 0.0f;
	vcSetCamNoise(0);
	screenfx_reset();
	weather_clear();
}

// A scene's frame. The PC's per-frame stage function runs whatever plays; several only switch map
// parts by scene number then (stage 45's 0x575f30 shows part 0x37, the bed and the room around it,
// while scene 0x56 plays). The port's scene branch used to skip all of it, so those parts stayed
// hidden. The walls, sounds and room code wait for play, as before.
void prog_stagefn_scene_tick(int stage, float dt)
{
	float pos[3], yaw;
	p_player(pos, &yaw);
	const int room = bgm_room_id(ev_glb_crd(), pos[0], pos[2]);
	screenfx_tick(stage, room, dt);        // the stage's PostDraw (screenfx.c)
	weather_tick(dt);
	if (dt > 0.0f) {
		stageparts_tick(stage, room, dt);
		npc_tick(dt);
		prog_stagesnd_scene(stage, dt);
	}
}

void prog_stagefn_tick(int stage, float dt)
{
	float pos[3], yaw;
	p_player(pos, &yaw);
	int room = bgm_room_id(ev_glb_crd(), pos[0], pos[2]);
	if (stage != s_room_stage) {
		s_room_stage = -2;
		stage_init(stage);
	}
	if (stage != s_room_stage || room != s_room) {
		s_room_stage = stage;
		s_room = room;
		s_hall_t = 0.0f;                // 0x576960: the corridor's timer starts again on entering
		room_enter(stage, room);
	}
	screenfx_tick(stage, room, dt);     // the stage's PostDraw (screenfx.c)
	weather_tick(dt);
	col_extra_clear();
	stagewalls_tick(stage, room, pos);  // the walls the PC adds with clAddDynamicWall (stagewalls.c)
	if (dt <= 0.0f)
		return;
	stagefog_tick(dt);
	frame_sounds(stage, room, pos);
	stageparts_tick(stage, room, dt);   // the map part switches (stageparts.c)
	for (int i = 0; i < 4; i++)
		if (s_keep[i].id)
			s_keep[i].t += dt;
	npc_tick(dt);
	prog_hotel_lift_tick(stage, room);
	prog_stagesnd_tick(stage, room, pos, yaw, dt);
	switch (stage) {
	case 12:
		// 0x596660, the stairwell (room 0x21): the siren EvProgApartBossSiren began comes up over
		// 2.2 seconds (0x73f6dc) and stops when EvProgApartBossEnd is over (148, with 149 so it
		// is done once); that program's sound 0x3e95 comes up over half a second, and from 4.5
		// seconds goes down by two thirds a second: when it is out, flag 526 takes the stage's
		// music back to its calm page (0x596810)
		if (room == 0x21) {
			if (p_flag(148) && !p_flag(149)) {
				p_set(149);             // FLAGW_128 |= 0x200000
				prog_keep_stop(0x2716);
			}
			float t = prog_keep_time(0x2716);
			if (t >= 0.0f)
				prog_keep_level(0x2716, !p_flag(148) ? t * 0.45454544f : 1.0f - t * 0.29411763f);
			t = prog_keep_time(0x3e95);
			if (t >= 0.0f) {
				float v = t < 4.5f ? t + t : 1.0f - (t - 4.5f) * 0.6666667f;
				prog_keep_level(0x3e95, v);
				if (v < 0.0f)
					p_set(526);         // FLAGW_512 |= 0x4000
			}
		}
		break;
	case 22: hospital22_tick(room, pos, dt); break;
	case 7:
		// 0x59bca0, room 208: the clock's ticking (16000) by where it is heard from (0x515390) x 0.4,
		// and less by James' x past -59750 while his z is over 21300 (0x5169a0 sets the level)
		if (room == 0x18) {
			static const float at[3] = { -58082.375f, -356.5f, 19011.39f };   // 0x8e5a9c
			float v = sfx_distance_level(at);
			if (pos[0] > -59750.0f && pos[2] > 21300.0f)
				v *= 1.0f - (pos[0] + 59750.0f) * 0.00025f;
			if (v < 0.0f)
				sfx_stop(16000);                // as 0x5169a0 does with a level under 0
			else
				sfx_set_volume(16000, v * 0.4f);
		}
		break;
	case 30: well_wall_tick(room); break;
	case 34:
		// 0x583a0d: the fan (model 0x523) turns half a turn a second
		s_fan = fmodf(s_fan + dt * 3.1415927f, 6.2831855f);
		stagemdl_turn(0x523, 0.0f, s_fan, 0.0f);
		// 0x583960: by room
		if (room == 0x78) {
			// the lift's gate behind James while it moves (0x8d3938: two planes), and the ride
			if (p_flag(312) && !p_flag(315)) {
				stagewalls_add(0x8d3938);
			}
			lift_tick(dt);
			// 0x582f30: the maps around the cage go up past it as it rides down (0x47d710), at the
			// bottom (flag 314) and on entering (0x582bd0) they stay at -45600. While it rides they
			// also shake, by a whole -3..2 units in x and z each frame (0x1d861f4 and 0x1d861fc), and
			// stay where the last frame of the ride left them
			if (p_flag(313) && !p_flag(314)) {
				s_lift_sx = (float)(p_rand() % 6 - 3);
				s_lift_sz = (float)(p_rand() % 6 - 3);
			}
			for (u32 id = 0xb0043; id <= 0xb0045; id++)
				room_set_offset(id, s_lift_sx, s_lift_y, s_lift_sz);
			// 0x5831aa: the lift's two gate leaves (model 0x530, bones 0 and 1) apart by the opening
			// (450 open), and while they are not wide open each shaken on every axis by up to
			// half of 1.8 (0x6e2be0) x the lift's speed over its full speed
			float g = !p_flag(312) ? 450.0f : !p_flag(314) ? s_lift_gate : s_lift_open;
			float k = g != 450.0f ? s_lift_step * 1.8f / (dt * 500.0f) : 0.0f;
			stagemdl_bone_move(0x530, 0, (frand() - 0.5f) * k, (frand() - 0.5f) * k, -g + (frand() - 0.5f) * k);
			stagemdl_bone_move(0x530, 1, (frand() - 0.5f) * k, (frand() - 0.5f) * k, g + (frand() - 0.5f) * k);
		} else if (room == 0x84 && !p_flag(330)) {
			// the wire across the way until the cutter takes it (0x8d3de8)
			stagewalls_add(0x8d3de8);
		} else if (room == 0x89) {
			cell_maria_tick();
		} else if (room == 0x87) {
			cube_room_collision();
		}
		break;
	case 32: prison_bars_tick(dt); break;
	case 44: hall_voice_tick(room, dt); break;
	case 48: case 49: case 50: case 51: end_stairs_tick(pos, dt); break;
	default: break;
	}
}
