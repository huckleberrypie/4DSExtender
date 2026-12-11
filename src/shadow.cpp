#include "shadow.h"
#include "layout.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

namespace m4w {
namespace {

using namespace layout;

// ---- settings ---------------------------------------------------------------

const char *kIniSection = "Shadows";

struct Settings {
    bool enabled;
    bool characters;
    bool vehicles;
    int resolution;
    float receiver;     // how much larger than the caster's own box, 1 = vanilla
    float distance;     // metres from the camera a caster keeps its shadow, 0 = the engine's
    bool cull;          // skip a mask whose receiver is wholly out of the camera's view
};

Settings g_settings;
bool g_settings_read = false;

IDirect3DDevice8 **g_device = NULL;
void **g_camera = NULL;          // render.cpp's pCurrentCamera

enum { MAX_PATCHES = 192, MAX_NODES = 512, MAX_RECORDS = 48 };

// One drawable piece of the real caster: a vertex buffer, its face groups'
// index buffer, and the matrix its vertices are placed with.
struct Patch {
    IDirect3DVertexBuffer8 *vb;
    IDirect3DIndexBuffer8 *ib;
    unsigned stride;
    unsigned fvf;
    int index_base;      // where this face group's indices start
    int vertex_base;     // where its vertices start in the buffer
    int num_faces;
    int num_vertices;
    Mat world;
    // The face group's texture when its material asks for an alpha test, NULL
    // otherwise. Only a vertex that carries u, v can be sampled.
    IDirect3DTexture8 *texture;
};

// A shadow, the mask the mod draws for it, and the engine's texture the mask is
// copied into. The engine's ITexture is never replaced: the driver locks it in
// software whenever the caster moves, so it must stay the pool and format the
// engine made. The mod only writes new pixels into it.
struct Record {
    void *shadow;
    IDirect3DTexture8 *target;      // the engine's D3D texture
    IDirect3DTexture8 *mask;        // the render target's texture, sampled by the resolve
    IDirect3DSurface8 *surface;     // the mask render target
    IDirect3DSurface8 *depth;       // its depth-stencil
    IDirect3DSurface8 *small;       // the resolve's output, at the engine texture's size
    IDirect3DSurface8 *staging;     // the A8R8G8B8 copy the resolved mask is read back in
    int mask_size;                  // the render target's width and height
    int small_width;                // the resolve's width and height
    int small_height;
    int target_width;               // the engine texture's size
    int target_height;
    unsigned target_format;
    bool target_dynamic;            // the engine texture can be locked with DISCARD
    bool written;
    bool attempted;
    // The engine's original texture, kept so a mod-made larger one can be
    // dropped and the engine's own mask restored when the mod stops writing.
    IDirect3DTexture8 *engine_target;
    bool enlarged;
};

Record g_records[MAX_RECORDS];
int g_record_next = 0;

// ---- matrices ---------------------------------------------------------------

Mat identity() {
    Mat m;
    memset(&m, 0, sizeof(m));
    m.m[0][0] = m.m[1][1] = m.m[2][2] = m.m[3][3] = 1.0f;
    return m;
}

// a * b, affine (S_matrix::Make, I3d_math.cpp): a point is a row vector.
Mat mul(const Mat &a, const Mat &b) {
    Mat r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] +
                        a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
        }
    }
    r.m[0][3] = r.m[1][3] = r.m[2][3] = 0.0f;
    r.m[3][3] = 1.0f;
    return r;
}

// The frame's local matrix. The engine rewrote every matrix during the update
// before the render, so the member is current.
Mat local(const void *frame) {
    return mat_at(const_cast<void *>(frame), FRM_LOCAL_MATRIX);
}

// The frame's matrix up to the model (or, with no model above it, the sector).
// Same walk as I3D_joint::GetJointMatrix (skin.cpp).
Mat world_of(void *frame) {
    Mat m = local(frame);
    void *f = ptr_at(frame, FRM_PARENT);
    for (int step = 0; f && step < 64; ++step) {
        int type = int_at(f, FRM_TYPE);
        if (type == FRAME_SECTOR)
            break;
        m = mul(m, local(f));
        if (type == FRAME_MODEL)
            break;
        f = ptr_at(f, FRM_PARENT);
    }
    return m;
}

// ---- the caster's real geometry --------------------------------------------

// complete points at a COMPLETE_VB_STRUCT: {C_VBuffer *buffer, IDirect3DVertexBuffer8 *vb, int base}.
// A skinned lod holds S_clip_sm_vertex (0x18: position, normal); a static
// mesh level holds I3D_vertex (0x20: position, normal, one texcoord).
bool usable_buffer(void *complete, unsigned *stride, void **d3d_vb,
                   int *base, unsigned *fvf) {
    if (!complete || !d3d_vb)
        return false;
    void *buffer = ptr_at(complete, 0x00);                  // C_VBuffer *
    if (!buffer)
        return false;
    void *vb = ptr_at(complete, 0x04);                      // the D3D8 buffer
    unsigned bytes = uint_at(buffer, VB_STRIDE);
    if (!vb)
        return false;
    if (bytes == 0x20)
        *fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;
    else if (bytes == 0x18)
        *fvf = D3DFVF_XYZ | D3DFVF_NORMAL;
    else
        return false;
    *stride = bytes;
    *d3d_vb = vb;
    if (base)
        *base = int_at(complete, 0x08);                     // where the vertices start
    return true;
}

// The texture the mask's 1-bit alpha test samples: the face group's own, when
// its material says the alpha is keyed or comes from the texture. A vertex
// without u, v cannot be sampled, which rules out the skinned meshes' buffers
// (S_clip_sm_vertex holds position and normal only), so their materials keep
// the mask they had.
IDirect3DTexture8 *alpha_texture_of(void *fg, bool has_uv) {
    if (!fg || !has_uv)
        return NULL;
    void *material = ptr_at(fg, FGROUP_MATERIAL);
    if (!material)
        return NULL;
    unsigned flags = uint_at(material, MATERIAL_FLAGS);
    if (!(flags & (MATF_CKEY_ALPHA | MATF_TXT_ALPHA)))
        return NULL;
    if (!(flags & MATF_TEXTURE))
        return NULL;
    void *texture = ptr_at(material, MATERIAL_TEXTURE);
    if (!texture)
        return NULL;   // an animated material keeps its frames elsewhere
    return (IDirect3DTexture8 *)ptr_at(texture, ITEXTURE_D3D);
}

