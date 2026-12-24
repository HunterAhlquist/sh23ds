#include "picture.h"
#include "framegpu.h"
#include "screenfx.h"
#include "stereo.h"
#include "movie_shbin.h"
#include "soft_shbin.h"
#include <math.h>
#include <string.h>

// picture.h says what this is. The PC's own filters over the scene (screenfx.h) are drawn here too, in
// the soft pass's place, as they read the same texture the same way.

typedef struct { float x, y, u, v; } V;   // movie.c's QuadVertex: the target's pixels, the scene's texture

// The vertices, for each texture's own sizes: four taps' interiors, the edges, the interior untapped
#define TAPS 0
#define EDGES 24
#define PLAIN 48
#define NV 54

static DVLB_s* s_dvlb;
static shaderProgram_s s_prog;
static int s_uProj;
static shaderProgram_s s_soft_prog;
static int s_uSoftProj, s_uTap;
static bool s_ready, s_soft = true;
static int s_debug;
// How much of the filtered picture is kept (percent): the rest is the scene's own pixel, drawn over
// the filter. The whole filter keeps a quarter of each pixel and looked out of focus on a console;
// at half, edges still lose their steps and the picture stays clear. debug.txt "softness".
static int s_softness = 50;
// linear, one set per scene texture width (256 and 512, supersample.h): the two eyes of a 3D frame
// read different ones, and the GPU reads both at C3D_FrameEnd. The third is for the motion blur's
// accumulated picture
enum { SET_ACCUM = 2, SETS };
static struct { V* v; int key[6]; } s_set[SETS];

bool picture_init(void)
{
	if (s_ready)
		return true;
	// the movie's quad program (movie.v.pica), which consoles run: an earlier program of the pass's own
	// with a single vertex attribute froze a New 3DS on its first draw, though Azahar drew it
	s_dvlb = DVLB_ParseFile((u32*)movie_shbin, movie_shbin_size);
	if (!s_dvlb)
		return false;
	shaderProgramInit(&s_prog);
	shaderProgramSetVsh(&s_prog, &s_dvlb->DVLE[0]);
	s_uProj = shaderInstanceGetUniformLocation(s_prog.vertexShader, "projection");
	shaderProgramInit(&s_soft_prog);
	shaderProgramSetVsh(&s_soft_prog, &DVLB_ParseFile((u32*)soft_shbin, soft_shbin_size)->DVLE[0]);
	s_uSoftProj = shaderInstanceGetUniformLocation(s_soft_prog.vertexShader, "projection");
	s_uTap = shaderInstanceGetUniformLocation(s_soft_prog.vertexShader, "tap");
	for (int i = 0; i < SETS; i++)
		if (!(s_set[i].v = linearAlloc(NV * sizeof(V))))
			return false;
	s_ready = true;
	return true;
}

void picture_set_soft(bool on) { s_soft = on; }
bool picture_soft(void) { return s_ready && (s_soft || s_debug == 1 || s_debug == 3 || screenfx_on()); }
bool picture_probe(void) { return s_ready && s_debug == 3; }
void picture_debug(int mode) { s_debug = mode; }
void picture_softness(int percent) { s_softness = percent < 0 ? 0 : percent > 100 ? 100 : percent; }

