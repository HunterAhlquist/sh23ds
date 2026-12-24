#include "screenfx.h"
#include "screenfx_shbin.h"
#include "vtxmem.h"
#include "demo.h"
#include "stereo.h"
#include <math.h>
#include <string.h>

// screenfx.h says what this is. Times are gCutsceneTimer's (demo_timer), 30 a second.

#define ACC_W 256
#define ACC_H 512

enum { FROM_STAGE, FROM_ENEMY };       // who turned the motion blur on

static struct {
	ScreenFxMode mode;
	int amount;                        // 0x945234, the motion blur's 0..127
	int from;
	float near, far;                   // the focus' radii (0x945238's bytes over 24)
	float share;                       // the new picture's share this frame
	int stage;
	bool masked;                       // screenfx_scene drew the alpha for this eye
	struct { C3D_Tex tex; C3D_RenderTarget* rt; bool fresh; } acc[2];
	int need;                          // the eyes that asked for an accumulated picture
	bool failed;
} S = { .stage = -1 };

// ---------------------------------------------------------------- the state

static void acc_free(int i)
{
	if (!S.acc[i].rt)
		return;
	C3D_RenderTargetDelete(S.acc[i].rt);   // waits for the GPU; the colour is the texture's
	C3D_TexDelete(&S.acc[i].tex);
	S.acc[i].rt = NULL;
}