void add_face_groups(void *level, IDirect3DVertexBuffer8 *vb, unsigned stride,
                     unsigned fvf, int vertex_base, const Mat &world,
                     Patch *patches, int &count) {
    if (!level || !vb || count >= MAX_PATCHES)
        return;
    int num_vertices = int_at(level, LEVEL_NUM_VERTICES);
    if (num_vertices <= 0)
        return;
    bool has_uv = (fvf & D3DFVF_TEX1) != 0;
    void *fg = ptr_at(level, MESHLEVEL_FGROUPS);
    for (int guard = 0; fg && guard < 64 && count < MAX_PATCHES; ++guard) {
        int num_faces = int_at(fg, FGROUP_NUM_FACES);
        void *ib = ptr_at(fg, FGROUP_IB_BUFFER);
        if (num_faces > 0 && ib) {
            Patch &patch = patches[count++];
            patch.vb = vb;
            patch.ib = (IDirect3DIndexBuffer8 *)ib;
            patch.stride = stride;
            patch.fvf = fvf;
            patch.index_base = int_at(fg, FGROUP_IB_BASE);
            patch.vertex_base = vertex_base;
            patch.num_faces = num_faces;
            patch.num_vertices = num_vertices;
            patch.world = world;
            patch.texture = alpha_texture_of(fg, has_uv);
        }
        fg = ptr_at(fg, FGROUP_NEXT);
    }
}

// One visual's drawable geometry. Adds its patches to the list.
void add_visual(void *visual, const Mat &world, Patch *patches, int &count) {
    if (!visual)
        return;
    unsigned type = uint_at(visual, VISUAL_TYPE);
    if (type == VISUAL_TYPE_SINGLEMESH || type == VISUAL_TYPE_SINGLEMORPH) {
        if (!g_settings.characters)
            return;
        void *mesh = ptr_at(visual, OBJECT_MESH);
        int lod_index = int_at(visual, OBJECT_CUR_LOD);
        if (!mesh || lod_index < 0 || lod_index >= MAX_LODS)
            return;
        void *lod = ptr_at(visual, OBJECT_LODS + (unsigned)lod_index * 4);
        void *level = ptr_at(mesh, MESH_LEVELS + (unsigned)lod_index * 4);
        if (!lod || !level)
            return;
        unsigned stride = 0;
        unsigned fvf = 0;
        int vertex_base = 0;
        void *vb = NULL;
        if (!usable_buffer((char *)lod + SMESHLOD_VB_SKIN, &stride, &vb,
                           &vertex_base, &fvf))
            return;
        add_face_groups(level, (IDirect3DVertexBuffer8 *)vb, stride, fvf,
                        vertex_base, world, patches, count);
    }
    if (type == VISUAL_TYPE_OBJECT || type == VISUAL_TYPE_LIT_OBJECT) {
        if (!g_settings.vehicles)
            return;
        void *mesh = ptr_at(visual, OBJECT_MESH);
        int lod_index = int_at(visual, OBJECT_CUR_LOD);
        if (!mesh || lod_index < 0 || lod_index >= MAX_LODS)
            return;
        void *level = ptr_at(mesh, MESH_LEVELS + (unsigned)lod_index * 4);
        if (!level)
            return;
        unsigned stride = 0;
        unsigned fvf = 0;
        int vertex_base = 0;
        void *vb = NULL;
        if (!usable_buffer((char *)level + LEVEL_VB, &stride, &vb, &vertex_base,
                           &fvf))
            return;
        add_face_groups(level, (IDirect3DVertexBuffer8 *)vb, stride, fvf,
                        vertex_base, world, patches, count);
    }
}

void collect(void *frame, const Mat &world, Patch *patches, int &count,
            int &nodes) {
    if (!frame || nodes >= MAX_NODES)
        return;
    ++nodes;
    if (int_at(frame, FRM_TYPE) == FRAME_VISUAL)
        add_visual(frame, world, patches, count);
    for (void *child = ptr_at(frame, FRM_CHILD); child;
         child = ptr_at(child, FRM_SIBLING)) {
        if (!(uint_at(child, FRM_FLAGS) & 0x1))   // FRMFLAGS_ON
            continue;
        Mat child_world = mul(local(child), world);
        collect(child, child_world, patches, count, nodes);
    }
}

// ---- the D3D8 shadow map ----------------------------------------------------

Record *find_record(void *shadow) {
    for (int i = 0; i < MAX_RECORDS; ++i) {
        if (g_records[i].attempted && g_records[i].shadow == shadow)
            return &g_records[i];
    }
    return NULL;
}

Record *free_record(void *shadow) {
    Record *record = find_record(shadow);
    if (record)
        return record;
    Record &slot = g_records[g_record_next];
    g_record_next = (g_record_next + 1) % MAX_RECORDS;
    return &slot;
}

void release_record(Record &record) {
    if (record.surface) {
        record.surface->Release();
        record.surface = NULL;
    }
    if (record.depth) {
        record.depth->Release();
        record.depth = NULL;
    }
    if (record.small) {
        record.small->Release();
        record.small = NULL;
    }
    if (record.staging) {
        record.staging->Release();
        record.staging = NULL;
    }
    if (record.mask) {
        record.mask->Release();
        record.mask = NULL;
    }
    record.attempted = false;
    record.written = false;
    record.shadow = NULL;
    record.target = NULL;
    record.engine_target = NULL;
    record.enlarged = false;
    record.mask_size = 0;
    record.small_width = 0;
    record.small_height = 0;
}

// Hand the engine's own texture back when a mod-made larger one is installed,
// so the proxy mask the engine drew (at its own size) is what the receiver
// samples instead of a stale or partial enlarged one. Safe to call with a NULL
// record or a record that is not enlarged.
void restore_enlarged(Record *record, void *texture) {
    if (!record || !record->enlarged)
        return;
    ptr_at(texture, ITEXTURE_D3D) = record->engine_target;
    if (record->target)
        record->target->Release();
    record->target = record->engine_target;
    record->engine_target = NULL;
    record->enlarged = false;
}

// The mask's depth-stencil, at the mask's size. Both paths below draw the
// caster's parts into it, so they occlude each other.
IDirect3DSurface8 *create_depth(IDirect3DDevice8 *device, int size) {
    IDirect3DSurface8 *depth = NULL;
    if (FAILED(device->CreateDepthStencilSurface((UINT)size, (UINT)size,
                                                D3DFMT_D24S8,
                                                D3DMULTISAMPLE_NONE, &depth)) ||
        !depth) {
        if (FAILED(device->CreateDepthStencilSurface((UINT)size, (UINT)size,
                                                    D3DFMT_D16,
                                                    D3DMULTISAMPLE_NONE,
                                                    &depth)) ||
            !depth) {
            LogOnce("shadow: no depth-stencil surface for the mask");
            return NULL;
        }
    }
    return depth;
}

