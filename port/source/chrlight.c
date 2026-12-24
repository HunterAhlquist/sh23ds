#include "chrlight.h"
#include "stagefog.h"
#include "chr.h"
#include "textcache.h"
#include "profile.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// PC references (Director's Cut): light list 0xaac8f8 (12 x 0x98, PS2 LightWork.lights), setters
// 0x50cfa0 parallel, 0x50cff0 point, 0x50d0a0 fake point, 0x50d150 fake spot, 0x50d310 spot,
// scene setup 0x508a90, per-character fakes 0x5091c0, influence 0x50c3d0, extras 0x50ce10,
// constants 0x4fe4a0 (c47..c58 parallels, c63..c72 points, c73..c88 spots), material 0x501190
// (c43 diffuse, c44 ambient), ambient 0x50d950, shader 0x8a2ed8.
//
// The stages', the events' and the dark rooms' own lights come in once a frame through chrlight_frame
// and the calls after it (stagefog.c), and replace the record's in frame_list.
//
// What the port leaves out: per-primitive material colours (90% of the PC's character materials
// are diffuse 0.7 / ambient 0.3, which the port uses for all) and the shadow lights.

#define NSLOT 12
#define CL_LIGHTS 8                  // fragment lights 0..7 of the characters' own environment
#define CL_PAR 3                     // at most three parallels
#define CL_EXTRA 4                   // then points and spots, the flashlight in the last

#define FL_TOP (2.0f / 0.7f)         // the flashlight's most, twice full after the material's 0.7

enum { K_NONE, K_PARALLEL, K_POINT, K_SPOT };
enum { F_NONE, F_POINT, F_SPOT };

typedef struct {
	int kind, fake;
	float pos[3], dir[3], col[3];
	float start, end;                // falloff
	float f_a, f_b, f_ra, f_rb;      // UpdateFParam: linear in d and in 1/d
	float s_a, s_b;                  // spread
	float cone;                      // fake spot: cos of the edge
	C3D_LightLutDA da;
	C3D_LightLut sp;
	bool luts;
} Slot;

// What is set for one frame (0x47abb0 clears it), over the room record's lights.
static struct {
	bool dark, lamp;                 // a dark room; James has a flashlight that can work (0x508060)
	float beam;                      // the flashlight's colour (0x9456b0)
	int map_id;
	float view[3];                   // the direction it travels (0x8a2c00)
	struct { bool on; float dir[3], col[3]; } par[3];   // 1 and 2: 0x47b6c0, read by 0x47adf0
	int points;                      // the record's pointLNum as a stage wrote it, -1: as loaded
	bool spot, point[3];             // L.ev (0x47b040) and L.pt (0x47ae60) are set
	float refl[3];                   // the reflection light (0x50d3f0, list index 4)
} O = { .points = -1 };

static struct {
	C3D_LightEnv* env;               // own: the characters' light environment
	C3D_LightEnv* game;              // the game's (the map's flashlight), bound again afterwards
	C3D_LightEnv own;
	C3D_Light light[CL_LIGHTS];
	Slot s[NSLOT];
	int pt_at, pt_n;                 // the record's point lights in s
	Slot par[3];                     // the parallels put over s[2] and s[3] (0x47adf0) and in s[1]
	int next;                        // the index after the record's fake lights
	Slot ev, pt[3];                  // the event's or scene's spot and points
	Slot* list[NSLOT];               // this frame's list (frame_list)
	Slot fl;                         // the flashlight as a character spot (dark rooms)
	Slot flm;                        // the same through the masked shader (masked_slot)
	bool fl_masked;
	bool spot_set;                   // somebody but James had the scene's spot this frame
	bool active, james_light;
	C3D_Mtx view;
	float amb[3], bright, level;
	float amb_now[3];                // the last character's, after its stage's hook (stagefog_chara)
	ChrFlash flash;
	int used;
	char status[96];
} L;

static void falloff(Slot* s, float start, float end)
{
	// 0x50cff0: f_a / f_b fall linearly from 1 at start to 0 at end, f_ra / f_rb in 1/d
	s->start = start, s->end = end;
	float k = (start - end) != 0.0f ? 1.0f / (start - end) : 0.0f;
	s->f_a = k, s->f_b = -(k * end);
	s->f_rb = k * start, s->f_ra = -(k * start * end);
}

