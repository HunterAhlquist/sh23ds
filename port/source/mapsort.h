#pragma once
#include "room.h"

// The order of the map's transparent parts (0x5b4f10), nearest first.

#define MAPSORT_MAX 32          // the PC takes 256 meshes; five resident maps hold a dozen see-through ones

typedef struct { const Room* room; int part; s32 key; } MapPart;   // part: RoomBatch.part

// The see-through parts of the rooms given (the resident ones that may show) into out, in the order the
// PC draws them for this view: clip = projection * view, near_z the projection's near plane. Returns how
// many (at most MAPSORT_MAX). Once per view, before the pass; a few boxes, so next to no time.
int mapsort(const Room* const* rooms, int n, const C3D_Mtx* clip, float near_z, MapPart* out);
