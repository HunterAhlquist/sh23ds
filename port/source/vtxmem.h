#pragma once
#include <3ds.h>
#include <stdbool.h>

// Vertices drawn from VRAM (3DS-only). What limits the PICA on small triangles is reading their
// vertices: from a copy in VRAM the characters take a quarter less of the GPU's time than from linear
// memory, and the map a tenth (PERFORMANCE.md). The render targets leave 2 to 5 MB of the 6 free.
//
// The original stays in linear memory (the CPU reads it for the sorting, the shadows, the shots), so
// a copy can go at any time. Copies are made and targets cleared by the GPU's queue, in order, and the
// CPU never writes VRAM: freeing a copy needs no wait for the GPU, inside a frame or not.

typedef enum { VTX_MAP, VTX_MODEL } VtxKind;    // models first: they gain more for each byte

// The address to draw size bytes at src from: a copy, made now if there is room for it, or src. Inside a
// frame. The data must not change while a copy exists (vtxmem_drop).
const void* vtxmem(const void* src, u32 size, VtxKind kind);
// src is about to be freed or changed.
void vtxmem_drop(const void* src);
// Somebody is about to make a render target: all copies go, and come back with the room it leaves.
void vtxmem_clear(void);
const char* vtxmem_status(void);
bool vtxmem_has(const void* src);    // it has a copy now                 // how many copies there are, for a picture's text (main.c dump_info)
void vtxmem_enable(bool on);                    // debug.txt "vtxram 0"