// The mask render target at the INI's size, a depth-stencil of the same size,
// and a system-memory surface to read the mask back in. Nothing of the engine
// is touched here.
//
// A mask drawn at the engine texture's own size and format needs none of the
// readback: a surface in the engine's format is copied into that texture with
// one CopyRects, which the driver queues with the rest of the frame. The
// readback path waits for the GPU twice for every mask (the copy out of the
// render target, then the lock of the engine's texture), and on D3D8 that wait
// is what makes a frame miss the 60 Hz step. A mask whose patches include an
// alpha test keeps the readback, because a drawn alpha of the texture's own
// would make the shadow of a keyed texel see-through instead of solid.
bool create_targets(IDirect3DDevice8 *device, void *shadow, Record &record,
                    int size, int width, int height, unsigned format) {
    release_record(record);

    IDirect3DTexture8 *texture = NULL;
    if (FAILED(device->CreateTexture((UINT)size, (UINT)size, 1,
                                     D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                     D3DPOOL_DEFAULT, &texture)) ||
        !texture) {
        LogOnce("shadow: no %dx%d render target; the engine mask stays", size,
                size);
        return false;
    }
    IDirect3DSurface8 *surface = NULL;
    if (FAILED(texture->GetSurfaceLevel(0, &surface)) || !surface) {
        texture->Release();
        return false;
    }
    IDirect3DSurface8 *depth = create_depth(device, size);
    if (!depth) {
        surface->Release();
        texture->Release();
        return false;
    }
    // The resolve's output, at the engine texture's own size, and the system
    // memory copy of it. Reading back this instead of the mask reads 16 times
    // fewer bytes for a 256-tezel mask over a 64-tezel texture.
    IDirect3DTexture8 *small_texture = NULL;
    if (FAILED(device->CreateTexture((UINT)width, (UINT)height, 1,
                                     D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                     D3DPOOL_DEFAULT, &small_texture)) ||
        !small_texture) {
        LogOnce("shadow: no %dx%d resolve target", width, height);
        depth->Release();
        surface->Release();
        texture->Release();
        return false;
    }
    IDirect3DSurface8 *small = NULL;
    if (FAILED(small_texture->GetSurfaceLevel(0, &small)) || !small) {
        small_texture->Release();
        depth->Release();
        surface->Release();
        texture->Release();
        return false;
    }
    IDirect3DSurface8 *staging = NULL;
    if (FAILED(device->CreateImageSurface((UINT)width, (UINT)height,
                                          D3DFMT_A8R8G8B8, &staging)) ||
        !staging) {
        LogOnce("shadow: no readback surface for the mask");
        small->Release();
        small_texture->Release();
        depth->Release();
        surface->Release();
        texture->Release();
        return false;
    }

    record.shadow = shadow;
    record.target_dynamic = false;
    record.mask = texture;
    record.surface = surface;
    record.depth = depth;
    record.small = small;
    record.staging = staging;
    record.mask_size = size;
    record.small_width = width;
    record.small_height = height;
    record.attempted = true;
    record.written = false;
    // The small texture's surface holds its own reference; the mask's texture
    // is kept, because the resolve samples it.
    small_texture->Release();
    if (size == width && size == height)
        Logf("shadow: %p: %dx%d mask, no resolve (the engine texture's size)",
             shadow, size, size);
    else
        Logf("shadow: %p: %dx%d mask, resolved to %dx%d", shadow, size, size,
             width, height);
    return true;
}

// The light's box as an orthographic projection: the engine's bbox in the
// light's space, its x and y across the whole texture, z from towards the light
// to the box's far end (the volume I3D_shadow::UpdateLight sets the visual to).
//
// y is turned over on purpose. The engine's rasterizer
// (I3D_driver::RenderShadowTexture) puts a point at row
// (y - box[1]) * (height - 1) / (box[4] - box[1]), so +y goes to the LAST row.
// Direct3D's viewport puts +y at the FIRST row. Without the sign change the
// drawn mask is mirrored in y and the shadow points the wrong way.
void projection_of(void *shadow, float grow, Mat &proj) {
    const float *bbox = (const float *)((char *)shadow + SHADOW_BBOX);
    float min_x = bbox[0], min_y = bbox[1], min_z = bbox[2];
    float max_x = bbox[3], max_y = bbox[4];
    float range = float_at(shadow, SHADOW_RANGE);
    float toward = float_at(shadow, SHADOW_MAX_TEXTURE_DISTANCE);
    if (range < 1.0f)
        range = 1.0f;
    if (range > 64.0f)
        range = 64.0f;
    if (toward < 0.0f)
        toward = 0.0f;
    if (toward > 32.0f)
        toward = 32.0f;
    // grow widens x and y by the same ratio, so the mask covers the receiver
    // the mod enlarged (set_receiver_scale) and its texture keeps its aspect.
    float width = (max_x - min_x) * grow;
    float height = (max_y - min_y) * grow;
    if (width < 1e-4f || height < 1e-4f) {
        proj = identity();
        proj.m[0][0] = proj.m[1][1] = proj.m[2][2] = 0.0f;
        return;
    }
    float near_z = min_z - (toward > 0.0f ? toward : 1.0f);
    float far_z = min_z + range;
    if (far_z < near_z + 0.01f)
        far_z = near_z + 0.01f;

    proj = identity();
    proj.m[0][0] = 2.0f / width;
    proj.m[3][0] = -(max_x + min_x) / width;
    proj.m[1][1] = -2.0f / height;
    proj.m[3][1] = (max_y + min_y) / height;
    proj.m[2][2] = 1.0f / (far_z - near_z);
    proj.m[3][2] = -near_z / (far_z - near_z);
}

