#include "chr.h"
#include "vtxmem.h"
#include "gpucost.h"
#include "sdio.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tex3ds.h>
#include "stream.h"
#include "sdsim.h"
#include "t3xcap.h"
#include "profile.h"

static int s_light_range = 2;          // chr_light_range: what chr_draw's combiner multiplies by

// ---------------------------------------------------------------- the transparent parts' order
//
// 0x504a50 draws a model's transparent parts (hair, eyelashes, Angela's bangs) as one list of
// triangles, far to near: 0x504280 skins every vertex and takes its depth index, 4096 x z / w, and
// 0x503e10 puts each triangle in the bucket of its farthest vertex, at the head of what is there (one
// outside 0..0xfff is left out); 0x503f60 draws the buckets from the farthest. Here only the index
// comes from the CPU (one row of the matrices a vertex), and the triangles go to the GPU as one
// sorted index list a draw, over the vertices the skinning shader poses. For that the parts share
// one bone palette and one texture, which every model in the game allows.
#define SORT_TRIS 1024
#define SORT_VERTS 1536
#define SORT_RING 32768              // bytes of indices a frame, two of them in turn (chr_reap)

typedef struct { u16 v[3]; u8 pose; bool cull; } SortTri;   // v: places in ChrSort.vert
struct ChrSort {
	ChrDraw draw;                // every transparent part as one draw
	int n_tri, n_vert;
	bool mixed;                  // some parts cull back faces and some do not: culled here
	u16* vert;                   // the vertices the parts use
	SortTri tri[];
};
static u16* s_ring[2];
static u32 s_ring_used;
static int s_ring_at;

static void sort_make(Character* c)
{
	ChrDraw all = { 0 };
	int n_tri = 0, n_vert = 0, culled = 0, parts = 0;
	u16* place = malloc(c->n_vertices * sizeof(u16));   // vertex -> part + 1 while checking, then its place
	if (!place)
		return;
	memset(place, 0, c->n_vertices * sizeof(u16));
	bool ok = true;
	for (u32 i = 0; i < c->n_draws && ok; i++) {
		ChrDraw* d = &c->draws[i];
		if (!(d->flags & 2))
			continue;
		if (!parts++)
			all.texture_slot = d->texture_slot;
		n_tri += (int)(d->index_count / 3);
		culled += d->flags & 4 ? 1 : 0;
		for (u32 k = 0; k < d->palette_count; k++) {
			u32 q = 0;
			while (q < all.palette_count && all.palette[q] != d->palette[k])
				q++;
			if (q < all.palette_count)
				continue;
			if (all.palette_count == CHR_PALETTE_MAX) {
				ok = false;
				break;
			}
			all.palette[all.palette_count++] = d->palette[k];
		}
		for (u32 k = 0; k < d->index_count; k++) {
			u16* o = &place[d->indices[k]];
			if (!*o)
				n_vert++, *o = (u16)(i + 1);
			else if (*o != i + 1)
				ok = false;              // two parts share a vertex: it has one set of palette slots
		}
		ok = ok && d->texture_slot == all.texture_slot;
	}
	for (u32 i = 0; i < c->n_draws && ok && parts; i++)       // nor any with an opaque part
		if (!(c->draws[i].flags & 2))
			for (u32 k = 0; k < c->draws[i].index_count; k++)
				if (place[c->draws[i].indices[k]])
					ok = false;
	struct ChrSort* o = NULL;
	if (ok && parts && n_tri <= SORT_TRIS && n_vert <= SORT_VERTS)
		o = malloc(sizeof *o + (size_t)n_tri * sizeof(SortTri) + (size_t)n_vert * sizeof(u16));
	for (int b = 0; b < 2 && o; b++)
		if (!s_ring[b] && !(s_ring[b] = linearAlloc(SORT_RING)))
			free(o), o = NULL;
	if (o) {
		*o = (struct ChrSort){ .draw = all, .mixed = culled && culled != parts, .vert = (u16*)&o->tri[n_tri] };
		o->draw.flags = 2 | (culled == parts ? 4 : 0);
		memset(place, 0xff, c->n_vertices * sizeof(u16));
		for (u32 i = 0; i < c->n_draws; i++) {
			ChrDraw* d = &c->draws[i];
			if (!(d->flags & 2))
				continue;
			u8 slot[CHR_PALETTE_MAX] = { 0 };
			for (u32 k = 0; k < d->palette_count; k++)
				while (all.palette[slot[k]] != d->palette[k])
					slot[k]++;
			for (u32 k = 0; k < d->index_count; k++) {
				u16 v = d->indices[k];
				if (place[v] == 0xffff) {
					place[v] = (u16)o->n_vert;
					o->vert[o->n_vert++] = v;
					u8* bone = (u8*)c->vertices + v * CHR_VERTEX_SIZE + 20;   // palette slot x 3
					for (int j = 0; j < 4; j++)
						bone[j] = (u8)(slot[bone[j] / 3 < CHR_PALETTE_MAX ? bone[j] / 3 : 0] * 3);
				}
				SortTri* t = &o->tri[o->n_tri + (int)(k / 3)];
				t->v[k % 3] = place[v];
				t->pose = (u8)(d->flags >> 8);
				t->cull = (d->flags & 4) != 0;
			}
			o->n_tri += (int)(d->index_count / 3);
			d->palette_count = all.palette_count;
			memcpy(d->palette, all.palette, sizeof d->palette);
		}
		c->sort = o;
	}
	free(place);
}

