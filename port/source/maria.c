#include "chrlight.h"
#include "maria.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bgm.h"
#include "chr.h"
#include "events.h"
#include "move.h"
#include "prog.h"
#include "sfx.h"
#include "stereo.h"
#include "water.h"
#include "shadow.h"

// The PC keeps all of this in shMariaWork (sh2mar at 0x1fb3860; the PS2 beta's struct gives the
// members' names). Each frame (0x539ea0) runs her damage step (0x52d280), the trail she follows
// (MariaSetStraightRoot 0x52adc0), the main state (0x52b8d0 picks it, the table 0x8bced0 runs it), the
// sub state it asks for (0x8bcef0) with its motion (0x52bb80), her move (0x52bdf0), height, column
// and head (0x52d520), and her sounds (0x52d540).

#define PI 3.14159265f
#define TRAIL 12                  // DAT_01fb38b8: James' last positions, one every half second
#define RADIUS 150.0f             // her hit column (DAT_01fb3ae8)
#define ROOM_NO_IDLE 0x46         // the room where she never gets bored or scared (0x52a5b0)

// _MARIA_MAIN_STATUS, and 7 which the PC added: pushed
enum { MAIN_STAND, MAIN_CLOSE_TO, MAIN_ALERT, MAIN_DISCOVER, MAIN_RECOVER, MAIN_BOREDOM, MAIN_DAMAGED, MAIN_PUSHED };
// _MARIA_SUB_STATUS
enum { SUB_STAND, SUB_RELAX, SUB_RELAX_OFF, SUB_AFRAID, SUB_TIRED, SUB_ONESTEP, SUB_WALK, SUB_RUN, SUB_DAMAGE };
// sub_st_flg (0x1fb3990): what the running sub state lets the main state start
enum {
	F_STAND = 1, F_RELAX = 2, F_RELAX_OFF = 4, F_AFRAID = 8, F_TIRED = 0x10, F_ONESTEP = 0x20,
	F_WALK = 0x40, F_RUN = 0x80, F_DAMAGE = 0x100
};
// 0x6cdf58: the flags each sub state starts with
static const u16 SUB_FLAGS[9] = { 0xda, 0, 4, 0, 0, 0, 0xc0, 0xc0, 0 };

// lll_mar.anm (the table at 0x6cd498, ids 11 to 49): {start, end, loop, speed (2048 = 30 fps)}
typedef struct { u16 start, end; u8 loop; s16 speed; } MarAnim;
#define MA(id) ((id) - 11)
static const MarAnim ANIM[] = {
	{ 0, 9, 1, 384 },        // 11 stands, breathing
	{ 10, 33, 1, 1536 },     // 12 walks
	{ 34, 57, 1, 1792 },     // 13 runs
	{ 58, 77, 1, 1024 },     // 14 out of breath, hands on knees
	{ 78, 108, 0, 512 },     // 15 afraid: backs off, arms up
	{ 109, 138, 0, 1024 },   // 16 settles into a relaxed stance
	{ 109, 138, 0, -3072 },  // 17 the same backwards, quickly: ready to go again
	{ 139, 148, 1, 128 },    // 18 relaxed, hand on hip
	{ 149, 203, 0, 640 },    // 19 shifts about, relaxed
	{ 204, 218, 0, 1024 }, { 219, 233, 0, 1024 },   // 20, 21 bumped into, from the front and from behind
	{ 234, 248, 0, 1024 }, { 249, 263, 0, 1024 },   // 22.. blows, front and back, and the ones that kill
	{ 264, 293, 0, 512 }, { 294, 323, 0, 512 },     // 24
	{ 324, 338, 0, 1024 }, { 339, 353, 0, 1024 },   // 26
	{ 354, 383, 0, 512 }, { 384, 413, 0, 512 },     // 28 shot
	{ 414, 428, 0, 1024 }, { 429, 443, 0, 1024 },   // 30
	{ 444, 473, 0, 512 }, { 474, 504, 0, 512 },     // 32
	{ 505, 519, 0, 1024 }, { 520, 534, 0, 1024 },   // 34
	{ 535, 565, 0, 512 }, { 566, 595, 0, 512 },     // 36
	{ 596, 625, 0, 512 }, { 626, 640, 0, 1024 },    // 38 the great knife's, 39
	{ 641, 655, 0, 1024 }, { 656, 685, 0, 512 },    // 40
	{ 686, 715, 0, 512 }, { 716, 730, 0, 1024 },    // 42
	{ 731, 745, 0, 1024 }, { 746, 775, 0, 512 },    // 44
	{ 776, 805, 0, 512 }, { 806, 820, 0, 1024 },    // 46
	{ 821, 835, 0, 1024 }, { 836, 850, 0, 1024 },   // 48, 49 the step forward and the step back
};

// MariaDamageMotionNo (0x52c940): the motion of a blow by attack id, then whether it kills her, then
// front or back. James' attacks 1..0x18, the enemies' 0x2a..0x39; 0 where no blow has that id.
static const u8 HURT_JAMES[0x18][4] = {
	{ 28, 29, 28, 29 }, { 28, 29, 28, 29 }, { 0 }, { 28, 29, 28, 29 }, { 0 }, { 28, 29, 28, 29 }, { 0 },
	{ 22, 23, 22, 23 }, { 22, 23, 22, 23 }, { 0 }, { 0 }, { 39, 40, 45, 45 }, { 39, 40, 45, 45 },
	{ 34, 35, 36, 37 }, { 39, 40, 45, 45 }, { 39, 40, 45, 45 }, { 34, 35, 36, 37 }, { 30, 31, 32, 33 },
	{ 38, 38, 38, 38 }, { 38, 38, 38, 38 }, { 38, 38, 38, 38 }, { 38, 38, 38, 38 }, { 39, 40, 45, 45 },
	{ 43, 44, 45, 46 },
};
static const u8 HURT_ENEMY[0x10][4] = {
	{ 22, 23, 24, 25 }, { 47, 47, 24, 25 }, { 26, 27, 28, 29 }, { 26, 27, 28, 29 }, { 34, 35, 36, 37 },
	{ 30, 31, 32, 33 }, { 34, 35, 36, 37 }, { 30, 31, 32, 33 }, { 38, 38, 38, 38 }, { 38, 38, 38, 38 },
	{ 43, 44, 45, 46 }, { 0 }, { 0 }, { 39, 40, 41, 42 }, { 39, 40, 41, 42 }, { 47, 47, 24, 25 },
};

#define BLEND_4 (8.0f / 30.0f)    // how a motion starts: 0x538920's mode 4 (chr.h, as James' clips)
#define BLEND_10 (32.0f / 30.0f)  // mode 10, walking into running and back, in step
#define B_HEAD 9                  // lll_mar's head and the neck under it (0x555e10)
#define B_NECK 6
#define JAMES_EYE 761.0f          // James' +0xa0 over his feet: the joint of hll_jms' bone 8

static char s_pack[64];
static Character s_chr;
static Anim s_anim;
static ChrBlend s_blend;
static bool s_loaded, s_tried;
static const Collision* s_col;
static bool s_dark, s_dark_set;

