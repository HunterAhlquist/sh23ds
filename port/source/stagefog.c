// The fog, clip and light parts of the stages' PreDraw functions (see stagefog.h). Each function
// below is the PC's, branch by branch. The PC's demo number is 0 when no scene runs (FUN_0049fe20),
// its timer gCutsceneTimer.
#include "stagefog.h"
#include "fog.h"
#include "events.h"
#include "bgm.h"
#include "prog.h"
#include "demo.h"
#include <math.h>
#include <string.h>

static RoomEnv s_rec;            // the room record as loaded (fog, clip, colours)
static bool s_have_rec;
static int s_last_demo = -2;
static bool s_forest_req;        // stagefog_event_forest this frame
static float s_forest_dist, s_forest_add;
static struct { bool on; float dir[3], col[3]; } s_event_light[3];
static int s_lights;             // the lights replaced this frame, bit n
static float s_swing_t;          // time not yet stepped by stage 47's lights

// What a PreDraw function writes; the fields mirror the PC globals.
typedef struct {
	RoomEnv* e;
	bool changed;
} Out;

static void set(Out* o, float* field, float v)
{
	if (*field != v) {
		*field = v;
		o->changed = true;
	}
}
static void fog_end(Out* o, float v) { set(o, &o->e->fog_end, v); }        // 0x47cc10 -> 0x945830
static void fog_start(Out* o, float v) { set(o, &o->e->fog_start, v); }    // 0x47cc20 -> 0x945834
static void fac_end(Out* o, float v) { set(o, &o->e->fog_far_f, v); }      // 0x47cc30 -> 0x945838
static void fac_start(Out* o, float v) { set(o, &o->e->fog_near_f, v); }   // 0x47cc40 -> 0x94583c
static void clip_far(Out* o, float v) { set(o, &o->e->clip_far, v); }      // 0x945558
static void clip_near(Out* o, float v) { set(o, &o->e->clip_near, v); }    // 0x94554c

// 0x47cbf0 (fog colour, 0x945820) and 0x47cc00 (clear colour, 0x945850), here always the same RGB,
// and 0x4879c0, the fog particle layer's colour (MoveFogCol).
static void fog_colours(Out* o, u32 fog_rgb, u32 particles)
{
	for (int i = 0; i < 3; i++) {
		float c = (float)(fog_rgb >> (i * 8) & 0xff);
		set(o, &o->e->fog_rgb[i], c);
		set(o, &o->e->clear_rgb[i], c);
	}
	fog_set_color(particles & 0xff, particles >> 8 & 0xff, particles >> 16 & 0xff, particles >> 24);
}

// 0x47b6c0(dir, col, n): the map's light n (1 or 2) for this frame, dir the way it travels. A dark room
// has the flashlight in light 0's place and lights 1 and 2 in the first two slots (0x47a8d0). With n 0
// the PC stores a light that 0x47b3c0 never takes up (the count 0x945920 stays 0), so those calls are
// left out. The characters take the same light over their own parallel n, at its full colour (0x47adf0).
static void light(Out* o, const float dir[3], const float col[3], int n)
{
	int i = o->e->dark ? n - 1 : n;
	for (int k = 0; k < 3; k++) {
		o->e->ldir[i][k] = dir[k];
		o->e->lcol[i][k] = col[k] * 0.25f;     // 0x47a7b0: x 4 x 2^(8 - 12), as the records' colours
	}
	s_lights |= 1 << n;
	chrlight_set_parallel(n, dir, col);
}

// The ambient terms, record values: 0x945650, 0x945670, 0x945680, 0x945660.
static void ambient(Out* o, float amb, float bamb, float bcol, float vamb)
{
	for (int k = 0; k < 3; k++)
		o->e->amb[k] = amb, o->e->bamb[k] = bamb, o->e->bcol[k] = bcol, o->e->vamb[k] = vamb;
}

static void unit(float v[3])
{
	float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 0.0f)
		v[0] /= l, v[1] /= l, v[2] /= l;
}

// A direction that turns after the camera's view, a step a frame of the PC's 30 (0x50a7d0, and copies of
// it in the stages): 0.1 over 2 + the cosine between the two (0x69e7c8, 0x63158c), a thirtieth of a
// radian when they are close. The labyrinth's copies add 1 to y each time as well, which holds theirs
// within three degrees of straight down.
static int s_steps;              // of the PC's frames since the last one here
static float s_step_t;
static void follow(float v[3], const float now[3], float down)
{
	for (int n = 0; n < s_steps; n++) {
		float c[3] = { now[1] * v[2] - now[2] * v[1], now[2] * v[0] - now[0] * v[2], now[0] * v[1] - now[1] * v[0] };
		float cosine = v[0] * now[0] + v[1] * now[1] + v[2] * now[2], f = 0.1f / (cosine + 2.0f);
		float sine = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
		if (down == 0.0f && cosine > 0.0f && sine < f) {
			memcpy(v, now, 3 * sizeof(float));   // there (the PC's keeps stepping to and fro)
			continue;
		}
		unit(c);
		float to[3] = { v[1] * c[2] - v[2] * c[1], v[2] * c[0] - v[0] * c[2], v[0] * c[1] - v[1] * c[0] };
		for (int i = 0; i < 3; i++)
			v[i] += to[i] * f;
		v[1] += down;
		unit(v);
	}
}
static float s_view[3] = { 1.0f, 0.0f, 0.0f };   // 0x8a2c00: the grey light of dark rooms has it
const float* stagefog_view(void) { return s_view; }