static float clamp01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }

static float da_func(float d, float ra, float rb)
{
	return d <= 1.0f ? clamp01(ra + rb) : clamp01(ra / d + rb);
}

// spot LUT: clamp(cos * s_a + s_b) over -1..1 (LightLut_FromFunc passes one parameter)
static float s_lut_sb;
static float spot_func(float x, float sa) { return clamp01(x * sa + s_lut_sb); }

static float lut_nl(float x, float unused)
{
	(void)unused;
	return x < 0.0f ? 0.0f : x;
}

static void spot_lut(C3D_LightLut* lut, float sa, float sb)
{
	s_lut_sb = sb;
	LightLut_FromFunc(lut, spot_func, sa, true);
}

static void slot_luts(Slot* s)
{
	if (s->kind != K_POINT && s->kind != K_SPOT)
		return;
	float end = s->end > s->start + 1.0f ? s->end : s->start + 1.0f;
	LightLutDA_Create(&s->da, da_func, 0.0f, end, s->f_ra, s->f_rb);
	if (s->kind == K_SPOT)
		spot_lut(&s->sp, s->s_a, s->s_b);
	s->luts = true;
}

static float max3(const float* c) { return c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]); }
static float intensity(const float* c) { return fabsf(0.3f * c[0] + 0.6f * c[1] + 0.1f * c[2]); }

// The characters have a light environment of their own, their lights packed from light 0 with no
// gaps. They used to share the game's, after its flashlight in light 0: on a console the room's
// lights then turned the characters black (ambient included) while Azahar lit them, one light
// alone or none worked. The PICA evaluates the enabled lights in their permutation order, and with
// gaps and a foreign light 0 (spot and distance attenuation on, though switched off) that order and
// the per-light settings no longer lined up the way Azahar assumes. Packed, light i is always the
// i-th one evaluated.
void chrlight_init(C3D_LightEnv* env)
{
	memset(&L, 0, sizeof L);
	L.game = env;
	L.env = &L.own;
	C3D_LightEnvInit(&L.own);
	for (int i = 0; i < CL_LIGHTS; i++) {
		C3D_LightInit(&L.light[i], L.env);
		C3D_LightEnable(&L.light[i], false);
	}
	// the map's flashlight has no diffuse colour, so a diffuse material only affects these lights
	static const C3D_Material mat = {
		{ 1.0f, 1.0f, 1.0f },   // ambient (the environment ambient carries the PC's product)
		{ 0.7f, 0.7f, 0.7f },   // diffuse: the usual character material (c43)
		{ 1.0f, 1.0f, 1.0f },   // specular0 (the map's flashlight)
		{ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f },
	};
	C3D_LightEnvMaterial(L.env, &mat);
	static C3D_LightLut d0;              // N . L for set_masked's specular output
	LightLut_FromFunc(&d0, lut_nl, 0.0f, true);
	C3D_LightEnvLut(L.env, GPU_LUT_D0, GPU_LUTINPUT_LN, true, &d0);
	L.fl.kind = K_SPOT;
}