static struct {
	bool here;               // in James' room and following (active type 3)
	bool waiting;            // placed by the appear table but not following (types 0 / 1 / 2)
	bool place;              // a room was loaded: put her somewhere on the next update
	bool with;               // flag 15 as of the last update
	int room, room_prev;     // PC room ids (FUN_00494db0) at James' feet
	int wait_room;           // active type 2: waits until James is in this room past x -86700
	float x, y, z, yaw;
	float was_x, was_z;      // +0xcc: where the last frame left her, before anything pushed her
	float speed;             // +0xa8: 1.4 walking, 3.5 running, 500 units each
	float side;              // +0xb4: which way a blow or the step carries her, from her facing
	float dir;               // 0x1fb38a4 to_target: the heading she walks or slows down on
	int main, sub, sub_prev, anim_sub;    // 0x1fb3980, 0x1fb3988, 0x1fb398c, 0x1d82150
	u32 flags;               // 0x1fb3990 sub_st_flg
	bool replay;             // 0x1fb3994 bit 0x40: the same sub state wants another motion
	float busy;              // bits 2 and 4: a crossfade runs, the sub state may not change
	int pushed;              // 0x1fb397c pushed_dir: 1 forward, -1 back
	int anim;
	float frame;
	bool anim_end;
	float hp, hp_max;
	float muteki;            // 0x1fb3b28: two seconds after a blow in which no enemy attacks her
	float move_time;         // 0x1fb3b24: time in the walk / run / step
	float stand_time;        // 0x1fb3b20: time standing about (bored or scared after 6 s)
	float relax_time;        // 0x1fb3b2c
	float tired;             // 0x1fb3b40: 60 Hz ticks, up to 600; she catches her breath from 400
	int relax_flag;          // 0x1fb3b4a: 0 settling, 1 relaxed, 2 shifting about
	bool no_damage;          // 0x1fb3b4b: a blow plays
	bool dead;               // 0x1fb3b4c: and it kills her
	int hurt;                // 0x1fb3b48 damage_no
	bool sees;               // 0x1fb3b4f look_jms: nothing stands between them
	bool lost;               // 0x1fb397e: no point of the trail in sight either
	bool sprint;             // 0x1fb3b52: fell 7000 behind, runs faster until within 6000
	float neck_yaw, neck_pitch;     // +0x260, +0x25c: the head turned on top of the motion
	float eye;               // her +0xa0 over her feet: the head's joint
	float dist;              // 0x1fb3b14 dist_to_jms
	float trail[TRAIL][3];
	float trail_time;        // DAT_01fb3b34
	float radius;            // her column: 150, 50 for active type 1
	float tx, tz;            // where she heads (DAT_01fb38a8)
	float last_px, last_pz;
	float pose_dt;           // since the last pose drawn
	u8 snd_foot, snd_voice;  // 0x1fb3af8 / 0x1fb3af4: the frames that sounded already
	u32 struck;              // the update an enemy's blow last touched her on
	u32 drawn, updated;
} M;

// The ending counters' distance to James (0x1fb3b14): 3D, written only while she is about (0x52b7f0)
// and 0 when she is created (0x52c000); EventMain (0x48ecb0) reads it every frame all the same, so
// before she first comes along it is 0 ("near") and after she leaves it keeps her last distance.
static float s_ending_dist;

// Appear points (maria_apeear_point_list, 0x6cd6d0): coming into room `now` from room `prev`, she
// stands at x/y/z facing yaw. Type 3 follows; 0 waits there; 1 waits with a slimmer column (50, the
// small rooms: nothing else in her code asks for it, 0x52b330 and 0x52d550, so she stands and relaxes
// there like type 0); 2 waits until James walks on (room 8 only). prev -1 is a loaded save. Rooms not
// listed put her 500 units off James' right shoulder, following.
typedef struct { s16 prev, now; u8 type; float x, y, z, yaw; } Appear;
static const Appear APPEAR[] = {
	{ 33, 51, 3, 4609, 3000, 104185, -1.61f }, { 8, 51, 3, -20426, 0, -16729, 0.70f },
	{ 51, 44, 0, -19305, 0, -59868, -2.98f }, { 44, 51, 3, -21330, 0, -17805, 1.48f },
	{ 44, 45, 0, -59966, 0, -19476, -2.88f }, { 45, 44, 0, -20744, 0, -60175, 0.90f },
	{ 51, 41, 3, -60750, 113, -100597, 1.68f }, { 41, 51, 3, -24139, 0, -23109, 1.39f },
	{ 41, 59, 3, -104104, 0, 16973, 1.65f }, { 59, 41, 3, -60762, -1879, -100598, 1.63f },
	{ 59, 53, 0, -20933, 0, 59853, 1.44f }, { 53, 59, 3, -102973, 0, 21799, -3.09f },
	{ 59, 54, 0, -19371, 0, 20200, -1.45f }, { 54, 59, 3, -102304, 0, 21099, -3.03f },
	{ 59, 60, 3, -51551, 0, 100445, -2.06f }, { 60, 59, 3, -105302, 0, 16401, -2.06f },
	{ 60, 55, 3, -60206, 0, 58799, 1.25f }, { 55, 60, 3, -53414, 0, 100586, -1.45f },
	{ 60, 56, 0, -139990, 0, 57214, 0.00f }, { 56, 60, 3, -56359, 0, 99946, -1.76f },
	{ 60, 57, 3, -60601, 0, 19323, 1.76f }, { 57, 60, 3, -59260, 0, 99893, -1.76f },
	{ 60, 58, 0, -138851, 0, 18407, -1.70f }, { 58, 60, 3, -68617, 0, 99864, 1.00f },
	{ 41, 68, 3, 56990, 0, 16987, -1.50f }, { 68, 41, 3, -60676, -3934, -100591, 1.91f },
	{ 68, 69, 3, 68455, 0, 60570, -1.55f }, { 69, 68, 3, 54600, 0, 16404, 1.59f },
	{ 69, 64, 0, 140133, 0, 59236, -2.46f }, { 64, 69, 3, 60322, 0, 60580, 1.77f },
	{ 69, 67, 1, 139570, 0, 98827, 1.67f }, { 67, 69, 3, 50819, 0, 60100, 1.92f },
	{ 69, 66, 1, 100120, 0, 18450, 0.00f }, { 66, 69, 3, 54266, 0, 59839, 2.19f },
	{ 51, 47, 1, -20350, 0, -100252, -1.44f }, { 47, 51, 3, -22173, 0, -20754, -0.04f },
	{ 47, 46, 1, -58361, 0, -61300, -0.80f }, { 46, 47, 1, -20350, 0, -100252, -1.44f },
	{ 51, 46, 1, -58361, 0, -61300, -0.80f }, { 46, 51, 3, -17830, 0, -20201, 2.91f },
	{ 71, 89, 0, 19479, 0, -221432, 1.44f }, { 89, 71, 3, -59404, 2000, -220010, -0.93f },
	{ 89, 90, 0, 19483, 0, -302019, 0.70f }, { 90, 89, 0, 19479, 0, -221432, 1.44f },
	{ 87, 88, 3, 14600, 0, -180870, 1.63f }, { 88, 87, 3, 70126, 0, -179830, -1.65f },
	{ 87, 85, 1, 59775, 0, -140650, 1.63f }, { 85, 87, 3, 66461, 0, -180568, -1.69f },
	{ 87, 86, 1, 99669, 0, -180657, 1.71f }, { 86, 87, 3, 55759, 0, -180573, 1.40f },
	{ 87, 72, 3, -100591, -4000, -219234, -3.13f }, { 72, 87, 3, 59767, 0, -179031, 2.23f },
	{ 72, 91, 3, 19793, 0, -260207, -2.34f }, { 91, 72, 3, -100213, 3400, -213986, -0.62f },
	{ 88, 71, 3, -60816, -3879, -220593, 1.85f }, { 71, 88, 3, 15954, 0, -180231, 1.39f },
	{ 87, 70, 3, -19683, 0, -299856, -2.42f }, { 70, 87, 3, 59409, 0, -179005, 2.46f },
	{ 80, 70, 3, -19683, 0, -299856, -2.42f }, { 70, 80, 3, -60580, 0, -139010, 2.58f },
	{ 78, 70, 3, -19683, 0, -299856, -2.42f }, { 70, 78, 3, -104838, 0, -259120, -1.41f },
	{ 88, 84, 0, 20017, 0, -137803, 2.84f }, { 84, 88, 3, 18952, 0, -180201, 2.98f },
	{ 78, 79, 3, -99502, 0, -302003, 3.05f }, { 79, 78, 3, -104888, 0, -260621, -0.66f },
	{ 80, 82, 0, -19434, 0, -141449, 1.92f }, { 82, 80, 3, -67027, 0, -140544, 1.59f },
	{ 80, 81, 0, -59253, 0, -180733, -2.33f }, { 81, 80, 3, -60456, 0, -140561, -1.68f },
	{ 80, 83, 3, -22306, 0, -180981, 3.06f }, { 83, 80, 3, -49819, 0, -140594, -0.22f },
	{ 79, 73, 3, -68526, -23, -300024, 2.42f }, { 73, 79, 3, -99600, 0, -300256, -2.42f },
	{ 78, 76, 0, -139394, 0, -221693, -1.73f }, { 76, 78, 3, -99568, 0, -260646, 0.56f },
	{ 78, 75, 0, -140861, 0, -261616, 1.55f }, { 75, 78, 3, -96298, 0, -260603, -1.36f },
	{ 9, 8, 3, -91589, 0, 66786, -1.36f }, { 8, 12, 3, 19630, 0, 21438, -3.05f },
	{ 12, 8, 3, -98778, 0, 32804, -0.09f }, { 12, 13, 3, -22675, 0, 22281, 2.35f },
	{ 13, 12, 3, 22616, -2125, 22398, -2.98f }, { 13, 8, 2, -86972, 0, 32485, -1.25f },
	{ 8, 13, 3, -17213, 0, 19587, -1.57f },
	{ -1, 44, 0, -19305, 0, -59868, -2.98f }, { -1, 66, 1, 100120, 0, 18450, 0.00f },
	{ -1, 71, 3, -60233, -4000, -219437, -2.29f }, { -1, 79, 3, -100561, 0, -302945, 0.62f },
	{ -1, 8, 3, -10570, 0, 45941, 1.11f },
};

