// SPDX-License-Identifier: GPL-3.0-or-later
#include "studio/xc2_model_studio.h"
#include "studio/xc2_actor_rig.h"

#include <volk.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "nxrt/gfx.h"
#include "nxrt/services.h"
#include "nxrt/log.h"
#include "nxrt/overlay_canvas.h"
#include "nxrt/play.h"
#include "ontos.h"
#include "studio/studio_shaders.inc"
#include "ui/xc2_studio_viewport_logic.h"
#include "xc2_nav_mesh.h"

// intel_tex_2 (transitive dev-encoder via xc3_model -> image_dds) ships a prebuilt /MD C++ object
// (ispc_texcomp_astc.o) for unused ASTC encoding. Ontos never encodes textures, so build_lib.ps1 strips
// those dead ASTC encoder objects and these unreachable C stubs satisfy lld-link under /MT.
extern "C" {
void pack_block_c() {}
int get_programCount() { return 0; }
void astc_rank_ispc() {}
void astc_encode_ispc() {}
}

namespace xc2::studio {
namespace {

constexpr const char* kTag = "xc2.studio";
constexpr uint32_t kViewportW = 1280;
constexpr uint32_t kViewportH = 720;
constexpr uint32_t kShadowDim = 1024;
constexpr uint32_t kPortraitDim = 160;
constexpr uint32_t kPortraitAtlasCols = 16;
constexpr uint32_t kPortraitAtlasRows = 16;
constexpr uint32_t kPortraitAtlasSlots = kPortraitAtlasCols * kPortraitAtlasRows; // 256 LRU tiles in ONE ImGui descriptor
constexpr uint32_t kPortraitAtlasDim = kPortraitDim * kPortraitAtlasCols;         // 2560x2560 RGBA8 (~25 MiB VRAM)
constexpr uint32_t kPortraitUploadsPerFrame = 4;
constexpr VkDeviceSize kPortraitByteSize = static_cast<VkDeviceSize>(kPortraitDim) * kPortraitDim * 4u;
constexpr uint32_t kUboSlots = 3;
constexpr uint32_t kUboStride = 512; // >= max(sizeof(StudioUbo)=304, minUniformBufferOffsetAlignment)
constexpr size_t kMaxResidentModels = 4;
constexpr float kPi = 3.14159265358979323846f;

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot3(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross3(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 norm3(Vec3 v) {
    const float l = std::sqrt(dot3(v, v));
    return l > 1e-6f ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0.f, 1.f, 0.f};
}

using Mat4 = std::array<float, 16>;

Mat4 mat4_identity() {
    return {1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1};
}

Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            r[c * 4 + row] =
                a[0 * 4 + row] * b[c * 4 + 0] +
                a[1 * 4 + row] * b[c * 4 + 1] +
                a[2 * 4 + row] * b[c * 4 + 2] +
                a[3 * 4 + row] * b[c * 4 + 3];
        }
    }
    return r;
}

Vec3 mat4_transform_point(const Mat4& m, Vec3 p) {
    return {
        m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
        m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
        m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14],
    };
}

Mat4 mat4_look_at(Vec3 eye, Vec3 center, Vec3 up) {
    const Vec3 f = norm3(center - eye);
    const Vec3 s = norm3(cross3(f, up));
    const Vec3 u = cross3(s, f);
    Mat4 m = mat4_identity();
    m[0] = s.x;  m[4] = s.y;  m[8]  = s.z;  m[12] = -dot3(s, eye);
    m[1] = u.x;  m[5] = u.y;  m[9]  = u.z;  m[13] = -dot3(u, eye);
    m[2] = -f.x; m[6] = -f.y; m[10] = -f.z; m[14] = dot3(f, eye);
    return m;
}

// Right-handed Vulkan perspective projection (depth [0, 1], Y-flipped for Vulkan framebuffer coords).
Mat4 mat4_perspective_vk(float fovy_rad, float aspect, float znear, float zfar) {
    const float f = 1.0f / std::tan(fovy_rad * 0.5f);
    Mat4 m{};
    m[0] = f / std::max(0.25f, aspect);
    m[5] = -f;
    m[10] = zfar / (znear - zfar);
    m[11] = -1.0f;
    m[14] = (zfar * znear) / (znear - zfar);
    return m;
}

// Symmetric right-handed Vulkan orthographic projection (depth [0, 1], Y-flipped for Vulkan coords).
Mat4 mat4_ortho_vk(float half_extent, float znear, float zfar) {
    const float inv_r = 1.0f / std::max(0.05f, half_extent);
    const float inv_d = 1.0f / std::max(0.01f, zfar - znear);
    Mat4 m{};
    m[0] = inv_r;
    m[5] = -inv_r;
    m[10] = -inv_d;
    m[14] = -znear * inv_d;
    m[15] = 1.0f;
    return m;
}

struct Quat {
    float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};

struct Trs {
    Vec3 t{};
    Quat q{};
    Vec3 s{1.f, 1.f, 1.f};
};

Quat quat_norm(Quat q) {
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-6f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{0.f, 0.f, 0.f, 1.f};
}

Quat quat_slerp_shortest(Quat a, Quat b, float w) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0.f) {
        d = -d;
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    if (d > 0.9995f) {
        return quat_norm({
            a.x + (b.x - a.x) * w,
            a.y + (b.y - a.y) * w,
            a.z + (b.z - a.z) * w,
            a.w + (b.w - a.w) * w,
        });
    }
    const float theta = std::acos(std::clamp(d, -1.f, 1.f));
    const float s = std::sin(theta);
    if (s < 1e-6f) return a;
    const float wa = std::sin((1.f - w) * theta) / s;
    const float wb = std::sin(w * theta) / s;
    return quat_norm({
        a.x * wa + b.x * wb,
        a.y * wa + b.y * wb,
        a.z * wa + b.z * wb,
        a.w * wa + b.w * wb,
    });
}

Mat4 mat4_inverse_affine(const Mat4& m) {
    const float a00 = m[0], a10 = m[1], a20 = m[2];
    const float a01 = m[4], a11 = m[5], a21 = m[6];
    const float a02 = m[8], a12 = m[9], a22 = m[10];
    const float c00 = a11 * a22 - a12 * a21;
    const float c01 = a12 * a20 - a10 * a22;
    const float c02 = a10 * a21 - a11 * a20;
    const float det = a00 * c00 + a01 * c01 + a02 * c02;
    if (std::fabs(det) < 1e-10f || !std::isfinite(det)) return mat4_identity();
    const float inv_d = 1.0f / det;
    const float i00 = c00 * inv_d;
    const float i01 = (a02 * a21 - a01 * a22) * inv_d;
    const float i02 = (a01 * a12 - a02 * a11) * inv_d;
    const float i10 = c01 * inv_d;
    const float i11 = (a00 * a22 - a02 * a20) * inv_d;
    const float i12 = (a02 * a10 - a00 * a12) * inv_d;
    const float i20 = c02 * inv_d;
    const float i21 = (a01 * a20 - a00 * a21) * inv_d;
    const float i22 = (a00 * a11 - a01 * a10) * inv_d;
    const float tx = m[12], ty = m[13], tz = m[14];
    Mat4 r = mat4_identity();
    r[0] = i00; r[1] = i10; r[2]  = i20;
    r[4] = i01; r[5] = i11; r[6]  = i21;
    r[8] = i02; r[9] = i12; r[10] = i22;
    r[12] = -(i00 * tx + i01 * ty + i02 * tz);
    r[13] = -(i10 * tx + i11 * ty + i12 * tz);
    r[14] = -(i20 * tx + i21 * ty + i22 * tz);
    return r;
}

Trs mat4_to_trs(const Mat4& m) {
    Trs out{};
    out.t = {m[12], m[13], m[14]};
    Vec3 c0{m[0], m[1], m[2]};
    Vec3 c1{m[4], m[5], m[6]};
    Vec3 c2{m[8], m[9], m[10]};
    float sx = std::sqrt(dot3(c0, c0));
    float sy = std::sqrt(dot3(c1, c1));
    float sz = std::sqrt(dot3(c2, c2));
    if (sx < 1e-6f || sy < 1e-6f || sz < 1e-6f) {
        out.s = {sx, sy, sz};
        return out;
    }
    Vec3 r0 = c0 * (1.f / sx);
    Vec3 r1 = c1 * (1.f / sy);
    Vec3 r2 = c2 * (1.f / sz);
    if (dot3(cross3(r0, r1), r2) < 0.f) {
        sz = -sz;
        r2 = r2 * -1.f;
    }
    out.s = {sx, sy, sz};
    // Shepperd's method: columns r0, r1, r2 -> R(row,col): m00=r0.x, m10=r0.y, m20=r0.z, ...
    const float m00 = r0.x, m01 = r1.x, m02 = r2.x;
    const float m10 = r0.y, m11 = r1.y, m12 = r2.y;
    const float m20 = r0.z, m21 = r1.z, m22 = r2.z;
    const float tr = m00 + m11 + m22;
    Quat q{};
    if (tr > 0.f) {
        const float S = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(m21 - m12) / S, (m02 - m20) / S, (m10 - m01) / S, 0.25f * S};
    } else if (m00 > m11 && m00 > m22) {
        const float S = std::sqrt(std::max(1e-8f, 1.0f + m00 - m11 - m22)) * 2.0f;
        q = {0.25f * S, (m01 + m10) / S, (m02 + m20) / S, (m21 - m12) / S};
    } else if (m11 > m22) {
        const float S = std::sqrt(std::max(1e-8f, 1.0f + m11 - m00 - m22)) * 2.0f;
        q = {(m01 + m10) / S, 0.25f * S, (m12 + m21) / S, (m02 - m20) / S};
    } else {
        const float S = std::sqrt(std::max(1e-8f, 1.0f + m22 - m00 - m11)) * 2.0f;
        q = {(m02 + m20) / S, (m12 + m21) / S, 0.25f * S, (m10 - m01) / S};
    }
    out.q = quat_norm(q);
    return out;
}

Mat4 trs_to_mat4(const Trs& tr) {
    const Quat q = quat_norm(tr.q);
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat4 m = mat4_identity();
    m[0]  = (1.f - 2.f * (yy + zz)) * tr.s.x;
    m[1]  = (2.f * (xy + wz))       * tr.s.x;
    m[2]  = (2.f * (xz - wy))       * tr.s.x;
    m[4]  = (2.f * (xy - wz))       * tr.s.y;
    m[5]  = (1.f - 2.f * (xx + zz)) * tr.s.y;
    m[6]  = (2.f * (yz + wx))       * tr.s.y;
    m[8]  = (2.f * (xz + wy))       * tr.s.z;
    m[9]  = (2.f * (yz - wx))       * tr.s.z;
    m[10] = (1.f - 2.f * (xx + yy)) * tr.s.z;
    m[12] = tr.t.x;
    m[13] = tr.t.y;
    m[14] = tr.t.z;
    return m;
}

Trs trs_blend(const Trs& a, const Trs& b, float w) {
    return {
        a.t + (b.t - a.t) * w,
        quat_slerp_shortest(a.q, b.q, w),
        a.s + (b.s - a.s) * w,
    };
}

// Implicit critically-damped 2nd-order spring (unconditionally stable for any dt).
void damp_spring_1d(float& x, float& v, float target, float omega, float dt) {
    const float f = 1.0f + 2.0f * dt * omega;
    const float oo = omega * omega;
    const float hoo = dt * oo;
    const float hhoo = dt * hoo;
    const float det_inv = 1.0f / (f + hhoo);
    const float next_x = (f * x + dt * v + hhoo * target) * det_inv;
    const float next_v = (v + hoo * (target - x)) * det_inv;
    x = next_x;
    v = next_v;
}

float smoothstep01(float u) {
    u = std::clamp(u, 0.f, 1.f);
    return u * u * (3.f - 2.f * u);
}

float smootherstep01(float u) {
    u = std::clamp(u, 0.f, 1.f);
    return u * u * u * (u * (u * 6.f - 15.f) + 10.f);
}

struct StudioUbo {
    float view_proj[16];
    float light_vp[16];
    float cam_pos[4];
    float key_dir[4];
    float fill_dir[4];
    float rim_dir[4];
    float shadow_info[4]; // x=enabled, y=inv_res, z=normal_bias, w=depth_bias
    float key_color[4];   // rgb=key tint, w=env_spec_boost
    float fill_color[4];  // rgb=fill tint, w=shadow_floor_bias
    float rim_color[4];   // rgb=rim tint, w=0
    float amb_ground[4];  // rgb=hemi ground ambient, w=0
    float amb_sky[4];     // rgb=hemi sky ambient, w=0
    float theme_info[4];  // x=theme_id(0..3), y=time_sec, z=cam_yaw, w=cam_pitch
};
static_assert(sizeof(StudioUbo) == 304);

struct StudioPush {
    float model_xform[16];
    float mat_params[4];   // x=alpha_ref, y=has_normal, z=has_alpha_test, w=alpha_blend
    float base_color[4];   // rgb=tint, a=translucent_alpha
    float pbr_params[4];   // x=orm_mode, y=has_emissive, z=emissive_is_mask, w=emissive_boost
    float style_params[4]; // x=mat_class (0=def,1=skin,2=hair,3=eye,4=cloth), y=is_character, z=0, w=0
};
static_assert(sizeof(StudioPush) == 128);

struct StagePush {
    float center_rad[4];    // xyz = world center on floor, w = stage radius
    float shadow_params[4]; // x = footprint_rx, y = footprint_rz, z = pulse, w = shadow_strength
    float foot_offset[4];   // xy = live foot XZ offset from stage center, z = foot height, w = 0
};
static_assert(sizeof(StagePush) == 48);

VkFormat to_vk_format(OntosPixelFormat fmt) {
    switch (fmt) {
    case ONTOS_FMT_RGBA8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case ONTOS_FMT_BC1_UNORM:   return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case ONTOS_FMT_BC3_UNORM:   return VK_FORMAT_BC3_UNORM_BLOCK;
    case ONTOS_FMT_BC4_UNORM:   return VK_FORMAT_BC4_UNORM_BLOCK;
    case ONTOS_FMT_BC5_UNORM:   return VK_FORMAT_BC5_UNORM_BLOCK;
    case ONTOS_FMT_BC7_UNORM:   return VK_FORMAT_BC7_UNORM_BLOCK;
    default:                    return VK_FORMAT_UNDEFINED;
    }
}

void img_barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect,
                 VkImageLayout from, VkImageLayout to,
                 VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                 VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &di);
}