static ChrSpot s_spot;           // 0x9459e0..0x945a1c
static bool s_spot_on;           // 0x945938
const ChrSpot* stagefog_spot(void) { return s_spot_on ? &s_spot : NULL; }
static void spot(const ChrSpot* s)       // 0x47b040
{
	s_spot = *s;
	s_spot_on = true;
	chrlight_set_spot(s);
}

// The town's light by day: the one before Maria joins, and the one 300 seconds on.
static const float DAY_DIR[3] = { 0.2509f, 0.239f, 0.939f }, DAY_COL[3] = { 0.45f, 0.45f, 0.4f };     // 0x8e11ec, 0x8e11fc
static const float DUSK_DIR[3] = { -0.738f, 0.559f, 0.3762f }, DUSK_COL[3] = { 0.8f, 0.4f, 0.35f };   // 0x8e11cc, 0x8e11dc

// 0x595170 and 0x5914a0 (the same with its own copy of the table, 0x8dd548..0x8dd5b0): the ambient
// and light 1, t seconds after Maria joined
static void town_light(Out* o, float t)
{
	static const float to[3] = { 0.6f, 0.55f, 0.5f };       // 0x8e127c
	float f = t * (1.0f / 300.0f), dir[3], col[3];
	for (int i = 0; i < 3; i++) {
		o->e->amb[i] = 0.65f - (to[i] - 0.65f) * (f - 1.0f);
		dir[i] = (DUSK_DIR[i] - DAY_DIR[i]) * f + DAY_DIR[i];
		col[i] = (DUSK_COL[i] - DAY_COL[i]) * f + DAY_COL[i];
	}
	unit(dir);
	light(o, dir, col, 1);
}

// 0x48c9d0 (event.c; Ghidra's "RadioNoise" is a wrong name): the stage state that the town's and
// the forest's PreDraw functions branch on, from Stage_Data.glb_crd, James' position, the PC room
// id (FUN_00495220, the port's bgm_room_id) and story flags (flag n is bit n of the block at
// 0x1f7d5e0).
static int stage_state(const StageFogIn* in)
{
	int glb = in->glb;
	if (glb == 6 && !ev_flag(32))
		return 1;
	if (glb == 1 && !ev_flag(36) && in->james[0] > -20000.0f && in->james[2] > -20000.0f)   // 0x6a91d8
		return 2;
	if (glb == 2 && !ev_flag(43))
		return 3;
	bool f69 = ev_flag(69);
	if (f69 && !ev_flag(70))
		return 4;
	if (f69 && bgm_room_id(glb, in->james[0], in->james[2]) == 0x18)
		return 5;
	bool no150 = !ev_flag(150);
	if (glb == 3 && no150)
		return 6;
	if (!no150 && !ev_flag(152))
		return 7;
	if (glb == 3) {
		if (ev_flag(152) && !ev_flag(157))
			return 8;
		if (ev_flag(162) && !ev_flag(163))
			return 9;
	}
	if (ev_flag(379) && !ev_flag(380))
		return 10;
	return 0;
}

// 0x47cc50, from 0x476ff0's frame setup (0x47d050) after the room record: in a dark room of the
// town (map group 2 or 3, 0x47def0) at night (flag 251) and outside scenes, the fog starts from
// 3000 to 6500 as James stands 2000 to 6500 in front of the camera (0x80640c..0x806414).
static void night_town(Out* o, const StageFogIn* in, int demo)
{
	int g = o->e->map_id >> 16;
	if (!in->dark || !(g == 2 || g == 3) || !ev_flag(251) || demo != 0)
		return;
	float z = in->james_depth;
	z = z < 2000.0f ? 2000.0f : z > 6500.0f ? 6500.0f : z;
	fog_start(o, (z - 2000.0f) * (6500.0f - 3000.0f) / (6500.0f - 2000.0f) + 3000.0f);
}

// ---------------------------------------------------------------- stage 3, the observation deck

// 0x5a1590: the Maria ending's last scene (demo 0x5d, 0x8ea8c0..0x8ea8d4). The PC also calls
// 0x47ce80 when the colour's alpha byte is 0xff; it is 0 here.
static void stage3(Out* o, int demo)
{
	if (demo != 0x5d)
		return;
	fog_colours(o, 0x00827878, 0x80808080);   // 0x8ea8c8, 0x8ea8cc
	fac_start(o, 255.0f);                     // 0x8ea8d0
	fac_end(o, 100.0f);                       // 0x8ea8d4
	clip_far(o, 53000.0f);                    // 0x8ea8c0
	clip_near(o, 5000.0f);                    // 0x8ea8c4
	fog_end(o, 53000.0f);
	static const float dir[3] = { -0.513f, 0.814f, -0.2723f }, col[3] = { 1.25f, 1.25f, 1.25f };   // 0x8ea8a0
	light(o, dir, col, 1);
}

// ---------------------------------------------------------------- stage 4, the forest and the graves