// The quads for a w x h target over a scene sx x sy times its size in tex. The interior's taps stay
// inside the scene; the edge pixels take it as it is. Along both axes the scene starts at the
// texture's origin: the GPU writes the viewport's row y to the buffer's row height - 1 - y, and the
// texture's t runs the other way.
static V* quads(int i, int w, int h, int sx, int sy, const C3D_Tex* tex)
{
	int key[6] = { w, h, sx, sy, tex->width, tex->height };
	if (!memcmp(key, s_set[i].key, sizeof key))
		return s_set[i].v;
	memcpy(s_set[i].key, key, sizeof key);
	const float W = (float)w, H = (float)h, a = W - 1.0f, b = H - 1.0f;
	const float su = (float)sx / tex->width, sv = (float)sy / tex->height;
	static const float tap[5][2] = { { 0.5f, 0.5f }, { -0.5f, -0.5f }, { 0.5f, -0.5f }, { -0.5f, 0.5f }, { 0, 0 } };
	static const float inner[6][2] = { { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, 1 }, { -1, -1 }, { 1, -1 } };
	V* v = s_set[i].v;
	// the interior with each tap, then untapped
	for (int k = 0; k < 5; k++) {
		V* q = v + (k < 4 ? TAPS + 6 * k : PLAIN);
		for (int j = 0; j < 6; j++) {
			float x = inner[j][0] > 0 ? 1.0f : a, y = inner[j][1] > 0 ? 1.0f : b;
			q[j] = (V){ x, y, (x + tap[k][0]) * su, (y + tap[k][1]) * sv };
		}
	}
	const float e[24][2] = {
		{ 0, 0 }, { 1, 0 }, { 1, H }, { 0, 0 }, { 1, H }, { 0, H },
		{ a, 0 }, { W, 0 }, { W, H }, { a, 0 }, { W, H }, { a, H },
		{ 1, 0 }, { a, 0 }, { a, 1 }, { 1, 0 }, { a, 1 }, { 1, 1 },
		{ 1, b }, { a, b }, { a, H }, { 1, b }, { a, H }, { 1, H },
	};
	for (int j = 0; j < 24; j++)
		v[EDGES + j] = (V){ e[j][0], e[j][1], e[j][0] * su, e[j][1] * sv };
	GSPGPU_FlushDataCache(v, NV * sizeof(V));
	return v;
}

// One draw over what is there at alpha / 255 (0: nothing changes, the pass's work without its picture).
static void draw(u8 alpha, int first, int count)
{
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvColor(env, (u32)alpha << 24);
	if (s_debug == 3)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_ONE, GPU_ZERO, GPU_ONE);
	else if (alpha == 255)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
	else
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
	C3D_DrawArrays(GPU_TRIANGLES, first, count);
}

// The taps' offset for the soft program: x, y pixels of the screen.
static void tap(const PictureTarget* t, float x, float y)
{
	C3D_FVUnifSet(GPU_VERTEX_SHADER, s_uTap, x * t->sx / t->tex->width, y * t->sy / t->tex->height, 0.0f, 0.0f);
}

// Combiner stages 0 and 1 for two taps on one diagonal and the pixel itself: the taps' mean, then
// share of it over the pixel. masked: the alpha goes the same way, else it is alpha.
static void taps_env(float share, bool masked, float alpha)
{
	const u32 k = (u32)(share * 255.0f + 0.5f);
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE1, GPU_TEXTURE2, GPU_CONSTANT);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_INTERPOLATE);
	if (masked) {
		C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE1, GPU_TEXTURE2, GPU_CONSTANT);
		C3D_TexEnvFunc(env, C3D_Alpha, GPU_INTERPOLATE);
		C3D_TexEnvColor(env, 0x80808080);
	} else {
		C3D_TexEnvSrc(env, C3D_Alpha, GPU_CONSTANT, 0, 0);
		C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
		C3D_TexEnvColor(env, (u32)(alpha * 255.0f + 0.5f) << 24 | 0x808080);
	}
	env = C3D_GetTexEnv(1);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, masked ? C3D_Both : C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE0, GPU_CONSTANT);
	C3D_TexEnvFunc(env, masked ? C3D_Both : C3D_RGB, GPU_INTERPOLATE);
	C3D_TexEnvColor(env, k << 24 | k << 16 | k << 8 | k);
}

static void blend(bool over)
{
	if (over)
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
	else
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}

// The interior with its taps, then the edge pixels, which take the scene as it is.
static void soft_draws(const PictureTarget* t, float x, float y)
{
	tap(t, x, y);
	C3D_DrawArrays(GPU_TRIANGLES, PLAIN, 6);
	tap(t, 0.0f, 0.0f);
	C3D_DrawArrays(GPU_TRIANGLES, EDGES, 24);
}