// This view's order of the transparent triangles as one draw, or NULL (nothing to sort, or the
// frame's indices are used up: the parts are then drawn in file order). The matrices are the ones
// the shader will use: skin.v.pica has projection[4], modelView[4] and bones[] in a row.
static ChrDraw* sort_view(Character* c, int uBones)
{
	struct ChrSort* o = c->sort;
	if (!o || uBones < 8 || s_ring_used + (u32)o->n_tri * 6 > SORT_RING)
		return NULL;
	const C3D_FVec* P = &C3D_FVUnif[GPU_VERTEX_SHADER][uBones - 8];
	const C3D_FVec* M = &C3D_FVUnif[GPU_VERTEX_SHADER][uBones - 4];
	// rows: view depth, and for the culling here clip x and y; each through the bones
	float row[3][4], bone[CHR_PALETTE_MAX][3][4];
	int nr = o->mixed ? 3 : 1;
	for (int k = 0; k < 4; k++) {
		float m[4] = { M[0].c[3 - k], M[1].c[3 - k], M[2].c[3 - k], M[3].c[3 - k] };   // C3D_FVec: w z y x
		row[0][k] = m[2];
		for (int r = 0; r < 2; r++)
			row[r + 1][k] = P[r].x * m[0] + P[r].y * m[1] + P[r].z * m[2] + P[r].w * m[3];
	}
	for (u32 b = 0; b < o->draw.palette_count; b++) {
		const Mtx34* s = &c->skin[o->draw.palette[b]];
		for (int r = 0; r < nr; r++)
			for (int k = 0; k < 4; k++)
				bone[b][r][k] = row[r][0] * s->m[0][k] + row[r][1] * s->m[1][k] + row[r][2] * s->m[2][k] +
				                (k == 3 ? row[r][3] : 0.0f);
	}
	static s16 depth[SORT_VERTS];
	static float clip[SORT_VERTS][3];
	const float zz = P[2].z, zw = P[2].w, wz = P[3].z, ww = P[3].w;
	const u8* vb = c->vertices;
	for (int i = 0; i < o->n_vert; i++) {
		const float* p = (const float*)(vb + o->vert[i] * CHR_VERTEX_SIZE);
		const u8* q = (const u8*)&p[5];          // four palette slots x 3, four weights
		float v[3] = { 0.0f, 0.0f, 0.0f };
		for (int j = 0; j < 4 && q[4 + j]; j++) {
			float w = (float)q[4 + j] * (1.0f / 255.0f);
			for (int r = 0; r < nr; r++) {
				const float* m = bone[q[j] / 3][r];
				v[r] += w * (m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3]);
			}
		}
		// D3D's z / w runs from 0 at the near plane to 1, the PICA's from -1 to 0
		float w = wz * v[0] + ww;
		float d = w > 0.0f ? 4096.0f * (1.0f + (zz * v[0] + zw) / w) : 4096.0f;
		depth[i] = (s16)(d < 0.0f ? -1.0f : d > 4096.0f ? 4096.0f : d);
		if (o->mixed)
			clip[i][0] = v[1], clip[i][1] = v[2], clip[i][2] = w;
	}
	static u16 head[0x1000];         // triangle + 1
	static u16 next[SORT_TRIS];
	int lo = 0xfff, hi = 0;
	for (int i = 0; i < o->n_tri; i++) {
		const SortTri* t = &o->tri[i];
		if (!(c->parts[t->pose >> 5] >> (t->pose & 31) & 1))
			continue;
		int a = depth[t->v[0]], b = depth[t->v[1]], d = depth[t->v[2]];
		a = a > b ? a : b, a = a > d ? a : d;
		if (a < 0 || a >= 0x1000)
			continue;
		if (o->mixed && t->cull) {       // GPU_CULL_BACK_CCW: the area's sign on the screen
			const float *e = clip[t->v[0]], *f = clip[t->v[1]], *g = clip[t->v[2]];
			if (e[0] * (f[1] * g[2] - f[2] * g[1]) - e[1] * (f[0] * g[2] - f[2] * g[0]) +
			    e[2] * (f[0] * g[1] - f[1] * g[0]) <= 0.0f)
				continue;
		}
		next[i] = head[a];
		head[a] = (u16)(i + 1);
		lo = a < lo ? a : lo, hi = a > hi ? a : hi;
	}
	u16* out = s_ring[s_ring_at] + s_ring_used / 2;
	u16* w = out;
	for (int a = hi; a >= lo; a--) {
		for (int i = head[a]; i; i = next[i - 1]) {
			const SortTri* t = &o->tri[i - 1];
			for (int j = 0; j < 3; j++)
				*w++ = o->vert[t->v[j]];
		}
		head[a] = 0;
	}
	o->draw.indices = out;
	o->draw.index_count = (u32)(w - out);
	s_ring_used += o->draw.index_count * 2;
	GSPGPU_FlushDataCache(out, o->draw.index_count * 2);
	return &o->draw;
}

static float light_clamp(float v, float max) { return v < 0.0f ? 0.0f : v > max ? max : v; }

void chr_light_range(int k) { s_light_range = k == 4 ? 4 : 2; }
static bool s_light_masked;            // chr_light_masked
void chr_light_masked(bool on) { s_light_masked = on; }
int chr_light_range_now(void) { return s_light_range; }

// The highlight of material type 4 (0x501190, pixel shaders 0x8a41e0 to 0x8a4500): a 64 x 64 picture of
// (1 - r^2)^4 (0x507930) laid over the normals about the half vector H of the view and the reflection
// light (0x50c540), scaled by the primitive's +0x34, times the texture's alpha (the gloss mask) and the
// primitive's specular colour / 128 (ps_1_1 holds at most 1), added to the lit texture. Its texture
// coordinate is 0.5 + scale x (N . U, N . V) with U and V square to H, clamped, so the picture is
// (1 - 4 scale^2 (1 - (N . H)^2))^4: a function of N . H, which the PICA's Fresnel table gives in the
// alpha of the secondary colour, by the last enabled light and with no texture unit. Differences: the
// table has 256 steps, coarse for the scales over 4 (a highlight 6 degrees wide, its middle comes out at
// 0.6), and the colours, nearly all grey, are the mean of their channels.
#define GLOSS_LUTS 12
static struct { C3D_LightEnv* env; C3D_Light* l; float k; } s_gloss;

void chr_light_gloss(C3D_LightEnv* env, C3D_Light* l, float k)
{
	s_gloss.env = env, s_gloss.l = l, s_gloss.k = k;
}

static float gloss_at(float c, float scale)
{
	float f = 1.0f - 4.0f * scale * scale * (1.0f - c * c);
	return f <= 0.0f ? 0.0f : f * f * f * f;
}

static float gloss_func(float c, float scale)
{
	if (c < 1.0f)
		return gloss_at(c, scale);
	// the last step's upper end: the line nearest to the curve in it (least squares)
	float at = gloss_at(255.0f / 256.0f, scale), sum = 0.0f;
	for (int i = 0; i < 32; i++) {
		float u = (i + 0.5f) / 32.0f;
		sum += (1.0f - u) * (gloss_at(1.0f - u / 256.0f, scale) - at * u);
	}
	return light_clamp(sum * 3.0f / 32.0f, 1.0f);
}

static C3D_LightLut* gloss_lut(u32 scale)
{
	static C3D_LightLut lut[GLOSS_LUTS];
	static u8 of[GLOSS_LUTS];
	static int n;
	for (int i = 0; i < n; i++)
		if (of[i] == scale)
			return &lut[i];
	int i = n < GLOSS_LUTS ? n++ : GLOSS_LUTS - 1;
	of[i] = (u8)scale;
	LightLut_FromFunc(&lut[i], gloss_func, scale * (1.0f / 32.0f), false);
	return &lut[i];
}

