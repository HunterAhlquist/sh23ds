#include "sdsim.h"
#include <dirent.h>
#include <stdio.h>

static volatile int s_kbps, s_open_ms;
volatile int sdsim_legacy;
volatile bool sd_movie;                 // sdio.h
__thread bool sd_reader;
__thread bool sdsim_in_pak;
static char s_status[48];
// The console's FS service answers one request at a time, so a thread's read waits for the one
// before it to end. The simulated time is spent holding this lock to give the threads the same wait.
static LightLock s_fs;
__attribute__((constructor)) static void fs_lock_init(void) { LightLock_Init(&s_fs); }

void sdsim_set(int kb_per_s, int open_ms)
{
	s_kbps = kb_per_s > 0 ? kb_per_s : 0;
	s_open_ms = s_kbps && open_ms >= 0 ? open_ms : 0;
}

void sdsim_open(void)
{
	if (s_open_ms && !sdsim_in_pak) {
		LightLock_Lock(&s_fs);
		svcSleepThread((s64)s_open_ms * 1000000);
		LightLock_Unlock(&s_fs);
	}
}

void sdsim_read(u32 bytes)
{
	int kbps = s_kbps;
	if (kbps && bytes) {
		LightLock_Lock(&s_fs);
		svcSleepThread((s64)bytes * 1000000000 / ((s64)kbps * 1024));
		LightLock_Unlock(&s_fs);
	}
}

const char* sdsim_status(void)
{
	if (!s_kbps)
		return "sd full speed";
	snprintf(s_status, sizeof s_status, "sd %d KB/s, open %d ms", s_kbps, s_open_ms);
	return s_status;
}

// debug.txt "sdbench 1": what the card takes to open and to read files, in ms, into sdbench.txt: the first,
// middle and last file of a folder, each opened twice, and pieces at places of one large file.
static float ms_since(u64 t) { return (float)(svcGetSystemTick() - t) * 1000.0f / (float)SYSCLOCK_ARM11; }

static void bench_file(FILE* log, const char* path)
{
	static u8 buf[0x10000];
	for (int k = 0; k < 2; k++) {
		u64 t = svcGetSystemTick();
		FILE* f = fopen(path, "rb");
		float open = ms_since(t);
		if (!f) {
			fprintf(log, "  %s: not there\n", path);
			return;
		}
		setvbuf(f, NULL, _IONBF, 0);
		t = svcGetSystemTick();
		size_t n = fread(buf, 1, sizeof buf, f);
		float read = ms_since(t);
		t = svcGetSystemTick();
		size_t m = fread(buf, 1, sizeof buf, f);
		float more = ms_since(t);
		t = svcGetSystemTick();
		fclose(f);
		fprintf(log, "  %-44s open %6.1f  read %3u KB %6.1f  next %3u KB %6.1f  close %5.1f\n", path + 18, open,
		        (unsigned)(n >> 10), read, (unsigned)(m >> 10), more, ms_since(t));
	}
}

void sdsim_bench(const char* pack)
{
	static const char* const dirs[] = { "bg/hp/tex", "bg/ap/tex", "chr/item", "chr/item/tex", "bg/cc", "ui", "pic/apt" };
	char path[320], name[3][64];
	snprintf(path, sizeof path, "%s/sdbench.txt", pack);
	FILE* log = fopen(path, "w");
	if (!log)
		return;
	for (size_t d = 0; d < sizeof dirs / sizeof *dirs; d++) {
		snprintf(path, sizeof path, "%s/%s", pack, dirs[d]);
		u64 t = svcGetSystemTick();
		int n = 0;
		for (int pass = 0; pass < 2; pass++) {
			DIR* dir = opendir(path);
			struct dirent* e;
			int i = 0;
			while (dir && (e = readdir(dir)) != NULL) {
				if (e->d_type == DT_DIR)
					continue;
				if (!pass)
					n++;
				else if (i == 0 || i == n / 2 || i == n - 1)
					snprintf(name[i == 0 ? 0 : i == n - 1 ? 2 : 1], sizeof name[0], "%.63s", e->d_name);
				i++;
			}
			if (dir)
				closedir(dir);
		}
		fprintf(log, "%s: %d files, listed twice in %.0f ms\n", dirs[d], n, ms_since(t));
		for (int k = 0; k < 3 && n > 2; k++) {
			snprintf(path, sizeof path, "%s/%s/%s", pack, dirs[d], name[k]);
			bench_file(log, path);
		}
	}
	snprintf(path, sizeof path, "%s/movie/end.mpg", pack);
	FILE* f = fopen(path, "rb");
	if (f) {
		static u8 buf[0x10000];
		setvbuf(f, NULL, _IONBF, 0);
		fseek(f, 0, SEEK_END);
		long size = ftell(f);
		fprintf(log, "%s: %ld MB\n", path + 18, size >> 20);
		for (int k = 0; k < 12; k++) {
			long at = (long)((u64)size * (u32)(k * 7 % 12) / 12) & ~0xfffL;
			u32 want = k % 3 == 0 ? 0x1000 : k % 3 == 1 ? 0x4000 : 0x10000;
			u64 t = svcGetSystemTick();
			fseek(f, at, SEEK_SET);
			size_t n = fread(buf, 1, want, f);
			fprintf(log, "  at %4ld MB: %2u KB in %.1f ms\n", at >> 20, (unsigned)(n >> 10), ms_since(t));
		}
		fclose(f);
	}
	fclose(log);
}
