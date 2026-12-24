// The order of the map's transparent parts (see mapsort.h).
#include "mapsort.h"
#include <math.h>

// 0x5b4f10 draws each of its two passes sorted: 0x5b4ac0 gives every mesh a key, qsort with 0x5b4ab0
// puts the smallest first. The key is the nearest depth of the mesh's box: 0x5b6840 takes its eight
// corners through view x projection, divides by w and returns the smallest z, and 0x5b4ac0 cuts 2^20
// (0x75a60c) times that to an int (0x56e3b0 is _ftol). D3D's z grows with the distance, so the order is
// NEAR TO FAR. Both passes write depth with the alpha test GREATER 0, so a see-through part hides the
// ones behind it wherever its texel is not clear, and what shows through it is the opaque map alone.
// The maps the stage code moved (flag 2, room_offset here) come after all the others, sorted among
// themselves. The opaque pass's order cannot be seen (its depth settles it) and is left as it is.
//
// The PC's unit is the mesh. All the maps but cd02 have one see-through mesh per geometry, which here is
// the batches of one RoomBatch.part; its box is theirs together. cd02's two count as one.

// A corner's z over w as 0x5b6840 has it (0x5b6888: behind the eye the divisor is -w), less the
// projection's factor far / (far - near), which cannot change the order.
static float corner_z(const C3D_FVec* row, float x, float y, float z, float near_z)
{
	float w = row->x * x + row->y * y + row->z * z + row->w;
	return (w - near_z) / fmaxf(fabsf(w), 1e-6f);
}

int mapsort(const Room* const* rooms, int n, const C3D_Mtx* clip, float near_z, MapPart* out)
{
	int count = 0;
	for (int moved = 0; moved < 2; moved++) {
		int first = count;
		for (int r = 0; r < n; r++) {
			const float* off = room_offset(rooms[r]->map_id);
			if ((off != NULL) != (moved != 0))
				continue;
			int room_first = count;
			float box[MAPSORT_MAX][2][3];
			for (u32 i = 0; i < rooms[r]->n_batches; i++) {
				const RoomBatch* b = &rooms[r]->batches[i];
				if (b->group != GROUP_TRANSPARENT || b->hidden)
					continue;
				int k = room_first;
				while (k < count && out[k].part != b->part)
					k++;
				if (k == MAPSORT_MAX)
					continue;
				if (k == count)
					out[count++] = (MapPart){ rooms[r], b->part, 0 };
				for (int a = 0; a < 3; a++) {
					float lo = b->box.c[a] - b->box.e[a], hi = b->box.c[a] + b->box.e[a];
					bool fresh = out[k].key == 0;
					box[k][0][a] = fresh ? lo : fminf(box[k][0][a], lo);
					box[k][1][a] = fresh ? hi : fmaxf(box[k][1][a], hi);
				}
				out[k].key = 1;        // its box is begun
			}
			for (int k = room_first; k < count; k++) {
				float zmin = INFINITY;
				for (int c = 0; c < 8; c++) {
					float p[3];
					for (int a = 0; a < 3; a++)
						p[a] = box[k][c >> a & 1][a] + (off ? off[a] : 0.0f);
					zmin = fminf(zmin, corner_z(&clip->r[3], p[0], p[1], p[2], near_z));
				}
				out[k].key = (s32)fmaxf(zmin * 1048576.0f, -2.0e9f);
			}
		}
		// equal keys keep the maps' order
		for (int i = first + 1; i < count; i++) {
			MapPart m = out[i];
			int k = i;
			for (; k > first && out[k - 1].key > m.key; k--)
				out[k] = out[k - 1];
			out[k] = m;
		}
	}
	return count;
}