// For the next draw: gloss is its flags' upper half, 0 for none. Stage 1 has put the texture on the
// light and keeps its alpha times the highlight here, stage 2 adds that times the strength.
static void gloss_set(u32 gloss)
{
	C3D_TexEnv* e1 = C3D_GetTexEnv(1);
	C3D_TexEnv* e2 = C3D_GetTexEnv(2);
	C3D_TexEnvInit(e2);
	C3D_LightEnable(s_gloss.l, gloss != 0);
	if (!gloss) {
		C3D_LightEnvFresnel(s_gloss.env, GPU_NO_FRESNEL);
		C3D_LightEnvLut(s_gloss.env, GPU_LUT_FR, GPU_LUTINPUT_NH, false, NULL);
		C3D_TexEnvSrc(e1, C3D_Alpha, GPU_PREVIOUS, 0, 0);
		C3D_TexEnvFunc(e1, C3D_Alpha, GPU_REPLACE);
		return;
	}
	C3D_LightEnvFresnel(s_gloss.env, GPU_SEC_ALPHA_FRESNEL);
	C3D_LightEnvLut(s_gloss.env, GPU_LUT_FR, GPU_LUTINPUT_NH, false, gloss_lut(gloss >> 8));
	C3D_TexEnvSrc(e1, C3D_Alpha, GPU_TEXTURE0, GPU_FRAGMENT_SECONDARY_COLOR, 0);
	C3D_TexEnvFunc(e1, C3D_Alpha, GPU_MODULATE);
	u32 k = (u32)light_clamp((gloss & 0xff) * s_gloss.k, 255.0f);
	C3D_TexEnvSrc(e2, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_PREVIOUS);
	C3D_TexEnvOpRgb(e2, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
	C3D_TexEnvFunc(e2, C3D_RGB, GPU_MULTIPLY_ADD);
	C3D_TexEnvSrc(e2, C3D_Alpha, GPU_TEXTURE0, 0, 0);
	C3D_TexEnvFunc(e2, C3D_Alpha, GPU_REPLACE);
	C3D_TexEnvColor(e2, k | k << 8 | k << 16 | 0xff000000u);
}

void chr_light_color(C3D_Light* l, float r, float g, float b, float mat_diffuse)
{
	float max = mat_diffuse > 0.0f ? 1.0f / mat_diffuse : 1.0f;   // the register holds material x light
	float k = 1.0f / (float)s_light_range;
	C3D_LightDiffuse(l, light_clamp(r * k, max), light_clamp(g * k, max), light_clamp(b * k, max));
	C3D_LightSpecular0(l, 0.0f, 0.0f, 0.0f);     // the characters' combiner uses no specular
	C3D_LightSpecular1(l, 0.0f, 0.0f, 0.0f);
}

void chr_light_ambient(C3D_LightEnv* env, float r, float g, float b)
{
	float k = 1.0f / (float)s_light_range;
	C3D_LightEnvAmbient(env, r * k, g * k, b * k);
}


typedef struct {
	char magic[4];
	u32 version, bones, draws, vertices, indices, textures;
	float bbox_min[3], bbox_max[3];
	u32 ofs_parents, ofs_inv_bind, ofs_bind_local, ofs_draws, ofs_vertices, ofs_indices, ofs_textures;
} S3CHeader;

static void* read_file(const char* path, long* size)
{
	bool asked = stream_file_state(path) >= 0;
	void* pre = stream_take_file(path, size);   // read ahead for a door (main.c warp_prefetch)
	if (pre || asked)
		return pre;                  // asked for and still NULL: the reader found no such file
	sdsim_open();
	FILE* f = sd_open(path);
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	*size = ftell(f);
	fseek(f, 0, SEEK_SET);
	void* d = malloc(*size);
	if (d && sd_fread(d, *size, f) != (size_t)*size) {
		free(d);
		d = NULL;
	}
	fclose(f);
	return d;
}

// Packs converted before the draw flags kept the pose index have none. The models whose parts the PC
// swaps are the same files in every copy of the game, and their draws follow the .mdl's primitives
// one for one, so the parts can be told apart without a repack. Per model: the draws that are parts,
// the pose each one is and the first bone of its palette, which checks the layout. James (lll, hll):
// 11 right hands (poses 3..13, bones 34 and 35), 7 left hands (14..20, bones 33 and 40) and the
// flashlight's two draws (21, on bone 3); hhl James has the right hands and the flashlight, hhh James
// only the flashlight; Born From a Wish Maria (lxx_mar) her hands and what they hold (3..7).
typedef struct { u8 draw, pose, bone; } LayoutPart;
typedef struct {
	const char* name;
	u16 draws, bones;
	LayoutPart part[24];
} PartsLayout;

#define HANDS(d) \
	{ d, 3, 34 }, { d + 1, 4, 34 }, { d + 2, 5, 34 }, { d + 3, 6, 34 }, { d + 4, 7, 34 }, { d + 5, 8, 34 }, \
	{ d + 6, 9, 34 }, { d + 7, 10, 34 }, { d + 8, 11, 34 }, { d + 9, 12, 34 }, { d + 10, 13, 34 }
#define LEFT_HANDS(d) \
	{ d, 14, 33 }, { d + 1, 15, 33 }, { d + 2, 16, 33 }, { d + 3, 17, 33 }, { d + 4, 18, 33 }, \
	{ d + 5, 19, 33 }, { d + 6, 20, 33 }
static const PartsLayout LAYOUTS[] = {
	{ "hll_jms", 31, 41, { HANDS(6), LEFT_HANDS(17), { 25, 21, 3 }, { 26, 21, 3 } } },
	{ "lll_jms", 31, 41, { HANDS(5), LEFT_HANDS(16), { 25, 21, 3 }, { 26, 21, 3 } } },
	{ "hhl_jms", 25, 56, { HANDS(7), { 19, 21, 3 }, { 20, 21, 3 } } },
	{ "hhh_jms", 15, 71, { { 9, 21, 3 }, { 10, 21, 3 } } },
	{ "lxx_mar", 31, 36, { { 9, 3, 32 }, { 10, 4, 32 }, { 11, 5, 32 }, { 12, 6, 30 }, { 16, 4, 32 }, { 17, 5, 32 },
	                       { 18, 7, 30 } } },
};
#undef HANDS
#undef LEFT_HANDS

static void parts_from_layout(Character* c, const char* name)
{
	const PartsLayout* l = NULL;
	for (u32 i = 0; i < sizeof LAYOUTS / sizeof LAYOUTS[0]; i++)
		if (!strcmp(name, LAYOUTS[i].name))
			l = &LAYOUTS[i];
	if (!l || c->n_draws != l->draws || c->n_bones != l->bones)
		return;
	for (u32 i = 0; i < c->n_draws; i++)
		if (c->draws[i].flags >> 8)
			return;                      // the pack has them
	const LayoutPart* p;
	for (p = l->part; p < l->part + 24 && p->pose; p++)
		if (!c->draws[p->draw].palette_count || c->draws[p->draw].palette[0] != p->bone)
			return;
	for (p = l->part; p < l->part + 24 && p->pose; p++)
		c->draws[p->draw].flags |= (u32)p->pose << 8;
}

static void tex_setup(C3D_Tex* t)
{
	C3D_TexSetFilter(t, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetFilterMipmap(t, GPU_LINEAR);
	C3D_TexSetWrap(t, GPU_REPEAT, GPU_REPEAT);
}

// ---------------------------------------------------------------- shared textures (chr.h chr_tex_hold)

#define SHARE_MAX 256
typedef struct {
	char path[72];
	C3D_Tex tex;                         // data NULL: a free place
	int refs;
	bool small;                          // a draft (below)
} ShareTex;
static ShareTex s_share[SHARE_MAX];
static LightLock s_share_lock = 1;       // chr_tex_have comes from the reader thread
static bool s_hold;

static ShareTex* share_find(const char* path)
{
	for (int i = 0; i < SHARE_MAX; i++)
		if (s_share[i].tex.data && !strcmp(s_share[i].path, path))
			return &s_share[i];
	return NULL;
}

bool chr_tex_have(const char* path)
{
	LightLock_Lock(&s_share_lock);
	bool have = share_find(path) != NULL;
	LightLock_Unlock(&s_share_lock);
	return have;
}

// A texture just loaded, used by one model. No place or a long path: it stays that model's alone.
static ShareTex* share_add(const char* path, const C3D_Tex* t)
{
	if (strlen(path) >= sizeof s_share[0].path)
		return NULL;
	for (int i = 0; i < SHARE_MAX; i++)
		if (!s_share[i].tex.data) {
			LightLock_Lock(&s_share_lock);
			strcpy(s_share[i].path, path);
			s_share[i].tex = *t;
			s_share[i].refs = 1;
			LightLock_Unlock(&s_share_lock);
			return &s_share[i];
		}
	return NULL;
}

// One model less uses it: true when the caller is to free it.
static bool share_drop(const C3D_Tex* t)
{
	for (int i = 0; i < SHARE_MAX; i++) {
		ShareTex* s = &s_share[i];
		if (s->tex.data != t->data || !t->data)
			continue;
		if (--s->refs > 0 || (s_hold && s->path[0]))
			return false;
		LightLock_Lock(&s_share_lock);
		memset(s, 0, sizeof *s);
		LightLock_Unlock(&s_share_lock);
		return true;
	}
	return true;
}

// Frees what hold kept; false when there was nothing.
static bool share_purge(void)
{
	bool any = false;
	for (int i = 0; i < SHARE_MAX; i++) {
		ShareTex* s = &s_share[i];
		if (!s->tex.data || s->refs > 0)
			continue;
		C3D_Tex t = s->tex;
		LightLock_Lock(&s_share_lock);
		memset(s, 0, sizeof *s);
		LightLock_Unlock(&s_share_lock);
		C3D_TexDelete(&t);
		any = true;
	}
	return any;
}

bool chr_tex_hold(bool on)
{
	bool was = s_hold;
	s_hold = on;
	if (was && !on)
		share_purge();
	return was;
}

// ---------------------------------------------------------------- drafts (chr.h chr_refine)

#define DRAFT_MAX 48
static struct { Character* c; int i; bool asked; char path[112]; } s_draft[DRAFT_MAX];
static int s_ndraft;
static C3D_Tex s_retired[4];
static int s_nretired;

static void draft_add(Character* c, int i, const char* path)
{
	if (s_ndraft == DRAFT_MAX)
		return;                          // stays at its 512 level
	s_draft[s_ndraft].c = c;
	s_draft[s_ndraft].i = i;
	s_draft[s_ndraft].asked = false;
	snprintf(s_draft[s_ndraft].path, sizeof s_draft[0].path, "%.111s", path);
	s_ndraft++;
}

static void draft_forget(const Character* c)
{
	for (int k = 0; k < s_ndraft;)
		if (s_draft[k].c == c)
			s_draft[k] = s_draft[--s_ndraft];
		else
			k++;
}

void chr_reap(void)
{
	s_ring_at ^= 1;                      // the sorted triangles' indices: the frame before's are the other half
	s_ring_used = 0;
	for (int i = 0; i < s_nretired; i++)
		C3D_TexDelete(&s_retired[i]);
	s_nretired = 0;
}

void chr_refine(void)
{
	for (int k = 0; k < s_ndraft; k++) {
		if (!s_draft[k].asked) {
			if (stream_file_state(s_draft[k].path) == -2) {
				s_draft[k] = s_draft[--s_ndraft];   // no reader thread: it stays at its 512 level
				return;
			}
			stream_want_file(s_draft[k].path);
			s_draft[k].asked = true;
			continue;
		}
		int st = stream_file_state(s_draft[k].path);
		if (st == 0)
			continue;
		if (st < 0) {                    // dropped (a full queue, a warp): asked again
			s_draft[k].asked = false;
			continue;
		}
		long n = 0;
		u8* d = stream_take_file(s_draft[k].path, &n);
		char path[sizeof s_draft[0].path];
		strcpy(path, s_draft[k].path);
		C3D_Tex t;
		Tex3DS_Texture t3x = d && s_nretired < 4 ? Tex3DS_TextureImport(d, n, &t, NULL, false) : NULL;
		free(d);
		if (t3x) {
			Tex3DS_TextureFree(t3x);
			tex_setup(&t);
			ShareTex* old = share_find(path);
			if (old)
				old->path[0] = 0;        // no other model finds the small one from here on
			ShareTex* s = share_add(path, &t);
			// every model that has the small one takes this one; without a place in the table only the
			// first does, and the others ask for it again
			int used = 0;
			for (int j = 0; j < s_ndraft;) {
				if (strcmp(s_draft[j].path, path) || (!s && used)) {
					j++;
					continue;
				}
				C3D_Tex* at = &s_draft[j].c->tex[s_draft[j].i];
				if (share_drop(at))
					s_retired[s_nretired++] = *at;   // the frame in flight may still sample it
				*at = t;
				used++;
				s_draft[j] = s_draft[--s_ndraft];
			}
			if (s)
				s->refs = used;
			for (int j = 0; j < s_ndraft; j++)
				if (!strcmp(s_draft[j].path, path))
					s_draft[j].asked = false;
		} else {
			s_draft[k] = s_draft[--s_ndraft];
		}
		return;                          // one swap a frame
	}
}

static Tex3DS_Texture tex_import(const void* d, long n, C3D_Tex* t)
{
	Tex3DS_Texture r = Tex3DS_TextureImport(d, n, t, NULL, false);
	if (!r && share_purge())             // no memory: what chr_tex_hold keeps goes first
		r = Tex3DS_TextureImport(d, n, t, NULL, false);
	return r;
}

// Character.ball, for out_of_view below
static void balls_make(Character* c)
{
	float lo[CHR_MAX_BONES][3], hi[CHR_MAX_BONES][3];
	for (u32 b = 0; b < c->n_bones; b++)
		for (int k = 0; k < 3; k++)
			lo[b][k] = 1e9f, hi[b][k] = -1e9f;
	u16* seen = calloc(c->n_vertices + 1, sizeof(u16));   // the last draw + 1 that had the vertex: each once
	for (u32 i = 0; i < c->n_draws && seen; i++) {
		const ChrDraw* d = &c->draws[i];
		for (u32 n = 0; n < d->index_count; n++) {
			const u32 v = d->indices[n];
			if (seen[v] == i + 1)
				continue;
			seen[v] = (u16)(i + 1);
			const float* p = (const float*)((const u8*)c->vertices + v * CHR_VERTEX_SIZE);
			const u8* q = (const u8*)&p[5];      // four palette slots x 3, four weights
			for (int j = 0; j < 4; j++) {
				const u32 b = d->palette[q[j] / 3 % CHR_PALETTE_MAX];
				if (!q[4 + j] || b >= c->n_bones)
					continue;
				for (int k = 0; k < 3; k++) {
					const float at = p[k];
					if (at < lo[b][k])
						lo[b][k] = at;
					if (at > hi[b][k])
						hi[b][k] = at;
				}
			}
		}
	}
	for (u32 b = 0; b < c->n_bones; b++) {
		float r = 0.0f;
		for (int k = 0; k < 3; k++) {
			float h = (hi[b][k] - lo[b][k]) * 0.5f;
			c->ball[b][k] = lo[b][k] + h;
			r += h * h;
		}
		c->ball[b][3] = !seen ? 1e9f : hi[b][0] < lo[b][0] ? -1.0f : sqrtf(r) * 1.02f + 1.0f;
	}
	free(seen);
}

bool chr_kg1_path(char* out, size_t n, const char* dir, const char* name)
{
	// The load records (0x493260, 0x493430, the scenes' from 0x8c0000 on) give the models whose own .kg1 is
	// empty another's: its parts sit on the same joints of both
	static const char* const PAIR[][2] = {
		{ "hll_jms", "hhh_jms" }, { "lll_jms", "hhh_jms" }, { "hhl_jms", "hhh_jms" }, { "lll_edi", "hhh_edi" },
		{ "lll_mar", "hhh_mar" }, { "lxx_mar", "hhh_mar" },
	};
	for (u32 i = 0; i < sizeof PAIR / sizeof *PAIR; i++)
		if (!strcmp(name, PAIR[i][0])) {
			int len = strcmp(name, "lxx_mar") ? (int)strlen(dir) : (int)(strrchr(dir, '/') - dir);
			snprintf(out, n, "%.*s%s/%s.kg1", len, dir, dir[len] ? "/mar" : "", PAIR[i][1]);
			return i >= 4;
		}
	snprintf(out, n, "%s/%s.kg1", dir, name);
	return false;
}

// 0x5aab50: hhh_mar.kg1's bones in lll_mar and lxx_mar (kinds 0x105 and 0x10e)
static void kg1_maria(Character* c)
{
	static const u8 from[8] = { 27, 29, 30, 32, 38, 39, 40, 41 }, to[8] = { 20, 21, 22, 23, 29, 30, 31, 32 };
	u8* d = c->kg1;
	if (!d || c->kg1_size < 16)
		return;
	u32 o = 16;
	for (int k = *(const s16*)(d + 4); k > 0 && o + 0x60 <= c->kg1_size; k--) {
		s16* bone = (s16*)(d + o + 4);
		for (int i = 0; i < 8; i++)
			if (*bone == from[i]) {
				*bone = to[i];
				break;
			}
		int ngeo = *(const s16*)(d + o + 6);
		o += 0x60;
		for (; ngeo > 0 && o + 16 <= c->kg1_size; ngeo--)
			o += 16u * (u32)*(const s16*)(d + o + 6);
	}
}

bool chr_load(Character* c, const char* dir, const char* name, char* err, size_t errlen)
{
	memset(c, 0, sizeof *c);
	char path[256];
	snprintf(path, sizeof path, "%s/%s.s3c", dir, name);
	long size;
	u8* d = read_file(path, &size);
	if (!d) {
		snprintf(err, errlen, "cannot read %s", path);
		return false;
	}
	S3CHeader* h = (S3CHeader*)d;
	if (memcmp(h->magic, "S3C1", 4) || h->version != 2 || h->bones > CHR_MAX_BONES || h->textures > CHR_MAX_TEX) {
		free(d);
		snprintf(err, errlen, "%s: unsupported S3C", path);
		return false;
	}
	c->n_bones = h->bones;
	c->n_draws = h->draws;
	c->n_vertices = h->vertices;
	c->n_textures = h->textures;
	memcpy(c->bbox_min, h->bbox_min, sizeof c->bbox_min);
	memcpy(c->bbox_max, h->bbox_max, sizeof c->bbox_max);
	memcpy(c->parents, d + h->ofs_parents, h->bones);
	memcpy(c->inv_bind, d + h->ofs_inv_bind, h->bones * sizeof(Mtx34));
	memcpy(c->bind_local, d + h->ofs_bind_local, h->bones * sizeof(Mtx34));

	c->vertices = linearAlloc(h->vertices * CHR_VERTEX_SIZE);
	c->draws = calloc(h->draws ? h->draws : 1, sizeof(ChrDraw));
	if (!c->vertices || !c->draws) {
		free(d);
		chr_free(c);
		snprintf(err, errlen, "out of memory");
		return false;
	}
	memcpy(c->vertices, d + h->ofs_vertices, h->vertices * CHR_VERTEX_SIZE);
	const u16* idx = (const u16*)(d + h->ofs_indices);
	const u8* dr = d + h->ofs_draws;
	for (u32 i = 0; i < h->draws; i++, dr += 48) {
		ChrDraw* cd = &c->draws[i];
		memcpy(cd, dr, 20 + CHR_PALETTE_MAX);
		cd->indices = linearAlloc(cd->index_count * sizeof(u16));
		if (!cd->indices) {
			free(d);
			chr_free(c);
			snprintf(err, errlen, "out of memory (indices)");
			return false;
		}
		memcpy(cd->indices, idx + cd->first_index, cd->index_count * sizeof(u16));
	}
	const u32* tex_ids = (const u32*)(d + h->ofs_textures);
	for (u32 i = 0; i < h->textures; i++) {
		snprintf(path, sizeof path, "%s/tex/%08lx.t3x", dir, (unsigned long)tex_ids[i]);
		long tsize = 0;
		bool draft = false;
		ShareTex* same = share_find(path);
		if (same) {                          // another model has it, or had it (chr_tex_hold)
			c->tex[i] = same->tex;
			c->tex_ok[i] = true;
			same->refs++;
			if (stream_file_state(path) == 1)
				free(stream_take_file(path, &tsize));
			if (same->small)
				draft_add(c, i, path);
			continue;
		}
		void* blob = stream_take_file_ex(path, &tsize, &draft);
		Tex3DS_Texture t = NULL;
		if (blob) {
			t = tex_import(blob, tsize, &c->tex[i]);
			free(blob);
		} else {
			FILE* f = sd_open(path);
			if (!f)
				continue;
			sdsim_open();
			blob = t3x_read_capped(f, profile_tex_max_chr(), &tsize, NULL);
			fclose(f);
			if (blob) {
				t = tex_import(blob, tsize, &c->tex[i]);
				free(blob);
			}
		}
		if (!t)
			continue;
		Tex3DS_TextureFree(t);
		tex_setup(&c->tex[i]);
		c->tex_ok[i] = true;
		ShareTex* s = share_add(path, &c->tex[i]);
		if (s)
			s->small = draft;
		if (draft)
			draft_add(c, i, path);
	}
	free(d);
	bool maria = chr_kg1_path(path, sizeof path, dir, name);   // shadow model, optional (shadow.c)
	long kg1_size = 0;
	c->kg1 = read_file(path, &kg1_size);
	c->kg1_size = c->kg1 ? (u32)kg1_size : 0;
	if (maria)
		kg1_maria(c);
	for (u32 b = 0; b < c->n_bones; b++)   // bind pose until the first chr_pose
		for (int r = 0; r < 3; r++)
			for (int k = 0; k < 4; k++)
				c->skin[b].m[r][k] = (r == k) ? 1.0f : 0.0f;
	memset(c->parts, 0xff, sizeof c->parts);
	parts_from_layout(c, name);
	sort_make(c);
	balls_make(c);
	return true;
}

void chr_set_parts(Character* c, int a, int b, int d)
{
	memset(c->parts, 0, sizeof c->parts);
	c->parts[0] = 1;
	c->parts[a >> 5] |= 1u << (a & 31);
	c->parts[b >> 5] |= 1u << (b & 31);
	c->parts[d >> 5] |= 1u << (d & 31);
}

void chr_free(Character* c)
{
	draft_forget(c);
	if (c->draws)
		for (u32 i = 0; i < c->n_draws; i++)
			if (c->draws[i].indices)
				linearFree(c->draws[i].indices);
	free(c->draws);
	free(c->sort);
	vtxmem_drop(c->vertices);
	if (c->vertices)
		linearFree(c->vertices);
	for (u32 i = 0; i < CHR_MAX_TEX; i++)
		if (c->tex_ok[i] && share_drop(&c->tex[i]))
			C3D_TexDelete(&c->tex[i]);
	free(c->kg1);
	memset(c, 0, sizeof *c);
}

bool anim_load(Anim* a, const char* path)
{
	memset(a, 0, sizeof *a);
	long size;
	u8* d = read_file(path, &size);
	if (!d)
		return false;
	if (memcmp(d, "S3A1", 4) || size < 16) {
		free(d);
		return false;
	}
	u32 bones = ((u32*)d)[2], frames = ((u32*)d)[3];
	if ((long)(16 + (u64)bones * frames * sizeof(AnmKey)) > size) {
		free(d);
		return false;
	}
	a->bones = bones;
	a->frames = frames;
	a->keys = malloc((size_t)bones * frames * sizeof(AnmKey));
	if (a->keys)
		memcpy(a->keys, d + 16, (size_t)bones * frames * sizeof(AnmKey));
	free(d);
	return a->keys != NULL;
}

void anim_free(Anim* a)
{
	free(a->keys);
	memset(a, 0, sizeof *a);
}

int clips_load(AnimClip* clips, int max, const char* path)
{
	FILE* f = fopen(path, "r");
	if (!f)
		return 0;
	int n = 0, loop;
	unsigned s, e;
	char name[16];
	while (n < max && fscanf(f, "%15s %u %u %d", name, &s, &e, &loop) == 4) {
		strcpy(clips[n].name, name);
		clips[n].start = s;
		clips[n].end = e;
		clips[n].loop = loop != 0;
		n++;
	}
	fclose(f);
	return n;
}

// R = Rz * Ry * Rx (Euler order ZYX), angles in 4.12 fixed-point radians
static void euler_zyx(float out[3][3], const s16 r[3])
{
	float x = r[0] / 4096.0f, y = r[1] / 4096.0f, z = r[2] / 4096.0f;
	float cx = cosf(x), sx = sinf(x), cy = cosf(y), sy = sinf(y), cz = cosf(z), sz = sinf(z);
	out[0][0] = cz * cy; out[0][1] = cz * sy * sx - sz * cx; out[0][2] = cz * sy * cx + sz * sx;
	out[1][0] = sz * cy; out[1][1] = sz * sy * sx + cz * cx; out[1][2] = sz * sy * cx - cz * sx;
	out[2][0] = -sy;     out[2][1] = cy * sx;                out[2][2] = cy * cx;
}

static void mul34(Mtx34* o, const Mtx34* a, const Mtx34* b)
{
	Mtx34 r;
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 4; j++)
			r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j];
		r.m[i][3] += a->m[i][3];
	}
	*o = r;
}

