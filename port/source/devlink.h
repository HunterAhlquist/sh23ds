// The console test link: 3DS-only, no PC counterpart (port/TESTING.md, "Hands-free console tests").
//
// A development build (port/build.sh DEVLINK=1) and the boot agent (tools/console/agent) listen on TCP
// port 17492 for tools/console/console.py: it sends builds and pack files, starts programs, reads the
// logs and restarts the console. The same code notices a crash or a frozen main loop, writes
// crash.txt and restarts the console, which comes back in the agent when Luma's autoboot is on.
//
// Nothing listens without the key in sdmc:/3ds/sh23ds/devlink.key, which the agent's installer writes.
// Without SH23DS_DEVLINK, as in every release, all of it compiles to nothing.
#pragma once
#include <3ds.h>
#include <stdbool.h>
#include <stddef.h>

#ifndef DEVLINK_PORT
#define DEVLINK_PORT 17492
#endif
#define DEVLINK_DATA "/3ds/sh23ds"                    // the pack folder: the key and crash.txt
#define DEVLINK_KEY  DEVLINK_DATA "/devlink.key"

#ifdef SH23DS_DEVLINK

// Starts the listener and the crash and freeze watch. role: "game" or "agent". From the main thread,
// whose exception handler the process's other threads fall back to.
void devlink_start(const char* role);

// Text for crash.txt after the registers (the game: the main loop's last steps).
void devlink_set_report(void (*fn)(char* out, size_t size));

// A log line for console.py, which reads it while the game runs without touching the SD card.
void devlink_log(const char* line);

// Leaves the main loop and starts another .3dsx (path from the card's root), or the boot program with
// path NULL. args: more argv entries, separated by tabs, or NULL. False without Luma's loader.
bool devlink_run(const char* path, const char* args);

// The main loop is still at work inside one long step (the playthrough driver looking for a way across
// the town takes over 30 s on a console): the freeze watch starts counting again.
void devlink_beat(void);

// What the listener is doing, for the agent's screen.
const char* devlink_status(void);

#else

static inline void devlink_start(const char* role) { (void)role; }
static inline void devlink_set_report(void (*fn)(char* out, size_t size)) { (void)fn; }
static inline void devlink_log(const char* line) { (void)line; }
static inline void devlink_beat(void) { }

#endif
