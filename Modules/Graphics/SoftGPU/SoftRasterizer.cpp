#include "SoftSampler.h"
#include "SoftRasterizer.h"
#include "SoftThreadPool.h"
#include "SoftShaderExecution.h"
#if defined(__AVX2__)
#include <immintrin.h>
#define LYRA_USE_AVX2 1
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#define LYRA_USE_NEON 1
#endif

using namespace lyra;
using namespace lyra::softgpu;

static SoftShadedVertex interpolate_vertex(const SoftShadedVertex& a, const SoftShadedVertex& b, float t)
{
    SoftShadedVertex v;
    v.position = glm::mix(a.position, b.position, t);
    v.color    = glm::mix(a.color, b.color, t);
    v.texcoord = glm::mix(a.texcoord, b.texcoord, t);
    v.normal   = glm::mix(a.normal, b.normal, t);
    v.extra    = glm::mix(a.extra, b.extra, t);
    for (int k = 0; k < 16; ++k) {
        v.varyings[k] = a.varyings[k] + t * (b.varyings[k] - a.varyings[k]);
    }
    return v;
}

static void project_vertex(SoftShadedVertex& v, const SoftViewport& vp)
{
    v.inv_w = (std::abs(v.position.w) > 1e-8f) ? (1.0f / v.position.w) : 1.0f;
    Vector3 ndc(v.position.x * v.inv_w, v.position.y * v.inv_w, v.position.z * v.inv_w);

    v.screen.x = (ndc.x + 1.0f) * 0.5f * vp.width + vp.x;
    v.screen.y = (-ndc.y + 1.0f) * 0.5f * vp.height + vp.y;
    v.screen.z = vp.min_depth + ndc.z * (vp.max_depth - vp.min_depth);
}

void SoftRasterizer::clip_and_project_triangle(const SoftShadedVertex& v0, const SoftShadedVertex& v1, const SoftShadedVertex& v2,
    const SoftViewport& vp, Vector<SoftRasterTriangle>& out_triangles)
{
    // clip against near plane W >= 0.0001f
    constexpr float near_plane = 0.0001f;

    const SoftShadedVertex* in_verts[3] = {&v0, &v1, &v2};
    bool                    inside[3]   = {
        v0.position.w >= near_plane,
        v1.position.w >= near_plane,
        v2.position.w >= near_plane,
    };

    int in_count = inside[0] + inside[1] + inside[2];
    if (in_count == 0) return; // completely behind near plane

    if (in_count == 3) {
        SoftRasterTriangle tri;
        tri.v0 = v0;
        tri.v1 = v1;
        tri.v2 = v2;
        project_vertex(tri.v0, vp);
        project_vertex(tri.v1, vp);
        project_vertex(tri.v2, vp);
        out_triangles.push_back(tri);
        return;
    }

    if (in_count == 1) {
        // 1 vertex inside, 2 outside -> 1 triangle
        int in_idx = inside[0] ? 0 : (inside[1] ? 1 : 2);
        int out0   = (in_idx + 1) % 3;
        int out1   = (in_idx + 2) % 3;

        float t0 = (near_plane - in_verts[in_idx]->position.w) / (in_verts[out0]->position.w - in_verts[in_idx]->position.w);
        float t1 = (near_plane - in_verts[in_idx]->position.w) / (in_verts[out1]->position.w - in_verts[in_idx]->position.w);

        SoftRasterTriangle tri;
        tri.v0 = *in_verts[in_idx];
        tri.v1 = interpolate_vertex(*in_verts[in_idx], *in_verts[out0], t0);
        tri.v2 = interpolate_vertex(*in_verts[in_idx], *in_verts[out1], t1);

        project_vertex(tri.v0, vp);
        project_vertex(tri.v1, vp);
        project_vertex(tri.v2, vp);
        out_triangles.push_back(tri);
    } else if (in_count == 2) {
        // 2 vertices inside, 1 outside -> quad split into 2 triangles
        int out_idx = !inside[0] ? 0 : (!inside[1] ? 1 : 2);
        int in0     = (out_idx + 1) % 3;
        int in1     = (out_idx + 2) % 3;

        float t0 = (near_plane - in_verts[in0]->position.w) / (in_verts[out_idx]->position.w - in_verts[in0]->position.w);
        float t1 = (near_plane - in_verts[in1]->position.w) / (in_verts[out_idx]->position.w - in_verts[in1]->position.w);

        SoftShadedVertex new0 = interpolate_vertex(*in_verts[in0], *in_verts[out_idx], t0);
        SoftShadedVertex new1 = interpolate_vertex(*in_verts[in1], *in_verts[out_idx], t1);

        SoftRasterTriangle tri1;
        tri1.v0 = *in_verts[in0];
        tri1.v1 = *in_verts[in1];
        tri1.v2 = new0;

        SoftRasterTriangle tri2;
        tri2.v0 = new0;
        tri2.v1 = *in_verts[in1];
        tri2.v2 = new1;

        project_vertex(tri1.v0, vp);
        project_vertex(tri1.v1, vp);
        project_vertex(tri1.v2, vp);

        project_vertex(tri2.v0, vp);
        project_vertex(tri2.v1, vp);
        project_vertex(tri2.v2, vp);

        out_triangles.push_back(tri1);
        out_triangles.push_back(tri2);
    }
}

static bool test_depth(float src_depth, float dst_depth, GPUCompareFunction comp)
{
    switch (comp) {
        case GPUCompareFunction::NEVER:
            return false;
        case GPUCompareFunction::LESS:
            return src_depth < dst_depth;
        case GPUCompareFunction::EQUAL:
            return std::abs(src_depth - dst_depth) < 5e-5f;
        case GPUCompareFunction::LESS_EQUAL:
            return src_depth <= dst_depth + 5e-5f;
        case GPUCompareFunction::GREATER:
            return src_depth > dst_depth;
        case GPUCompareFunction::NOT_EQUAL:
            return std::abs(src_depth - dst_depth) >= 5e-5f;
        case GPUCompareFunction::GREATER_EQUAL:
            return src_depth >= dst_depth - 5e-5f;
        case GPUCompareFunction::ALWAYS:
            return true;
        default:
            return true;
    }
}

static bool test_stencil(ubyte ref, ubyte val, ubyte read_mask, GPUCompareFunction comp)
{
    ubyte r = ref & read_mask;
    ubyte v = val & read_mask;
    switch (comp) {
        case GPUCompareFunction::NEVER:
            return false;
        case GPUCompareFunction::LESS:
            return r < v;
        case GPUCompareFunction::EQUAL:
            return r == v;
        case GPUCompareFunction::LESS_EQUAL:
            return r <= v;
        case GPUCompareFunction::GREATER:
            return r > v;
        case GPUCompareFunction::NOT_EQUAL:
            return r != v;
        case GPUCompareFunction::GREATER_EQUAL:
            return r >= v;
        case GPUCompareFunction::ALWAYS:
            return true;
        default:
            return true;
    }
}