// The filter in one draw. The four diagonal taps with softness s and the pixel itself give the pixel
// 1 - 3s/4, its four neighbours s/8 each and its corners s/16 each. Two taps on one diagonal, half a
// pixel off, at s/2 each and the pixel at 1 - s give the same but for the corners: two at s/8 and two
// at none. The three come from the three texture units, so each pixel is written once, not five times.
// alpha: how much of it goes over what is there (the motion blur). A scene of twice the rows has lines
// thin enough for the missing corners to show (up to 84 of 255 between the two diagonals of a grating),
// and is drawn only when the GPU has time to spare: the other two taps come in a second draw there, for
// the four taps' own picture.
static void soft_once(const PictureTarget* t, float alpha)
{
	const float s = s_soft ? s_softness / 100.0f : 0.0f;
	const bool both = alpha >= 1.0f && t->sx * t->sy > 1 && s > 0.0f;
	taps_env(both ? 0.5f * s / (1.0f - 0.5f * s) : s, false, alpha);
	blend(alpha < 1.0f);
	soft_draws(t, 0.5f, 0.5f);
	if (!both)
		return;
	frame_access(FA_COLOR_READ);
	taps_env(1.0f, false, 0.5f * s);
	blend(true);
	tap(t, 0.5f, -0.5f);
	C3D_DrawArrays(GPU_TRIANGLES, PLAIN, 6);
}

// ---- the PC's filters
//
// 0x477a60 blurs with four taps in a row, at -r, -r/3, r/3 and r pixels, across and then down. Its
// spread along each axis (the taps' mean square distance) is 5/9 r^2. Here two taps on a diagonal
// and the pixel itself make one draw, at the distance that gives the same spread, with the soft
// pass's added while the Picture is on Soft. r counts pixels of the PC's 480 rows, two to one of the
// screen's.

// The taps' distance along each axis for radius r when share of the picture is theirs.
static float reach(float r, float share)
{
	const float own = s_soft ? 0.25f * s_softness / 100.0f : 0.0f;
	return sqrtf((r * r * (0.25f * 5.0f / 9.0f) + own) / share);
}

// 0x477a60 with blend 2: the scene, and its blur times the blur's alpha added to it. One draw: the
// taps' mean goes into the combiners' buffer and comes back in stage 2.
static void glow(const PictureTarget* t)
{
	const float d = reach(2.0f, 1.0f);                  // 0x479840 case 6: radius 2
	taps_env(s_soft ? 0.25f * s_softness / 100.0f / (d * d) : 0.0f, true, 0.0f);
	C3D_TexEnv* env = C3D_GetTexEnv(2);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS_BUFFER, GPU_PREVIOUS_BUFFER, GPU_PREVIOUS);
	C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_MULTIPLY_ADD);
	C3D_TexEnvBufUpdate(C3D_Both, 1);
	blend(false);
	soft_draws(t, d, d);
	C3D_TexEnvBufUpdate(C3D_Both, 0);
	C3D_TexEnvInit(C3D_GetTexEnv(2));   // asked for again: only that marks the stage as changed
}

// The blurred picture over the one there by the blur's alpha, both diagonals: the second at half
// makes it their mean.
static void blur_over(const PictureTarget* t, float r)
{
	const float d = reach(r, 0.8f);
	taps_env(0.8f, true, 0.0f);
	blend(true);
	tap(t, d, d);
	C3D_DrawArrays(GPU_TRIANGLES, PLAIN, 6);
	C3D_TexEnv* env = C3D_GetTexEnv(2);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, GPU_CONSTANT, 0);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
	C3D_TexEnvColor(env, 0x80000000);
	tap(t, d, -d);
	C3D_DrawArrays(GPU_TRIANGLES, PLAIN, 6);
	C3D_TexEnvInit(C3D_GetTexEnv(2));
}

// 0x479840 case 8: one blur over everything, then another by the alpha.
static void focus(const PictureTarget* t)
{
	float near, far;
	screenfx_radii(&near, &far);
	if (far > 0.0f) {
		taps_env(0.8f, false, 1.0f);
		blend(false);
		const float d = reach(far, 0.8f);
		soft_draws(t, d, d);
	} else {
		soft_once(t, 1.0f);
	}
	if (near > 0.0f)
		blur_over(t, near);
}

// 0x477a60 with blend 3 and radius 3: the blur wherever one of its taps has any alpha.
static void slats(const PictureTarget* t)
{
	soft_once(t, 1.0f);
	const float d = reach(3.0f, 0.8f);
	taps_env(0.8f, true, 0.0f);
	C3D_AlphaTest(true, GPU_GREATER, 0);
	blend(false);
	tap(t, d, d);
	C3D_DrawArrays(GPU_TRIANGLES, PLAIN, 6);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

static void quad_buffer(const V* v)
{
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, v, sizeof(V), 2, 0x10);
}