static void acc_make(int i)
{
	if (S.acc[i].rt || S.failed)
		return;
	C3D_Tex* t = &S.acc[i].tex;
	vtxmem_clear();
	if (C3D_TexInitVRAM(t, ACC_W, ACC_H, GPU_RGBA8)) {
		S.acc[i].rt = C3D_RenderTargetCreateFromTex(t, GPU_TEXFACE_2D, 0, -1);   // no depth
		if (S.acc[i].rt) {
			C3D_TexSetFilter(t, GPU_NEAREST, GPU_NEAREST);   // read pixel for pixel
			C3D_TexSetWrap(t, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
			S.acc[i].fresh = true;
			return;
		}
		C3D_TexDelete(t);
	}
	S.failed = true;
}

static void off(void)                  // 0x478710
{
	S.mode = SFX_NONE;
	S.need = 0;
	S.failed = false;
	acc_free(0);
	acc_free(1);
}

// 0x478740. The accumulated picture starts from the first frame's: the PC's texture (0x94520c) still
// holds the last picture it was used for, which a blur starting low shows for a moment.
static void motion(int amount, int from)
{
	if (S.mode != SFX_MOTION) {
		off();
		S.mode = SFX_MOTION;
	}
	S.amount = amount;
	S.from = from;
}

static void filter(ScreenFxMode mode)
{
	if (S.mode == SFX_MOTION)
		off();                         // its memory
	S.mode = mode;
}

void screenfx_death_blur(bool on)
{
	if (on)
		motion(0x60, FROM_ENEMY);
	else if (S.mode == SFX_MOTION)
		off();
}

void screenfx_reset(void)
{
	off();
	S.stage = -1;
}

// ---------------------------------------------------------------- the stages' PostDraw

enum { NOTHING = -1, KEEP = -2 };

static int ramp(float t, float t0, float t1, float v0, float v1)
{
	return (int)(v0 + (v1 - v0) * (t - t0) / (t1 - t0));
}

// The motion blur the scene playing asks for, or NOTHING. The last few are the event programs' own.
static int scene_blur(int stage, int demo, float t)
{
	switch (demo) {
	case 0x0a:                         // 0x59c130, stage 7: the body in the chair
		return t > 1.0f && t <= 164.0f ? ramp(t, 1.0f, 164.0f, 90.0f, 60.0f) : NOTHING;
	case 0x23:                         // 0x58d3f0, stage 21: Pyramid Head on the roof
		return t >= 81.0f && t < 244.0f ? ramp(t, 81.0f, 244.0f, 90.0f, 120.0f) : NOTHING;
	case 0x35:                         // 0x587b50, 0x5873c0 and 0x584440, stages 29, 30 and 33: the
		return t <= 359.0f ? NOTHING : t <= 374.0f ? ramp(t, 359.0f, 374.0f, 0.0f, 100.0f) : 100;
	case 0x37:                         // jumps, from values nothing writes (0x1d862b8 and so on: 0)
		return t <= 195.0f ? NOTHING : t <= 210.0f ? ramp(t, 195.0f, 210.0f, 0.0f, 100.0f) : 100;
	case 0x3d:
		return t <= 192.0f ? NOTHING : t <= 207.0f ? ramp(t, 192.0f, 207.0f, 0.0f, 100.0f) : 100;
	case 0x3f:                         // 0x583650, stage 34: Maria behind the bars
		if (stage == 36)
			return KEEP;               // 0x580840 leaves it as it is
		return t < 211.0f ? 100 : t < 271.0f ? ramp(t, 211.0f, 271.0f, 100.0f, 30.0f) : NOTHING;
	case 0x47:                         // 0x583650 and 0x580840, stages 34 and 36: Maria dead again
		if (t < 831.0f || t >= 1481.0f)
			return NOTHING;
		return stage == 36 ? ramp(t, 831.0f, 1481.0f, 96.0f, 95.0f) : ramp(t, 831.0f, 1481.0f, 80.0f, 79.0f);
	case 0x43:                         // 0x5817d0, stage 35: Angela and the Abstract Daddy
		return 80;
	case 0x44:
		return t < 191.0f ? ramp(t, 1.0f, 191.0f, 120.0f, 60.0f) :
		       t > 522.0f && t < 610.0f ? ramp(t, 522.0f, 610.0f, 90.0f, 80.0f) :
		       t > 705.0f && t < 931.0f ? ramp(t, 705.0f, 931.0f, 80.0f, 50.0f) : NOTHING;
	case 0x53:                         // 0x575790, stage 47: the burning stairs (0x478790, mode 3)
		return 64;
	case 0x57:                         // 0x4407a0, 0x441790, 0x43f950 and 0x575120, stages 48..51
		return t < 340.0f ? 90 : t < 399.0f ? ramp(t, 340.0f, 399.0f, 90.0f, 0.0f) : 0;
	case 0x2a: {                       // 0x58b910 EvProgHospitalBack1st: up from nothing by 2 a second
		int v = (int)(t * (2.0f / 30.0f));
		return v < 127 ? v : 127;
	}
	case 0x2b:                         // 0x58ba80 EvProgHospitalBack2nd
		return 0x40;
	case 0x58:                         // EvProgMaryBeforeBattle: 0x43fe30, stage 48 (0x63a084)
		return t >= 1910.0f ? 0x40 : NOTHING;
	case 0x5b:                         // 0x440c80, stage 49 (0x63b82c)
		return t >= 2765.0f ? 0x40 : NOTHING;
	case 0x5e:                         // 0x43eac0, stage 50 (0x638840)
		return t >= 1976.0f ? 0x40 : NOTHING;
	case 0x60:                         // 0x574860, stage 51 (0x7098ac)
		return t >= 1797.0f ? 0x40 : NOTHING;
	default:
		return NOTHING;
	}
}

// These stages' PostDraw turns the motion blur off whenever its scene is not playing.
static bool blur_owned(int stage)
{
	switch (stage) {
	case 7: case 21: case 29: case 30: case 33: case 34: case 35: case 36:
		return true;
	default:
		return false;
	}
}

void screenfx_tick(int stage, int room, float dt)
{
	const int demo = demo_number();
	const float t = demo_timer();
	if (stage != S.stage) {
		// the port's own: nothing carries over to another stage but the way into the other hospital,
		// whose second scene goes on from the first one's blur
		if (S.stage >= 0 && demo != 0x2a && demo != 0x2b)
			off();
		S.stage = stage;
	}
	int blur = scene_blur(stage, demo, t);
	if (blur >= 0)
		motion(blur, FROM_STAGE);
	else if (blur == NOTHING && S.mode == SFX_MOTION && (S.from == FROM_STAGE || blur_owned(stage)))
		off();

	ScreenFxMode mask = SFX_NONE;
	if (stage == 2 && demo == 1) {
		// 0x5a2100: the toilet's first scene. What is nearer than the mask's depth goes out of focus
		// over 20 seconds while the rest comes into it
		float v = (t - 1.0f) * 0.154723f + 1.0f;      // 0x74e578
		v = v < 96.0f ? v : 96.0f;
		S.near = (float)(int)v / 24.0f;
		S.far = (float)(int)((97.0f - v) * 0.5f) / 24.0f;
		mask = SFX_FOCUS;
	} else if (stage == 5 && (demo == 6 || demo == 7)) {
		mask = SFX_GLOW;               // 0x59f390: the tunnel's far end, by the eye (screenfx_scene)
	} else if (stage == 9 && demo == 0x0e && t >= 360.0f && t < 1696.0f) {
		mask = SFX_SLATS;              // 0x599b30: James in the closet
	} else if (stage == 42 && room == 0xa2) {
		mask = SFX_GLOW;               // 0x579150: room 312's window, in play too
	}
	if (mask)
		filter(mask);
	else if (S.mode != SFX_MOTION)
		S.mode = SFX_NONE;

	if (S.mode == SFX_MOTION) {
		// 0x478de0: the new picture at twice the amount over 255, all of it from 0x80 on, 30 times a
		// second. Two of the port's frames at 60 leave as much of the old one as one of the PC's
		float a = S.amount >= 0x80 ? 1.0f : 2.0f * S.amount / 255.0f;
		if (dt > 0.0f)
			S.share = 1.0f - powf(1.0f - a, dt * 30.0f);
		acc_make(0);
		if (S.need & 2)
			acc_make(1);
	}
}

// ---------------------------------------------------------------- for picture.c

bool screenfx_on(void) { return S.mode != SFX_NONE; }
ScreenFxMode screenfx_mode(void) { return S.mode == SFX_MOTION || S.masked ? S.mode : SFX_NONE; }
void screenfx_radii(float* near, float* far) { *near = S.near, *far = S.far; }

C3D_RenderTarget* screenfx_accum(int eye, C3D_Tex** tex, float* share)
{
	S.need |= 1 << eye;
	if (!S.acc[0].rt || (stereo_eyes() > 1 && !S.acc[1].rt)) {   // both eyes or neither
		S.need |= stereo_eyes() > 1 ? 2 : 0;
		return NULL;
	}
	*tex = &S.acc[eye].tex;
	*share = S.acc[eye].fresh ? 1.0f : S.share;
	S.acc[eye].fresh = false;
	return S.acc[eye].rt;
}

// ---------------------------------------------------------------- the scene's alpha

typedef struct { float x, y, z; u8 r, g, b, a; } V;

#define NV 24                          // one eye's
static V* s_v;                         // linear, two frames of two eyes
static int s_buf;
static shaderProgram_s s_prog;
static int s_uProj, s_uMv;
static bool s_tried;

static bool init(void)
{
	if (s_tried)
		return s_v != NULL;
	s_tried = true;
	DVLB_s* d = DVLB_ParseFile((u32*)screenfx_shbin, screenfx_shbin_size);
	if (!d)
		return false;
	shaderProgramInit(&s_prog);
	shaderProgramSetVsh(&s_prog, &d->DVLE[0]);
	s_uProj = shaderInstanceGetUniformLocation(s_prog.vertexShader, "projection");
	s_uMv = shaderInstanceGetUniformLocation(s_prog.vertexShader, "modelView");
	s_v = linearAlloc(4 * NV * sizeof(V));
	return s_v != NULL;
}

static V* quad(V* v, const float c[4][3], u8 a)   // the corners in turn
{
	static const u8 order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++) {
		const float* p = c[order[i]];
		*v++ = (V){ p[0], p[1], p[2], 0, 0, 0, a };
	}
	return v;
}

