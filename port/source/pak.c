#define _GNU_SOURCE
#include "pak.h"
#include "sdio.h"
#include <3ds.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PAKS 32
#define MAX_OPEN 5                          // a console lets a program have few files open: with 24 it opened no more
#define MAGIC 0x4b503353u                   // "S3PK"

// An archive: the files one after another, then the index in the order of its hashes, then the foot
typedef struct {
	u64 hash;                               // FNV-1a of the path inside the pack, in lower case
	u32 ofs, size;
} Entry;
typedef struct {
	u32 magic, version, count, index;
} Foot;
typedef struct {
	char name[32];
	Handle file;                            // 0 while closed; shared by all threads
	int users;                              // open files inside it
	u32 used;                               // when last, to close the one longest out of use
	Entry* entry;
	u32 count;
} Pak;
typedef struct {                            // an open file inside one
	Pak* pak;
	u32 ofs, size, at;
} Member;

bool pak_on = true;
static Pak s_pak[MAX_PAKS];
static int s_npaks;
static char s_root[64];
static size_t s_root_len;
static LightLock s_lock;                    // the archives' file, users and used
static u32 s_clock;
static int s_open;
static bool s_all;                          // every archive of the list is there

FILE* __real_fopen(const char* path, const char* mode);

static bool open_file(Pak* p)
{
	char path[128];
	snprintf(path, sizeof path, "%spak/%s", strncmp(s_root, "sdmc:", 5) ? s_root : s_root + 5, p->name);
	bool ok = R_SUCCEEDED(FSUSER_OpenFileDirectly(&p->file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
	                                              fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0));
	if (!ok)
		p->file = 0;
	s_open += ok;
	return ok;
}

static void close_file(Pak* p)
{
	FSFILE_Close(p->file);
	p->file = 0;
	s_open--;
}

// The archive open for one more file inside it
static bool take(Pak* p)
{
	LightLock_Lock(&s_lock);
	if (!p->file) {
		while (s_open >= MAX_OPEN) {
			Pak* old = NULL;
			for (int i = 0; i < s_npaks; i++)
				if (s_pak[i].file && !s_pak[i].users && (!old || s_pak[i].used < old->used))
					old = &s_pak[i];
			if (!old)
				break;                          // all in use: one more, then
			close_file(old);
		}
		open_file(p);
	}
	bool ok = p->file != 0;
	p->users += ok;
	p->used = ++s_clock;
	LightLock_Unlock(&s_lock);
	return ok;
}

static void give(Pak* p)
{
	LightLock_Lock(&s_lock);
	p->users--;
	LightLock_Unlock(&s_lock);
}

static bool read_index(Pak* p)
{
	Foot foot;
	u64 size = 0;
	u32 got = 0;
	if (!open_file(p))
		return false;
	bool ok = R_SUCCEEDED(FSFILE_GetSize(p->file, &size)) && size > sizeof foot && size < 0x100000000ull &&
	          R_SUCCEEDED(FSFILE_Read(p->file, &got, size - sizeof foot, &foot, sizeof foot)) &&
	          got == sizeof foot && foot.magic == MAGIC && foot.version == 1 && foot.count < 0x10000 &&
	          (u64)foot.index + (u64)foot.count * sizeof(Entry) + sizeof foot == size;
	u32 bytes = ok ? foot.count * sizeof(Entry) : 0;
	ok = ok && (p->entry = malloc(bytes + 1)) != NULL &&
	     R_SUCCEEDED(FSFILE_Read(p->file, &got, foot.index, p->entry, bytes)) && got == bytes;
	close_file(p);
	if (!ok) {                              // half copied, or not one of ours: the loose files
		free(p->entry);
		p->entry = NULL;
		return false;
	}
	p->count = foot.count;
	return true;
}