// Computes an orthonormal back-sheath transform anchored to JU_spB / JU_head when EX_back is absent
// (e.g. Blades like bl000101 / bl140101). In wp010101's folded `idle` clip, the blade lies along local Z
// (length ~1.05 m) and its flat side normal is local Y (thickness +/-0.03 m), so we align local Y to
// character `back` and angle local Z diagonally across the upper back behind the cape.
Mat4 compute_sheath_fallback_xform(const std::vector<float>& model_mats,
                                   int32_t spine_idx, int32_t head_idx, bool mirror_left = false) {
    if (spine_idx < 0 || static_cast<size_t>(spine_idx + 1) * 16u > model_mats.size())
        return mat4_identity();
    const float* sp = model_mats.data() + static_cast<size_t>(spine_idx) * 16u;
    const Vec3 p_sp{sp[12], sp[13], sp[14]};
    Vec3 up{0.f, 1.f, 0.f};
    if (head_idx >= 0 && static_cast<size_t>(head_idx + 1) * 16u <= model_mats.size()) {
        const float* hd = model_mats.data() + static_cast<size_t>(head_idx) * 16u;
        const Vec3 p_hd{hd[12], hd[13], hd[14]};
        const Vec3 d = p_hd - p_sp;
        if (dot3(d, d) > 1e-4f) up = norm3(d);
    }
    const Vec3 ref_right{1.f, 0.f, 0.f};
    const Vec3 fwd = norm3(cross3(ref_right, up));
    const Vec3 right = norm3(cross3(up, fwd));
    const Vec3 back = fwd * -1.0f;

    // Centered behind upper spine/cape; dual weapons form a clean symmetric X-cross on the back.
    const float back_off = mirror_left ? 0.25f : 0.22f;
    const Vec3 origin = p_sp + back * back_off + up * 0.04f;
    const Vec3 axis_y = back;
    const float r_sign = mirror_left ? -0.60f : 0.60f;
    const Vec3 axis_z = norm3(right * r_sign - up * 0.80f);
    const Vec3 axis_x = norm3(cross3(axis_y, axis_z));
    const Vec3 axis_z_ortho = norm3(cross3(axis_x, axis_y));

    Mat4 m = mat4_identity();
    m[0] = axis_x.x;       m[1] = axis_x.y;       m[2] = axis_x.z;
    m[4] = axis_y.x;       m[5] = axis_y.y;       m[6] = axis_y.z;
    m[8] = axis_z_ortho.x; m[9] = axis_z_ortho.y; m[10] = axis_z_ortho.z;
    m[12] = origin.x;      m[13] = origin.y;      m[14] = origin.z;
    return m;
}

// Decoded CPU payload produced on the background worker thread.
struct DecodedPart {
    OntosAsset* asset = nullptr;
    OntosAssetInfo info{};
    OntosFacialInfo facial_info{};
    std::vector<float> skin_mats;
    std::vector<float> model_mats;
    int32_t initial_clip = -1;
    uint64_t vis_mask = ~0ull;
    ~DecodedPart() {
        if (asset) ontos_free(asset);
    }
    DecodedPart() = default;
    DecodedPart(const DecodedPart&) = delete;
    DecodedPart& operator=(const DecodedPart&) = delete;
};

struct DecodedAttach {
    std::unique_ptr<DecodedPart> part;
    Mat4 xform = mat4_identity();
    int32_t bone_idx = -1;
    int32_t ref_spine_idx = -1;
    int32_t sheath_head_idx = -1;
    bool use_sheath_fallback = false;
    bool mirror_sheath = false;
    bool fixed_xform = false; // true for dual_standalone_pair secondary weapon
};

struct DecodedBundle {
    std::string key;
    uint64_t req_gen = 0;
    std::unique_ptr<DecodedPart> main_part;
    Mat4 main_xform = mat4_identity();
    std::array<DecodedAttach, 2> attaches;
    bool lock_weapon_drawn_pose = false;
    bool hover_on_stage = false;
    bool is_character = false;
    Vec3 bounds_min{};
    Vec3 bounds_max{};
    Vec3 head_pos{};
    bool has_head = false;
    int32_t head_bone_idx = -1;
    Vec3 rest_head_pos{};
    int32_t track_bone_idx = -1;
    Vec3 rest_track_pos{};
    bool ok = false;
};

struct FacialIds {
    // Eyelid morphs
    int32_t mabu_close_l = -1, mabu_close_r = -1;
    int32_t mabu_half_l = -1, mabu_half_r = -1;
    int32_t mabu_nirami = -1, mabu_over = -1, mabu_mabusi = -1, mabu_smile = -1;
    // Eyebrow morphs
    int32_t mayu_joy_l = -1, mayu_joy_r = -1;
    int32_t mayu_angry_l = -1, mayu_angry_r = -1;
    int32_t mayu_angryb_l = -1, mayu_angryb_r = -1;
    int32_t mayu_sad_l = -1, mayu_sad_r = -1;
    int32_t mayu_fear_l = -1, mayu_fear_r = -1;
    int32_t mayu_hi_l = -1, mayu_hi_r = -1;
    int32_t mayu_low_l = -1, mayu_low_r = -1;
    int32_t mayu_in_l = -1, mayu_in_r = -1;
    // Mouth morphs
    int32_t mouth_smile = -1, mouth_smileb = -1, mouth_smilec = -1;
    int32_t mouth_shout = -1, ex_mouth_shouta = -1;
    int32_t mouth_o = -1, mouth_shock = -1, mouth_open = -1, mouth_talk = -1;
    int32_t mouth_oko_l = -1, mouth_oko_r = -1;
    int32_t mouth_niyari_l = -1, mouth_niyari_r = -1;
    // Key FC_* facial bones (eye micro-saccades + fallback bone-only expression polish)
    int32_t fc_eye_l = -1, fc_eye_r = -1;
    int32_t fc_jaw = -1;
    int32_t fc_dim_l = -1, fc_dim_r = -1;
    int32_t fc_bwa_l = -1, fc_bwa_r = -1;
};

struct FacialState {
    uint32_t rng = 0x9E3779B9u;
    float blink_timer = 2.8f;      // seconds until next blink starts
    float blink_phase = -1.f;      // <0 = open; >=0 = active blink progress in seconds
    bool blink_double = false;     // natural quick double-blink queued
    float gaze_timer = 1.8f;       // seconds until next subtle eye saccade
    float gaze_yaw = 0.f;
    float gaze_pitch = 0.f;
    float gaze_goal_yaw = 0.f;
    float gaze_goal_pitch = 0.f;
    float breathe_phase = 0.f;     // gentle alive micro-expression breathing modulation
    float transition_rem = 0.f;    // allows smooth expression blend even when body animation is paused
    float w_close = 0.f;           // smoothed official eye_close overlay weight
    float w_battle = 0.f;          // smoothed official eye_battle overlay weight
    float w_lip = 0.f;             // smoothed official lip_talk overlay weight
    float w_surprise = 0.f;        // smoothed official surprise overlay weight
    float lip_time = 0.f;          // sample timestamp in lip_talk clip
    float bone_smile = 0.f;        // subtle FC_dim/FC_bw gentle lift for bone-only characters
    std::vector<float> cur_morphs;
    std::vector<float> prev_applied_morphs;
    bool morphs_initialized = false;
    int32_t last_raw_clip = -1;
    float last_local_time = 0.f;

    float next_rand01() {
        uint32_t x = rng ? rng : 0x6D2B79F5u;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rng = x;
        return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    }
};

struct GpuPart {
    OntosAsset* asset = nullptr;
    OntosFacialInfo facial_info{};
    FacialIds facial_ids{};
    nxrt::gfx::Buffer vbo;
    VkDeviceSize vbo_stride = 0; // 0 = single static VBO; >0 = kUboSlots ring VBO for live morph targets
    std::vector<OntosVertex> morphed_verts;
    std::array<bool, kUboSlots> slot_morphs_dirty = {false, false, false};
    nxrt::gfx::Buffer ibo;
    nxrt::gfx::Buffer bone_ssbo;
    uint32_t bone_count = 0;
    VkDeviceSize bone_stride = 256;
    std::vector<int32_t> bone_parents;
    std::vector<Mat4> bone_inv_binds;
    std::vector<uint32_t> bone_topo;
    std::vector<float> base_body_skin_mats;
    std::vector<float> base_body_model_mats;
    std::vector<float> cur_skin_mats;
    std::vector<float> cur_model_mats;
    std::array<bool, kUboSlots> slot_bones_dirty = {false, false, false};
    int32_t initial_clip = -1;
    std::vector<nxrt::gfx::Image> textures;
    std::vector<VkDescriptorSet> mat_sets;
    struct MatMeta {
        float base_color[4] = {1.f, 1.f, 1.f, 1.f};
        float alpha_test_ref = 0.35f;
        bool has_normal = false;
        uint8_t orm_mode = 0; // 0 = none, 1 = 3-ch SPM/PRM (R=Metal,G=Gloss,B=AO), 2 = 1-ch *_MTL, 3 = 1-ch *_SPC
        uint8_t mat_class = 0; // 0 = default/weapon/monster, 1 = skin/face, 2 = hair, 3 = eye, 4 = cloth
        bool is_character = false;
        bool has_emissive = false;
        bool emissive_is_mask = false;
        bool has_alpha_test = false;
        uint8_t alpha_blend = 0;  // 0 = opaque, 1 = alpha blend, 2 = additive
        bool double_sided = false;
        bool is_outline = false;
    };
    std::vector<MatMeta> materials;
    std::vector<OntosSubmesh> submeshes;
    uint64_t vis_mask = ~0ull;
    uint32_t vert_count = 0;
    uint32_t clip_count = 0;
};

// A logical playable animation entry: either 1 standalone clip or a chained 2..3-stage SAR1 sequence (_00->_01->_02).
struct AnimEntry {
    std::string display_name;
    std::vector<int32_t> segments;
    std::vector<float> seg_durations;
    float total_duration = 0.f;
    bool loop = true;
};

struct AttachClipMatch {
    int32_t clip_idx = -1;
    float duration = 0.f;
    bool loop = true;
};

struct GpuAttach {
    bool active = false;
    GpuPart part;
    Mat4 xform = mat4_identity();
    int32_t bone_idx = -1;
    int32_t ref_spine_idx = -1;
    int32_t sheath_head_idx = -1;
    bool use_sheath_fallback = false;
    bool mirror_sheath = false;
    bool fixed_xform = false;
    bool hidden_pose = false;
    float duration = 0.f;
    uint32_t synced_clip_count = 0;
    std::vector<AttachClipMatch> clip_map;  // O(1) indexed by main_part raw_clip
};

struct GpuBundle {
    std::string key;
    uint64_t last_use = 0;
    GpuPart main_part;
    Mat4 main_xform = mat4_identity();
    std::array<GpuAttach, 2> attaches;
    bool lock_weapon_drawn_pose = false;
    bool hover_on_stage = false;
    float hover_phase = 0.f;
    float hover_drop = 0.f;
    Vec3 bounds_min{};
    Vec3 bounds_max{};
    Vec3 head_pos{};
    bool has_head = false;
    int32_t head_bone_idx = -1;
    Vec3 rest_head_pos{};
    int32_t track_bone_idx = -1;
    Vec3 rest_track_pos{};
    bool is_rigged_actor = false;
    bool has_facial = false;
    FacialState facial{};
    Vec3 live_raw_delta{};
    Vec3 live_root_shift{};
    Vec3 live_world_delta{};
    Vec3 clip_strike_xz{};
    float clip_max_y = 0.f;
    std::vector<Trs> blend_from_local;
    float blend_elapsed = 0.f;
    float blend_duration = 0.f;
    bool blend_active() const {
        return blend_duration > 0.f && blend_elapsed < blend_duration && !blend_from_local.empty();
    }
    bool portrait_captured = false;
    std::vector<AnimEntry> entries;
    std::array<std::vector<int32_t>, 5> cat_entries; // indices into `entries`
    uint8_t avail_cats = 0;
    int32_t active_entry = -1;
    int8_t active_cat = -1;
    int32_t rest_return_entry = -1; // btidle (battle return after one-shot Art/Special/Hit)
    int32_t idle_base_entry = -1;   // base standing idle (or btidle when drawn-locked)
    std::vector<int32_t> idle_fidget_entries; // official uniqueA/B/C living-character idles
    bool living_idle_mode = false;
    uint32_t idle_loop_count = 0;
    size_t next_fidget_idx = 0;
    uint8_t active_stage = 0;
    float clip_time = 0.f;
    bool anim_playing = false;
};

inline std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

inline std::string strip_clip_name(const char* raw) {
    if (!raw || !raw[0]) return {};
    std::string s(raw);
    const auto dot = s.find('.');
    if (dot != std::string::npos) s.resize(dot);
    const auto us = s.find('_');
    if (us != std::string::npos && us + 1 < s.size()) {
        s = s.substr(us + 1);
    }
    // Strip optional hand prefix on weapon clips (e.g. "r_bl001001_arts_00_00" -> "bl001001_arts_00_00").
    if (s.size() > 2 && (s[0] == 'r' || s[0] == 'l' || s[0] == 'R' || s[0] == 'L') && s[1] == '_') {
        s = s.substr(2);
    }
    // Strip secondary pc/bl/en owner prefix on weapon clips (e.g. "pc000101_btidle" -> "btidle").
    if (s.size() > 9 &&
        (s.rfind("pc", 0) == 0 || s.rfind("bl", 0) == 0 || s.rfind("en", 0) == 0) &&
        s[8] == '_') {
        s = s.substr(9);
    }
    // Strip 2-digit weapon-type prefix on Driver/Blade combat clips (e.g. "01_btidle" -> "btidle", "01_arts_00_00" -> "arts_00_00").
    if (s.size() > 3 && s[0] >= '0' && s[0] <= '9' && s[1] >= '0' && s[1] <= '9' && s[2] == '_') {
        s = s.substr(3);
    }
    return s;
}

inline bool is_noise_or_placeholder_clip(const std::string& lo) {
    if (lo.empty() || lo == "fall") return true;
    static constexpr const char* kNoise[] = {
        "test", "skinline", "lip_", "eye_", "brow_", "slope", "chair", "table",
        "camp", "water", "swim", "climb", "inculde", "talk", "lure", "access",
        "send_", "uplanding", "downlanding", "jumproll", "falldead", "field_",
    };
    for (const char* kw : kNoise) {
        if (lo.find(kw) != std::string::npos) return true;
    }
    return false;
}

// Parses trailing "_00" / "_01" / "_02" stage suffix from multi-stage SAR1 clips.
// Excludes "weaponchange_00/02" so weaponchange_02 stays directly addressable as Drawn stance.
inline bool parse_stage_suffix(const std::string& sh, std::string& out_stem, int& out_stage) {
    if (sh.size() <= 3) return false;
    const size_t n = sh.size();
    if (sh[n - 3] != '_' || sh[n - 2] != '0') return false;
    const char d = sh[n - 1];
    if (d < '0' || d > '2') return false;
    const std::string stem = sh.substr(0, n - 3);
    const std::string lo = to_lower_ascii(stem);
    if (lo == "weaponchange" || lo == "change") return false;
    // Do NOT split "arts_00" itself when there is no third stage number (e.g. "arts_00" has stem "arts").
    // Real XC2 multi-stage names are "arts_00_00..02", "01_arts_00_00..02", "specialA_00..02",
    // "01_deathblow_00_00..02", "down_00..01".
    if (lo == "arts" || lo == "01_arts" || lo == "deathblow" || lo == "01_deathblow") return false;
    out_stem = stem;
    out_stage = d - '0';
    return true;
}