// Makes the shadow's receiver larger by `factor`, x and y by the same ratio, so
// its aspect stays the one the engine gave it. The receiver is the engine's own
// I3D_shadow_visual: it is the box the world's geometry is clipped to and drawn
// with the mask, and UpdateLight sizes it to the caster's light-space box, so
// any shadow longer than that box is cut off.
//
// The size is m_Scale alone. I3D_frame::UpdateMatrix makes the local matrix's
// axes from the rotation and then multiplies them by m_Scale, so m_Scale is the
// value that counts. The local matrix must not be read here: on a frame where
// the caster moved, UpdateLight has already put m_Scale back to the box, but
// the local matrix still holds the size of the frame before. A test against it
// reports the larger size, the mod skips its write, UpdateMatrix then makes the
// small receiver, and the shadow flickers between the two sizes. Factor 1 puts
// the engine's size back.
void set_receiver_scale(void *shadow, float factor) {
    void *visual = ptr_at(shadow, SHADOW_VISUAL);
    if (!visual)
        return;
    const float *bbox = (const float *)((char *)shadow + SHADOW_BBOX);
    float width = bbox[3] - bbox[0];
    float height = bbox[4] - bbox[1];
    if (width < 1e-4f || height < 1e-4f)
        return;

    Vec &scale = *(Vec *)((char *)visual + FRM_SCALE);
    float want_x = 0.5f * width * factor;
    float want_y = 0.5f * height * factor;
    if (fabsf(scale.x - want_x) < 1e-3f && fabsf(scale.y - want_y) < 1e-3f)
        return;   // already the size we want, the common case

    scale.x = want_x;
    scale.y = want_y;
    // The local matrix and the world matrix are made again from the new scale
    // by the engine's own Update call in ProcessShadow; its UpdateV drops the
    // cached inverse with them.
    uint_at(visual, FRM_FLAGS) =
        (uint_at(visual, FRM_FLAGS) & ~(FRMFLAGS_MAT_VALID | FRMFLAGS_WMAT_VALID)) |
        FRMFLAGS_UPDATE;
    LogOnce("shadow: receiver scaled to %.2f of the caster's box", factor);
}

// Pushes the INI's far limit into the shadow's own visible_range, which the
// engine's Prepare tests before it does any work (I3d_shadow.cpp):
//
//     float r = FOVDistCorrection * visible_range;
//     if ((GetWorldPos() - pCurrentCamera->GetWorldPos()).Square() > r * r)
//         hide;
//
// A smaller value therefore ends the whole shadow before the mod's pass starts,
// and the receiver goes with it: the engine unlinks the visual, which the mod
// already treats as nothing to do. The engine scales the value by the camera's
// field of view through FOVDistCorrection, so it is metres only on a 90 degree
// lens.
void apply_distance(void *shadow) {
    if (!(g_settings.distance > 0.0f))
        return;
    float &limit = float_at(shadow, SHADOW_VISIBLE_RANGE);
    if (limit == g_settings.distance)
        return;
    limit = g_settings.distance;
    LogOnce("shadow: shadows are cut at %.0f m (visible_range)",
            (double)g_settings.distance);
}

// ---- the view test ----------------------------------------------------------

// A margin in metres, in case the camera or the caster moved since the visual's
// world matrix was made: a box this close to a plane still counts as inside.
const float kViewMargin = 0.5f;

// True when the receiver box (the visual's box in its own space, from -1 to 1
// across x and y and 0 to 1 along z, already scaled by its world matrix) lies
// wholly outside one plane of the camera's view. `behind` tells the view
// direction's own plane from the sides. The five planes are world space, their
// unit normals point inside, and a point is in front when normal . p + d >= 0
// (I3d_camera::UpdateV, I3d_camera.h's S_frustum).
bool box_outside_view(const Mat &world, bool *behind) {
    if (!g_camera)
        return false;
    const char *camera = (const char *)*g_camera;
    if (!camera)
        return false;
    if (*(const unsigned char *)(camera + CAMERA_ORTHOGONAL))
        return false;   // the map and other box views have no lens to test
    const char *frustum = camera + CAMERA_FRUSTUMS;
    static const float corners[8][3] = {
        {-1.0f, -1.0f, 0.0f}, {1.0f, -1.0f, 0.0f},
        {-1.0f, 1.0f, 0.0f},  {1.0f, 1.0f, 0.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {-1.0f, 1.0f, 1.0f},  {1.0f, 1.0f, 1.0f}};
    float point[8][3];
    for (int i = 0; i < 8; ++i)
        transform_point(world, *(const Vec *)corners[i], point[i]);
    for (int plane = 0; plane < FRUSTUM_PLANES; ++plane) {
        const Vec &normal = *(const Vec *)(frustum + plane * 12);
        float d = *(const float *)(frustum + FRUSTUM_PLANES * 12 + plane * 4);
        bool all_out = true;
        for (int i = 0; i < 8 && all_out; ++i) {
            float distance = normal.x * point[i][0] + normal.y * point[i][1] +
                             normal.z * point[i][2] + d;
            if (distance >= -kViewMargin)
                all_out = false;   // this corner is in front of the plane
        }
        if (all_out) {
            *behind = plane == 0;
            return true;
        }
    }
    return false;
}

void draw_patches(IDirect3DDevice8 *device, const Mat &light, const Mat &proj,
                  const Patch *patches, int count) {
    device->SetRenderState(D3DRS_ZENABLE, TRUE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPING, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_MATERIAL);
    // The color is the material's (white); the alpha is the material's too, or
    // the texture's for the patches that are alpha tested (below).
    device->SetTexture(0, NULL);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetPixelShader(0);
    // The mask is its silhouette alone: the engine's receiver pass blends with
    // its alpha. Lighting is off, so the diffuse comes from the material.
    D3DMATERIAL8 material;
    memset(&material, 0, sizeof(material));
    material.Diffuse.a = 1.0f;
    device->SetMaterial(&material);

    device->SetTransform(D3DTS_VIEW, (const D3DMATRIX *)&light);
    device->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX *)&proj);

    for (int i = 0; i < count; ++i) {
        const Patch &patch = patches[i];
        if (!patch.vb || !patch.ib || patch.num_faces <= 0)
            continue;
        // A 1-bit alpha test for a material whose alpha is keyed or comes from
        // its texture: a texel under the reference casts nothing. The rest of
        // the caster is drawn without a texture, as before.
        if (patch.texture) {
            device->SetTexture(0, patch.texture);
            device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
            device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
            device->SetRenderState(D3DRS_ALPHAREF, 0x80);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        } else {
            device->SetTexture(0, NULL);
            device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        }
        device->SetVertexShader(patch.fvf);
        device->SetTransform(D3DTS_WORLD, (const D3DMATRIX *)&patch.world);
        device->SetStreamSource(0, patch.vb, patch.stride);
        // D3D8's second argument is the vertex base, the third the index base.
        device->SetIndices(patch.ib, patch.vertex_base);
        device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, patch.num_vertices,
                                     (UINT)patch.index_base, (UINT)patch.num_faces);
    }
}

// The one state block the mask pass captures and applies. It is made for the
// first mask and kept; a device that it was not made for frees it first.
DWORD g_state_block = 0;
IDirect3DDevice8 *g_state_block_device = NULL;