// 0x5a0480: from the base fog (5500, 3000, factors 20 / 235, far 7500) towards the table at
// 0x8ea4e0 as dist falls from 10000 to 0; add goes on the far clip.
static void forest_fog(Out* o, float dist, float add)
{
	if (dist > 10000.0f)
		dist = 10000.0f;
	float k = (dist - 10000.0f) * 1e-4f;
	fog_end(o, 5500.0f - (17635.0f - 5500.0f) * k);
	fog_start(o, 3000.0f - (10000.0f - 3000.0f) * k);
	fac_end(o, 20.0f - (21.0f - 20.0f) * k);
	fac_start(o, 235.0f - (234.0f - 235.0f) * k);
	clip_far(o, 7500.0f - (18000.0f - 7500.0f) * k + add);
	static const float dir[3] = { -0.93f, 0.116f, -0.349f }, col[3] = { 0.25f, 0.2f, 0.2f };       // 0x8ea510
	if (!(s_lights & 2))                      // 0x47ade0(1)
		light(o, dir, col, 1);
}

// 0x5a05a0 (not a function in Ghidra; read from the disassembly): nothing in demos 3 and 4 (the
// graveyard scene's fog is EvProgAngelaInGrave's, stagefog_event_forest); the
// Leave ending's road (demo 0x5a) has its own fog (0x8ea540..0x8ea560); otherwise 0x5a0480(10000,
// 2000), and in stage state 2 (the forest path before flag 36) the camera's distance from the
// origin on x and z (0x483840 of the camera and a zero vector) in place of 10000.
static void stage4(Out* o, int demo, const StageFogIn* in)
{
	if (demo == 3 || demo == 4)
		return;
	if (demo == 0x5a) {
		fog_end(o, 29000.0f);
		fog_start(o, 3800.0f);
		clip_far(o, 30000.0f);
		fog_colours(o, 0x005a5d69, 0xc8657585);   // 0x8ea54c, 0x8ea550
		static const float dir[3] = { -0.46f, 0.478f, 0.748f }, col[3] = { 1.85f, 1.2f, 0.95f };   // 0x8ea530, 0x8ea564
		static const float amb[3] = { 1.0f, 0.9f, 0.8f };                                          // 0x8ea554
		memcpy(o->e->amb, amb, sizeof amb);
		light(o, dir, col, 1);
		return;
	}
	if (stage_state(in) == 2) {
		forest_fog(o, sqrtf(in->cam[0] * in->cam[0] + in->cam[2] * in->cam[2]), 2000.0f);
		return;
	}
	forest_fog(o, 10000.0f, 2000.0f);
}

void stagefog_event_forest(float dist, float add)
{
	s_forest_req = true;
	s_forest_dist = dist, s_forest_add = add;
}

// ---------------------------------------------------------------- stage 5

// 0x59ec80: demo 5 widens the fog over its first 115 frames; demos 6..8 open it while the camera is
// short of z 50000 and x 48000; in stage state 3 (0x48c9d0) the fog closes in on the point at
// 0x8e9ad8 by the camera's distance, far clip 8100; otherwise the default 5500 / 3000 / 7500, which
// flag 251 (the town at night) leaves alone.
static void stage5(Out* o, int demo, float timer, const float cam[3], bool flag251, const StageFogIn* in)
{
	static const float dir[3] = { -0.9484f, 0.1168f, 0.2948f }, col[3] = { 0.45f, 0.45f, 0.4f };   // 0x8e9ae8
	if (!flag251)
		light(o, dir, col, 1);
	if (demo == 5) {
		float t = timer <= 115.0f ? timer : 115.0f;
		fog_end(o, t * 12.173913f + 5500.0f);      // 0x749df8, 0x749df4
		fog_start(o, t * 4.347826f + 3000.0f);     // 0x749df0, 0x6a6db0
		return;
	}
	if (demo >= 6 && demo <= 8) {
		if (cam[2] < 50000.0f && cam[0] <= 48000.0f) {
			fog_end(o, 6500.0f);
			fog_start(o, 6000.0f);
			clip_far(o, 12000.0f);
			return;
		}
	} else {
		if (stage_state(in) == 3) {
			float dx = cam[0] - 1750.0f, dy = cam[1] + 1378.0f, dz = cam[2] + 38222.0f;   // 0x8e9ad8
			float d = sqrtf(dx * dx + dy * dy + dz * dz);
			if (d > 3500.0f)                                  // 0x6bb33c
				d = 3500.0f;
			clip_far(o, 8100.0f);
			fog_end(o, 6900.0f - d * 0.4f);                   // 0x749dfc, 0x69db44
			fog_start(o, 3500.0f - d * 0.14285715f);          // 0x6315f0
			return;
		}
		if (flag251)
			return;
	}
	fog_end(o, 5500.0f);
	fog_start(o, 3000.0f);
	clip_far(o, 7500.0f);
}

// ---------------------------------------------------------------- stage 14, the town's west side

// 0x595170: the town's own fog (0x8e11bc..0x8e11c8), far clip 7500, and with the part f of the
// 300 s after Maria joined (t / 300) the fog colour from grey 125 towards 89.6 / 76.8 / 64
// (0x8e126c..0x8e1274) and the particles from 128 towards 133 / 117 / 101 / 154 (0x8e125c..). The
// light direction and colour it fades with f are not ported.
static void town_base(Out* o, float t)
{
	fog_end(o, 5525.0f);
	fog_start(o, 1675.0f);
	fac_end(o, 23.0f);
	fac_start(o, 240.0f);
	clip_far(o, 7500.0f);
	town_light(o, t);
	float f = t * (1.0f / 300.0f);                          // 0x6a78f8
	static const float part[4] = { 133.0f, 117.0f, 101.0f, 154.0f }, fog[3] = { 89.6f, 76.8f, 64.0f };
	int p[4];
	for (int i = 0; i < 4; i++)
		p[i] = (int)((part[i] - 128.0f) * f + 128.0f);     // 0x56e3b0 truncates
	fog_set_color(p[0], p[1], p[2], p[3]);
	for (int i = 0; i < 3; i++) {
		float c = (float)(int)((fog[i] - 125.0f) * f + 125.0f);
		set(o, &o->e->fog_rgb[i], c);
		set(o, &o->e->clear_rgb[i], c);
	}
}