static float wrap(float a)
{
	while (a > PI) a -= 2.0f * PI;
	while (a < -PI) a += 2.0f * PI;
	return a;
}

static bool clear_line(float x0, float z0, float x1, float z1, float y)
{
	if (!s_col)
		return true;
	float cx = x1, cz = z1;
	col_clamp_ray(s_col, x0, z0, &cx, &cz, y - 300.0f);
	return (cx - x1) * (cx - x1) + (cz - z1) * (cz - z1) < 1.0f;
}

// 0x538920 by way of 0x52bb50: the motion starts over, crossfaded (BLEND_4) or cut in (0).
static void set_anim(int id, float blend)
{
	int a = MA(id);
	if (a < 0 || a >= (int)(sizeof ANIM / sizeof ANIM[0]))
		a = MA(22);
	M.anim = a;
	M.frame = ANIM[a].speed < 0 ? ANIM[a].end : ANIM[a].start;
	M.anim_end = false;
	chr_blend_start(&s_blend, blend);
}

// The PC's frame of the motion (0x539510): from the clip's start, 0 to its length less one.
static int rel_frame(void) { return (int)M.frame - ANIM[M.anim].start; }

static void step_anim(float dt)
{
	const MarAnim* t = &ANIM[M.anim];
	float len = (float)(t->end - t->start + 1);
	M.frame += dt * 30.0f * (t->speed / 2048.0f);
	if (t->loop) {
		while (M.frame >= t->end + 1.0f) M.frame -= len;
	} else if (M.frame >= t->end) {
		M.frame = t->end;
		M.anim_end = t->speed > 0;
	} else if (M.frame <= t->start && t->speed < 0) {
		M.frame = t->start;
		M.anim_end = true;
	}
}

void maria_init(const char* pack)
{
	snprintf(s_pack, sizeof s_pack, "%s", pack);
	maria_reset();
}

void maria_exit(void)
{
	if (s_loaded) {
		chr_free(&s_chr);
		anim_free(&s_anim);
	}
	s_loaded = s_tried = false;
}

static bool load(void)
{
	if (s_tried)
		return s_loaded;
	s_tried = true;
	char dir[96], err[128], path[128];
	snprintf(dir, sizeof dir, "%s/chr/mar", s_pack);
	if (!chr_load(&s_chr, dir, "lll_mar", err, sizeof err))
		return false;
	snprintf(path, sizeof path, "%s/lll_mar.s3a", dir);
	if (!anim_load(&s_anim, path) || s_anim.bones != s_chr.n_bones) {
		chr_free(&s_chr);
		return false;
	}
	s_loaded = true;
	return true;
}

// 0x53a170: 160 HP on beginner and easy, 80 on normal and hard.
void maria_reset(void)
{
	memset(&M, 0, sizeof M);
	M.room = M.room_prev = -1;
	M.hp = M.hp_max = enemy_difficulty() <= 1 ? 160.0f : 80.0f;
	M.radius = RADIUS;
	M.eye = 794.0f;
	M.place = true;
}

void maria_set_dark(bool dark) { s_dark = dark, s_dark_set = true; }

void maria_room_enter(const Collision* col)
{
	s_col = col;
	M.place = true;
	M.here = M.waiting = false;
}

static void fill_trail(float x, float z)
{
	for (int i = 0; i < TRAIL; i++)
		M.trail[i][0] = x, M.trail[i][2] = z;
}

// 0x52c000: her work as she enters a room.
static void work_init(const EnPlayer* p)
{
	M.speed = M.side = 0.0f;
	M.main = MAIN_STAND, M.sub = M.sub_prev = M.anim_sub = SUB_STAND;
	M.flags = SUB_FLAGS[SUB_STAND];
	M.replay = true;
	M.busy = 0.0f;
	M.pushed = 0;
	M.muteki = M.move_time = M.stand_time = M.relax_time = M.trail_time = M.tired = 0.0f;
	M.relax_flag = M.hurt = 0;
	M.no_damage = false, M.sees = true, M.sprint = false;
	M.snd_foot = M.snd_voice = 0;
	M.dist = s_ending_dist = 0.0f;
	fill_trail(p->x, p->z);
	M.tx = M.last_px = p->x, M.tz = M.last_pz = p->z;
	memset(&s_blend, 0, sizeof s_blend);
	s_blend.look_head = s_blend.look_root = s_blend.upper_root = -1;
	s_blend.arm_bone[0] = s_blend.arm_bone[1] = s_blend.arm_bone[2] = -1;
}