bool acquire_state_block(IDirect3DDevice8 *device, DWORD *block) {
    if (g_state_block && g_state_block_device != device) {
        g_state_block_device->DeleteStateBlock(g_state_block);
        g_state_block = 0;
        g_state_block_device = NULL;
    }
    if (!g_state_block) {
        if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state_block)) ||
            !g_state_block)
            return false;
        g_state_block_device = device;
    }
    *block = g_state_block;
    return true;
}

// A quad over the mask's surface, sampling it bilinearly into the resolve
// target. One pass at the engine texture's size turns the big mask into the
// small, covered texels the engine texture takes; the readback then costs the
// small size, not the mask's.
struct ResolveVertex {
    float x, y, z, rhw;
    float u, v;
};

void resolve_mask(IDirect3DDevice8 *device, const Record &record) {
    float w = (float)record.small_width;
    float h = (float)record.small_height;
    ResolveVertex quad[4] = {
        {-0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f},
        {w - 0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f},
        {-0.5f, h - 0.5f, 0.0f, 1.0f, 0.0f, 1.0f},
        {w - 0.5f, h - 0.5f, 0.0f, 1.0f, 1.0f, 1.0f}};

    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPING, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetTexture(0, record.mask);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    device->SetPixelShader(0);
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetStreamSource(0, NULL, 0);
    device->SetIndices(NULL, 0);
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(ResolveVertex));
}

bool render_mask(IDirect3DDevice8 *device, Record &record,
                 const Patch *patches, int count, const Mat &light,
                 const Mat &proj) {
    // D3D8 keeps a state block as a token, not as an interface. One block is
    // made once and captured again for every mask: a create and a delete for
    // each of the ~10 masks a frame is work for nothing.
    DWORD block;
    bool have_block = acquire_state_block(device, &block);
    if (have_block && FAILED(device->CaptureStateBlock(block))) {
        // A device reset drops the old block's states; make a new one.
        device->DeleteStateBlock(g_state_block);
        g_state_block = 0;
        have_block = acquire_state_block(device, &block) &&
                     SUCCEEDED(device->CaptureStateBlock(block));
    }

    IDirect3DSurface8 *prev_target = NULL;
    IDirect3DSurface8 *prev_depth = NULL;
    device->GetRenderTarget(&prev_target);
    device->GetDepthStencilSurface(&prev_depth);
    D3DVIEWPORT8 prev_viewport;
    memset(&prev_viewport, 0, sizeof(prev_viewport));
    device->GetViewport(&prev_viewport);

    // A mask no bigger than the resolve target needs no resolve at all: it is
    // drawn straight into that target, so the extra render target, viewport and
    // full screen quad are skipped. That is the common case, because the
    // engine's own mask is 64 or 128 texels and the INI often asks for the same.
    bool direct = record.small && record.mask_size == record.small_width &&
                  record.mask_size == record.small_height;
    IDirect3DSurface8 *mask_target = direct ? record.small : record.surface;
    if (FAILED(device->SetRenderTarget(mask_target, record.depth))) {
        LogOnce("shadow: cannot set the mask as the render target");
        if (prev_target)
            prev_target->Release();
        if (prev_depth)
            prev_depth->Release();
        if (have_block)
            device->ApplyStateBlock(block);
        return false;
    }

    D3DVIEWPORT8 viewport;
    memset(&viewport, 0, sizeof(viewport));
    viewport.Width = (DWORD)record.mask_size;
    viewport.Height = (DWORD)record.mask_size;
    viewport.MaxZ = 1.0f;
    device->SetViewport(&viewport);
    device->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x00000000, 1.0f,
                  0);

    // Prepare runs inside the engine's frame; a scene that is already open is
    // used as it is, one that is not is opened and closed here.
    bool opened = SUCCEEDED(device->BeginScene());

    draw_patches(device, light, proj, patches, count);

    // The resolve: the mask is now a texture, drawn into the target-size
    // surface. A NULL depth-stencil is allowed when the target is set alone.
    if (!direct && record.small) {
        if (SUCCEEDED(device->SetRenderTarget(record.small, NULL))) {
            D3DVIEWPORT8 small_viewport;
            memset(&small_viewport, 0, sizeof(small_viewport));
            small_viewport.Width = (DWORD)record.small_width;
            small_viewport.Height = (DWORD)record.small_height;
            small_viewport.MaxZ = 1.0f;
            device->SetViewport(&small_viewport);
            resolve_mask(device, record);
        }
    }

    if (opened)
        device->EndScene();

    device->SetRenderTarget(prev_target, prev_depth);
    device->SetViewport(&prev_viewport);
    if (prev_target)
        prev_target->Release();
    if (prev_depth)
        prev_depth->Release();
    if (have_block)
        device->ApplyStateBlock(block);

    return true;
}

// The bytes one texel of the engine's mask format takes.
unsigned texel_size(unsigned format) {
    switch (format) {
    case D3DFMT_A4R4G4B4:
    case D3DFMT_A1R5G5B5:
        return 2;
    case D3DFMT_A8R8G8B8:
        return 4;
    default:
        return 0;
    }
}

// Writes one texel of the engine's mask format: black with `coverage` in the
// alpha channel, the way the engine's own software rasterizer fills it.
bool write_texel(unsigned char *at, unsigned format, unsigned coverage) {
    switch (format) {
    case D3DFMT_A4R4G4B4: {
        unsigned a = (coverage + 8) >> 4;
        if (a > 15)
            a = 15;
        *(unsigned short *)at = (unsigned short)(a << 12);
        return true;
    }
    case D3DFMT_A1R5G5B5:
        *(unsigned short *)at = (unsigned short)(coverage >= 128 ? 0x8000 : 0);
        return true;
    case D3DFMT_A8R8G8B8:
        *(unsigned *)at = coverage << 24;
        return true;
    default:
        return false;
    }
}