void chrlight_load(const char* pack_dir, const char* map, const char* variant)
{
	memset(L.s, 0, sizeof L.s);
	L.pt_at = L.pt_n = 0;
	L.next = 2;
	O.points = -1;
	for (int i = 0; i < NSLOT; i++)
		L.list[i] = &L.s[i];
	char path[160];
	snprintf(path, sizeof path, "%s/chrlight.txt", pack_dir);
	const char* text = text_cached(path);   // read once: this runs on every tile change
	if (!text)
		return;
	static char line[4096], best[4096];
	best[0] = 0;
	size_t maplen = strlen(map);
	while (text_next_line(&text, line, sizeof line)) {
		char name[16], var[16];
		if (line[0] == '#' || strncmp(line, map, maplen) || line[maplen] != ' ' ||
		    sscanf(line, "%15s %15s", name, var) != 2 || strcmp(name, map))
			continue;
		if (!strcmp(var, variant)) {
			strcpy(best, line);
			break;
		}
		if (!strcmp(var, "-"))
			strcpy(best, line);
	}
	if (!best[0])
		return;
	char* p = best;
	for (int i = 0; i < 3; i++) {           // skip name, variant, glb
		while (*p && *p != ' ') p++;
		while (*p == ' ') p++;
	}
	float v[512];
	int n = 0;
	while (n < 512) {
		char* e;
		v[n] = strtof(p, &e);
		if (e == p)
			break;
		p = e;
		n++;
	}
	if (n < 22)
		return;
	const float* q = v;
	for (int i = 1; i <= 3; i++, q += 6) {  // 0x50cfa0
		Slot* s = &L.s[i];
		if (q[3] == 0.0f && q[4] == 0.0f && q[5] == 0.0f)
			continue;
		s->kind = K_PARALLEL;
		memcpy(s->dir, q, 3 * sizeof(float));
		memcpy(s->col, q + 3, 3 * sizeof(float));
	}
	int ns = (int)q[0], np = (int)q[1], nfp = (int)q[2], nfs = (int)q[3];
	q += 4;
	int at = 5, fake_at = 2;
	for (int i = 0; i < ns && q + 14 <= v + n; i++, q += 14) {   // 0x50d310, from index 5
		if (at >= NSLOT)
			break;
		Slot* s = &L.s[at++];
		s->kind = K_SPOT;
		memcpy(s->pos, q, 3 * sizeof(float));
		memcpy(s->dir, q + 3, 3 * sizeof(float));
		memcpy(s->col, q + 6, 3 * sizeof(float));
		const float* sv = q + 10;
		falloff(s, sv[2], sv[3]);
		s->s_a = 1.0f, s->s_b = sv[0] * -0.8f;
	}
	L.pt_at = at, L.pt_n = np;
	for (int i = 0; i < np + nfp && q + 9 <= v + n; i++, q += 9) {
		bool fake = i >= np;
		int idx = fake ? fake_at++ : at++;           // fake points overwrite from index 2 (0x508f8d)
		if (idx >= NSLOT)
			continue;
		Slot* s = &L.s[idx];
		memset(s, 0, sizeof *s);
		s->kind = fake ? K_PARALLEL : K_POINT;
		s->fake = fake ? F_POINT : F_NONE;
		memcpy(s->pos, q, 3 * sizeof(float));
		memcpy(s->col, q + 3, 3 * sizeof(float));
		falloff(s, q[7], q[8]);
	}
	for (int i = 0; i < nfs && q + 12 <= v + n; i++, q += 12) {   // 0x50d150, after the fake points
		int idx = fake_at++;
		if (idx >= NSLOT)
			continue;
		Slot* s = &L.s[idx];
		memset(s, 0, sizeof *s);
		s->kind = K_PARALLEL;
		s->fake = F_SPOT;
		memcpy(s->pos, q, 3 * sizeof(float));
		memcpy(s->dir, q + 3, 3 * sizeof(float));
		memcpy(s->col, q + 6, 3 * sizeof(float));
		falloff(s, q[10], q[11]);
		float c = q[9];
		float k = (1.0f - c) != 0.0f ? 1.0f / (1.0f - c) : 0.0f;
		s->s_a = k, s->s_b = -(k * c);
	}
	L.next = fake_at;
	for (int i = 0; i < NSLOT; i++)
		slot_luts(&L.s[i]);
}

static void masked_slot(Slot* s, float cone);

void chrlight_frame(const RoomEnv* e, const float view[3], bool lamp)
{
	int points = O.points;               // a stage's count stays in the record until it writes another
	memset(&O, 0, sizeof O);
	O.points = points;
	O.dark = e->dark;
	O.lamp = lamp;
	O.beam = env_flash_colour(e);
	O.map_id = e->map_id;
	memcpy(O.view, view, sizeof O.view);
	memcpy(O.refl, view, sizeof O.refl);
}

void chrlight_set_parallel(int n, const float dir[3], const float col[3])
{
	if (n < 1 || n > 2)
		return;
	O.par[n].on = true;
	memcpy(O.par[n].dir, dir, sizeof O.par[n].dir);
	memcpy(O.par[n].col, col, sizeof O.par[n].col);
}

