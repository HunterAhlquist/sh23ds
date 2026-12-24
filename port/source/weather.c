#include "weather.h"
#include "screenfx_shbin.h"
#include "stereo.h"
#include "gpusync.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

// weather.h says what this is. Y is down.

#define MAX_CLUSTERS 64                // 0x4ee470, 0x4ee510
#define LINES (MAX_CLUSTERS * RAIN_HEAVY)

typedef struct { float x, y, z; u8 r, g, b, a; } V;

typedef struct {
	float drop[RAIN_HEAVY][3];         // their tops; a drop is 100 long
	float splash[4][3];
	float floor;                       // the first floor under the last drop
	float t;                           // the splash's time left
	u8 drops, state;                   // state: 0 to start again, 1 falling, 2 splashing
	u8 task;                           // the weather_rain call it came with (one Effect task on the PC)
	bool lands;
} Cluster;

static struct {
	Cluster* c;
	int n;
	V* v;                              // linear, two frames; both eyes draw the same
	u16* idx;
	int buf, lines, tasks;
	float dt;
	bool failed;
} W;

static shaderProgram_s s_prog;         // screenfx.v.pica: a position and a colour
static int s_uProj, s_uMv;
static bool s_ready;

static float rnd(void)                 // 0x448830, a seed of its own: 0..1
{
	static u32 seed = 1;
	seed = (seed * 0xc1c64e6du + 0x3039u) & 0x7fffffffu;
	return (float)seed * (1.0f / 2147483648.0f);
}

void weather_clear(void)
{
	if (W.v || W.idx)
		gpu_sync();                    // the last frame may still be read
	free(W.c);
	linearFree(W.v);
	linearFree(W.idx);
	memset(&W, 0, sizeof W);
}

void weather_rain(int clusters, int drops)
{
	if (!W.c && !W.failed) {
		W.c = calloc(MAX_CLUSTERS, sizeof(Cluster));
		W.failed = !W.c;
	}
	if (!W.c)
		return;
	W.tasks++;
	for (; clusters > 0 && W.n < MAX_CLUSTERS; clusters--) {
		W.c[W.n].task = (u8)W.tasks;
		W.c[W.n].drops = (u8)drops;
		W.c[W.n++].state = 0;
	}
}

void weather_tick(float dt) { W.dt += dt; }

static bool init(void)
{
	if (!s_ready) {
		DVLB_s* d = DVLB_ParseFile((u32*)screenfx_shbin, screenfx_shbin_size);
		if (!d)
			return false;
		shaderProgramInit(&s_prog);
		shaderProgramSetVsh(&s_prog, &d->DVLE[0]);
		s_uProj = shaderInstanceGetUniformLocation(s_prog.vertexShader, "projection");
		s_uMv = shaderInstanceGetUniformLocation(s_prog.vertexShader, "modelView");
		s_ready = true;
	}
	if (W.v || W.failed)
		return W.v != NULL;
	W.v = linearAlloc(2 * LINES * 4 * sizeof(V));
	W.idx = linearAlloc(LINES * 6 * sizeof(u16));
	if (!W.v || !W.idx) {
		linearFree(W.v);
		linearFree(W.idx);
		W.v = NULL, W.idx = NULL;
		W.failed = true;
		return false;
	}
	for (int i = 0; i < LINES; i++) {
		static const u8 q[6] = { 0, 1, 2, 2, 1, 3 };
		for (int k = 0; k < 6; k++)
			W.idx[i * 6 + k] = (u16)(i * 4 + q[k]);
	}
	GSPGPU_FlushDataCache(W.idx, LINES * 6 * sizeof(u16));
	return true;
}

typedef struct { float eye[3], fwd[3], at[3], px; V* v; } Build;   // at: where the task's next start is

// 0x4ed8c0, one line of 0x4ed990's list: upright, grey from c0 to c1 at alpha 0x50. The PC draws it a
// pixel wide; here it is a quad a pixel of the 240 rows wide, turned to the eye about the upright.
static void line(Build* b, const float* p, float y0, float y1, u8 c0, u8 c1)
{
	const float dx = p[0] - b->eye[0], dz = p[2] - b->eye[2];
	const float d0 = dx * b->fwd[0] + dz * b->fwd[2] + (y0 - b->eye[1]) * b->fwd[1];
	const float d1 = d0 + (y1 - y0) * b->fwd[1];
	if (d0 <= 0.0f && d1 <= 0.0f)      // behind
		return;
	const float r = dx * dx + dz * dz;
	const float w = b->px * 0.5f * fmaxf(fmaxf(d0, d1), 1.0f) / sqrtf(r > 1.0f ? r : 1.0f);
	const float ox = dz * w, oz = -dx * w;
	V* v = b->v;
	v[0] = (V){ p[0] - ox, y0, p[2] - oz, c0, c0, c0, 0x50 };
	v[1] = (V){ p[0] + ox, y0, p[2] + oz, c0, c0, c0, 0x50 };
	v[2] = (V){ p[0] - ox, y1, p[2] - oz, c1, c1, c1, 0x50 };
	v[3] = (V){ p[0] + ox, y1, p[2] + oz, c1, c1, c1, 0x50 };
	b->v = v + 4;
}