// Copies the resolved mask into the engine's texture, texel for texel. The
// engine's ITexture keeps its pool and format; only its pixels change.
bool upload_mask(IDirect3DDevice8 *device, Record &record,
                 IDirect3DTexture8 *target) {
    if (FAILED(device->CopyRects(record.small, NULL, 0, record.staging, NULL)))
        return false;

    D3DLOCKED_RECT source;
    if (FAILED(record.staging->LockRect(&source, NULL, D3DLOCK_READONLY)))
        return false;

    unsigned bytes = texel_size(record.target_format);
    int width = record.small_width;
    int height = record.small_height;
    if (width > record.target_width)
        width = record.target_width;
    if (height > record.target_height)
        height = record.target_height;

    IDirect3DSurface8 *destination = NULL;
    if (FAILED(target->GetSurfaceLevel(0, &destination)) || !destination) {
        record.staging->UnlockRect();
        return false;
    }
    // The engine's texture is written whole, so a dynamic one can be locked
    // with DISCARD: the driver hands out a fresh area instead of waiting for the
    // draws that still read the old contents. A managed or system texture, or a
    // write of only a part of it, keeps a plain lock.
    DWORD flags = 0;
    if (record.target_dynamic && width == record.target_width &&
        height == record.target_height)
        flags = D3DLOCK_DISCARD;
    D3DLOCKED_RECT pixels;
    if (FAILED(destination->LockRect(&pixels, NULL, flags))) {
        destination->Release();
        record.staging->UnlockRect();
        return false;
    }

    bool ok = true;
    for (int y = 0; y < height && ok && bytes; ++y) {
        const unsigned *line = (const unsigned *)((const unsigned char *)
                                source.pBits + y * source.Pitch);
        unsigned char *row = (unsigned char *)pixels.pBits + y * pixels.Pitch;
        for (int x = 0; x < width; ++x) {
            // The resolve already averaged the mask's texels into this one; its
            // alpha is the coverage. Keep that value (0..255) instead of cutting
            // it to one bit: a gradient edge smooths the mask and makes the
            // shadow less blocky, at no extra cost.
            unsigned coverage = line[x] >> 24;
            if (!write_texel(row + (unsigned)x * bytes,
                             record.target_format, coverage)) {
                ok = false;
                break;
            }
        }
    }

    destination->UnlockRect();
    destination->Release();
    record.staging->UnlockRect();
    return ok;
}

// ---- the profiler ----------------------------------------------------------

// The log's timing: the frame interval, and the mask pass's own share of it.
// It samples the gap between calls to Prepare for a shadow seen already, which
// is one frame, and reports a window of two seconds. With the log off it does
// nothing at all.
struct Profiler {
    bool active;
    LARGE_INTEGER base;
    double base_seconds;    // the QPC's frequency as seconds
    double frame_start;
    const void *seen[16];
    int seen_count;
    int frames;
    double total;           // seconds of the window's frames
    double worst_frame;
    double walk_total, walk_worst;
    double draw_total, draw_worst;
    double upload_total, upload_worst;
    int updates;
    int culled_behind, culled_side;
    long long patches;
};

Profiler g_prof;

const double kReportWindow = 2.0;

void profiler_start() {
    memset(&g_prof, 0, sizeof(g_prof));
    if (!LogEnabled())
        return;
    LARGE_INTEGER frequency;
    if (!QueryPerformanceFrequency(&frequency) || !frequency.QuadPart)
        return;
    QueryPerformanceCounter(&g_prof.base);
    g_prof.base_seconds = 1.0 / (double)frequency.QuadPart;
    g_prof.active = true;
    Logf("profiler: on; a frame is reported every %.0f s", kReportWindow);
}

double profiler_now() {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (double)(counter.QuadPart - g_prof.base.QuadPart) * g_prof.base_seconds;
}

void profiler_reset_window() {
    g_prof.frames = 0;
    g_prof.total = 0.0;
    g_prof.worst_frame = 0.0;
    g_prof.walk_total = g_prof.walk_worst = 0.0;
    g_prof.draw_total = g_prof.draw_worst = 0.0;
    g_prof.upload_total = g_prof.upload_worst = 0.0;
    g_prof.updates = 0;
    g_prof.culled_behind = g_prof.culled_side = 0;
    g_prof.patches = 0;
}

void profiler_report() {
    if (!g_prof.frames)
        return;
    double seconds = g_prof.total;
    double per_frame = g_prof.frames / seconds;
    double span = seconds * 1000.0 / g_prof.frames;
    double cost = (g_prof.walk_total + g_prof.draw_total + g_prof.upload_total) *
                  1000.0 / g_prof.frames;
    Logf("profiler: %.1f fps, %.2f ms a frame (worst %.2f) over %d frames; "
         "the shadow pass took %.3f ms a frame",
         per_frame, span, g_prof.worst_frame * 1000.0, g_prof.frames, cost);
    if (g_prof.updates) {
        double count = (double)g_prof.updates;
        Logf("profiler: %d mask update(s): walk %.3f ms, draw %.3f ms, upload "
             "%.3f ms each (worst %.2f/%.2f/%.2f); %.1f patch(es), %.1f an "
             "update",
             g_prof.updates, g_prof.walk_total * 1000.0 / count,
             g_prof.draw_total * 1000.0 / count,
             g_prof.upload_total * 1000.0 / count,
             g_prof.walk_worst * 1000.0, g_prof.draw_worst * 1000.0,
             g_prof.upload_worst * 1000.0, (double)g_prof.patches,
             (double)g_prof.patches / count);
    } else {
        Logf("profiler: no mask update in the window");
    }
    if (g_prof.culled_behind || g_prof.culled_side)
        Logf("profiler: %d mask update(s) skipped: %d behind the camera, "
             "%d off screen",
             g_prof.culled_behind + g_prof.culled_side,
             g_prof.culled_behind, g_prof.culled_side);
    profiler_reset_window();
}

// One call per shadow and frame. A shadow seen already this frame means the
// previous frame ended there.
void profiler_frame(void *shadow) {
    if (!g_prof.active)
        return;
    double now = profiler_now();
    bool known = false;
    for (int i = 0; i < g_prof.seen_count; ++i) {
        if (g_prof.seen[i] == shadow) {
            known = true;
            break;
        }
    }
    if (known) {
        double delta = now - g_prof.frame_start;
        g_prof.seen_count = 0;
        g_prof.frame_start = now;
        if (delta > 0.0 && delta < 1.0) {
            ++g_prof.frames;
            g_prof.total += delta;
            if (delta > g_prof.worst_frame)
                g_prof.worst_frame = delta;
            if (g_prof.total >= kReportWindow)
                profiler_report();
        }
    } else if (g_prof.seen_count == 0) {
        g_prof.frame_start = now;
    }
    if (g_prof.seen_count < 16)
        g_prof.seen[g_prof.seen_count++] = shadow;
}

void profiler_add(double *total, double *worst, double seconds) {
    if (!g_prof.active)
        return;
    *total += seconds;
    if (seconds > *worst)
        *worst = seconds;
}

void profiler_walk(double seconds, int patches) {
    if (!g_prof.active)
        return;
    profiler_add(&g_prof.walk_total, &g_prof.walk_worst, seconds);
    g_prof.patches += patches;
}

void profiler_draw(double seconds) {
    if (!g_prof.active)
        return;
    profiler_add(&g_prof.draw_total, &g_prof.draw_worst, seconds);
    ++g_prof.updates;
}