void chrlight_set_points(int n) { O.points = n; }

void chrlight_set_spot(const ChrSpot* s)
{
	Slot* e = &L.ev;
	memcpy(e->pos, s->pos, sizeof e->pos);
	memcpy(e->dir, s->dir, sizeof e->dir);
	memcpy(e->col, s->col, sizeof e->col);
	masked_slot(e, s->cone);
	falloff(e, s->start, s->end);        // for its influence; the pixel shaders leave it out
	O.spot = true;
}

void chrlight_set_point(int i, const float pos[3], const float col[3], float start, float end)
{
	if (i < 0 || i > 2)
		return;
	Slot* s = &L.pt[i];
	memcpy(s->pos, pos, sizeof s->pos);
	memcpy(s->col, col, sizeof s->col);
	if (!s->luts || fabsf(s->start - start) > 1.0f || fabsf(s->end - end) > 1.0f) {
		s->kind = K_POINT;
		falloff(s, start, end);
		slot_luts(s);
	}
	O.point[i] = true;
}

static Slot* parallel(Slot* s, const float* dir, const float* col, float k)
{
	s->kind = K_PARALLEL;
	s->fake = F_NONE;
	for (int i = 0; i < 3; i++)
		s->dir[i] = dir[i], s->col[i] = col[i] * k;
	return s;
}

// The list 0x508a90 fills for a frame, in its order: the record's lights with the replaced ones over
// them. A fake light takes index 2 or 3 after 0x47adf0 has, so it wins there.
static void frame_list(void)
{
	static const float one[3] = { 1.0f, 1.0f, 1.0f };
	for (int i = 0; i < NSLOT; i++) {
		L.list[i] = &L.s[i];
		if (O.points >= 0 && i >= L.pt_at + O.points && i < L.pt_at + L.pt_n && L.s[i].kind == K_POINT)
			L.list[i] = NULL;
	}
	for (int n = 1; n < 3; n++)
		if (O.par[n].on && !L.s[n + 1].fake)
			L.list[n + 1] = parallel(&L.par[n], O.par[n].dir, O.par[n].col, 1.0f);
	if (O.spot)
		L.list[0] = &L.ev;
	int at = L.next;                     // over the record's parallels when it has no fake lights
	for (int i = 0; i < 3; i++)
		if (O.point[i] && at < NSLOT)
			L.list[at++] = &L.pt[i];
	// 0x50a7d0: a dark room with the flashlight off and light 1 its own gets a grey light along the
	// camera's view, 0.3 x the level, through the same 0x47b6c0
	if (O.dark && !L.flash.on && !O.par[1].on && L.level > 0.0f && L.list[2] == &L.s[2] && !L.s[2].fake)
		L.list[2] = parallel(&L.par[1], O.view, one, env_flash_off_fill(O.map_id, L.level));
}

void chrlight_set_reflection(const float dir[3]) { memcpy(O.refl, dir, sizeof O.refl); }

void chrlight_begin(const C3D_Mtx* view, const float ambient[3], float level, float bright, const ChrFlash* fl)
{
	L.active = true;
	L.view = *view;
	L.bright = bright;
	chr_light_range(2);
	float lv = level > 1.0f ? 1.0f : level;
	for (int i = 0; i < 3; i++)        // 0x50d950 x material ambient 0.3 (0x501190)
		L.amb[i] = (2.1f * ambient[i] + 0.3f * lv) * 0.3f * bright;
	L.flash = *fl;
	L.level = level;
	L.spot_set = false;
	frame_list();
	if (fl->on) {
		Slot* s = &L.fl;
		memcpy(s->pos, fl->pos, sizeof s->pos);
		memcpy(s->dir, fl->dir, sizeof s->dir);
		// a gunshot's flash adds 7 x its value to the beam (0x5083f0, 0x508690), which is then no longer
		// the grey 7 that has a shader of its own (0x4fe4a0)
		bool gun = fl->gun > 0.001f;
		L.fl_masked = (env_ps2_flashlight() || gun) && !fl->room;
		if (L.fl_masked) {
			// EE leaves 0x4fee4e's colour, 1.75 x (1 - 0.8 x cos 45), for the shader that multiplies by 8,
			// and has 0.7 for the 0.125 that any other colour is scaled by
			s->col[0] = s->col[1] = s->col[2] =
				gun ? 7.0f * (1.0f + fl->gun) * (env_ps2_flashlight() ? 5.6f : 1.0f) : 6.08f;
			masked_slot(&L.flm, fl->cone);
			memcpy(L.flm.pos, s->pos, sizeof s->pos), memcpy(L.flm.dir, s->dir, sizeof s->dir);
			memcpy(L.flm.col, s->col, sizeof s->col);
		} else if (s->start != fl->start || s->end != fl->end || s->cone != fl->cone) {
			falloff(s, fl->start, fl->end);
			s->cone = fl->cone;
			// 7 x (cos - 0.8 x the cone's), against the colour set_extra stops at
			s->s_a = 7.0f / FL_TOP;
			s->s_b = -0.8f * cosf(fl->cone) * s->s_a;
			slot_luts(s);
		}
		if (!L.fl_masked)
			s->col[0] = s->col[1] = s->col[2] = 7.0f;    // SpotCol0
	}
}