// A quad across the whole view at distance d from the eye.
static V* screen_quad(V* v, float d, u8 a)
{
	const float e = 4.0f * d;
	const float c[4][3] = { { -e, -e, -d }, { e, -e, -d }, { e, e, -d }, { -e, e, -d } };
	return quad(v, c, a);
}

void screenfx_scene(const C3D_Mtx* proj, const C3D_Mtx* view, float near, float far)
{
	S.masked = false;
	if (S.mode == SFX_NONE || S.mode == SFX_MOTION || !init())
		return;
	C3D_Mtx inv = *view;
	Mtx_Inverse(&inv);
	const C3D_FVec eye = Mtx_MultiplyFVec4(&inv, FVec4_New(0.0f, 0.0f, 0.0f, 1.0f));

	if (!stereo_eye())
		s_buf ^= 1;
	V* base = s_v + (s_buf * 2 + (stereo_eye() ? 1 : 0)) * NV;
	V* v = base;
	// first the alpha of every pixel, whatever its depth (1000 is inside any room's clip planes)
	v = screen_quad(v, 1000.0f, S.mode == SFX_FOCUS ? 255 : 0);
	bool in_view = false;
	switch (S.mode) {
	case SFX_FOCUS: {
		// 0x5a1d20: alpha 0 where the scene is behind D3D depth 0.78828 (0x3f49cd3e)
		const float z = 0.78828f;
		v = screen_quad(v, near * far / (far - z * (far - near)), 0);
		in_view = true;
		break;
	}
	case SFX_GLOW:
		if (S.stage == 5) {
			// 0x59ee60: what is more than 6000 along the tunnel, from 0x59f390's places only
			if (eye.z >= 50000.0f || eye.y <= -2000.0f)
				return;
			const float z = eye.z + 6000.0f;
			const float c[4][3] = { { 46000, 100, z }, { 48000, 100, z }, { 48000, -1800, z }, { 46000, -1800, z } };
			v = quad(v, c, 255);
		} else {
			// 0x8cc2f0: room 312's window
			static const float c[4][3] = { { 61428, -1563, 18344 }, { 58572, -1563, 18344 },
			                               { 58559.5f, -150, 18336.5f }, { 61428, -150, 18336.5f } };
			v = quad(v, c, 255);
		}
		break;
	case SFX_SLATS: {
		// 0x5996e0's two slats (0x8e3ca8), black at 0xf0 to 0xc0: the scene's own, and its alpha
		static const float up[4][3] = { { -21550, -900, -101250 }, { -21050, -900, -101250 },
		                                { -21050, -828, -101250 }, { -21550, -828, -101250 } };
		static const float low[4][3] = { { -21550, -708, -101250 }, { -21050, -708, -101250 },
		                                 { -21050, -780, -101250 }, { -21550, -780, -101250 } };
		V* s = v;
		v = quad(v, up, 0xf0);
		v = quad(v, low, 0xf0);
		for (; s < v; s++)
			if (s->y == -828.0f || s->y == -780.0f)
				s->a = 0xc0;
		break;
	}
	default:
		break;
	}
	GSPGPU_FlushDataCache(base, (u32)((u8*)v - (u8*)base));

	C3D_BindProgram(&s_prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 3);
	AttrInfo_AddLoader(ai, 1, GPU_UNSIGNED_BYTE, 4);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, base, sizeof(V), 2, 0x10);
	C3D_LightEnvBind(NULL);
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
	C3D_DepthMap(true, -1.0f, 0.0f);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
	C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	C3D_Mtx id;
	Mtx_Identity(&id);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uProj, proj);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMv, &id);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_ALPHA);
	C3D_DrawArrays(GPU_TRIANGLES, 0, 6);
	if (!in_view)
		C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMv, view);
	if (S.mode == SFX_SLATS)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
		               GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, S.mode == SFX_SLATS ? GPU_WRITE_COLOR : GPU_WRITE_ALPHA);
	C3D_DrawArrays(GPU_TRIANGLES, 6, (int)(v - base) - 6);
	S.masked = true;
}
