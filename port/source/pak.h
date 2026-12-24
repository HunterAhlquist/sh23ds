#pragma once
#include <stdbool.h>

// The pack's archives (tools/sh2conv/pak.py): <pack>/pak/*.pak, each holding many of the pack's small files.
// A console takes 0.2 ms per directory entry to open a file, up to 227 ms in the largest texture folder, and
// 2 ms to read from any place in an open one. Every fopen(…, "r…") of a file that an archive holds reads it
// from there (the linker's --wrap=fopen), so the readers are the same with and without archives, and a pack
// without them works as before.
void pak_init(const char* pack_dir);        // before the first read of a pack file
bool pak_has(const char* path);             // path: the whole path, as for fopen
extern bool pak_on;                         // debug.txt "paks 0": the loose files only
