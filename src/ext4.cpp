#include "ext4.h"
#include "log.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

namespace m4w {
namespace {

const unsigned char kMagic[4] = { '4', 'E', 'X', 'T' };
const unsigned char kVersion = 1;
const unsigned int kMaxFileBytes = 64u * 1024u * 1024u;

// ---- reading the file -------------------------------------------------------

// The engine reads .4ds files through rw_data's dta layer, which looks inside
// the game's archives before the folders, so a model that is not a loose file
// still has to be read through it. The functions are rw_data.dll's exports.
typedef int (__stdcall *DtaOpenFn)(const char *, bool);
typedef unsigned int (__stdcall *DtaReadFn)(int, void *, unsigned int);
typedef bool (__stdcall *DtaCloseFn)(int);

struct DtaApi {
    DtaOpenFn open;
    DtaReadFn read;
    DtaCloseFn close;
};

DtaApi g_dta;
bool g_dta_ready = false;

FARPROC export_of(HMODULE module, const char *name, const char *decorated) {
    FARPROC proc = GetProcAddress(module, name);
    if (!proc && decorated)
        proc = GetProcAddress(module, decorated);
    return proc;
}

void resolve_dta() {
    if (g_dta_ready)
        return;
    g_dta_ready = true;
    HMODULE module = GetModuleHandleA("rw_data.dll");
    if (!module) {
        Logf("ext4: rw_data.dll not loaded, reading models from disk only");
        return;
    }
    g_dta.open = (DtaOpenFn)export_of(module, "dtaOpen", "_dtaOpen@8");
    g_dta.read = (DtaReadFn)export_of(module, "dtaRead", "_dtaRead@12");
    g_dta.close = (DtaCloseFn)export_of(module, "dtaClose", "_dtaClose@4");
    if (!g_dta.open || !g_dta.read || !g_dta.close) {
        Logf("ext4: rw_data.dll has no dta exports, reading models from disk only");
        g_dta.open = NULL;
        g_dta.read = NULL;
        g_dta.close = NULL;
    }
}

bool grow(unsigned char **data, unsigned int *capacity, unsigned int needed) {
    if (needed <= *capacity)
        return true;
    unsigned int size = *capacity ? *capacity : 256u * 1024u;
    while (size < needed) {
        size *= 2;
        if (size > kMaxFileBytes)
            return false;
    }
    unsigned char *bigger = (unsigned char *)realloc(*data, size);
    if (!bigger)
        return false;
    *data = bigger;
    *capacity = size;
    return true;
}

// Reads the whole file. Returns false when it is empty or unreadable.
bool read_via_dta(const char *path, unsigned char **data, unsigned int *size) {
    resolve_dta();
    if (!g_dta.open)
        return false;
    int handle = g_dta.open(path, false);
    if (handle < 0)
        return false;

    unsigned int capacity = 0;
    unsigned int used = 0;
    unsigned char *buffer = NULL;
    bool ok = true;
    for (;;) {
        if (!grow(&buffer, &capacity, used + 65536)) {
            ok = false;
            break;
        }
        unsigned int got = g_dta.read(handle, buffer + used, 65536);
        if (got == 0)
            break;
        used += got;
        if (used >= kMaxFileBytes) {
            ok = false;
            break;
        }
    }
    g_dta.close(handle);
    if (!ok || used < 8) {
        free(buffer);
        return false;
    }
    *data = buffer;
    *size = used;
    return true;
}

bool read_via_disk(const char *path, unsigned char **data, unsigned int *size) {
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD high = 0;
    DWORD low = GetFileSize(file, &high);
    if (low == INVALID_FILE_SIZE || high != 0 || low < 8 || low > kMaxFileBytes) {
        CloseHandle(file);
        return false;
    }
    unsigned char *buffer = (unsigned char *)malloc(low);
    if (!buffer) {
        CloseHandle(file);
        return false;
    }
    DWORD got = 0;
    bool ok = ReadFile(file, buffer, low, &got, NULL) != 0 && got == low;
    CloseHandle(file);
    if (!ok) {
        free(buffer);
        return false;
    }
    *data = buffer;
    *size = low;
    return true;
}

bool read_file(const char *path, unsigned char **data, unsigned int *size) {
    if (read_via_dta(path, data, size))
        return true;
    return read_via_disk(path, data, size);
}

// ---- parsing ----------------------------------------------------------------

struct Reader {
    const unsigned char *data;
    unsigned int size;
    unsigned int at;
    bool ok;

