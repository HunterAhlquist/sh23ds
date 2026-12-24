// The water surfaces (water.h): the PC's Effect2 water classes 42 (the lake) and 43 (the cemetery
// lake), and 27 to 41 (the flooded rooms), their wave code and their draw, at the PC's 30 updates a
// second.
#include "water.h"
#include "gpucost.h"
#include "boat.h"
#include "events.h"
#include "roomfx.h"
#include <tex3ds.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct { float x, y, z, u, v; u8 c[4]; s8 n[4]; } V;   // the world program's vertex

// Wave_Element (0x54 bytes; PS2 Effect2/hh_class_water_common.c): the fields the PC water reads
typedef struct {
	bool on;                     // Enable
	u8 area;                     // the area it runs in (+4)
	u32 ix, iz;                  // Impact_Grid_Index: the grid point it spreads from
	float maxd, lost, t;         // Max_Distance0, Lost_Time (s), Timer (s)
	float amp, omega, vel;       // Arrival (the height), Omega (rad/s), Verocity (units/s)
} Wave;

#define MAX_WAVE 40              // Wave_Info: 20 (0x14 passed to the common code), 40 in classes 29, 30, 32
#define LAKE_WAVES 20
#define MAX_NX 52
#define MAX_NZ 35
#define MAX_VERT ((MAX_NZ - 1) * MAX_NX * 2)   // 3536; the largest flooded view (class 35) has 2880
#define DT (1.0f / 30.0f)        // 0x6bc164: the classes' frame
#define DEG 0.0174532924f        // 0x6bc190

typedef struct {
	int cls;                     // the PC class: 42 lake, 43 cemetery
	int nx, nz;                  // WaveArea_Infomeation Grid_Index
	float cell;                  // Grid_WH[3], also the draw's cell (0x6a91c8 400, 0x69f3dc 300)
	float base[4];               // the shading's base RGBA
	float mult[3];               // times the flashlight colour
	bool blend;                  // the class's render states leave alpha blending on
} WaterDef;

// class 42: area 0x896778 (35 x 35 cells of 400), base 0x8968ec, light scale 0x89690c, states
// 0x4d4170 (alpha blending ends off); class 43: area 0x8966c0 (52 x 34 of 300 from -16800, 3500,
// 2100), base 0x89673c with its alpha set from 0x89674c in 0x4d2fe0, light scale 0x896750,
// states 0x4d2bd0 (blended, SRCALPHA / INVSRCALPHA). Both: no culling, alpha test > 0, Z test
// without Z writes, no texture, D3D fog off.
static const WaterDef LAKE = { 42, 35, 35, 400.0f, { 24, 24, 24, 70 }, { 16, 16, 16 }, false };
static const WaterDef CEMETERY = { 43, 52, 34, 300.0f, { 50, 50, 50, 40 }, { 18, 18, 18 }, true };

// the lake's three waves (0x8967f0, omega in degrees until posted)
static const Wave LAKE_WAVE[3] = {
	{ true, 0, 0, 0, 28800.0f, 60.0f, 0.0f, 20.0f, 200.0f, 800.0f },
	{ true, 0, 0, 0, 28800.0f, 60.0f, 0.0f, 12.0f, 400.0f, 1800.0f },
	{ true, 0, 0, 0, 28800.0f, 60.0f, 0.0f, 22.0f, 300.0f, 1000.0f },
};

// ---------------------------------------------------------------- the flooded rooms' tables

// WaveArea_Infomeation (0x78 bytes): the corner, Grid_Index, and the areas drawn while James is in
// this one (+0x28, a list; here a bit each). An area is nx x nz cells wide (+0x10).
typedef struct { float loc[3]; u8 nx, nz, vis; } Area;
// The seams (0x4d12f0): n grid points of area a from (ax, az) and of b from (bx, bz) take the sum
// of both heights, stepping along x (dir 1) or z (dir 0).
typedef struct { u8 a, b, dir, n, ax, bx, az, bz; } Link;