// MariaInitOnConnect (0x52d550): where she is after James came through a door.
static void place(const EnPlayer* p)
{
	M.here = M.waiting = false;
	M.wait_room = -1;
	if (!s_col || !load())
		return;
	const Appear* a = NULL;
	for (u32 i = 0; i < sizeof APPEAR / sizeof APPEAR[0]; i++)
		if (APPEAR[i].now == M.room && APPEAR[i].prev == M.room_prev) {
			a = &APPEAR[i];
			break;
		}
	float x, z, y = p->y, yaw;
	int type = 3;
	if (a) {
		x = a->x, z = a->z, y = a->y, yaw = a->yaw, type = a->type;
	} else {
		x = p->x + sinf(p->yaw + PI / 4.0f) * 500.0f;
		z = p->z + cosf(p->yaw + PI / 4.0f) * 500.0f;
		yaw = wrap(p->yaw - PI);
	}
	M.radius = type == 1 ? 50.0f : RADIUS;
	float fy;
	if (a && type != 3 && !col_floor(s_col, x, z, y, 3000.0f, &fy))
		return;                     // waiting in another part of the area
	if (!col_floor(s_col, x, z, y, 3000.0f, &fy)) {
		// The spot is outside the loaded map (the port loads the town in pieces) or in a wall:
		// the shoulder spot, else James' feet.
		x = p->x + sinf(p->yaw + PI / 4.0f) * 500.0f;
		z = p->z + cosf(p->yaw + PI / 4.0f) * 500.0f;
		yaw = wrap(p->yaw - PI);
		if (!col_floor(s_col, x, z, p->y, 3000.0f, &fy)) {
			if (!col_floor(s_col, p->x, p->z, p->y, 3000.0f, &fy))
				return;
			x = p->x, z = p->z;
		}
	}
	M.x = M.was_x = x, M.y = fy, M.z = M.was_z = z, M.yaw = yaw;
	work_init(p);
	if (type == 3) M.here = true;
	else if (type == 2) M.waiting = true, M.wait_room = 8;
	else M.waiting = true;
}

// MariaSetStraightRoot (0x52adc0): heads for James when nothing stands between them, else for the
// newest point of his trail she can see; the trail gets a point every half second he moves. With no
// point of it in sight she has lost him, and stands where she is until she sees him again. True when
// she stepped onto a trail point (0x1fb397f), which takes the place of this frame's move.
static bool route(const EnPlayer* p, float dt)
{
	if (p->x != M.last_px || p->z != M.last_pz)
		M.trail_time += dt;
	// a new point when half a second of walking has passed, or at once when James went out of the last
	// one's sight: then where he stood the frame before
	bool still = clear_line(M.trail[0][0], M.trail[0][2], p->x, p->z, M.y);
	if (M.trail_time >= 0.5f || !still) {
		memmove(&M.trail[1], &M.trail[0], sizeof M.trail[0] * (TRAIL - 1));
		M.trail[0][0] = still ? p->x : M.last_px, M.trail[0][2] = still ? p->z : M.last_pz;
		M.trail_time = M.trail_time < 0.5f ? 0.0f : M.trail_time - 0.5f;
	}
	M.last_px = p->x, M.last_pz = p->z;
	M.sees = clear_line(M.x, M.z, p->x, p->z, M.y);
	if (M.sees) {
		if (M.lost)
			fill_trail(p->x, p->z);
		M.lost = false;
		M.tx = p->x, M.tz = p->z;
		return false;
	}
	int i = 0;
	while (i < TRAIL && !clear_line(M.x, M.z, M.trail[i][0], M.trail[i][2], M.y))
		i++;
	if (i == TRAIL)
		M.lost = true, i = TRAIL - 1;
	M.tx = M.trail[i][0], M.tz = M.trail[i][2];
	if (hypotf(M.tx - M.x, M.tz - M.z) < 150.0f) {
		M.x = M.tx, M.z = M.tz;     // reached a trail point
		return true;
	}
	return false;
}

// 0x529d60: turns toward a heading, 15 * 0.323 of the difference a second.
static void turn_to(float target, float dt)
{
	float d = wrap(target - M.yaw);
	float step = dt * 15.0f * 0.32345787f * d;
	if (fabsf(step) >= fabsf(d)) M.yaw = target;
	else M.yaw = wrap(M.yaw + step);
}

static float column_top(void) { return M.dead ? 150.0f : 800.0f; }

// Her column out of the walls, and her height: MariaSetHitColumn (0x52b330) runs it from 50 above her
// feet to 800, 150 once a blow has killed her (col_push tests from 10 above the y it is given), so a
// stair's step or the flight overhead does not stop her. MariaSetHeight (0x52b4c0) takes the first
// floor a ray meets from 250 above her feet to 1500 below them (2100 either way in stage 14), 0x526560;
// nearest-to-her kept her on the floor under a flight of stairs.
static bool settle(float x, float z)
{
	float ny = M.y;
	if (s_col) {
		col_push(s_col, &x, &z, M.y - 40.0f, column_top() - 40.0f, M.radius);
		float up = ev_stage() == 14 ? 2100.0f : 250.0f, down = ev_stage() == 14 ? 2100.0f : 1500.0f;
		if (!col_floor_climb(s_col, x, z, M.y, up, down, &ny))
			return false;
	}
	M.x = x, M.z = z, M.y = ny;
	return true;
}

// 0x52bdf0's second half: along to_target, or, stepping and hurt, to the side the motion carries her.
static void move(float dt)
{
	if (M.speed == 0.0f || !s_col)
		return;
	float dir = M.sub == SUB_ONESTEP || M.sub == SUB_DAMAGE ? M.side + M.yaw : M.dir;
	float v = M.speed * 500.0f * dt;
	settle(M.x + sinf(dir) * v, M.z + cosf(dir) * v);
}

// ---------------------------------------------------------------- what she looks at

// 0x542300 and 0x542860 for her: the nearest thing she notices with nothing of the room before it.
// 0x52ba80 gives her a sphere to look in, 4 m ahead and as wide in a lit room (1.2 m in a dark one),
// and one of 2 m around her to feel in. People count in the first; enemies in either, and lit (0x507e00)
// up to 1.5 times the first one's radius; things to pick up only lit, no more than 600 above her eyes
// or 1000 below them (0x5420f0). at takes the point her eyes go to.
typedef struct { float x, eye, mid, z; } LookAt;

static void look_consider(const LookAt* t, int kind, bool dark, LookAt* best, float* bd)
{
	float look = dark ? 600.0f : 2000.0f, sx = sinf(M.yaw), sz = cosf(M.yaw);
	float lx = t->x - (M.x + sx * look), ly = t->mid - (M.y - M.eye), lz = t->z - (M.z + sz * look);
	float fx = t->x - (M.x + sx * 100.0f), fy = t->mid - (M.y - 425.0f), fz = t->z - (M.z + sz * 100.0f);
	bool in_look = sqrtf(lx * lx + ly * ly + lz * lz) <= look;
	float feel = sqrtf(fx * fx + fy * fy + fz * fz);
	float dx = t->x - M.x, dy = t->mid - M.y, dz = t->z - M.z, d = sqrtf(dx * dx + dy * dy + dz * dz);
	if (d >= *bd)
		return;
	float at[3] = { t->x, t->mid, t->z };
	bool on = in_look;
	if (kind == 2)
		on = in_look || feel <= 1000.0f || (feel <= look * 1.5f && chrlight_lit(at));
	else if (kind == 7)
		on = ly >= -600.0f && ly <= 1000.0f && feel <= look * 1.5f && chrlight_lit(at);
	if (!on || !clear_line(M.x, M.z, t->x, t->z, M.y - 300.0f))
		return;
	*best = *t;
	*bd = d;
}

