#include "roomfx.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <tex3ds.h>
#include "demo.h"
#include "events.h"
#include "sfx.h"
#include "stereo.h"

// The PC's Effect2 classes for the burning stairs and the lake (see roomfx.h), from the Director's
// Cut exe. Class numbers are indexes into the class list at 0x893798 ({prefix, main, suffix,
// disable}, 57 classes, 0x4ca720); an instance is posted with an ImpactQueue_Element (0x4ca780):
// the class, a place (Vector[0]), two floats (a life time, 0 for no end, and a growth time) and an
// int (the parameter row). Every class runs once a game frame at 30 frames a second and adds
// 1/30 s (0x6bc164) to its own timers, so the port steps them in 1/30 s ticks.
//
// The flames (classes 47, 48 and 49, 0x4df190 / 0x4de770 / 0x4ddd60, the PS2 beta's
// Effect2/hh_class_flame_0x.c with its Flame_Initialize_Parameter) and the smoke (class 52,
// 0x4db0d0) are particle sprites: each particle starts somewhere in a box round the place, rises
// (a gravity term against Y down) and drifts, grows in alpha over the first quarter of its life
// and fades over the rest while it shrinks, then starts again (0x4de980, 0x4dec70). They are
// camera-facing quads (the inverse view rotation, 0x4ca050) drawn with alpha blending, the
// texture's colour doubled (D3DTOP_MODULATE2X) and fog off (0x4ec920, 0x4ecad0). Classes 47 and 49
// are byte-for-byte copies with copied tables; 48 grows to full size over its growth time.

#define TICK         (1.0f / 30.0f)        // 0x6bc164
#define EPS          4.9999999e-6f         // 0x69db3c: the classes' "is zero" test
#define MAX_INST     48
#define MAX_PART     100                   // HH_Object_Flame_03.Particle[100]
#define MAX_QUADS    2048
#define MAX_VERTS    (MAX_QUADS * 6 + 4)

typedef struct { float x, y, z, u, v; u8 c[4]; s8 n[4]; } V;   // the world program's vertex

// Flame_Initialize_Parameter (0x5c bytes)
typedef struct {
	int n;                       // ParticleDraw_Num
	int flag[3];                 // which of the box's sides sets the radius the life is scaled by
	float conv, conv_sub;        // Convergence_Coff (sideways speed factor) and its change a tick
	float grav;                  // Gravity_Suppress_Coff (times -2450: the rise)
	float alpha, scale;          // Base_Alpha (128 = half, the vertex alpha), Base_Scale
	float base_time, rand_time;  // the life: base_time + rand_time nearer the box's centre
	int vel[3];                  // Verocity_0: start speeds -v/2..v/2
	int len[3];                  // Length_Max: the box
	float rgba[4];
} Param;