static const Area AREA_27[5] = {   // 0x8a0e78
	{ { -142800.0f, -200.0f, 43400.0f }, 31, 7, 0x07 }, { { -138000.0f, -200.0f, 44600.0f }, 7, 25, 0x0f },
	{ { -140000.0f, -200.0f, 49400.0f }, 17, 7, 0x1e }, { { -141200.0f, -200.0f, 49400.0f }, 7, 13, 0x1c },
	{ { -142400.0f, -200.0f, 50600.0f }, 7, 31, 0x1c },
};
static const Link LINK_27[4] = {   // 0x8a10d0
	{ 0, 1, 1, 7, 24, 0, 6, 0 }, { 1, 2, 1, 7, 0, 10, 24, 0 }, { 2, 3, 0, 7, 0, 6, 0, 0 }, { 3, 4, 0, 7, 0, 6, 6, 0 },
};
static const Area AREA_29[4] = {   // 0x8a0aa0
	{ { 56700.0f, -180.0f, 17100.0f }, 13, 8, 0x07 }, { { 59100.0f, -180.0f, 17100.0f }, 8, 21, 0x0f },
	{ { 59100.0f, -180.0f, 21100.0f }, 20, 8, 0x0e }, { { 59100.0f, -180.0f, 22500.0f }, 8, 39, 0x0e },
};
static const Link LINK_29[3] = {   // 0x8a0c80
	{ 0, 1, 0, 8, 12, 0, 0, 0 }, { 1, 2, 1, 8, 0, 0, 20, 0 }, { 2, 3, 1, 8, 0, 0, 7, 0 },
};
static const Area AREA_30[7] = {   // 0x8a05d0
	{ { 96300.0f, -180.0f, 19100.0f }, 19, 8, 0x07 }, { { 99900.0f, -180.0f, 19100.0f }, 6, 14, 0x1f },
	{ { 100900.0f, -180.0f, 19100.0f }, 19, 8, 0x0f }, { { 104500.0f, -180.0f, 19100.0f }, 20, 8, 0x0e },
	{ { 99900.0f, -180.0f, 21700.0f }, 6, 19, 0x32 }, { { 96100.0f, -180.0f, 24300.0f }, 20, 6, 0x70 },
	{ { 95100.0f, -180.0f, 23500.0f }, 6, 10, 0x60 },
};
static const Link LINK_30[6] = {   // 0x8a0918
	{ 0, 1, 0, 8, 18, 0, 0, 0 }, { 1, 2, 0, 8, 5, 0, 0, 0 }, { 2, 3, 0, 8, 18, 0, 0, 0 },
	{ 1, 4, 1, 6, 0, 0, 13, 0 }, { 4, 5, 0, 6, 0, 19, 13, 0 }, { 5, 6, 0, 6, 0, 5, 0, 4 },
};
static const Area AREA_31[8] = {   // 0x8a0010
	{ { 136300.0f, -165.0f, 53300.0f }, 16, 16, 0x0b }, { { 137100.0f, -165.0f, 56300.0f }, 16, 18, 0x0f },
	{ { 138700.0f, -165.0f, 59700.0f }, 24, 8, 0x3f }, { { 139300.0f, -165.0f, 54100.0f }, 21, 8, 0x3f },
	{ { 141900.0f, -165.0f, 55500.0f }, 8, 22, 0x3c }, { { 141900.0f, -165.0f, 61100.0f }, 8, 27, 0xf4 },
	{ { 137900.0f, -165.0f, 64900.0f }, 21, 8, 0xe4 }, { { 139500.0f, -165.0f, 66300.0f }, 8, 19, 0xc0 },
};
static const Link LINK_31[8] = {   // 0x8a03d0
	{ 0, 1, 1, 8, 4, 0, 15, 0 }, { 1, 2, 1, 8, 8, 0, 17, 0 }, { 0, 3, 0, 8, 15, 0, 4, 0 }, { 3, 4, 1, 8, 13, 0, 7, 0 },
	{ 2, 4, 1, 8, 16, 0, 0, 21 }, { 2, 5, 1, 8, 16, 0, 7, 0 }, { 5, 6, 0, 8, 0, 20, 19, 0 }, { 6, 7, 1, 8, 8, 0, 7, 0 },
};
static const Area AREA_32[7] = {   // 0x89faf0
	{ { 139900.0f, -165.0f, 9500.0f }, 20, 20, 0x03 }, { { 141100.0f, -165.0f, 13300.0f }, 8, 24, 0x0f },
	{ { 138900.0f, -165.0f, 16700.0f }, 12, 7, 0x0e }, { { 137500.0f, -165.0f, 16700.0f }, 8, 28, 0x7e },
	{ { 138900.0f, -165.0f, 18100.0f }, 12, 7, 0x38 }, { { 141100.0f, -165.0f, 18100.0f }, 19, 14, 0x38 },
	{ { 138900.0f, -165.0f, 20700.0f }, 15, 8, 0x48 },
};
static const Link LINK_32[6] = {   // 0x89fe38
	{ 0, 1, 1, 8, 6, 0, 19, 0 }, { 1, 2, 0, 7, 0, 11, 17, 0 }, { 2, 3, 0, 7, 0, 7, 0, 0 },
	{ 3, 4, 0, 7, 7, 0, 7, 0 }, { 4, 5, 0, 7, 11, 0, 0, 0 }, { 3, 6, 0, 8, 7, 0, 20, 0 },
};
static const Area AREA_33[7] = {   // 0x89f5d0
	{ { 57700.0f, -180.0f, -24300.0f }, 8, 8, 0x23 }, { { 57700.0f, -180.0f, -25300.0f }, 24, 6, 0x27 },
	{ { 62300.0f, -180.0f, -25300.0f }, 6, 42, 0x1e }, { { 60300.0f, -180.0f, -22900.0f }, 11, 8, 0x0c },
	{ { 57700.0f, -180.0f, -18100.0f }, 24, 6, 0x34 }, { { 56700.0f, -180.0f, -24300.0f }, 6, 37, 0x73 },
	{ { 57700.0f, -180.0f, -19300.0f }, 15, 7, 0x60 },
};
static const Link LINK_33[7] = {   // 0x89f918
	{ 0, 1, 1, 8, 0, 0, 0, 5 }, { 0, 5, 0, 8, 0, 5, 0, 0 }, { 1, 2, 0, 6, 23, 0, 0, 0 }, { 2, 3, 0, 8, 0, 10, 12, 0 },
	{ 2, 4, 0, 6, 0, 23, 36, 0 }, { 4, 5, 0, 6, 0, 5, 0, 31 }, { 5, 6, 0, 7, 5, 0, 25, 0 },
};
static const Area AREA_34[3] = {   // 0x89f358
	{ { 19500.0f, -180.0f, -58700.0f }, 8, 25, 0x07 }, { { 19500.0f, -180.0f, -60100.0f }, 20, 8, 0x07 },
	{ { 21900.0f, -180.0f, -62900.0f }, 8, 15, 0x07 },
};
static const Link LINK_34[2] = { { 0, 1, 1, 8, 0, 0, 0, 7 }, { 1, 2, 1, 8, 12, 0, 0, 14 } };   // 0x89f4c0
static const Area AREA_35[1] = { { { 57200.0f, 660.0f, 55200.0f }, 29, 49, 1 } };       // 0x89f270
static const Area AREA_36[1] = { { { -21200.0f, -280.0f, -22000.0f }, 25, 37, 1 } };    // 0x89f198
static const Area AREA_37[1] = { { { -60800.0f, -310.0f, -21200.0f }, 17, 29, 1 } };    // 0x896bc0
static const Area AREA_38[1] = { { { -101200.0f, -320.0f, -20600.0f }, 29, 13, 1 } };   // 0x896ab8
static const Area AREA_39[1] = { { { -18800.0f, -360.0f, -57200.0f }, 42, 15, 1 } };    // 0x89f0b8
static const Area AREA_40[4] = {   // 0x89ee00
	{ { -63200.0f, -350.0f, -64800.0f }, 29, 9, 0x0b }, { { -60400.0f, -350.0f, -64800.0f }, 9, 53, 0x0f },
	{ { -62400.0f, -350.0f, -62800.0f }, 21, 13, 0x0e }, { { -59600.0f, -350.0f, -63600.0f }, 17, 8, 0x0f },
};
static const Link LINK_40[3] = {   // 0x89efe0
	{ 0, 1, 0, 9, 28, 0, 0, 0 }, { 1, 2, 0, 13, 0, 20, 20, 0 }, { 1, 3, 0, 8, 8, 0, 12, 0 },
};
static const Area AREA_41[1] = { { { 98750.0f, -1450.0f, -100850.0f }, 20, 16, 1 } };   // 0x89ecc8

#define MAX_AREA 8

typedef struct {
	u8 room, cls;                // the PC room id (0x8942c8) and class
	u8 n_area, n_link;
	const Area* area;
	const Link* link;
	const char* tex;             // the pack's effect/<tex>.t3x
	float cell, tile;            // Grid_WH[3]; the cells one quarter of the texture covers
	u8 light, alpha;             // times the flashlight colour; the lit vertices' alpha
	u8 spec[4];                  // the highlight's RGBA
	float cut;                   // cos of the highlight's edge
	u8 waves;                    // Wave_Info slots
	float radius;                // the texture goes round a circle of this many of its 512 texels
	float maxd, lost, amp, every;   // the room's own waves (all 1200 a second, 612 degrees a second)
	u8 flags;
} RoomWater;
enum {
	RW_FIXED = 1,                // the light is the lakes' fixed direction, not the flashlight's beam
	RW_FOG = 2,                  // D3D fog stays on (0x4ecc80)
	RW_STRETCH = 4,              // one texture over the area, standing still
	RW_ALL = 8,                  // waves start in every area, anywhere in it
};