static void local_of(Mtx34* L, const Character* c, const AnmKey* k, u32 b)
{
	*L = c->bind_local[b];
	if (k && (k->flags & 1)) {
		float R[3][3];
		euler_zyx(R, k->rot);
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				L->m[i][j] = R[i][j];
	}
	if (k && (k->flags & 2))
		for (int i = 0; i < 3; i++)
			L->m[i][3] = k->trans[i];
}

// The local (parent-relative) transforms of every bone at a fractional frame; frames are blended
// linearly. A looping clip (lo..hi, hi > lo) blends its last frame back to its first, as the PC's
// anime step does (0x551820 mode 1: the next key after the end is the clip's start), never on into
// the clip stored after it. False when the animation does not fit the model (the bind pose is used then).
static bool pose_locals(const Character* c, const Anim* a, float frame, int lo, int hi, Mtx34* out)
{
	if (!a || !a->keys || a->bones != c->n_bones) {
		for (u32 b = 0; b < c->n_bones; b++)
			out[b] = c->bind_local[b];
		return false;
	}
	if (frame < 0) frame = 0;
	u32 f0 = (u32)frame;
	if (f0 >= a->frames) f0 = a->frames - 1;
	u32 f1 = f0 + 1 < a->frames ? f0 + 1 : f0;
	if (hi > lo && lo >= 0 && f0 == (u32)hi && (u32)hi < a->frames)
		f1 = (u32)lo;
	float t = frame - (float)f0;
	for (u32 b = 0; b < c->n_bones; b++) {
		Mtx34 L0, L1, L;
		local_of(&L0, c, &a->keys[f0 * a->bones + b], b);
		if (t > 0.001f && f1 != f0) {
			// blend matrices then re-orthonormalise the rotation (cheap and adequate for 30 fps keys)
			local_of(&L1, c, &a->keys[f1 * a->bones + b], b);
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 4; j++)
					L.m[i][j] = L0.m[i][j] + (L1.m[i][j] - L0.m[i][j]) * t;
			for (int j = 0; j < 3; j++) {
				float n = sqrtf(L.m[0][j] * L.m[0][j] + L.m[1][j] * L.m[1][j] + L.m[2][j] * L.m[2][j]);
				if (n > 1e-6f)
					for (int i = 0; i < 3; i++)
						L.m[i][j] /= n;
			}
		} else {
			L = L0;
		}
		out[b] = L;
	}
	return true;
}