static ubyte apply_stencil_op(GPUStencilOperation op, ubyte current, ubyte ref, ubyte write_mask)
{
    ubyte result = current;
    switch (op) {
        case GPUStencilOperation::KEEP:
            result = current;
            break;
        case GPUStencilOperation::ZERO:
            result = 0;
            break;
        case GPUStencilOperation::REPLACE:
            result = ref;
            break;
        case GPUStencilOperation::INVERT:
            result = ~current;
            break;
        case GPUStencilOperation::INCREMENT_CLAMP:
            result = (current == 255) ? 255 : (current + 1);
            break;
        case GPUStencilOperation::DECREMENT_CLAMP:
            result = (current == 0) ? 0 : (current - 1);
            break;
        case GPUStencilOperation::INCREMENT_WRAP:
            result = current + 1;
            break;
        case GPUStencilOperation::DECREMENT_WRAP:
            result = current - 1;
            break;
    }
    return static_cast<ubyte>((current & ~write_mask) | (result & write_mask));
}

static Vector4 apply_blend(const Vector4& src, const Vector4& dst, const GPUBlendState& blend)
{
    auto get_factor = [](GPUBlendFactor factor, const Vector4& s, const Vector4& d) -> Vector4 {
        switch (factor) {
            case GPUBlendFactor::ZERO:
                return Vector4(0.0f);
            case GPUBlendFactor::ONE:
                return Vector4(1.0f);
            case GPUBlendFactor::SRC:
                return s;
            case GPUBlendFactor::ONE_MINUS_SRC:
                return Vector4(1.0f) - s;
            case GPUBlendFactor::SRC_ALPHA:
                return Vector4(s.a);
            case GPUBlendFactor::ONE_MINUS_SRC_ALPHA:
                return Vector4(1.0f - s.a);
            case GPUBlendFactor::DST:
                return d;
            case GPUBlendFactor::ONE_MINUS_DST:
                return Vector4(1.0f) - d;
            case GPUBlendFactor::DST_ALPHA:
                return Vector4(d.a);
            case GPUBlendFactor::ONE_MINUS_DST_ALPHA:
                return Vector4(1.0f - d.a);
            default:
                return Vector4(1.0f);
        }
    };

    Vector4 src_rgb_f = get_factor(blend.color.src_factor, src, dst);
    Vector4 dst_rgb_f = get_factor(blend.color.dst_factor, src, dst);
    Vector4 src_a_f   = get_factor(blend.alpha.src_factor, src, dst);
    Vector4 dst_a_f   = get_factor(blend.alpha.dst_factor, src, dst);

    Vector3 rgb;
    if (blend.color.operation == GPUBlendOperation::ADD) {
        rgb = Vector3(src) * Vector3(src_rgb_f) + Vector3(dst) * Vector3(dst_rgb_f);
    } else if (blend.color.operation == GPUBlendOperation::SUBTRACT) {
        rgb = Vector3(src) * Vector3(src_rgb_f) - Vector3(dst) * Vector3(dst_rgb_f);
    } else if (blend.color.operation == GPUBlendOperation::REVERSE_SUBTRACT) {
        rgb = Vector3(dst) * Vector3(dst_rgb_f) - Vector3(src) * Vector3(src_rgb_f);
    } else if (blend.color.operation == GPUBlendOperation::MIN) {
        rgb = glm::min(Vector3(src), Vector3(dst));
    } else if (blend.color.operation == GPUBlendOperation::MAX) {
        rgb = glm::max(Vector3(src), Vector3(dst));
    } else {
        rgb = Vector3(src);
    }

    float alpha;
    if (blend.alpha.operation == GPUBlendOperation::ADD) {
        alpha = src.a * src_a_f.a + dst.a * dst_a_f.a;
    } else if (blend.alpha.operation == GPUBlendOperation::SUBTRACT) {
        alpha = src.a * src_a_f.a - dst.a * dst_a_f.a;
    } else if (blend.alpha.operation == GPUBlendOperation::REVERSE_SUBTRACT) {
        alpha = dst.a * dst_a_f.a - src.a * src_a_f.a;
    } else if (blend.alpha.operation == GPUBlendOperation::MIN) {
        alpha = std::min(src.a, dst.a);
    } else if (blend.alpha.operation == GPUBlendOperation::MAX) {
        alpha = std::max(src.a, dst.a);
    } else {
        alpha = src.a;
    }

    return Vector4(rgb, std::clamp(alpha, 0.0f, 1.0f));
}

void SoftRasterizer::rasterize_triangle(const SoftRasterTriangle& tri, const SoftRasterizerContext& ctx)
{
    rasterize_triangle_clamped_y(tri, ctx, INT32_MIN, INT32_MAX);
}