static void set_parallel(C3D_Light* g, const float* dir, const float* col)
{
	// the light travels along dir; a PICA directional light gives the direction towards the light
	C3D_FVec d = Mtx_MultiplyFVec4(&L.view, FVec4_New(-dir[0], -dir[1], -dir[2], 0.0f));
	C3D_LightPosition(g, &d);
	chr_light_color(g, col[0] * L.bright, col[1] * L.bright, col[2] * L.bright, 0.7f);
	C3D_LightSpotEnable(g, false);
	C3D_LightDistAttnEnable(g, false);
	C3D_LightEnable(g, true);
}

static void set_extra(C3D_Light* g, Slot* s, float k)
{
	C3D_FVec p = Mtx_MultiplyFVec4(&L.view, FVec4_New(s->pos[0], s->pos[1], s->pos[2], 1.0f));
	C3D_LightPosition(g, &p);
	// the flashlight keeps the doubled range's ceiling (2 after the 0.7 material) in either range,
	// as it has always been drawn here
	float c[3], cap = s == &L.fl ? FL_TOP : 1e9f;
	for (int i = 0; i < 3; i++)
		c[i] = s->col[i] * k * L.bright < cap ? s->col[i] * k * L.bright : cap;
	chr_light_color(g, c[0], c[1], c[2], 0.7f);
	C3D_LightDistAttn(g, &s->da);
	C3D_LightDistAttnEnable(g, true);
	bool spot = s->kind == K_SPOT;
	C3D_LightSpotEnable(g, spot);
	if (spot) {
		C3D_FVec d = Mtx_MultiplyFVec4(&L.view, FVec4_New(s->dir[0], s->dir[1], s->dir[2], 0.0f));
		C3D_LightSpotDir(g, d.x, d.y, d.z);
		C3D_LightSpotLut(g, &s->sp);
	}
	C3D_LightEnable(g, true);
}

// The spot at index 0 as the character pixel shaders draw it (0x8a41e0, 0x8a42a8, 0x8a4370, 0x8a4438):
// N . L x (cos - 0.8 x the cone's) x the colour, with no falloff and no material, times the texture's
// alpha. The specular output carries it, for chr_draw's combiner to do the last (chr_light_masked).
// The PC's flashlight has a shader of its own (0x8a4500: grey 7 with a cone of 45 degrees), with the
// falloff and without the texture's alpha, which is set_extra's; Enhanced Edition's
// PS2FlashlightBrightness (Patches/EnhancedFlashlight.cpp, zlib licence) draws it with 0x8a4438.
static void masked_slot(Slot* s, float cone)
{
	float sb = cosf(cone) * -0.8f, k = 1.0f / (1.0f + sb);   // 1 in the middle, for the LUT's sake
	if (s->luts && s->s_a == k)
		return;
	s->kind = K_SPOT;
	s->s_a = k, s->s_b = sb * k;
	spot_lut(&s->sp, s->s_a, s->s_b);
	s->luts = true;
}

static float masked_top(const Slot* s) { return max3(s->col) / s->s_a; }

