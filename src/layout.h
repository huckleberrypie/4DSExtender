// LS3DF 1.2 object layout, mirrored from mafia-re (Marvisak/mafia-re).
//
// The mod is compiled on its own, not as part of the engine, so it cannot
// include ls3df/I3D/I3D.h: those classes are the engine's build, with vtables
// and inline members the retail DLL does not export. What the mod needs is only
// the memory layout, and mafia-re documents every field's offset in its
// comments. Those offsets are repeated here, next to the member they belong to
// (ls3df/I3D/I3D.h, ls3df/I3D/render/VBManager.h).
//
// Everything below is LS3DF 1.2 (ENGINE_VERSION 395). The mod refuses to hook
// any other engine version; see asi.cpp.

#pragma once

#include <windows.h>

namespace m4w {
namespace layout {

// I3D_FRAME_TYPE (ls3df/I3D/I3D.h)
enum FrameType {
    FRAME_NULL = 0,
    FRAME_VISUAL = 1,
    FRAME_LIGHT = 2,
    FRAME_CAMERA = 3,
    FRAME_SOUND = 4,
    FRAME_SECTOR = 5,
    FRAME_DUMMY = 6,
    FRAME_TARGET = 7,
    FRAME_USER = 8,
    FRAME_MODEL = 9,
    FRAME_JOINT = 10,
    FRAME_VOLUME = 11,
    FRAME_OCCLUDER = 12,
    FRAME_SCENE = 13,
    FRAME_AREA = 14,
    FRAME_SHADOW = 15,
    FRAME_LANDSCAPE = 16,
    FRAME_EMITOR = 17
};

// I3D_frame::m_FrmFlags
enum {
    FRMFLAGS_MAT_VALID = 0x10,
    FRMFLAGS_ROT_VALID = 0x4,
    FRMFLAGS_QUAT_VALID = 0x8,
    FRMFLAGS_WMAT_VALID = 0x20,
    FRMFLAGS_UPDATE = 0x40000000
};

// I3D_joint::joint_flags
enum {
    JOINTF_JMAT_VALID = 0x10
};

// I3D_visual::vis_flags
enum {
    VISF_PROXY = 0x10000
};

// An S_matrix is a D3DMATRIX: four rows, the first three the axes and the
// last the position, so a point is a row vector times the matrix.
struct Mat {
    float m[4][4];
};

struct Vec {
    float x, y, z;
};

// I3D_vertex (0x20 bytes): the source mesh's vertex.
struct MeshVertex {
    Vec pos;
    Vec normal;
    float u, v;
};

// S_clip_sm_vertex (0x18 bytes): where UpdateLodVertices leaves the skinned
// vertex the renderer and the lighting read.
struct SkinVertex {
    Vec pos;
    Vec normal;
};

// ---- I3D_frame (0x140 bytes) -------------------------------------------
enum {
    FRM_WORLD_MATRIX = 0x10,   // m_Matrix, made by UpdateWMatrix
    FRM_LOCAL_MATRIX = 0x50,
    FRM_SCALE = 0x90,
    FRM_ROT = 0x9c,           // S_quat: float s, then S_vector v
    FRM_FLAGS = 0xac,
    FRM_TYPE = 0x110,
    FRM_PARENT = 0x120,
    FRM_CHILD = 0x124,
    FRM_SIBLING = 0x12c        // m_pPrev is 0x128
};

// ---- I3D_joint (0x20c bytes) -------------------------------------------
enum {
    JOINT_MATRIX = 0x1c4,     // the joint's local matrices up to the single mesh
    JOINT_FLAGS = 0x204
};

// ---- I3D_object / I3D_singlemesh ---------------------------------------
enum {
    OBJECT_MESH = 0x1e0,
    OBJECT_LODS = 0x1e4,      // lod *lods[10]
    OBJECT_CUR_LOD = 0x20c,
    SMESH_NUM_JOINTS = 0x21c,
    SMESH_JOINTS = 0x220      // I3D_joint **joints
};

// ---- SMeshLod -----------------------------------------------------------
enum {
    SMESHLOD_DEF = 0x30,
    SMESHLOD_VB_SKIN = 0x34,      // COMPLETE_VB_STRUCT
    SMESHLOD_VB_SKIN_BASE = 0x3c  // SMESHLOD_VB_SKIN + COMPLETE_VB_STRUCT::base (0x08)
};

// ---- I3D_mesh_object / I3D_mesh_level -----------------------------------
enum {
    MESH_NUM_LODS = 0x08,
    MESH_LEVELS = 0x0c,       // I3D_mesh_level *levels[10]
    LEVEL_NUM_VERTICES = 0x08,
    LEVEL_VB = 0x0c,          // COMPLETE_VB_STRUCT
    LEVEL_VB_BASE = 0x14      // LEVEL_VB + COMPLETE_VB_STRUCT::base (0x08)
};

// ---- C_VBuffer (1.2 is the 0x4c-byte one) ------------------------------
enum {
    VB_DATA = 0x00,           // the locked buffer, NULL if unlocked
    VB_STRIDE = 0x18          // the size of one vertex
};

// ---- SM_INFO (0x68 bytes) / SMeshDef (0x28 bytes) ----------------------
enum {
    INFO_SIZE = 0x68,
    INFO_NUM_VERTS = 0x40,    // the vertices the joint moves alone
    INFO_M_VERTNUM = 0x44,    // the vertices after them, blended
    INFO_BLEND_JOINT = 0x48,
    INFO_WEIGHTS = 0x64,