// 0x5945d0, demo 0x15 (Maria's meeting, EvProgMariaMeeting 0x5928e0):
// counts the scene's camera cuts (bit 0 of 0x1f7d3a4) and steps the fog by them, the count held at
// 1 before frame 294 (0x73c764) and raised to 2 from it; the factor at end 0 (table 0x8e12a0).
static int s_cut_count, s_cuts_seen;
static void town_cuts(Out* o, float timer)
{
	int cuts = demo_cuts();
	for (; s_cuts_seen < cuts; s_cuts_seen++) {
		s_cut_count++;
		if (timer >= 294.0f) {
			if (s_cut_count < 2)
				s_cut_count = 2;
		} else if (s_cut_count > 1)
			s_cut_count = 1;
	}
	fac_end(o, 0.0f);
	switch (s_cut_count) {
	case 0:
	case 1: fog_end(o, 10000.0f); fog_start(o, 3000.0f); clip_far(o, 10000.0f); break;
	case 2: fog_end(o, 15000.0f); fog_start(o, 3000.0f); clip_far(o, 15000.0f); break;
	case 3: fog_end(o, 17000.0f); fog_start(o, 1000.0f); clip_far(o, 17000.0f); break;
	default: fog_end(o, 12000.0f); fog_start(o, 2000.0f); clip_far(o, 17000.0f); break;   // 13000 - 1000
	}
}

// 0x5954b0. t: the time since Maria joined for 0x595170's fade: 300 with flag 162 or past 300 s,
// the time itself once flag 152 is set, else 0 (0 too before she joins). Outside scenes, on the
// stairs north of the park (James at x 21000..25000, z 40000..45500, flag 150 not set) the fog
// opens as he climbs (0x73c78c..0x73c794, end towards 6000, start towards 3500); elsewhere
// 0x595170 unless at night (flag 251). Demo 0x17's factor at end is read from
// 0x1d86658, which nothing in the exe writes: 0.
static void stage14(Out* o, int demo, float timer, const StageFogIn* in)
{
	float t = 0.0f, met = prog_maria_met_time();
	if (met > 0.0001f) {
		float d = prog_game_time() - met;
		if (ev_flag(162) || d > 300.0f)
			t = 300.0f;
		else if (ev_flag(152))
			t = d;
	}
	if (demo != 0x15)
		s_cut_count = 0, s_cuts_seen = 0;
	const float* j = in->james;
	switch (demo) {
	case 0:
		if (j[0] >= 21000.0f && j[0] < 25000.0f && !ev_flag(150)) {
			if (j[2] >= 40000.0f && j[2] < 45500.0f) {
				float k = (j[2] - 40000.0f) * (1.0f / 5500.0f);   // 0x73c788
				fog_end(o, (6000.0f - 5525.0f) * k + 5525.0f);
				fog_start(o, (3500.0f - 1675.0f) * k + 1675.0f);
			}
			light(o, DAY_DIR, DAY_COL, 1);
			return;
		}
		if (!ev_flag(251))
			town_base(o, t);
		return;
	case 0x14:
		return;
	case 0x15:
		if (in->cam[0] <= 12000.0f && j[0] <= 12000.0f) {      // 0x721cdc
			town_cuts(o, timer);
			light(o, DAY_DIR, DAY_COL, 1);
		}
		return;
	case 0x16:   // 0x594750, table 0x8e12a0..0x8e12bc
		light(o, DAY_DIR, DAY_COL, 1);
		fac_end(o, 0.0f);
		clip_far(o, 17000.0f);
		if (timer >= 968.0f && timer < 1463.0f) {
			fog_end(o, 10000.0f);
			fog_start(o, 1250.0f);
			return;
		}
		fog_end(o, timer >= 968.0f ? 15000.0f : 13000.0f - 1000.0f);
		fog_start(o, 2000.0f);
		return;
	case 0x17:
		town_base(o, t);
		fac_end(o, 0.0f);          // 0x1d86658: nothing writes it
		fac_start(o, 255.0f);     // 0x8e129c
		fog_end(o, 7000.0f);
		fog_start(o, 2500.0f);
		return;
	case 0x18: {
		static const float dir[3] = { -0.177f, 0.266f, 0.947f };   // 0x8e120c
		float f = t * (1.0f / 300.0f), col[3];
		town_base(o, t);
		for (int i = 0; i < 3; i++)       // 0x8e128c is 0.4 grey
			col[i] = (((DUSK_COL[i] - 0.001f) * f + 0.001f) - 0.4f) * f + 0.4f;
		light(o, dir, col, 2);
		return;
	}
	case 0x1c: {
		static const float dir[3] = { -0.935f, 0.35f, -0.0438f }, col[3] = { 0.5f, 0.2f, 0.2f };   // 0x8e123c
		town_base(o, t);
		light(o, dir, col, 2);
		light(o, DUSK_DIR, DUSK_COL, 1);
		return;
	}
	case 0x1b: {
		static const float dir[3] = { -0.505f, 0.168f, -0.846f }, col[3] = { 0.85f, 0.2f, 0.2f };  // 0x8e121c
		town_base(o, t);
		light(o, dir, col, 2);
		clip_far(o, 10000.0f);
		if (timer >= 64.0f) {     // 0x69f374
			fac_end(o, 80.0f);
			fac_start(o, 255.0f);
		}
		return;
	}
	case 0x20:
		fog_end(o, 7000.0f);
		fog_start(o, 2000.0f);
		light(o, DUSK_DIR, DUSK_COL, 1);
		return;
	default:
		light(o, DUSK_DIR, DUSK_COL, 1);
		return;
	case 0x5c:
		light(o, DAY_DIR, DAY_COL, 1);
		for (int i = 0; i < 3; i++)
			o->e->amb[i] = 0.65f;
		fog_end(o, 5525.0f);
		fog_start(o, 1675.0f);
		fac_end(o, 23.0f);
		fac_start(o, 240.0f);
		for (int i = 0; i < 3; i++) {
			set(o, &o->e->fog_rgb[i], 125.0f);
			set(o, &o->e->clear_rgb[i], 125.0f);
		}
		return;
	}
}

