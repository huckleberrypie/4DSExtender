#include "skin.h"
#include "layout.h"
#include "ext4.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

namespace m4w {
namespace {

// The extension's promise: four weights per vertex, the retail owner plus up
// to three more. The addon writes the strongest first, so dropping the rest is
// dropping the least significant.
const int kMaxExtras = 3;
const int kMaxRegistered = 128;
const unsigned kVisFlags = 0x1d8;   // I3D_visual::vis_flags
const float kWeightTolerance = 0.01f;

struct VertexSkin {
    unsigned char extras;
    unsigned char group[kMaxExtras];    // 1-based, as the block stores them
    float weight[kMaxExtras];
    unsigned char owner;                // 0-based joint, the retail owner
    unsigned char blended;              // 1 when the retail run is a blended one
    float owner_weight;
};

struct LodSkin {
    void *def;
    int num_vertices;
    int num_joints;
    int num_rigid;
    unsigned signature;
    VertexSkin *verts;
};

LodSkin g_skins[kMaxRegistered];
int g_skin_count = 0;
int g_skin_next = 0;

const char **g_image_file_name = NULL;

using namespace layout;

// ---- the engine's matrix arithmetic ----------------------------------------

float absf(float value) {
    return (float)fabs((double)value);
}

// S_matrix::SetRot3 (ls3df/I3D/I3d_math.cpp): a rotation from S_quat, whose
// s is the cosine of half the angle and whose v is the axis times the sine.
void set_rot3(Mat &m, float s, float x, float y, float z) {
    if (absf(s) >= 0.999999f) {
        m.m[0][0] = 1.0f; m.m[0][1] = 0.0f; m.m[0][2] = 0.0f;
        m.m[1][0] = 0.0f; m.m[1][1] = 1.0f; m.m[1][2] = 0.0f;
        m.m[2][0] = 0.0f; m.m[2][1] = 0.0f; m.m[2][2] = 1.0f;
        return;
    }
    float x2 = x + x, y2 = y + y, z2 = z + z;
    float xx = x * x2, xy = x * y2, xz = x * z2;
    float yy = y * y2, yz = y * z2, zz = z * z2;
    float wx = s * x2, wy = s * y2, wz = s * z2;
    m.m[0][0] = 1.0f - (yy + zz);
    m.m[0][1] = xy - wz;
    m.m[0][2] = xz + wy;
    m.m[1][0] = xy + wz;
    m.m[1][1] = 1.0f - (xx + zz);
    m.m[1][2] = yz - wx;
    m.m[2][0] = xz - wy;
    m.m[2][1] = yz + wx;
    m.m[2][2] = 1.0f - (xx + yy);
}

void scale_rows(Mat &m, const Vec &scale) {
    for (int c = 0; c < 3; ++c) {
        m.m[0][c] *= scale.x;
        m.m[1][c] *= scale.y;
        m.m[2][c] *= scale.z;
    }
}

// S_matrix::Make: a * b, affine, so the last column is zero and the last
// element one.
Mat mat_mul(const Mat &a, const Mat &b) {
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

// S_matrix::SetRot(const S_matrix &): each axis back to unit length, no
// position.
Mat rotation_of(const Mat &m) {
    Mat r;
    for (int c = 0; c < 3; ++c) {
        float x = m.m[0][c], y = m.m[1][c], z = m.m[2][c];
        float square = x * x + y * y + z * z;
        if (absf(square - 1.0f) > 0.001f && square > 0.0f) {
            float f = 1.0f / (float)sqrt((double)square);
            x *= f; y *= f; z *= f;
        }
        r.m[0][c] = x;
        r.m[1][c] = y;
        r.m[2][c] = z;
        r.m[3][c] = 0.0f;
    }
    r.m[0][3] = r.m[1][3] = r.m[2][3] = 0.0f;
    r.m[3][0] = r.m[3][1] = r.m[3][2] = 0.0f;
    r.m[3][3] = 1.0f;
    return r;
}

// I3D_frame::UpdateMatrix: the local matrix, made from the rotation and the
// scale when it is not up to date. It writes flags in the engine; here the
// result is returned and the frame is left alone.
Mat local_matrix(void *frame) {
    Mat m = mat_at(frame, FRM_LOCAL_MATRIX);
    unsigned flags = uint_at(frame, FRM_FLAGS);
    if (!(flags & FRMFLAGS_MAT_VALID)) {
        float *rot = (float *)((char *)frame + FRM_ROT);
        set_rot3(m, rot[0], rot[1], rot[2], rot[3]);
        scale_rows(m, *(Vec *)((char *)frame + FRM_SCALE));
    } else if (!(flags & FRMFLAGS_ROT_VALID)) {
        // The engine also rebuilds the rotation from the matrix here; the
        // matrix itself is only scaled.
        scale_rows(m, *(Vec *)((char *)frame + FRM_SCALE));
    }
    return m;
}

// I3D_joint::GetJointMatrix: the joint's local matrix times its parents' up to
// the single mesh's own frame. The cached matrices are reused exactly as the
// engine reuses them; nothing is written back.
Mat joint_matrix(void *joint) {
    if (uint_at(joint, JOINT_FLAGS) & JOINTF_JMAT_VALID)
        return mat_at(joint, JOINT_MATRIX);

    Mat result = local_matrix(joint);
    void *frame = ptr_at(joint, FRM_PARENT);
    while (frame) {
        int type = int_at(frame, FRM_TYPE);
        if (type == FRAME_VISUAL || type == FRAME_SECTOR || type == FRAME_MODEL)
            break;
        if (type == FRAME_JOINT &&
            (uint_at(frame, JOINT_FLAGS) & JOINTF_JMAT_VALID)) {
            result = mat_mul(result, mat_at(frame, JOINT_MATRIX));
            break;
        }
        result = mat_mul(result, local_matrix(frame));
        frame = ptr_at(frame, FRM_PARENT);
    }
    return result;
}

// ---- the registry -----------------------------------------------------------

unsigned signature_of(void *def, int *num_joints, int *num_rigid, int *total) {
    int joints = int_at(def, DEF_NUM_JOINTS);
    int rigid = int_at(def, DEF_NUM_RIGID);
    char *info = (char *)ptr_at(def, DEF_INFO);
    unsigned hash = 2166136261u;
    int sum = rigid;
    if (joints < 0 || joints > MAX_JOINTS || !info) {
        *num_joints = 0;
        *num_rigid = 0;
        *total = 0;
        return 0;
    }
    for (int j = 0; j < joints; ++j) {
        char *entry = info + (size_t)j * INFO_SIZE;
        int plain = int_at(entry, INFO_NUM_VERTS);
        int blended = int_at(entry, INFO_M_VERTNUM);
        int blend = int_at(entry, INFO_BLEND_JOINT);
        sum += plain + blended;
        hash = (hash ^ (unsigned)plain) * 16777619u;
        hash = (hash ^ (unsigned)blended) * 16777619u;
        hash = (hash ^ (unsigned)blend) * 16777619u;
    }
    *num_joints = joints;
    *num_rigid = rigid;
    *total = sum;
    return hash;
}

LodSkin *find_skin(void *def, int num_vertices) {
    for (int i = 0; i < kMaxRegistered; ++i) {
        LodSkin &skin = g_skins[i];
        if (skin.def != def)
            continue;
        int joints, rigid, total;
        unsigned signature = signature_of(def, &joints, &rigid, &total);
        if (skin.num_vertices != num_vertices || skin.signature != signature) {
            // The address now holds another mesh's def: forget this entry
            // rather than skin with weights that are not its own.
            Logf("skin: def %p changed under us, dropping its extended skin", def);
            free(skin.verts);
            memset(&skin, 0, sizeof(skin));
            return NULL;
        }
        return &skin;
    }
    return NULL;
}

bool attach_lod(void *def, const ExtLod &block, const char *path, int lod_index) {
    int joints = 0, rigid = 0, total = 0;
    unsigned signature = signature_of(def, &joints, &rigid, &total);
    if (!signature || joints <= 0) {
        Logf("skin: %s lod %d: bad SMeshDef", path, lod_index);
        return false;
    }
    if ((unsigned)total != block.vertex_count) {
        Logf("skin: %s lod %d: block lists %u vertices, the retail block %d",
             path, lod_index, block.vertex_count, total);
        return false;
    }

    VertexSkin *verts = (VertexSkin *)calloc((size_t)total, sizeof(VertexSkin));
    if (!verts) {
        Logf("skin: out of memory for %d vertices", total);
        return false;
    }

    char *info = (char *)ptr_at(def, DEF_INFO);
    int vertex = 0;
    for (int j = 0; j < joints; ++j) {
        char *entry = info + (size_t)j * INFO_SIZE;
        int plain = int_at(entry, INFO_NUM_VERTS);
        int blended = int_at(entry, INFO_M_VERTNUM);
        float *weights = (float *)ptr_at(entry, INFO_WEIGHTS);
        for (int k = 0; k < plain; ++k) {
            verts[vertex].owner = (unsigned char)j;
            verts[vertex].owner_weight = 1.0f;
            ++vertex;
        }
        if (blended && !weights) {
            Logf("skin: %s lod %d: joint %d has no weights", path, lod_index, j);
            free(verts);
            return false;
        }
        for (int k = 0; k < blended; ++k) {
            verts[vertex].owner = (unsigned char)j;
            verts[vertex].owner_weight = weights[k];
            verts[vertex].blended = 1;
            ++vertex;
        }
    }

    int dropped = 0, bad = 0;
    for (int v = 0; v < total; ++v) {
        const ExtRow &row = block.rows[v];
        if (row.total > kMaxExtras)
            ++dropped;
        int count = row.count < kMaxExtras ? row.count : kMaxExtras;
        for (int i = 0; i < count; ++i) {
            int group = row.influences[i].group;
            if (group < 1 || group > joints || row.influences[i].weight <= 0.0f) {
                ++bad;
                count = 0;
                break;
            }
            verts[v].group[i] = (unsigned char)(group - 1);
            verts[v].weight[i] = row.influences[i].weight;
        }
        verts[v].extras = (unsigned char)count;
    }
    if (dropped)
        Logf("skin: %s lod %d: %d vertex/vertices carried more than %d extra "
             "influences; the weakest were dropped", path, lod_index, dropped,
             kMaxExtras);
    if (bad)
        Logf("skin: %s lod %d: %d vertex/vertices named a joint the lod does "
             "not have", path, lod_index, bad);

    LodSkin *slot = NULL;
    for (int i = 0; i < kMaxRegistered; ++i) {
        if (g_skins[i].def == def) {
            slot = &g_skins[i];
            free(slot->verts);
            break;
        }
    }
    if (!slot) {
        if (g_skin_count < kMaxRegistered) {
            slot = &g_skins[g_skin_count++];
        } else {
            slot = &g_skins[g_skin_next];
            g_skin_next = (g_skin_next + 1) % kMaxRegistered;
            free(slot->verts);
        }
    }
    slot->def = def;
    slot->num_vertices = total;
    slot->num_joints = joints;
    slot->num_rigid = rigid;
    slot->signature = signature;
    slot->verts = verts;
    return true;
}

} // namespace

void SkinInstall(const char **image_file_name) {
    g_image_file_name = image_file_name;
}

void SkinAttach(void *singlemesh) {
    if (!singlemesh || !g_image_file_name)
        return;
    const char *path = *g_image_file_name;
    if (!path || !*path)
        return;

    void *mesh = ptr_at(singlemesh, OBJECT_MESH);
    if (!mesh)
        return;
    int lod_count = int_at(mesh, MESH_NUM_LODS);
    if (lod_count <= 0 || lod_count > MAX_LODS)
        return;

    unsigned int vertex_counts[MAX_LODS];
    for (int i = 0; i < lod_count; ++i) {
        void *level = ptr_at(mesh, MESH_LEVELS + (unsigned)i * 4);
        vertex_counts[i] = level ? (unsigned)int_at(level, LEVEL_NUM_VERTICES) : 0;
    }

    const ExtFile *file = ExtLoad(path);
    if (!file)
        return;
    const ExtFrame *frame = ExtMatch(file, vertex_counts, lod_count);
    if (!frame) {
        LogOnce("skin: %s: no extended frame matches this mesh", path);
        return;
    }

    int attached = 0;
    for (int i = 0; i < frame->lod_count; ++i) {
        if (frame->lods[i].vertex_count == 0)
            continue;
        void *lod = ptr_at(singlemesh, OBJECT_LODS + (unsigned)i * 4);
        if (!lod)
            continue;
        void *def = ptr_at(lod, SMESHLOD_DEF);
        if (!def)
            continue;
        if (attach_lod(def, frame->lods[i], path, i))
            ++attached;
    }
    Logf("skin: %s: frame %u, %d lod(s) extended", path,
         (unsigned)frame->index, attached);
}

void SkinAfterUpdate(void *singlemesh, int lod_index) {
    if (!singlemesh || lod_index < 0 || lod_index >= MAX_LODS)
        return;
    if (uint_at(singlemesh, kVisFlags) & VISF_PROXY)
        return;

    void *mesh = ptr_at(singlemesh, OBJECT_MESH);
    if (!mesh)
        return;
    void *level = ptr_at(mesh, MESH_LEVELS + (unsigned)lod_index * 4);
    void *lod = ptr_at(singlemesh, OBJECT_LODS + (unsigned)lod_index * 4);
    if (!level || !lod)
        return;
    void *def = ptr_at(lod, SMESHLOD_DEF);
    if (!def)
        return;

    int num_vertices = int_at(level, LEVEL_NUM_VERTICES);
    if (num_vertices <= 0)
        return;
    LodSkin *skin = find_skin(def, num_vertices);
    if (!skin)
        return;

    void *source_buffer = ptr_at(level, LEVEL_VB);
    void *target_buffer = ptr_at(lod, SMESHLOD_VB_SKIN);
    if (!source_buffer || !target_buffer)
        return;
    unsigned char *source = (unsigned char *)ptr_at(source_buffer, VB_DATA);
    unsigned char *target = (unsigned char *)ptr_at(target_buffer, VB_DATA);
    if (!source || !target)
        return;
    unsigned source_stride = uint_at(source_buffer, VB_STRIDE);
    unsigned target_stride = uint_at(target_buffer, VB_STRIDE);
    if (source_stride < sizeof(MeshVertex) || target_stride < sizeof(SkinVertex))
        return;
    int source_base = int_at(level, LEVEL_VB_BASE);
    int target_base = int_at(lod, SMESHLOD_VB_SKIN_BASE);
    if (source_base < 0 || target_base < 0)
        return;
    source += (size_t)source_stride * source_base;
    target += (size_t)target_stride * target_base;

    void **joints = (void **)ptr_at(singlemesh, SMESH_JOINTS);
    int num_joints = int_at(singlemesh, SMESH_NUM_JOINTS);
    if (!joints || num_joints <= 0 || num_joints > MAX_JOINTS)
        return;
    char *info = (char *)ptr_at(def, DEF_INFO);
    if (!info)
        return;

    // The blocks' first vertices, so a log reader can tell a correct run from
    // one that skinned the wrong vertices.
    LogOnce("skin: skinning lod %d: %d vertices, source base %d stride %u, "
            "target base %d stride %u", lod_index, num_vertices, source_base,
            source_stride, target_base, target_stride);

    Mat matrices[MAX_JOINTS];
    Mat rotations[MAX_JOINTS];
    unsigned char ready[MAX_JOINTS];
    memset(ready, 0, sizeof(ready));

    int rigid_extended = 0, off_balance = 0;
    for (int v = 0; v < num_vertices; ++v) {
        const VertexSkin &entry = skin->verts[v];
        if (!entry.extras)
            continue;
        if (!entry.blended) {
            ++rigid_extended;
            continue;
        }
        if (entry.owner >= num_joints)
            continue;

        int groups[1 + kMaxExtras];
        float weights[1 + kMaxExtras];
        int count = 0;
        groups[count] = entry.owner;
        weights[count] = entry.owner_weight;
        ++count;
        for (int i = 0; i < entry.extras; ++i) {
            int group = entry.group[i];
            if (group < 0 || group >= num_joints)
                continue;
            groups[count] = group;
            weights[count] = entry.weight[i];
            ++count;
        }

        const MeshVertex *src =
            (const MeshVertex *)(source + (size_t)source_stride * v);
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        float nx = 0.0f, ny = 0.0f, nz = 0.0f;
        float sum = 0.0f;
        for (int i = 0; i < count; ++i) {
            int group = groups[i];
            if (!ready[group]) {
                Mat joint = joint_matrix(joints[group]);
                matrices[group] = mat_mul(mat_at(info + (size_t)group * INFO_SIZE, 0), joint);
                rotations[group] = rotation_of(matrices[group]);
                ready[group] = 1;
            }
            float t[3];
            transform_point(matrices[group], src->pos, t);
            px += weights[i] * t[0];
            py += weights[i] * t[1];
            pz += weights[i] * t[2];
            transform_direction(rotations[group], src->normal, t);
            nx += weights[i] * t[0];
            ny += weights[i] * t[1];
            nz += weights[i] * t[2];
            sum += weights[i];
        }
        if (absf(sum - 1.0f) > kWeightTolerance) {
            ++off_balance;
            LogOnce("skin: influences sum to %.4f, not 1 (joints weigh what the "
                    "painting gave them)", sum);
        }

        SkinVertex *dst =
            (SkinVertex *)(target + (size_t)target_stride * v);
        dst->pos.x = px;
        dst->pos.y = py;
        dst->pos.z = pz;
        dst->normal.x = nx;
        dst->normal.y = ny;
        dst->normal.z = nz;
    }

    if (rigid_extended)
        LogOnce("skin: %d extended vertices sit in a retail fully-weighted run; "
                "they keep the retail joint", rigid_extended);
    if (off_balance)
        LogOnce("skin: %d extended vertices had weights that do not sum to 1",
                off_balance);
}

void SkinShutdown() {
    for (int i = 0; i < kMaxRegistered; ++i) {
        free(g_skins[i].verts);
        memset(&g_skins[i], 0, sizeof(g_skins[i]));
    }
    g_skin_count = 0;
    g_skin_next = 0;
}

} // namespace m4w