static bool look_target(const EnPlayer* p, LookAt* best)
{
	bool dark = s_dark_set ? s_dark : p->light;
	float bd = 1e9f;
	look_consider(&(LookAt){ p->x, p->y - JAMES_EYE, p->y - 450.0f, p->z }, 1, dark, best, &bd);
	for (int i = 0; i < enemy_count(); i++) {
		const Enemy* e = enemy_get(i);
		if (!enemy_alive(e))
			continue;
		float cx, cz, r, top, bottom;
		enemy_hit_cylinder(e, &cx, &cz, &r, &top, &bottom);
		look_consider(&(LookAt){ e->x, top + 0.15f * (bottom - top), (top + bottom) * 0.5f, e->z }, 2, dark, best, &bd);
	}
	static float pts[32][3];
	int n = ev_items_lying(pts, 32);
	for (int i = 0; i < n; i++)
		look_consider(&(LookAt){ pts[i][0], pts[i][1], pts[i][1], pts[i][2] }, 7, dark, best, &bd);
	return bd < 1e9f;
}

// 0x5343e0: toward an aim held within its limits, k x 0.3235 of the gap a second.
static void ease_angle(float* a, float aim, float lo, float hi, float k, float dt)
{
	aim = aim > hi ? hi : aim < lo ? lo : aim;
	float d = wrap(*a - aim), step = d * 0.32345787f * dt * k;
	*a = fabsf(step) >= fabsf(d) ? aim : wrap(*a - step);
}

// MariaCheckNeckAngle (0x52b640): her head follows James, an enemy or a lit item, 0.8 to either side,
// 0.5 up and 0.4 down, unless she is scared, out of breath or hurt.
static void neck_update(const EnPlayer* p, float dt)
{
	float yaw = 0.0f, pitch = 0.0f;
	LookAt t;
	if (M.sub != SUB_AFRAID && M.sub != SUB_TIRED && M.sub != SUB_DAMAGE && look_target(p, &t)) {
		float dx = t.x - M.x, dz = t.z - M.z;
		yaw = wrap(atan2f(dx, dz) - M.yaw);
		pitch = -atan2f(t.eye - (M.y - M.eye), sqrtf(dx * dx + dz * dz));      // Y grows downwards
	}
	ease_angle(&M.neck_pitch, pitch, -0.4f, 0.5f, 10.0f, dt);
	ease_angle(&M.neck_yaw, yaw, -0.8f, 0.8f, 10.0f, dt);
}

// 0x550010 on the bones 0x555e10 leaves open: neck and head each turn about their own joint by the
// whole angle, after the motion's pose is made, in her model's space (pitch, then yaw).
static void neck_pose(void)
{
	static const u8 BONE[2] = { B_NECK, B_HEAD };
	float cy = cosf(M.neck_yaw), sy = sinf(M.neck_yaw), cp = cosf(M.neck_pitch), sp = sinf(M.neck_pitch);
	const float R[3][3] = { { cy, sy * sp, sy * cp }, { 0.0f, cp, -sp }, { -sy, cy * sp, cy * cp } };
	for (int k = 0; k < 2 && BONE[k] < s_chr.n_bones; k++) {
		const Mtx34* ib = &s_chr.inv_bind[BONE[k]];
		Mtx34* w = &s_chr.skin[BONE[k]];
		float bind[3], joint[3];
		for (int i = 0; i < 3; i++)
			bind[i] = -(ib->m[0][i] * ib->m[0][3] + ib->m[1][i] * ib->m[1][3] + ib->m[2][i] * ib->m[2][3]);
		for (int i = 0; i < 3; i++)
			joint[i] = w->m[i][0] * bind[0] + w->m[i][1] * bind[1] + w->m[i][2] * bind[2] + w->m[i][3];
		if (BONE[k] == B_HEAD)
			M.eye = -joint[1];
		Mtx34 o = *w;
		for (int j = 0; j < 3; j++)
			o.m[j][3] -= joint[j];
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 4; j++)
				w->m[i][j] = R[i][0] * o.m[0][j] + R[i][1] * o.m[1][j] + R[i][2] * o.m[2][j] + (j == 3 ? joint[i] : 0.0f);
	}
}

// ---------------------------------------------------------------- her states

// 0x52a080: a sub state starts, once the crossfade into the last one is over.
static void sub_set(int sub)
{
	if (M.busy > 0.0f || M.replay || M.sub == sub)
		return;
	M.flags = SUB_FLAGS[sub];
	M.sub_prev = M.sub;
	M.sub = sub;
}

// 0x52a0c0: back on her feet after a blow, no enemy starts another for two seconds (0x542e30).
static void sub_stand(void)
{
	sub_set(SUB_STAND);
	if (M.sub_prev == SUB_DAMAGE) {
		M.muteki = 2.0f;
		M.no_damage = false;
		M.sub_prev = -1;
	}
}

// 0x5422b0: an enemy is about (the PC's battle flag 0x400; as main.c reads it for James, one that has
// seen or heard him).
static bool enemy_around(void)
{
	for (int i = 0; i < enemy_count(); i++) {
		const Enemy* e = enemy_get(i);
		if (enemy_alive(e) && !e->no_target && !enemy_is_down(e) && e->alert > 0.0f && e->p_dist < 8000.0f)
			return true;
	}
	return false;
}

// 0x52b8d0: the main state.
static void pick_main(void)
{
	if (M.no_damage)
		return;
	if (M.here) {
		if ((M.dist >= 1000.0f || !M.sees) && !M.lost) { M.main = MAIN_CLOSE_TO; return; }
		if (M.pushed) { M.main = MAIN_PUSHED; return; }
		if (M.tired >= 400.0f || M.hp < M.hp_max * 0.5f) { M.main = MAIN_RECOVER; return; }
		if (M.lost) { M.main = MAIN_STAND; return; }
		if (M.stand_time >= 6.0f && enemy_around()) { M.main = MAIN_ALERT; return; }
	} else if (M.lost) {
		M.main = MAIN_STAND;
		return;
	}
	// bored after 6 s, or as soon as James is (0x1fba8e8 1)
	M.main = M.stand_time < 6.0f && move_last()->state != MV_RELAX ? MAIN_STAND : MAIN_BOREDOM;
}