// ---------------------------------------------------------------- stage 12

// 0x596890 (not a function in Ghidra): in map 0x9000a the near plane at 50 (0x596ab4). In ap88, the
// stairwell where Pyramid Head comes down, light 1 is a grey one that turns after the camera's
// direction.
static void stage12(Out* o, int demo, const float now[3])
{
	static const float col[3] = { 0.3f, 0.3f, 0.3f };       // 0x8e1de8
	static float v[3] = { 0.0f, 0.0f, 1.0f };               // 0x8e1e38
	if (o->e->map_id == 0x9000a)
		clip_near(o, 50.0f);
	if (o->e->map_id != 0x90058 || demo == 0x13)
		return;
	follow(v, now, 0.0f);
	light(o, v, col, 1);
}

// ---------------------------------------------------------------- stage 7, the apartments' second floor

// 0x59c090: the last point light of two records comes and goes. The red one behind the bars
// (0x90032) is lit in stage state 4, Pyramid Head standing there, and map 0x9002a's only one from flag
// 69 on.
static void stage7(Out* o, const StageFogIn* in)
{
	if (o->e->map_id == 0x90032)
		chrlight_set_points(stage_state(in) == 4 ? 5 : 4);
	else if (o->e->map_id == 0x9002a)
		chrlight_set_points(ev_flag(69) ? 1 : 0);
}

// ---------------------------------------------------------------- the labyrinth's lit corners

// 0x5837c0 (map 0xb0059), 0x580930 (0xb0089) and 0x581990 (0xb005d, 0xb00ad, 0xb00b1 and 0xb00b5,
// outside scenes): a grey light from above on the characters alone, 0x47b6c0's number -2, while nothing
// has replaced light 1. Stages 34 to 36; the maps tell them apart.
static void labyrinth(Out* o, int demo, const float now[3])
{
	static const float col[3] = { 0.6f, 0.6f, 0.6f };       // 0x8d3e88, 0x8d1b30, 0x8d3260
	static float v[3] = { 1.0f, 0.0f, 0.0f };               // 0x8d3ec8, 0x8d1b70, 0x8d32a0
	int m = o->e->map_id;
	bool any = m == 0xb0059 || m == 0xb0089, play = m == 0xb005d || m == 0xb00ad || m == 0xb00b1 || m == 0xb00b5;
	if (!any && !(play && demo == 0))
		return;
	follow(v, now, 1.0f);
	if (!(s_lights & 2))                                    // 0x47ade0(1)
		chrlight_set_parallel(2, v, col);
}

// ---------------------------------------------------------------- stage 16, the town's east side

// 0x5914a0 (not a function in Ghidra): the town's fog (0x8dd538..0x8dd544, the far clip left as it
// is), and its colour from grey 125 towards 89.6 / 76.8 / 64 (0x8dd598..0x8dd5a0) over the 300 s
// after Maria joined (0x1f7d9dc): at once with flag 162, by the time in stage state 8 and up, not at
// all otherwise. The particle colour is fixed (0x8dd588..0x8dd594). Nothing at night (flag 251).
// The light direction and colour it fades with the same part are not ported.
static void stage16(Out* o, const StageFogIn* in)
{
	if (ev_flag(251))
		return;
	float t = 0.0f, met = prog_maria_met_time();
	if (met > 0.0001f) {                                   // 0x6bc09c
		float d = prog_game_time() - met;
		if (ev_flag(162) || d > 300.0f)
			t = 300.0f;
		else if (stage_state(in) >= 8)
			t = d;
	}
	fog_end(o, 5525.0f);
	fog_start(o, 1675.0f);
	fac_end(o, 23.0f);
	fac_start(o, 240.0f);
	town_light(o, t);
	float f = t * (1.0f / 300.0f);
	fog_set_color(133, 117, 101, 154);
	static const float to[3] = { 89.6f, 76.8f, 64.0f };
	for (int i = 0; i < 3; i++) {
		float c = (float)(int)((to[i] - 125.0f) * f + 125.0f);   // 0x56e3b0 truncates
		set(o, &o->e->fog_rgb[i], c);
		set(o, &o->e->clear_rgb[i], c);
	}
}

// ---------------------------------------------------------------- stage 27, the hospital passage