void profiler_upload(double seconds) {
    if (!g_prof.active)
        return;
    profiler_add(&g_prof.upload_total, &g_prof.upload_worst, seconds);
}

// A mask the mod did not draw because its receiver is out of the view.
void profiler_culled(bool behind) {
    if (!g_prof.active)
        return;
    if (behind)
        ++g_prof.culled_behind;
    else
        ++g_prof.culled_side;
}

// Picks the mask resolution the INI asked for, within what the card can do.
int resolution_of(void) {
    int size = g_settings.resolution;
    if (size < 32)
        size = 32;
    if (size > 1024)
        size = 1024;
    int power = 32;
    while (power < size)
        power <<= 1;
    return power;
}

void ini_path_of_module(HMODULE module, char *buffer, int size) {
    buffer[0] = '\0';
    if (!module)
        return;
    DWORD length = GetModuleFileNameA(module, buffer, size);
    if (length == 0 || length >= (DWORD)size) {
        buffer[0] = '\0';
        return;
    }
    char *dot = strrchr(buffer, '.');
    char *slash = strrchr(buffer, '\\');
    if (dot && (!slash || dot > slash))
        *dot = '\0';
    strcat(buffer, ".ini");
}

} // namespace

void ShadowInit(HMODULE module) {
    g_settings.enabled = false;
    g_settings.characters = true;
    g_settings.vehicles = true;
    g_settings.resolution = 256;
    g_settings.receiver = 1.5f;
    g_settings.distance = 0.0f;
    g_settings.cull = true;

    char ini[MAX_PATH];
    ini_path_of_module(module, ini, sizeof(ini));
    if (!*ini)
        return;
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES)
        return;   // no file: the vanilla engine, as if the mod were not here

    g_settings.enabled = GetPrivateProfileIntA(kIniSection, "enabled", 0, ini) != 0;
    g_settings.characters =
        GetPrivateProfileIntA(kIniSection, "characters", 1, ini) != 0;
    g_settings.vehicles =
        GetPrivateProfileIntA(kIniSection, "vehicles", 1, ini) != 0;
    g_settings.resolution = GetPrivateProfileIntA(kIniSection, "resolution", 256, ini);
    char text[32];
    GetPrivateProfileStringA(kIniSection, "receiver", "1.5", text, sizeof(text), ini);
    g_settings.receiver = (float)atof(text);
    if (!(g_settings.receiver >= 1.0f))
        g_settings.receiver = 1.0f;
    if (g_settings.receiver > 4.0f)
        g_settings.receiver = 4.0f;
    GetPrivateProfileStringA(kIniSection, "distance", "0", text, sizeof(text),
                             ini);
    g_settings.distance = (float)atof(text);
    if (!(g_settings.distance > 0.0f))
        g_settings.distance = 0.0f;   // the engine's own limit stays
    if (g_settings.distance > 1000.0f)
        g_settings.distance = 1000.0f;
    g_settings.cull = GetPrivateProfileIntA(kIniSection, "cull", 1, ini) != 0;
    g_settings_read = true;
    profiler_start();

    Logf("shadow: settings enabled=%d characters=%d vehicles=%d resolution=%d "
         "receiver=%.2f distance=%.0f cull=%d",
         g_settings.enabled ? 1 : 0, g_settings.characters ? 1 : 0,
         g_settings.vehicles ? 1 : 0, g_settings.resolution,
         g_settings.receiver, (double)g_settings.distance,
         g_settings.cull ? 1 : 0);
}

bool ShadowEnabled() {
    return g_settings_read && g_settings.enabled;
}

void ShadowSetDevice(IDirect3DDevice8 **device) {
    g_device = device;
}

void ShadowSetCamera(void **camera) {
    g_camera = camera;
}