int8_t infer_entry_category(const GpuBundle& gb, int32_t entry_idx) {
    if (entry_idx < 0) return -1;
    for (int c = 0; c < 5; ++c) {
        const auto& v = gb.cat_entries[static_cast<size_t>(c)];
        if (std::find(v.begin(), v.end(), entry_idx) != v.end()) {
            return static_cast<int8_t>(c);
        }
    }
    return -1;
}

void classify_bundle_clips(GpuBundle& gb) {
    gb.entries.clear();
    for (auto& v : gb.cat_entries) v.clear();
    gb.avail_cats = 0;
    gb.active_entry = -1;
    gb.active_cat = -1;
    gb.rest_return_entry = -1;
    gb.idle_base_entry = -1;
    gb.idle_fidget_entries.clear();
    gb.living_idle_mode = false;
    gb.idle_loop_count = 0;
    gb.next_fidget_idx = 0;
    gb.active_stage = 0;
    if (!gb.main_part.asset || !gb.main_part.clip_count) return;

    struct RawClip {
        int32_t raw_idx;
        std::string sh;
        std::string lo;
        float dur;
    };
    std::vector<RawClip> raws;
    raws.reserve(gb.main_part.clip_count);
    for (uint32_t i = 0; i < gb.main_part.clip_count; ++i) {
        const float dur = ontos_clip_duration(gb.main_part.asset, i);
        if (dur <= 0.001f) continue;
        std::string sh = strip_clip_name(ontos_clip_name(gb.main_part.asset, i));
        if (sh.empty()) sh = "clip_" + std::to_string(i);
        std::string lo = to_lower_ascii(sh);
        if (is_noise_or_placeholder_clip(lo)) continue;
        // In Drawn Vanguard mode (bl000109.mot), exclude empty-handed field `idle` so the sword never clips.
        if (gb.lock_weapon_drawn_pose && (lo == "idle" || lo == "fld_idle" || lo == "wait")) continue;
        raws.push_back({static_cast<int32_t>(i), std::move(sh), std::move(lo), dur});
    }

    // Group SAR1 _00/_01/_02 segments sharing the same action stem.
    struct StageGroup {
        std::string display_stem;
        std::map<int, RawClip> by_stage;
    };
    std::map<std::string, StageGroup> groups;
    std::vector<RawClip> singles;
    for (const auto& rc : raws) {
        std::string stem;
        int stage = 0;
        if (parse_stage_suffix(rc.sh, stem, stage)) {
            const std::string key = to_lower_ascii(stem);
            auto& g = groups[key];
            if (g.display_stem.empty()) g.display_stem = stem;
            if (!g.by_stage.contains(stage)) g.by_stage.emplace(stage, rc);
        } else {
            singles.push_back(rc);
        }
    }

    auto make_loop_flag = [](const std::string& lo) -> bool {
        return lo == "idle" || lo == "fld_idle" || lo == "wait" || lo == "btidle" || lo == "bt_idle" ||
               lo == "btwait" || lo == "max" || lo == "walk" || lo == "run" ||
               lo.find("move") != std::string::npos || lo.find("turn") != std::string::npos;
    };

    // Emit grouped multi-stage entries (or singleton if only 1 stage existed).
    for (auto& [k, g] : groups) {
        AnimEntry ae{};
        if (g.by_stage.size() >= 2) {
            ae.display_name = g.display_stem;
            for (const auto& [st_num, rc] : g.by_stage) {
                ae.segments.push_back(rc.raw_idx);
                ae.seg_durations.push_back(rc.dur);
                ae.total_duration += rc.dur;
            }
            ae.loop = false;
        } else {
            const auto& rc = g.by_stage.begin()->second;
            ae.display_name = rc.sh;
            ae.segments.push_back(rc.raw_idx);
            ae.seg_durations.push_back(rc.dur);
            ae.total_duration = rc.dur;
            ae.loop = make_loop_flag(rc.lo);
        }
        gb.entries.push_back(std::move(ae));
    }

    for (const auto& rc : singles) {
        AnimEntry ae{};
        ae.display_name = rc.sh;
        ae.segments.push_back(rc.raw_idx);
        ae.seg_durations.push_back(rc.dur);
        ae.total_duration = rc.dur;
        ae.loop = make_loop_flag(rc.lo);
        gb.entries.push_back(std::move(ae));
    }

    // Sort entries cleanly by display name for predictable < / > stepping.
    std::stable_sort(gb.entries.begin(), gb.entries.end(),
                     [](const AnimEntry& a, const AnimEntry& b) { return a.display_name < b.display_name; });

    struct Scored { int prio; int32_t entry_idx; };
    std::array<std::vector<Scored>, 5> buckets;

    for (size_t ei = 0; ei < gb.entries.size(); ++ei) {
        const auto& ae = gb.entries[ei];
        const std::string lo = to_lower_ascii(ae.display_name);
        const int32_t idx = static_cast<int32_t>(ei);
        const bool is_chain = ae.segments.size() >= 2;

        // Category 0: Idle / Official Living-Character Fidgets (idle + uniqueA/B/C + walk/run)
        if (gb.lock_weapon_drawn_pose) {
            // In Drawn Vanguard stance (bl000109.mot), sword-ready btidle is the canonical living idle.
            if (lo == "btidle" || lo == "bt_idle") {
                buckets[0].push_back({0, idx});
                if (gb.idle_base_entry < 0) gb.idle_base_entry = idx;
            }
        } else {
            if (lo == "idle" || lo == "fld_idle" || lo == "wait") {
                buckets[0].push_back({0, idx});
                if (gb.idle_base_entry < 0) gb.idle_base_entry = idx;
            } else if (lo.rfind("unique", 0) == 0) {
                // Official XC2 .asm idle fidgets (uniqueA/B/C) live in Idle, NOT Special!
                buckets[0].push_back({2, idx});
                gb.idle_fidget_entries.push_back(idx);
            } else if (lo.find("idle") != std::string::npos && lo.find("bt") == std::string::npos) {
                buckets[0].push_back({6, idx});
            } else if (lo == "walk" || lo == "run" || lo.find("movef") != std::string::npos) {
                buckets[0].push_back({15, idx});
            }
        }

        // Category 1: Battle Idle / Support Stance (btidle, Max Affinity `max`, btstart/btend)
        if (lo == "btidle" || lo == "bt_idle" || lo == "btwait") {
            buckets[1].push_back({0, idx});
        } else if (lo == "max") {
            buckets[1].push_back({3, idx});
        } else if (lo.find("btidle") != std::string::npos) {
            buckets[1].push_back({5, idx});
        } else if (lo == "btstart" || lo == "btend" || lo.find("btmove") != std::string::npos) {
            buckets[1].push_back({10, idx});
        }

        // Category 2: Combat Arts (prefer complete 3-stage SAR1 chains!)
        if (lo.find("arts") != std::string::npos || lo.find("atk") != std::string::npos ||
            lo.find("attack") != std::string::npos) {
            buckets[2].push_back({is_chain ? 0 : 12, idx});
        }

        // Category 3: Specials (Blade Lv1-3 deathblow / Vanguard specialskill) or Monster Ecology (specialA/B/C)
        if (lo.find("deathblow") != std::string::npos || lo.find("specialskill") != std::string::npos) {
            buckets[3].push_back({is_chain ? 0 : 8, idx});
        } else if (lo.find("special") != std::string::npos) {
            buckets[3].push_back({is_chain ? 1 : 9, idx});
        } else if (lo.find("shout") != std::string::npos || lo.find("roar") != std::string::npos ||
                   lo.find("anger") != std::string::npos || lo.find("rage") != std::string::npos ||
                   lo.find("talent") != std::string::npos) {
            buckets[3].push_back({6, idx});
        }

        // Category 4: Hit / Guard / Reaction (damage, guard_00..02, chained down/bounce/knockback, dead)
        if (lo == "guard" || lo.rfind("guard_", 0) == 0) {
            buckets[4].push_back({gb.lock_weapon_drawn_pose ? 0 : 4, idx});
        } else if (lo == "damage" || lo == "dmg") {
            buckets[4].push_back({1, idx});
        } else if (lo == "down" || lo == "bounce" || lo == "knockback") {
            buckets[4].push_back({is_chain ? 2 : 4, idx});
        } else if (lo.find("damage") != std::string::npos || lo.find("dmg") != std::string::npos ||
                   lo.find("down") != std::string::npos || lo.find("blow") != std::string::npos ||
                   lo.find("dead") != std::string::npos || lo.find("defense") != std::string::npos ||
                   lo.find("reflection") != std::string::npos || lo == "rise") {
            buckets[4].push_back({8, idx});
        }
    }

    // Fallback for monsters without explicit special/ecology clips: use later arts chains.
    if (buckets[3].empty() && buckets[2].size() >= 2) {
        for (size_t k = buckets[2].size() / 2; k < buckets[2].size(); ++k) {
            buckets[3].push_back(buckets[2][k]);
        }
    }

    for (size_t c = 0; c < 5; ++c) {
        std::stable_sort(buckets[c].begin(), buckets[c].end(),
                         [](const Scored& a, const Scored& b) { return a.prio < b.prio; });
        for (const auto& s : buckets[c]) gb.cat_entries[c].push_back(s.entry_idx);
        if (!gb.cat_entries[c].empty()) gb.avail_cats |= static_cast<uint8_t>(1u << c);
    }

    // Determine auto-return resting battle pose after one-shot combat arts/specials/hits finish.
    if (!gb.cat_entries[1].empty()) {
        gb.rest_return_entry = gb.cat_entries[1].front();
    } else if (!gb.cat_entries[0].empty()) {
        gb.rest_return_entry = gb.cat_entries[0].front();
    }
    if (gb.idle_base_entry < 0 && !gb.cat_entries[0].empty()) {
        gb.idle_base_entry = gb.cat_entries[0].front();
    }

    // Match initial clip from ModelRequest to its AnimEntry.
    if (gb.main_part.initial_clip >= 0) {
        for (size_t ei = 0; ei < gb.entries.size(); ++ei) {
            for (int32_t seg : gb.entries[ei].segments) {
                if (seg == gb.main_part.initial_clip) {
                    gb.active_entry = static_cast<int32_t>(ei);
                    break;
                }
            }
            if (gb.active_entry >= 0) break;
        }
    }
    if (gb.active_entry < 0 && !gb.entries.empty()) {
        if (gb.lock_weapon_drawn_pose && !gb.cat_entries[1].empty())
            gb.active_entry = gb.cat_entries[1].front();
        else if (gb.idle_base_entry >= 0)
            gb.active_entry = gb.idle_base_entry;
        else
            gb.active_entry = 0;
    }

    gb.clip_time = 0.f;
    gb.active_stage = 0;
    gb.active_cat = infer_entry_category(gb, gb.active_entry);
    // Auto-start living breathing/fidget loop on genuine multi-frame clips (>0.10 s); keep 1-frame static assets (like wp010101 btidle 0.03 s) at 0.00 ms GPU!
    const bool multi_frame = gb.active_entry >= 0 && static_cast<size_t>(gb.active_entry) < gb.entries.size() &&
                             gb.entries[static_cast<size_t>(gb.active_entry)].total_duration > 0.10f;
    gb.anim_playing = multi_frame;
    gb.living_idle_mode = multi_frame && (gb.active_entry == gb.idle_base_entry);

    auto is_attach_loop_action = [](const std::string& act) -> bool {
        return act == "idle" || act == "fld_idle" || act == "wait" || act == "btidle" ||
               act == "bt_idle" || act == "btwait" || act == "max" || act == "walk" || act == "run";
    };

    auto parse_weapon_clip_meta = [](const char* raw, char& out_hand, std::string& out_owner, std::string& out_action) {
        out_hand = 0;
        out_owner.clear();
        out_action.clear();
        if (!raw || !raw[0]) return;
        std::string s = to_lower_ascii(raw);
        const auto dot = s.find('.');
        if (dot != std::string::npos) s.resize(dot);
        const auto us = s.find('_');
        if (us != std::string::npos && us + 1 < s.size()) {
            s = s.substr(us + 1);
        }
        if (s.size() > 2 && (s[0] == 'r' || s[0] == 'l') && s[1] == '_') {
            out_hand = s[0];
            s = s.substr(2);
        }
        if (s.size() > 9 &&
            (s.rfind("pc", 0) == 0 || s.rfind("bl", 0) == 0 || s.rfind("en", 0) == 0 || s.rfind("np", 0) == 0) &&
            s[8] == '_') {
            out_owner = s.substr(0, 8);
            s = s.substr(9);
        }
        if (s.size() > 3 && s[0] >= '0' && s[0] <= '9' && s[1] >= '0' && s[1] <= '9' && s[2] == '_') {
            s = s.substr(3);
        }
        out_action = std::move(s);
    };

    auto parse_main_owner_stem = [](const char* raw, std::string& out_owner, std::string& out_owner_alt) {
        out_owner.clear();
        out_owner_alt.clear();
        if (!raw || !raw[0]) return;
        std::string s = to_lower_ascii(raw);
        const auto dot = s.find('.');
        if (dot != std::string::npos) s.resize(dot);
        const auto us = s.find('_');
        std::string first = (us != std::string::npos) ? s.substr(0, us) : s;
        // For standalone dual weapons (wpXXXXXX_r_pc000201_arts_00_00), extract the embedded owner token.
        if (first.rfind("wp", 0) == 0 && us != std::string::npos && us + 1 < s.size()) {
            std::string rest = s.substr(us + 1);
            if (rest.size() > 2 && (rest[0] == 'r' || rest[0] == 'l') && rest[1] == '_') {
                rest = rest.substr(2);
            }
            if (rest.size() > 9 &&
                (rest.rfind("pc", 0) == 0 || rest.rfind("bl", 0) == 0 ||
                 rest.rfind("en", 0) == 0 || rest.rfind("np", 0) == 0) &&
                rest[8] == '_') {
                out_owner = rest.substr(0, 8);
                return;
            }
        }
        out_owner = first;
        // Vanguard combat motions use blXXXX09 while weapon .mot clips reference base blXXXX01.
        if (first.size() == 8 && first.rfind("bl", 0) == 0 && first[6] == '0' && first[7] == '9') {
            out_owner_alt = first.substr(0, 6) + "01";
        }
    };

    for (size_t ai = 0; ai < gb.attaches.size(); ++ai) {
        auto& att = gb.attaches[ai];
        att.clip_map.clear();
        att.synced_clip_count = 0;
        if (!att.active || !att.part.asset) continue;
        if (att.part.initial_clip >= 0) {
            att.duration = ontos_clip_duration(att.part.asset, static_cast<uint32_t>(att.part.initial_clip));
        }
        if (!att.part.clip_count || !gb.main_part.clip_count) continue;

        struct WpnClipInfo {
            int32_t idx;
            char hand;
            std::string owner;
            std::string action;
            float dur;
            bool loop;
        };
        std::vector<WpnClipInfo> wclips;
        wclips.reserve(att.part.clip_count);
        const char pref_hand = (ai == 1u) ? 'l' : 'r';

        AttachClipMatch fb_btidle{};
        AttachClipMatch fb_idle{};
        AttachClipMatch fb_init{att.part.initial_clip, att.duration, true};
        if (att.part.initial_clip >= 0) {
            const std::string init_act = to_lower_ascii(strip_clip_name(
                ontos_clip_name(att.part.asset, static_cast<uint32_t>(att.part.initial_clip))));
            fb_init.loop = is_attach_loop_action(init_act);
        }

        for (uint32_t wi = 0; wi < att.part.clip_count; ++wi) {
            const float wd = ontos_clip_duration(att.part.asset, wi);
            if (wd < 0.f) continue;  // allow 0.0f single-frame pose clips (e.g. folded idle vs deployed btidle)
            char hand = 0;
            std::string owner, action;
            parse_weapon_clip_meta(ontos_clip_name(att.part.asset, wi), hand, owner, action);
            if (action.empty()) continue;
            const bool lp = is_attach_loop_action(action);
            wclips.push_back({static_cast<int32_t>(wi), hand, owner, action, wd, lp});
            if ((action == "btidle" || action == "bt_idle") &&
                (fb_btidle.clip_idx < 0 || hand == pref_hand)) {
                fb_btidle = {static_cast<int32_t>(wi), wd, true};
            }
            if ((action == "idle" || action == "fld_idle") &&
                (fb_idle.clip_idx < 0 || hand == pref_hand)) {
                fb_idle = {static_cast<int32_t>(wi), wd, true};
            }
        }

        att.clip_map.resize(gb.main_part.clip_count, fb_init);
        for (uint32_t mi = 0; mi < gb.main_part.clip_count; ++mi) {
            const char* mraw = ontos_clip_name(gb.main_part.asset, mi);
            std::string m_owner, m_owner_alt;
            parse_main_owner_stem(mraw, m_owner, m_owner_alt);
            const std::string m_action = to_lower_ascii(strip_clip_name(mraw));
            // Alias Vanguard specialskill_XX_YY -> deathblow_XX_YY when weapon lacks specialskill_*.
            std::string m_action_alias;
            if (m_action.rfind("specialskill_", 0) == 0) {
                m_action_alias = "deathblow_" + m_action.substr(13);
            }

            // 3-tier match: (1) <owner>_<action>, (2) *_<action>, (3) btidle / idle / initial_clip
            int best_score = -1;
            AttachClipMatch best = fb_init;
            if (!m_action.empty()) {
                for (const auto& wc : wclips) {
                    const bool exact_act = (wc.action == m_action);
                    const bool alias_act = (!exact_act && !m_action_alias.empty() && wc.action == m_action_alias);
                    if (!exact_act && !alias_act) continue;
                    int score = exact_act ? 10 : 6;  // tier 2: *_<action>
                    if (!wc.owner.empty() &&
                        ((!m_owner.empty() && wc.owner == m_owner) ||
                         (!m_owner_alt.empty() && wc.owner == m_owner_alt))) {
                        score = exact_act ? 30 : 20;  // tier 1: <owner>_<action>
                    }
                    if (wc.hand == pref_hand) score += 4;
                    else if (wc.hand == 0) score += 2;
                    // Prefer genuine multi-frame weapon animations over 0-sec static placeholder clips (e.g. bl200101 in wp121001).
                    if (wc.dur > 0.05f) score += 1;
                    if (score > best_score) {
                        best_score = score;
                        best = {wc.idx, wc.dur, wc.loop};
                    }
                }
            }
            if (best_score >= 0) {
                ++att.synced_clip_count;
            } else {
                const bool combat_action =
                    gb.lock_weapon_drawn_pose ||
                    m_action.rfind("bt", 0) == 0 ||
                    m_action.find("arts") != std::string::npos ||
                    m_action.find("deathblow") != std::string::npos ||
                    m_action.find("special") != std::string::npos ||
                    m_action.find("guard") != std::string::npos ||
                    m_action.find("damage") != std::string::npos;
                if (combat_action && fb_btidle.clip_idx >= 0) best = fb_btidle;
                else if (!combat_action && fb_idle.clip_idx >= 0) best = fb_idle;
                else if (fb_btidle.clip_idx >= 0) best = fb_btidle;
                else if (fb_idle.clip_idx >= 0) best = fb_idle;
                else best = fb_init;
            }
            att.clip_map[mi] = best;
        }
    }
}