static void set_masked(C3D_Light* g, Slot* s)
{
	C3D_FVec p = Mtx_MultiplyFVec4(&L.view, FVec4_New(s->pos[0], s->pos[1], s->pos[2], 1.0f));
	C3D_FVec d = Mtx_MultiplyFVec4(&L.view, FVec4_New(s->dir[0], s->dir[1], s->dir[2], 0.0f));
	C3D_LightPosition(g, &p);
	chr_light_color(g, 0.0f, 0.0f, 0.0f, 0.7f);
	float k = L.bright / (s->s_a * (float)chr_light_range_now()), c[3];
	for (int i = 0; i < 3; i++)
		c[i] = clamp01(s->col[i] * k);
	C3D_LightSpecular0(g, c[0], c[1], c[2]);
	C3D_LightDistAttnEnable(g, false);
	C3D_LightSpotEnable(g, true);
	C3D_LightSpotDir(g, d.x, d.y, d.z);
	C3D_LightSpotLut(g, &s->sp);
	C3D_LightEnable(g, true);
}

// Whether a spot's light reaches a character standing at pos (900 tall and wide enough about its
// middle): one outside it does without the light.
static bool in_spot(const Slot* s, const float pos[3])
{
	float d[3] = { pos[0] - s->pos[0], pos[1] - 900.0f - s->pos[1], pos[2] - s->pos[2] };
	float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	float n = sqrtf(s->dir[0] * s->dir[0] + s->dir[1] * s->dir[1] + s->dir[2] * s->dir[2]);
	if (l < 1100.0f || n <= 0.0f)
		return true;
	float c = (d[0] * s->dir[0] + d[1] * s->dir[1] + d[2] * s->dir[2]) / (l * n);
	return acosf(c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c) < acosf(-s->s_b / s->s_a) + asinf(1000.0f / l);
}

static void norm(float* v)
{
	float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 0.0f)
		v[0] /= l, v[1] /= l, v[2] /= l;
}

// 0x5091c0: a fake light becomes a parallel light from its position towards the character
static bool fake_light(const Slot* s, const float* c, float* dir, float* col)
{
	float d[3] = { c[0] - s->pos[0], c[1] - s->pos[1], c[2] - s->pos[2] };
	float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	float k = clamp01(dist * s->f_a + s->f_b);
	bool vertical_dropped = false;
	memcpy(dir, d, sizeof d);
	if (s->fake == F_SPOT) {
		// the PC flattens the direction onto the dominant horizontal plane
		if (d[1] * d[1] <= d[0] * d[0] || d[1] * d[1] <= d[2] * d[2]) {
			dir[1] = 0.0f;
		} else {
			dir[2] = 0.0f;
			vertical_dropped = true;
		}
		norm(dir);
		float sd[3] = { s->dir[0], vertical_dropped ? s->dir[1] : 0.0f, vertical_dropped ? 0.0f : s->dir[2] };
		norm(sd);
		k *= clamp01((sd[0] * dir[0] + sd[1] * dir[1] + sd[2] * dir[2]) * s->s_a + s->s_b);
	} else {
		norm(dir);
	}
	if (k < 1e-5f)
		return false;
	col[0] = s->col[0] * k, col[1] = s->col[1] * k, col[2] = s->col[2] * k;
	return true;
}

// The light of the highlights (chr_light_gloss), after the character's others: the Fresnel table goes by
// the last one. It costs a light more and two cycles a light on the parts that have a highlight, so
// the low quality level does without.
static void set_gloss(void)
{
	const float* dir = O.refl;           // 0x50c360: no direction (many records' light 2) is the view's
	if (dir[0] == 0.0f && dir[1] == 0.0f && dir[2] == 0.0f)
		dir = O.view;
	bool none = dir[0] == 0.0f && dir[1] == 0.0f && dir[2] == 0.0f;   // it would turn the part black
	if (none || L.used >= CL_LIGHTS || profile_chr_point_lights() < CL_EXTRA) {
		chr_light_gloss(NULL, NULL, 0.0f);
		return;
	}
	C3D_Light* g = &L.light[L.used];
	set_parallel(g, dir, (const float[3]){ 0.0f, 0.0f, 0.0f });
	C3D_LightEnable(g, false);
	chr_light_gloss(L.env, g, L.bright);
}

