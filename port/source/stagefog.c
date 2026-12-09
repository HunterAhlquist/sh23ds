// The fog and clip parts of the stages' PreDraw functions (see stagefog.h). Each function below is
// the PC's, branch by branch, with the light overrides (0x47b6c0, 0x47ad10, the ambient writes) left
// out. The PC's demo number is 0 when no scene runs (FUN_0049fe20), its timer gCutsceneTimer.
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
// 0x595170 unless at night (flag 251). Demo 0x17's factor at end is a value set elsewhere
// (0x1d86658); 0x595170's 23 stays.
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
			return;
		}
		if (!ev_flag(251))
			town_base(o, t);
		return;
	case 0x15:
		if (in->cam[0] <= 12000.0f && j[0] <= 12000.0f)        // 0x721cdc
			town_cuts(o, timer);
		return;
	case 0x16:   // 0x594750, table 0x8e12a0..0x8e12bc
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
		fac_start(o, 255.0f);     // 0x8e129c
		fog_end(o, 7000.0f);
		fog_start(o, 2500.0f);
		return;
	case 0x18:
	case 0x1c:
		town_base(o, t);
		return;
	case 0x1b:
		town_base(o, t);
		clip_far(o, 10000.0f);
		if (timer >= 64.0f) {     // 0x69f374
			fac_end(o, 80.0f);
			fac_start(o, 255.0f);
		}
		return;
	case 0x20:
		fog_end(o, 7000.0f);
		fog_start(o, 2000.0f);
		return;
	case 0x5c:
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

// 0x596890 (not a function in Ghidra): in map 0x9000a the near plane at 50 (0x596ab4); its other
// branches are lights only.
static void stage12(Out* o)
{
	if (o->e->map_id == 0x9000a)
		clip_near(o, 50.0f);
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

// ----------------------------------------------------------------

void stagefog_record(const RoomEnv* rec)
{
	s_rec = *rec;
	s_have_rec = true;
}

bool stagefog_frame(RoomEnv* e, const StageFogIn* in)
{
	Out o = { e, false };
	int d = in->demo < 0 ? 0 : in->demo, stage = in->stage;
	float timer = in->timer;
	const float* cam = in->cam;
	bool flag251 = ev_flag(251);
	// A scene that ends leaves its values on the PC until the next write. Where the port does not
	// have a stage's play branch, the record comes back instead (and the stages that do write in
	// play overwrite it below).
	if (d != s_last_demo && d == 0 && s_last_demo > 0 && s_have_rec) {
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
	}
	s_last_demo = d;
	night_town(&o, in, d);           // the frame setup's, ahead of the stage's PreDraw
	if (s_forest_req) {
		s_forest_req = false;
		forest_fog(&o, s_forest_dist, s_forest_add);
	}
	switch (stage) {
	case 3: stage3(&o, d); break;
	case 4: stage4(&o, d, in); break;
	case 5: stage5(&o, d, timer, cam, flag251, in); break;
	case 12: stage12(&o); break;
	case 16: stage16(&o, in); break;
	case 14: stage14(&o, d, timer, in); break;
	case 27: stage27(&o, d); break;
	case 37: stage37(&o, d); break;
	case 38: stage38(&o, d, timer); break;
	case 51: stage51(&o, d, timer); break;
	}
	return o.changed;
}