struct PortraitEntry {
    int32_t atlas_slot = -1;
    bool disk_checked = false;
    bool pending_upload = false;
    bool bake_queued = false;
    bool bake_failed = false;
    std::vector<uint8_t> rgba;
};

struct PortraitAtlasSlot {
    std::string owner_key;
    uint64_t last_used_frame = 0;
};

std::filesystem::path portrait_cache_dir() {
    static const std::filesystem::path dir = [] {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        if (!ec) {
            const auto work_cache = cwd / "work" / "cache" / "codex_portraits";
            if (std::filesystem::exists(cwd / "work", ec)) return work_cache;
            return cwd / "cache" / "codex_portraits";
        }
        return std::filesystem::path("cache/codex_portraits");
    }();
    return dir;
}

std::string sanitize_filename(const std::string& key) {
    std::string out;
    out.reserve(key.size());
    for (char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
            out.push_back(c);
        else
            out.push_back('_');
    }
    return out;
}

bool load_portrait_from_disk(const std::string& key, std::vector<uint8_t>& out_rgba) {
    const auto path = portrait_cache_dir() / (sanitize_filename(key) + ".x2pt");
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char magic[4]{};
    uint32_t w = 0, h = 0;
    f.read(magic, 4);
    f.read(reinterpret_cast<char*>(&w), 4);
    f.read(reinterpret_cast<char*>(&h), 4);
    if (!f || std::memcmp(magic, "X2P3", 4) != 0 || w != kPortraitDim || h != kPortraitDim) return false;
    out_rgba.resize(static_cast<size_t>(w) * h * 4u);
    f.read(reinterpret_cast<char*>(out_rgba.data()), static_cast<std::streamsize>(out_rgba.size()));
    return static_cast<bool>(f);
}

void save_portrait_to_disk(const std::string& key, const std::vector<uint8_t>& rgba) {
    if (rgba.size() != static_cast<size_t>(kPortraitDim) * kPortraitDim * 4u) return;
    std::error_code ec;
    const auto dir = portrait_cache_dir();
    std::filesystem::create_directories(dir, ec);
    const auto path = dir / (sanitize_filename(key) + ".x2pt");
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return;
    const char magic[4] = {'X', '2', 'P', '3'};
    const uint32_t dim = kPortraitDim;
    f.write(magic, 4);
    f.write(reinterpret_cast<const char*>(&dim), 4);
    f.write(reinterpret_cast<const char*>(&dim), 4);
    f.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
}

std::unique_ptr<DecodedPart> decode_single_part(const std::string& model_path,
                                                const std::string& motion_path,
                                                const std::string& clip_suffix,
                                                const std::string& facial_motion_path = {}) {
    if (model_path.empty()) return nullptr;
    std::vector<uint8_t> wimdo, wismt, arc, mot;
    const std::string prefix = "/model/" + model_path;
    auto read_part = [&](const char* suffix, std::vector<uint8_t>& dest) {
        const auto path = prefix + suffix;
        return nxrt::services::mounted_romfs_file(path, &dest) || xc2::nav::read_archive_file(path, dest);
    };
    if (!read_part(".wimdo", wimdo)) {
        NXLOG_W(kTag, "missing %s.wimdo", prefix.c_str());
        return nullptr;
    }
    read_part(".wismt", wismt);
    read_part(".arc", arc);
    if (!motion_path.empty()) {
        xc2::nav::read_archive_file(("/model/" + motion_path + ".mot").c_str(), mot);
    }

    OntosAsset* asset = ontos_load_xc2_memory(
        wimdo.data(), wimdo.size(),
        wismt.empty() ? nullptr : wismt.data(), wismt.size(),
        arc.empty() ? nullptr : arc.data(), arc.size(),
        mot.empty() ? nullptr : mot.data(), mot.size());
    if (!asset) {
        NXLOG_W(kTag, "ontos_load_xc2_memory failed for %s: %s", model_path.c_str(), ontos_last_error());
        return nullptr;
    }

    if (!facial_motion_path.empty() && facial_motion_path != motion_path) {
        std::vector<uint8_t> fmot;
        if (xc2::nav::read_archive_file(("/model/" + facial_motion_path + ".mot").c_str(), fmot) && !fmot.empty()) {
            ontos_load_extra_mot(asset, fmot.data(), fmot.size());
        }
    }

    auto part = std::make_unique<DecodedPart>();
    part->asset = asset;
    if (ontos_get_info(asset, &part->info) != ONTOS_OK) {
        return nullptr;
    }
    ontos_get_facial_info(asset, &part->facial_info);
    const uint32_t nb = std::max(1u, part->info.bone_count);
    part->skin_mats.resize(static_cast<size_t>(nb) * 16u);
    part->model_mats.resize(static_cast<size_t>(nb) * 16u);
    if (part->info.bone_count == 0) {
        auto id = mat4_identity();
        std::memcpy(part->skin_mats.data(), id.data(), 64);
        std::memcpy(part->model_mats.data(), id.data(), 64);
    } else {
        int32_t clip = -1;
        if (!clip_suffix.empty() && part->info.clip_count > 0) {
            clip = ontos_find_clip(asset, clip_suffix.c_str());
            if (clip < 0 && clip_suffix == "btidle") {
                clip = ontos_find_clip(asset, "idle");
            } else if (clip < 0 && clip_suffix == "idle") {
                clip = ontos_find_clip(asset, "btidle");
            }
        }
        part->initial_clip = clip;
        if (ontos_eval_pose(asset, clip, 0.0f, part->skin_mats.data(), part->model_mats.data(),
                            part->info.bone_count) != ONTOS_OK) {
            part->initial_clip = -1;
            ontos_eval_pose(asset, -1, 0.0f, part->skin_mats.data(), part->model_mats.data(),
                            part->info.bone_count);
        }
    }
    part->vis_mask = ontos_eval_visibility(asset, part->initial_clip, 0.0f);
    return part;
}

void compute_skinned_bounds(const DecodedPart& part, Vec3& out_min, Vec3& out_max) {
    Vec3 mn{1e9f, 1e9f, 1e9f};
    Vec3 mx{-1e9f, -1e9f, -1e9f};
    const uint32_t nb = std::max(1u, part.info.bone_count);
    bool any = false;
    for (uint32_t si = 0; si < part.info.submesh_count; ++si) {
        const auto& sm = part.info.submeshes[si];
        if (!sm.is_base_lod) continue;
        if (sm.vis_group > 0 && sm.vis_group <= 64 && ((part.vis_mask >> (sm.vis_group - 1)) & 1ull) == 0)
            continue;
        if (sm.material_index < part.info.material_count && part.info.materials[sm.material_index].is_outline)
            continue;
        const uint32_t step = sm.vertex_count > 4000 ? 4u : 1u;
        for (uint32_t vi = 0; vi < sm.vertex_count; vi += step) {
            const auto& v = part.info.vertices[sm.vertex_offset + vi];
            const float wsum = v.bone_weights[0] + v.bone_weights[1] + v.bone_weights[2] + v.bone_weights[3];
            Vec3 p{v.pos[0], v.pos[1], v.pos[2]};
            if (part.info.bone_count > 0 && wsum > 0.001f) {
                Vec3 acc{0, 0, 0};
                for (int k = 0; k < 4; ++k) {
                    if (v.bone_weights[k] <= 0.f) continue;
                    const uint32_t bi = std::min<uint32_t>(v.bone_indices[k], nb - 1u);
                    Mat4 m{};
                    std::memcpy(m.data(), part.skin_mats.data() + static_cast<size_t>(bi) * 16u, 64);
                    acc = acc + mat4_transform_point(m, p) * (v.bone_weights[k] / wsum);
                }
                p = acc;
            }
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
            mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
            mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
            any = true;
        }
    }
    if (!any) {
        mn = {part.info.bounds_min[0], part.info.bounds_min[1], part.info.bounds_min[2]};
        mx = {part.info.bounds_max[0], part.info.bounds_max[1], part.info.bounds_max[2]};
    }
    if (mx.x <= mn.x || mx.y <= mn.y || mx.z <= mn.z) {
        mn = {-1.f, 0.f, -1.f};
        mx = {1.f, 2.f, 1.f};
    }
    out_min = mn;
    out_max = mx;
}

static FacialIds resolve_facial_ids(const OntosAsset* asset) {
    FacialIds f{};
    if (!asset) return f;
    auto fm = [&](const char* a, const char* b = nullptr) -> int32_t {
        int32_t r = ontos_find_morph(asset, a);
        if (r < 0 && b) r = ontos_find_morph(asset, b);
        return r;
    };
    f.mabu_close_l = fm("mabu_close_L", "mabu_closeB_L");
    f.mabu_close_r = fm("mabu_close_R", "mabu_closeB_R");
    f.mabu_half_l  = fm("mabu_half_L");
    f.mabu_half_r  = fm("mabu_half_R");
    f.mabu_nirami  = fm("mabu_nirami");
    f.mabu_over    = fm("mabu_over");
    f.mabu_mabusi  = fm("mabu_mabusi");
    f.mabu_smile   = fm("mabu_smile", "mabu_smileB");

    f.mayu_joy_l    = fm("mayu_joy_L");
    f.mayu_joy_r    = fm("mayu_joy_R");
    f.mayu_angry_l  = fm("mayu_angry_L", "mayu_angryA_L");
    f.mayu_angry_r  = fm("mayu_angry_R", "mayu_angryA_R");
    f.mayu_angryb_l = fm("mayu_angryB_L");
    f.mayu_angryb_r = fm("mayu_angryB_R");
    f.mayu_sad_l    = fm("mayu_sad_L");
    f.mayu_sad_r    = fm("mayu_sad_R");
    f.mayu_fear_l   = fm("mayu_fear_L");
    f.mayu_fear_r   = fm("mayu_fear_R");
    f.mayu_hi_l     = fm("mayu_hi_L");
    f.mayu_hi_r     = fm("mayu_hi_R");
    f.mayu_low_l    = fm("mayu_low_L");
    f.mayu_low_r    = fm("mayu_low_R");
    f.mayu_in_l     = fm("mayu_in_L");
    f.mayu_in_r     = fm("mayu_in_R");

    f.mouth_smile    = fm("mouth_smile", "mouth_smileB");
    f.mouth_smileb   = fm("mouth_smileB", "mouth_smile");
    f.mouth_smilec   = fm("mouth_smileC");
    f.mouth_shout    = fm("mouth_shout", "EX_mouth_shoutA");
    f.ex_mouth_shouta = fm("EX_mouth_shoutA", "EX_mouth_shoutB");
    f.mouth_o        = fm("mouth_o", "mouth_shock");
    f.mouth_shock    = fm("mouth_shock", "mouth_o");
    f.mouth_open     = fm("mouth_open", "mouth_talk");
    f.mouth_talk     = fm("mouth_talk", "mouth_open");
    f.mouth_oko_l    = fm("mouth_oko_L");
    f.mouth_oko_r    = fm("mouth_oko_R");
    f.mouth_niyari_l = fm("mouth_niyari_L");
    f.mouth_niyari_r = fm("mouth_niyari_R");

    f.fc_eye_l = ontos_find_bone(asset, "FC_eye_L");
    f.fc_eye_r = ontos_find_bone(asset, "FC_eye_R");
    f.fc_jaw   = ontos_find_bone(asset, "FC_jaw");
    f.fc_dim_l = ontos_find_bone(asset, "FC_dim_L");
    f.fc_dim_r = ontos_find_bone(asset, "FC_dim_R");
    f.fc_bwa_l = ontos_find_bone(asset, "FC_bwA_L");
    f.fc_bwa_r = ontos_find_bone(asset, "FC_bwA_R");
    return f;
}

