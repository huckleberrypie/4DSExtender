// The addon's extended skin block ("4EXT"), read at model load time.
//
// The block is the one io_mafia_toolkit/4ds/codec/extended.py writes, last in
// the .4ds file:
//
//     "4EXT", u8 version (1), u16 frame count
//     per frame: u16 frame index, u8 lod count
//       per lod: u32 vertex count, per vertex:
//         u8 influence count, then that many (u8 group, f32 weight)
//
// The group is 1-based into the lod's bone groups, the same numbering the
// retail block's parent_group uses, and the weight is the painted weight, not
// a remainder. The influences listed are every influence but the vertex's
// retail owner; a vertex the retail block reproduces exactly has an empty row.
//
// A lod with nothing extended writes a vertex count of 0.

#pragma once

namespace m4w {

enum { MAX_STORED_INFLUENCES = 8 };

struct ExtInfluence {
    unsigned char group;
    float weight;
};

struct ExtRow {
    unsigned char count;    // stored influences
    unsigned char total;    // influences the file listed (may be more)
    ExtInfluence influences[MAX_STORED_INFLUENCES];
};

struct ExtLod {
    unsigned int vertex_count;
    ExtRow *rows;
};

struct ExtFrame {
    unsigned short index;
    unsigned char lod_count;
    ExtLod lods[10];
};

struct ExtFile {
    unsigned int frame_count;
    ExtFrame *frames;
};

// Parses (or takes from the cache) the file at path. Returns NULL when the
// file cannot be read or carries no block.
const ExtFile *ExtLoad(const char *path);

// The first frame whose lods have the given vertex counts. A lod whose block
// count is 0 has nothing extended and matches any count.
const ExtFrame *ExtMatch(const ExtFile *file, const unsigned int *lod_vertices,
                         int lod_count);

void ExtShutdown();

} // namespace m4w