void pak_init(const char* pack_dir)
{
	char path[320];
	LightLock_Init(&s_lock);
	snprintf(s_root, sizeof s_root, "%s/", pack_dir);
	s_root_len = strlen(s_root);
	// the list, not the folder: an archive an older pack left there is not in it
	snprintf(path, sizeof path, "%s/pak/list.txt", pack_dir);
	FILE* list = __real_fopen(path, "r");
	s_all = list != NULL;
	for (Pak* p = s_pak; list && s_npaks < MAX_PAKS && fscanf(list, "%31s", p->name) == 1;)
		if (read_index(p))
			s_npaks++, p++;
		else
			s_all = false;
	if (list)
		fclose(list);
}

static const Entry* find(const char* path, Pak** in)
{
	if (!pak_on || !s_npaks || strncmp(path, s_root, s_root_len))
		return NULL;
	u64 h = 0xcbf29ce484222325ull;
	for (const char* c = path + s_root_len; *c; c++)
		h = (h ^ (u8)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c)) * 0x100000001b3ull;
	for (int i = s_npaks - 1; i >= 0; i--) {       // a file in two: the later archive's
		const Entry* e = s_pak[i].entry;
		u32 lo = 0, hi = s_pak[i].count;
		while (lo < hi) {
			u32 mid = (lo + hi) / 2;
			if (e[mid].hash < h)
				lo = mid + 1;
			else
				hi = mid;
		}
		if (lo < s_pak[i].count && e[lo].hash == h) {
			*in = &s_pak[i];
			return &e[lo];
		}
	}
	return NULL;
}

bool pak_has(const char* path)
{
	Pak* in;
	return find(path, &in) != NULL;
}

static ssize_t member_read(void* cookie, char* to, size_t n)
{
	Member* m = cookie;
	u32 left = m->at < m->size ? m->size - m->at : 0, got = 0;
	if (n > left)
		n = left;
	if (n && R_FAILED(FSFILE_Read(m->pak->file, &got, m->ofs + m->at, to, n)))
		return -1;
	m->at += got;
	return (ssize_t)got;
}

static int member_seek(void* cookie, off_t* ofs, int whence)
{
	Member* m = cookie;
	s64 at = *ofs + (whence == SEEK_CUR ? (s64)m->at : whence == SEEK_END ? (s64)m->size : 0);
	if (at < 0 || at > 0x7fffffff)
		return -1;
	m->at = (u32)at;
	*ofs = (off_t)at;
	return 0;
}

static int member_close(void* cookie)
{
	give(((Member*)cookie)->pak);
	free(cookie);
	return 0;
}

// A file of the archived folders (pak.py groups and wanted) that no archive has is not on the card either.
// Looking for it there reads the whole folder: 100 ms in chr/item, for each model without its own .s3k.
static bool nowhere(const char* path)
{
	static const char* const in[] = { "bg/", "chr/", "demo/", "events/", "map/", "pic/", "sheet/", "sound/floor/" };
	const char* rel = path + s_root_len;
	if (!pak_on || !s_all || !s_npaks || strncmp(path, s_root, s_root_len))
		return false;
	for (size_t i = 0; i < sizeof in / sizeof *in; i++)
		if (!strncmp(rel, in[i], strlen(in[i])))
			return i || !strstr(rel, "/rooms.txt");
	return false;
}

FILE* __wrap_fopen(const char* path, const char* mode)
{
	Pak* in = NULL;
	const bool reads = mode[0] == 'r' && !strchr(mode, '+');
	const Entry* e = reads ? find(path, &in) : NULL;
	sdsim_in_pak = e != NULL;
	if (sd_main)
		sd_log(path);
	if (!e && reads && nowhere(path)) {
		errno = ENOENT;
		return NULL;
	}
	if (!e)
		return __real_fopen(path, mode);
	Member* m = malloc(sizeof *m);
	if (!m || !take(in)) {
		free(m);
		return __real_fopen(path, mode);
	}
	*m = (Member){ in, e->ofs, e->size, 0 };
	FILE* f = fopencookie(m, mode, (cookie_io_functions_t){ .read = member_read, .seek = member_seek,
	                                                        .close = member_close });
	if (!f) {
		give(in);
		free(m);
		return NULL;
	}
	setvbuf(f, NULL, _IOFBF, e->size < 0x8000 ? (e->size + 0x20) & ~0x1fu : 0x8000);   // not stdio's 1 KB
	return f;
}