// Private components share the decoded bundle types in this translation unit.
// StudioState coordinates workers and locking, and owns one instance of each.
#include "xc2_studio_motion.inl"
#include "xc2_studio_renderer.inl"

class StudioState {
public:
    void init() {
        std::lock_guard<std::mutex> lk(mu_);
        if (initialized_) return;
        initialized_ = true;
        stop_worker_ = false;
        worker_ = std::thread([this] { worker_loop(); });
        hook_token_ = nxrt::gfx::register_pre_canvas_render_hook(
            [this](nxrt::gfx::Device& dev, void* vk_cmd, uint32_t slot) {
                on_pre_canvas_render(dev, static_cast<VkCommandBuffer>(vk_cmd), slot);
            });
        NXLOG_I(kTag, "Ontos StudioViewport initialized (version %s)", ontos_version());
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!initialized_) return;
            initialized_ = false;
            stop_worker_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        if (shot_writer_.joinable()) shot_writer_.join();
        if (hook_token_) {
            nxrt::gfx::unregister_pre_canvas_render_hook(hook_token_);
            hook_token_ = 0;
        }
        if (gpu_.dev_) {
            gpu_.destroy_gpu(*gpu_.dev_);
            gpu_.dev_ = nullptr;
        }
    }

    void set_active(bool active) {
        const bool prev = active_.exchange(active, std::memory_order_acq_rel);
        if (!active && prev) {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = gpu_.gpu_cache_.find(active_gpu_key_);
            if (it != gpu_.gpu_cache_.end()) it->second->anim_playing = false;
            motion_.cam_moving_ = false;
            motion_.resonance_active_ = false;
            motion_.resonance_orbit_ = false;
        } else if (active && !prev) {
            {
                std::lock_guard<std::mutex> lk(mu_);
                auto it = gpu_.gpu_cache_.find(active_gpu_key_);
                if (it != gpu_.gpu_cache_.end()) {
                    auto& b = *it->second;
                    if (b.active_entry >= 0 && static_cast<size_t>(b.active_entry) < b.entries.size() &&
                        b.entries[static_cast<size_t>(b.active_entry)].total_duration > 0.10f) {
                        b.anim_playing = true;
                    }
                }
            }
            dirty_.store(true, std::memory_order_release);
            cv_.notify_one();
        }
    }

    void tick(float dt_sec) {
        if (!active_.load(std::memory_order_acquire)) return;
        const float dt = std::clamp(dt_sec, 0.f, 0.1f);
        std::lock_guard<std::mutex> lk(mu_);

        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        GpuBundle* active_b = (it != gpu_.gpu_cache_.end()) ? it->second.get() : nullptr;

        motion_.advance(active_b, dt);
    }

    void toggle_anim_playing() {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it == gpu_.gpu_cache_.end()) return;
        GpuBundle& b = *it->second;
        if (b.entries.empty()) return;
        if (b.active_entry < 0 || static_cast<size_t>(b.active_entry) >= b.entries.size()) {
            b.active_entry = 0;
            b.clip_time = 0.f;
        }
        if (b.entries[static_cast<size_t>(b.active_entry)].total_duration > 0.001f) {
            b.anim_playing = !b.anim_playing;
            motion_.eval_bundle_pose_locked(b);
        }
    }

    void set_anim_playing(bool playing) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it == gpu_.gpu_cache_.end()) return;
        GpuBundle& b = *it->second;
        const bool playable = b.active_entry >= 0 && static_cast<size_t>(b.active_entry) < b.entries.size() &&
                              b.entries[static_cast<size_t>(b.active_entry)].total_duration > 0.001f;
        b.anim_playing = playing && playable;
        if (b.anim_playing) motion_.eval_bundle_pose_locked(b);
    }

    void step_anim(int frames) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it == gpu_.gpu_cache_.end()) return;
        GpuBundle& b = *it->second;
        if (b.active_entry < 0 || static_cast<size_t>(b.active_entry) >= b.entries.size() || !b.main_part.asset)
            return;
        const float dur = b.entries[static_cast<size_t>(b.active_entry)].total_duration;
        if (dur <= 0.001f) return;
        b.anim_playing = false;
        b.blend_duration = 0.f;
        b.blend_from_local.clear();
        b.clip_time = std::fmod(b.clip_time + static_cast<float>(frames) / 30.0f, dur);
        if (b.clip_time < 0.f) b.clip_time += dur;
        motion_.eval_bundle_pose_locked(b);
        if (b.has_facial) {
            b.facial.morphs_initialized = false; // snap embedded clip morphs cleanly to stepped frame
            bool fch = false;
            motion_.advance_facial_state_locked(b, 0.033f, fch);
            motion_.apply_facial_to_bundle_locked(b);
        }
    }

    void cycle_clip(int delta) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it == gpu_.gpu_cache_.end()) return;
        GpuBundle& b = *it->second;
        if (b.entries.empty() || !b.main_part.asset) return;
        const int n = static_cast<int>(b.entries.size());
        int cur = std::clamp(b.active_entry, 0, n - 1);
        for (int tries = 0; tries < n; ++tries) {
            cur = (cur + delta + n) % n;
            const auto& ae = b.entries[static_cast<size_t>(cur)];
            if (ae.total_duration > 0.001f || tries + 1 == n) break;
        }
        const bool playable = b.entries[static_cast<size_t>(cur)].total_duration > 0.001f;
        if (cur != b.active_entry && playable) motion_.begin_pose_blend_locked(b, 0.25f);
        else if (!playable) {
            b.blend_duration = 0.f;
            b.blend_from_local.clear();
            b.clip_strike_xz = {};
            b.clip_max_y = 0.f;
        }
        b.active_entry = cur;
        b.active_cat = infer_entry_category(b, cur);
        b.living_idle_mode = (cur == b.idle_base_entry) ||
                             (std::find(b.idle_fidget_entries.begin(), b.idle_fidget_entries.end(), cur) !=
                              b.idle_fidget_entries.end());
        b.idle_loop_count = 0;
        b.clip_time = 0.f;
        b.active_stage = 0;
        b.anim_playing = playable;
        motion_.scan_clip_strike_apex_locked(b);
        motion_.eval_bundle_pose_locked(b);
    }

    void select_anim_category(AnimCategory cat) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it == gpu_.gpu_cache_.end()) return;
        GpuBundle& b = *it->second;
        const size_t ci = static_cast<size_t>(cat);
        if (ci >= b.cat_entries.size() || b.cat_entries[ci].empty() || !b.main_part.asset) return;
        const auto& list = b.cat_entries[ci];
        auto pos = std::find(list.begin(), list.end(), b.active_entry);
        int32_t next_entry = list.front();
        if (pos != list.end() && list.size() > 1) {
            const size_t idx = static_cast<size_t>(pos - list.begin());
            next_entry = list[(idx + 1) % list.size()];
        }
        const bool playable = (next_entry >= 0 && static_cast<size_t>(next_entry) < b.entries.size() &&
                               b.entries[static_cast<size_t>(next_entry)].total_duration > 0.001f);
        if (playable) motion_.begin_pose_blend_locked(b, 0.25f);
        else {
            b.blend_duration = 0.f;
            b.blend_from_local.clear();
            b.clip_strike_xz = {};
            b.clip_max_y = 0.f;
        }
        b.active_entry = next_entry;
        b.active_cat = static_cast<int8_t>(ci);
        b.living_idle_mode = (cat == AnimCategory::Idle) &&
                             (next_entry == b.idle_base_entry ||
                              std::find(b.idle_fidget_entries.begin(), b.idle_fidget_entries.end(), next_entry) !=
                                  b.idle_fidget_entries.end());
        b.idle_loop_count = 0;
        b.clip_time = 0.f;
        b.active_stage = 0;
        b.anim_playing = (next_entry >= 0 && static_cast<size_t>(next_entry) < b.entries.size() &&
                          b.entries[static_cast<size_t>(next_entry)].total_duration > 0.001f);
        motion_.scan_clip_strike_apex_locked(b);
        motion_.eval_bundle_pose_locked(b);
    }

    void request_model(const ModelRequest& req) {
        std::lock_guard<std::mutex> lk(mu_);
        if (req.key == current_req_key_) return;
        const bool had_active_model = !active_gpu_key_.empty();
        if (auto prev = gpu_.gpu_cache_.find(active_gpu_key_); prev != gpu_.gpu_cache_.end()) {
            prev->second->anim_playing = false;
        }
        current_req_key_ = req.key;
        current_req_preserve_camera_ = req.preserve_camera && had_active_model;
        failed_ = false;

        // Fast hit in GPU LRU cache?
        auto it = gpu_.gpu_cache_.find(req.key);
        if (it != gpu_.gpu_cache_.end()) {
            active_gpu_key_ = req.key;
            auto& b = *it->second;
            b.last_use = ++gpu_.lru_clock_;
            b.blend_duration = 0.f;
            b.blend_from_local.clear();
            b.clip_strike_xz = {};
            b.clip_max_y = 0.f;
            // Resume living idle loop cleanly when revisiting a cached model.
            if (b.idle_base_entry >= 0 && static_cast<size_t>(b.idle_base_entry) < b.entries.size()) {
                b.active_entry = b.idle_base_entry;
                b.active_cat = infer_entry_category(b, b.active_entry);
                b.clip_time = 0.f;
                b.active_stage = 0;
                b.idle_loop_count = 0;
                const bool multi_frame = b.entries[static_cast<size_t>(b.active_entry)].total_duration > 0.10f;
                b.anim_playing = multi_frame;
                b.living_idle_mode = multi_frame;
                motion_.eval_bundle_pose_locked(b);
            } else {
                b.anim_playing = false;
                motion_.update_live_track_delta_locked(b);
            }
            if (b.has_facial) {
                b.facial.transition_rem = 0.22f;
                bool fch = false;
                motion_.advance_facial_state_locked(b, 0.016f, fch);
                motion_.apply_facial_to_bundle_locked(b);
            }
            loading_ = false;
            if (!current_req_preserve_camera_) {
                motion_.reset_follow_spring_locked();
                motion_.apply_camera_for_active_mode_locked(b, /*snap=*/true);
            }
            dirty_.store(true, std::memory_order_release);
            return;
        }

        // Queue async decode (cancels any older pending decode).
        pending_req_ = req;
        has_pending_req_ = true;
        loading_ = true;
        req_gen_.fetch_add(1, std::memory_order_acq_rel);
        cv_.notify_one();
    }

    void set_viewport_aspect(float aspect) {
        const float clamped = std::clamp(aspect, 0.5f, 3.5f);
        std::lock_guard<std::mutex> lk(mu_);
        if (std::fabs(clamped - motion_.viewport_aspect_) > 0.005f) {
            motion_.viewport_aspect_ = clamped;
            dirty_.store(true, std::memory_order_release);
        }
    }

    void set_external_camera(const ExternalCamera& cam) {
        std::lock_guard<std::mutex> lk(mu_);
        bool changed = (motion_.ext_cam_.enabled != cam.enabled) ||
                       (std::fabs(motion_.ext_cam_.yaw_hint - cam.yaw_hint) > 1e-5f) ||
                       (std::fabs(motion_.ext_cam_.pitch_hint - cam.pitch_hint) > 1e-5f);
        if (!changed && cam.enabled) {
            for (int i = 0; i < 16 && !changed; ++i) {
                if (std::fabs(motion_.ext_cam_.view[i] - cam.view[i]) > 1e-5f ||
                    std::fabs(motion_.ext_cam_.proj[i] - cam.proj[i]) > 1e-5f) {
                    changed = true;
                }
            }
            for (int i = 0; i < 3 && !changed; ++i) {
                if (std::fabs(motion_.ext_cam_.eye_pos[i] - cam.eye_pos[i]) > 1e-5f ||
                    std::fabs(motion_.ext_cam_.target_pos[i] - cam.target_pos[i]) > 1e-5f) {
                    changed = true;
                }
            }
        }
        if (changed) {
            motion_.ext_cam_ = cam;
            dirty_.store(true, std::memory_order_release);
        }
    }

    void clear_external_camera() {
        std::lock_guard<std::mutex> lk(mu_);
        if (motion_.ext_cam_.enabled) {
            motion_.ext_cam_.enabled = false;
            dirty_.store(true, std::memory_order_release);
        }
    }

    void set_subject_only(bool enabled) {
        if (subject_only_.exchange(enabled) != enabled) dirty_.store(true, std::memory_order_release);
    }

    void set_camera_preset(CameraPreset preset) {
        std::lock_guard<std::mutex> lk(mu_);
        motion_.preset_ = preset;
        motion_.resonance_active_ = false;
        motion_.resonance_orbit_ = false;
        if (motion_.camera_mode_ != CameraMode::Studio) {
            motion_.camera_mode_ = CameraMode::Studio;
        }
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end()) {
            motion_.apply_default_camera_locked(*it->second, preset, /*snap=*/false);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void set_camera_mode(CameraMode mode) {
        std::lock_guard<std::mutex> lk(mu_);
        motion_.camera_mode_ = mode;
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end()) {
            motion_.apply_camera_for_active_mode_locked(*it->second, /*snap=*/false);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void set_root_lock(bool locked) {
        std::lock_guard<std::mutex> lk(mu_);
        if (motion_.root_lock_ == locked) return;
        motion_.root_lock_ = locked;
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end()) {
            motion_.update_live_track_delta_locked(*it->second);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void toggle_root_lock() {
        std::lock_guard<std::mutex> lk(mu_);
        motion_.root_lock_ = !motion_.root_lock_;
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end()) {
            motion_.update_live_track_delta_locked(*it->second);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void set_studio_theme(StudioTheme theme) {
        std::lock_guard<std::mutex> lk(mu_);
        const auto clamped = static_cast<StudioTheme>(static_cast<uint8_t>(theme) % 4u);
        if (motion_.theme_ == clamped) return;
        motion_.theme_ = clamped;
        dirty_.store(true, std::memory_order_release);
    }

    void cycle_studio_theme(int delta) {
        std::lock_guard<std::mutex> lk(mu_);
        const int cur = static_cast<int>(motion_.theme_);
        motion_.theme_ = static_cast<StudioTheme>((cur + (delta % 4) + 4) % 4);
        dirty_.store(true, std::memory_order_release);
    }

    void set_expression_mode(ExpressionMode mode) {
        std::lock_guard<std::mutex> lk(mu_);
        const auto clamped = static_cast<ExpressionMode>(static_cast<uint8_t>(mode) % 8u);
        if (motion_.expression_mode_ == clamped) return;
        motion_.expression_mode_ = clamped;
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end() && it->second->has_facial) {
            it->second->facial.transition_rem = 0.24f;
            bool changed = false;
            motion_.advance_facial_state_locked(*it->second, 0.016f, changed);
            motion_.apply_facial_to_bundle_locked(*it->second);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void cycle_expression_mode(int delta) {
        std::lock_guard<std::mutex> lk(mu_);
        const int cur = static_cast<int>(motion_.expression_mode_);
        motion_.expression_mode_ = static_cast<ExpressionMode>((cur + (delta % 8) + 8) % 8);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end() && it->second->has_facial) {
            it->second->facial.transition_rem = 0.24f;
            bool changed = false;
            motion_.advance_facial_state_locked(*it->second, 0.016f, changed);
            motion_.apply_facial_to_bundle_locked(*it->second);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void set_voice_lip_sync(bool speaking, float envelope_01, VoiceMood mood) {
        std::lock_guard<std::mutex> lk(mu_);
        const bool was_speaking = motion_.voice_speaking_;
        motion_.voice_speaking_ = speaking;
        motion_.voice_env_ = speaking ? std::clamp(envelope_01, 0.f, 1.f) : 0.f;
        motion_.voice_mood_ = speaking ? mood : VoiceMood::None;
        if (was_speaking != speaking) {
            auto it = gpu_.gpu_cache_.find(active_gpu_key_);
            if (it != gpu_.gpu_cache_.end() && it->second->has_facial) {
                it->second->facial.transition_rem = std::max(it->second->facial.transition_rem, speaking ? 0.20f : 0.28f);
                if (!speaking) {
                    dirty_.store(true, std::memory_order_release);
                }
            }
        }
    }

    void reset_camera() {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end()) {
            motion_.apply_camera_for_active_mode_locked(*it->second, /*snap=*/false);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void release_confront_anchor_locked() {
        if (motion_.camera_mode_ == CameraMode::Confront && motion_.confront_anchored_) {
            const Vec3 cur_target = motion_.base_center_ + motion_.follow_offset_;
            const Vec3 diff = motion_.confront_eye_ - cur_target;
            const float d = std::max(motion_.cam_min_dist_, std::sqrt(dot3(diff, diff)));
            motion_.cam_target_ = motion_.base_center_;
            motion_.goal_target_ = motion_.base_center_;
            motion_.cam_dist_ = std::clamp(d, motion_.cam_min_dist_, motion_.cam_max_dist_);
            motion_.goal_dist_ = motion_.cam_dist_;
            motion_.cam_yaw_ = std::atan2(diff.x, diff.z);
            motion_.goal_yaw_ = motion_.cam_yaw_;
            motion_.cam_pitch_ = std::asin(std::clamp(diff.y / d, -0.95f, 0.95f));
            motion_.goal_pitch_ = motion_.cam_pitch_;
            motion_.confront_anchored_ = false;
        }
    }

    void orbit(float dyaw_rad, float dpitch_rad) {
        std::lock_guard<std::mutex> lk(mu_);
        motion_.resonance_active_ = false;
        motion_.resonance_orbit_ = false;
        release_confront_anchor_locked();
        motion_.goal_yaw_ += dyaw_rad;
        motion_.goal_pitch_ = std::clamp(motion_.goal_pitch_ + dpitch_rad, -1.30f, 1.35f);
        motion_.cam_moving_ = true;
        dirty_.store(true, std::memory_order_release);
    }

    void pan(float dright_norm, float dup_norm) {
        std::lock_guard<std::mutex> lk(mu_);
        motion_.resonance_active_ = false;
        motion_.resonance_orbit_ = false;
        release_confront_anchor_locked();
        const float cp = std::cos(motion_.goal_pitch_), sp = std::sin(motion_.goal_pitch_);
        const float cy = std::cos(motion_.goal_yaw_), sy = std::sin(motion_.goal_yaw_);
        const Vec3 eye_dir = norm3(Vec3{-cp * sy, -sp, -cp * cy});
        const Vec3 right = norm3(cross3(eye_dir, {0.f, 1.f, 0.f}));
        const Vec3 up = cross3(right, eye_dir);
        const float scale = motion_.goal_dist_ * 0.72f;
        Vec3 next = motion_.goal_target_ + right * (dright_norm * scale) + up * (dup_norm * scale);
        const Vec3 offset = next - motion_.base_center_;
        const float max_pan = std::max(0.45f, motion_.model_radius_ * 1.65f);
        const float olen = std::sqrt(dot3(offset, offset));
        if (olen > max_pan) {
            next = motion_.base_center_ + offset * (max_pan / olen);
        }
        motion_.goal_target_ = next;
        motion_.cam_moving_ = true;
        dirty_.store(true, std::memory_order_release);
    }

    void zoom(float wheel_steps) {
        std::lock_guard<std::mutex> lk(mu_);
        motion_.resonance_active_ = false;
        motion_.resonance_orbit_ = false;
        release_confront_anchor_locked();
        const float factor = std::pow(0.86f, wheel_steps);
        motion_.goal_dist_ = std::clamp(motion_.goal_dist_ * factor, motion_.cam_min_dist_, motion_.cam_max_dist_);
        motion_.cam_moving_ = true;
        dirty_.store(true, std::memory_order_release);
    }

    ViewportStatus status() {
        std::lock_guard<std::mutex> lk(mu_);
        ViewportStatus s{};
        s.tex_handle = gpu_.rt_hud_handle_;
        s.loading = loading_;
        s.failed = failed_;
        s.preset = motion_.preset_;
        s.camera_mode = motion_.camera_mode_;
        s.theme = motion_.theme_;
        s.expression_mode = motion_.expression_mode_;
        s.root_lock = motion_.root_lock_;
        s.active_key = current_req_key_;
        s.msaa_samples = static_cast<uint32_t>(gpu_.msaa_samples_);
        auto it = gpu_.gpu_cache_.find(active_gpu_key_);
        if (it != gpu_.gpu_cache_.end()) {
            const auto& b = *it->second;
            s.has_model = true;
            s.has_facial = b.has_facial;
            s.can_root_lock = b.is_rigged_actor;
            s.blend_active = b.blend_active();
            s.vert_count = b.main_part.vert_count;
            s.submesh_count = static_cast<uint32_t>(b.main_part.submeshes.size());
            s.tex_count = static_cast<uint32_t>(b.main_part.textures.size());
            s.clip_count = static_cast<uint32_t>(b.entries.size());
            s.clip_index = b.active_entry;
            s.clip_time = b.clip_time;
            s.anim_playing = b.anim_playing;
            s.avail_cats = b.avail_cats;
            s.active_cat = b.active_cat;
            s.living_idle = b.living_idle_mode;
            s.clip_stage_cur = b.active_stage;
            if (b.active_entry >= 0 && static_cast<size_t>(b.active_entry) < b.entries.size()) {
                const auto& ae = b.entries[static_cast<size_t>(b.active_entry)];
                s.clip_duration = ae.total_duration;
                s.clip_name = ae.display_name;
                s.clip_stages = static_cast<uint8_t>(std::min<size_t>(ae.segments.size(), 9));
            }
        }
        return s;
    }

    PortraitTex portrait_texture(const std::string& key) {
        if (key.empty()) return {};
        const uint64_t atlas_h = gpu_.portrait_atlas_handle_.load(std::memory_order_acquire);
        if (!atlas_h) return {};
        std::lock_guard<std::mutex> lk(gpu_.portrait_mu_);
        auto it = gpu_.portraits_.find(key);
        if (it == gpu_.portraits_.end() || it->second.atlas_slot < 0) return {};
        const uint32_t s = static_cast<uint32_t>(it->second.atlas_slot);
        if (s >= kPortraitAtlasSlots) return {};
        gpu_.atlas_slots_[s].last_used_frame = gpu_.portrait_frame_.load(std::memory_order_relaxed);
        const uint32_t col = s % kPortraitAtlasCols;
        const uint32_t row = s / kPortraitAtlasCols;
        constexpr float kInv = 1.0f / static_cast<float>(kPortraitAtlasDim);
        constexpr float kHalfPx = 0.5f * kInv;
        const float x0 = static_cast<float>(col * kPortraitDim) * kInv;
        const float y0 = static_cast<float>(row * kPortraitDim) * kInv;
        const float x1 = static_cast<float>((col + 1u) * kPortraitDim) * kInv;
        const float y1 = static_cast<float>((row + 1u) * kPortraitDim) * kInv;
        return PortraitTex{atlas_h, x0 + kHalfPx, y0 + kHalfPx, x1 - kHalfPx, y1 - kHalfPx};
    }

    void preload_portrait(const std::string& key) {
        if (key.empty()) return;
        std::lock_guard<std::mutex> lk(gpu_.portrait_mu_);
        auto& entry = gpu_.portraits_[key];
        if (entry.atlas_slot >= 0 || entry.disk_checked) return;
        entry.disk_checked = true;
        std::vector<uint8_t> rgba;
        if (load_portrait_from_disk(key, rgba)) {
            entry.rgba = std::move(rgba);
            entry.pending_upload = true;
        }
    }

    bool take_subject_frame(std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h) {
        std::lock_guard<std::mutex> lk(mu_);
        if (subject_frame_.empty()) return false;
        w = kViewportW;
        h = kViewportH;
        rgba = std::move(subject_frame_);
        subject_frame_.clear();
        return true;
    }

    bool request_screenshot(const std::string& output_path, bool subject = false) {
        if ((!subject && output_path.empty()) || !active_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> lk(mu_);
        if (subject && (!subject_only_.load() || !subject_frame_.empty())) return false;
        if (!gpu_.gpu_ready_ || gpu_.gpu_cache_.find(active_gpu_key_) == gpu_.gpu_cache_.end()) return false;
        if (shot_busy_) return false;
        shot_req_path_ = output_path;
        shot_req_pending_ = true;
        shot_busy_ = true;
        return true;
    }

    bool take_screenshot_result(ScreenshotResult& out) {
        std::lock_guard<std::mutex> lk(shot_result_mu_);
        if (!shot_result_ready_) return false;
        out = std::move(shot_result_);
        shot_result_ = {};
        shot_result_ready_ = false;
        return true;
    }

    void queue_portrait_bake(const ModelRequest& req) {
        if (req.key.empty() || req.model_path.empty()) return;
        {
            std::lock_guard<std::mutex> lk(gpu_.portrait_mu_);
            auto& entry = gpu_.portraits_[req.key];
            if (entry.atlas_slot >= 0 || entry.pending_upload || entry.bake_queued || entry.bake_failed) return;
            if (!entry.disk_checked) {
                entry.disk_checked = true;
                std::vector<uint8_t> rgba;
                if (load_portrait_from_disk(req.key, rgba)) {
                    entry.rgba = std::move(rgba);
                    entry.pending_upload = true;
                    return;
                }
            }
            entry.bake_queued = true;
        }
        bool wake = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (portrait_queue_.size() < 64) {
                portrait_queue_.push_back(req);
                wake = true;
            }
        }
        if (wake) cv_.notify_one();
    }

    void pump_portraits() {
        // Portrait uploads are now recorded asynchronously onto the studio's frame command buffer
        // into the single-descriptor 2560x2560 Portrait Atlas (zero ImGui descriptor churn, zero stalls).
    }

private:
    static std::unique_ptr<DecodedBundle> decode_bundle(const ModelRequest& req, uint64_t gen, bool include_attach) {
        auto bundle = std::make_unique<DecodedBundle>();
        bundle->key = req.key;
        bundle->req_gen = gen;
        bundle->lock_weapon_drawn_pose = req.lock_weapon_drawn_pose;
        bundle->hover_on_stage = req.hover_on_stage;
        bundle->is_character = ActorRigProfile::character_materials(req.model_path);
        bundle->main_part = decode_single_part(req.model_path, req.motion_path, req.clip_suffix,
                                               req.facial_motion_path);
        if (bundle->main_part) {
            compute_skinned_bounds(*bundle->main_part, bundle->bounds_min, bundle->bounds_max);
            const auto& part = *bundle->main_part;
            const auto rig = ActorRigProfile::resolve(req, part.model_mats.size() / 16u,
                [&](const char* name) { return ontos_find_bone(part.asset, name); });
            if (rig.head >= 0) {
                const auto* m = part.model_mats.data() + size_t(rig.head) * 16u;
                bundle->head_pos = {m[12], m[13], m[14]};
                bundle->has_head = true;
                bundle->head_bone_idx = rig.head;
                bundle->rest_head_pos = bundle->head_pos;
            }
            if (rig.track >= 0) {
                const auto* m = part.model_mats.data() + size_t(rig.track) * 16u;
                bundle->track_bone_idx = rig.track;
                bundle->rest_track_pos = {m[12], m[13], m[14]};
            }
            if (bundle->track_bone_idx < 0 && bundle->main_part->info.bone_count > 0 &&
                bundle->main_part->model_mats.size() >= 16u) {
                bundle->track_bone_idx = 0;
                const float* m = bundle->main_part->model_mats.data();
                bundle->rest_track_pos = {m[12], m[13], m[14]};
            }
            auto setup_attach = [&](DecodedAttach& dst, const std::string& mpath, const std::string& motpath,
                                    const std::string& csuf, const std::string& bone, const std::string& fbone,
                                    bool sheath_fb, bool mirror_left) {
                if (mpath.empty()) return;
                dst.part = decode_single_part(mpath, motpath, csuf);
                if (!dst.part) return;
                dst.mirror_sheath = mirror_left;
                int32_t sp_ref = ontos_find_bone(bundle->main_part->asset, "JU_spB");
                if (sp_ref < 0) sp_ref = ontos_find_bone(bundle->main_part->asset, "JU_spA");
                dst.ref_spine_idx = sp_ref;
                int32_t bi = !bone.empty() ? ontos_find_bone(bundle->main_part->asset, bone.c_str()) : -1;
                if (bi >= 0 && static_cast<size_t>(bi + 1) * 16u <= bundle->main_part->model_mats.size()) {
                    dst.bone_idx = bi;
                    dst.use_sheath_fallback = false;
                    std::memcpy(dst.xform.data(),
                                bundle->main_part->model_mats.data() + static_cast<size_t>(bi) * 16u, 64);
                } else if (sheath_fb) {
                    const char* fb = !fbone.empty() ? fbone.c_str() : "JU_spB";
                    int32_t sp = ontos_find_bone(bundle->main_part->asset, fb);
                    if (sp < 0) sp = ontos_find_bone(bundle->main_part->asset, "JU_spA");
                    int32_t hd = ontos_find_bone(bundle->main_part->asset, "JU_head");
                    dst.bone_idx = sp;
                    dst.sheath_head_idx = hd;
                    dst.use_sheath_fallback = (sp >= 0);
                    if (dst.use_sheath_fallback) {
                        dst.xform = compute_sheath_fallback_xform(
                            bundle->main_part->model_mats, sp, hd, mirror_left);
                    }
                }
            };

            if (include_attach) {
                if (req.dual_standalone_pair && !req.attach_l_model_path.empty()) {
                    // Side-by-side standalone dual-wield weapon showcase (main = R, attaches[1] = L)
                    auto& sec = bundle->attaches[1];
                    sec.part = decode_single_part(req.attach_l_model_path, req.attach_l_motion_path,
                                                  req.attach_l_clip_suffix);
                    if (sec.part) {
                        Vec3 smin{}, smax{};
                        compute_skinned_bounds(*sec.part, smin, smax);
                        const float mw = bundle->bounds_max.x - bundle->bounds_min.x;
                        const float sw = smax.x - smin.x;
                        const float shift = std::clamp(std::max(mw, sw) * 0.52f + 0.14f, 0.24f, 0.90f);
                        bundle->main_xform = mat4_identity();
                        bundle->main_xform[12] = shift;
                        sec.xform = mat4_identity();
                        sec.xform[12] = -shift;
                        sec.fixed_xform = true;
                        // Merge shifted AABBs so studio camera & pedestal frame both weapons cleanly.
                        bundle->bounds_min.x = std::min(bundle->bounds_min.x + shift, smin.x - shift);
                        bundle->bounds_max.x = std::max(bundle->bounds_max.x + shift, smax.x - shift);
                        bundle->bounds_min.y = std::min(bundle->bounds_min.y, smin.y);
                        bundle->bounds_max.y = std::max(bundle->bounds_max.y, smax.y);
                        bundle->bounds_min.z = std::min(bundle->bounds_min.z, smin.z);
                        bundle->bounds_max.z = std::max(bundle->bounds_max.z, smax.z);
                    }
                } else {
                    setup_attach(bundle->attaches[0], req.attach_model_path, req.attach_motion_path,
                                 req.attach_clip_suffix, req.attach_bone, req.attach_fallback_bone,
                                 req.attach_sheath_fallback, false);
                    setup_attach(bundle->attaches[1], req.attach_l_model_path, req.attach_l_motion_path,
                                 req.attach_l_clip_suffix, req.attach_l_bone, req.attach_l_fallback_bone,
                                 req.attach_l_sheath_fallback, true);
                }
            }
            bundle->ok = true;
        }
        return bundle;
    }

    void worker_loop() {
        for (;;) {
            ModelRequest req;
            uint64_t gen = 0;
            bool is_portrait_job = false;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this] {
                    return stop_worker_ || has_pending_req_ ||
                           (active_.load(std::memory_order_acquire) && !ready_portrait_decode_ && !portrait_queue_.empty());
                });
                if (stop_worker_) return;
                if (has_pending_req_) {
                    req = std::move(pending_req_);
                    has_pending_req_ = false;
                    gen = req_gen_.load(std::memory_order_acquire);
                } else {
                    req = std::move(portrait_queue_.front());
                    portrait_queue_.pop_front();
                    is_portrait_job = true;
                }
            }

            if (is_portrait_job) {
                bool already_done = false;
                {
                    std::lock_guard<std::mutex> plk(gpu_.portrait_mu_);
                    auto it = gpu_.portraits_.find(req.key);
                    if (it != gpu_.portraits_.end() && (it->second.atlas_slot >= 0 || it->second.pending_upload)) {
                        already_done = true;
                    }
                }
                if (already_done) continue;

                auto bundle = decode_bundle(req, 0, false);
                if (!bundle->ok || !bundle->main_part) {
                    std::lock_guard<std::mutex> plk(gpu_.portrait_mu_);
                    gpu_.portraits_[req.key].bake_failed = true;
                    continue;
                }
                std::lock_guard<std::mutex> lk(mu_);
                ready_portrait_decode_ = std::move(bundle);
                continue;
            }

            auto bundle = decode_bundle(req, gen, true);

            if (req_gen_.load(std::memory_order_acquire) != gen) continue;

            std::lock_guard<std::mutex> lk(mu_);
            if (req_gen_.load(std::memory_order_acquire) != gen) continue;
            ready_decode_ = std::move(bundle);
            dirty_.store(true, std::memory_order_release);
        }
    }

    void finish_screenshot_readback_if_ready(nxrt::gfx::Device& dev) {
        if (!shot_copy_in_flight_) return;
        if (++shot_wait_frames_ < kUboSlots + 1u) return;
        shot_copy_in_flight_ = false;
        std::string out_path;
        {
            std::lock_guard<std::mutex> lk(mu_);
            out_path = shot_active_path_;
            shot_active_path_.clear();
        }
        if (!gpu_.shot_readback_ || !gpu_.shot_readback_.mapped) {
            std::lock_guard<std::mutex> lk(mu_);
            shot_busy_ = false;
            return;
        }
        dev.invalidate_buffer(gpu_.shot_readback_);
        const auto* src = static_cast<const uint16_t*>(gpu_.shot_readback_.mapped);
        const size_t pixels = static_cast<size_t>(kViewportW) * kViewportH;
        std::vector<uint8_t> rgba(pixels * 4u);
        for (size_t i = 0; i < pixels; ++i) {
            rgba[i * 4u + 0u] = xc2::ui::studio_logic::fp16_srgb_to_u8(src[i * 4u + 0u]);
            rgba[i * 4u + 1u] = xc2::ui::studio_logic::fp16_srgb_to_u8(src[i * 4u + 1u]);
            rgba[i * 4u + 2u] = xc2::ui::studio_logic::fp16_srgb_to_u8(src[i * 4u + 2u]);
            rgba[i * 4u + 3u] = out_path.empty() ?
                xc2::ui::studio_logic::fp16_srgb_to_u8(src[i * 4u + 3u]) : 255u;
        }
        // Empty paths are reserved for in-memory subject snapshots. No file writer involved.
        if (out_path.empty()) {
            std::lock_guard<std::mutex> lk(mu_);
            subject_frame_ = std::move(rgba);
            shot_busy_ = false;
            return;
        }
        if (shot_writer_.joinable()) shot_writer_.join();
        shot_writer_ = std::thread([this, path = std::move(out_path), pixels_rgba = std::move(rgba)]() mutable {
            std::error_code ec;
            const auto p = std::filesystem::path(std::u8string(
                reinterpret_cast<const char8_t*>(path.data()), path.size()));
            if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
            const bool ok = nxrt::gfx::save_png_rgba(path, pixels_rgba.data(), kViewportW, kViewportH);
            if (ok) {
                NXLOG_I(kTag, "saved HUD-free Studio PNG (%ux%u) -> %s", kViewportW, kViewportH, path.c_str());
            } else {
                NXLOG_W(kTag, "failed to save Studio PNG -> %s", path.c_str());
            }
            {
                std::lock_guard<std::mutex> rlk(shot_result_mu_);
                shot_result_ = {ok, path};
                shot_result_ready_ = true;
            }
            {
                std::lock_guard<std::mutex> lk(mu_);
                shot_busy_ = false;
            }
        });
    }

    void record_screenshot_copy_if_pending(nxrt::gfx::Device& dev, VkCommandBuffer cb) {
        if (shot_copy_in_flight_ || !gpu_.rt_color_ || !gpu_.rt_in_read_layout_) return;
        std::string req_path;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!shot_req_pending_) return;
            shot_req_pending_ = false;
            req_path = std::move(shot_req_path_);
            shot_active_path_ = req_path;
        }
        if (!gpu_.shot_readback_) {
            const VkDeviceSize bytes = static_cast<VkDeviceSize>(kViewportW) * kViewportH * 8u;
            if (dev.create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  nxrt::gfx::MemoryUse::Readback, &gpu_.shot_readback_,
                                  "studio_shot_rb") != VK_SUCCESS) {
                NXLOG_W(kTag, "could not allocate studio screenshot readback buffer");
                {
                    std::lock_guard<std::mutex> rlk(shot_result_mu_);
                    if (!req_path.empty()) {
                        shot_result_ = {false, req_path};
                        shot_result_ready_ = true;
                    }
                }
                std::lock_guard<std::mutex> lk(mu_);
                shot_active_path_.clear();
                shot_busy_ = false;
                return;
            }
        }
        img_barrier(cb, gpu_.rt_color_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy reg = {};
        reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        reg.imageExtent = {kViewportW, kViewportH, 1};
        vkCmdCopyImageToBuffer(cb, gpu_.rt_color_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               gpu_.shot_readback_.buffer, 1, &reg);
        img_barrier(cb, gpu_.rt_color_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        shot_copy_in_flight_ = true;
        shot_wait_frames_ = 0;
    }

    void on_pre_canvas_render(nxrt::gfx::Device& dev, VkCommandBuffer cb, uint32_t slot) {
        if (shot_copy_in_flight_) {
            finish_screenshot_readback_if_ready(dev);
        }
        // Guardrail #1: zero GPU / CPU work when Quick Hub / Codex is not active!
        if (!active_.load(std::memory_order_acquire)) return;

        if (!gpu_.gpu_ready_) {
            if (!gpu_.init_gpu(dev)) return;
        }
        const uint64_t cur_frame = gpu_.portrait_frame_.fetch_add(1, std::memory_order_relaxed) + 1u;

        std::unique_ptr<DecodedBundle> ready;
        std::unique_ptr<DecodedBundle> ready_portrait;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (ready_decode_) ready = std::move(ready_decode_);
            else if (ready_portrait_decode_) ready_portrait = std::move(ready_portrait_decode_);
        }
        if (ready_portrait) {
            cv_.notify_one();
            bool skip = false;
            {
                std::lock_guard<std::mutex> plk(gpu_.portrait_mu_);
                auto it = gpu_.portraits_.find(ready_portrait->key);
                if (it != gpu_.portraits_.end() && (it->second.atlas_slot >= 0 || it->second.pending_upload)) skip = true;
            }
            if (!skip && ready_portrait->ok && ready_portrait->main_part) {
                GpuBundle tmp{};
                tmp.key = ready_portrait->key;
                tmp.bounds_min = ready_portrait->bounds_min;
                tmp.bounds_max = ready_portrait->bounds_max;
                tmp.head_pos = ready_portrait->head_pos;
                tmp.has_head = ready_portrait->has_head;
                if (gpu_.upload_gpu_part(dev, *ready_portrait->main_part, tmp.main_part, false, ready_portrait->is_character)) {
                    gpu_.capture_portrait_once(dev, tmp);
                } else {
                    std::lock_guard<std::mutex> plk(gpu_.portrait_mu_);
                    gpu_.portraits_[ready_portrait->key].bake_failed = true;
                }
                gpu_.destroy_gpu_part(dev, tmp.main_part);
            }
        }
        if (ready) {
            if (!ready->ok || !ready->main_part) {
                std::lock_guard<std::mutex> lk(mu_);
                loading_ = false;
                failed_ = true;
            } else {
                while (gpu_.gpu_cache_.size() >= kMaxResidentModels) {
                    auto oldest = gpu_.gpu_cache_.end();
                    for (auto it = gpu_.gpu_cache_.begin(); it != gpu_.gpu_cache_.end(); ++it) {
                        if (it->first == ready->key) continue;
                        if (oldest == gpu_.gpu_cache_.end() || it->second->last_use < oldest->second->last_use)
                            oldest = it;
                    }
                    if (oldest == gpu_.gpu_cache_.end()) break;
                    dev.wait_idle();
                    gpu_.destroy_gpu_part(dev, oldest->second->main_part);
                    for (auto& att : oldest->second->attaches) {
                        if (att.active) gpu_.destroy_gpu_part(dev, att.part);
                    }
                    gpu_.gpu_cache_.erase(oldest);
                }

                auto gb = std::make_unique<GpuBundle>();
                gb->key = ready->key;
                gb->last_use = ++gpu_.lru_clock_;
                gb->main_xform = ready->main_xform;
                gb->bounds_min = ready->bounds_min;
                gb->bounds_max = ready->bounds_max;
                gb->head_pos = ready->head_pos;
                gb->has_head = ready->has_head;
                gb->head_bone_idx = ready->head_bone_idx;
                gb->rest_head_pos = ready->rest_head_pos;
                gb->track_bone_idx = ready->track_bone_idx;
                gb->rest_track_pos = ready->rest_track_pos;
                gb->lock_weapon_drawn_pose = ready->lock_weapon_drawn_pose;
                gb->hover_on_stage = ready->hover_on_stage;
                gb->hover_phase = 0.f;
                if (gb->hover_on_stage) {
                    const Vec3 sz = gb->bounds_max - gb->bounds_min;
                    const float span = std::max(sz.y, std::max(sz.x, sz.z));
                    gb->hover_drop = std::clamp(span * 0.27f, 0.24f, 0.58f);
                }
                bool ok = gpu_.upload_gpu_part(dev, *ready->main_part, gb->main_part, true, ready->is_character);
                gb->is_rigged_actor = ok && ActorRigProfile::supports_pose(
                    gb->hover_on_stage, gb->main_part.bone_count, gb->track_bone_idx);
                int att_cnt = 0;
                if (ok) {
                    for (size_t ai = 0; ai < 2u; ++ai) {
                        auto& src_a = ready->attaches[ai];
                        auto& dst_a = gb->attaches[ai];
                        if (!src_a.part) continue;
                        dst_a.xform = src_a.xform;
                        dst_a.bone_idx = src_a.bone_idx;
                        dst_a.ref_spine_idx = src_a.ref_spine_idx;
                        dst_a.sheath_head_idx = src_a.sheath_head_idx;
                        dst_a.use_sheath_fallback = src_a.use_sheath_fallback;
                        dst_a.mirror_sheath = src_a.mirror_sheath;
                        dst_a.fixed_xform = src_a.fixed_xform;
                        dst_a.active = gpu_.upload_gpu_part(dev, *src_a.part, dst_a.part, true, false);
                        if (dst_a.active) ++att_cnt;
                    }
                }
                if (ok) {
                    classify_bundle_clips(*gb);
                    motion_.init_facial_state(*gb);
                    // Only auto-capture portrait for canonical list keys (skip #drawn/#sheath/#unarmed viewport stance variants).
                    const bool is_stance_variant =
                        gb->key.find("#drawn") != std::string::npos ||
                        gb->key.find("#sheath") != std::string::npos ||
                        gb->key.find("#unarmed") != std::string::npos;
                    if (!is_stance_variant) {
                        gpu_.capture_portrait_once(dev, *gb);
                    }
                    std::lock_guard<std::mutex> lk(mu_);
                    const std::string key = gb->key;
                    GpuBundle* ptr = gb.get();
                    gpu_.gpu_cache_[key] = std::move(gb);
                    active_gpu_key_ = key;
                    loading_ = false;
                    failed_ = false;
                    // Align rest_track_pos & rest_head_pos with the initial active entry's t=0 pose to avoid startup offset.
                    if (ptr->is_rigged_actor && ptr->active_entry >= 0) {
                        motion_.eval_bundle_pose_locked(*ptr);
                        if (ptr->has_facial) {
                            bool fch = false;
                            motion_.advance_facial_state_locked(*ptr, 0.016f, fch);
                            motion_.apply_facial_to_bundle_locked(*ptr);
                        }
                        if (ptr->track_bone_idx >= 0 &&
                            static_cast<size_t>(ptr->track_bone_idx + 1) * 16u <= ptr->main_part.cur_model_mats.size()) {
                            const float* m = ptr->main_part.cur_model_mats.data() + static_cast<size_t>(ptr->track_bone_idx) * 16u;
                            ptr->rest_track_pos = {m[12], m[13], m[14]};
                        }
                        if (ptr->head_bone_idx >= 0 &&
                            static_cast<size_t>(ptr->head_bone_idx + 1) * 16u <= ptr->main_part.cur_model_mats.size()) {
                            const float* hm = ptr->main_part.cur_model_mats.data() + static_cast<size_t>(ptr->head_bone_idx) * 16u;
                            ptr->rest_head_pos = {hm[12], hm[13], hm[14]};
                        }
                        ptr->live_raw_delta = {};
                        ptr->live_root_shift = {};
                        ptr->live_world_delta = {};
                        motion_.scan_clip_strike_apex_locked(*ptr);
                    }
                    if (!current_req_preserve_camera_) {
                        motion_.reset_follow_spring_locked();
                        motion_.apply_camera_for_active_mode_locked(*ptr, /*snap=*/true);
                    }
                    dirty_.store(true, std::memory_order_release);
                    uint32_t wpn_sync_cnt = 0;
                    for (const auto& att : ptr->attaches) {
                        if (att.active) wpn_sync_cnt += att.synced_clip_count;
                    }
                    NXLOG_I(kTag, "uploaded GPU model '%s' (verts=%u, texs=%zu, entries=%zu, attaches=%d, wpn_sync=%u, morphs=%u, fc=%u)",
                            key.c_str(), ptr->main_part.vert_count, ptr->main_part.textures.size(),
                            ptr->entries.size(), att_cnt, wpn_sync_cnt,
                            ptr->main_part.facial_info.morph_count,
                            ptr->main_part.facial_info.fc_bone_count);
                } else {
                    gpu_.destroy_gpu_part(dev, gb->main_part);
                    for (auto& att : gb->attaches) {
                        if (att.active) gpu_.destroy_gpu_part(dev, att.part);
                    }
                    std::lock_guard<std::mutex> lk(mu_);
                    loading_ = false;
                    failed_ = true;
                }
            }
        }

        // Stream up to 4 pending portraits into the single-descriptor Portrait Atlas on `cb`
        // BEFORE the static-model early exit so list thumbnails stay snappy even when paused.
        gpu_.record_portrait_uploads(dev, cb, slot % kUboSlots, cur_frame);

        // Guardrail #2: dirty-flag skip — 0.00 ms GPU cost when static!
        if (!dirty_.exchange(false, std::memory_order_acq_rel)) {
            record_screenshot_copy_if_pending(dev, cb);
            return;
        }

        Vec3 target{};
        Vec3 fixed_eye{};
        bool use_fixed_eye = false;
        float yaw = 0.f, pitch = 0.f, dist = 3.f, aspect = static_cast<float>(kViewportW) / static_cast<float>(kViewportH);
        StudioTheme cur_theme = StudioTheme::Obsidian;
        float cur_theme_time = 0.f;
        Vec3 foot_delta{};
        ExternalCamera ext_cam{};
        GpuBundle* active = nullptr;
        {
            std::lock_guard<std::mutex> lk(mu_);
            aspect = motion_.viewport_aspect_;
            cur_theme = motion_.theme_;
            cur_theme_time = motion_.theme_time_;
            ext_cam = motion_.ext_cam_;
            auto it = gpu_.gpu_cache_.find(active_gpu_key_);
            if (it != gpu_.gpu_cache_.end()) {
                active = it->second.get();
                active->last_use = ++gpu_.lru_clock_;
                if (motion_.camera_mode_ == CameraMode::Confront && motion_.confront_anchored_) {
                    use_fixed_eye = true;
                    fixed_eye = motion_.confront_eye_;
                    target = motion_.base_center_ + motion_.follow_offset_;
                    const Vec3 diff = fixed_eye - target;
                    const float dd = std::max(0.15f, std::sqrt(dot3(diff, diff)));
                    yaw = std::atan2(diff.x, diff.z);
                    pitch = std::asin(std::clamp(diff.y / dd, -0.95f, 0.95f));
                } else {
                    target = motion_.cam_target_ + motion_.follow_offset_;
                    yaw = motion_.cam_yaw_;
                    pitch = motion_.cam_pitch_;
                    dist = std::clamp(motion_.cam_dist_ + motion_.follow_dist_boost_, motion_.cam_min_dist_, motion_.cam_max_dist_ * 1.80f);
                }
            }
        }

        const uint32_t ubo_slot = slot % kUboSlots;
        const uint32_t ubo_off = ubo_slot * kUboStride;
        Mat4 main_xform = mat4_identity();
        std::array<Mat4, 2> attach_xforms = {mat4_identity(), mat4_identity()};
        std::array<bool, 2> attach_visible = {false, false};
        if (active) {
            std::lock_guard<std::mutex> lk(mu_);
            main_xform = active->main_xform;
            float hover_y = 0.f;
            if (active->hover_on_stage) {
                const float bob_amp = std::clamp(active->hover_drop * 0.10f, 0.018f, 0.045f);
                hover_y = std::sin(active->hover_phase) * bob_amp;
                main_xform[13] += hover_y;
            }
            const Vec3 root_shift = active->live_root_shift;
            main_xform[12] += root_shift.x;
            main_xform[14] += root_shift.z;
            foot_delta = active->live_world_delta;

            auto sync_bones = [&](GpuPart& gp) {
                if (gp.slot_bones_dirty[ubo_slot] && gp.bone_ssbo && !gp.cur_skin_mats.empty()) {
                    const size_t bytes = std::min<size_t>(gp.cur_skin_mats.size() * sizeof(float),
                                                          static_cast<size_t>(gp.bone_stride));
                    std::memcpy(static_cast<uint8_t*>(gp.bone_ssbo.mapped) + ubo_slot * gp.bone_stride,
                                gp.cur_skin_mats.data(), bytes);
                    dev.flush_buffer(gp.bone_ssbo);
                    gp.slot_bones_dirty[ubo_slot] = false;
                }
            };
            auto sync_morphs = [&](GpuPart& gp) {
                if (gp.vbo_stride > 0 && gp.slot_morphs_dirty[ubo_slot] && gp.vbo && !gp.morphed_verts.empty()) {
                    const VkDeviceSize slice_off =
                        static_cast<VkDeviceSize>(gp.facial_info.morph_vert_min) * sizeof(OntosVertex);
                    const size_t slice_bytes = gp.morphed_verts.size() * sizeof(OntosVertex);
                    std::memcpy(static_cast<uint8_t*>(gp.vbo.mapped) + ubo_slot * gp.vbo_stride + slice_off,
                                gp.morphed_verts.data(), slice_bytes);
                    dev.flush_buffer(gp.vbo);
                    gp.slot_morphs_dirty[ubo_slot] = false;
                }
            };
            sync_bones(active->main_part);
            sync_morphs(active->main_part);
            for (size_t ai = 0; ai < 2u; ++ai) {
                auto& att = active->attaches[ai];
                if (att.active) {
                    sync_bones(att.part);
                    attach_xforms[ai] = att.xform;
                    if (active->hover_on_stage && att.fixed_xform) {
                        attach_xforms[ai][13] += hover_y;
                    } else if (!att.fixed_xform) {
                        attach_xforms[ai][12] += root_shift.x;
                        attach_xforms[ai][14] += root_shift.z;
                    }
                    attach_visible[ai] = !att.hidden_pose;
                }
            }
            const Vec3 shadow_ctr = (active->bounds_min + active->bounds_max) * 0.5f
                                  + active->live_world_delta + Vec3{0.f, hover_y, 0.f};
            if (ext_cam.enabled) {
                Mat4 ev{}, ep{};
                std::memcpy(ev.data(), ext_cam.view, 64);
                std::memcpy(ep.data(), ext_cam.proj, 64);
                const Vec3 e_eye{ext_cam.eye_pos[0], ext_cam.eye_pos[1], ext_cam.eye_pos[2]};
                const Vec3 e_tgt{ext_cam.target_pos[0], ext_cam.target_pos[1], ext_cam.target_pos[2]};
                gpu_.write_camera_ubo_matrices(dev, ubo_slot, ev, ep, e_eye, e_tgt,
                                          ext_cam.yaw_hint, ext_cam.pitch_hint,
                                          &shadow_ctr, motion_.model_radius_, cur_theme, cur_theme_time);
            } else if (use_fixed_eye) {
                gpu_.write_camera_ubo_eye(dev, ubo_slot, fixed_eye, target, yaw, pitch, aspect,
                                     &shadow_ctr, motion_.model_radius_, cur_theme, cur_theme_time);
            } else {
                gpu_.write_camera_ubo(dev, ubo_slot, target, yaw, pitch, dist, aspect,
                                 &shadow_ctr, motion_.model_radius_, cur_theme, cur_theme_time);
            }
        } else {
            if (ext_cam.enabled) {
                Mat4 ev{}, ep{};
                std::memcpy(ev.data(), ext_cam.view, 64);
                std::memcpy(ep.data(), ext_cam.proj, 64);
                const Vec3 e_eye{ext_cam.eye_pos[0], ext_cam.eye_pos[1], ext_cam.eye_pos[2]};
                const Vec3 e_tgt{ext_cam.target_pos[0], ext_cam.target_pos[1], ext_cam.target_pos[2]};
                gpu_.write_camera_ubo_matrices(dev, ubo_slot, ev, ep, e_eye, e_tgt,
                                          ext_cam.yaw_hint, ext_cam.pitch_hint,
                                          nullptr, 0.f, cur_theme, cur_theme_time);
            } else {
                gpu_.write_camera_ubo(dev, ubo_slot, target, yaw, pitch, dist, aspect,
                                 nullptr, 0.f, cur_theme, cur_theme_time);
            }
        }

        gpu_.record_passes(cb, ubo_slot, ubo_off, active, main_xform, attach_xforms, attach_visible, foot_delta,
                           subject_only_.load());
        record_screenshot_copy_if_pending(dev, cb);
    }

    std::mutex mu_;
    std::condition_variable cv_;
    bool initialized_ = false;
    bool stop_worker_ = false;
    std::thread worker_;
    uint32_t hook_token_ = 0;

    std::atomic<bool> active_{false};
    std::atomic<bool> dirty_{false};
    std::atomic<bool> subject_only_{false};
    std::atomic<uint64_t> req_gen_{0};

    ModelRequest pending_req_;
    bool has_pending_req_ = false;
    std::unique_ptr<DecodedBundle> ready_decode_;
    std::deque<ModelRequest> portrait_queue_;
    std::unique_ptr<DecodedBundle> ready_portrait_decode_;
    std::string current_req_key_;
    bool current_req_preserve_camera_ = false;
    std::string active_gpu_key_;
    bool loading_ = false;
    bool failed_ = false;

    StudioMotion motion_{dirty_};
    StudioRenderer gpu_;

    bool shot_req_pending_ = false;
    std::vector<uint8_t> subject_frame_;
    bool shot_busy_ = false;
    bool shot_copy_in_flight_ = false;
    uint32_t shot_wait_frames_ = 0;
    std::string shot_req_path_;
    std::string shot_active_path_;
    std::thread shot_writer_;
    std::mutex shot_result_mu_;
    ScreenshotResult shot_result_{};
    bool shot_result_ready_ = false;
};

StudioState& studio() {
    static StudioState s;
    return s;
}

}  // namespace