// The main states (0x8bced0: 0x52a1f0, 0x52a280, 0x52a320, 0x52a3b0, 0x52a3c0, 0x52a450, 0x52a4e0, 0x52a570):
// which sub state they start, as far as the running one's flags allow.
static void run_main(void)
{
	switch (M.main) {
	case MAIN_STAND:
		if (M.flags & F_RELAX_OFF) sub_set(SUB_RELAX_OFF);
		else if (M.flags & F_STAND) sub_stand();
		break;
	case MAIN_CLOSE_TO:
		if (M.flags & F_RELAX_OFF) sub_set(SUB_RELAX_OFF);
		else if ((M.flags & F_RUN) && M.dist >= 2000.0f) sub_set(SUB_RUN);
		else if ((M.flags & F_WALK) && (M.dist >= 1000.0f || !M.sees)) sub_set(SUB_WALK);
		else if (M.flags & F_STAND) sub_stand();
		break;
	case MAIN_ALERT:
		if (M.flags & F_AFRAID) sub_set(SUB_AFRAID);
		else if (M.flags & F_STAND) sub_stand();
		break;
	case MAIN_RECOVER:
		if (M.flags & F_TIRED) sub_set(SUB_TIRED);
		else if (M.flags & F_STAND) sub_stand();
		break;
	case MAIN_BOREDOM:
		if (M.flags & F_RELAX) sub_set(SUB_RELAX);
		else if (M.flags & F_STAND) sub_stand();
		break;
	case MAIN_DAMAGED:
		if (M.flags & F_DAMAGE) sub_set(SUB_DAMAGE);
		if (M.flags & F_STAND) sub_stand();
		break;
	case MAIN_PUSHED:
		if (M.flags & F_ONESTEP) sub_set(SUB_ONESTEP);
		break;
	}
}

// 0x52bb80: the motion of a sub state that has just started, or that asked for another.
static void pick_anim(void)
{
	static const u8 RELAX[3] = { 16, 18, 19 };
	if (M.sub == M.anim_sub && !M.replay)
		return;
	M.replay = false;
	M.anim_sub = M.sub;
	float blend = BLEND_4;
	int id = 11, from = ANIM[M.anim].start;
	switch (M.sub) {
	case SUB_STAND: id = 11; break;
	case SUB_RELAX: id = RELAX[M.relax_flag]; break;
	case SUB_RELAX_OFF: id = 17; break;
	case SUB_AFRAID: id = 15; break;
	case SUB_TIRED: id = 14; break;
	case SUB_ONESTEP: id = M.pushed < 0 ? 49 : 48; break;
	case SUB_WALK:
		id = 12;
		blend = M.sub_prev == SUB_RELAX_OFF ? 0.0f : M.sub_prev == SUB_RUN ? BLEND_10 : BLEND_4;
		break;
	case SUB_RUN:
		id = 13;
		blend = M.sub_prev == SUB_WALK ? BLEND_10 : BLEND_4;
		break;
	case SUB_DAMAGE: id = M.hurt; break;
	}
	float rel = M.frame - from;
	set_anim(id, blend);
	if (blend == BLEND_10) {
		const MarAnim* t = &ANIM[M.anim];      // the same step of the gait
		M.frame = t->start + rel;
		chr_blend_start_sync(&s_blend, &s_anim, from, t->start, t->end - t->start + 1, blend);
	}
	M.busy = blend;
}

// 0x529e10: slowing down, harder out of a run.
static void slow_down(float dt)
{
	M.speed = fmaxf(M.speed - dt * (M.sub_prev == SUB_RUN ? 10.0f : 8.0f), 0.0f);
}

static float toward(float v, float to, float up, float down)
{
	return v <= to ? fminf(v + up, to) : fmaxf(v - down, to);
}

// The sub states (0x8bcef0): 0x52a5b0, 0x52a610, 0x52a700, 0x52a770, 0x52a810, 0x52a920, 0x52aa00, 0x52ab10, 0x52c750.
static void run_sub(float dt)
{
	float ticks = dt * 60.0f;
	int f = rel_frame();
	bool idle = M.sub <= SUB_AFRAID;
	M.stand_time = idle && M.room != ROOM_NO_IDLE ? M.stand_time + dt : 0.0f;
	M.relax_time = M.sub == SUB_RELAX ? M.relax_time + dt : 0.0f;
	M.move_time = M.sub == SUB_ONESTEP || M.sub == SUB_WALK || M.sub == SUB_RUN ? M.move_time + dt : 0.0f;
	if (M.sub != SUB_ONESTEP && M.sub != SUB_DAMAGE)
		M.side = 0.0f;
	switch (M.sub) {
	case SUB_STAND:
		M.tired -= ticks;
		slow_down(dt);
		break;
	case SUB_RELAX:
		M.tired -= ticks;
		slow_down(dt);
		// settles, stands relaxed, shifts about once every ten seconds
		if (M.relax_flag == 0 && M.anim_end) {
			M.relax_flag = 1, M.replay = true;
		} else if (M.relax_flag == 1 && M.relax_time >= 10.0f) {
			M.relax_flag = 2, M.replay = true;
		} else if (M.relax_flag == 2 && M.anim_end) {
			M.relax_flag = 1, M.replay = true;
			M.relax_time = 0.0f;
		}
		if (M.main != MAIN_BOREDOM) {
			M.flags |= F_RELAX_OFF;
			M.relax_flag = 0;
		}
		break;
	case SUB_RELAX_OFF:
		slow_down(dt);
		if (M.anim_end)
			M.flags = (M.flags & ~F_RELAX_OFF) | F_STAND;
		break;
	case SUB_AFRAID:
		M.tired -= ticks;
		slow_down(dt);
		if (M.anim_end) {
			M.flags = (M.flags & ~F_AFRAID) | F_STAND;
			M.stand_time = 0.0f;
		}
		break;
	case SUB_TIRED:
		M.tired -= ticks;
		M.hp = fminf(M.hp + dt * 0.5f, M.hp_max);
		slow_down(dt);
		if ((M.tired < 300.0f && M.hp >= M.hp_max * 0.5f) || M.dist >= 1000.0f)
			M.flags = (M.flags & ~F_TIRED) | F_STAND;
		break;
	case SUB_ONESTEP:
		M.tired -= ticks;
		M.side = M.pushed == 1 ? 0.0f : -PI;
		M.speed = f < 2 || f > 6 ? 0.0f : 1.0f;
		if (M.anim_end) {
			M.flags = (M.flags & ~F_ONESTEP) | F_STAND;
			M.pushed = 0;
			M.relax_flag = 0;
		}
		break;
	case SUB_WALK:
		M.speed = toward(M.speed, 1.4f, dt * 2.0f, dt * 4.0f);
		M.dir = atan2f(M.tx - M.x, M.tz - M.z);
		turn_to(M.dir, dt);
		if (M.move_time >= 1.06f || M.lost)      // 0x6cdf80
			M.flags |= F_STAND;
		break;
	case SUB_RUN:
		M.tired += ticks;                        // and as much again in 0x52b7f0
		if (M.dist >= 7000.0f) M.sprint = true;
		if (M.dist < 6000.0f) M.sprint = false;
		M.speed = toward(M.speed, M.sprint ? 5.0f : 3.5f, dt * 3.0f, dt * 3.0f);
		M.dir = atan2f(M.tx - M.x, M.tz - M.z);
		turn_to(M.dir, dt);
		if (M.move_time >= 0.91f || M.lost)      // 0x6cdf84
			M.flags |= F_STAND;
		break;
	case SUB_DAMAGE:
		slow_down(dt);
		if (M.busy <= 0.0f)
			switch (M.anim + 11) {
			case 0x14: case 0x16: case 0x1a: case 0x22:
				M.speed = f < 2 || f > 6 ? 0.2f : 1.0f;
				break;
			case 0x15: case 0x17: case 0x1b: case 0x23:
				if (f >= 6) M.speed = 0.3f;
				else if (f > 2) M.speed = 1.2f;
				break;
			case 0x18: case 0x1c: case 0x20: case 0x24: case 0x26: case 0x29: case 0x2e:
			case 0x19: case 0x1d: case 0x21: case 0x25: case 0x2a: case 0x2d:
				if (f > 1 && f < 15) M.speed = f * 0.05f;
				break;
			}
		if (M.anim_end && !M.dead)
			M.flags = (M.flags & ~F_DAMAGE) | F_STAND;
		break;
	}
}