bool chr_bone_at(const Character* c, const Anim* a, float frame, int bone, float joint[3], float x_axis[3])
{
	static Mtx34 local[CHR_MAX_BONES];
	if (bone < 0 || bone >= (int)c->n_bones || !pose_locals(c, a, frame, 0, 0, local))
		return false;
	Mtx34 w = local[bone], up;
	for (int b = c->parents[bone]; b != 255; b = c->parents[b]) {
		mul34(&up, &local[b], &w);
		w = up;
	}
	for (int i = 0; i < 3; i++)
		joint[i] = w.m[i][3], x_axis[i] = w.m[i][0];
	return true;
}

// world = R(about the bone's joint) * world, so the bone and everything below it turn
static void turn_about_joint(Mtx34* w, float yaw, float pitch)
{
	float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
	// R = Ry(yaw) * Rx(pitch); Rx(p) tips +z towards -y (up, Y points down), Ry turns +z towards +x
	float R[3][3] = {
		{ cy, sy * sp, sy * cp },
		{ 0.0f, cp, -sp },
		{ -sy, cy * sp, cy * cp },
	};
	Mtx34 o = *w;
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			o.m[i][j] = R[i][0] * w->m[0][j] + R[i][1] * w->m[1][j] + R[i][2] * w->m[2][j];
	*w = o;      // the joint (column 3) stays where it is
}