void SoftRasterizer::rasterize_triangle_clamped_y(const SoftRasterTriangle& tri, const SoftRasterizerContext& ctx, int32_t clamp_min_y, int32_t clamp_max_y)
{
    const auto& v0 = tri.v0;
    const auto& v1 = tri.v1;
    const auto& v2 = tri.v2;

    // backface culling
    float signed_area = (v1.screen.x - v0.screen.x) * (v2.screen.y - v0.screen.y) -
                        (v1.screen.y - v0.screen.y) * (v2.screen.x - v0.screen.x);

    bool is_screen_ccw = (signed_area < 0.0f);
    bool is_front      = is_screen_ccw;
    if (ctx.primitive.front_face == GPUFrontFace::CW) is_front = !is_front;

    if (ctx.primitive.cull_mode == GPUCullMode::BACK && !is_front) return;
    if (ctx.primitive.cull_mode == GPUCullMode::FRONT && is_front) return;

    auto is_top_left = [](const Vector2& a, const Vector2& b, bool is_ccw) -> bool {
        float dx = b.x - a.x;
        float dy = b.y - a.y;
        if (is_ccw) {
            return (dy > 0.0f) || (dy == 0.0f && dx < 0.0f);
        } else {
            return (dy < 0.0f) || (dy == 0.0f && dx > 0.0f);
        }
    };

    bool tl0 = is_top_left(Vector2(v1.screen.x, v1.screen.y), Vector2(v2.screen.x, v2.screen.y), is_screen_ccw);
    bool tl1 = is_top_left(Vector2(v2.screen.x, v2.screen.y), Vector2(v0.screen.x, v0.screen.y), is_screen_ccw);
    bool tl2 = is_top_left(Vector2(v0.screen.x, v0.screen.y), Vector2(v1.screen.x, v1.screen.y), is_screen_ccw);

    float inv_area = 1.0f / signed_area;

    // bounding box
    float min_x_f = std::min({v0.screen.x, v1.screen.x, v2.screen.x});
    float max_x_f = std::max({v0.screen.x, v1.screen.x, v2.screen.x});
    float min_y_f = std::min({v0.screen.y, v1.screen.y, v2.screen.y});
    float max_y_f = std::max({v0.screen.y, v1.screen.y, v2.screen.y});

    int32_t sc_x0 = ctx.scissor.x;
    int32_t sc_x1 = ctx.scissor.x + ctx.scissor.width;
    int32_t sc_y0 = ctx.scissor.y;
    int32_t sc_y1 = ctx.scissor.y + ctx.scissor.height;

    int32_t min_x = std::max(sc_x0, static_cast<int32_t>(std::floor(min_x_f)));
    int32_t max_x = std::min(sc_x1 - 1, static_cast<int32_t>(std::ceil(max_x_f)));
    int32_t min_y = std::max({sc_y0, static_cast<int32_t>(std::floor(min_y_f)), clamp_min_y});
    int32_t max_y = std::min({sc_y1 - 1, static_cast<int32_t>(std::ceil(max_y_f)), clamp_max_y});

    if (min_x > max_x || min_y > max_y) return;

    // linear edge equation setup (numerically stable relative to v0 to avoid catastrophic cancellation):
    // w0(px, py) = 1.0 + A0 * (px - x0) + B0 * (py - y0)
    // w1(px, py) = 0.0 + A1 * (px - x0) + B1 * (py - y0)
    // w2(px, py) = 0.0 + A2 * (px - x0) + B2 * (py - y0)
    float A0 = (v1.screen.y - v2.screen.y) * inv_area;
    float B0 = (v2.screen.x - v1.screen.x) * inv_area;

    float A1 = (v2.screen.y - v0.screen.y) * inv_area;
    float B1 = (v0.screen.x - v2.screen.x) * inv_area;

    float A2 = (v0.screen.y - v1.screen.y) * inv_area;
    float B2 = (v1.screen.x - v0.screen.x) * inv_area;

    // Cap non-top-left tie-break tolerance at 1e-7 (matching small/UI triangles)
    // while scaling down by ||grad w|| on huge near-clipped triangles to avoid seams.
    float bias0 = tl0 ? 0.0f : std::min(1e-7f, 1e-4f * std::hypot(A0, B0));
    float bias1 = tl1 ? 0.0f : std::min(1e-7f, 1e-4f * std::hypot(A1, B1));
    float bias2 = tl2 ? 0.0f : std::min(1e-7f, 1e-4f * std::hypot(A2, B2));

    // depth bias calculation
    float constant_factor = ctx.depth_stencil.depth_bias_constant != 0.0f
                                ? ctx.depth_stencil.depth_bias_constant
                                : static_cast<float>(ctx.depth_stencil.depth_bias);
    float slope_factor    = ctx.depth_stencil.depth_bias_slope_scale;
    float bias_clamp      = ctx.depth_stencil.depth_bias_clamp;

    float depth_bias_val = 0.0f;
    if (constant_factor != 0.0f || slope_factor != 0.0f) {
        // r is the minimum resolvable difference in the depth buffer
        float r = 1.1920929e-7f; // 2^-23 for 32-bit float
        if (ctx.depth_stencil_attachment) {
            auto fmt = ctx.depth_stencil_attachment->format;
            if (fmt == GPUTextureFormat::DEPTH16UNORM) {
                r = 1.0f / 65535.0f;
            } else if (fmt == GPUTextureFormat::DEPTH24PLUS || fmt == GPUTextureFormat::DEPTH24PLUS_STENCIL8) {
                r = 1.0f / 16777215.0f;
            }
        }

        // slope m = max(|dz/dx|, |dz/dy|)
        float dzdx = A0 * v0.screen.z + A1 * v1.screen.z + A2 * v2.screen.z;
        float dzdy = B0 * v0.screen.z + B1 * v1.screen.z + B2 * v2.screen.z;
        float m    = std::max(std::abs(dzdx), std::abs(dzdy));

        depth_bias_val = constant_factor * r + slope_factor * m;
        if (bias_clamp != 0.0f) {
            if (bias_clamp > 0.0f) {
                depth_bias_val = std::min(depth_bias_val, bias_clamp);
            } else {
                depth_bias_val = std::max(depth_bias_val, bias_clamp);
            }
        }
    }

    uint  const_varyings_mask = 0;
    float v0_var_w[16];
    float v1_var_w[16];
    float v2_var_w[16];
    for (int k = 0; k < 16; ++k) {
        if (std::memcmp(&v0.varyings[k], &v1.varyings[k], sizeof(float)) == 0 &&
            std::memcmp(&v1.varyings[k], &v2.varyings[k], sizeof(float)) == 0) {
            const_varyings_mask |= (1u << k);
        } else {
            v0_var_w[k] = v0.varyings[k] * v0.inv_w;
            v1_var_w[k] = v1.varyings[k] * v1.inv_w;
            v2_var_w[k] = v2.varyings[k] * v2.inv_w;
        }
    }

    const bool  has_depth           = (ctx.depth_stencil_attachment != nullptr);
    const bool  do_depth_test       = has_depth && (ctx.depth_stencil.depth_compare != GPUCompareFunction::ALWAYS);
    const bool  do_depth_write      = has_depth && ctx.depth_stencil.depth_write_enabled;
    const bool  is_depth32f         = has_depth && (ctx.depth_stencil_attachment->format == GPUTextureFormat::DEPTH32FLOAT);
    const bool  format_has_stencil  = has_depth &&
                                      (ctx.depth_stencil_attachment->format == GPUTextureFormat::DEPTH24PLUS_STENCIL8 ||
                                          ctx.depth_stencil_attachment->format == GPUTextureFormat::DEPTH32FLOAT_STENCIL8);
    const bool  do_stencil_test     = format_has_stencil && (ctx.depth_stencil.stencil_front.compare != GPUCompareFunction::ALWAYS);
    const bool  do_stencil_write    = format_has_stencil && (ctx.depth_stencil.stencil_write_mask != 0) &&
                                      (ctx.depth_stencil.stencil_front.fail_op != GPUStencilOperation::KEEP ||
                                          ctx.depth_stencil.stencil_front.depth_fail_op != GPUStencilOperation::KEEP ||
                                          ctx.depth_stencil.stencil_front.pass_op != GPUStencilOperation::KEEP);
    const bool  need_stencil        = do_stencil_test || do_stencil_write;
    const bool  has_colors          = !ctx.color_attachments.empty() || ctx.color_attachment != nullptr;
    const bool  has_fshader_func    = (ctx.fshader_func != nullptr);
    const bool  has_custom_fshader  = has_fshader_func || bool(ctx.fragment_shader_mrt) || bool(ctx.fragment_shader);
    const bool  need_legacy_attribs = !has_fshader_func && (has_colors || bool(ctx.fragment_shader_mrt) || bool(ctx.fragment_shader));
    const bool  has_depth_bias      = (depth_bias_val != 0.0f);
    const float min_d               = std::min(ctx.viewport.min_depth, ctx.viewport.max_depth);
    const float max_d               = std::max(ctx.viewport.min_depth, ctx.viewport.max_depth);

    Vector4 v0_col_w{}, v1_col_w{}, v2_col_w{};
    Vector4 v0_uv_w{}, v1_uv_w{}, v2_uv_w{};
    Vector4 v0_norm_w{}, v1_norm_w{}, v2_norm_w{};
    Vector4 v0_ext_w{}, v1_ext_w{}, v2_ext_w{};
    if (need_legacy_attribs) {
        v0_col_w  = v0.color * v0.inv_w;
        v1_col_w  = v1.color * v1.inv_w;
        v2_col_w  = v2.color * v2.inv_w;
        v0_uv_w   = v0.texcoord * v0.inv_w;
        v1_uv_w   = v1.texcoord * v1.inv_w;
        v2_uv_w   = v2.texcoord * v2.inv_w;
        v0_norm_w = v0.normal * v0.inv_w;
        v1_norm_w = v1.normal * v1.inv_w;
        v2_norm_w = v2.normal * v2.inv_w;
        v0_ext_w  = v0.extra * v0.inv_w;
        v1_ext_w  = v1.extra * v1.inv_w;
        v2_ext_w  = v2.extra * v2.inv_w;
    }

    float dD_dx = 0.0f, dD_dy = 0.0f;
    float dNu_dx = 0.0f, dNu_dy = 0.0f;
    float dNv_dx = 0.0f, dNv_dy = 0.0f;
    if (has_fshader_func) {
        float v0_u = v0.varyings[0], v0_v = v0.varyings[1];
        float v1_u = v1.varyings[0], v1_v = v1.varyings[1];
        float v2_u = v2.varyings[0], v2_v = v2.varyings[1];

        dD_dx = A0 * v0.inv_w + A1 * v1.inv_w + A2 * v2.inv_w;
        dD_dy = B0 * v0.inv_w + B1 * v1.inv_w + B2 * v2.inv_w;

        dNu_dx = A0 * (v0_u * v0.inv_w) + A1 * (v1_u * v1.inv_w) + A2 * (v2_u * v2.inv_w);
        dNu_dy = B0 * (v0_u * v0.inv_w) + B1 * (v1_u * v1.inv_w) + B2 * (v2_u * v2.inv_w);
        dNv_dx = A0 * (v0_v * v0.inv_w) + A1 * (v1_v * v1.inv_w) + A2 * (v2_v * v2.inv_w);
        dNv_dy = B0 * (v0_v * v0.inv_w) + B1 * (v1_v * v1.inv_w) + B2 * (v2_v * v2.inv_w);
    }

    // Precompute direct depth plane pointer for the common DEPTH32FLOAT format
    float* depth32_base      = nullptr;
    usize  depth32_row_elems = 0;
    uint   depth32_width     = 0;
    uint   depth32_height    = 0;
    if (is_depth32f && ctx.depth_layer < ctx.depth_stencil_attachment->array_layers && !ctx.depth_stencil_attachment->mips.empty()) {
        const auto& dm  = ctx.depth_stencil_attachment->mips[0];
        usize       off = dm.byte_offset + ctx.depth_layer * dm.layer_pitch;
        if (off < ctx.depth_stencil_attachment->data.size()) {
            depth32_base      = reinterpret_cast<float*>(ctx.depth_stencil_attachment->data.data() + off);
            depth32_row_elems = dm.row_pitch / sizeof(float);
            depth32_width     = dm.width;
            depth32_height    = dm.height;
        }
    }

    // Precompute direct color plane pointer for the common single-target unblended ALL-write-mask path
    SoftTexture* fast_color_tex   = nullptr;
    ubyte*       fast_color_base  = nullptr;
    usize        fast_color_pitch = 0;
    usize        fast_color_bpp   = 0;
    uint         fast_color_w     = 0;
    uint         fast_color_h     = 0;
    bool         fast_color_raw   = false;
    if (has_colors && (ctx.color_attachments.size() == 1 || (ctx.color_attachments.empty() && ctx.color_attachment != nullptr))) {
        SoftTexture* ctex   = !ctx.color_attachments.empty() ? ctx.color_attachments[0] : ctx.color_attachment;
        uint         clayer = (!ctx.color_attachments.empty() && !ctx.color_layers.empty()) ? ctx.color_layers[0] : ctx.color_layer;
        const auto&  ct     = (!ctx.color_targets.empty()) ? ctx.color_targets[0] : ctx.color_target;
        if (ctex && !ct.blend_enable && ct.write_mask == GPUColorWrite::ALL &&
            clayer < ctex->array_layers && !ctex->mips.empty()) {
            auto fmt = ctex->format;
            if (fmt != GPUTextureFormat::RG8UINT && fmt != GPUTextureFormat::RG8SINT &&
                fmt != GPUTextureFormat::R8UINT && fmt != GPUTextureFormat::R8SINT) {
                const auto& cm  = ctex->mips[0];
                usize       off = cm.byte_offset + clayer * cm.layer_pitch;
                if (off < ctex->data.size()) {
                    fast_color_tex   = ctex;
                    fast_color_base  = ctex->data.data() + off;
                    fast_color_pitch = cm.row_pitch;
                    fast_color_bpp   = ctex->bpp;
                    fast_color_w     = cm.width;
                    fast_color_h     = cm.height;
                    fast_color_raw   = (fmt == GPUTextureFormat::RGBA32UINT || fmt == GPUTextureFormat::RGBA32SINT || fmt == GPUTextureFormat::RGBA32FLOAT ||
                                        fmt == GPUTextureFormat::RG32UINT || fmt == GPUTextureFormat::RG32SINT || fmt == GPUTextureFormat::RG32FLOAT ||
                                        fmt == GPUTextureFormat::R32UINT || fmt == GPUTextureFormat::R32SINT || fmt == GPUTextureFormat::R32FLOAT);
                }
            }
        }
    }

    auto process_pixel = [&](int32_t x, int32_t y, float px, float py, float w0, float w1, float w2, float z, float w, float* depth_row, ubyte* color_row) {
        // apply depth bias
        float test_write_z = has_depth_bias ? std::clamp(z + depth_bias_val, min_d, max_d) : z;

        // depth test
        bool depth_passed = true;
        if (do_depth_test) {
            float current_depth = depth_row
                                      ? depth_row[x]
                                      : ctx.depth_stencil_attachment->read_depth(x, y, 0, ctx.depth_layer);
            if (!test_depth(test_write_z, current_depth, ctx.depth_stencil.depth_compare)) {
                depth_passed = false;
            }
        }

        // stencil test (only touch stencil buffer if stencil is enabled or written)
        ubyte curr_stencil = 0;
        if (need_stencil) {
            curr_stencil = ctx.depth_stencil_attachment->read_stencil(x, y, 0, ctx.depth_layer);
            if (do_stencil_test) {
                bool stencil_passed = test_stencil(static_cast<ubyte>(ctx.stencil_reference),
                    curr_stencil,
                    static_cast<ubyte>(ctx.depth_stencil.stencil_read_mask),
                    ctx.depth_stencil.stencil_front.compare);
                if (!stencil_passed) {
                    if (ctx.depth_stencil.stencil_write_mask != 0 &&
                        ctx.depth_stencil.stencil_front.fail_op != GPUStencilOperation::KEEP) {
                        ubyte new_val = apply_stencil_op(ctx.depth_stencil.stencil_front.fail_op,
                            curr_stencil,
                            static_cast<ubyte>(ctx.stencil_reference),
                            static_cast<ubyte>(ctx.depth_stencil.stencil_write_mask));
                        ctx.depth_stencil_attachment->write_stencil(x, y, new_val, 0, ctx.depth_layer);
                    }
                    return;
                }
            }
        }

        if (!depth_passed) {
            if (do_stencil_write &&
                ctx.depth_stencil.stencil_front.depth_fail_op != GPUStencilOperation::KEEP) {
                ubyte new_val = apply_stencil_op(ctx.depth_stencil.stencil_front.depth_fail_op,
                    curr_stencil,
                    static_cast<ubyte>(ctx.stencil_reference),
                    static_cast<ubyte>(ctx.depth_stencil.stencil_write_mask));
                ctx.depth_stencil_attachment->write_stencil(x, y, new_val, 0, ctx.depth_layer);
            }
            return;
        }

        // Fast path for depth-only passes with no fragment shader (e.g. shadow maps)
        if (!has_colors && !has_custom_fshader) {
            if (do_stencil_write && ctx.depth_stencil.stencil_front.pass_op != GPUStencilOperation::KEEP) {
                ubyte new_val = apply_stencil_op(ctx.depth_stencil.stencil_front.pass_op,
                    curr_stencil,
                    static_cast<ubyte>(ctx.stencil_reference),
                    static_cast<ubyte>(ctx.depth_stencil.stencil_write_mask));
                ctx.depth_stencil_attachment->write_stencil(x, y, new_val, 0, ctx.depth_layer);
            }
            if (do_depth_write) {
                if (depth_row) {
                    depth_row[x] = test_write_z;
                } else {
                    ctx.depth_stencil_attachment->write_depth(x, y, test_write_z, 0, ctx.depth_layer);
                }
            }
            return;
        }

        Vector4 out_colors[8];
        if (has_fshader_func) {
            FragmentShaderInput fin{};
            fin.position = Vector4(px, py, z, w);
            for (int k = 0; k < 16; ++k) {
                if (const_varyings_mask & (1u << k)) {
                    fin.varyings[k] = v0.varyings[k];
                } else {
                    fin.varyings[k] = (w0 * v0_var_w[k] + w1 * v1_var_w[k] + w2 * v2_var_w[k]) * w;
                }
            }

            float u_coord = fin.varyings[0];
            float v_coord = fin.varyings[1];

            float z_inv = (std::abs(w) > 1e-8f) ? (1.0f / w) : 1.0f;
            float Nu    = u_coord * z_inv;
            float Nv    = v_coord * z_inv;

            int32_t shift_x = (x & 1);
            int32_t shift_y = (y & 1);

            float z_inv_00 = z_inv - shift_x * dD_dx - shift_y * dD_dy;
            float w_00     = (std::abs(z_inv_00) > 1e-8f) ? (1.0f / z_inv_00) : 1.0f;
            float Nu_00    = Nu - shift_x * dNu_dx - shift_y * dNu_dy;
            float Nv_00    = Nv - shift_x * dNv_dx - shift_y * dNv_dy;

            float z_inv_10 = z_inv_00 + dD_dx;
            float w_10     = (std::abs(z_inv_10) > 1e-8f) ? (1.0f / z_inv_10) : 1.0f;
            float Nu_10    = Nu_00 + dNu_dx;
            float Nv_10    = Nv_00 + dNv_dx;

            float z_inv_01 = z_inv_00 + dD_dy;
            float w_01     = (std::abs(z_inv_01) > 1e-8f) ? (1.0f / z_inv_01) : 1.0f;
            float Nu_01    = Nu_00 + dNu_dy;
            float Nv_01    = Nv_00 + dNv_dy;

            float z_inv_11 = z_inv_00 + dD_dx + dD_dy;
            float w_11     = (std::abs(z_inv_11) > 1e-8f) ? (1.0f / z_inv_11) : 1.0f;
            float Nu_11    = Nu_00 + dNu_dx + dNu_dy;
            float Nv_11    = Nv_00 + dNv_dx + dNv_dy;

            float u_00 = Nu_00 * w_00, v_00 = Nv_00 * w_00;
            float u_10 = Nu_10 * w_10, v_10 = Nv_10 * w_10;
            float u_01 = Nu_01 * w_01, v_01 = Nv_01 * w_01;
            float u_11 = Nu_11 * w_11, v_11 = Nv_11 * w_11;

            float dudx = (shift_y == 0) ? (u_10 - u_00) : (u_11 - u_01);
            float dvdx = (shift_y == 0) ? (v_10 - v_00) : (v_11 - v_01);
            float dudy = (shift_x == 0) ? (u_01 - u_00) : (u_11 - u_10);
            float dvdy = (shift_x == 0) ? (v_01 - v_00) : (v_11 - v_10);

            ScopedPixelGradients scoped_gradients(dudx, dvdx, dudy, dvdy, x, y);

            std::memset(out_colors, 0, sizeof(out_colors));
            if (invoke_fragment_shader(ctx.fshader_func, fin, out_colors, ctx.uniform_state)) {
                return;
            }
            if (ctx.depth_offset != 0xFFFF) {
                test_write_z = *reinterpret_cast<const float*>(reinterpret_cast<const ubyte*>(out_colors) + ctx.depth_offset);
                if (has_depth) {
                    float current_depth = depth_row
                                              ? depth_row[x]
                                              : ctx.depth_stencil_attachment->read_depth(x, y, 0, ctx.depth_layer);
                    if (!test_depth(test_write_z, current_depth, ctx.depth_stencil.depth_compare)) {
                        if (do_stencil_write &&
                            ctx.depth_stencil.stencil_front.depth_fail_op != GPUStencilOperation::KEEP) {
                            ubyte new_val = apply_stencil_op(ctx.depth_stencil.stencil_front.depth_fail_op,
                                curr_stencil,
                                static_cast<ubyte>(ctx.stencil_reference),
                                static_cast<ubyte>(ctx.depth_stencil.stencil_write_mask));
                            ctx.depth_stencil_attachment->write_stencil(x, y, new_val, 0, ctx.depth_layer);
                        }
                        return;
                    }
                }
            }
        } else {
            SoftShadedVertex interp;
            interp.position = Vector4(px, py, z, w);
            interp.screen   = Vector3(px, py, z);
            interp.color    = (w0 * v0_col_w + w1 * v1_col_w + w2 * v2_col_w) * w;
            interp.texcoord = (w0 * v0_uv_w + w1 * v1_uv_w + w2 * v2_uv_w) * w;
            interp.normal   = (w0 * v0_norm_w + w1 * v1_norm_w + w2 * v2_norm_w) * w;
            interp.extra    = (w0 * v0_ext_w + w1 * v1_ext_w + w2 * v2_ext_w) * w;
            for (int k = 0; k < 16; ++k) {
                if (const_varyings_mask & (1u << k)) {
                    interp.varyings[k] = v0.varyings[k];
                } else {
                    interp.varyings[k] = (w0 * v0_var_w[k] + w1 * v1_var_w[k] + w2 * v2_var_w[k]) * w;
                }
            }

            out_colors[0] = interp.color;
            for (int i = 1; i < 8; ++i)
                out_colors[i] = Vector4(0.0f);
            if (ctx.color_targets.size() > 1) {
                for (usize i = 0; i < std::min(ctx.color_targets.size(), usize(4)); ++i) {
                    Vector4 c = *reinterpret_cast<const Vector4*>(&interp.varyings[i * 4]);
                    if (c.r != 0.0f || c.g != 0.0f || c.b != 0.0f || c.a != 0.0f) {
                        out_colors[i] = c;
                    } else {
                        out_colors[i] = interp.color;
                    }
                }
            }

            if (ctx.fragment_shader_mrt) {
                ctx.fragment_shader_mrt(interp, out_colors, 8);
            } else if (ctx.fragment_shader) {
                out_colors[0] = ctx.fragment_shader(interp);
            }
        }

        // write stencil
        if (do_stencil_write &&
            ctx.depth_stencil.stencil_front.pass_op != GPUStencilOperation::KEEP) {
            ubyte new_val = apply_stencil_op(ctx.depth_stencil.stencil_front.pass_op,
                curr_stencil,
                static_cast<ubyte>(ctx.stencil_reference),
                static_cast<ubyte>(ctx.depth_stencil.stencil_write_mask));
            ctx.depth_stencil_attachment->write_stencil(x, y, new_val, 0, ctx.depth_layer);
        }

        // write depth
        if (do_depth_write) {
            if (depth_row) {
                depth_row[x] = test_write_z;
            } else {
                ctx.depth_stencil_attachment->write_depth(x, y, test_write_z, 0, ctx.depth_layer);
            }
        }

        if (has_colors) {
            if (color_row) {
                ubyte* dst_ptr = color_row + static_cast<usize>(x) * fast_color_bpp;
                if (fast_color_raw) {
                    std::memcpy(dst_ptr, &out_colors[0], fast_color_bpp);
                } else {
                    fast_color_tex->write_texel_direct(dst_ptr, out_colors[0]);
                }
            } else if (!ctx.color_attachments.empty()) {
                for (usize i = 0; i < ctx.color_attachments.size(); ++i) {
                    auto tex   = ctx.color_attachments[i];
                    uint layer = (i < ctx.color_layers.size()) ? ctx.color_layers[i] : 0u;
                    if (!tex) continue;
                    const auto& ct = (i < ctx.color_targets.size()) ? ctx.color_targets[i] : ctx.color_target;
                    if (ct.write_mask.value == 0) continue;

                    Vector4 frag_color = out_colors[i];
                    Vector4 out_color  = frag_color;
                    if (ct.blend_enable) {
                        Vector4 dst = tex->read_rgba(x, y, 0, 0, layer);
                        out_color   = apply_blend(frag_color, dst, ct.blend);
                    }

                    if (ct.write_mask == GPUColorWrite::ALL) {
                        if (tex->format == GPUTextureFormat::RGBA32UINT ||
                            tex->format == GPUTextureFormat::RGBA32SINT ||
                            tex->format == GPUTextureFormat::RGBA32FLOAT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr) std::memcpy(ptr, &out_colors[i], 16);
                        } else if (tex->format == GPUTextureFormat::RG32UINT ||
                                   tex->format == GPUTextureFormat::RG32SINT ||
                                   tex->format == GPUTextureFormat::RG32FLOAT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr) std::memcpy(ptr, &out_colors[i], 8);
                        } else if (tex->format == GPUTextureFormat::R32UINT ||
                                   tex->format == GPUTextureFormat::R32SINT ||
                                   tex->format == GPUTextureFormat::R32FLOAT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr) std::memcpy(ptr, &out_colors[i], 4);
                        } else if (tex->format == GPUTextureFormat::RG8UINT ||
                                   tex->format == GPUTextureFormat::RG8SINT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr) {
                                const uint* u = reinterpret_cast<const uint*>(&out_colors[i]);
                                ptr[0]        = static_cast<ubyte>(u[0]);
                                ptr[1]        = static_cast<ubyte>(u[1]);
                            }
                        } else if (tex->format == GPUTextureFormat::R8UINT ||
                                   tex->format == GPUTextureFormat::R8SINT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr) *ptr = static_cast<ubyte>(reinterpret_cast<const uint*>(&out_colors[i])[0]);
                        } else {
                            tex->write_rgba(x, y, out_color, 0, 0, layer);
                        }
                    } else {
                        if (tex->format == GPUTextureFormat::RG8UINT ||
                            tex->format == GPUTextureFormat::RG8SINT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr) {
                                const uint* u = reinterpret_cast<const uint*>(&out_color);
                                if (ct.write_mask.contains(GPUColorWrite::RED)) {
                                    ptr[0] = static_cast<ubyte>(u[0]);
                                }
                                if (ct.write_mask.contains(GPUColorWrite::GREEN)) {
                                    ptr[1] = static_cast<ubyte>(u[1]);
                                }
                            }
                        } else if (tex->format == GPUTextureFormat::R8UINT ||
                                   tex->format == GPUTextureFormat::R8SINT) {
                            ubyte* ptr = tex->get_texel_ptr(x, y, 0, 0, layer);
                            if (ptr && ct.write_mask.contains(GPUColorWrite::RED)) {
                                *ptr = static_cast<ubyte>(reinterpret_cast<const uint*>(&out_color)[0]);
                            }
                        } else {
                            Vector4 cur = tex->read_rgba(x, y, 0, 0, layer);
                            if (ct.write_mask.contains(GPUColorWrite::RED)) cur.r = out_color.r;
                            if (ct.write_mask.contains(GPUColorWrite::GREEN)) cur.g = out_color.g;
                            if (ct.write_mask.contains(GPUColorWrite::BLUE)) cur.b = out_color.b;
                            if (ct.write_mask.contains(GPUColorWrite::ALPHA)) cur.a = out_color.a;
                            tex->write_rgba(x, y, cur, 0, 0, layer);
                        }
                    }
                }
            } else if (ctx.color_attachment && ctx.color_target.write_mask.value != 0) {
                Vector4 frag_color = out_colors[0];
                Vector4 out_color  = frag_color;
                if (ctx.color_target.blend_enable) {
                    Vector4 dst = ctx.color_attachment->read_rgba(x, y, 0, 0, ctx.color_layer);
                    out_color   = apply_blend(frag_color, dst, ctx.color_target.blend);
                }

                if (ctx.color_target.write_mask == GPUColorWrite::ALL) {
                    if (ctx.color_attachment->format == GPUTextureFormat::RGBA32UINT ||
                        ctx.color_attachment->format == GPUTextureFormat::RGBA32SINT ||
                        ctx.color_attachment->format == GPUTextureFormat::RGBA32FLOAT) {
                        ubyte* ptr = ctx.color_attachment->get_texel_ptr(x, y, 0, 0, ctx.color_layer);
                        if (ptr) std::memcpy(ptr, &out_colors[0], 16);
                    } else if (ctx.color_attachment->format == GPUTextureFormat::RG32UINT ||
                               ctx.color_attachment->format == GPUTextureFormat::RG32SINT ||
                               ctx.color_attachment->format == GPUTextureFormat::RG32FLOAT) {
                        ubyte* ptr = ctx.color_attachment->get_texel_ptr(x, y, 0, 0, ctx.color_layer);
                        if (ptr) std::memcpy(ptr, &out_colors[0], 8);
                    } else if (ctx.color_attachment->format == GPUTextureFormat::R32UINT ||
                               ctx.color_attachment->format == GPUTextureFormat::R32SINT ||
                               ctx.color_attachment->format == GPUTextureFormat::R32FLOAT) {
                        ubyte* ptr = ctx.color_attachment->get_texel_ptr(x, y, 0, 0, ctx.color_layer);
                        if (ptr) std::memcpy(ptr, &out_colors[0], 4);
                    } else {
                        ctx.color_attachment->write_rgba(x, y, out_color, 0, 0, ctx.color_layer);
                    }
                } else {
                    Vector4 cur = ctx.color_attachment->read_rgba(x, y, 0, 0, ctx.color_layer);
                    if (ctx.color_target.write_mask.contains(GPUColorWrite::RED)) cur.r = out_color.r;
                    if (ctx.color_target.write_mask.contains(GPUColorWrite::GREEN)) cur.g = out_color.g;
                    if (ctx.color_target.write_mask.contains(GPUColorWrite::BLUE)) cur.b = out_color.b;
                    if (ctx.color_target.write_mask.contains(GPUColorWrite::ALPHA)) cur.a = out_color.a;
                    ctx.color_attachment->write_rgba(x, y, cur, 0, 0, ctx.color_layer);
                }
            }
        }
    };

    for (int32_t y = min_y; y <= max_y; ++y) {
        float  py        = y + 0.5f;
        float  dy        = py - v0.screen.y;
        float  w0_row    = 1.0f + B0 * dy;
        float  w1_row    = B1 * dy;
        float  w2_row    = B2 * dy;
        float* depth_row = (depth32_base && y >= 0 && static_cast<uint>(y) < depth32_height &&
                               min_x >= 0 && static_cast<uint>(max_x) < depth32_width)
                               ? (depth32_base + static_cast<usize>(y) * depth32_row_elems)
                               : nullptr;
        ubyte* color_row = (fast_color_base && y >= 0 && static_cast<uint>(y) < fast_color_h &&
                               min_x >= 0 && static_cast<uint>(max_x) < fast_color_w)
                               ? (fast_color_base + static_cast<usize>(y) * fast_color_pitch)
                               : nullptr;

        int32_t x = min_x;
#if LYRA_USE_AVX2
        // AVX2 8-wide SIMD rasterization
        for (; x + 7 <= max_x; x += 8) {
            float  dx0     = (x + 0.5f) - v0.screen.x;
            __m256 v_steps = _mm256_setr_ps(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f);
            __m256 v_dx    = _mm256_add_ps(_mm256_set1_ps(dx0), v_steps);

            __m256 v_w0 = _mm256_add_ps(_mm256_set1_ps(w0_row), _mm256_mul_ps(_mm256_set1_ps(A0), v_dx));
            __m256 v_w1 = _mm256_add_ps(_mm256_set1_ps(w1_row), _mm256_mul_ps(_mm256_set1_ps(A1), v_dx));
            __m256 v_w2 = _mm256_add_ps(_mm256_set1_ps(w2_row), _mm256_mul_ps(_mm256_set1_ps(A2), v_dx));

            __m256 v_bias0 = _mm256_set1_ps(bias0);
            __m256 v_bias1 = _mm256_set1_ps(bias1);
            __m256 v_bias2 = _mm256_set1_ps(bias2);
            __m256 m0      = _mm256_cmp_ps(v_w0, v_bias0, _CMP_GE_OQ);
            __m256 m1      = _mm256_cmp_ps(v_w1, v_bias1, _CMP_GE_OQ);
            __m256 m2      = _mm256_cmp_ps(v_w2, v_bias2, _CMP_GE_OQ);
            __m256 in_mask = _mm256_and_ps(_mm256_and_ps(m0, m1), m2);

            int mask = _mm256_movemask_ps(in_mask);
            if (mask == 0) continue; // all 8 pixels outside triangle

            __m256 v_inv_w = _mm256_add_ps(_mm256_add_ps(
                                               _mm256_mul_ps(v_w0, _mm256_set1_ps(v0.inv_w)),
                                               _mm256_mul_ps(v_w1, _mm256_set1_ps(v1.inv_w))),
                _mm256_mul_ps(v_w2, _mm256_set1_ps(v2.inv_w)));

            __m256 v_w = _mm256_div_ps(_mm256_set1_ps(1.0f), v_inv_w);

            __m256 v_z = _mm256_add_ps(_mm256_add_ps(
                                           _mm256_mul_ps(v_w0, _mm256_set1_ps(v0.screen.z)),
                                           _mm256_mul_ps(v_w1, _mm256_set1_ps(v1.screen.z))),
                _mm256_mul_ps(v_w2, _mm256_set1_ps(v2.screen.z)));

            alignas(32) float ar_w0[8];
            alignas(32) float ar_w1[8];
            alignas(32) float ar_w2[8];
            alignas(32) float ar_z[8];
            alignas(32) float ar_w[8];

            _mm256_storeu_ps(ar_w0, v_w0);
            _mm256_storeu_ps(ar_w1, v_w1);
            _mm256_storeu_ps(ar_w2, v_w2);
            _mm256_storeu_ps(ar_z, v_z);
            _mm256_storeu_ps(ar_w, v_w);

            for (int k = 0; k < 8; ++k) {
                if (mask & (1 << k)) {
                    process_pixel(x + k, y, x + k + 0.5f, py, ar_w0[k], ar_w1[k], ar_w2[k], ar_z[k], ar_w[k], depth_row, color_row);
                }
            }
        }
#elif LYRA_USE_NEON
        // ARM64 NEON 4-wide SIMD rasterization
        static constexpr float kNeonSteps[4] = {0.0f, 1.0f, 2.0f, 3.0f};
        const float32x4_t      v_steps       = vld1q_f32(kNeonSteps);
        const float32x4_t      v_A0          = vdupq_n_f32(A0);
        const float32x4_t      v_A1          = vdupq_n_f32(A1);
        const float32x4_t      v_A2          = vdupq_n_f32(A2);
        const float32x4_t      v_w0_row      = vdupq_n_f32(w0_row);
        const float32x4_t      v_w1_row      = vdupq_n_f32(w1_row);
        const float32x4_t      v_w2_row      = vdupq_n_f32(w2_row);
        const float32x4_t      v_bias0       = vdupq_n_f32(bias0);
        const float32x4_t      v_bias1       = vdupq_n_f32(bias1);
        const float32x4_t      v_bias2       = vdupq_n_f32(bias2);
        const float32x4_t      v_inv_w0      = vdupq_n_f32(v0.inv_w);
        const float32x4_t      v_inv_w1      = vdupq_n_f32(v1.inv_w);
        const float32x4_t      v_inv_w2      = vdupq_n_f32(v2.inv_w);
        const float32x4_t      v_z0          = vdupq_n_f32(v0.screen.z);
        const float32x4_t      v_z1          = vdupq_n_f32(v1.screen.z);
        const float32x4_t      v_z2          = vdupq_n_f32(v2.screen.z);
        const float32x4_t      v_one         = vdupq_n_f32(1.0f);

        for (; x + 3 <= max_x; x += 4) {
            float       dx0  = (x + 0.5f) - v0.screen.x;
            float32x4_t v_dx = vaddq_f32(vdupq_n_f32(dx0), v_steps);

            float32x4_t v_w0 = vaddq_f32(v_w0_row, vmulq_f32(v_A0, v_dx));
            float32x4_t v_w1 = vaddq_f32(v_w1_row, vmulq_f32(v_A1, v_dx));
            float32x4_t v_w2 = vaddq_f32(v_w2_row, vmulq_f32(v_A2, v_dx));

            uint32x4_t m0      = vcgeq_f32(v_w0, v_bias0);
            uint32x4_t m1      = vcgeq_f32(v_w1, v_bias1);
            uint32x4_t m2      = vcgeq_f32(v_w2, v_bias2);
            uint32x4_t in_mask = vandq_u32(vandq_u32(m0, m1), m2);

            if (vmaxvq_u32(in_mask) == 0) continue; // all 4 pixels outside triangle

            float32x4_t v_inv_w = vaddq_f32(vaddq_f32(vmulq_f32(v_w0, v_inv_w0), vmulq_f32(v_w1, v_inv_w1)), vmulq_f32(v_w2, v_inv_w2));
            float32x4_t v_w     = vdivq_f32(v_one, v_inv_w);
            float32x4_t v_z     = vaddq_f32(vaddq_f32(vmulq_f32(v_w0, v_z0), vmulq_f32(v_w1, v_z1)), vmulq_f32(v_w2, v_z2));

            alignas(16) float ar_w0[4];
            alignas(16) float ar_w1[4];
            alignas(16) float ar_w2[4];
            alignas(16) float ar_z[4];
            alignas(16) float ar_w[4];
            alignas(16) uint  ar_mask[4];

            vst1q_f32(ar_w0, v_w0);
            vst1q_f32(ar_w1, v_w1);
            vst1q_f32(ar_w2, v_w2);
            vst1q_f32(ar_z, v_z);
            vst1q_f32(ar_w, v_w);
            vst1q_u32(ar_mask, in_mask);

            for (int k = 0; k < 4; ++k) {
                if (ar_mask[k]) {
                    process_pixel(x + k, y, x + k + 0.5f, py, ar_w0[k], ar_w1[k], ar_w2[k], ar_z[k], ar_w[k], depth_row, color_row);
                }
            }
        }
#endif

        // scalar fallback for remaining pixels
        for (; x <= max_x; ++x) {
            float dx = (x + 0.5f) - v0.screen.x;
            float w0 = A0 * dx + w0_row;
            float w1 = A1 * dx + w1_row;
            float w2 = A2 * dx + w2_row;

            if (w0 >= bias0 && w1 >= bias1 && w2 >= bias2) {
                float z_inv = w0 * v0.inv_w + w1 * v1.inv_w + w2 * v2.inv_w;
                float w     = (std::abs(z_inv) > 1e-8f) ? (1.0f / z_inv) : 1.0f;
                float z     = w0 * v0.screen.z + w1 * v1.screen.z + w2 * v2.screen.z;
                process_pixel(x, y, x + 0.5f, py, w0, w1, w2, z, w, depth_row, color_row);
            }
        }
    }
}