// ---------------------------------------------------------------- her sounds

// The PC's floor materials to her footstep ids (0x52c2b0: 0x4a57..0x4a5e).
static int step_id(int material)
{
	switch (material) {
	case 1: case 3: case 4: return 0x4a5b;
	case 2: return 0x4a58;
	case 5: case 9: case 11: return 0x4a5e;
	case 6: return 0x4a5d;
	case 7: return 0x4a5c;
	case 8: return 0x4a59;
	case 10: return 0x4a5a;
	default: return 0x4a57;
	}
}

// 0x52c2b0 (steps) and 0x529f50 (voice): a sound goes off when the motion reaches its frame, and is
// ready again once the motion is back before it.
static void sounds(void)
{
	static const s8 HURT[0x30 - 0x14][3] = {      // by motion id from 0x14; 0: no more
		{ 6, 10 }, { 4, 12 }, { 2, 4, 9 }, { 4, 9, 13 }, { 3, 6 }, { 3, 5, 9 }, { 5, 8 }, { 4, 8 }, { 5, 8 }, { 5, 9 },
		{ 6, 12 }, { 4, 5, 13 }, { 0 }, { 0 }, { 2, 6 }, { 7, 13 }, { 0 }, { 0 }, { 0 }, { 3, 11 }, { 2, 11 }, { 0 },
		{ 0 }, { 0 }, { 0 }, { 0 }, { 0 }, { 10 },
	};
	int fr[4] = { 0 }, id = M.anim + 11, f = rel_frame();
	float vol = 0.4f;
	switch (M.sub) {
	case SUB_RELAX: if (id == 16) fr[0] = 18; break;
	case SUB_AFRAID: fr[0] = 10, fr[1] = 16, fr[2] = 22, fr[3] = 26; break;
	case SUB_ONESTEP: if (id == 48) fr[0] = 6, fr[1] = 12; break;   // the step back's (22, 26) lie past its end
	case SUB_WALK: case SUB_RUN: fr[0] = 5, fr[1] = 17, vol = 0.7f; break;
	case SUB_DAMAGE:
		if (id >= 0x14 && id < 0x30)
			fr[0] = HURT[id - 0x14][0], fr[1] = HURT[id - 0x14][1], fr[2] = HURT[id - 0x14][2];
		vol = 0.6f;
		break;
	}
	float pos[3] = { M.x, M.y, M.z };
	for (int i = 0; i < 4; i++) {
		if (!fr[i])
			continue;
		if (f >= fr[i] && !(M.snd_foot & (1 << i))) {
			sfx_play_at(step_id(sfx_floor_material(M.x, M.y, M.z)), vol, pos);
			water_step(pos);         // 0x52c210 calls 0x4c7780 too
		}
		M.snd_foot = f >= fr[i] ? M.snd_foot | (1 << i) : M.snd_foot & ~(1 << i);
	}
	if (M.sub == SUB_TIRED || M.sub == SUB_DAMAGE) {
		if (f >= 1 && !M.snd_voice) {
			if (M.sub == SUB_TIRED) sfx_play_at(0x4a5f, 0.5f, pos);
			else sfx_play_at(M.dead ? 0x4a61 : 0x4a60, M.dead ? 1.0f : 0.7f, pos);
		}
		M.snd_voice = f >= 1;
	}
}

// ---------------------------------------------------------------- blows

// Her damage step (0x52d280): a blow with attack id `id` and damage ap that travels along `heading`.
// Outside a reaction (no_damage, dead), ids 0x1f..0x29 (James' kicks and stomps) do nothing; any other
// starts one (main state 6), its damage scaled by 0.1 for ids 8..0x1e (the plank's, 0x69e7c8) and
// counted for the ending (0x539820). Ids 1, 2, 4, 6, 0x13..0x16, 0x32 and 0x33 (the guns', the great
// knives') set `dead` whatever health she has, as does running out of it: the motion plays and at its
// end (0x52c750) James' game is over. In a reaction a blow takes its (scaled) damage and nothing more.
// Id 0 with no damage is James running into her.
static bool take_damage(int id, float ap, float heading)
{
	if (M.dead)
		return false;
	if (id >= 8 && id <= 0x1e)
		ap *= 0.1f;
	if (M.no_damage) {
		M.hp = fmaxf(M.hp - ap, 0.0f);
		return true;
	}
	if (id >= 0x1f && id <= 0x29)
		return false;
	M.flags |= F_DAMAGE;
	M.no_damage = true;
	M.relax_flag = 0;
	M.main = MAIN_DAMAGED;
	if (id) {
		M.hp -= ap;
		prog_score_maria_hurt(id, ap);
		M.dead = M.hp <= 0.0f || id == 1 || id == 2 || id == 4 || id == 6 || (id >= 0x13 && id <= 0x16) ||
		         id == 0x32 || id == 0x33;
		M.hp = fmaxf(M.hp, 0.0f);
	}
	// 0x52c940: from behind when the blow travels the way she faces
	float a = wrap(heading - M.yaw);
	int back = a >= -PI / 2.0f && a < PI / 2.0f, k = (M.dead ? 2 : 0) + back;
	M.hurt = !id ? 20 + back : id <= 0x18 ? HURT_JAMES[id - 1][k] : id >= 0x2a && id <= 0x39 ? HURT_ENEMY[id - 0x2a][k] : 0;
	if (!M.hurt)
		M.hurt = HURT_ENEMY[0][k];
	M.side = id ? a : back ? 0.0f : -PI;      // 0x52c750: carried along with the blow
	return true;
}

// 0x52cf70: James runs into her, within 365, his legs taking him at her faster than 3 m/s (whatever her
// column leaves of it): she staggers, and EventMain counts it for the ending (0x1f7da7b).
static void bump_check(const EnPlayer* p, float dt)
{
	static float px, pz;
	bool moved = p->x != px || p->z != pz;
	px = p->x, pz = p->z;
	const MoveOut* legs = move_last();
	float step = sqrtf(legs->dx * legs->dx + legs->dz * legs->dz);
	float dx = p->x - M.x, dz = p->z - M.z, d = sqrtf(dx * dx + dz * dz);
	if (moved && step > 1500.0f * dt && d < 365.0f && d > 1.0f && !M.no_damage && !M.dead &&
	    (legs->dx * dx + legs->dz * dz) / (step * d) < -0.85f) {
		take_damage(0, 0.0f, atan2f(legs->dx, legs->dz));
		prog_score_bump();
	}
}