static void pose_finish_turned(Character* c, const Mtx34* local, const ChrBlend* look, const int arm[2], float arm_pitch)
{
	static Mtx34 world[CHR_MAX_BONES];
	for (u32 b = 0; b < c->n_bones; b++) {
		if (c->parents[b] == 255) world[b] = local[b];
		else mul34(&world[b], &world[c->parents[b]], &local[b]);
		if (arm && arm_pitch != 0.0f && ((int)b == arm[0] || (int)b == arm[1]))
			turn_about_joint(&world[b], 0.0f, arm_pitch);
		if (look && (look->look_yaw != 0.0f || look->look_pitch != 0.0f)) {
			if ((int)b == look->look_neck)
				turn_about_joint(&world[b], look->look_yaw * look->neck_share, look->look_pitch * look->neck_share);
			else if ((int)b == look->look_head)
				turn_about_joint(&world[b], look->look_yaw * (1.0f - look->neck_share),
				                 look->look_pitch * (1.0f - look->neck_share));
		}
		mul34(&c->skin[b], &world[b], &c->inv_bind[b]);
	}
}

static void pose_finish_look(Character* c, const Mtx34* local, const ChrBlend* look)
{
	pose_finish_turned(c, local, look, look ? look->arm_bone : NULL, look ? look->arm_pitch : 0.0f);
}

