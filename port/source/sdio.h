#pragma once
#include <stdio.h>
#include "sdsim.h"

// fread in pieces of 64 KB. A console's FS service takes one request at a time, so a single read of
// a large file (a town tile, a scene, a character's textures) held up every other thread's reads,
// the music's and the voices' among them, until it ended; between pieces they get their turn.
//
// While a movie plays (sd_movie, movie.c) the reader thread (sd_reader, stream.c), which may be reading
// the scene after it, takes small pieces and rests between them: about 500 KB/s, and never more than
// 8 ms in the way of the movie's own reads.
extern volatile bool sd_movie;
extern __thread bool sd_reader;
// The main thread's requests come before the reader's (sdturn.c); sd_main is set on the main thread only.
extern __thread bool sd_main;
// perf.txt names what the main thread read, each file of 8 ms or more: called with the next file's name at
// its fopen (pak.c), and with NULL once a frame.
void sd_log(const char* next);
extern volatile bool sd_waited;      // but not while a door waits for what the reader brings (main.c)
extern bool sd_turns;                // debug.txt "sdturns 0": in the order they come, as before

// fopen for a file that is read whole or in large pieces: without stdio's 32 KB buffer, which would fetch 32 KB
// for a texture's 25-byte header, throw them away at the seek to the wanted level and round the rest up.
static inline FILE* sd_open(const char* path)
{
	FILE* f = fopen(path, "rb");
	if (f)
		setvbuf(f, NULL, _IONBF, 0);
	return f;
}

static inline size_t sd_fread(void* dst, size_t n, FILE* f)
{
	size_t done = 0;
	if (sdsim_legacy) {
		done = fread(dst, 1, n, f);
		sdsim_read((u32)done);
		return done;
	}
	while (done < n) {
		bool rest = sd_reader && sd_movie;
		size_t piece = rest ? 0x4000 : 0x10000, want = n - done > piece ? piece : n - done;
		size_t got = fread((char*)dst + done, 1, want, f);
		sdsim_read((u32)got);           // the slow-card test charges each piece on its own
		done += got;
		if (got < want)
			break;
		if (rest)
			svcSleepThread(24 * 1000000LL);
	}
	return done;
}