void SoftRasterizer::rasterize_triangles(std::span<const SoftRasterTriangle> triangles, const SoftRasterizerContext& ctx, SoftThreadPool* pool)
{
    if (triangles.empty()) return;

    if (!pool || pool->thread_count() <= 1) {
        for (const auto& tri : triangles) {
            rasterize_triangle(tri, ctx);
        }
        return;
    }

    uint height = 0;
    if (ctx.color_attachment) {
        height = ctx.color_attachment->extent.height;
    } else if (!ctx.color_attachments.empty() && ctx.color_attachments[0]) {
        height = ctx.color_attachments[0]->extent.height;
    } else if (ctx.depth_stencil_attachment) {
        height = ctx.depth_stencil_attachment->extent.height;
    } else {
        height = static_cast<uint>(ctx.viewport.height);
    }

    if (height == 0) return;

    const int32_t sc_x0 = ctx.scissor.x;
    const int32_t sc_x1 = ctx.scissor.x + ctx.scissor.width;
    const int32_t sc_y0 = std::max(0, ctx.scissor.y);
    const int32_t sc_y1 = std::min(static_cast<int32_t>(height), ctx.scissor.y + ctx.scissor.height);
    if (sc_x0 >= sc_x1 || sc_y0 >= sc_y1) return;

    // For small primitive counts (e.g. fullscreen passes, UI quads, LUT precomputes),
    // parallelize based on total screen-space bounding-box area instead of triangle count.
    if (triangles.size() <= 32) {
        ulong   total_area = 0;
        int32_t min_y_all  = sc_y1;
        int32_t max_y_all  = sc_y0 - 1;
        for (const auto& tri : triangles) {
            float   tx0 = std::min({tri.v0.screen.x, tri.v1.screen.x, tri.v2.screen.x});
            float   tx1 = std::max({tri.v0.screen.x, tri.v1.screen.x, tri.v2.screen.x});
            float   ty0 = std::min({tri.v0.screen.y, tri.v1.screen.y, tri.v2.screen.y});
            float   ty1 = std::max({tri.v0.screen.y, tri.v1.screen.y, tri.v2.screen.y});
            int32_t ix0 = std::max(sc_x0, static_cast<int32_t>(std::floor(tx0)));
            int32_t ix1 = std::min(sc_x1 - 1, static_cast<int32_t>(std::ceil(tx1)));
            int32_t iy0 = std::max(sc_y0, static_cast<int32_t>(std::floor(ty0)));
            int32_t iy1 = std::min(sc_y1 - 1, static_cast<int32_t>(std::ceil(ty1)));
            if (ix0 <= ix1 && iy0 <= iy1) {
                total_area += static_cast<ulong>(ix1 - ix0 + 1) * static_cast<ulong>(iy1 - iy0 + 1);
                min_y_all = std::min(min_y_all, iy0);
                max_y_all = std::max(max_y_all, iy1);
            }
        }

        if (max_y_all < min_y_all) return;

        constexpr ulong PARALLEL_AREA_THRESHOLD = 4096;
        if (total_area < PARALLEL_AREA_THRESHOLD) {
            for (const auto& tri : triangles) {
                rasterize_triangle(tri, ctx);
            }
            return;
        }

        const int32_t  span_h      = max_y_all - min_y_all + 1;
        constexpr uint BAND_HEIGHT = 16;
        uint           num_bands   = (static_cast<uint>(span_h) + BAND_HEIGHT - 1) / BAND_HEIGHT;
        if (num_bands <= 1) {
            for (const auto& tri : triangles) {
                rasterize_triangle(tri, ctx);
            }
            return;
        }

        pool->parallel_for(num_bands, [&](uint b) {
            int32_t y0 = min_y_all + static_cast<int32_t>(b * BAND_HEIGHT);
            int32_t y1 = std::min(max_y_all, y0 + static_cast<int32_t>(BAND_HEIGHT) - 1);
            for (const auto& tri : triangles) {
                rasterize_triangle_clamped_y(tri, ctx, y0, y1);
            }
        });
        return;
    }

    constexpr uint BAND_HEIGHT = 16;
    uint           num_bands   = (height + BAND_HEIGHT - 1) / BAND_HEIGHT;

    static thread_local Vector<Vector<uint>> tls_bins;
    Vector<Vector<uint>>&                    bins = tls_bins;
    if (bins.size() < num_bands) {
        bins.resize(num_bands);
    }
    for (uint b = 0; b < num_bands; ++b) {
        bins[b].clear();
    }

    for (uint i = 0; i < triangles.size(); ++i) {
        const auto& tri     = triangles[i];
        float       min_y_f = std::min({tri.v0.screen.y, tri.v1.screen.y, tri.v2.screen.y});
        float       max_y_f = std::max({tri.v0.screen.y, tri.v1.screen.y, tri.v2.screen.y});
        if (max_y_f < static_cast<float>(sc_y0) || min_y_f >= static_cast<float>(sc_y1)) continue;

        int32_t b_start = std::clamp(static_cast<int32_t>(std::floor(min_y_f)) / static_cast<int32_t>(BAND_HEIGHT), 0, static_cast<int32_t>(num_bands) - 1);
        int32_t b_end   = std::clamp(static_cast<int32_t>(std::ceil(max_y_f)) / static_cast<int32_t>(BAND_HEIGHT), 0, static_cast<int32_t>(num_bands) - 1);

        for (int32_t b = b_start; b <= b_end; ++b) {
            bins[b].push_back(i);
        }
    }

    pool->parallel_for(num_bands, [&bins, &triangles, &ctx, height](uint b) {
        if (bins[b].empty()) return;
        int32_t y0 = static_cast<int32_t>(b * BAND_HEIGHT);
        int32_t y1 = std::min(static_cast<int32_t>(height - 1), static_cast<int32_t>((b + 1) * BAND_HEIGHT - 1));

        for (uint tri_idx : bins[b]) {
            rasterize_triangle_clamped_y(triangles[tri_idx], ctx, y0, y1);
        }
    });
}