// 0x588130 (not a function in Ghidra): demos 0x30..0x32 put the near plane at 1; otherwise the
// record's far clip (field +0x94 through 0x47baa0, 7500 when 0) and near 100.
static void stage27(Out* o, int demo)
{
	if (demo >= 0x30 && demo <= 0x32) {
		clip_far(o, 7500.0f);
		clip_near(o, 1.0f);
		return;
	}
	clip_far(o, s_rec.clip_far != 0.0f ? s_rec.clip_far : 7500.0f);
	clip_near(o, 100.0f);
}

// ---------------------------------------------------------------- stage 37, Eddie's fight

// 0x57f5b0 (not a function in Ghidra): demo 0x48 near 10 (0x8d0164); 0x4a near 100, far 8500
// (0x8d0168); 0x4b only lights; otherwise near 100.
static void stage37(Out* o, int demo)
{
	if (demo == 0x48)
		clip_near(o, 10.0f);
	else if (demo == 0x4a) {
		clip_near(o, 100.0f);
		clip_far(o, 8500.0f);
	} else if (demo != 0x4b)
		clip_near(o, 100.0f);
}

// ---------------------------------------------------------------- stage 38, Toluca Lake

// 0x57e930 (not a function in Ghidra): the hotel from the boat (demo 0x4d) is seen at 20000, from
// frame 1350 (0x718e9c) at 35000 with the fog end 30000; the first boat scene (0x4c) keeps what was
// set; on the lake outside scenes far 7500 and fog end 5500; demo 0x61 50000 / 50000 and fog start
// 5000 (0x8cf848, 0x8cf844).
static void stage38(Out* o, int demo, float timer)
{
	if (demo == 0x4d) {
		if (timer < 1350.0f) {
			clip_far(o, 20000.0f);
			fog_end(o, 20000.0f);
		} else {
			clip_far(o, 35000.0f);
			fog_end(o, 30000.0f);
		}
	} else if (demo == 0x4c) {
	} else if (demo == 0) {
		clip_far(o, 7500.0f);
		fog_end(o, 5500.0f);
	} else if (demo == 0x61) {
		clip_far(o, 50000.0f);
		fog_end(o, 50000.0f);
		fog_start(o, 5000.0f);
	}
}

// ---------------------------------------------------------------- stage 51

// 0x5750a0, the stage's SpecDraw: in demo 0x60 past frame 1220 (0x7098b0) the near plane at 10
// (0x8c9824); after that, a near plane still at 10 goes back to 100.
static void stage51(Out* o, int demo, float timer)
{
	if (demo == 0x60 && timer > 1220.0f)
		clip_near(o, 10.0f);
	else if (o->e->clip_near == 10.0f)
		clip_near(o, 100.0f);
}

// ---------------------------------------------------------------- the hotel's last rooms and the end

// 0x5771a0. Map 0xd0025: the ambient terms either side of x -23000 (0x70fff0), 0x8cb25c and 0x8cb29c;
// the PC writes the room's record as well. Map 0xd0019: its point light only in scenes, but for 0x54;
// outside them 0x576fa0 hangs a lamp over the carpet. It steps the lamp's direction and colour on
// springs (0x8cb1ec, 0x8cb22c), but what it hands 0x47b040 are their rest values (0x8cb1dc, 0x8cb21c),
// so the light stands still. The PC has it at y -4000 with the falloff from 3000 to 6000; Enhanced
// Edition's RoomLightingFix (Patches/LightingPatch.cpp, zlib licence) puts it at -3000 and starts the
// falloff at -1000, as on the PS2.
static void stage44(Out* o, int demo, const float cam[3])
{
	if (o->e->map_id == 0xd0019)
		chrlight_set_points(demo == 0 || demo == 0x54 ? 0 : 1);
	if (o->e->map_id == 0xd0019 && demo == 0) {
		static const ChrSpot lamp = { { -20000.0f, -3000.0f, 20850.0f }, { 0.0f, 1.0f, 0.0f }, { 2.6f, 2.6f, 2.45f },
		                              -1000.0f, 6000.0f, 1.047197f };           // 0x8cb1bc..0x8cb1d4
		spot(&lamp);
	}
	if (o->e->map_id != 0xd0025)
		return;
	if (cam[0] > -23000.0f) {
		ambient(o, 0.45f, 6.45f, 5.4f, 0.675f);
	} else {
		static const float amb[3] = { 0.775f, 0.625f, 0.625f }, vamb[3] = { 4.925f, 4.0f, 4.0f };
		ambient(o, 0.0f, 0.045f, 22.4f, 0.0f);
		memcpy(o->e->amb, amb, sizeof amb);
		memcpy(o->e->vamb, vamb, sizeof vamb);
	}
}

// 0x575f80: light 2 in four of the burning hotel's maps, outside scenes (0x8ca774, 0x8ca764)
static void stage45(Out* o, int demo)
{
	static const float dir[3] = { 0.1f, 0.9f, 0.1f }, col[3] = { 0.4f, 0.4f, 0.4f };
	int m = o->e->map_id;
	if (demo == 0 && (m == 0xd0029 || m == 0xd002d || m == 0xd0031 || m == 0xd0039))
		light(o, dir, col, 2);
}