void init() { studio().init(); }
void shutdown() { studio().shutdown(); }
void set_active(bool active) { studio().set_active(active); }
void tick(float dt_sec) { studio().tick(dt_sec); }
void request_model(const ModelRequest& req) { studio().request_model(req); }
void set_viewport_aspect(float aspect) { studio().set_viewport_aspect(aspect); }
void set_external_camera(const ExternalCamera& cam) { studio().set_external_camera(cam); }
void clear_external_camera() { studio().clear_external_camera(); }
void set_camera_preset(CameraPreset preset) { studio().set_camera_preset(preset); }
void set_subject_only(bool enabled) { studio().set_subject_only(enabled); }
void set_camera_mode(CameraMode mode) { studio().set_camera_mode(mode); }
void set_root_lock(bool locked) { studio().set_root_lock(locked); }
void toggle_root_lock() { studio().toggle_root_lock(); }
void set_studio_theme(StudioTheme theme) { studio().set_studio_theme(theme); }
void cycle_studio_theme(int delta) { studio().cycle_studio_theme(delta); }
void set_expression_mode(ExpressionMode mode) { studio().set_expression_mode(mode); }
void cycle_expression_mode(int delta) { studio().cycle_expression_mode(delta); }
void set_voice_lip_sync(bool speaking, float envelope_01, VoiceMood mood) {
    studio().set_voice_lip_sync(speaking, envelope_01, mood);
}
void reset_camera() { studio().reset_camera(); }
void orbit(float dyaw_rad, float dpitch_rad) { studio().orbit(dyaw_rad, dpitch_rad); }
void pan(float dright_norm, float dup_norm) { studio().pan(dright_norm, dup_norm); }
void zoom(float wheel_steps) { studio().zoom(wheel_steps); }
void toggle_anim_playing() { studio().toggle_anim_playing(); }
void set_anim_playing(bool playing) { studio().set_anim_playing(playing); }
void step_anim(int frames) { studio().step_anim(frames); }
void cycle_clip(int delta) { studio().cycle_clip(delta); }
void select_anim_category(AnimCategory cat) { studio().select_anim_category(cat); }
ViewportStatus status() { return studio().status(); }
PortraitTex portrait_texture(const std::string& key) { return studio().portrait_texture(key); }
void preload_portrait(const std::string& key) { studio().preload_portrait(key); }
void queue_portrait_bake(const ModelRequest& req) { studio().queue_portrait_bake(req); }
void pump_portraits() { studio().pump_portraits(); }

std::string make_key(const std::string& model_path, const std::string& attach_model_path) {
    return attach_model_path.empty() ? model_path : (model_path + "+" + attach_model_path);
}

bool request_screenshot(const std::string& output_path) { return studio().request_screenshot(output_path); }
bool request_subject_frame() { return studio().request_screenshot({}, true); }
bool take_subject_frame(std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h) {
    return studio().take_subject_frame(rgba, w, h);
}
bool take_screenshot_result(ScreenshotResult& out) { return studio().take_screenshot_result(out); }

}  // namespace xc2::studio
