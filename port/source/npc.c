// The characters the stages and programs place in play (npc.h). Each motion is one record of the
// kind's motion table (id, frames, speed, start, end, loop), written by tools/sh2conv/motion.py as
// pack/chr/<folder>/<file>.s3a with the frames start..end of the .anm the placing code loaded.
#include "npc.h"
#include "chr.h"
#include "chrlight.h"
#include "demo.h"
#include "events.h"
#include "playtest.h"
#include "stereo.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PACK_DIR "sdmc:/3ds/sh23ds"
#define NPC_MAX 4

// The kinds' models (the file lists' .mdl, data/chr/<folder>/<name>.mdl)
static const struct { int kind; const char* folder; const char* model; } s_kinds[] = {
	{ 0x104, "lau", "lau" },          // Laura
	{ 0x106, "mar", "hhh_mar" },      // Maria (hhh)
	{ 0x107, "agl", "agl" },          // Angela
	{ 0x108, "edi", "hhh_edi" },      // Eddie (hhh)
	{ 0x109, "mry", "mry" },          // Mary
};

// The motions: the setters' tables (Laura 0x540ab0 at 0x6e696c, Maria 0x540cf0 at 0x6e7728, Angela
// 0x5407c0 at 0x6e5c20, Eddie 0x540650 at 0x6e4f58, Mary 0x53a990 at 0x6d50cc). speed is the record's,
// played as demo.c plays them (speed / 2048 frames a 30 fps frame); loop 0 holds the last frame.
// stage is set where the same id comes from each stage's own file list (Mary's endings).
static const struct { int kind, motion, stage; const char* file; short speed; bool loop; } s_motions[] = {
	{ 0x104, 0xb55, 0, "lau_b55", 2048, true },        // 0x593d70, demo/hei_lau
	{ 0x106, 0xd49, 0, "hhh_mar_s3", 2048, true },     // 0x58ef90, demo/mar_hagureru: the day room bed
	{ 0x106, 0xd4a, 0, "hhh_mar_d4a", 384, false },    // 0x582750, demo/mar_ikiteruka
	{ 0x106, 0xd4b, 0, "hhh_mar_d4b", 768, true },     // 0x582bd0, demo/mar_ikiteruka: the cell
	{ 0x107, 0xf3d, 0, "agl_f3d", 2048, true },        // 0x59fd30, demo/haka_agl: before the mirror
	{ 0x107, 0xf3e, 0, "agl_f3e", 2048, true },        // 0x59fd30, 0x59f670: at the grave
	{ 0x107, 0xf3f, 0, "agl_f3f", 2048, true },        // 0x580e30, demo/papa_agl
	{ 0x107, 0xf41, 0, "agl_f41", 128, false },        // 0x575630, demo/fire_agl: up the stairs
	{ 0x108, 0x12c1, 0, "edi_12c1", 512, true },       // 0x59d120, demo/gero_edi
	{ 0x108, 0x12c2, 0, "edi_12c2", 512, true },       // 0x591dd0, demo/bp_edi_2
	{ 0x108, 0x12c3, 0, "edi_12c3", 2048, true },      // 0x57f480, demo/killer_edi_e
	{ 0x109, 0xffb, 48, "mry_ffb_48", 2048, true },    // 0x440350, demo/mry_yarinaoshi_a
	{ 0x109, 0xffc, 49, "mry_ffc_49", 2048, true },    // 0x4410d0, demo/mar_isho_a
	{ 0x109, 0xffb, 50, "mry_ffb_50", 2048, true },    // 0x43f500, demo/jisatsu_a
	{ 0x109, 0xffb, 51, "mry_ffb_51", 2048, true },    // 0x574c80, demo/fukatsu_a
};

typedef struct {
	bool on, loaded, failed;
	int kind, motion, m;              // m: s_motions index
	float pos[3], yaw, t;             // t: 30 fps frames since the motion started
	Character chr;
	Anim anim;
} Npc;

static Npc s_npc[NPC_MAX];
static int s_stage = -1;

static void npc_free(Npc* n)
{
	if (n->loaded) {
		chr_free(&n->chr);
		anim_free(&n->anim);
	}
	memset(n, 0, sizeof *n);
}

