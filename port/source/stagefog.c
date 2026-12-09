// The fog and clip parts of the stages' PreDraw functions (see stagefog.h). Each function below is
// the PC's, branch by branch, with the light overrides (0x47b6c0, 0x47ad10, the ambient writes) left
// out. The PC's demo number is 0 when no scene runs (FUN_0049fe20), its timer gCutsceneTimer.
#include "stagefog.h"
#include "fog.h"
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
// Leave ending's road (demo 0x5a) has its own fog (0x8ea540..0x8ea560); otherwise 0x5a0480 at its
// base. When 0x48c9d0 (the stage state test Ghidra calls RadioNoise) gives 2 the PC passes the
// distance from a point (0x483840) instead of 10000; the port does not have that state.
static void stage4(Out* o, int demo)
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
	forest_fog(o, 10000.0f, 500.0f);
}

void stagefog_event_forest(float dist, float add)
{
	s_forest_req = true;
	s_forest_dist = dist, s_forest_add = add;
}

// ---------------------------------------------------------------- stage 5

// 0x59ec80: demo 5 widens the fog over its first 115 frames; demos 6..8 open it while the camera is
// short of z 50000 and x 48000; otherwise the default 5500 / 3000 / 7500, which flag 251 (the
// town at night) leaves alone. Not ported: 0x48c9d0 == 3, where the fog closes in on the point at
// 0x8e9ad8 by the camera's distance.
static void stage5(Out* o, int demo, float timer, const float cam[3], bool flag251)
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
	} else if (flag251)
		return;
	fog_end(o, 5500.0f);
	fog_start(o, 3000.0f);
	clip_far(o, 7500.0f);
}

// ---------------------------------------------------------------- stage 14, the town's west side

// 0x595170's fog part: the town's own fog (0x8e11bc..0x8e11c8) and the default far clip. Its
// light and colour fade by the time since nightfall is not ported.
static void town_base(Out* o)
{
	fog_end(o, 5525.0f);
	fog_start(o, 1675.0f);
	fac_end(o, 23.0f);
	fac_start(o, 240.0f);
	clip_far(o, 7500.0f);
}

// 0x5954b0's scene branches. Not ported: the play branch (the fog start by James' height on the
// stairs and 0x595170's fades; the room record stays outside scenes) and demo 0x15, 0x5945d0, which
// steps its fog by the scene's camera cuts. Demo 0x17's factor at end is a value set elsewhere
// (0x1d86658); 0x595170's 23 stays.
static void stage14(Out* o, int demo, float timer)
{
	switch (demo) {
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
		town_base(o);
		fac_start(o, 255.0f);     // 0x8e129c
		fog_end(o, 7000.0f);
		fog_start(o, 2500.0f);
		return;
	case 0x18:
	case 0x1c:
		town_base(o);
		return;
	case 0x1b:
		town_base(o);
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

// ----------------------------------------------------------------

void stagefog_record(const RoomEnv* rec)
{
	s_rec = *rec;
	s_have_rec = true;
}

bool stagefog_frame(RoomEnv* e, int stage, int demo, float timer, const float cam[3], bool flag251)
{
	Out o = { e, false };
	int d = demo < 0 ? 0 : demo;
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
	if (s_forest_req) {
		s_forest_req = false;
		forest_fog(&o, s_forest_dist, s_forest_add);
	}
	switch (stage) {
	case 3: stage3(&o, d); break;
	case 4: stage4(&o, d); break;
	case 5: stage5(&o, d, timer, cam, flag251); break;
	case 14: stage14(&o, d, timer); break;
	case 27: stage27(&o, d); break;
	case 37: stage37(&o, d); break;
	case 38: stage38(&o, d, timer); break;
	}
	return o.changed;
}