// 0x575840: lights 1 and 2 swing like fire light, each part of their directions on a spring of its own
// (tables 0x8c9bb0..0x8c9c40), a step a frame of the PC's 30.
static void stage47(Out* o)
{
	static const float rest[2][3] = { { -0.8f, 0.2f, 0.25f }, { 0.8f, -0.1f, 0.3f } };
	static const float k[2][3] = { { 70.0f, 40.5f, 70.0f }, { 85.0f, 90.0f, 40.0f } };
	static const float col[2][3] = { { 0.6f, 0.4f, 0.3f }, { 0.5f, 0.3f, 0.1f } };
	static float cur[2][3] = { { -0.6f, 0.35f, -0.1f }, { 0.55f, 0.4f, -0.05f } };
	static float was[2][3] = { { -0.6f, 0.35f, -0.1f }, { 0.55f, 0.4f, -0.05f } };
	for (; s_swing_t >= 1.0f / 30.0f; s_swing_t -= 1.0f / 30.0f)
		for (int l = 0; l < 2; l++)
			for (int i = 0; i < 3; i++) {
				float x = cur[l][i];
				cur[l][i] = x + x - was[l][i] - (x - rest[l][i]) * k[l][i] * (1.0f / 1800.0f);   // 0x70b058
				was[l][i] = x;
			}
	for (int l = 0; l < 2; l++) {
		float d[3] = { cur[l][0], cur[l][1], cur[l][2] };
		unit(d);
		light(o, d, col[l], l + 1);
	}
}

// The reflection light in scenes, which the characters' highlights follow: along the record's light 2
// (0x508a90), or where a stage sets it (0x47ad10): 0x581990 in scenes 0x43 and 0x44, and 0x440820,
// 0x441810, 0x43f9d0 and 0x5751a0 in Mary's scenes 0x58, 0x5b, 0x5e and 0x60. Not ported: scene 0x15's
// (0x5945d0), whose direction is only known at run time.
static void reflection(const RoomEnv* e, int demo, float t)
{
	static const float d43[3] = { -0.356458f, 0.958584f, 0.819963f }, d44[3] = { 0.886496f, 0.356616f, -0.3465f };   // 0x8d32c0, 0x8d32d0
	static const float mary[3] = { 1.0f, 0.0f, 0.0f };      // 0x7b4080, 0x7b4cb0, 0x7b3368, 0x8c9834
	const float* dir = e->ldir[2];
	if (demo == 0x43)
		dir = d43;
	else if (demo == 0x44 && t < 193.0f)
		dir = d44;
	else if ((demo == 0x58 || demo == 0x5b || demo == 0x5e || demo == 0x60) &&
	         ((t >= 30.0f && t <= 430.0f) || (t >= 432.0f && t <= 1084.0f) || (t >= 1133.0f && t <= 1645.0f) ||
	          (t >= 1707.0f && t <= 2048.0f)))
		dir = mary;
	chrlight_set_reflection(dir);
}

// 0x440820, 0x441810, 0x43f9d0 and 0x5751a0 (stages 48 to 51, the same numbers in each): while flag 510
// is clear, the stairs seen from above y -16000 (0x6388a0) and from below have ambient terms of their
// own, and below light 1 is out (its colour is never written: 0x935594) and light 2 shines down. The
// record's point light, at the foot of the stairs, is on only while they are seen from above.
static void last_stairs(Out* o, const float cam[3])
{
	static const float none[3] = { 0.0f, 0.0f, 0.0f }, side[3] = { 1.0f, 0.0f, 0.0f };             // 0x7b3388
	static const float down[3] = { 0.0178f, 0.9999f, 0.023f }, col[3] = { 1.7f, 1.7f, 1.7f };      // 0x7b3398
	if (ev_flag(510))
		return;
	chrlight_set_points(cam[1] <= -16000.0f ? 1 : 0);
	if (cam[1] <= -16000.0f) {
		ambient(o, 0.55f, 0.8f, 22.4f, 0.3571f);
		return;
	}
	ambient(o, 0.725f, 2.745f, 11.4f, 0.05f);
	light(o, side, none, 1);
	light(o, down, col, 2);
}

// ----------------------------------------------------------------

void stagefog_event_light(int n, const float dir[3], const float col[3])
{
	if (n < 1 || n > 2)
		return;
	s_event_light[n].on = true;
	memcpy(s_event_light[n].dir, dir, 12);
	memcpy(s_event_light[n].col, col, 12);
}

void stagefog_tick(float dt)
{
	s_swing_t += dt;
	if (s_swing_t > 0.5f)
		s_swing_t = 0.5f;
	s_step_t += dt;
	if (s_step_t > 0.5f)
		s_step_t = 0.5f;
}

int stagefog_lights(void) { return s_lights; }

void stagefog_record(const RoomEnv* rec)
{
	s_rec = *rec;
	s_have_rec = true;
}

static int s_chara_stage, s_chara_demo;  // this frame's, for stagefog_chara

void stagefog_chara(int map_id, const float pos[3], float amb[3], float (*col)[3], int n)
{
	float x = pos[0], z = pos[2];
	if (s_chara_stage == 5 && (s_chara_demo == 6 || s_chara_demo == 7) && z >= 49000.0f) {
		// 0x59eea0: 0.6 (0x8e9b3c) at 49000 to 0.01 (0x8e9b38) 4000 further on
		float k = (z - 49000.0f) * (0.01f - 0.6f) * 0.00025f + 0.6f;
		for (int i = 0; i < 3; i++)
			amb[i] *= k > 0.0f ? k : 0.0f;   // (the PC goes on below 0, which its shader clamps)
	}
	if (s_chara_stage == 11 && map_id == 0x90048 && x >= 18000.0f)
		for (int i = 0; i < n; i++)
			if (col[i][0] == 2.0f) {         // the window's, the only one of that colour in the record
				// 0x596b6c: 2 at 18000 to 0.1 at 22000, or at 20600 in the rooms beyond z -98500
				float v = z <= -98500.0f ? 0.1f - (x - 22000.0f) * 0.000475f
				                         : 0.1f - (x - 20600.0f) * 0.00073076924f;
				col[i][0] = col[i][1] = col[i][2] = v;
				break;
			}
}

