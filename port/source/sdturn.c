#include <3ds.h>
#include "sdio.h"
#include "perf.h"
#include <stdio.h>
#include <string.h>

// Who reads the SD card first (3DS-only). A console's FS service takes one request at a time, in the order
// they come, and one of the reader thread's pieces (64 KB) takes about 30 ms. In the first 40 seconds of a
// room that thread reads the full textures (room.c room_tex_refine), so each request of the main thread
// waited for one of its pieces: a 10 KB item model took 370 ms, a puzzle's picture 900 to 1,200. So the
// reader leaves the card alone while the main thread is at it and for a moment after, as a load is many
// requests in a row. Behind a door's black screen (sd_waited) the reader's files are what everybody waits
// for, and it does not. The three calls are the linker's --wrap (Makefile), so every fopen and fread counts.

#define AFTER_MS 12                  // from the main thread's last request until the reader goes on
#define MOST_MS 1500                 // and the longest it stands aside for one request of its own

__thread bool sd_main;
bool sd_turns = true;
volatile bool sd_waited;
static volatile bool s_busy;
static volatile u32 s_last;
static u64 s_t0, s_ticks;            // the main thread's: the request's start, the file's requests so far
static u32 s_kb;
static char s_path[96];

static u32 ms(void) { return (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000)); }

static void enter(void)
{
	if (sd_main) {
		s_busy = true;
		s_t0 = svcGetSystemTick();
	} else if (sd_reader && sd_turns) {
		for (u32 t = ms(); !sd_waited && (s_busy || ms() - s_last < AFTER_MS) && ms() - t < MOST_MS;)
			svcSleepThread(2 * 1000000LL);
	}
}

static void leave(void)
{
	if (sd_main) {
		s_last = ms();
		s_busy = false;
		s_ticks += svcGetSystemTick() - s_t0;
	}
}

void sd_log(const char* next)
{
	float t = perf_ms(s_ticks);
	if (t > 8.0f)
		perf_event("sd", "%s: %.0f ms, %lu KB", s_path[0] ? s_path : "?", t, (unsigned long)(s_kb >> 10));
	s_ticks = 0;
	s_kb = 0;
	snprintf(s_path, sizeof s_path, "%s", next ? next : "");
}

Result __real_FSUSER_OpenFile(Handle* out, FS_Archive archive, FS_Path path, u32 flags, u32 attributes);
Result __wrap_FSUSER_OpenFile(Handle* out, FS_Archive archive, FS_Path path, u32 flags, u32 attributes)
{
	enter();
	Result r = __real_FSUSER_OpenFile(out, archive, path, flags, attributes);
	leave();
	return r;
}

Result __real_FSFILE_Read(Handle h, u32* got, u64 at, void* to, u32 size);
Result __wrap_FSFILE_Read(Handle h, u32* got, u64 at, void* to, u32 size)
{
	enter();
	Result r = __real_FSFILE_Read(h, got, at, to, size);
	leave();
	if (sd_main)
		s_kb += size;
	return r;
}

Result __real_FSFILE_Close(Handle h);
Result __wrap_FSFILE_Close(Handle h)
{
	enter();
	Result r = __real_FSFILE_Close(h);
	leave();
	return r;
}