static void pose_finish(Character* c, const Mtx34* local) { pose_finish_look(c, local, NULL); }

void chr_pose_loop(Character* c, const Anim* a, float frame, int start, int end)
{
	static Mtx34 local[CHR_MAX_BONES];
	pose_locals(c, a, frame, start, end, local);
	pose_finish(c, local);
}

void chr_pose_loop_arms(Character* c, const Anim* a, float frame, int start, int end, const int arm[2], float pitch)
{
	static Mtx34 local[CHR_MAX_BONES];
	pose_locals(c, a, frame, start, end, local);
	pose_finish_turned(c, local, NULL, arm, pitch);
}

void chr_pose(Character* c, const Anim* a, float frame) { chr_pose_loop(c, a, frame, 0, 0); }

// a + (b - a) * w for a rotation and translation, then Gram-Schmidt so the result stays a rotation
// even when the two are far apart (lerping matrices alone would shear and shrink the bone).
static void mix34(Mtx34* o, const Mtx34* a, const Mtx34* b, float w)
{
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
			o->m[i][j] = a->m[i][j] + (b->m[i][j] - a->m[i][j]) * w;
	float x[3] = { o->m[0][0], o->m[1][0], o->m[2][0] }, y[3] = { o->m[0][1], o->m[1][1], o->m[2][1] };
	float n = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
	if (n < 1e-6f) {
		*o = w < 0.5f ? *a : *b;
		return;
	}
	for (int i = 0; i < 3; i++)
		x[i] /= n;
	float d = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
	for (int i = 0; i < 3; i++)
		y[i] -= d * x[i];
	n = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
	if (n < 1e-6f) {
		*o = w < 0.5f ? *a : *b;
		return;
	}
	for (int i = 0; i < 3; i++)
		y[i] /= n;
	float z[3] = { x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0] };
	for (int i = 0; i < 3; i++)
		o->m[i][0] = x[i], o->m[i][1] = y[i], o->m[i][2] = z[i];
}

void chr_blend_start(ChrBlend* b, float seconds)
{
	b->sync = NULL;
	if (!b->have_last || seconds <= 0.0f) {
		b->t = b->dur = 0.0f;
		return;
	}
	// a blend that starts while another runs leaves from the mixed pose shown last
	memcpy(b->from, b->last, sizeof b->from);
	b->t = 0.0f;
	b->dur = seconds;
}

void chr_blend_start_sync(ChrBlend* b, const Anim* a, float from_start, float to_start, float len, float seconds)
{
	chr_blend_start(b, seconds);
	if (b->dur > 0.0f && len > 0.0f) {
		b->sync = a;
		b->sync_from = from_start;
		b->sync_to = to_start;
		b->sync_len = len;
	}
}

void chr_pose_blend(Character* c, const Anim* a, float frame, ChrBlend* b, float dt)
{
	static Mtx34 local[CHR_MAX_BONES], upper[CHR_MAX_BONES];
	pose_locals(c, a, frame, b->loop_start, b->loop_end, local);
	if (b->upper_root >= 0 && b->upper_root < (int)c->n_bones && b->upper_anim &&
	    pose_locals(c, b->upper_anim, b->upper_frame, b->upper_loop_start, b->upper_loop_end, upper)) {
		for (u32 i = 0; i < c->n_bones; i++) {
			u32 r = i;
			for (int k = 0; k < CHR_MAX_BONES && c->parents[r] != 255; k++)
				r = c->parents[r];
			if ((int)r == b->upper_root)
				local[i] = upper[i];
		}
	}
	if (b->t < b->dur) {
		b->t += dt;
		float w = b->t >= b->dur ? 1.0f : b->t / b->dur;
		if (b->sync) {
			float rel = fmodf(frame - b->sync_to, b->sync_len);
			if (rel < 0.0f)
				rel += b->sync_len;
			pose_locals(c, b->sync, b->sync_from + rel, (int)b->sync_from,
			            (int)(b->sync_from + b->sync_len) - 1, b->from);
		}
		for (u32 i = 0; i < c->n_bones; i++)
			mix34(&local[i], &b->from[i], &local[i], w);
	}
	memcpy(b->last, local, sizeof(Mtx34) * c->n_bones);
	b->have_last = true;
	pose_finish_look(c, local, b);
}

// Whether nothing of it can be in view: every bone's ball is outside the same side of the view volume. A
// vertex lies between where its bones put it, so inside the balls' hull. 3DS-only, and no pixel changes. The
// view's sides come from the uniforms, as in sort_view.
bool chr_cull = true;

static bool out_of_view(const Character* c, int uBones)
{
	if (!chr_cull || c->live || uBones < 8)
		return false;
	const C3D_FVec* P = &C3D_FVUnif[GPU_VERTEX_SHADER][uBones - 8];
	const C3D_FVec* M = &C3D_FVUnif[GPU_VERTEX_SHADER][uBones - 4];
	float clip[4][4], side[6][4];
	for (int r = 0; r < 4; r++)
		for (int k = 0; k < 4; k++)
			clip[r][k] = P[r].x * M[0].c[3 - k] + P[r].y * M[1].c[3 - k] + P[r].z * M[2].c[3 - k] + P[r].w * M[3].c[3 - k];
	for (int i = 0; i < 6; i++) {        // x, y in -w..w, z in -w..0
		float n = 0.0f;
		for (int k = 0; k < 4; k++) {
			side[i][k] = i == 5 ? -clip[2][k] : clip[3][k] + (i & 1 ? -clip[i >> 1][k] : clip[i >> 1][k]);
			n += k < 3 ? side[i][k] * side[i][k] : 0.0f;
		}
		n = n > 0.0f ? 1.0f / sqrtf(n) : 0.0f;
		for (int k = 0; k < 4; k++)
			side[i][k] *= n;
	}
	int out = 0x3f;
	for (u32 b = 0; b < c->n_bones && out; b++) {
		const float* o = c->ball[b];
		if (o[3] < 0.0f)
			continue;
		const Mtx34* s = &c->skin[b];
		float at[3], scale = 0.0f;
		for (int r = 0; r < 3; r++)
			at[r] = s->m[r][0] * o[0] + s->m[r][1] * o[1] + s->m[r][2] * o[2] + s->m[r][3];
		for (int k = 0; k < 3; k++)
			scale = fmaxf(scale, s->m[0][k] * s->m[0][k] + s->m[1][k] * s->m[1][k] + s->m[2][k] * s->m[2][k]);
		const float r = o[3] * (scale > 1.01f ? sqrtf(scale) : 1.0f);
		for (int i = 0; i < 6; i++)
			if (out >> i & 1 && side[i][0] * at[0] + side[i][1] * at[1] + side[i][2] * at[2] + side[i][3] >= -r)
				out &= ~(1 << i);
	}
	return out != 0;
}