// 0x4edcc0 and 0x4ee060, one cluster's frame
static void cluster(Cluster* c, Build* b, const Collision* col, float dt)
{
	const float* last = c->drop[c->drops - 1];
	switch (c->state) {
	case 0: {
		if (dt <= 0.0f)
			return;
		// around the place 1000 in front of the camera, by its yaw alone: 2500 across, and from 3000
		// above the eye to 1000 below it
		float h = sqrtf(b->fwd[0] * b->fwd[0] + b->fwd[2] * b->fwd[2]);
		h = h > 1e-4f ? 1000.0f / h : 0.0f;
		// a task reads the camera's place once a frame and each start moves it on (0x4ee377), so the
		// clusters of a task that start in one frame stand 1000, 2000, 3000 ... in front
		b->at[0] += b->fwd[0] * h, b->at[2] += b->fwd[2] * h;
		for (int i = 0; i < c->drops; i++) {
			c->drop[i][0] = b->at[0] + (rnd() - 0.5f) * 5.0f * 500.0f;
			c->drop[i][1] = b->at[1] - (rnd() - 0.5f) * 8.0f * 500.0f - 1000.0f;
			c->drop[i][2] = b->at[2] + (rnd() - 0.5f) * 5.0f * 500.0f;
		}
		// The PC tests the last drop's way against the collision each frame, from 250 above its top to
		// its foot (0x526820); it falls straight down, so the floor it meets is looked up once here.
		c->lands = col && col_floor_climb(col, last[0], last[2], last[1], 117.0f, 6000.0f, &c->floor);
		c->state = 1;
		return;
	}
	case 1:
		for (int i = 0; i < c->drops; i++) {
			float* p = c->drop[i];
			p[1] += 4000.0f * dt;      // 0x6b61b0, a second
			line(b, p, p[1], p[1] + 100.0f, 0x40, 0x80);
		}
		if (c->lands && last[1] + 100.0f >= c->floor) {
			// 0x4ed790: four places within 25 of it
			for (int i = 0; i < 4; i++) {
				c->splash[i][0] = last[0] + (i & 1 ? (rnd() - 0.5f) * 0.1f * 500.0f : 0.0f);
				c->splash[i][1] = c->floor - 25.0f;
				c->splash[i][2] = last[2] + (i & 2 ? (rnd() - 0.5f) * 0.1f * 500.0f : 0.0f);
			}
			c->t = rnd() < 0.5f ? 1.0f / 30.0f : 2.0f / 30.0f;
			c->state = 2;
		} else if (last[1] + 100.0f >= b->eye[1] + 2500.0f) {
			c->state = 0;
		}
		return;
	default:                           // 0x4edbf0
		for (int i = 0; i < 4; i++)
			line(b, c->splash[i], c->splash[i][1], c->splash[i][1] - 10.0f, 0xbf, 0xff);
		if ((c->t -= dt) <= 1e-3f)
			c->state = 0;
		return;
	}
}

static void build(const C3D_Mtx* proj, const C3D_Mtx* view, const Collision* col)
{
	C3D_Mtx inv = *view;
	Mtx_Inverse(&inv);
	const C3D_FVec eye = Mtx_MultiplyFVec4(&inv, FVec4_New(0.0f, 0.0f, 0.0f, 1.0f));
	// the projection's first row is the screen's 240 (it is turned): a pixel of them at depth 1
	const float rows = fmaxf(fabsf(proj->r[0].x), fabsf(proj->r[0].y));
	W.buf ^= 1;
	V* base = W.v + W.buf * LINES * 4;
	Build b = {
		{ eye.x, eye.y, eye.z }, { -view->r[2].x, -view->r[2].y, -view->r[2].z },
		{ eye.x, eye.y, eye.z }, 2.0f / (240.0f * fmaxf(rows, 0.01f)), base
	};
	const float dt = fminf(W.dt, 0.1f);
	W.dt = 0.0f;
	for (int i = 0; i < W.n; i++) {
		if (!i || W.c[i].task != W.c[i - 1].task)
			memcpy(b.at, b.eye, sizeof b.at);
		cluster(&W.c[i], &b, col, dt);
	}
	W.lines = (int)(b.v - base) / 4;
	GSPGPU_FlushDataCache(base, (u32)((u8*)b.v - (u8*)base));
}

void weather_draw(const C3D_Mtx* proj, const C3D_Mtx* view, const Collision* col)
{
	if (!W.n || !init())
		return;
	if (!stereo_eye())
		build(proj, view, col);
	if (!W.lines)
		return;

	C3D_BindProgram(&s_prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 3);
	AttrInfo_AddLoader(ai, 1, GPU_UNSIGNED_BYTE, 4);
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, W.v + W.buf * LINES * 4, sizeof(V), 2, 0x10);
	// 0x4ed990: no fog, no light, no depth written, the vertices' colour and alpha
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
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uProj, proj);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, s_uMv, view);
	C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
	               GPU_ONE_MINUS_SRC_ALPHA);
	C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
	C3D_DrawElements(GPU_TRIANGLES, W.lines * 6, C3D_UNSIGNED_SHORT, W.idx);
}