void maria_update(const EnPlayer* p, float dt)
{
	M.updated++;
	if (!ev_flag(15) || !bgm_ready()) {
		M.here = M.waiting = M.with = false;
		return;
	}
	int room = bgm_room_id(ev_glb_crd(), p->x, p->z);
	if (!M.with) {
		// a stage program just made her come along (the PC creates her in the program): she
		// starts next to James
		M.with = true;
		M.place = true;
		M.room = M.room_prev = room;
	}
	if (M.place) {
		if (room != M.room)
			M.room_prev = M.room;
		M.room = room;
		M.place = false;
		place(p);
	} else if (room != M.room) {
		M.room_prev = M.room, M.room = room;
	}
	if (!M.here && !M.waiting)
		return;
	if (dt <= 0.0f)
		return;
	// 0x529e70: standing, but something moved her (the characters' push): she takes a step that way
	if (M.main != MAIN_PUSHED) {
		float dx = M.x - M.was_x, dz = M.z - M.was_z;
		if (M.speed != 0.0f || (dx == 0.0f && dz == 0.0f)) {
			M.pushed = 0;
		} else {
			M.pushed = fabsf(wrap(M.yaw - atan2f(dx, dz))) < PI / 2.0f ? 1 : -1;
			M.flags |= F_ONESTEP;
		}
	}
	M.was_x = M.x, M.was_z = M.z;
	bump_check(p, dt);
	// 0x52d280 gives her the frame time (DAT_01d82148) back as health every frame, a point a second
	// whatever she is doing; being out of breath adds its half point
	M.hp = fminf(M.hp + dt, M.hp_max);
	M.tired = M.tired < 0.0f ? 0.0f : fminf(M.tired, 600.0f);
	bool stepped = false;
	if (M.waiting && M.wait_room >= 0 && M.room == M.wait_room && p->x > -86700.0f)
		M.waiting = false, M.here = true;   // 0x52ba80: active type 2 becomes 3
	else if (M.here)
		stepped = route(p, dt);
	// 0x52b7f0
	float dx = p->x - M.x, dy = p->y - M.y, dz = p->z - M.z;
	M.dist = s_ending_dist = sqrtf(dx * dx + dy * dy + dz * dz);
	if (M.sub == SUB_RUN)
		M.tired = fminf(M.tired + dt * 60.0f, 600.0f);
	M.muteki = fmaxf(M.muteki - dt, 0.0f);
	pick_main();
	run_main();
	if (M.busy > 0.0f)
		M.busy -= dt;
	pick_anim();
	if (!stepped) {
		run_sub(dt);
		move(dt);
	} else {
		settle(M.x, M.z);
	}
	neck_update(p, dt);
	sounds();
	step_anim(dt);
	M.pose_dt += dt;
	M.was_x = M.x, M.was_z = M.z;
}

bool maria_hit_id(int id, float x, float z, float yaw, float reach, float arc, float ap)
{
	if (!maria_present() || !s_loaded)
		return false;
	float dx = M.x - x, dz = M.z - z;
	if (sqrtf(dx * dx + dz * dz) > reach + M.radius || fabsf(wrap(atan2f(dx, dz) - yaw)) > arc)
		return false;
	// The enemies' code offers a blow on every frame it touches (the Lying Figure's dash rearms its own,
	// enemy.c): the PC's hit list gives her one for each time it connects.
	bool again = M.updated - M.struck <= 1 && M.struck;
	M.struck = M.updated;
	return again || take_damage(id, ap, atan2f(dx, dz));
}

// James' shot along d from o, between t0 and t1 (the nearest enemy or wall): where it enters her
// column (MariaSetHitColumn's radius and height), or a negative value for a miss.
float maria_ray(const float o[3], const float d[3], float t0, float t1)
{
	if (!maria_present() || !s_loaded)
		return -1.0f;
	float r = M.radius, hx = d[0], hz = d[2], h2 = hx * hx + hz * hz;
	float wx = M.x - o[0], wz = M.z - o[2];
	float t = h2 > 1e-6f ? (wx * hx + wz * hz) / h2 : 0.0f;
	float px = o[0] + hx * t - M.x, pz = o[2] + hz * t - M.z, miss2 = px * px + pz * pz;
	if (miss2 > r * r)
		return -1.0f;
	float te = t - (h2 > 1e-6f ? sqrtf((r * r - miss2) / h2) : 0.0f);
	if (te < t0)
		te = t0;
	if (te > t1)
		return -1.0f;
	float y = o[1] + d[1] * te;
	if (y < M.y - column_top() || y > M.y - 50.0f + 100.0f)   // y grows downwards; a shot at her feet counts
		return -1.0f;
	return te;
}

bool maria_attacked(int id, float ap, float x, float z)
{
	return take_damage(id, ap, atan2f(M.x - x, M.z - z));
}

bool maria_present(void) { return M.here || M.waiting; }

// MariaSetHitColumn (0x52b330): her column from 50 above her feet (0x6a6dac) to 800 above (0x6c8890),
// 150 (0x6b564c) once a blow has killed her, radius DAT_01fb3ae8.
bool maria_push_column(float* x, float* z, float* feet, float* top, float* r)
{
	if (!maria_present() || !s_loaded)
		return false;
	*x = M.x, *z = M.z, *feet = M.y - 50.0f, *top = M.y - column_top(), *r = M.radius;
	return true;
}

void maria_push_place(float x, float z) { settle(x, z); }

bool maria_target(const EnPlayer* james, EnPlayer* out)
{
	if (!M.here || M.dead)
		return false;
	// busy: no attack starts on her during a blow and for two seconds after it (0x542e30)
	*out = (EnPlayer){ M.x, M.y, M.z, M.yaw, false, true, james->stomping, true, M.no_damage || M.muteki > 0.0f };
	return true;
}
float maria_distance(void) { return s_ending_dist; }
// 0x52c750: the motion of a blow that killed her has ended (0x1fbad17 = 2: EventMain ends the game).
bool maria_dead(void) { return M.dead && M.sub == SUB_DAMAGE && M.anim_end; }

void maria_draw(const C3D_Mtx* view, int uModelView, int uBones)
{
	// Stage programs stop the world (enemy_update is not called) while they hold James for a demo,
	// and the demos show their own Maria: she is left out when she was not updated since the last
	// frame.
	static bool fresh;               // the second eye of a 3D frame takes the first one's (stereo.h)
	if (!stereo_eye()) {
		fresh = M.updated != M.drawn;
		M.drawn = M.updated;
	}
	if (!fresh || !maria_present() || !s_loaded)
		return;
	C3D_Mtx model, mv;
	Mtx_Identity(&model);
	Mtx_Translate(&model, M.x, M.y, M.z, true);
	Mtx_RotateY(&model, M.yaw, true);
	Mtx_Multiply(&mv, view, &model);
	C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, uModelView, &mv);
	const MarAnim* t = &ANIM[M.anim];
	if (!stereo_eye()) {
		s_blend.loop_start = t->loop ? t->start : 0;
		s_blend.loop_end = t->loop ? t->end : 0;
		chr_pose_blend(&s_chr, &s_anim, M.frame, &s_blend, M.pose_dt);
		M.pose_dt = 0.0f;
		neck_pose();
	}
	float at[3] = { M.x, M.y, M.z };
	shadow_cast(&s_chr, at, M.yaw, 0x105);
	chrlight_at(at, false);
	chr_draw(&s_chr, uBones);
}

const char* maria_status(void)
{
	static char line[40];
	if (!maria_present())
		line[0] = 0;
	else
		snprintf(line, sizeof line, "M%d.%d.%d/%.0f a%d ", M.room, M.main, M.sub, M.hp, M.anim + 11);
	return line;
}