// The classes' constants (the blocks 0x8a1170, 0x8a0cf8, 0x8a0a08, 0x8a0510, 0x89ff28, 0x89fa30,
// 0x89f510, 0x89f2e8, 0x89f210, 0x896c38, 0x896b30, 0x89f130, 0x89f058, 0x89ed40; the highlight's
// edge and the tile are in the draws' calls, e.g. 0x4e6cf0) and textures (0x4c9b20's index into
// 0x6bc0b8, data/pic/effect). Class 28 (0x4e7480, room 0x62) has a table too, but nothing posts it.
static const RoomWater ROOM_WATER[] = {
	{ 0x63, 27, 5, 4, AREA_27, LINK_27, "gesui01", 200.0f, 2.5f, 30, 180, { 96, 96, 96, 96 }, 0.96592f, 20, 24.0f, 3200.0f, 10.0f, 40.0f, 4.0f, RW_ALL },
	{ 0x80, 29, 4, 3, AREA_29, LINK_29, "psground02", 200.0f, 2.5f, 20, 120, { 48, 48, 48, 32 }, 0.90631f, 40, 8.0f, 5000.0f, 8.0f, 40.0f, 4.0f, 0 },
	{ 0x85, 30, 7, 6, AREA_30, LINK_30, "psground02", 200.0f, 2.5f, 20, 120, { 48, 48, 48, 32 }, 0.90631f, 40, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0x7a, 31, 8, 8, AREA_31, LINK_31, "psground02", 200.0f, 2.5f, 20, 120, { 64, 64, 64, 0 }, 0.93969f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0x7c, 32, 7, 6, AREA_32, LINK_32, "psground02", 200.0f, 2.5f, 20, 120, { 64, 64, 64, 0 }, 0.93969f, 40, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0x7e, 33, 7, 7, AREA_33, LINK_33, "psground02", 200.0f, 2.5f, 20, 120, { 48, 48, 48, 64 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0x82, 34, 3, 2, AREA_34, LINK_34, "psground02", 200.0f, 2.5f, 20, 120, { 48, 48, 48, 64 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0xbb, 35, 1, 0, AREA_35, NULL, "water02", 200.0f, 3.5f, 16, 96, { 128, 128, 128, 32 }, 0.0f, 20, 8.0f, 30000.0f, 60.0f, 20.0f, 40.0f, 0 },
	{ 0xb6, 36, 1, 0, AREA_36, NULL, "bar00", 100.0f, 2.5f, 16, 160, { 128, 128, 128, 64 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0xb7, 37, 1, 0, AREA_37, NULL, "kitchen00", 100.0f, 2.5f, 64, 192, { 64, 64, 64, 64 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, RW_FIXED | RW_FOG },
	{ 0xab, 38, 1, 0, AREA_38, NULL, "hbstair00", 100.0f, 2.5f, 96, 160, { 64, 64, 64, 64 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, RW_FIXED | RW_FOG },
	{ 0xb8, 39, 1, 0, AREA_39, NULL, "passba00", 100.0f, 2.5f, 64, 192, { 32, 32, 32, 32 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0xb9, 40, 4, 3, AREA_40, LINK_40, "passbb00", 100.0f, 2.5f, 32, 160, { 32, 32, 32, 32 }, 0.99144f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, 0 },
	{ 0x21, 41, 1, 0, AREA_41, NULL, "apstair00", 150.0f, 2.5f, 48, 160, { 128, 128, 128, 64 }, 0.81915f, 20, 8.0f, 3200.0f, 10.0f, 40.0f, 4.0f, RW_FOG | RW_STRETCH },
};

static WaterBindFn s_bind;
static V* s_verts[2];
static V* s_mask[2];                 // the boat mask's strips, one buffer per draw
static int s_mask_buf;
static C3D_Tex s_mask_tex;           // pack/effect/boatmask.t3x (tools/sh2conv/ui.py write_boat_mask)
static bool s_mask_ok;
static int s_buf;
static char s_pack[64];
static bool s_built;                 // s_verts[s_buf] holds this instance's grid
static char s_status[64] = "water off";

static struct {
	const WaterDef* def;         // NULL: the room has no water class
	const RoomWater* in;         // the flooded rooms' class, else NULL
	int room;
	int step;                    // the instance's Step: 0 set up, 1 running, else gone
	float timer, last_post;      // Timer, Area_WavePostTime
	bool show;                   // Area_Enable_Table[0] this update
	float origin[3];             // the grid's corner (World_Location plus the class's offset)
	float saved[2];              // the lake's x and z the grid follows (0x96634c / 0x966354)
	Wave w[MAX_WAVE];
	float h[MAX_NX * MAX_NZ];    // pGrid_Y_Value
	float acc;
	u32 seed;
	int ticks, waves;
	// the flooded rooms (S.in)
	u16 h0[MAX_AREA];            // where each area's heights start in h
	u8 enabled;                  // Area_Enable_Table, a bit an area
	float last[MAX_AREA];        // Area_WavePostTime
	float lift;                  // the instance's own Y (+0x24): the levels that rise and drain
	float uv[2];                 // the texture's place this update
	bool step_on;                // a step to post (+0x38) and where (+0x10)
	float step_at[3];
	bool alpha192;               // 0x89ed78, never set back (0x4e1c10)
	int n_vert;                  // vertices built
	C3D_Tex tex;
	const char* tex_name;        // the texture loaded, NULL for none
} S = { .room = -1, .seed = 1 };

// FUN_004483b0: the PC's random numbers (its seed 0x7b5690 is shared; this one is the water's own)
static u32 rnd(void)
{
	S.seed = (S.seed * 0xc1c64e6du + 0x3039u) & 0x7fffffffu;
	return S.seed;
}

// WaveElement_Addition (0x4d1500): the first free slot, else the oldest (0x4d1400, the highest
// Timer)
static void wave_add(const Wave* w)
{
	Wave* slot = NULL;
	int n = S.in ? S.in->waves : LAKE_WAVES;
	for (int i = 0; i < n && !slot; i++)
		if (!S.w[i].on)
			slot = &S.w[i];
	if (!slot) {
		float best = 0.0f;
		for (int i = 0; i < n; i++)
			if (S.w[i].on && best < S.w[i].t)
				best = S.w[i].t, slot = &S.w[i];
	}
	if (slot)
		*slot = *w;
}

// HH_Class_WaterCommon_WaveElement_Time_Count (0x4d1620)
static void wave_time(void)
{
	for (int i = 0; i < MAX_WAVE; i++) {
		Wave* w = &S.w[i];
		if (w->on) {
			w->t += DT;
			if (w->lost < w->t)
				w->on = false;
		}
	}
}

// WaveArea_Calculator (0x4d1120), one wave: it adds sin((d / v + t) w) x height to every grid point
// d away, falling off to 0 at the nearer of its front (v t) and its shrinking reach (Max_Distance0
// x (1 - t / Lost_Time)). Only the points inside that circle are looked at, and the sine comes from
// a table (256 steps, read between them: within 0.0001 of the PC's fsin).
static void wave_sum(const Wave* w, float* h, int nx, int nz, float cell)
{
	static float sine[257];
	if (sine[64] == 0.0f)
		for (int i = 0; i <= 256; i++)
			sine[i] = sinf((float)i * (6.2831853f / 256.0f));
	float reach = 1.0f - w->t / w->lost;
	reach = (reach < 0.0f ? 0.0f : reach) * w->maxd;
	float front = w->vel * w->t;
	float r = reach < front ? reach : front;
	if (r <= 0.0f)
		return;
	float inv = 1.0f / r, r2 = r * r, c2 = cell * cell;
	float kd = w->omega * (256.0f / 6.2831853f) / w->vel, k0 = w->t * w->omega * (256.0f / 6.2831853f);
	int ix = (int)w->ix, iz = (int)w->iz, n = (int)(r / cell);
	int x0 = ix - n < 0 ? 0 : ix - n, x1 = ix + n >= nx ? nx - 1 : ix + n;
	int z0 = iz - n < 0 ? 0 : iz - n, z1 = iz + n >= nz ? nz - 1 : iz + n;
	for (int z = z0; z <= z1; z++) {
		float dz2 = (float)((iz - z) * (iz - z)) * c2;
		float* row = &h[z * nx];
		for (int x = x0; x <= x1; x++) {
			float d2 = (float)((ix - x) * (ix - x)) * c2 + dz2;
			if (d2 > r2)
				continue;
			float dist = sqrtf(d2), a = dist * kd + k0;
			int i = (int)a;
			a -= (float)i;
			i &= 255;
			row[x] += (sine[i] + (sine[i + 1] - sine[i]) * a) * w->amp * (1.0f - dist * inv);
		}
	}
}

static void wave_heights(const WaterDef* d)
{
	S.waves = 0;
	for (int i = 0; i < LAKE_WAVES; i++)
		if (S.w[i].on) {
			S.waves++;
			wave_sum(&S.w[i], S.h, d->nx, d->nz, d->cell);
		}
}

// FUN_004d44a0: a lake wave from one of the three at a grid point
static void lake_post_at(u32 ix, u32 iz)
{
	Wave w = LAKE_WAVE[rnd() % 3];
	w.omega *= DEG;
	w.ix = ix, w.iz = iz;
	wave_add(&w);
	S.last_post = S.timer;
}

// class 42 (0x4d5210), one update
static void lake_tick(const WaterInput* in)
{
	const WaterDef* d = &LAKE;
	if (S.step == 0) {
		// 0x4d43f0, then gone for good once flag 621 is set
		memset(S.w, 0, sizeof S.w);
		S.last_post = 0.0f;
		if (in->flag621) {
			S.step = 2;
		} else {
			S.step = 1;
			S.timer = 20.0f;
		}
		S.saved[0] = in->player[0], S.saved[1] = in->player[2];
	}
	if (S.step != 1) {
		S.show = false;
		return;
	}
	memset(S.h, 0, sizeof S.h);
	S.show = true;
	if (-12100.0f < in->player[2])         // 0x6bc1a8: off the lake towards the town
		S.show = false;
	// every 20 s (0x966344) three of four waves from random points beyond the far corner
	if (S.show && 20.0f < S.timer - S.last_post) {
		u32 skip = rnd();
		u32 at[8];
		for (int i = 0; i < 8; i++)
			at[i] = rnd() % (u32)d->nz + (u32)d->nz;
		for (u32 a = 0; a < 4; a++) {
			u32 pick = rnd();
			if ((skip & 3) != a) {
				Wave w = LAKE_WAVE[pick % 3];
				w.omega *= DEG;
				w.ix = at[a * 2], w.iz = at[a * 2 + 1];
				wave_add(&w);
				S.last_post = S.timer;
			}
		}
	}
	float px = in->player[0], pz = in->player[2], py;
	if (!in->scene) {
		// the grid follows James in steps of a cell (0x6bc1a0 is the double 400) and its waves
		// move back a point; one pushed off the grid comes back in at the far side as a new wave
		int sx = 0, sz = 0;
		float dx = S.saved[0] - px, dz = S.saved[1] - pz;
		if (fabsf(dx) < 400.0f)
			px = S.saved[0];
		else
			sx = dx <= 0.0f ? -1 : 1, S.saved[0] = px;
		if (fabsf(dz) < 400.0f)
			pz = S.saved[1];
		else
			sz = dz <= 0.0f ? -1 : 1, S.saved[1] = pz;
		if (sx)
			for (int i = 0; i < LAKE_WAVES; i++) {
				Wave* w = &S.w[i];
				u32 u = w->ix + (u32)sx;
				if (!w->on)
					continue;
				if (u < 35u) {
					w->ix = u % 35u;
				} else {
					w->on = false;
					lake_post_at((u + 35u) % 35u, w->iz);
				}
			}
		if (sz)
			for (int i = 0; i < LAKE_WAVES; i++) {
				Wave* w = &S.w[i];
				u32 u = w->iz + (u32)sz;
				if (!w->on)
					continue;
				if (u < 35u) {
					w->iz = u % 35u;
				} else {
					w->on = false;
					lake_post_at(w->ix, (u + 35u) % 35u);
				}
			}
		py = 50.0f + 3500.0f;            // 0x89691c + 0x6bb33c
	} else {
		py = 100.0f + 3500.0f;           // 0x896928 + 0x6bb33c
		if (in->flag379)                 // 0x1f7d60c & 0x8000000: in the boat, a fixed grid
			px = -8520.0f, pz = -20800.0f;   // 0x896924, 0x896920
	}
	S.origin[0] = px - 7000.0f;          // 0x6bc19c: half the grid
	S.origin[1] = py;
	S.origin[2] = pz - 7000.0f;
	if (S.show)
		wave_heights(d);
	wave_time();
	S.timer += DT;
}

// class 43 (0x4d3c20), one update
static void cemetery_tick(const WaterInput* in)
{
	const WaterDef* d = &CEMETERY;
	if (S.step == 0) {
		// 0x4d2e60
		memset(S.w, 0, sizeof S.w);
		S.last_post = 0.0f;
		S.step = 1;
		S.timer = 10.0f;
		S.show = false;
		return;
	}
	if (S.step != 1) {
		S.show = false;
		return;
	}
	memset(S.h, 0, sizeof S.h);
	S.show = true;
	if (in->scene)
		S.show = in->flag618;
	if (!in->flag618) {
		// James away from the lake (0x6388d8, 0x6bc198); flag 618 keeps it for Angela's scene
		if (in->player[2] < -4000.0f)
			S.show = false;
		if (in->player[0] < -20200.0f)
			S.show = false;
	}
	if (S.show) {
		// every 10 s (0x96632c) one wave from the middle of the far edge (0x896760..0x896770)
		if (10.0f < S.timer - S.last_post) {
			for (int i = 0; i < 4; i++)
				rnd();
			Wave w = { true, 0, (u32)d->nx >> 1, (u32)d->nz - 1, 28800.0f, 40.0f, 0.0f, 200.0f, 200.0f * DEG, 500.0f };
			wave_add(&w);
			S.last_post = S.timer;
		}
		S.origin[0] = -16800.0f, S.origin[1] = 3500.0f, S.origin[2] = 2100.0f;   // 0x8966c0
		wave_heights(d);
	}
	wave_time();
	S.timer += DT;
}

// ---------------------------------------------------------------- the flooded rooms

// FUN_004d19a0: the area a place is over, -1 for none
static int area_at(const RoomWater* d, const float p[3])
{
	for (int i = 0; i < d->n_area; i++) {
		const Area* a = &d->area[i];
		float x = p[0] - a->loc[0], z = p[2] - a->loc[2];
		if (x > 0.0f && x < (float)a->nx * d->cell && z > 0.0f && z < (float)a->nz * d->cell)
			return i;
	}
	return -1;
}

// The step the room's water was told of (0x4eb7c0): 1200 units of reach, 20 high, for 12 s.
static void step_wave(const RoomWater* d)
{
	int i = area_at(d, S.step_at);
	if (S.step_on && i >= 0) {
		float inv = 1.0f / d->cell;      // 0x6a78fc
		Wave w = { true, (u8)i, (u32)(int)((S.step_at[0] - d->area[i].loc[0]) * inv),
		           (u32)(int)((S.step_at[2] - d->area[i].loc[2]) * inv), 1200.0f, 12.0f, 0.0f, 20.0f, 540.0f * DEG, 500.0f };
		wave_add(&w);
	}
	S.step_on = false;
}

// The classes 27 (0x4e7a90), 29 (0x4e6e10), 30 (0x4e6710), 31 (0x4e5f80), 32 (0x4e57d0), 33
// (0x4e5050), 34 (0x4e48c0), 35 (0x4e4350), 36 (0x4e3df0), 37 (0x4d9100), 38 (0x4d7960), 39
// (0x4e37a0), 40 (0x4e30b0) and 41 (0x4e29d0), one update: the same code with other tables.
static void room_tick(const WaterInput* in)
{
	const RoomWater* d = S.in;
	S.show = false;
	if (S.step == 0) {                   // 0x4e6be0 and the like
		memset(S.w, 0, sizeof S.w);
		memset(S.last, 0, sizeof S.last);
		S.timer = d->cls == 35 ? 40.0f : 0.0f;
		S.lift = 0.0f;
		S.step_on = false;
		int n = 0;
		for (int i = 0; i < d->n_area; i++) {
			S.h0[i] = (u16)n;
			n += d->area[i].nx * d->area[i].nz;
		}
		S.step = 1;
		if (d->cls == 29) {              // a step where James stands
			memcpy(S.step_at, in->player, sizeof S.step_at);
			S.step_on = true;
		}
		if (d->cls == 41 && (ev_flag(148) || ev_stage() >= 53))
			S.step = 3;                  // drained, or Born From a Wish (gChapterID 1)
		if (d->cls != 39)
			return;
		S.step = 2;
	}
	if (S.step == 2) {                   // class 39 waits for the lift's water
		if (!ev_flag(502)) {
			if (!ev_flag(501))
				return;
			S.lift = 320.0f;             // 0x89f194
		}
		S.step = 1;
	}
	if (S.step != 1)
		return;
	memset(S.h, 0, sizeof S.h);
	// the texture goes round a small circle; the PC's constant in front (0 or -1) wraps away
	float turn = fmodf(40.0f * DEG * S.timer, 6.2831853f);
	S.uv[0] = cosf(turn) * d->radius / 512.0f;       // 0x631600
	S.uv[1] = sinf(turn) * d->radius / 512.0f;
	int at = area_at(d, in->player);
	if (d->n_area == 1)
		S.enabled = 1;
	else if (at >= 0)
		S.enabled = d->area[at].vis;
	else
		S.enabled = d->cls == 27 ? 0x0e : 0;
	if (d->cls == 35 && in->player[1] < -6000.0f)    // 0x6bc1c8
		S.enabled = 0;
	if (d->cls != 35)
		step_wave(d);
	for (int i = 0; i < d->n_area; i++) {
		if (!((d->flags & RW_ALL) || (S.enabled >> i & 1)) || !(d->every < S.timer - S.last[i]))
			continue;
		const Area* a = &d->area[i];
		u32 ix = rnd() % a->nx, iz = rnd() % a->nz;
		if (!(d->flags & RW_ALL)) {      // from an edge
			if (rnd() % 3 == 0)
				ix = rnd() % 3 == 0 ? a->nx - 1u : 0u;
			else
				iz = rnd() % 3 == 0 ? a->nz - 1u : 0u;
		}
		Wave w = { true, (u8)i, ix, iz, d->maxd, d->lost, 0.0f, d->amp, 612.0f * DEG, 1200.0f };
		wave_add(&w);
		S.last[i] = S.timer;
	}
	S.waves = 0;
	for (int i = 0; i < d->waves; i++)
		if (S.w[i].on) {
			const Area* a = &d->area[S.w[i].area];
			S.waves++;
			if (S.enabled >> S.w[i].area & 1)
				wave_sum(&S.w[i], &S.h[S.h0[S.w[i].area]], a->nx, a->nz, d->cell);
		}
	for (int i = 0; i < d->n_link; i++) {            // 0x4d12f0
		const Link* l = &d->link[i];
		int na = d->area[l->a].nx, nb = d->area[l->b].nx;
		float* pa = &S.h[S.h0[l->a] + l->az * na + l->ax];
		float* pb = &S.h[S.h0[l->b] + l->bz * nb + l->bx];
		for (int k = 0; k < l->n; k++, pa += l->dir ? 1 : na, pb += l->dir ? 1 : nb)
			*pa = *pb += *pa;
	}
	S.show = S.enabled != 0;
	wave_time();
	if (d->cls == 39) {
		if (ev_flag(502)) {
			S.lift = 0.0f;
		} else if (ev_flag(501)) {       // the water comes up, 10.667 / 4 an update (0x6bc1c4, 0x89f158)
			S.lift -= 10.6666667f / 4.0f;
			if (S.lift <= 0.0f)
				ev_flag_set(502, true);
		}
	}
	if (d->cls == 35 && ev_flag(503))
		S.step = 3;
	if (d->cls == 41) {
		if (ev_flag(147)) {              // the siren: the water goes down 50 / 10 an update
			S.lift += 5.0f;
			if (S.lift > 1700.0f)        // 0x6aef14
				ev_flag_set(148, true);
		}
		if (ev_flag(148)) {
			S.step = 3;
			return;
		}
	}
	S.timer += DT;
}

bool water_step(const float foot[3])
{
	// 0x4c7780: in these rooms a step posts class 2 (0x4eb7c0) in place of the blood's class 1.
	// Its spray, drops and rings are roomfx.c's.
	switch (S.room) {
	case 0xab:
		if (!(foot[1] > -10.0f))         // 0x6af024
			return true;
		break;
	case 0xb8:
		if (!ev_flag(502))
			return true;
		break;
	case 0x21: case 0x25: case 0x26: case 0x62: case 0x63: case 0x6a: case 0x7a: case 0x7c: case 0x7e:
	case 0x80: case 0x82: case 0x85: case 0xb6: case 0xb7: case 0xb9:
		break;
	default:
		return false;
	}
	memcpy(S.step_at, foot, sizeof S.step_at);
	S.step_on = S.in != NULL;
	roomfx_water_step(foot, S.room);
	return true;
}

static void room_texture(const char* name)
{
	if (S.tex_name == name)
		return;
	if (S.tex_name)
		C3D_TexDelete(&S.tex);
	S.tex_name = NULL;
	if (!name)
		return;
	char path[160];
	snprintf(path, sizeof path, "%s/effect/%s.t3x", s_pack, name);
	FILE* f = fopen(path, "rb");
	if (!f)
		return;
	Tex3DS_Texture t = Tex3DS_TextureImportStdio(f, &S.tex, NULL, false);
	fclose(f);
	if (!t)
		return;
	Tex3DS_TextureFree(t);
	C3D_TexSetFilter(&S.tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetFilterMipmap(&S.tex, GPU_LINEAR);
	C3D_TexSetWrap(&S.tex, GPU_REPEAT, GPU_REPEAT);
	S.tex_name = name;
}

static void build(const WaterDef* d, const float light[3]);
static void room_build(const WaterInput* in);

// the boat mask's grid (0x4e02b0): 0x89e090 rows of 0x89e094 quads
#define MASK_ROWS 8
#define MASK_COLS 4

bool water_init(const char* pack_dir, WaterBindFn bind)
{
	s_bind = bind;
	snprintf(s_pack, sizeof s_pack, "%s", pack_dir);
	int n = MAX_VERT;
	for (int i = 0; i < 2; i++) {
		if (!s_verts[i])
			s_verts[i] = linearAlloc(n * sizeof(V));
		if (!s_mask[i])
			s_mask[i] = linearAlloc(MASK_ROWS * (MASK_COLS + 1) * 2 * sizeof(V));
	}
	if (!s_mask_ok) {
		char path[128];
		snprintf(path, sizeof path, "%s/effect/boatmask.t3x", pack_dir);
		FILE* f = fopen(path, "rb");
		if (f) {
			Tex3DS_Texture t = Tex3DS_TextureImportStdio(f, &s_mask_tex, NULL, false);
			fclose(f);
			if (t) {
				Tex3DS_TextureFree(t);
				C3D_TexSetFilter(&s_mask_tex, GPU_LINEAR, GPU_LINEAR);
				C3D_TexSetWrap(&s_mask_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
				s_mask_ok = true;
			}
		}
	}
	return s_verts[0] && s_verts[1];
}

void water_exit(void)
{
	for (int i = 0; i < 2; i++) {
		if (s_verts[i])
			linearFree(s_verts[i]);
		s_verts[i] = NULL;
		if (s_mask[i])
			linearFree(s_mask[i]);
		s_mask[i] = NULL;
	}
	if (s_mask_ok)
		C3D_TexDelete(&s_mask_tex);
	s_mask_ok = false;
	room_texture(NULL);
}

void water_reset(void)
{
	s_built = false;
	S.def = NULL;
	S.in = NULL;
	S.alpha192 = false;
	S.room = -1;
	S.show = false;
}

void water_update(const WaterInput* in, float dt)
{
	roomfx_flashlight(in->flash, in->flash_pos, in->flash_dir, in->flash_end, in->flash_cone);
	if (in->room != S.room) {
		// HH_Effect_Object_AutoPost (0x4ca6d0): the room's classes from 0x8942c8. Room 0xe also
		// gets classes 22, 23 (the boat mask) and 56, room 3 class 55: not ported.
		// The rooms of ROOM_WATER get one of the classes 27 to 41.
		S.room = in->room;
		S.def = in->room == 0xe ? &LAKE : in->room == 3 ? &CEMETERY : NULL;
		S.in = NULL;
		for (u32 i = 0; i < sizeof ROOM_WATER / sizeof *ROOM_WATER; i++)
			if (ROOM_WATER[i].room == in->room)
				S.in = &ROOM_WATER[i];
		if (S.in)
			room_texture(S.in->tex);
		S.step = 0;
		S.show = false;
		s_built = false;
		S.acc = DT;                      // the class runs on the frame it is posted
	}
	if (!S.def && !S.in)
		return;
	S.acc += dt;
	int n = 0;
	while (S.acc >= DT && n < 4) {
		S.acc -= DT;
		n++;
		S.ticks++;
		if (S.in)
			room_tick(in);
		else if (S.def == &LAKE)
			lake_tick(in);
		else
			cemetery_tick(in);
	}
	// the Old 3DS profile lays out the vertices on every other update (15 a second)
	if (n && S.show && (!in->low || !s_built || (S.ticks & 1) == 0)) {
		if (S.in)
			room_build(in);
		else
			build(S.def, in->light);
	}
	if (S.acc > DT)
		S.acc = DT;
}

bool water_active(void)
{
	return (S.def || S.in) && S.show;
}

// Object_Draw (lake 0x4d45e0, cemetery 0x4d2fe0), the vertices: row by row, each vertex lit by the
// facet at its grid point (towards the next column and the next row; the last column takes the
// first one's height, as the PC wraps the index), a row's far vertices keeping the near row's
// light. Built once per update (the heights only change there) into the buffer the GPU is not
// reading; the fade to grey is left to the GPU (water_draw).
static void build(const WaterDef* d, const float light[3])
{
	V* out = s_verts[s_buf ^ 1];
	int nx = d->nx, nz = d->nz;
	float cell = d->cell;
	// the light direction is fixed (0x966340 is never set), turned to point at the light
	static const float L[3] = { -0.776822507f, -0.28888759f, -0.559206009f };
	float lc[3] = { light[0] * d->mult[0], light[1] * d->mult[1], light[2] * d->mult[2] };
	static u8 col[MAX_NX * MAX_NZ][4];
	u8 shade[MAX_NX][4];                 // the light found at the row before, per column
	for (int z = 0; z < nz; z++) {
		const float* hz = &S.h[z * nx];
		for (int x = 0; x < nx; x++) {
			u8* c = col[z * nx + x];
			if (z == nz - 1) {
				memcpy(c, shade[x], 4);
				continue;
			}
			// the facet's normal at (x, z): from here to the next column and to the next row
			const float* hz1 = &S.h[(z + 1) * nx];
			int x1 = x + 1 < nx ? x + 1 : 0;
			float a0 = (float)(x1 - x) * cell, a1 = hz[x1] - hz[x];
			float b1 = hz1[x] - hz[x], b2 = cell;
			float la = 1.0f / sqrtf(a0 * a0 + a1 * a1), lb = 1.0f / sqrtf(b1 * b1 + b2 * b2);
			a0 *= la, a1 *= la, b1 *= lb, b2 *= lb;
			// a = (a0, a1, 0), b = (0, b1, b2): their cross product
			float n0 = a1 * b2, n1 = -a0 * b2, n2 = a0 * b1;
			float k = L[0] * n0 + L[1] * n1 + L[2] * n2;
			k = k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
			u8 lit[4];
			for (int i = 0; i < 3; i++) {
				float v = d->base[i];
				if (!(k >= -5e-6f && k <= 5e-6f))      // 0x4d3eb0 (0x69db40, 0x69db3c): base only
					v += lc[i] * k;
				lit[i] = (u8)(int)(v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v);
			}
			lit[3] = (u8)(int)d->base[3];
			// row 0 takes its own light, a later row the one found at the row before
			memcpy(c, z == 0 ? lit : shade[x], 4);
			memcpy(shade[x], lit, 4);
		}
	}
	// one strip per row: (x, z), (x, z + 1), ...
	V* v = out;
	for (int z = 0; z < nz - 1; z++)
		for (int x = 0; x < nx; x++)
			for (int j = 0; j < 2; j++) {
				int zz = z + j;
				const u8* c = col[zz * nx + x];
				*v++ = (V){ S.origin[0] + (float)x * cell, S.origin[1] + S.h[zz * nx + x], S.origin[2] + (float)zz * cell,
				            0.0f, 0.0f, { c[0], c[1], c[2], c[3] }, { 0, 0, 0, 0 } };
			}
	GSPGPU_FlushDataCache(out, (u32)((u8*)v - (u8*)out));
	s_buf ^= 1;
	s_built = true;
}

static void unit3(float v[3])
{
	float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	l = l > 0.0f ? 1.0f / l : 0.0f;
	v[0] *= l, v[1] *= l, v[2] *= l;
}

static u8 clamp255(float v) { return (u8)(int)(v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v); }

// The flooded rooms' Object_Draw (0x4d1a40; 0x4d82b0 and 0x4d6b10 with the fixed light, 0x4e1c10
// with one texture over the area). A vertex in the flashlight's beam (0x4ca200) takes the light's
// colour x its strength there + the room's Ambient x 2 x 64, and a highlight (0x4d1810, 0x4d18f0)
// where the facet mirrors the light into the camera; every other vertex is a dark 19. The facet is
// the one at the row before (row 0: its own), as each row's near vertices are the last row's far
// ones. One strip for all the areas in view, joined by degenerate triangles.
static void room_build(const WaterInput* in)
{
	const RoomWater* d = S.in;
	bool fixed = d->flags & RW_FIXED, stretch = d->flags & RW_STRETCH;
	float cell = d->cell, alpha = d->alpha;
	float L[3] = { -0.7768225f, -0.2888876f, -0.559206f };
	float lc[3], amb[3], base_a = 255.0f;
	if (!fixed) {
		memcpy(L, in->flash_dir, sizeof L);
		unit3(L);
	}
	if (stretch) {
		base_a = 192.0f;                 // 0x89ed60
		if (!in->flash)
			S.alpha192 = true;           // 0x4e1c10 writes 192 over the 128 and nothing puts it back
		if (S.alpha192)
			alpha = 32.0f + 192.0f;
	}
	for (int i = 0; i < 3; i++) {
		lc[i] = fixed ? (float)d->light : (float)d->light * in->light[i];
		amb[i] = 2.0f * 64.0f * in->ambient[i];      // 0x945650 twice, 0x8966ac
	}
	float cam[3] = { in->cam[0], in->cam[1], in->cam[2] };
	unit3(cam);
	float cc = cosf(in->flash_cone), end2 = in->flash_end * in->flash_end;
	float k1 = in->flash_end > 0.0f ? 1.0f / in->flash_end : 0.0f, k2 = cc < 1.0f ? 1.0f / (1.0f - cc) : 0.0f;
	u8 base[4] = { 19, 19, 19, (u8)base_a };         // 0x89669c, 0x896c4c, 0x89ed54
	float su = 0.25f / d->tile;                      // 0x62bf7c

	V* out = s_verts[s_buf ^ 1];
	V* v = out;
	static u8 col[2][64][4];
	for (int n = 0; n < d->n_area; n++) {
		if (!(S.enabled >> n & 1))
			continue;
		const Area* ar = &d->area[n];
		int nx = ar->nx, nz = ar->nz;
		if (v - out + (nz - 1) * (nx + 1) * 2 > MAX_VERT)
			break;
		const float* h = &S.h[S.h0[n]];
		float ox = ar->loc[0], oy = ar->loc[1] + S.lift, oz = ar->loc[2];
		float uk = stretch ? 1.0f / (float)(nx - 1) : su, vk = stretch ? 1.0f / (float)(nz - 1) : su;
		float u0 = stretch ? 0.0f : S.uv[0], v0 = stretch ? 0.0f : S.uv[1];
		for (int z = 0; z < nz; z++) {
			const float* hz = &h[z * nx];
			const float* f0 = z ? hz - nx : hz;      // the facet's row and the next one
			u8 (*c)[4] = col[z & 1];
			float pz = oz + (float)z * cell;
			for (int x = 0; x < nx; x++) {
				float px = ox + (float)x * cell, py = oy + hz[x], k = 0.0f, N[3];
				bool have_n = false;
				if (!fixed && in->flash) {
					float r[3] = { px - in->flash_pos[0], py - in->flash_pos[1], pz - in->flash_pos[2] };
					float d2 = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
					float along = r[0] * L[0] + r[1] * L[1] + r[2] * L[2];
					if (d2 <= end2 && along > 0.0f && d2 > 0.0f && along * along > cc * cc * d2) {
						float dist = sqrtf(d2);
						k = (1.0f - dist * k1) * ((along / dist - cc) * k2);
					}
				}
				if (fixed || (k > 5e-6f && (stretch || hz[x] != 0.0f))) {
					int x1 = x + 1 < nx ? x + 1 : 0;
					float a0 = (float)(x1 - x) * cell, a1 = f0[x1] - f0[x];
					float b1 = f0[nx + x] - f0[x], b2 = cell;
					float la = 1.0f / sqrtf(a0 * a0 + a1 * a1), lb = 1.0f / sqrtf(b1 * b1 + b2 * b2);
					a0 *= la, a1 *= la, b1 *= lb, b2 *= lb;
					N[0] = a1 * b2, N[1] = -a0 * b2, N[2] = a0 * b1;
					have_n = true;
					if (fixed)
						k = L[0] * N[0] + L[1] * N[1] + L[2] * N[2];
				}
				if (!(k > 5e-6f)) {                  // 0x69db3c
					memcpy(c[x], base, 4);
					continue;
				}
				if (k > 1.0f)
					k = 1.0f;
				float s = 0.0f;
				if (have_n && (stretch || hz[x] != 0.0f)) {
					float q = 2.0f * fabsf(L[0] * N[0] + L[1] * N[1] + L[2] * N[2]);
					float R[3] = { q * N[0] - L[0], q * N[1] - L[1], q * N[2] - L[2] };
					unit3(R);
					float m = fabsf(R[0] * cam[0] + R[1] * cam[1] + R[2] * cam[2]);
					s = m < d->cut ? 0.0f : 1.0f - (1.0f - m) / (1.0f - d->cut);
				}
				for (int i = 0; i < 3; i++) {
					float q = lc[i] * k + amb[i];
					c[x][i] = clamp255((q < 0.0f ? 0.0f : q > 255.0f ? 255.0f : q) + s * d->spec[i]);
				}
				c[x][3] = clamp255(alpha + s * d->spec[3]);
			}
			if (!z)
				continue;
			u8 (*c0)[4] = col[(z - 1) & 1];
			for (int x = 0; x < nx; x++)
				for (int j = 0; j < 2; j++) {
					const u8* q = j ? c[x] : c0[x];
					V e = { ox + (float)x * cell, oy + (j ? hz : hz - nx)[x], pz - (j ? 0.0f : cell),
					        u0 + (float)x * uk, v0 + (float)(z - 1 + j) * vk, { q[0], q[1], q[2], q[3] }, { 0 } };
					if (!x && !j && v != out) {      // from the last strip's end to this one's start
						v[0] = v[-1];
						v[1] = e;
						v += 2;
					}
					*v++ = e;
				}
		}
	}
	S.n_vert = v - out;
	GSPGPU_FlushDataCache(out, (u32)((u8*)v - (u8*)out));
	s_buf ^= 1;
	s_built = true;
}

// The PC fades each vertex to grey 70 by its depth between the fog's start and end (D3D fog off);
// here the GPU's fog does the same per pixel from a table of that line.
static C3D_FogLut s_lut;
static float s_lut_key[4] = { -1.0f };

static void fog_lut(float fog_start, float fog_end, float near, float far)
{
	if (s_lut_key[0] == fog_start && s_lut_key[1] == fog_end && s_lut_key[2] == near && s_lut_key[3] == far)
		return;
	s_lut_key[0] = fog_start, s_lut_key[1] = fog_end, s_lut_key[2] = near, s_lut_key[3] = far;
	float k = fog_end - fog_start != 0.0f ? 1.0f / (fog_end - fog_start) : 1.0f;
	float data[256];
	for (int i = 0; i <= 128; i++) {
		float w = FogLut_CalcZ(i / 128.0f, near, far);
		float t = w < fog_start ? 0.0f : w >= fog_end ? 1.0f : (w - fog_start) * k;
		float v = 1.0f - t;              // the share of the water's own colour
		if (i < 128)
			data[i] = v;
		if (i > 0)
			data[i + 127] = v - data[i - 1];
	}
	FogLut_FromArray(&s_lut, data);
}

// HH_Class_Boat_Mask (Effect2 classes 22 and 23: 0x4e0600 sets the render states 0x4e00d0 /
// 0x4e0250, 0x4e0640 runs 0x4e02b0 while character 0x10b, the boat, exists). In the boat's bone 0
// frame it draws 8 strips of 4 quads at x 245 (0x89ded0) from z 1990 (0x89ded8) toward -2005
// (0x89dec8), with effect texture 0x14 (boatmask.tbn2: black, the hull's outline in its alpha),
// D3DRS_ZWRITEENABLE on, the alpha test above 0 and SRCALPHA / ONE blending: black added is
// nothing, so all it leaves is the hull's depth, and the lake behind it, drawn next with the Z test
// on, stays out of the boat. Each column's step in y and u is added to a running sum, so the strip
// runs y -392, -196, 196, 784, 1568 with u 0.4 to 0.9 (where 0x89def4 - 0x89dec4 over 4 would
// stop at 392 and u 0.6); u follows y in step either way, and the sheet's alpha outside its middle
// fifth is 0, so the hull lands at y -392..392 as the corners at 0x89dec0 say. The pack keeps that
// middle fifth only (u 0.4..0.6 is 0..1 of boatmask.t3x).
static void draw_boat_mask(const C3D_Mtx* proj, const C3D_Mtx* view)
{
	C3D_Mtx m;
	if (!s_mask_ok || !s_mask[0] || !s_mask[1] || !boat_mask_matrix(&m))
		return;
	const float x0 = 245.0f, y0 = -392.0f, z0 = 1990.0f;
	const float dy = (392.0f - -392.0f) / MASK_COLS;      // 0x89def4 - 0x89dec4
	const float dz = (-2005.0f - 1990.0f) / MASK_ROWS;    // 0x89dec8 - 0x89def8
	const float du = (0.6f - 0.4f) / MASK_COLS;           // 0x89df20 - 0x89df10
	const float dv = (1.0f - 0.0f) / MASK_ROWS;           // 0x89df24 - 0x89df14
	s_mask_buf ^= 1;
	V* v = s_mask[s_mask_buf];
	V* w = v;
	for (int r = 0; r < MASK_ROWS; r++) {
		float y = y0, u = 0.4f;
		for (int c = 0; c <= MASK_COLS; c++) {
			y += dy * c, u += du * c;                      // the running sums of 0x4e0480
			for (int k = 0; k < 2; k++) {
				float p[3] = { x0, y, z0 + (r + k) * dz };
				float q[3];
				for (int i = 0; i < 3; i++)
					q[i] = m.r[i].x * p[0] + m.r[i].y * p[1] + m.r[i].z * p[2] + m.r[i].w;
				*w++ = (V){ q[0], q[1], q[2], (u - 0.4f) / 0.2f, (r + k) * dv, { 0x80, 0x80, 0x80, 0xff }, { 0 } };
			}
		}
	}
	GSPGPU_FlushDataCache(v, (u32)((u8*)w - (u8*)v));
	s_bind(proj, view);
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_DEPTH);   // the added black left out: depth only
	C3D_AlphaTest(true, GPU_GREATER, 0);
	C3D_CullFace(GPU_CULL_NONE);                         // D3DRS_CULLMODE NONE
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
	C3D_TexEnv* env = C3D_GetTexEnv(0);                  // MODULATE TEXTURE, DIFFUSE for both
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_TexBind(0, &s_mask_tex);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, v, sizeof(V), 4, 0x3210);
	for (int r = 0; r < MASK_ROWS; r++)                  // D3DPT_TRIANGLESTRIP, 8 triangles a row
		C3D_DrawArrays(GPU_TRIANGLE_STRIP, r * (MASK_COLS + 1) * 2, (MASK_COLS + 1) * 2);
}

// The render states 0x4d0d70 (fog off) and 0x4ecc80 (the room's fog): SRCALPHA / INVSRCALPHA, the
// texture x the vertex colour x 2 (MODULATE2X), its alpha x the vertex alpha, no culling, the Z test
// without Z writes, the alpha test above 0.
static void room_draw(const C3D_Mtx* proj, const C3D_Mtx* view)
{
	if (!S.tex_name || S.n_vert < 3)
		return;
	s_bind(proj, view);
	bool fog = S.in->flags & RW_FOG;     // the room's colour and table are bound already
	C3D_FogGasMode(fog ? GPU_FOG : GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
	C3D_AlphaTest(true, GPU_GREATER, 0);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
	               GPU_ONE_MINUS_SRC_ALPHA);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
	C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_TexBind(0, &S.tex);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s_verts[s_buf], sizeof(V), 4, 0x3210);
	C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, S.n_vert);
	if (gpucost_on()) {
		C3D_Mtx pv;
		Mtx_Multiply(&pv, proj, view);
		const V* t = s_verts[s_buf];
		for (int i = 0; i + 2 < S.n_vert; i++)
			gpucost_tri(GC_WATER, &pv, &t[i].x, &t[i + 1].x, &t[i + 2].x, false);
	}
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);
}

void water_draw(const C3D_Mtx* proj, const C3D_Mtx* view, float fog_start, float fog_end, float near, float far)
{
	const WaterDef* d = S.def;
	if (S.in && S.show && s_built && s_bind && s_verts[0] && s_verts[1])
		room_draw(proj, view);
	if (!d || !S.show || !s_built || !s_bind || !s_verts[0] || !s_verts[1])
		return;
	// the mask first: the order of the PC's Effect2 list between classes 23 and 42 is not traced,
	// but the mask only keeps the lake out of the boat when it is drawn before it
	draw_boat_mask(proj, view);
	fog_lut(fog_start, fog_end, near, far);
	s_bind(proj, view);
	C3D_FogGasMode(GPU_FOG, GPU_PLAIN_DENSITY, false);
	C3D_FogColor(70u << 16 | 70u << 8 | 70u);
	C3D_FogLutBind(&s_lut);
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);   // D3DRS_ZWRITEENABLE 0
	C3D_AlphaTest(true, GPU_GREATER, 0);                 // ALPHAFUNC GREATER, ALPHAREF 0
	C3D_CullFace(GPU_CULL_NONE);
	if (d->blend)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		               GPU_ONE_MINUS_SRC_ALPHA);
	else
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_TexEnv* env = C3D_GetTexEnv(0);                  // stage 0 SELECTARG1 DIFFUSE, no texture
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, s_verts[s_buf], sizeof(V), 4, 0x3210);
	for (int z = 0; z < d->nz - 1; z++)
		C3D_DrawArrays(GPU_TRIANGLE_STRIP, z * d->nx * 2, d->nx * 2);
	if (gpucost_on()) {                  // debug.txt gpucost (gpucost.h)
		C3D_Mtx pv;
		Mtx_Multiply(&pv, proj, view);
		const V* v = s_verts[s_buf];
		for (int z = 0; z < d->nz - 1; z++)
			for (int i = 0; i + 2 < d->nx * 2; i++) {
				const V* t = &v[z * d->nx * 2 + i];
				gpucost_tri(GC_WATER, &pv, &t[0].x, &t[1].x, &t[2].x, false);
			}
	}
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

const char* water_status(void)
{
	if (!S.def && !S.in)
		return "water off";
	snprintf(s_status, sizeof s_status, "water %d%s %s w%d t%.0f", S.in ? S.in->cls : S.def->cls,
	         S.in && !S.tex_name ? " notex" : "", S.show ? "on" : "hid", S.waves,
	         S.timer);
	return s_status;
}