bool stagefog_frame(RoomEnv* e, const StageFogIn* in)
{
	Out o = { e, false };
	int d = in->demo < 0 ? 0 : in->demo, stage = in->stage;
	s_chara_stage = stage, s_chara_demo = d;
	float timer = in->timer;
	const float* cam = in->cam;
	bool flag251 = ev_flag(251);
	// A scene that ends leaves its values on the PC until the next write. Where the port does not
	// have a stage's play branch, the record comes back instead (and the stages that do write in
	// play overwrite it below).
	bool scene_over = d != s_last_demo && d == 0 && s_last_demo > 0 && s_have_rec;
	if (scene_over) {
		fog_end(&o, s_rec.fog_end);
		fog_start(&o, s_rec.fog_start);
		fac_end(&o, s_rec.fog_far_f);
		fac_start(&o, s_rec.fog_near_f);
		clip_far(&o, s_rec.clip_far);
		clip_near(&o, s_rec.clip_near);
		for (int i = 0; i < 3; i++) {
			set(&o, &e->fog_rgb[i], s_rec.fog_rgb[i]);
			set(&o, &e->clear_rgb[i], s_rec.clear_rgb[i]);
		}
		if (s_rec.fogp[0] >= 0)
			fog_set_color(s_rec.fogp[0], s_rec.fogp[1], s_rec.fogp[2], s_rec.fogp[3]);
		memcpy(e->amb, s_rec.amb, sizeof e->amb), memcpy(e->bamb, s_rec.bamb, sizeof e->bamb);
		memcpy(e->bcol, s_rec.bcol, sizeof e->bcol), memcpy(e->vamb, s_rec.vamb, sizeof e->vamb);
	}
	s_last_demo = d;
	// 0x47abb0: the replaced lights last a frame, then the record's are back
	s_lights = 0;
	s_spot_on = false;
	if (s_have_rec) {
		memcpy(e->ldir, s_rec.ldir, sizeof e->ldir);
		memcpy(e->lcol, s_rec.lcol, sizeof e->lcol);
	}
	float now[3] = { in->view[0], in->view[1], in->view[2] };
	if (now[0] == 0.0f && now[1] == 0.0f && now[2] == 0.0f)
		for (int i = 0; i < 3; i++)
			now[i] = in->james[i] - cam[i];
	unit(now);
	static float s_scene_at;             // scenes have no stagefog_tick, their timer counts the frames
	if (d > 0 && timer > s_scene_at && timer - s_scene_at < 15.0f)
		s_step_t += (timer - s_scene_at) * (1.0f / 30.0f);
	s_scene_at = timer;
	s_steps = (int)(s_step_t * 30.0f);
	s_step_t -= s_steps * (1.0f / 30.0f);
	follow(s_view, now, 0.0f);
	chrlight_frame(e, s_view, ev_have_item(0x12) && !ev_flag(625));
	if (d > 0)
		reflection(e, d, timer);
	// DdsPlay (0x4a0560) sets the scene's before the stage's PreDraw: that one's win
	DemoLight dl[8];
	for (int i = 0, n = d > 0 ? demo_lights(dl, 8) : 0; i < n; i++) {
		if (dl[i].kind == DEMO_POINT) {
			chrlight_set_point(dl[i].n, dl[i].pos, dl[i].col, dl[i].start, dl[i].end);
		} else if (dl[i].kind == DEMO_SPOT) {
			ChrSpot s = { .start = dl[i].start, .end = dl[i].end, .cone = dl[i].cone };
			memcpy(s.pos, dl[i].pos, sizeof s.pos), memcpy(s.dir, dl[i].dir, sizeof s.dir);
			memcpy(s.col, dl[i].col, sizeof s.col);
			spot(&s);
		} else {
			light(&o, dl[i].dir, dl[i].col, dl[i].n);
		}
	}
	for (int n = 1; n < 3; n++)
		if (s_event_light[n].on) {
			s_event_light[n].on = false;
			light(&o, s_event_light[n].dir, s_event_light[n].col, n);
		}
	night_town(&o, in, d);           // the frame setup's, ahead of the stage's PreDraw
	if (s_forest_req) {
		s_forest_req = false;
		forest_fog(&o, s_forest_dist, s_forest_add);
	}
	switch (stage) {
	case 3: stage3(&o, d); break;
	case 4: stage4(&o, d, in); break;
	case 5: stage5(&o, d, timer, cam, flag251, in); break;
	case 7: stage7(&o, in); break;
	case 12: stage12(&o, d, now); break;
	case 16: stage16(&o, in); break;
	case 14: stage14(&o, d, timer, in); break;
	case 27: stage27(&o, d); break;
	case 34: case 35: case 36: labyrinth(&o, d, now); break;
	case 37: stage37(&o, d); break;
	case 38: stage38(&o, d, timer); break;
	case 44: stage44(&o, d, cam); break;
	case 45: stage45(&o, d); break;
	case 47: stage47(&o); break;
	case 48: case 49: case 50: last_stairs(&o, cam); break;
	case 51:
		stage51(&o, d, timer);
		last_stairs(&o, cam);
		break;
	}
	return o.changed;
}
