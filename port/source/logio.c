#include "logio.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILES 4
#define BUF (24 * 1024)

typedef struct {
	const char* path;
	FILE* f;
	bool fresh;
	size_t len;
	char* text;                  // BUF bytes, filled by the callers
} Log;

static struct {
	bool up, tried;
	volatile bool stop;
	Thread thread;
	LightLock lock;
	LightEvent wake, idle;
	Log log[FILES];
	char* out;                   // BUF bytes, the thread's
} L;

static void put(Log* g, const char* text, size_t len, bool fresh)
{
	if (fresh && g->f) {
		fclose(g->f);
		g->f = NULL;
	}
	if (!g->f)
		g->f = fopen(g->path, fresh ? "w" : "a");
	if (!g->f)
		return;
	fwrite(text, 1, len, g->f);
	fflush(g->f);
}

static void writer(void* arg)
{
	(void)arg;
	for (;;) {
		LightEvent_Wait(&L.wake);
		if (L.stop)
			return;
		for (int i = 0; i < FILES; i++) {
			Log* g = &L.log[i];
			LightLock_Lock(&L.lock);
			size_t n = g->len;
			bool fresh = g->fresh;
			if (n)
				memcpy(L.out, g->text, n);
			g->len = 0;
			g->fresh = false;
			LightLock_Unlock(&L.lock);
			if (n || fresh)
				put(g, L.out, n, fresh);
		}
		LightLock_Lock(&L.lock);
		bool more = false;
		for (int i = 0; i < FILES; i++)
			more |= L.log[i].len || L.log[i].fresh;
		LightLock_Unlock(&L.lock);
		if (more)
			LightEvent_Signal(&L.wake);
		else
			LightEvent_Signal(&L.idle);
	}
}

static bool start(void)
{
	if (L.tried)
		return L.up;
	L.tried = true;
	LightLock_Init(&L.lock);
	LightEvent_Init(&L.wake, RESET_ONESHOT);
	LightEvent_Init(&L.idle, RESET_ONESHOT);
	L.out = malloc(BUF);
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	// below the main thread, as the streaming's (stream.c)
	L.up = L.out && (L.thread = threadCreate(writer, NULL, 8 * 1024, prio + 1, -2, false)) != NULL;
	return L.up;
}

void logio_write(const char* path, const char* text, size_t len, bool fresh)
{
	bool up = start();
	Log* g = NULL;
	for (int i = 0; i < FILES && !g; i++)
		if (!L.log[i].path || !strcmp(L.log[i].path, path))
			g = &L.log[i];
	if (!g)
		return;
	if (!g->path) {
		g->path = path;
		g->text = malloc(BUF);
	}
	if (!up || !g->text) {               // no memory for it: here and now, as before
		put(g, text, len, fresh);
		return;
	}
	for (int tries = 0;; tries++) {
		LightLock_Lock(&L.lock);
		if (fresh)
			g->len = 0, g->fresh = true;
		if (len <= BUF - g->len || tries > 200 || len > BUF) {
			if (len > BUF - g->len)
				len = BUF - g->len;
			memcpy(g->text + g->len, text, len);
			g->len += len;
			LightLock_Unlock(&L.lock);
			break;
		}
		LightLock_Unlock(&L.lock);       // full: the card is behind
		LightEvent_Signal(&L.wake);
		svcSleepThread(5000000LL);
	}
	LightEvent_Signal(&L.wake);
}

void logio_flush(void)
{
	if (!L.up)
		return;
	for (int tries = 0; tries < 100; tries++) {
		LightLock_Lock(&L.lock);
		bool more = false;
		for (int i = 0; i < FILES; i++)
			more |= L.log[i].len || L.log[i].fresh;
		LightLock_Unlock(&L.lock);
		LightEvent_Clear(&L.idle);
		LightEvent_Signal(&L.wake);          // the thread comes round once more, and idle is after that
		LightEvent_WaitTimeout(&L.idle, 200000000LL);
		if (!more)
			break;
	}
}

void logio_exit(void)
{
	if (!L.up)
		return;
	logio_flush();
	L.stop = true;
	LightEvent_Signal(&L.wake);
	threadJoin(L.thread, 2000000000ULL);
	threadFree(L.thread);
	L.up = false;                        // anything later is written by its caller
}
