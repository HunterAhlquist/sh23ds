#pragma once
#include <stdbool.h>
#include <stddef.h>

// The logs of a run (perf.txt, ptlog.txt) written by a thread of their own: a line flushed to the SD card
// takes a console 20 to 180 ms, which the frame it fell into then showed as a hitch of the game.
// Each caller's text goes out in order, a moment later. Nothing runs until the first call.

// Text for the end of the file at path (kept as a pointer, so a constant or a static). fresh: the
// file starts anew with it.
void logio_write(const char* path, const char* text, size_t len, bool fresh);
// Waits until everything handed over is on the card.
void logio_flush(void);
// The same and the thread ends: before the app does.
void logio_exit(void);