    DEF_NUM_JOINTS = 0x04,
    DEF_INFO = 0x08,
    DEF_NUM_RIGID = 0x0c
};

enum {
    MAX_JOINTS = 64,          // I3D_singlemesh's DBuild limit
    MAX_LODS = 10
};

// ---- I3D_shadow (0x214 bytes; I3d_shadow.cpp, I3D.h) -------------------
enum {
    SHADOW_ORTHOGONAL = 0x140,
    SHADOW_DEF = 0x144,
    SHADOW_VERTS_W = 0x14c,        // the parts in world space
    SHADOW_NUM_VERTS = 0x154,
    SHADOW_FACES = 0x158,
    SHADOW_NUM_FACES = 0x15c,
    SHADOW_TEXTURE = 0x160,        // ITexture *
    SHADOW_BBOX = 0x164,           // in the light's space, min then max
    SHADOW_SCENE = 0x188,
    SHADOW_SECTOR = 0x18c,
    SHADOW_FRAMES = 0x190,
    SHADOW_NUM_FRAMES = 0x194,
    SHADOW_VISUAL = 0x198,
    SHADOW_SIZE_X = 0x19c,
    SHADOW_SIZE_Y = 0x1a0,
    SHADOW_RANGE = 0x1a4,          // how far it reaches beyond the box
    SHADOW_LIGHT_DIR = 0x1a8,
    SHADOW_LIGHT_MATRIX = 0x1b4,   // from world space into the light's
    SHADOW_LOCK = 0x1f4,
    SHADOW_OPACITY = 0x1f8,
    SHADOW_MAX_TEXTURE_DISTANCE = 0x1fc,
    SHADOW_VISIBLE_RANGE = 0x200,   // metres from the camera, times FOVDistCorrection (100)
    SHADOW_FLAGS = 0x208,          // SHDF_*
    SHADOW_REVERSE_FACTOR = 0x210
};

#define SHDF_TEXTURE_CHANGED 0x1
#define SHDF_DIR_CHANGED 0x2
#define SHDF_VERTS_CHANGED 0x4

// ---- I3D_visual / I3D_object / mesh -----------------------------------
enum {
    VISUAL_TYPE = 0x1d4,
    VISUAL_FLAGS = 0x1d8,
    VISUAL_TYPE_OBJECT = 0x5f4a424f,       // 'OBJ_'
    VISUAL_TYPE_LIT_OBJECT = 0x50414d4c,   // 'LMAP'
    VISUAL_TYPE_SINGLEMESH = 0x4d474e53,   // 'SNGM'
    VISUAL_TYPE_SINGLEMORPH = 0x524d4d53   // 'SMMR'
};

// ---- I3D_mesh_level (0x44 bytes; I3d_mesh.cpp) --------------------------
enum {
    MESHLEVEL_NUM_FGROUPS = 0x18,
    MESHLEVEL_FGROUPS = 0x1c
};

// ---- I3D_material (0x40 bytes; I3d_material.cpp) ------------------------
enum {
    MATERIAL_FLAGS = 0x08,     // MATF_*
    MATERIAL_TEXTURE = 0x0c,   // ITexture *
    MATERIAL_ALPHA = 0x38
};

// I3D_material::flags, the ones the mask's alpha test reads
enum {
    MATF_TEXTURE = 0x40000,      // the texture is used
    MATF_CKEY_ALPHA = 0x20000000, // colour-keyed alpha, tested against a reference
    MATF_TXT_ALPHA = 0x40000000   // the texture's own alpha
};

// ---- I3D_face_group (0x1c bytes; I3d_mesh.cpp) --------------------------
enum {
    FGROUP_MATERIAL = 0x04,    // I3D_material *
    FGROUP_NUM_FACES = 0x08,
    FGROUP_NEXT = 0x0c,
    FGROUP_IB = 0x10,         // COMPLETE_IB_STRUCT: buffer, ib, base
    FGROUP_IB_BUFFER = 0x14,  // the IDirect3DIndexBuffer8
    FGROUP_IB_BASE = 0x18
};

// ---- ITexture (0x4c bytes; ITexture.cpp) --------------------------------
enum {
    ITEXTURE_D3D = 0x08       // IDirect3DTexture8 *
};

// The engine's IDirect3DDevice8 global (IGraph.cpp, GLOBAL: LS3DF 0x101c597c)
enum {
    IGRAPH_DEVICE_RVA = 0x101c597c - 0x10000000
};

// The camera the frame is rendered with (render.cpp, GLOBAL: LS3DF 0x101c4cf8),
// set by I3D_driver::Render before any shadow's Prepare
enum {
    CURRENT_CAMERA_RVA = 0x101c4cf8 - 0x10000000
};

// ---- I3D_camera (0x4f4 bytes; I3d_camera.h) -----------------------------
enum {
    CAMERA_FOV = 0x140,
    CAMERA_NEAR = 0x144,
    CAMERA_FAR = 0x148,
    CAMERA_ASPECT = 0x158,
    CAMERA_ORTHOGONAL = 0x15c,     // a bool: no lens, a box instead
    CAMERA_VIEW = 0x164,
    CAMERA_FRUSTUMS = 0x404,       // S_frustum[3], 0x50 bytes each
    FRUSTUM_SIZE = 0x50,
    FRUSTUM_PLANES = 5
};

// ---- anonymous field access --------------------------------------------
inline Mat &mat_at(void *p, unsigned offset) {
    return *reinterpret_cast<Mat *>(static_cast<char *>(p) + offset);
}

inline float &float_at(void *p, unsigned offset) {
    return *reinterpret_cast<float *>(static_cast<char *>(p) + offset);
}

inline unsigned &uint_at(void *p, unsigned offset) {
    return *reinterpret_cast<unsigned *>(static_cast<char *>(p) + offset);
}

inline int &int_at(void *p, unsigned offset) {
    return *reinterpret_cast<int *>(static_cast<char *>(p) + offset);
}

inline void *&ptr_at(void *p, unsigned offset) {
    return *reinterpret_cast<void **>(static_cast<char *>(p) + offset);
}

// A row vector carried through a matrix, the way TransformVertices does it
// (ls3df/I3D/render/T_l.cpp).
inline void transform_point(const Mat &m, const Vec &p, float out[3]) {
    out[0] = p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0];
    out[1] = p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1];
    out[2] = p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2] + m.m[3][2];
}

inline void transform_direction(const Mat &m, const Vec &n, float out[3]) {
    out[0] = n.x * m.m[0][0] + n.y * m.m[1][0] + n.z * m.m[2][0];
    out[1] = n.x * m.m[0][1] + n.y * m.m[1][1] + n.z * m.m[2][1];
    out[2] = n.x * m.m[0][2] + n.y * m.m[1][2] + n.z * m.m[2][2];
}

} // namespace layout
} // namespace m4w