void ShadowAfterPrepare(void *shadow) {
    if (!g_settings.enabled || !shadow || !g_device)
        return;
    IDirect3DDevice8 *device = *g_device;
    if (!device)
        return;

    profiler_frame(shadow);
    apply_distance(shadow);

    void *parent = ptr_at(shadow, FRM_PARENT);
    if (!parent) {
        set_receiver_scale(shadow, 1.0f);
        return;
    }

    // Prepare has taken a visual out of the scene (too far, no caster, no
    // light) by unlinking it. Its mask then reaches no receiver, so the whole
    // pass would be work for pixels nobody draws.
    void *visual = ptr_at(shadow, SHADOW_VISUAL);
    if (visual && !ptr_at(visual, FRM_PARENT)) {
        void *texture_here = ptr_at(shadow, SHADOW_TEXTURE);
        restore_enlarged(find_record(shadow), texture_here);
        set_receiver_scale(shadow, 1.0f);
        return;
    }

    // No texture this frame: the engine has no light to cast the shadow, so the
    // mod has nothing to fill either, and the receiver goes back to its own size.
    void *texture = ptr_at(shadow, SHADOW_TEXTURE);
    IDirect3DTexture8 *target = texture
        ? (IDirect3DTexture8 *)ptr_at(texture, ITEXTURE_D3D)
        : NULL;
    if (!target) {
        set_receiver_scale(shadow, 1.0f);
        return;
    }

    D3DSURFACE_DESC desc;
    if (FAILED(target->GetLevelDesc(0, &desc)))
        return;
    if (desc.Format != D3DFMT_A4R4G4B4 && desc.Format != D3DFMT_A1R5G5B5 &&
        desc.Format != D3DFMT_A8R8G8B8) {
        LogOnce("shadow: engine mask format %lu is not one the mod knows",
                (unsigned long)desc.Format);
        return;
    }

    int size = resolution_of();
    if (size < 32)
        size = 32;
    Record *record = find_record(shadow);
    bool same_target = record && record->attempted && record->target == target &&
                       (unsigned)record->target_width == desc.Width &&
                       (unsigned)record->target_height == desc.Height &&
                       record->target_format == (unsigned)desc.Format &&
                       record->mask_size == size;
    // The engine may have replaced its texture (SetTextureSize, or a reload);
    // if so, the mod's enlarged texture is gone and the flags must be dropped,
    // or a stale pointer is used.
    if (record && record->enlarged && record->target != target) {
        record->enlarged = false;
        record->engine_target = NULL;
    }
    // The mask only changes when the engine re-rasterized its own: on a still
    // caster Prepare leaves the flag clear and there is nothing to do.
    bool changed = (uint_at(shadow, SHADOW_FLAGS) & SHDF_TEXTURE_CHANGED) != 0;
    // A still caster costs nothing, but its receiver keeps the size the mod
    // gave it: the engine only resets it when the light or the caster moves.
    if (same_target && record->written && !changed) {
        set_receiver_scale(shadow, g_settings.receiver);
        return;
    }

    // The mask only reaches the ground the receiver covers, and that receiver
    // is a box the engine's light placed and the mod scaled. A box wholly
    // behind the camera or outside the sides of its view draws no pixel, so the
    // mask it samples is never read: the engine's own mask (made by
    // RenderTexture just now) can stay, and the draw, the resolve and the
    // readback are saved. The visual has been placed at least once once a mask
    // was written, so a shadow that never had a box of ours is drawn first and
    // judged on the frame after.
    if (g_settings.cull && record && record->written && visual) {
        bool behind = false;
        if (box_outside_view(mat_at(visual, FRM_WORLD_MATRIX), &behind)) {
            profiler_culled(behind);
            // The mod is not drawing this frame, so hand the engine's own
            // texture back: otherwise the enlarged one keeps a partial mask
            // (the engine drew into it at the engine's size, not the mod's).
            restore_enlarged(record, texture);
            // The receiver keeps the size the mask in place was drawn for.
            set_receiver_scale(shadow, g_settings.receiver);
            return;
        }
    }

    double start = profiler_now();
    Patch patches[MAX_PATCHES];
    int count = 0;
    int nodes = 0;
    Mat base = world_of(parent);
    collect(parent, base, patches, count, nodes);
    (void)nodes;
    profiler_walk(profiler_now() - start, count);
    if (!count) {
        // The mask stays the engine's, so the receiver must stay the engine's.
        // If a larger texture was installed earlier, hand the engine's own back,
        // so the proxy mask the engine drew is not replaced by a stale one.
        restore_enlarged(find_record(shadow), texture);
        set_receiver_scale(shadow, 1.0f);
        return;
    }
    LogOnce("shadow: %d patch(es) in the mask", count);

    // The game's shadow quality sets the engine texture's size, and even the
    // highest setting here is 64. The mod can draw its mask at the INI's
    // resolution, but the sampled grid stays at the engine texture's size, so
    // the shadow stays blocky. Replace the engine's texture with a managed one
    // of the requested size: managed textures are lockable (the engine's
    // software rasterizer and the mod both lock them), and the receiver pass
    // samples by normalized coordinates, so a larger texture only sharpens the
    // grid. Done only once per shadow, only when the mask is actually drawn.
    if (!record)
        record = free_record(shadow);
    if (!record->enlarged && size > (int)desc.Width) {
        int desired = size;
        if (desired > 512)
            desired = 512;
        IDirect3DTexture8 *new_tex = NULL;
        if (SUCCEEDED(device->CreateTexture((UINT)desired, (UINT)desired, 1, 0,
                                           desc.Format, D3DPOOL_MANAGED,
                                           &new_tex)) &&
            new_tex) {
            record->engine_target = target;
            ptr_at(texture, ITEXTURE_D3D) = new_tex;
            target = new_tex;
            if (SUCCEEDED(target->GetLevelDesc(0, &desc))) {
                record->enlarged = true;
                record->target = target;
                LogOnce("shadow: engine mask enlarged to %lux%lu", \
                        (unsigned long)desc.Width, (unsigned long)desc.Height);
            } else {
                // Restore on failure.
                ptr_at(texture, ITEXTURE_D3D) = record->engine_target;
                new_tex->Release();
                target = record->engine_target;
                record->engine_target = NULL;
            }
        }
    }

    if (!same_target) {
        if (!record)
            record = free_record(shadow);
        if (!create_targets(device, shadow, *record, size, (int)desc.Width,
                            (int)desc.Height, (unsigned)desc.Format)) {
            restore_enlarged(record, texture);
            set_receiver_scale(shadow, 1.0f);
            return;
        }
    }
    record->target = target;
    record->target_width = (int)desc.Width;
    record->target_height = (int)desc.Height;
    record->target_format = desc.Format;
    record->target_dynamic = (desc.Usage & D3DUSAGE_DYNAMIC) != 0;
    LogOnce("shadow: engine mask %lux%lu format %lu pool %lu usage %lx",
            (unsigned long)desc.Width, (unsigned long)desc.Height,
            (unsigned long)desc.Format, (unsigned long)desc.Pool,
            (unsigned long)desc.Usage);

    Mat light = mat_at(shadow, SHADOW_LIGHT_MATRIX);
    // The engine turns a point into the light's space with S_vector::RotateByMatrix,
    // which reads the three axes only. The position row must not move the mask.
    light.m[3][0] = light.m[3][1] = light.m[3][2] = 0.0f;
    Mat proj;
    projection_of(shadow, g_settings.receiver, proj);
    if (proj.m[0][0] == 0.0f) {
        // The engine's box is empty: no mask of ours can cover it.
        restore_enlarged(record, texture);
        set_receiver_scale(shadow, 1.0f);
        return;
    }

    start = profiler_now();
    bool drawn = render_mask(device, *record, patches, count, light, proj);
    profiler_draw(profiler_now() - start);
    if (!drawn) {
        record->written = false;
        restore_enlarged(record, texture);
        set_receiver_scale(shadow, 1.0f);
        return;
    }

    start = profiler_now();
    bool uploaded = upload_mask(device, *record, target);
    profiler_upload(profiler_now() - start);
    if (!uploaded) {
        record->written = false;
        restore_enlarged(record, texture);
        // The engine's own mask is what the receiver will sample now.
        set_receiver_scale(shadow, 1.0f);
        LogOnce("shadow: cannot write the mask into the engine's texture");
        return;
    }
    record->written = true;
    // The mask now spans the larger box, so the receiver grows with it.
    set_receiver_scale(shadow, g_settings.receiver);
}

void ShadowShutdown() {
    // The state block goes with the device it was made for, unapplied.
    g_state_block = 0;
    g_state_block_device = NULL;
    // At DLL_PROCESS_DETACH the engine has usually destroyed its D3D device
    // already, and a Release on one of its surfaces then faults inside d3d8.dll.
    // The process is ending, so the surfaces are dropped, not released: the
    // system frees them with the process.
    for (int i = 0; i < MAX_RECORDS; ++i) {
        g_records[i].shadow = NULL;
        g_records[i].target = NULL;
        g_records[i].engine_target = NULL;
        g_records[i].enlarged = false;
        g_records[i].mask = NULL;
        g_records[i].surface = NULL;
        g_records[i].depth = NULL;
        g_records[i].small = NULL;
        g_records[i].staging = NULL;
        g_records[i].attempted = false;
        g_records[i].written = false;
    }
    g_device = NULL;
}

} // namespace m4w