typedef struct { Slot* s; float influence; } Pick;

static int by_influence(const void* a, const void* b)
{
	float x = ((const Pick*)a)->influence, y = ((const Pick*)b)->influence;
	return x < y ? 1 : x > y ? -1 : 0;
}


static const float* s_stands;            // chrlight_stands

void chrlight_stands(const float* pos) { s_stands = pos; }

void chrlight_at(const float pos[3], bool james)
{
	const float* stands = s_stands ? s_stands : pos;
	s_stands = NULL;
	if (!L.active)
		return;
	C3D_LightEnvBind(L.env);             // (a scene's own lights may have been bound meanwhile)
	// parallels (UpdateParallels, at most three here): record lights 1..3 and the fakes
	float pdir[CL_PAR][3], pcol[CL_PAR][3];
	int g = 0;
	// 0x508060: James in a dark room takes 0.075 (0x6c0754) of his own beam, or of the event's spot in
	// its place, as a parallel light against its direction (index 1, which no dark room's record fills)
	// (in a lit room he sets none, and keeps what the one drawn before him had)
	bool spot = O.spot && (!james || (O.dark ? !O.lamp : L.spot_set));
	L.spot_set |= spot && !james;
	// A gunshot's flash is 7 x its value more, and comes without the flashlight too.
	bool gun = O.dark && L.flash.gun > 0.001f;
	if (james && O.dark && ((O.lamp && (O.spot || L.flash.on)) || gun) && !L.flash.room) {
		for (int i = 0; i < 3; i++) {
			pdir[0][i] = -(O.spot ? L.ev.dir[i] : L.flash.dir[i]);
			pcol[0][i] = (O.spot ? L.ev.col[i] : O.beam) * 0.075f + (gun ? 7.0f * L.flash.gun : 0.0f);
		}
		norm(pdir[0]);
		g = 1;
	}
	for (int i = 1; i < NSLOT && g < CL_PAR; i++) {
		Slot* s = L.list[i];
		if (!s || s->kind != K_PARALLEL || intensity(s->col) == 0.0f)
			continue;
		if (s->fake) {
			if (fake_light(s, pos, pdir[g], pcol[g]))
				g++;
		} else {
			memcpy(pdir[g], s->dir, sizeof pdir[g]);
			memcpy(pcol[g], s->col, sizeof pcol[g]);
			g++;
		}
	}
	float amb[3] = { L.amb[0], L.amb[1], L.amb[2] };
	stagefog_chara(O.map_id, stands, amb, pcol, g);
	memcpy(L.amb_now, amb, sizeof L.amb_now);
	// points and spots by influence (0x50c3d0 with the character radius 800, 0x50ce10)
	Pick pick[NSLOT];
	int n = 0;
	for (int i = 0; i < NSLOT; i++) {
		Slot* s = L.list[i];
		if (!s || s == &L.ev || (s->kind != K_POINT && s->kind != K_SPOT))
			continue;
		float d[3] = { pos[0] - s->pos[0], pos[1] - s->pos[1], pos[2] - s->pos[2] };
		float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		float f = clamp01((dist - 800.0f) * s->f_a + s->f_b);
		pick[n].s = s;
		pick[n].influence = f * intensity(s->col);
		n++;
	}
	qsort(pick, n, sizeof pick[0], by_influence);
	bool fl = L.flash.on && !O.spot && (!james || L.flash.room);   // a room's spot lights James (0x508060)
	bool gloss = spot || fl;             // only the shaders of a spot draw the highlights (0x501190)
	Slot* masked = spot ? &L.ev : fl && L.fl_masked ? &L.flm : NULL;
	fl = fl && !masked;
	if (masked && !in_spot(masked, pos))
		masked = NULL;
	int room = CL_EXTRA - (fl || masked ? 1 : 0);
	if (room > profile_chr_point_lights())   // fewer on the low quality level (profile.c)
		room = profile_chr_point_lights();
	Slot* ex[CL_EXTRA];
	int e = 0;
	for (int i = 0; i < n && e < room; i++)
		if (pick[i].influence > 0.0f)
			ex[e++] = pick[i].s;
	// 0x8a2ed8 sums the lights unclamped: a record light over the doubled range (ap50's red one at
	// 5 x the brightness x the 0.7 material) gets the quadrupled one (chr_light_range)
	float top = 0.0f;
	for (int i = 0; i < g; i++)
		top = max3(pcol[i]) > top ? max3(pcol[i]) : top;
	for (int i = 0; i < e; i++)
		top = max3(ex[i]->col) > top ? max3(ex[i]->col) : top;
	if (masked && masked_top(masked) > 0.7f * top)   // it has no material colour
		top = masked_top(masked) / 0.7f;
	chr_light_range(top * L.bright * 0.7f > 2.0f ? 4 : 2);
	chr_light_ambient(L.env, amb[0], amb[1], amb[2]);
	for (int i = 0; i < g; i++)
		set_parallel(&L.light[i], pdir[i], pcol[i]);
	for (int i = 0; i < e; i++)          // packed after the parallels: lights g, g + 1, ...
		set_extra(&L.light[g + i], ex[i], 1.0f);
	if (fl)
		set_extra(&L.light[g + e++], &L.fl, 1.0f);
	if (masked)
		set_masked(&L.light[g + e++], masked);
	chr_light_masked(masked != NULL);
	for (int i = g + e; i < CL_LIGHTS; i++)
		C3D_LightEnable(&L.light[i], false);
	L.used = g + e;
	if (gloss)
		set_gloss();
	else
		chr_light_gloss(NULL, NULL, 0.0f);
	snprintf(L.status, sizeof L.status, "chr lights %d par %d extra x%d amb %.2f %.2f %.2f", g, e, chr_light_range_now(),
	         amb[0], amb[1], amb[2]);
}