static Npc* find(int kind)
{
	for (int i = 0; i < NPC_MAX; i++)
		if (s_npc[i].on && s_npc[i].kind == kind)
			return &s_npc[i];
	return NULL;
}

static void new_stage(void)
{
	int st = ev_stage();
	if (st != s_stage) {
		s_stage = st;
		npc_clear();
	}
}

void npc_clear(void)
{
	for (int i = 0; i < NPC_MAX; i++)
		npc_free(&s_npc[i]);
}

bool npc_here(int kind) { return find(kind) != NULL; }

void npc_delete(int kind)
{
	Npc* n = find(kind);
	if (n)
		npc_free(n);
}

void npc_place(int kind, int motion, const float pos[3], float yaw)
{
	new_stage();
	int m = -1, st = ev_stage();
	for (int i = 0; i < (int)(sizeof s_motions / sizeof s_motions[0]); i++)
		if (s_motions[i].kind == kind && s_motions[i].motion == motion &&
		    (!s_motions[i].stage || s_motions[i].stage == st)) {
			m = i;
			break;
		}
	if (m < 0)
		return;
	Npc* n = find(kind);
	if (n && n->m != m) {              // another motion: another file
		npc_free(n);
		n = NULL;
	}
	if (!n) {
		for (int i = 0; i < NPC_MAX && !n; i++)
			if (!s_npc[i].on)
				n = &s_npc[i];
		if (!n)
			return;
		n->on = true;
		n->kind = kind;
		n->m = m;
	}
	n->motion = motion;
	n->t = 0.0f;
	memcpy(n->pos, pos, sizeof n->pos);
	n->yaw = yaw;
	if (playtest_active())
		playtest_log("npc: %#x motion %#x at %.0f %.0f %.0f", kind, motion, pos[0], pos[1], pos[2]);
}

static bool load(Npc* n)
{
	const char* folder = NULL;
	const char* model = NULL;
	for (int i = 0; i < (int)(sizeof s_kinds / sizeof s_kinds[0]); i++)
		if (s_kinds[i].kind == n->kind)
			folder = s_kinds[i].folder, model = s_kinds[i].model;
	if (!folder)
		return false;
	char dir[64], path[96], err[64];
	snprintf(dir, sizeof dir, PACK_DIR "/chr/%s", folder);
	if (!chr_load(&n->chr, dir, model, err, sizeof err))
		return false;
	snprintf(path, sizeof path, "%s/%s.s3a", dir, s_motions[n->m].file);
	if (!anim_load(&n->anim, path)) {
		chr_free(&n->chr);
		if (playtest_active())
			playtest_log("npc: no %s", path);
		return false;
	}
	return true;
}

void npc_draw(const C3D_Mtx* view, int uModelView, int uBones)
{
	bool first = !stereo_eye();           // once a frame, not once an eye (stereo.h)
	if (first)
		new_stage();
	for (int i = 0; i < NPC_MAX; i++) {
		Npc* n = &s_npc[i];
		if (!n->on || n->failed)
			continue;
		if (demo_has_kind(n->kind))       // the running scene draws its own copy
			continue;
		if (!n->loaded) {
			if (!first)
				continue;
			if (!load(n)) {
				n->failed = true;
				continue;
			}
			n->loaded = true;
		}
		int frames = n->anim.frames ? (int)n->anim.frames : 1;
		if (first)
			n->t += 1.0f;
		float f = n->t * (float)s_motions[n->m].speed / 2048.0f;
		f = s_motions[n->m].loop ? fmodf(f, (float)frames) : fminf(f, (float)(frames - 1));
		C3D_Mtx model, mv;
		Mtx_Identity(&model);
		Mtx_Translate(&model, n->pos[0], n->pos[1], n->pos[2], true);
		Mtx_RotateY(&model, n->yaw, true);
		Mtx_Multiply(&mv, view, &model);
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uModelView, &mv);
		chr_pose_loop(&n->chr, &n->anim, f, 0, frames - 1);
		chrlight_at(n->pos, false);
		chr_draw(&n->chr, uBones);
	}
}