// 0x89d9c0 (class 47; 49's 0x89b180 and 48's 0x89c5a0 hold the same values), by Int_Value & 7
static const Param FLAME[8] = {
	{ 80, { 0, 0, 1 }, 1.0f, -0.03f, 0.18f, 80.0f, 190.0f, 0.4f, 1.8f, { 700, 100, 700 }, { 10, 250, 500 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 100, { 0, 0, 1 }, 1.0f, -0.035f, 0.3f, 90.0f, 210.0f, 0.4f, 1.8f, { 100, 100, 700 }, { 10, 350, 700 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 80, { 1, 0, 0 }, 1.0f, -0.03f, 0.18f, 80.0f, 190.0f, 0.4f, 1.8f, { 700, 100, 700 }, { 500, 250, 10 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 80, { 0, 1, 0 }, 1.0f, -0.03f, 0.2f, 100.0f, 170.0f, 0.4f, 1.8f, { 700, 100, 700 }, { 10, 600, 100 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 100, { 0, 1, 0 }, 1.0f, -0.03f, 0.2f, 80.0f, 180.0f, 0.4f, 2.0f, { 700, 100, 700 }, { 10, 700, 100 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 100, { 0, 1, 0 }, 1.0f, -0.03f, 0.25f, 90.0f, 190.0f, 0.4f, 2.0f, { 100, 100, 700 }, { 10, 600, 200 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 70, { 0, 0, 0 }, 1.0f, -0.03f, 0.15f, 128.0f, 120.0f, 0.4f, 1.8f, { 700, 100, 700 }, { 150, 200, 150 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
	{ 100, { 0, 0, 0 }, 1.0f, -0.03f, 0.3f, 100.0f, 200.0f, 0.4f, 1.8f, { 900, 300, 900 }, { 400, 300, 400 }, { 255.0f, 255.0f, 255.0f, 0.0f } },
};
// 0x8985b0 (class 52), by Int_Value & 3
static const Param SMOKE[4] = {
	{ 12, { 0, 0, 1 }, 1.0f, -0.01f, 0.09f, 90.0f, 600.0f, 1.5f, 1.8f, { 100, 100, 800 }, { 10, 250, 500 }, { 25.0f, 25.0f, 25.0f, 0.0f } },
	{ 12, { 1, 0, 0 }, 1.0f, -0.01f, 0.09f, 95.0f, 600.0f, 1.5f, 1.8f, { 800, 100, 100 }, { 500, 250, 10 }, { 20.0f, 20.0f, 20.0f, 0.0f } },
	{ 8, { 0, 1, 0 }, 1.0f, -0.03f, 0.1f, 80.0f, 600.0f, 0.4f, 1.8f, { 1000, 100, 1000 }, { 100, 150, 100 }, { 30.0f, 30.0f, 30.0f, 0.0f } },
	{ 12, { 0, 1, 0 }, 1.2f, -0.005f, 0.05f, 80.0f, 900.0f, 2.5f, 1.5f, { 500, 100, 500 }, { 100, 250, 100 }, { 30.0f, 30.0f, 30.0f, 0.0f } },
};

// The quads' corners (x right, y down on the screen): the flames' 0x89c880 stand on the particle,
// the smoke's 0x898060 are centred on it. Two triangles c0 c1 c3, c0 c3 c2 (0x4ded60).
static const float FLAME_CORNER[4][2] = { { -1, -2 }, { -1, 0 }, { 1, -2 }, { 1, 0 } };
static const float SMOKE_CORNER[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
// A sprite's four texture corners as the tables give them, by turn: 0 as drawn, 1 upside down,
// 2 mirrored across the diagonal, 3 turned half round. Values: which of (u0, u1) and (v0, v1).
static const u8 TURN[4][4][2] = {
	{ { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } }, { { 0, 1 }, { 0, 0 }, { 1, 1 }, { 1, 0 } },
	{ { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } }, { { 1, 1 }, { 0, 1 }, { 1, 0 }, { 0, 0 } },
};

typedef struct {
	float loc[3];                // Location
	float vel[3], grav;          // Verocity_0 (its w: the rise term, Gravity_Suppress_Coff * -2450)
	float rgba[4];
	float time, scale, conv, life;
	int kind;                    // Texture_Kind
	float d[3];                  // this tick's drift (0x4deb30), kept for the draw
} Part;

typedef struct {
	bool on, ready;              // ready: stepped once (the PC draws from the second frame)
	int cls, st, id;
	float timer;
	float pos[3];                // Vector[0]
	float f0, f1;                // Float_Value: life time (0: none), growth time (class 48)
	int i0;                      // Int_Value[0]: the parameter row
	float ratio;                 // class 48's growth, 0..1
	float scale, bright;         // class 56; 54 and 55: scale is when it last sprayed
	int phase;                   // class 56; 53: the keys it has passed
	Part part[MAX_PART];
} Inst;

// The director's rows (class 46): 0x89e130 is timed by the scene's frame (gCutsceneTimer), 0x89e808
// is posted when the scene is over. 19 dwords each: place, offset of the second instance, the two
// classes (0: none), start and end frame, the two floats, the two ints, then the row's state and
// the instances' handles.
typedef struct {
	float pos[3], off[3];
	int cls_a, cls_b;
	float start, end, f0, f1;
	int i_a, i_b;
} Row;

static const Row TIMED[23] = {
	{ { -100550.0f, -3600.0f, -74800.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 5, 2 },
	{ { -100550.0f, -3700.0f, -75600.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 1, 2 },
	{ { -100400.0f, 0.0f, -79400.0f }, { 0.0f, -700.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 7, 3 },
	{ { -100500.0f, -400.0f, -78700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 1617.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100500.0f, -400.0f, -78700.0f }, { 0.0f, -500.0f, 0.0f }, 49, 52, 1615.0f, 2489.0f, 0.0f, 0.0f, 0, 2 },
	{ { -100500.0f, -400.0f, -78700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 2488.0f, 10000.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100500.0f, -750.0f, -78450.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 1617.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100500.0f, -750.0f, -78450.0f }, { 0.0f, -500.0f, 0.0f }, 49, 52, 1615.0f, 2489.0f, 0.0f, 0.0f, 0, 2 },
	{ { -100500.0f, -750.0f, -78450.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 2488.0f, 10000.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100500.0f, -1200.0f, -78100.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 1617.0f, 0.0f, 0.0f, 4, 2 },
	{ { -100500.0f, -1200.0f, -77950.0f }, { 0.0f, -500.0f, 0.0f }, 49, 52, 1615.0f, 2489.0f, 0.0f, 0.0f, 4, 2 },
	{ { -100500.0f, -1200.0f, -78100.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 2488.0f, 10000.0f, 0.0f, 0.0f, 4, 2 },
	{ { -100500.0f, -2500.0f, -76800.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100550.0f, -2000.0f, -76400.0f }, { 100.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 4, 0 },
	{ { -99500.0f, -2800.0f, -76800.0f }, { 0.0f, -500.0f, 0.0f }, 47, 0, 0.0f, 10000.0f, 0.0f, 0.0f, 1, 0 },
	{ { -99500.0f, -2200.0f, -76100.0f }, { -250.0f, -500.0f, 0.0f }, 47, 0, 0.0f, 10000.0f, 0.0f, 0.0f, 5, 0 },
	{ { -99500.0f, -4000.0f, -74900.0f }, { 0.0f, -700.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 7, 3 },
	{ { -99800.0f, -2500.0f, -75700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 6, 2 },
	{ { -100200.0f, -4500.0f, -73700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 2, 1 },
	{ { -99750.0f, -5600.0f, -72600.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 10000.0f, 0.0f, 0.0f, 2, 1 },
	{ { -99500.0f, 0.0f, -78400.0f }, { 0.0f, -500.0f, 0.0f }, 48, 0, 0.0f, 10000.0f, 0.0f, 0.0f, 6, 2 },
	{ { -100300.0f, -910.0f, -77300.0f }, { 0.0f, -500.0f, 0.0f }, 48, 0, 4950.0f, 10000.0f, 0.0f, 3.5f, 6, 2 },
	{ { -99850.0f, -900.0f, -77300.0f }, { 0.0f, -500.0f, 0.0f }, 48, 0, 4950.0f, 10000.0f, 0.0f, 4.0f, 2, 2 },
};
static const Row FIXED[16] = {
	{ { -100550.0f, -3600.0f, -74800.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 5, 2 },
	{ { -100550.0f, -3700.0f, -75600.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 1, 2 },
	{ { -100500.0f, -400.0f, -78700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100500.0f, -750.0f, -78450.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100500.0f, -1200.0f, -78100.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 4, 2 },
	{ { -100500.0f, -2500.0f, -76800.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0 },
	{ { -100550.0f, -2000.0f, -76400.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 4, 2 },
	{ { -99500.0f, -2800.0f, -76800.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 1, 2 },
	{ { -99500.0f, -2200.0f, -76100.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 5, 2 },
	{ { -99500.0f, -4000.0f, -74900.0f }, { 0.0f, -700.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 7, 3 },
	{ { -99800.0f, -2500.0f, -75700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 6, 2 },
	{ { -100200.0f, -4500.0f, -73700.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 2, 1 },
	{ { -99750.0f, -5600.0f, -72600.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 2, 1 },
	{ { -99500.0f, 0.0f, -78400.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 6, 2 },
	{ { -100300.0f, -910.0f, -77300.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 6, 2 },
	{ { -99850.0f, -900.0f, -77300.0f }, { 0.0f, -500.0f, 0.0f }, 47, 52, 0.0f, 0.0f, 0.0f, 0.0f, 2, 1 },
};

// class 56 (0x4dbcd0): the line the boat crosses, from the near shore (0x8987d0) to the light
// (0x8987e0); the light is brightest (0x8987bc) between a tenth of the way (0x8987cc) and nine
// tenths (0x8987cc + 0x8987c8), fades in and out over the first and last tenth (0x8987c0), and
// grows from 1 to 4 times (0x8987c4) its quad (+-10, 0x898720) as the camera nears it.
static const float FLARE_FROM[3] = { -5426.0f, 1150.0f, -114753.0f };
static const float FLARE_AT[3] = { -12338.0f, 1150.0f, -19510.0f };

static RoomFxBindFn s_bind;
static C3D_Tex s_tex[3];                 // fire, smoke, flare
static bool s_tex_ok[3];
static V* s_verts[2];
static int s_buf, s_drawn;
static Inst s_inst[MAX_INST];
static int s_next_id = 1;
static int s_row_st[23], s_row_h[23][2], s_fix_st[16];
static float s_acc;
static int s_room = -1;
static bool s_reload = true;
static u32 s_seed = 1;

static void gunshot_tick(void);
static void drops_enter(int room);
static void drops_tick(int room);
static void splash_init(const char* pack_dir);
static void splash_enter(void);
static void splash_exit(void);
static void splash_tick(void);

// the MSVC rand() the PC calls (0x4483b0)
static int pc_rand(void)
{
	s_seed = s_seed * 214013u + 2531011u;
	return (int)(s_seed >> 16 & 0x7fff);
}

static bool is_zero(float v) { return v >= -EPS && v <= EPS; }

// ---------------------------------------------------------------- instances

static int post(int cls, const float pos[3], float f0, float f1, int i0)
{
	if (cls == 0)
		return 0;
	for (int i = 0; i < MAX_INST; i++) {
		Inst* in = &s_inst[i];
		if (in->on)
			continue;
		in->on = true;
		in->ready = false;
		in->cls = cls, in->st = 0, in->id = s_next_id++;
		in->timer = 0.0f;
		memcpy(in->pos, pos, sizeof in->pos);
		in->f0 = f0, in->f1 = f1, in->i0 = i0;
		in->ratio = 1.0f;
		return in->id;
	}
	return 0;
}

static void remove_id(int id)            // 0x4ca7c0
{
	for (int i = 0; i < MAX_INST; i++)
		if (s_inst[i].on && s_inst[i].id == id)
			s_inst[i].on = false;
}

static void remove_class(int cls)        // 0x4ca7a0
{
	for (int i = 0; i < MAX_INST; i++)
		if (s_inst[i].on && s_inst[i].cls == cls)
			s_inst[i].on = false;
}

// ---------------------------------------------------------------- particles

// 0x4de980 (flames) / 0x4da930 (smoke): a new start in the box, a speed, and a life that is longer
// near the box's centre
static void respawn(Part* p, const Param* t, bool smoke)
{
	float r = (float)(t->len[0] + t->len[2]) * 0.5f;
	if (t->flag[0]) r = (float)t->len[0];
	if (t->flag[1]) r = (float)t->len[1];
	if (t->flag[2]) r = (float)t->len[2];
	r *= r;
	for (int k = 0; k < 3; k++)
		p->loc[k] = (float)(pc_rand() % t->len[k] - (t->len[k] >> 1));
	for (int k = 0; k < 3; k++)
		p->vel[k] = (float)(pc_rand() % t->vel[k] - (t->vel[k] >> 1));
	p->grav = t->grav * -2450.0f;    // 0x6bc1b8
	memcpy(p->rgba, t->rgba, sizeof p->rgba);
	p->time = 0.0f;
	p->scale = t->scale;
	p->conv = t->conv;
	p->kind = smoke ? (int)((u32)pc_rand() % 19u) : (pc_rand() & 0x3f);
	float q = 1.0f;
	if (!is_zero(r)) {
		q = (p->loc[0] * p->loc[0] + p->loc[1] * p->loc[1] + p->loc[2] * p->loc[2]) / r;
		if (q > 1.0f)
			q = 1.0f;
	}
	p->life = (1.0f - q) * t->rand_time + t->base_time;
}

// 0x4deb30: the drift so far, sideways at the start speed times the convergence factor, up and
// down at the start speed plus the rise
static void drift(Part* p)
{
	p->d[0] = p->vel[0] * p->conv * p->time;
	p->d[1] = p->vel[1] * p->time + p->grav * p->time * p->time;
	p->d[2] = p->vel[2] * p->conv * p->time;
}

// 0x4dec70 (47 / 49, r = 1) and 0x4de220 (48, r its growth): one tick of a flame particle
static void flame_step(Part* p, const Param* t, float r)
{
	if (p->time > p->life) {
		respawn(p, t, false);
		p->life *= r;                // 0x4de220 only: a growing flame starts its particles closer in
		for (int k = 0; k < 3; k++)
			p->loc[k] *= r;
	}
	float q = p->life * 0.25f;
	float inv = is_zero(p->life) ? 4294967296.0f : 1.0f / p->life;
	float es = 1.0f - inv * p->time;
	float ea = q <= p->time ? 1.0f - (p->time - q) * inv * 1.3333334f : p->time / q;
	drift(p);
	if (p->conv > 0.0f)
		p->conv += t->conv_sub;
	p->time += TICK;
	p->rgba[3] = ea * t->alpha * r;
	p->scale = es * t->scale * r;
}

// 0x4dac20: the smoke grows and darkens over its life, then starts again
static void smoke_step(Part* p, const Param* t)
{
	if (p->time > p->life)
		respawn(p, t, true);
	float f = is_zero(p->life) ? 1.0f : p->time / p->life;
	drift(p);
	if (p->conv > 0.0f)
		p->conv += t->conv_sub;
	p->time += TICK;
	p->rgba[3] = f * t->alpha;
	p->scale = f * t->scale;
}

static const Param* params(const Inst* in)
{
	return in->cls == 52 ? &SMOKE[in->i0 & 3] : &FLAME[in->i0 & 7];
}

// ---------------------------------------------------------------- classes

// 0x4debe0 / 0x4de190 / 0x4dd7b0 (flames), 0x4dab90 (smoke): the particles start at random points
// of their lives
static void particles_init(Inst* in)
{
	bool smoke = in->cls == 52;
	in->i0 &= smoke ? 3 : 7;
	const Param* t = params(in);
	for (int i = 0; i < t->n && i < MAX_PART; i++) {
		Part* p = &in->part[i];
		respawn(p, t, smoke);
		p->time = (float)(pc_rand() % 100) * 0.01f * p->life;
	}
}

// 0x4df190 / 0x4ddd60 / 0x4de770 / 0x4db0d0: state 0 sets up, 1 lives until its life time, 2 has
// none, anything else frees the instance
static void particle_main(Inst* in)
{
	if (in->st == 0) {
		in->timer = 0.0f;
		particles_init(in);
		in->st = is_zero(in->f0) ? 2 : 1;
		return;
	}
	if (in->st == 1) {
		if (in->f0 < in->timer)
			in->st = 3;
	} else if (in->st != 2) {
		in->on = false;
		return;
	}
	if (in->cls == 48)               // 0x4de770: Float_Value[1] is the time to full size
		in->ratio = (in->f1 < in->timer || is_zero(in->f1)) ? 1.0f : in->timer / in->f1;
	const Param* t = params(in);
	for (int i = 0; i < t->n && i < MAX_PART; i++) {
		if (in->cls == 52)
			smoke_step(&in->part[i], t);
		else
			flame_step(&in->part[i], t, in->cls == 48 ? in->ratio : 1.0f);
	}
	in->ready = true;
	in->timer += TICK;
}

// 0x4e1340 (class 46, room 0xaa): waits for a scene (0x934d94 & 0x40, set by DramaDemoMain while
// one runs), then posts and removes the rows of 0x89e130 by gCutsceneTimer (0x1f7d3b8); once the
// scene is over it removes classes 47, 48, 49 and 52 and posts the rows of 0x89e808 for good.
static void stairs_main(Inst* in)
{
	if (in->st == 0) {               // 0x4e1300
		memset(s_row_st, 0, sizeof s_row_st);
		memset(s_fix_st, 0, sizeof s_fix_st);
		in->st = 1;
		return;
	}
	bool scene = demo_number() >= 0;
	if (in->st == 1) {
		if (!scene)
			return;
		in->st = 2;
	} else if (in->st != 2) {
		in->on = false;
		return;
	}
	float t = demo_timer();
	for (int i = 0; i < 23; i++) {
		const Row* r = &TIMED[i];
		if (s_row_st[i] == 0 && r->start <= t) {
			float at[3] = { r->pos[0] + r->off[0], r->pos[1] + r->off[1], r->pos[2] + r->off[2] };
			s_row_h[i][0] = post(r->cls_a, r->pos, r->f0, r->f1, r->i_a);
			s_row_h[i][1] = post(r->cls_b, at, r->f0, r->f1, r->i_b);
			s_row_st[i] = 1;
		} else if (s_row_st[i] == 1 && r->end < t) {
			remove_id(s_row_h[i][0]);
			remove_id(s_row_h[i][1]);
			s_row_st[i] = 2;
		}
	}
	if (scene)
		return;
	remove_class(47);
	remove_class(48);
	remove_class(49);
	remove_class(52);
	for (int i = 0; i < 16; i++) {
		const Row* r = &FIXED[i];
		if (s_fix_st[i] != 0)
			continue;
		float at[3] = { r->pos[0] + r->off[0], r->pos[1] + r->off[1], r->pos[2] + r->off[2] };
		post(r->cls_a, r->pos, r->f0, r->f1, r->i_a);
		post(r->cls_b, at, r->f0, r->f1, r->i_b);
		s_fix_st[i] = 2;
	}
	in->st = 3;
}

// 0x4dbcd0 (class 56, room 0x0e), the part that runs every frame: how far along the line the camera
// is (0 at the light, 1 at the near shore) sets the light's brightness and size
static void flare_state(Inst* in, const float cam[3])
{
	float ab[3], ac[3];
	for (int k = 0; k < 3; k++)
		ab[k] = FLARE_AT[k] - FLARE_FROM[k], ac[k] = cam[k] - FLARE_AT[k];
	float len = sqrtf(ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2]);
	float dist = sqrtf(ac[0] * ac[0] + ac[1] * ac[1] + ac[2] * ac[2]);
	float f = is_zero(len) ? 0.0f : dist / len;
	if (f >= 0.0f && f <= 0.1f)
		in->phase = 0;
	if (f > 0.1f && f < 0.9f)
		in->phase = 1;
	if (f >= 0.9f && f <= 1.0f)
		in->phase = 2;
	in->scale = (1.0f - f) * 3.0f + 1.0f;
	float k;
	switch (in->phase) {
	case 0:                          // the last tenth: fades out at the light
		k = 0.1f * len;
		k = is_zero(k) ? 1.0f : dist / k;
		in->bright = 100.0f * (k < 1.0f ? k : 1.0f);
		break;
	case 1:
		in->bright = 100.0f;
		break;
	case 2:                          // the first tenth: fades in
		k = 0.1f * len;
		k = is_zero(k) ? 1.0f : (len - dist) / k;
		in->bright = 100.0f * (k < 1.0f ? k : 1.0f);
		break;
	default:                         // beyond the near shore: no light (only its base alpha)
		in->bright = 0.0f;
		return;
	}
	in->phase = 5;
}

static void flare_main(Inst* in)
{
	if (in->st == 0) {
		in->scale = 2.2f;            // 0x8987a4
		in->phase = 0;
		in->bright = 0.0f;
		in->st = 1;
		return;
	}
	if (in->st != 1) {
		in->on = false;
		return;
	}
	in->ready = true;
}

// Classes 54 (0x4e0a10, room 8) and 55 (0x4e0780, room 3): the steam of the car the steel pipe stands
// in, until it is taken (flag 168), and the dust of the running chainsaw in the logs, there once
// flag 12 is set and until it is taken (flag 38). With James within 9000 (0x89e0e8, 0x89e0b8) each
// sprays class 51 every so often: n pieces of class 53.
typedef struct { float pos[3], vec[3], turn, spread, every; int row, n; } Emitter;
static const Emitter STEAM = { { -70900.0f, -100.0f, 61700.0f }, { 0.0f, 2000.0f, 4000.0f }, 45.0f, 0.5f, 1.5f, 0, 6 };    // 0x89e0cc..0x89e0f8
static const Emitter DUST = { { -61150.0f, -580.0f, -630.0f }, { 0.0f, 2000.0f, 7500.0f }, 180.0f, 0.25f, 0.5f, 1, 4 };    // 0x89e098..0x89e0c8
#define DEG 0.0174532924f                  // 0x6bc190
static float s_james[3];
static RoomFxFloorFn s_floor;              // NULL: nobody said where James is, nothing sprayed

void roomfx_world(const float james[3], RoomFxFloorFn floor)
{
	memcpy(s_james, james, sizeof s_james);
	s_floor = floor;
}

// D3DXMatrixRotationY on a row vector (0x41a520)
static void turn_y(float v[3], float a)
{
	float s = sinf(a), c = cosf(a), x = v[0], z = v[2];
	v[0] = x * c + z * s, v[2] = z * c - x * s;
}

// 0x4e0ef0 (class 51): each piece leaves 10 to 59 from the place in a direction of its own, with the
// emitter's speed tipped up by half its fall's angle (0x4e0d90: 0x56e9da, asin, of the sine held to
// -1..1) give or take 5 degrees.
static void spray(const Emitter* e)
{
	float v[3] = { e->vec[0], e->vec[1], e->vec[2] };
	turn_y(v, e->turn * DEG);        // 0x447e90
	float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	float tip = fabsf(asinf(v[1] / len)) * 0.5f;
	for (int i = 0; i < e->n; i++) {
		float a = (float)(pc_rand() % 360 - 180) * DEG * e->spread;
		float b = (float)(pc_rand() % 10) * DEG - 5.0f * DEG + tip;
		float at[3] = { 0.0f, 0.0f, (float)(pc_rand() % 50) + 10.0f };
		turn_y(at, a);
		for (int k = 0; k < 3; k++)
			at[k] += e->pos[k];
		int id = post(53, at, 0.0f, 0.0f, e->row);
		for (int j = 0; j < MAX_INST && id; j++) {
			if (!s_inst[j].on || s_inst[j].id != id)
				continue;
			float* q = s_inst[j].part[0].vel;    // Vector[1]
			float s = sinf(b), c = cosf(b);
			q[0] = v[0], q[1] = v[1] * c - v[2] * s, q[2] = v[1] * s + v[2] * c;
			turn_y(q, a);
		}
	}
}

static void emitter_main(Inst* in)
{
	const Emitter* e = in->cls == 54 ? &STEAM : &DUST;
	if (in->st == 0) {
		in->scale = 0.0f;
		in->st = in->cls == 54 || ev_flag(12) ? 1 : 2;
	}
	if (ev_flag(in->cls == 54 ? 168 : 38))
		in->st = 2;
	if (in->st != 1) {
		in->on = false;
		return;
	}
	float d[3] = { e->pos[0] - s_james[0], e->pos[1] - s_james[1], e->pos[2] - s_james[2] };
	if (s_floor && sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) <= 9000.0f && e->every < in->timer - in->scale) {
		spray(e);
		in->scale = in->timer;
	}
	in->timer += TICK;
}

// The pieces' size and strength over time (0x897fcc, 0x897ffc: steps of time, size, alpha) and colour
// (0x89803c), by Int_Value
static const float PIECE_KEY[2][4][3] = {
	{ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.8f, 1.0f }, { 3.5f, 2.8f, -1.0f }, { 0.0f, 0.0f, 0.0f } },
	{ { 0.0f, 0.0f, 0.0f }, { 0.3f, 0.8f, 1.0f }, { 0.9f, 2.8f, -1.0f }, { 0.0f, 0.0f, 0.0f } },
};
static const float PIECE_RGB[2][3] = { { 110.0f, 110.0f, 110.0f }, { 25.0f, 22.0f, 10.0f } };

// 0x4da630 (class 53): a puff that flies off, falls, and where it meets the floor spreads along it.
// Its clock runs at half the speed of the others' (1/60 a frame, 0x6b34e8). Stand-in: the PC scales
// the alpha by the flashlight's beam in a dark room (0x4da200, 0x4ca200); both rooms are lit when the
// puffs are there, so the port always draws them whole.
static void piece_main(Inst* in)
{
	Part* p = &in->part[0];
	if (in->st == 0) {               // 0x4d9ef0
		p->kind = pc_rand() & 1;
		p->vel[0] *= 0.05494505f, p->vel[1] *= 0.164835155f, p->vel[2] *= 0.05494505f;   // 0x6bc1b4, 0x6bc1b0
		p->grav = 134.615372f;
		p->time = 0.5f * TICK;
		in->phase = 0;
		in->st = 1;
		return;
	}
	if (in->st > 2) {
		in->on = false;
		return;
	}
	float t = p->time;
	p->d[0] = p->vel[0] * t, p->d[2] = p->vel[2] * t;                 // 0x4d9f40
	p->d[1] = in->st == 2 ? 0.0f : p->vel[1] * t + p->grav * t * t;
	// 0x4d9fa0: between the keys passed and the next
	const float (*key)[3] = PIECE_KEY[in->i0 & 1];
	float sum[3] = { 0.0f, 0.0f, 0.0f };
	int n = (in->phase > 2 ? 2 : in->phase) + 1;
	for (int i = 0; i < n; i++)
		for (int k = 0; k < 3; k++)
			sum[k] += key[i][k];
	const float* nx = key[n & 3];
	if (in->phase < 3 && sum[0] + nx[0] < t)
		in->phase++;
	float f = is_zero(nx[0]) ? 1.0f : (t - sum[0]) / nx[0];
	f = f > 1.0f ? 1.0f : f;
	float size = sum[1] + nx[1] * f, a = sum[2] + nx[2] * f;
	p->scale = size + (1.0f - size) * 0.1f;                           // 0x897fc8, 0x897fc4
	a *= 120.0f;                                                      // 0x897fc0
	if (in->st == 1) {
		// 0x526560 straight down from the height it left at to where it is
		float y = in->pos[1] + p->d[1], fy;
		if (s_floor && s_floor(in->pos[0] + p->d[0], in->pos[2] + p->d[2], y, &fy) && fy <= y && fy >= in->pos[1]) {
			in->pos[1] = fy;
			p->d[1] = 0.0f;
			in->st = 2;
		}
		if (10.0f < t)               // 0x638834
			in->st = 3;
	} else if (in->phase > 1 && a <= 0.0f) {
		in->st = 3;
	}
	for (int k = 0; k < 3; k++)
		p->loc[k] = 0.0f, p->rgba[k] = PIECE_RGB[in->i0 & 1][k];
	a += 4.0f;                                                        // 0x898034
	p->rgba[3] = a < 0.0f ? 0.0f : a > 255.0f ? 255.0f : a;
	in->ready = true;
	p->time = t + 0.5f * TICK;
}

// 0x4ca6d0 with the table at 0x8942c8: the rooms ported here
static void autopost(int room)
{
	static const float none[3];
	if (room == 0xaa)
		post(46, none, 0.0f, 0.0f, 0);
	if (room == 0x0e)
		post(56, none, 0.0f, 0.0f, 0);
	if (room == 8)
		post(54, none, 0.0f, 0.0f, 0);
	if (room == 3)
		post(55, none, 0.0f, 0.0f, 0);
}

// ---------------------------------------------------------------- setup

static bool load(C3D_Tex* tex, const char* pack_dir, const char* name)
{
	char path[128];
	snprintf(path, sizeof path, "%s/effect/%s.t3x", pack_dir, name);
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	Tex3DS_Texture t = Tex3DS_TextureImportStdio(f, tex, NULL, false);
	fclose(f);
	if (!t)
		return false;
	Tex3DS_TextureFree(t);
	C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	return true;
}

// Port only, no PC counterpart (port/STATUS.md section 3): a soft additive glow that enemy.c posts
// for the frame (Pyramid Head behind the bars, red_bars_glow). A camera-facing quad of a 64x64
// alpha blob (1 - r^2)^3 made here, tested against the scene's depth without writing it, so the bars,
// the walls and the figure in front of it cut it, and fogged like the map.
static C3D_Tex s_glow_tex;
static bool s_glow_ok, s_glow_on;
static float s_glow_at[3], s_glow_r[2], s_glow_rgba[4];
static V* s_glow_v;                      // 4 sets of 4 vertices, one per draw in turn
static int s_glow_n;

static bool make_glow(void)
{
	if (!C3D_TexInit(&s_glow_tex, 64, 64, GPU_A8))
		return false;
	static const u8 m[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };
	u8* d = (u8*)s_glow_tex.data;
	for (int y = 0; y < 64; y++)
		for (int x = 0; x < 64; x++) {
			float u = (x + 0.5f) / 32.0f - 1.0f, v = (y + 0.5f) / 32.0f - 1.0f, a = 1.0f - (u * u + v * v);
			a = a < 0.0f ? 0.0f : a * a * a;
			d[((y >> 3) * 8 + (x >> 3)) * 64 + (m[x & 7] | m[y & 7] << 1)] = (u8)(a * 255.0f);
		}
	C3D_TexFlush(&s_glow_tex);
	C3D_TexSetFilter(&s_glow_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&s_glow_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	s_glow_v = linearAlloc(16 * sizeof(V));
	return s_glow_v != NULL;
}

bool roomfx_init(const char* pack_dir, RoomFxBindFn bind)
{
	s_bind = bind;
	static const char* names[3] = { "fire", "smoke", "flare" };
	for (int i = 0; i < 3; i++)
		s_tex_ok[i] = load(&s_tex[i], pack_dir, names[i]);
	for (int i = 0; i < 2; i++)
		s_verts[i] = linearAlloc(MAX_VERTS * sizeof(V));
	s_glow_ok = make_glow();
	splash_init(pack_dir);
	return s_tex_ok[0] && s_tex_ok[1] && s_tex_ok[2] && s_verts[0] && s_verts[1];
}

void roomfx_exit(void)
{
	for (int i = 0; i < 3; i++)
		if (s_tex_ok[i])
			C3D_TexDelete(&s_tex[i]);
	for (int i = 0; i < 2; i++)
		linearFree(s_verts[i]);
	memset(s_tex_ok, 0, sizeof s_tex_ok);
	s_verts[0] = s_verts[1] = NULL;
	if (s_glow_ok)
		C3D_TexDelete(&s_glow_tex);
	splash_exit();
	linearFree(s_glow_v);
	s_glow_v = NULL;
	s_glow_ok = s_glow_on = false;
}

void roomfx_glow(const float at[3], float half_w, float half_h, const float rgba[4])
{
	memcpy(s_glow_at, at, sizeof s_glow_at);
	memcpy(s_glow_rgba, rgba, sizeof s_glow_rgba);
	s_glow_r[0] = half_w, s_glow_r[1] = half_h;
	s_glow_on = true;
}

void roomfx_room_loaded(void) { s_reload = true; }

void roomfx_update(float dt, int room)
{
	if (s_reload || room != s_room) {    // 0x4c71b0: every instance goes, the room's classes come
		s_reload = false;
		s_room = room;
		memset(s_inst, 0, sizeof s_inst);
		s_acc = 0.0f;
		autopost(room);
		drops_enter(room);
		splash_enter();
	}
	if (dt <= 0.0f)
		return;
	s_acc += dt;
	int steps = 0;
	while (s_acc >= TICK * 0.999f && steps < 4) {
		s_acc -= TICK;
		steps++;
		gunshot_tick();
		drops_tick(room);
		splash_tick();
		for (int i = 0; i < MAX_INST; i++) {
			Inst* in = &s_inst[i];
			if (!in->on)
				continue;
			switch (in->cls) {
			case 46: stairs_main(in); break;
			case 47: case 48: case 49: case 52: particle_main(in); break;
			case 53: piece_main(in); break;
			case 54: case 55: emitter_main(in); break;
			case 56: flare_main(in); break;
			default: in->on = false; break;
			}
		}
	}
	if (s_acc > TICK)
		s_acc = 0.0f;
}

// ---------------------------------------------------------------- drawing

static void begin(const C3D_Mtx* proj, const C3D_Mtx* view, C3D_Tex* tex, bool additive)
{
	s_bind(proj, view);
	C3D_DepthMap(true, -1.0f, 0.0f);
	// the flames are tested against the scene but leave the depth alone; the light lies in front
	// of everything
	C3D_DepthTest(!additive, GPU_GREATER, GPU_WRITE_COLOR);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);    // D3DRS_FOGENABLE 0
	if (additive)                    // 0x4db440: SRCALPHA, ONE
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
	else                             // 0x4ec920 / 0x4ecad0: SRCALPHA, INVSRCALPHA
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		               GPU_ONE_MINUS_SRC_ALPHA);
	// D3DTOP_MODULATE2X for the colour, D3DTOP_MODULATE for the alpha
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_TexBind(0, tex);
}

static void flush(V* first, V* end, GPU_Primitive_t prim)
{
	int n = (int)(end - first);
	if (n <= 0)
		return;
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, first, sizeof(V), 4, 0x3210);
	C3D_DrawArrays(prim, 0, n);
}

// the PC's colour bytes are ftol of the floats, low byte (0x56e3b0)
static u8 byte(float f) { return (u8)((int)f & 0xff); }

// The PC's texture coordinates go in as they are: v 0 samples the sheet's top row, as tex3ds lays
// the sheets out (lensflare.c does the same). Flipping v here drew the stairs' smoke from the sparks
// in playable0's top half, as hard-edged grey squares.
static V vert(const float p[3], float u, float v, const float rgba[4])
{
	return (V){ p[0], p[1], p[2], u, v, { byte(rgba[0]), byte(rgba[1]), byte(rgba[2]), byte(rgba[3]) },
	            { 0, -127, 0, 0 } };
}

// ---------------------------------------------------------------- the gunshot (Effect/ef_common.cpp)
//
// The gunshot (0x543600) calls 0x4efd70 with the muzzle and the barrel's direction, which posts effect type 4 once
// (0x4efb60; 0x4f32a0(4) = 1) and type 5 three times (0x4efc00; 0x4f32a0(5) = 3). Both draw from
// effect texture 0 (0x4ef1a0 -> 0x4c9b20(0), file id 0x52e3, playable0.tbn2: pack/effect/smoke.t3x),
// alpha blended through the draw queue (0x5af850, flushed by 0x5b0130: SRCALPHA, INVSRCALPHA, fog
// off, no depth write). Their colour op is SELECTARG2 (0x8f1e68[0]): the texture's own colour; the
// vertex colour (0x28 or 0x2a grey, 0x4f3790 / 0x4f33e0) only brings its alpha.
// Each counts steps of its own length (0x4eec20) on the frame time (0x4ef790): type 4 three of
// 0.025 s, type 5 eight of 0.1 s; the frame that ends the last step still draws (0x4f36b0, 0x4f3720).
//   type 4 (0x4f3790, 0x4f3550 / 0x4f2f30 / 0x4f3150): six quads around the aim, each from the
//     muzzle (x -w/2..w/2) out to w/2 off the axis at the length, turned 60 degrees apart plus up to
//     15 either way (0x4ef310(2 pi, 6, i, 30)), with the flame cell of the sheet (u .25-.375,
//     v .75-.875, its base at the muzzle). Sizes by gWeaponHandGrip: shotgun 288 wide 96 long,
//     rifle 72 / 180, the handgun 96 / 144. 0x4f2fd0 turns each quad about the aim: angles from
//     0x520e60 (pitch atan2(-y, xz), yaw atan2(x, z)) and the spoke's roll, as Z x X x Y (0x4f2e80).
//     The alpha is 0x40 at the muzzle and 0 at the far edge; every frame past the first step
//     0x4f3390(0.5) halves it (0x56e3b0 is _ftol), so 64, 32, 16, 8 over four frames. The 24
//     corners go out as one strip of 22 triangles (0x4ef870), the joins between the quads included.
//   type 5 (0x4f33e0, 0x4f31d0, 0x4f30f0): a camera-facing puff (0x4eeee0) at the muzzle, turned at
//     random (-180..180 degrees), one of three smoke cells (0x4f31d0: 2,7 / 3,6 / 3,7 of the 8x8
//     grid), offset by 0x448910(-size / 10, size / 20) along the world's x and y; 130 across
//     (shotgun 180, rifle 160), growing 1.25 * 130 a second. Its alpha starts at 0x40 and loses
//     0x4f3300's rate times the frame time, an integer, every frame: 150 a second from 0x30 up,
//     120 from 0x20, 60 from 10, 30 below.
// Both run in the effects' 1/30 s ticks, the PC's frame, since the halving is by the frame.
#define MAX_BURST 4                      // two shots, and their copies in a mirror
#define MAX_PUFF  12
typedef struct { bool on, fresh, last; int step; float t, pos[3], ax[3][3], w, len, ang[6]; u8 a; } Burst;
typedef struct { bool on, fresh, last; int step; float t, pos[3], size, off[2], rot; int cell; u8 a; } Puff;
static Burst s_burst[MAX_BURST];
static Puff s_puff[MAX_PUFF];
static int s_next_burst, s_next_puff;
static float s_gun_flash;                // 0x8a2b88
static bool s_gun_new;                   // posted since the last tick: the first frame shows the start values

// 0x448910: from 0 to a (a random sign when a < 0), most often near 0; b the spread
static float pc_spread(float a, float b)
{
	float m = a;
	if (a < 0.0f && (pc_rand() & 1))
		m = -a;
	float r = (float)pc_rand() / 32768.0f;
	return (((b + 1.0f) * b) / (r + b) - b) * m;
}

// 0x4f3300: what a puff's alpha loses in one frame
static u8 puff_fade(u8 a)
{
	float rate = a == 0 ? 0.0f : a < 0x0a ? 30.0f : a < 0x20 ? 60.0f : a < 0x30 ? 120.0f : 150.0f;
	return (u8)(int)(rate * TICK + 1e-4f);
}

// 0x4f30f0: a puff's growth in one frame (_DAT_006bcdc4 * _DAT_006bcdc0)
#define PUFF_GROW (TICK * 1.25f * 130.0f)

// 0x4efd70
static void gunshot_post(const float muzzle[3], const float aim[3], int grip)
{
	Burst* b = &s_burst[s_next_burst++ % MAX_BURST];
	memset(b, 0, sizeof *b);
	b->on = b->fresh = true;
	b->a = 0x40;
	memcpy(b->pos, muzzle, sizeof b->pos);
	b->w = grip == 2 ? 288.0f : grip == 3 ? 72.0f : 96.0f;       // _DAT_006bcdf0 / f4 / f8
	b->len = grip == 2 ? 96.0f : grip == 3 ? 180.0f : 144.0f;
	// 0x4f2fd0: the rows of X(atan2(-y, xz)) x Y(atan2(x, z)); the barrel is the spokes' axis
	float n = sqrtf(aim[0] * aim[0] + aim[1] * aim[1] + aim[2] * aim[2]);
	float z[3] = { 0.0f, 0.0f, 1.0f };
	if (n > 1e-4f)
		z[0] = aim[0] / n, z[1] = aim[1] / n, z[2] = aim[2] / n;
	float x[3] = { z[2], 0.0f, -z[0] };
	float xl = sqrtf(x[0] * x[0] + x[2] * x[2]);
	if (xl < 1e-4f)
		x[0] = 1.0f, x[2] = 0.0f, xl = 1.0f;
	x[0] /= xl, x[2] /= xl;
	float y[3] = { z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0] };
	memcpy(b->ax[0], x, sizeof x), memcpy(b->ax[1], y, sizeof y), memcpy(b->ax[2], z, sizeof z);
	for (int i = 0; i < 6; i++)
		b->ang[i] = (float)i * (6.2831853f / 6.0f) + (float)(pc_rand() % 31 - 15) * 0.017453292f;
	float size = grip == 2 ? 180.0f : grip == 3 ? 160.0f : 130.0f;   // _DAT_0069f348 / 0069f368 / 006bcdc0
	for (int k = 0; k < 3; k++) {
		Puff* p = &s_puff[s_next_puff++ % MAX_PUFF];
		memset(p, 0, sizeof *p);
		p->on = p->fresh = true;
		memcpy(p->pos, muzzle, sizeof p->pos);
		p->off[0] = pc_spread(-size * 0.1f, size * 0.1f * 0.5f);
		p->off[1] = pc_spread(-size * 0.1f, size * 0.1f * 0.5f);
		p->rot = (float)(pc_rand() % 361 - 180) * 0.017453292f;
		p->cell = pc_rand() % 3;
		// 0x4f3720 grows and fades it before its first draw too
		p->size = size + PUFF_GROW;
		p->a = (u8)(0x40 - puff_fade(0x40));
	}
}

void roomfx_gunshot(const float muzzle[3], const float aim[3], int grip)
{
	gunshot_post(muzzle, aim, grip);
	s_gun_flash = 0.75f;                 // 0x509f40
	s_gun_new = true;
	// 0x543560: in the two rooms with a mirror the shot goes off behind the glass as well, the place
	// and the aim turned over the mirror's plane (0x6ed2bc, 0x6ed2c0, 0x6ed2c4). The PC does it for the
	// handgun and the rifle; the shotgun's 0x543810 has no such post.
	float plane = s_room == 0x24 ? -99995.0f : s_room == 0xd5 ? 20750.0f : 0.0f;
	if (plane != 0.0f && grip != 2)
		gunshot_post((float[3]){ muzzle[0], muzzle[1], 2.0f * plane - muzzle[2] },
		             (float[3]){ aim[0], aim[1], -aim[2] }, grip);
}

// 0x509f80: what the shot adds to the light, 0.75 and 0.15 less every frame (0x509ef0, 0x69f3c8)
float roomfx_gun_flash(void) { return s_gun_flash; }

// 0x4ef790 after the first frame: a step ends each time its length has passed; false once the last
// has ended, which is that effect's last frame
static bool count_steps(int* step, float* t, int steps, float len)
{
	*t += TICK;
	if (*t < len - 1e-5f)
		return true;
	*t = 0.0f;
	if (*step == steps - 1)
		return false;
	(*step)++;
	return true;
}

static void gunshot_tick(void)
{
	if (!s_gun_new)                      // 0x509ef0 and its flag 0x8a2b68
		s_gun_flash = s_gun_flash > 0.15f ? s_gun_flash - 0.15f : 0.0f;
	s_gun_new = false;
	for (int i = 0; i < MAX_BURST; i++) {
		Burst* b = &s_burst[i];
		if (!b->on)
			continue;
		if (b->fresh || b->last) {
			b->on = b->fresh;
			b->fresh = false;
			continue;
		}
		b->last = !count_steps(&b->step, &b->t, 3, 0.025f);
		if (b->step != 0)                // 0x4f3390(0.5)
			b->a = (u8)(int)((float)b->a * 0.5f);
	}
	for (int i = 0; i < MAX_PUFF; i++) {
		Puff* p = &s_puff[i];
		if (!p->on)
			continue;
		if (p->fresh || p->last) {
			p->on = p->fresh;
			p->fresh = false;
			continue;
		}
		p->last = !count_steps(&p->step, &p->t, 8, 0.1f);
		p->size += PUFF_GROW;
		p->a = (u8)(p->a - puff_fade(p->a));
	}
}

// the gunshot's quads into the smoke texture's batch: the flames, then the puffs
static V* gunshot_quads(V* v, V* end, const float rt[3], const float dn[3])
{
	// begin() doubles the vertex colour as the room effects' states do: 127.5 leaves the texture's own
	static const float uv[4][2] = { { 0.25f, 0.875f }, { 0.375f, 0.875f }, { 0.25f, 0.75f }, { 0.375f, 0.75f } };
	for (int i = 0; i < MAX_BURST; i++) {
		const Burst* b = &s_burst[i];
		if (!b->on || v + 66 > end)
			continue;
		// 0x4f2f30: the spoke before its turn, and 0x4f3150's corners of the flame cell
		const float loc[4][3] = { { -b->w * 0.5f, 0, 0 }, { b->w * 0.5f, 0, 0 },
		                          { -b->w * 0.5f, b->w * 0.5f, b->len }, { b->w * 0.5f, b->w * 0.5f, b->len } };
		V strip[24];
		for (int k = 0; k < 6; k++) {
			float c = cosf(b->ang[k]), sn = sinf(b->ang[k]);
			for (int n = 0; n < 4; n++) {
				float lx = loc[n][0] * c - loc[n][1] * sn, ly = loc[n][0] * sn + loc[n][1] * c, lz = loc[n][2], q[3];
				for (int j = 0; j < 3; j++)
					q[j] = b->pos[j] + b->ax[0][j] * lx + b->ax[1][j] * ly + b->ax[2][j] * lz;
				const float rgba[4] = { 128.0f, 128.0f, 128.0f, n < 2 ? (float)b->a : 0.0f };
				strip[k * 4 + n] = vert(q, uv[n][0], uv[n][1], rgba);
			}
		}
		for (int k = 0; k < 22; k++)     // 0x4ef870: a strip of 24 corners
			for (int n = 0; n < 3; n++)
				*v++ = strip[k + n];
	}
	static const u8 cell[3][2] = { { 2, 7 }, { 3, 6 }, { 3, 7 } };
	for (int i = 0; i < MAX_PUFF && v + 6 <= end; i++) {
		const Puff* p = &s_puff[i];
		if (!p->on || !p->a)
			continue;
		const float rgba[4] = { 128.0f, 128.0f, 128.0f, (float)p->a };
		float u0 = cell[p->cell][0] * 0.125f, v0 = cell[p->cell][1] * 0.125f, h = p->size * 0.5f;
		float c = cosf(p->rot), sn = sinf(p->rot);
		static const float corner[4][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
		float q[4][3];
		for (int n = 0; n < 4; n++) {
			float cx = corner[n][0] * h, cy = corner[n][1] * h;
			float sx = cx * c - cy * sn, sy = cx * sn + cy * c;
			for (int j = 0; j < 3; j++)      // 0x4eeee0: the offset is the world's
				q[n][j] = p->pos[j] + (j < 2 ? p->off[j] : 0.0f) + rt[j] * sx + dn[j] * sy;
		}
		v[0] = vert(q[0], u0, v0, rgba);
		v[1] = vert(q[1], u0 + 0.125f, v0, rgba);
		v[2] = vert(q[3], u0 + 0.125f, v0 + 0.125f, rgba);
		v[3] = v[0];
		v[4] = v[2];
		v[5] = vert(q[2], u0, v0 + 0.125f, rgba);
		v += 6;
	}
	return v;
}

// The texture corners of particle kind k: the flames' 64 kinds (0x89d8c0) are the sixteen cells of
// fire01's 4x4 grid in the four turns; the smoke's 19 (0x898560) are the four cells of
// playable0's lower right quarter in four turns and three plain puffs of its lower left.
static void sprite_uv(bool smoke, int k, float uv[4][2])
{
	float u0, v0, w = 0.248f;
	int turn;
	if (!smoke) {
		int c = k & 15;
		u0 = (float)(c >> 2) * 0.25f, v0 = (float)(c & 3) * 0.25f;
		turn = k >> 4 & 3;
	} else if (k < 16) {
		static const u8 order[4] = { 0, 1, 3, 2 };
		int c = k & 3;
		u0 = 0.5f + (float)(c >> 1) * 0.25f, v0 = 0.5f + (float)(c & 1) * 0.25f;
		turn = order[k >> 2];
	} else {
		static const float puff[3][2] = { { 0.25f, 0.875f }, { 0.375f, 0.75f }, { 0.375f, 0.875f } };
		u0 = puff[k - 16][0], v0 = puff[k - 16][1];
		w = 0.123f;
		turn = 0;
	}
	for (int i = 0; i < 4; i++) {
		uv[i][0] = u0 + (TURN[turn][i][0] ? w : 0.0f);
		uv[i][1] = v0 + (TURN[turn][i][1] ? w : 0.0f);
	}
}

// roomfx_glow's quad (port only): the colour is the vertex colour, the blob only its alpha, added
// as SRCALPHA, ONE
static void draw_glow(const C3D_Mtx* proj, const C3D_Mtx* view)
{
	if (!s_glow_on || !s_glow_ok || !s_bind)
		return;
	s_glow_on = false;                   // posted again for the next frame (and the second eye)
	float rt[3] = { view->r[0].x, view->r[0].y, view->r[0].z };
	float dn[3] = { -view->r[1].x, -view->r[1].y, -view->r[1].z };
	static const float corner[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
	V* v = s_glow_v + 4 * (s_glow_n++ & 3);
	for (int n = 0; n < 4; n++) {
		float q[3];
		for (int k = 0; k < 3; k++)
			q[k] = s_glow_at[k] + corner[n][0] * rt[k] * s_glow_r[0] + corner[n][1] * dn[k] * s_glow_r[1];
		v[n] = vert(q, corner[n][0] * 0.5f + 0.5f, 0.5f - corner[n][1] * 0.5f, s_glow_rgba);
	}
	GSPGPU_FlushDataCache(v, 4 * sizeof(V));
	s_bind(proj, view);
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_CullFace(GPU_CULL_NONE);
	// the room's fog, still bound from the scene: black where the glow is used, so it fades the glow
	// with the distance as it does the map
	C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_PRIMARY_COLOR, 0, 0);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_TexBind(0, &s_glow_tex);
	flush(v, v + 4, GPU_TRIANGLE_STRIP);
}

// 0x4da200: class 53's quads (0x897e28: 400 across, standing on their place), one of two cells of
// playable0 (0x897ea8, 0x897ee8), with the smoke's states (0x4ecad0)
static V* piece_quads(V* v, V* end, const float rt[3], const float dn[3])
{
	for (int i = 0; i < MAX_INST && v + 6 <= end; i++) {
		const Inst* in = &s_inst[i];
		if (!in->on || !in->ready || in->cls != 53)
			continue;
		const Part* p = &in->part[0];
		static const u8 order[6] = { 0, 1, 3, 0, 3, 2 };
		for (int n = 0; n < 6; n++) {
			int c = order[n];
			float x = (c & 2 ? 200.0f : -200.0f) * p->scale, y = (c & 1 ? 0.0f : -400.0f) * p->scale, q[3];
			for (int k = 0; k < 3; k++)
				q[k] = in->pos[k] + p->d[k] + x * rt[k] + y * dn[k];
			*v++ = vert(q, 0.5f + 0.25f * (float)p->kind + (c & 2 ? 0.248f : 0.0f), 0.5f + (c & 1 ? 0.248f : 0.0f),
			            p->rgba);
		}
	}
	return v;
}

// ---------------------------------------------------------------- the falling drops
//
// 0x4ee510(n) starts a task (0x4ee060) of n drops, at most 64. The room loader (0x401480) starts one of
// four in the wet rooms of the prison, the labyrinth and the drowned hotel; the hospital's garden
// (0x49) gets 32 where flag 216 stands when it loads (0x58bf90) and otherwise, once flag 214 is set,
// one more each half second up to 32, with the rain's sound (0x58c040; prog_stagesnd.c plays it, and
// the drip 0x427b of the others). The other rain, 0x4ee470 of the last boss' stages (task 0x4edcc0),
// is the same with 15 streaks to a drop and is not started here.
// A drop is three streaks 100 long that fall 4000 a second. They start within 1250 to each side of a
// place 1000 ahead of the camera (its yaw only) and 1000 above it, give or take 2000. The last
// streak's way, from 250 above it to its foot, is tried against the room (0x526820): where it lands
// the drop turns for one frame or two into four strokes 10 high, 25 above the floor and up to 25 to
// the side of the hit (0x4ed790, 0x4edbf0). At 2500 under the camera it starts again. The camera's place is read
// once a frame and each start moves it on, so the drops of one task that start together stand 1000,
// 2000, 3000 ... ahead (0x4ee377).
// They are lines (0x4ed990: D3DPT_LINELIST, FVF 0x42; no texture, light or fog, SRCALPHA /
// INVSRCALPHA, no depth write) of alpha 0x50, grey 0x80 at the foot and 0x40 at the top; a stroke
// is 0xbf at its foot and 0xff at its top (0x4ed8c0). 3DS-only: the PICA has no lines, so each is a quad one pixel wide.
#define MAX_DROPS 32
typedef struct { int st, frames, shown; float at[3][3], hit[4][3]; } Drop;
static Drop s_drop[MAX_DROPS];
static int s_ndrops;
static bool s_one_task;                    // the drops share a task, and so the camera's place
static float s_drop_t;
static float s_cam_at[3], s_cam_fwd[2];    // the last picture's camera: its place, and x and z of its yaw
static bool s_cam_ok;

static float drop_rand(float w) { return ((float)pc_rand() / 32767.0f - 0.5f) * w; }   // 0x448830

static void drops_enter(int room)
{
	s_ndrops = 0;
	s_drop_t = 0.0f;
	s_one_task = true;
	switch (room) {
	case 0x68: case 0x69: case 0x6b: case 0x71: case 0x7a: case 0x7c: case 0x7e: case 0x80:
	case 0x82: case 0x85:
	case 0xae: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb8: case 0xb9:
		s_ndrops = 4;
		break;
	case 0x49:
		s_one_task = ev_flag(216);
		s_ndrops = s_one_task ? 32 : 0;
		break;
	}
	memset(s_drop, 0, sizeof s_drop);
}

static void drops_tick(int room)
{
	if (room == 0x49 && !s_one_task && s_ndrops < MAX_DROPS && ev_flag(214) && (s_drop_t += TICK) > 0.5f) {
		s_drop_t = 0.0f;
		s_ndrops++;
	}
	if (!s_cam_ok)
		return;
	float cam[3] = { s_cam_at[0], s_cam_at[1], s_cam_at[2] };
	for (int i = 0; i < s_ndrops; i++) {
		Drop* d = &s_drop[i];
		d->shown = d->st;                // the frame it starts in shows nothing
		if (d->st == 0) {
			if (!s_one_task)
				memcpy(cam, s_cam_at, sizeof cam);
			cam[0] += s_cam_fwd[0] * 1000.0f;
			cam[2] += s_cam_fwd[1] * 1000.0f;
			for (int k = 0; k < 3; k++) {
				d->at[k][0] = cam[0] + drop_rand(2500.0f);
				d->at[k][1] = cam[1] - drop_rand(4000.0f) - 1000.0f;
				d->at[k][2] = cam[2] + drop_rand(2500.0f);
			}
			d->st = 1;
		} else if (d->st == 1) {
			for (int k = 0; k < 3; k++)
				d->at[k][1] += 4000.0f * TICK;
			const float* p = d->at[2];
			float y;
			if (s_floor && s_floor(p[0], p[2], p[1] - 75.0f, &y) && y >= p[1] - 250.0f && y <= p[1] + 100.0f) {
				for (int k = 0; k < 4; k++) {
					d->hit[k][0] = p[0] + (k == 1 || k == 3 ? drop_rand(50.0f) : 0.0f);
					d->hit[k][1] = y - 25.0f;
					d->hit[k][2] = p[2] + (k >= 2 ? drop_rand(50.0f) : 0.0f);
				}
				d->frames = pc_rand() % 2;
				d->st = 2;
			} else if (p[1] + 100.0f >= cam[1] + 2500.0f) {
				d->st = 0;
			}
		} else if (d->frames-- == 0) {
			d->st = 0;
		}
	}
}

// A line from (x, y) up by len, grey foot to grey top.
static V* drop_line(V* v, const float at[3], float len, u8 foot, u8 top, const C3D_FVec* w, float px, const float rt[3])
{
	float d = w->x * at[0] + w->y * at[1] + w->z * at[2] + w->w;   // the distance ahead
	if (d < 1.0f)
		return v;
	float h = d * px * 0.5f;
	V q[4];
	for (int n = 0; n < 4; n++) {
		float side = n & 1 ? h : -h;
		u8 g = n & 2 ? foot : top;
		q[n] = (V){ at[0] + rt[0] * side, at[1] + rt[1] * side - (n & 2 ? 0.0f : len), at[2] + rt[2] * side, 0.0f, 0.0f,
		            { g, g, g, 0x50 }, { 0, -127, 0, 0 } };
	}
	v[0] = q[0], v[1] = q[2], v[2] = q[3], v[3] = q[0], v[4] = q[3], v[5] = q[1];
	return v + 6;
}

static V* drops_draw(V* v, V* end, const C3D_Mtx* proj, const C3D_Mtx* view)
{
	for (int k = 0; k < 3; k++)
		s_cam_at[k] = -(view->r[0].c[3 - k] * view->r[0].w + view->r[1].c[3 - k] * view->r[1].w +
		                view->r[2].c[3 - k] * view->r[2].w);
	float fl = hypotf(view->r[2].x, view->r[2].z);
	s_cam_ok = fl > 1e-6f;
	if (!s_cam_ok || !s_ndrops)
		return v;
	s_cam_fwd[0] = -view->r[2].x / fl, s_cam_fwd[1] = -view->r[2].z / fl;
	// a pixel of the 240-line picture at a distance of 1, and the row that gives the distance ahead
	float px = 2.0f / 240.0f / hypotf(proj->r[0].x, proj->r[0].y);
	C3D_FVec w = FVec4_New(-view->r[2].x, -view->r[2].y, -view->r[2].z, -view->r[2].w);
	float rt[3] = { view->r[0].x, view->r[0].y, view->r[0].z };
	V* first = v;
	for (int i = 0; i < s_ndrops && v + 4 * 6 <= end; i++) {
		const Drop* d = &s_drop[i];
		if (d->shown == 1)
			for (int k = 0; k < 3; k++) {
				const float foot[3] = { d->at[k][0], d->at[k][1] + 100.0f, d->at[k][2] };
				v = drop_line(v, foot, 100.0f, 0x80, 0x40, &w, px, rt);
			}
		else if (d->shown == 2)
			for (int k = 0; k < 4; k++)
				v = drop_line(v, d->hit[k], 10.0f, 0xbf, 0xff, &w, px, rt);
	}
	if (v == first)
		return v;
	begin(proj, view, &s_tex[1], false);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	flush(first, v, GPU_TRIANGLES);
	return v;
}

// ---------------------------------------------------------------- a step in the water
//
// James' (and Maria's) step in a flooded room posts class 2 (0x4c7780 -> 0x4eb7c0) 50 above the foot
// (0x6a6dac). Next to the wave (water.c) it posts by the room (0x4ebc54):
//   class 16 (0x4e8eb0): three pieces of class 17 (0x4dfe50), spray that hangs over the step and falls:
//     playable0's four puffs, 40 to 212 to each side, colour (80, 93, 70)
//   class 18 (0x4e8920): ten pieces of class 19 (0x4d6420), drops thrown up 200 above the first ones:
//     sprash.tbn2, whole or its middle, turning, colour (240, 255, 230), added to the picture
//   class 44 (0x4d0990), four at once at y 30 in rooms 0x25, 0x26 and 0x62: rings that lie flat and
//     widen to 300..412 to each side in 2.4 s, one of 16 cells of water40.tbn2, turned at random
// The pieces leave in all directions 45 degrees up (half the asin of the way straight up, 0x4e8860;
// 0x56e9da is asin) give or take 5, and are gone where they pass y 0, the water. Their light is the
// flashlight's beam (0x4ca200): 17 has 96 x its key in the beam and 12 outside it, 19 has 20 outside
// and 14 with the flashlight off. The four frames the classes need to pass a step on are kept
// (two for class 44).
// Costs up to three draws in a flooded room: some 28 puffs of about 300 across while James walks (4.6 s
// each), 20 drops and, in the three rooms of class 44, 20 flat quads.
#define MAX_SPLASH 96
enum { SP_NONE, SP_MIST = 17, SP_DROP = 19, SP_RING = 44 };
typedef struct { u8 cls, wait, kind, size_row, a_row; int phase; bool shown; float t, pos[3], vel[3], roll, d[3], size, a, rgb[3]; } Splash;
static Splash s_splash[MAX_SPLASH];
static int s_next_splash;
static C3D_Tex s_step_tex[2];              // sprash.t3x, water40.t3x (tools/sh2conv/ui.py write_room_fx)
static bool s_step_tex_ok[2];
static struct { bool on; float pos[3], dir[3], end, cc; } s_beam;

static void splash_init(const char* pack_dir)
{
	// a pack made before these two has neither: no drops and no rings, the rest is there
	s_step_tex_ok[0] = load(&s_step_tex[0], pack_dir, "sprash");
	s_step_tex_ok[1] = load(&s_step_tex[1], pack_dir, "water40");
}

static void splash_exit(void)
{
	for (int i = 0; i < 2; i++)
		if (s_step_tex_ok[i])
			C3D_TexDelete(&s_step_tex[i]);
	memset(s_step_tex_ok, 0, sizeof s_step_tex_ok);
}

static void splash_enter(void) { memset(s_splash, 0, sizeof s_splash); }

void roomfx_flashlight(bool on, const float pos[3], const float dir[3], float end, float cone)
{
	s_beam.on = on && end > 0.0f;
	s_beam.end = end, s_beam.cc = cosf(cone);
	float l = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
	for (int k = 0; k < 3; k++)
		s_beam.pos[k] = pos[k], s_beam.dir[k] = l > 0.0f ? dir[k] / l : 0.0f;
}

// 0x4ca200: 1 at the lamp in the middle of the beam, 0 at its end and its edge
static float beam_at(const float p[3])
{
	if (!s_beam.on || s_beam.cc >= 1.0f)
		return 0.0f;
	float r[3] = { p[0] - s_beam.pos[0], p[1] - s_beam.pos[1], p[2] - s_beam.pos[2] };
	float dist = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
	if (dist > s_beam.end || dist < 1e-3f)
		return 0.0f;
	float c = (r[0] * s_beam.dir[0] + r[1] * s_beam.dir[1] + r[2] * s_beam.dir[2]) / dist;
	float k = c > s_beam.cc ? (1.0f - dist / s_beam.end) * ((c - s_beam.cc) / (1.0f - s_beam.cc)) : 0.0f;
	return k > 1.0f ? 1.0f : k;
}

static Splash* splash_new(int cls, const float at[3], int wait)
{
	Splash* p = &s_splash[s_next_splash];
	s_next_splash = (s_next_splash + 1) % MAX_SPLASH;
	*p = (Splash){ .cls = (u8)cls, .wait = (u8)wait, .pos = { at[0], at[1], at[2] } };
	return p;
}

// Classes 16 and 18: n pieces, each starting 10 to 10 + far - 1 out in its own direction
static void splash_burst(int cls, const float at[3], int n, int far)
{
	for (int i = 0; i < n; i++) {
		float yaw = (float)(pc_rand() % 360) * DEG, tilt = (45.0f + (float)(pc_rand() % 10) - 5.0f) * DEG;
		float out[3] = { 0.0f, 0.0f, 10.0f + (float)(pc_rand() % far) };
		turn_y(out, yaw);
		for (int k = 0; k < 3; k++)
			out[k] += at[k];
		Splash* p = splash_new(cls, out, 4);
		float v[3] = { 0.0f, -2500.0f * sinf(tilt), 2500.0f * cosf(tilt) };   // 0x8a1388, 0x8a1378
		turn_y(v, yaw);
		if (cls == SP_MIST) {            // 0x4df5b0
			p->kind = pc_rand() & 3;
			p->vel[0] = v[0] * 0.05494505f, p->vel[1] = v[1] * 0.164835155f, p->vel[2] = v[2] * 0.05494505f;
		} else {                         // 0x4d5af0
			p->kind = pc_rand() & 1, p->size_row = pc_rand() % 3, p->a_row = pc_rand() % 3;
			for (int k = 0; k < 3; k++)
				p->vel[k] = v[k] * 0.5494505f;
			int turn = pc_rand() % 360;      // held to -180..180 (0x4d58b0)
			p->roll = (float)(turn > 180 ? turn - 360 : turn) * DEG;
			if (pc_rand() & 1)
				p->roll = -p->roll;
		}
	}
}

void roomfx_water_step(const float foot[3], int room)
{
	float at[3] = { foot[0], foot[1] - 50.0f, foot[2] };           // 0x6a6dac
	float up[3] = { at[0], at[1] - 200.0f, at[2] };                 // 0x6a7920
	float fy;
	// 0x526560 1000 down from the foot: no floor, or one that is water (surface 6)
	bool wet = !s_floor || !s_floor(foot[0], foot[2], foot[1], &fy) || sfx_floor_material(foot[0], foot[1], foot[2]) == 6;
	if (room == 0x25 || room == 0x26 || room == 0x6a) {
		if (wet)
			splash_burst(SP_DROP, at, 10, 30);
	} else if (room == 0x62 || (room == 0x63 && wet)) {
		splash_burst(SP_DROP, up, 10, 30);
	}
	if (room == 0x25 || room == 0x26 || room == 0x62) {
		const float flat[3] = { at[0], 30.0f, at[2] };             // 0x8a13a8
		for (int i = 0; i < 4; i++) {
			Splash* p = splash_new(SP_RING, flat, 2);
			p->kind = pc_rand() & 15, p->size_row = pc_rand() % 3;     // 0x4d0340
			p->roll = (float)(pc_rand() % 360) * DEG;
		}
	}
	switch (room) {
	case 0x7a: case 0x7c: case 0x7e: case 0x80: case 0x82: case 0x85: case 0xab: case 0xb6: case 0xb7: case 0xb8: case 0xb9:
		splash_burst(SP_DROP, up, 10, 30);
		splash_burst(SP_MIST, at, 3, 50);
		break;
	case 0x63:
		splash_burst(SP_MIST, at, 3, 50);
		break;
	}
}

// The keys of the classes, each the time, size and strength it adds, and where between the keys
// passed and the next one t is (0x4df650, 0x4d5c00, 0x4d03a0)
static void splash_key(const float key[4][3], int* phase, float t, float* size, float* a)
{
	float sum[3] = { 0.0f, 0.0f, 0.0f };
	int n = (*phase > 2 ? 2 : *phase) + 1;
	for (int i = 0; i < n; i++)
		for (int k = 0; k < 3; k++)
			sum[k] += key[i][k];
	const float* nx = key[n];
	if (*phase < 3 && sum[0] + nx[0] < t)
		++*phase;
	float f = is_zero(nx[0]) ? 1.0f : (t - sum[0]) / nx[0];
	f = f > 1.0f ? 1.0f : f;
	*size = sum[1] + nx[1] * f, *a = sum[2] + nx[2] * f;
}

static void splash_tick(void)
{
	static const float MIST_KEY[4][3] = { { 0, 0, 0 }, { 0.6f, 0.8f, 1.0f }, { 1.5f, 0.8f, -1.0f }, { 0, 0, 0 } };   // 0x89de50
	static const float DROP_KEY[4][3] = { { 0, 0, 0 }, { 0.05f, 0.5f, 0.4f }, { 0.05f, 0.3f, 0.1f }, { 0.1f, 0.2f, 0.4f } };   // 0x896a7c
	static const float RING_KEY[4][3] = { { 0, 0, 0 }, { 0.4f, 0.5f, 0.3f }, { 0.8f, 0.5f, 0.5f }, { 1.2f, 0.5f, 0.2f } };   // 0x896660
	static const float DROP_A[3][2] = { { 102, 0 }, { 162, 5 }, { 192, 10 } };                  // 0x896a4c, 0x896a58
	static const float DROP_SIZE[3] = { 1.4f, 2.5f, 2.8f };                                     // from 0.1: 0x896a64, 0x896a70
	static const float RING_SIZE[3] = { 200.0f, 250.0f, 275.0f };                               // 0x896620
	for (int i = 0; i < MAX_SPLASH; i++) {
		Splash* p = &s_splash[i];
		if (!p->cls)
			continue;
		if (p->wait) {
			p->wait--;
			continue;
		}
		float t = p->t, size, a;
		if (p->cls == SP_RING) {
			splash_key(RING_KEY, &p->phase, t, &size, &a);
			if (p->phase > 2) {
				p->cls = SP_NONE;
				continue;
			}
			a = a > 1.0f ? 1.0f : a;
			p->size = size * RING_SIZE[p->size_row];
			p->rgb[0] = p->rgb[1] = 255.0f + (188.0f - 255.0f) * a, p->rgb[2] = 255.0f + (218.0f - 255.0f) * a;   // 0x8965d0, 0x8965e0
			p->a = 0.5f * (255.0f + (50.0f - 255.0f) * a);              // 0x9662cc
			p->shown = true;
			p->t = t + TICK;
			continue;
		}
		bool mist = p->cls == SP_MIST;
		if (p->shown && p->d[1] + p->pos[1] > 0.0f) {               // the frame that passes the water still draws
			p->cls = SP_NONE;
			continue;
		}
		float g = mist ? 134.615372f : 4038.4615f;                     // 0x4df5f0, 0x4d5ba0
		for (int k = 0; k < 3; k++)
			p->d[k] = p->vel[k] * t + (k == 1 ? g * t * t : 0.0f);
		splash_key(mist ? MIST_KEY : DROP_KEY, &p->phase, t, &size, &a);
		float at[3] = { p->pos[0] + p->d[0], p->pos[1] + p->d[1], p->pos[2] + p->d[2] };
		if (mist) {                      // 0x4df8c0
			p->size = 200.0f * (0.1f + (0.7f - 0.1f) * size);          // 0x89dca0, 0x89de48, 0x89de4c
			p->a = beam_at(at) * 96.0f * a + 12.0f;                      // 0x89de44, 0x6bc194
			p->rgb[0] = 80.0f, p->rgb[1] = 93.0f, p->rgb[2] = 70.0f;
		} else {                         // 0x4d5ea0
			p->size = 50.0f * (0.1f + (DROP_SIZE[p->size_row] - 0.1f) * size);
			a = DROP_A[p->a_row][0] + (DROP_A[p->a_row][1] - DROP_A[p->a_row][0]) * a;
			p->a = s_beam.on ? beam_at(at) * (a < 0.0f ? 0.0f : a) + 20.0f : 14.0f;
			p->rgb[0] = 240.0f, p->rgb[1] = 255.0f, p->rgb[2] = 230.0f;
			p->roll += p->roll < 0.0f ? -0.030543262f : 0.030543262f;   // 0x6bc1ac
		}
		p->shown = true;
		p->t = t + 0.5f * TICK;                                        // 0x6b34e8
	}
}

static V* splash_quads(V* v, V* end, int cls, const float rt[3], const float dn[3])
{
	static const u8 order[6] = { 0, 1, 3, 0, 3, 2 };
	for (int i = 0; i < MAX_SPLASH && v + 6 <= end; i++) {
		const Splash* p = &s_splash[i];
		if (p->cls != cls || !p->shown)
			continue;
		float cs = cosf(p->roll), sn = sinf(p->roll);
		const float rgba[4] = { p->rgb[0], p->rgb[1], p->rgb[2], p->a > 255.0f ? 255.0f : p->a };
		V q[4];
		for (int c = 0; c < 4; c++) {
			float x = (c & 2 ? 1.0f : -1.0f) * p->size, y = (c & 1 ? 1.0f : -1.0f) * p->size, w[3];
			float u = c & 2 ? 1.0f : 0.0f, t = c & 1 ? 1.0f : 0.0f;
			if (cls == SP_RING) {        // 0x4d0680: flat on the water, turned about the vertical
				w[0] = p->pos[0] - (x * cs + y * sn), w[1] = p->pos[1], w[2] = p->pos[2] - (y * cs - x * sn);
				u = 0.25f * (float)(p->kind & 3) + 0.248f * u, t = 0.25f * (float)(p->kind >> 2) + 0.248f * t;
			} else {
				float rx = x * cs - y * sn, ry = x * sn + y * cs;       // D3DXMatrixRotationZ (0x41a5bd)
				for (int k = 0; k < 3; k++)
					w[k] = p->pos[k] + p->d[k] + rx * rt[k] + ry * dn[k];
				if (cls == SP_MIST)      // 0x89dd20..0x89dde0
					u = 0.5f + 0.25f * (float)(p->kind & 1) + 0.248f * u, t = 0.5f + 0.25f * (float)(p->kind >> 1) + 0.248f * t;
				else if (p->kind)        // 0x8969f0
					u = 0.15f + 0.7f * u, t = 0.15f + 0.7f * t;
			}
			q[c] = vert(w, u, t, rgba);
		}
		for (int n = 0; n < 6; n++)
			*v++ = q[order[n]];
	}
	return v;
}

// Classes 44 (0x4d02c0: SRCALPHA / INVSRCALPHA) and 19 (0x4d5950: SRCALPHA / ONE), both with the
// room's fog and no depth write; class 17 goes with the smoke (0x4df420).
static V* splash_draw(V* v, V* end, const C3D_Mtx* proj, const C3D_Mtx* view, const float rt[3], const float dn[3])
{
	for (int k = 1; k >= 0; k--) {
		if (!s_step_tex_ok[k])
			continue;
		V* first = v;
		v = splash_quads(v, end, k ? SP_RING : SP_DROP, rt, dn);
		if (v == first)
			continue;
		begin(proj, view, &s_step_tex[k], false);
		C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);
		if (!k)
			C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
		flush(first, v, GPU_TRIANGLES);
	}
	return v;
}

void roomfx_draw(const C3D_Mtx* proj, const C3D_Mtx* view)
{
	if (!s_bind || !s_verts[0] || !s_verts[1])
		return;
	s_buf ^= 1;
	V* base = s_verts[s_buf];
	V* v = base;
	V* end = base + MAX_QUADS * 6;
	// the inverse view's rows (0x4ca050): screen right and screen down in the world
	float rt[3] = { view->r[0].x, view->r[0].y, view->r[0].z };
	float dn[3] = { -view->r[1].x, -view->r[1].y, -view->r[1].z };
	for (int pass = 0; pass < 2; pass++) {       // the flames, then the smoke above them
		int tex = pass == 0 ? 0 : 1;
		if (!s_tex_ok[tex])
			continue;
		V* first = v;
		for (int i = 0; i < MAX_INST; i++) {
			const Inst* in = &s_inst[i];
			bool smoke = in->cls == 52;
			if (!in->on || !in->ready || (in->cls < 47 || in->cls > 52) || smoke != (pass == 1))
				continue;
			const Param* t = params(in);
			const float (*corner)[2] = smoke ? SMOKE_CORNER : FLAME_CORNER;
			for (int j = 0; j < t->n && j < MAX_PART && v + 6 <= end; j++) {
				const Part* p = &in->part[j];
				float c[3], q[4][3], uv[4][2];
				for (int k = 0; k < 3; k++)
					c[k] = in->pos[k] + p->loc[k] + p->d[k];
				for (int n = 0; n < 4; n++)
					for (int k = 0; k < 3; k++)
						q[n][k] = c[k] + (corner[n][0] * rt[k] + corner[n][1] * dn[k]) * p->scale;
				sprite_uv(smoke, p->kind, uv);
				v[0] = vert(q[0], uv[0][0], uv[0][1], p->rgba);
				v[1] = vert(q[1], uv[1][0], uv[1][1], p->rgba);
				v[2] = vert(q[3], uv[3][0], uv[3][1], p->rgba);
				v[3] = v[0];
				v[4] = v[2];
				v[5] = vert(q[2], uv[2][0], uv[2][1], p->rgba);
				v += 6;
			}
		}
		if (pass == 1) {
			v = piece_quads(v, end, rt, dn);
			v = splash_quads(v, end, SP_MIST, rt, dn);
			v = gunshot_quads(v, end, rt, dn);
		}
		if (v > first) {
			begin(proj, view, &s_tex[tex], false);
			flush(first, v, GPU_TRIANGLES);
		}
	}
	v = splash_draw(v, end, proj, view, rt, dn);
	v = drops_draw(v, end, proj, view);
	s_drawn = (int)(v - base) / 6;
	if (v > base)
		GSPGPU_FlushDataCache(base, (u32)((u8*)v - (u8*)base));
	draw_glow(proj, view);
	C3D_DepthMap(true, -1.0f, 0.0f);
}

// 0x4db6d0: a quad of +-10 pixels times the size, turned with the camera's yaw (vc_work
// cam_mat_ang.y), at the light's place on the screen, at depth 0.01; colour (64, 64, 64), alpha the
// brightness plus 12 (0x6bc194). The PC's pixels are those of a 480-line picture; the port keeps the
// same share of the screen's height.
void roomfx_draw_flare(const C3D_Mtx* proj, const C3D_Mtx* view)
{
	if (!s_bind || !s_tex_ok[2] || !s_verts[0])
		return;
	Inst* in = NULL;
	for (int i = 0; i < MAX_INST; i++)
		if (s_inst[i].on && s_inst[i].ready && s_inst[i].cls == 56)
			in = &s_inst[i];
	if (!in)
		return;
	// the camera's place and look direction from the view (rows: right, up, back; eye = -R^T t)
	float cam[3], fwd[3];
	for (int k = 0; k < 3; k++) {
		cam[k] = -(view->r[0].c[3 - k] * view->r[0].w + view->r[1].c[3 - k] * view->r[1].w +
		           view->r[2].c[3 - k] * view->r[2].w);
		fwd[k] = -view->r[2].c[3 - k];
	}
	flare_state(in, cam);
	C3D_Mtx clip;
	Mtx_Multiply(&clip, proj, view);
	C3D_FVec p = Mtx_MultiplyFVec4(&clip, FVec4_New(FLARE_AT[0], FLARE_AT[1], FLARE_AT[2], 1.0f));
	if (p.w < 0.0f)                  // behind the camera
		return;
	// The PC draws it on the screen, so the far plane never cuts it; the light is 80000 units away
	// at the start, so the port draws it at the same place on the screen 1000 units from the eye
	float at[3];
	float near = p.w > 1000.0f ? 1000.0f / p.w : 1.0f;
	for (int i = 0; i < 3; i++)
		at[i] = cam[i] + (FLARE_AT[i] - cam[i]) * near;
	if (stereo_eyes() == 2 && p.w > 1.0f) {
		// 3D (stereo.h, the port's own): 1000 units out the glow would float far in front of the
		// light, so in each eye it slides across the view (keeping its distance) onto the light's
		// own place in that eye's picture, which shows it at the light's depth
		const float rx[3] = { view->r[0].x, view->r[0].y, view->r[0].z };
		C3D_FVec a = Mtx_MultiplyFVec4(&clip, FVec4_New(at[0], at[1], at[2], 1.0f));
		C3D_FVec b = Mtx_MultiplyFVec4(&clip, FVec4_New(at[0] + rx[0], at[1] + rx[1], at[2] + rx[2], 1.0f));
		float gx = b.x / b.w - a.x / a.w, gy = b.y / b.w - a.y / a.w;    // one unit to the right
		float ex = p.x / p.w - a.x / a.w, ey = p.y / p.w - a.y / a.w;    // to the light
		float g2 = gx * gx + gy * gy, k = g2 > 0.0f ? (ex * gx + ey * gy) / g2 : 0.0f;
		for (int i = 0; i < 3; i++)
			at[i] += rx[i] * k;
	}
	p = Mtx_MultiplyFVec4(&clip, FVec4_New(at[0], at[1], at[2], 1.0f));
	// world units for one 480-line pixel at the light's distance: measure a step along the
	// screen's up direction in the 240-line picture
	float up[3] = { view->r[1].x, view->r[1].y, view->r[1].z };
	float d = fabsf(p.w) > 1.0f ? fabsf(p.w) : 1.0f;
	C3D_FVec p2 = Mtx_MultiplyFVec4(&clip, FVec4_New(at[0] + up[0] * d * 0.01f, at[1] + up[1] * d * 0.01f,
	                                                at[2] + up[2] * d * 0.01f, 1.0f));
	if (p2.w <= 0.0f)
		return;
	float dx = p2.x / p2.w - p.x / p.w, dy = p2.y / p2.w - p.y / p.w;
	float ndc = sqrtf(dx * dx + dy * dy);
	if (ndc <= 0.0f)
		return;
	float px = d * 0.01f / ndc / 240.0f;    // NDC 1 = 240 pixels of a 480-line picture
	float yaw = atan2f(fwd[0], fwd[2]);
	float cs = cosf(yaw), sn = sinf(yaw);
	float rt[3] = { view->r[0].x, view->r[0].y, view->r[0].z };
	float dn[3] = { -up[0], -up[1], -up[2] };
	// 0x4db670 holds the colour to 0..255
	float a = in->bright + 12.0f;
	a = a < 0.0f ? 0.0f : a > 255.0f ? 255.0f : a;
	const float rgba[4] = { 64.0f, 64.0f, 64.0f, a };
	static const float corner[4][2] = { { -10, -10 }, { -10, 10 }, { 10, -10 }, { 10, 10 } };
	static const float uv[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
	V* v = s_verts[s_buf] + MAX_QUADS * 6;   // the four spare vertices after the particles
	for (int n = 0; n < 4; n++) {
		// D3DXMatrixRotationZ on the scaled corner (row vector, Y down on the screen)
		float x = corner[n][0] * in->scale, y = corner[n][1] * in->scale;
		float rx = x * cs - y * sn, ry = x * sn + y * cs;
		float q[3];
		for (int k = 0; k < 3; k++)
			q[k] = at[k] + (rx * rt[k] + ry * dn[k]) * px;
		v[n] = vert(q, uv[n][0], uv[n][1], rgba);
	}
	GSPGPU_FlushDataCache(v, 4 * sizeof(V));
	begin(proj, view, &s_tex[2], true);
	flush(v, v + 4, GPU_TRIANGLE_STRIP);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
}

const char* roomfx_status(void)
{
	static char line[48];
	int n = 0;
	for (int i = 0; i < MAX_INST; i++)
		n += s_inst[i].on;
	snprintf(line, sizeof line, "roomfx room %d inst %d quads %d%s", s_room, n, s_drawn,
	         s_tex_ok[0] && s_tex_ok[1] && s_tex_ok[2] ? "" : " no texture");
	return line;
}