// Port only, no PC counterpart (port/STATUS.md section 3): one more point light for the character
// chrlight_at set up last, in the next free light. Pyramid Head behind the bars gets a red one
// behind him (enemy.c red_bars_glow).
void chrlight_add_point(const float pos[3], const float col[3], float start, float end)
{
	static Slot rim;
	if (!L.active || L.used >= CL_LIGHTS)
		return;
	if (!rim.luts || rim.start != start || rim.end != end) {
		rim.kind = K_POINT;
		falloff(&rim, start, end);
		slot_luts(&rim);
	}
	memcpy(rim.pos, pos, sizeof rim.pos);
	memcpy(rim.col, col, sizeof rim.col);
	set_extra(&L.light[L.used++], &rim, 1.0f);
	chr_light_gloss(NULL, NULL, 0.0f);   // its light would no longer be the last
}

void chrlight_ambient_scale(float k)
{
	if (L.active)
		chr_light_ambient(L.env, L.amb_now[0] * k, L.amb_now[1] * k, L.amb_now[2] * k);
}

void chrlight_end(void)
{
	if (!L.active)
		return;
	for (int i = 0; i < CL_LIGHTS; i++)
		C3D_LightEnable(&L.light[i], false);
	C3D_LightEnvAmbient(L.env, 0.0f, 0.0f, 0.0f);
	C3D_LightEnvBind(L.game);
	chr_light_masked(false);
	chr_light_gloss(NULL, NULL, 0.0f);
	chr_light_range(2);                  // the scenes' own lights and the item viewer use the default
	L.active = false;
}

bool chrlight_lit(const float pos[3])
{
	// 0x50c3d0: the falloff past the model's radius times the light's intensity (field 2 of the pick,
	// which 0x50bda0 sorts by and 0x507f00 keeps); 0x507e00 wants it over 0x8a2b60 (0.1)
	float best = 0.0f;
	for (int i = 0; i < NSLOT; i++) {
		const Slot* s = L.list[i];
		if (!s || (s->kind != K_POINT && s->kind != K_SPOT))
			continue;
		float d[3] = { pos[0] - s->pos[0], pos[1] - s->pos[1], pos[2] - s->pos[2] };
		float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		float f = clamp01((dist - 800.0f) * s->f_a + s->f_b) * intensity(s->col);
		best = f > best ? f : best;
	}
	return best - 0.1f > 0.0f;
}

const char* chrlight_status(void) { return L.status[0] ? L.status : "chr lights -"; }