    bool need(unsigned int count) {
        if (!ok || count > size - at) {
            ok = false;
            return false;
        }
        return true;
    }
    unsigned char u8() {
        if (!need(1)) return 0;
        return data[at++];
    }
    unsigned short u16() {
        if (!need(2)) return 0;
        unsigned short value;
        memcpy(&value, data + at, 2);
        at += 2;
        return value;
    }
    unsigned int u32() {
        if (!need(4)) return 0;
        unsigned int value;
        memcpy(&value, data + at, 4);
        at += 4;
        return value;
    }
};

void free_file(ExtFile *file) {
    if (!file)
        return;
    for (unsigned int f = 0; f < file->frame_count; ++f) {
        ExtFrame &frame = file->frames[f];
        for (int l = 0; l < frame.lod_count; ++l)
            free(frame.lods[l].rows);
    }
    free(file->frames);
    free(file);
}

// Parses one whole block at data[0..size). Returns NULL unless it consumes the
// block exactly, so trailing bytes that merely contain "4EXT" are left alone.
ExtFile *parse_block(const unsigned char *data, unsigned int size) {
    Reader r;
    r.data = data;
    r.size = size;
    r.at = 0;
    r.ok = true;

    if (!r.need(4) || memcmp(data, kMagic, 4) != 0)
        return NULL;
    r.at = 4;
    if (r.u8() != kVersion)
        return NULL;

    unsigned int frame_count = r.u16();
    if (!r.ok || frame_count == 0 || frame_count > 4096)
        return NULL;

    ExtFile *file = (ExtFile *)calloc(1, sizeof(ExtFile));
    if (!file)
        return NULL;
    file->frames = (ExtFrame *)calloc(frame_count, sizeof(ExtFrame));
    if (!file->frames) {
        free(file);
        return NULL;
    }
    file->frame_count = frame_count;

    for (unsigned int f = 0; f < frame_count && r.ok; ++f) {
        ExtFrame &frame = file->frames[f];
        frame.index = r.u16();
        frame.lod_count = r.u8();
        if (!r.ok || frame.lod_count == 0 || frame.lod_count > 10) {
            r.ok = false;
            break;
        }
        for (int l = 0; l < frame.lod_count && r.ok; ++l) {
            ExtLod &lod = frame.lods[l];
            lod.vertex_count = r.u32();
            if (!r.ok || lod.vertex_count > r.size - r.at) {
                r.ok = false;   // every row takes at least the count byte
                break;
            }
            if (lod.vertex_count == 0)
                continue;
            lod.rows = (ExtRow *)calloc(lod.vertex_count, sizeof(ExtRow));
            if (!lod.rows) {
                r.ok = false;
                break;
            }
            for (unsigned int v = 0; v < lod.vertex_count && r.ok; ++v) {
                ExtRow &row = lod.rows[v];
                row.total = r.u8();
                row.count = row.total < MAX_STORED_INFLUENCES
                                ? row.total
                                : (unsigned char)MAX_STORED_INFLUENCES;
                for (unsigned int i = 0; i < row.total && r.ok; ++i) {
                    unsigned char group = r.u8();
                    float weight = 0.0f;
                    if (!r.need(4)) {
                        r.ok = false;
                        break;
                    }
                    memcpy(&weight, r.data + r.at, 4);
                    r.at += 4;
                    if (i < row.count) {
                        row.influences[i].group = group;
                        row.influences[i].weight = weight;
                    }
                }
            }
        }
    }

    if (!r.ok || r.at != size) {
        free_file(file);
        return NULL;
    }
    return file;
}

// The block is written last, so the search runs backwards from the end.
ExtFile *find_block(const unsigned char *data, unsigned int size) {
    if (size < 8)
        return NULL;
    for (unsigned int at = size - 4;; --at) {
        if (memcmp(data + at, kMagic, 4) == 0) {
            ExtFile *file = parse_block(data + at, size - at);
            if (file)
                return file;
        }
        if (at == 0)
            break;
    }
    return NULL;
}

// ---- cache ------------------------------------------------------------------

const int kCacheSize = 4;

struct CacheEntry {
    char path[MAX_PATH * 2];
    unsigned int size;
    unsigned int time_low;
    unsigned int time_high;
    ExtFile *file;
    bool attempted;
};

CacheEntry g_cache[kCacheSize];
int g_cache_next = 0;

void file_stamp(const char *path, unsigned int *size, unsigned int *low,
                unsigned int *high) {
    *size = 0;
    *low = 0;
    *high = 0;
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &info)) {
        *size = info.nFileSizeLow;
        *low = info.ftLastWriteTime.dwLowDateTime;
        *high = info.ftLastWriteTime.dwHighDateTime;
    }
}

} // namespace

const ExtFile *ExtLoad(const char *path) {
    if (!path || !*path)
        return NULL;

    unsigned int size = 0, low = 0, high = 0;
    file_stamp(path, &size, &low, &high);

    for (int i = 0; i < kCacheSize; ++i) {
        CacheEntry &entry = g_cache[i];
        if (entry.attempted && strcmp(entry.path, path) == 0 &&
            entry.size == size && entry.time_low == low && entry.time_high == high)
            return entry.file;
    }

    CacheEntry &entry = g_cache[g_cache_next];
    g_cache_next = (g_cache_next + 1) % kCacheSize;
    if (entry.file) {
        free_file(entry.file);
        entry.file = NULL;
    }
    strncpy(entry.path, path, sizeof(entry.path) - 1);
    entry.path[sizeof(entry.path) - 1] = '\0';
    entry.size = size;
    entry.time_low = low;
    entry.time_high = high;
    entry.attempted = true;

    unsigned char *data = NULL;
    unsigned int bytes = 0;
    if (!read_file(path, &data, &bytes)) {
        LogOnce("ext4: cannot read %s", path);
        return NULL;
    }
    entry.file = find_block(data, bytes);
    free(data);
    if (!entry.file) {
        LogOnce("ext4: no 4EXT block in %s", path);
        return NULL;
    }
    Logf("ext4: %s: %u frame(s) with extended influences", path,
         entry.file->frame_count);
    return entry.file;
}

const ExtFrame *ExtMatch(const ExtFile *file, const unsigned int *lod_vertices,
                         int lod_count) {
    if (!file || !lod_vertices || lod_count <= 0)
        return NULL;
    for (unsigned int f = 0; f < file->frame_count; ++f) {
        const ExtFrame &frame = file->frames[f];
        if (frame.lod_count != lod_count)
            continue;
        bool match = true;
        for (int l = 0; l < lod_count && match; ++l) {
            unsigned int count = frame.lods[l].vertex_count;
            if (count != 0 && count != lod_vertices[l])
                match = false;
        }
        if (match)
            return &frame;
    }
    return NULL;
}

void ExtShutdown() {
    for (int i = 0; i < kCacheSize; ++i) {
        free_file(g_cache[i].file);
        g_cache[i].file = NULL;
        g_cache[i].attempted = false;
    }
}

} // namespace m4w