// 0x478de0: the picture goes over the accumulated one at the filter's share, and that is what is
// shown.
static void motion(const PictureTarget* t, int W, int H)
{
	C3D_Tex* tex = NULL;
	float share = 1.0f;
	C3D_RenderTarget* acc = screenfx_accum(stereo_eye(), &tex, &share);
	if (!acc) {
		soft_once(t, 1.0f);
		return;
	}
	C3D_FrameDrawOn(acc);
	C3D_SetViewport(0, 0, W, H);
	soft_once(t, share);
	C3D_FrameDrawOn(t->out);
	quad_buffer(quads(SET_ACCUM, W, H, 1, 1, tex));
	C3D_TexBind(0, tex);
	taps_env(0.0f, false, 1.0f);
	blend(false);
	C3D_DrawArrays(GPU_TRIANGLES, EDGES, NV - EDGES);   // the edges and the interior
	C3D_TexBind(0, t->tex);
}

void picture_soft_pass(const PictureTarget* t)
{
	if (!picture_soft() || !t->tex)
		return;
	C3D_RenderTarget* out = t->out;
	int W = out->frameBuf.width, H = out->frameBuf.height;
	V* v = quads(t->tex->width > 256, W, H, t->sx, t->sy, t->tex);
	C3D_FrameDrawOn(out);
	// as movie.c's bind_quad
	const bool once = !s_debug && (frame_opt(GPUOPT_SOFT) || screenfx_on());
	C3D_BindProgram(once ? &s_soft_prog : &s_prog);
	C3D_AttrInfo* ai = C3D_GetAttrInfo();
	AttrInfo_Init(ai);
	AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 2);     // position
	AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);     // texcoord
	quad_buffer(v);
	C3D_Mtx proj;
	Mtx_Ortho(&proj, 0.0f, (float)W, 0.0f, (float)H, 0.0f, 1.0f, true);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, once ? s_uSoftProj : s_uProj, &proj);
	C3D_LightEnvBind(NULL);
	C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
	C3D_CullFace(GPU_CULL_NONE);
	C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
	C3D_AlphaTest(false, GPU_ALWAYS, 0);
	C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
	C3D_TexBind(0, t->tex);
	// the tap's colour, the alpha from the constant
	C3D_TexEnv* env = C3D_GetTexEnv(0);
	C3D_TexEnvInit(env);
	C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, 0, 0);
	C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
	C3D_TexEnvSrc(env, C3D_Alpha, GPU_CONSTANT, 0, 0);
	C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvInit(C3D_GetTexEnv(1));
	C3D_TexEnvInit(C3D_GetTexEnv(2));
	if (once) {
		C3D_TexBind(1, t->tex);
		C3D_TexBind(2, t->tex);
		switch (screenfx_mode()) {
		case SFX_MOTION: motion(t, W, H); break;
		case SFX_SLATS: slats(t); break;
		case SFX_GLOW: glow(t); break;
		case SFX_FOCUS: focus(t); break;
		default:
			frame_access(0);             // the picture is written whole, nothing read (framegpu.h)
			soft_once(t, 1.0f);
			frame_access(FA_ALL);
			break;
		}
		tex_units_off(t->tex, t->tex);
		C3D_TexEnvInit(C3D_GetTexEnv(1));
		return;
	}
	if (s_debug == 1) {
		draw(255, PLAIN, 6);                        // the scene as it is
	} else {
		// half a pixel off on each diagonal, each over the ones before at 1/2, 1/3 and 1/4: the four
		// taps' mean is the [1, 2, 1] filter in both directions
		draw(255, TAPS, 6);
		draw(128, TAPS + 6, 6);
		draw(85, TAPS + 12, 6);
		draw(64, TAPS + 18, 6);
		// then the pixel itself over it (from a larger scene, its box average), leaving softness %
		// of the filter
		if (s_softness < 100)
			draw((u8)((100 - s_softness) * 255 / 100), PLAIN, 6);
	}
	draw(255, EDGES, 24);
}