void chr_draw(Character* c, int uBones)
{
	if (out_of_view(c, uBones))
		return;
	C3D_BufInfo* bi = C3D_GetBufInfo();
	BufInfo_Init(bi);
	BufInfo_Add(bi, c->live ? c->vertices : vtxmem(c->vertices, c->n_vertices * CHR_VERTEX_SIZE, VTX_MODEL),
		CHR_VERTEX_SIZE, 5, 0x43210);
	// Consecutive draws often use the same palette, texture and texenv: only what changes is sent
	// (each palette slot is three uniform vectors, and citro3d re-sends whatever is written).
	const ChrDraw* prev = NULL;
	int env_mode = -1, tex_slot = -1, alpha = 1;
	u32 gloss_now = 0;
	// The transparent parts (flags bit 1: hair, eyelashes, Angela's bangs) come after the opaque ones,
	// as 0x504be0 queues them after 0x501be0: blended by their texture's alpha, alpha test above 0,
	// depth tested and written (0x503450), far to near across the model (sort_view above).
	bool blended = false;
	for (u32 n = 0; n < 2 * c->n_draws; n++) {
		u32 i = n < c->n_draws ? n : n - c->n_draws;
		ChrDraw* d = &c->draws[i];
		bool transparent = (d->flags & 2) != 0;
		if (!transparent != (n < c->n_draws))
			continue;
		if (transparent && !blended && (d = sort_view(c, uBones)) != NULL) {
			n = 2 * c->n_draws;              // all of them as one draw: the last
			if (!d->index_count)
				break;
		} else if (transparent) {
			d = &c->draws[i];
		}
		u32 pose = d->flags >> 8 & 0xff;
		if (!(c->parts[pose >> 5] >> (pose & 31) & 1))
			continue;
		if (transparent && !blended) {
			C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
			               GPU_ZERO, GPU_ONE);
			C3D_AlphaTest(true, GPU_GREATER, 0);
			blended = true;
			alpha = 1;
		}
		bool same_palette = prev && prev->palette_count >= d->palette_count &&
		                    !memcmp(prev->palette, d->palette, d->palette_count);
		if (!same_palette) {
			C3D_FVec* u = C3D_FVUnifWritePtr(GPU_VERTEX_SHADER, uBones, d->palette_count * 3);
			for (u32 s = 0; s < d->palette_count; s++) {
				const Mtx34* m = &c->skin[d->palette[s]];
				for (int r = 0; r < 3; r++)
					u[s * 3 + r] = FVec4_New(m->m[r][0], m->m[r][1], m->m[r][2], m->m[r][3]);
			}
			prev = d;
		}
		bool textured = d->texture_slot < c->n_textures && c->tex_ok[d->texture_slot];
		if (textured && (int)d->texture_slot != tex_slot) {
			C3D_TexBind(0, &c->tex[d->texture_slot]);
			tex_slot = (int)d->texture_slot;
		}
		if ((int)textured != env_mode) {
			// stage 0 doubles the half-strength lighting (chr_light_color) and clamps it to 1, as
			// the fragment lighting's own sum would be (x4 for a quarter-strength one, chr_light_range);
			// stage 1 puts the texture on it
			C3D_TexEnv* env = C3D_GetTexEnv(0);
			C3D_TexEnvInit(env);
			C3D_TexEnvSrc(env, C3D_RGB, GPU_FRAGMENT_PRIMARY_COLOR, 0, 0);
			C3D_TexEnvSrc(env, C3D_Alpha, textured ? GPU_TEXTURE0 : GPU_PRIMARY_COLOR, 0, 0);
			C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
			if (s_light_masked) {
				C3D_TexEnvSrc(env, C3D_RGB, GPU_FRAGMENT_SECONDARY_COLOR, textured ? GPU_TEXTURE0 : GPU_PRIMARY_COLOR,
				              GPU_FRAGMENT_PRIMARY_COLOR);
				C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
				C3D_TexEnvFunc(env, C3D_RGB, GPU_MULTIPLY_ADD);
			}
			C3D_TexEnvScale(env, C3D_RGB, s_light_range == 4 ? GPU_TEVSCALE_4 : GPU_TEVSCALE_2);
			C3D_TexEnv* e1 = C3D_GetTexEnv(1);
			C3D_TexEnvInit(e1);
			if (textured) {
				C3D_TexEnvSrc(e1, C3D_RGB, GPU_TEXTURE0, GPU_PREVIOUS, 0);
				C3D_TexEnvSrc(e1, C3D_Alpha, GPU_PREVIOUS, 0, 0);
				C3D_TexEnvFunc(e1, C3D_RGB, GPU_MODULATE);
				C3D_TexEnvFunc(e1, C3D_Alpha, GPU_REPLACE);
			}
			env_mode = (int)textured;
			if (gloss_now)                   // stage 1 is as without a highlight again
				gloss_set(gloss_now = 0);
		}
		u32 gloss = s_gloss.env && textured && d->flags >> 16 & 0xff ? d->flags >> 16 : 0;
		if (gloss != gloss_now)
			gloss_set(gloss_now = gloss);
		// No alpha test: the PC draws its character and item models opaque. Their DXT5 alpha holds
		// gloss and specular masks (the Lying Figure's sheath is 65 % under 0x60, James' hands 5 %),
		// so the test the port used to make from "the texture has alpha" (flags bit 0) cut holes in
		// them and all but erased some stage models.
		if (alpha && !blended) {
			C3D_AlphaTest(false, GPU_ALWAYS, 0);
			alpha = 0;
		}
		// the primitive's back face culling flag (flags bit 2), under the PC's CW cull mode (main.c)
		C3D_CullFace(d->flags & 4 ? GPU_CULL_BACK_CCW : GPU_CULL_NONE);
		C3D_DrawElements(GPU_TRIANGLES, d->index_count, C3D_UNSIGNED_SHORT, d->indices);
		gpucost_px(GC_CHR, 0.0f, d->index_count);
	}
	C3D_CullFace(GPU_CULL_NONE);
	if (gloss_now)
		gloss_set(0);
	if (blended) {
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
		C3D_AlphaTest(false, GPU_ALWAYS, 0);
	}
	if (env_mode >= 0) {     // leave the combiner as the old one-stage setup did: stage 1 passes through
		C3D_TexEnvScale(C3D_GetTexEnv(0), C3D_RGB, GPU_TEVSCALE_1);
		C3D_TexEnvInit(C3D_GetTexEnv(1));
	}
}
