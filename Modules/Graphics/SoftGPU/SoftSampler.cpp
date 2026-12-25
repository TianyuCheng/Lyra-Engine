#include "SoftSampler.h"

using namespace lyra;
using namespace lyra::softgpu;

SoftSampler::SoftSampler(const GPUSamplerDescriptor& descriptor)
    : desc(descriptor), label(descriptor.label)
{
}

static inline float wrap_coord_inline(float coord, GPUAddressMode mode)
{
    if (mode == GPUAddressMode::CLAMP_TO_EDGE) {
        return coord < 0.0f ? 0.0f : (coord > 1.0f ? 1.0f : coord);
    }
    if (mode == GPUAddressMode::REPEAT) {
        return coord - std::floor(coord);
    }
    if (mode == GPUAddressMode::MIRROR_REPEAT) {
        float t = std::fabs(coord);
        int   i = static_cast<int>(t);
        float f = t - static_cast<float>(i);
        return (i & 1) == 0 ? f : (1.0f - f);
    }
    return coord < 0.0f ? 0.0f : (coord > 1.0f ? 1.0f : coord);
}

static inline uint wrap_index_inline(int idx, int dim, GPUAddressMode mode)
{
    if (mode == GPUAddressMode::CLAMP_TO_EDGE) {
        return static_cast<uint>(idx < 0 ? 0 : (idx >= dim ? dim - 1 : idx));
    }
    if (mode == GPUAddressMode::REPEAT) {
        if (idx >= 0 && idx < dim) return static_cast<uint>(idx);
        idx = idx % dim;
        if (idx < 0) idx += dim;
        return static_cast<uint>(idx);
    }
    if (mode == GPUAddressMode::MIRROR_REPEAT) {
        if (idx >= 0 && idx < dim) return static_cast<uint>(idx);
        if (idx < 0) idx = -idx - 1;
        int m = idx % (2 * dim);
        if (m >= dim) m = 2 * dim - 1 - m;
        return static_cast<uint>(m);
    }
    return static_cast<uint>(idx < 0 ? 0 : (idx >= dim ? dim - 1 : idx));
}

float SoftSampler::wrap_coord(float coord, GPUAddressMode mode) const
{
    return wrap_coord_inline(coord, mode);
}

Vector4 SoftSampler::sample_2d_fast(const SoftTexture& tex, uint base_mip, uint mip_count, uint layer, float u, float v, float lod) const
{
    const float u_wrapped = wrap_coord_inline(u, desc.address_mode_u);
    const float v_wrapped = wrap_coord_inline(v, desc.address_mode_v);

    lod                 = std::clamp(lod, desc.lod_min_clamp, desc.lod_max_clamp);
    const uint  mip0    = static_cast<uint>(lod);
    const uint  mip1    = mip0 + 1;
    const float mip_f   = lod - static_cast<float>(mip0);
    const uint  max_mip = tex.mip_level_count - 1;

    auto sample_single_mip = [&](uint mip_idx) -> Vector4 {
        const uint  effective_mip = std::min(base_mip + mip_idx, max_mip);
        const auto& m             = tex.mips[effective_mip];
        const int   mw            = static_cast<int>(m.width);
        const int   mh            = static_cast<int>(m.height);

        if (desc.mag_filter == GPUFilterMode::NEAREST) {
            int  x  = static_cast<int>(std::floor(u_wrapped * static_cast<float>(mw)));
            int  y  = static_cast<int>(std::floor(v_wrapped * static_cast<float>(mh)));
            uint cx = static_cast<uint>(x < 0 ? 0 : (x >= mw ? mw - 1 : x));
            uint cy = static_cast<uint>(y < 0 ? 0 : (y >= mh ? mh - 1 : y));
            return tex.sample_mip_nearest(cx, cy, 0, effective_mip, layer);
        }

        const float px = u_wrapped * static_cast<float>(mw) - 0.5f;
        const float py = v_wrapped * static_cast<float>(mh) - 0.5f;

        const float fl_x = std::floor(px);
        const float fl_y = std::floor(py);
        const int   x0   = static_cast<int>(fl_x);
        const int   y0   = static_cast<int>(fl_y);
        const float fx   = px - fl_x;
        const float fy   = py - fl_y;

        uint cx0, cx1, cy0, cy1;
        if (x0 >= 0 && x0 + 1 < mw) {
            cx0 = static_cast<uint>(x0);
            cx1 = static_cast<uint>(x0 + 1);
        } else {
            cx0 = wrap_index_inline(x0, mw, desc.address_mode_u);
            cx1 = wrap_index_inline(x0 + 1, mw, desc.address_mode_u);
        }
        if (y0 >= 0 && y0 + 1 < mh) {
            cy0 = static_cast<uint>(y0);
            cy1 = static_cast<uint>(y0 + 1);
        } else {
            cy0 = wrap_index_inline(y0, mh, desc.address_mode_v);
            cy1 = wrap_index_inline(y0 + 1, mh, desc.address_mode_v);
        }

        return tex.sample_mip_bilinear(cx0, cx1, cy0, cy1, fx, fy, 0, effective_mip, layer);
    };

    if (desc.mipmap_filter == GPUMipmapFilterMode::LINEAR && mip1 < mip_count && mip_f > 1e-5f) {
        Vector4 s0 = sample_single_mip(mip0);
        Vector4 s1 = sample_single_mip(mip1);
        return s0 + (s1 - s0) * mip_f;
    }
    return sample_single_mip(mip0);
}

Vector4 SoftSampler::sample_3d_fast(const SoftTexture& tex, uint base_mip, uint mip_count, float u, float v, float w, float lod) const
{
    const float u_wrapped = wrap_coord_inline(u, desc.address_mode_u);
    const float v_wrapped = wrap_coord_inline(v, desc.address_mode_v);
    const float w_wrapped = wrap_coord_inline(w, desc.address_mode_w);

    lod                 = std::clamp(lod, desc.lod_min_clamp, desc.lod_max_clamp);
    const uint  mip0    = static_cast<uint>(lod);
    const uint  mip1    = mip0 + 1;
    const float mip_f   = lod - static_cast<float>(mip0);
    const uint  max_mip = tex.mip_level_count - 1;

    auto sample_single_mip = [&](uint mip_idx) -> Vector4 {
        const uint  effective_mip = std::min(base_mip + mip_idx, max_mip);
        const auto& m             = tex.mips[effective_mip];
        const int   mw            = static_cast<int>(m.width);
        const int   mh            = static_cast<int>(m.height);
        const int   md            = static_cast<int>(m.depth);

        if (desc.mag_filter == GPUFilterMode::NEAREST) {
            int  x  = static_cast<int>(std::floor(u_wrapped * static_cast<float>(mw)));
            int  y  = static_cast<int>(std::floor(v_wrapped * static_cast<float>(mh)));
            int  z  = static_cast<int>(std::floor(w_wrapped * static_cast<float>(md)));
            uint cx = static_cast<uint>(x < 0 ? 0 : (x >= mw ? mw - 1 : x));
            uint cy = static_cast<uint>(y < 0 ? 0 : (y >= mh ? mh - 1 : y));
            uint cz = static_cast<uint>(z < 0 ? 0 : (z >= md ? md - 1 : z));
            return tex.sample_mip_nearest(cx, cy, cz, effective_mip, 0);
        }

        const float px   = u_wrapped * static_cast<float>(mw) - 0.5f;
        const float py   = v_wrapped * static_cast<float>(mh) - 0.5f;
        const float pz   = w_wrapped * static_cast<float>(md) - 0.5f;
        const float fl_x = std::floor(px);
        const float fl_y = std::floor(py);
        const float fl_z = std::floor(pz);
        const int   x0   = static_cast<int>(fl_x);
        const int   y0   = static_cast<int>(fl_y);
        const int   z0   = static_cast<int>(fl_z);
        const float fx   = px - fl_x;
        const float fy   = py - fl_y;
        const float fz   = pz - fl_z;

        const uint cx0 = (x0 >= 0 && x0 + 1 < mw) ? static_cast<uint>(x0) : wrap_index_inline(x0, mw, desc.address_mode_u);
        const uint cx1 = (x0 >= 0 && x0 + 1 < mw) ? static_cast<uint>(x0 + 1) : wrap_index_inline(x0 + 1, mw, desc.address_mode_u);
        const uint cy0 = (y0 >= 0 && y0 + 1 < mh) ? static_cast<uint>(y0) : wrap_index_inline(y0, mh, desc.address_mode_v);
        const uint cy1 = (y0 >= 0 && y0 + 1 < mh) ? static_cast<uint>(y0 + 1) : wrap_index_inline(y0 + 1, mh, desc.address_mode_v);
        const uint cz0 = (z0 >= 0 && z0 + 1 < md) ? static_cast<uint>(z0) : wrap_index_inline(z0, md, desc.address_mode_w);
        const uint cz1 = (z0 >= 0 && z0 + 1 < md) ? static_cast<uint>(z0 + 1) : wrap_index_inline(z0 + 1, md, desc.address_mode_w);

        Vector4 s0 = tex.sample_mip_bilinear(cx0, cx1, cy0, cy1, fx, fy, cz0, effective_mip, 0);
        if (cz0 == cz1 || fz <= 1e-5f) {
            return s0;
        }
        Vector4 s1 = tex.sample_mip_bilinear(cx0, cx1, cy0, cy1, fx, fy, cz1, effective_mip, 0);
        return s0 + (s1 - s0) * fz;
    };

    if (desc.mipmap_filter == GPUMipmapFilterMode::LINEAR && mip1 < mip_count && mip_f > 1e-5f) {
        Vector4 s0 = sample_single_mip(mip0);
        Vector4 s1 = sample_single_mip(mip1);
        return s0 + (s1 - s0) * mip_f;
    }
    return sample_single_mip(mip0);
}

Vector4 SoftSampler::sample_2d(const SoftTexture& tex, const SoftTextureView& view, float u, float v, float lod) const
{
    return sample_2d_fast(tex, view.base_mip_level, view.mip_level_count, view.base_array_layer, u, v, lod);
}

Vector4 SoftSampler::sample_2d_grad_fast(const SoftTexture& tex, uint base_mip, uint mip_count, uint layer, float u, float v,
    float dudx, float dvdx, float dudy, float dvdy) const
{
    float w_tex = static_cast<float>(tex.extent.width);
    float h_tex = static_cast<float>(tex.extent.height);

    float du_dx = dudx * w_tex;
    float dv_dx = dvdx * h_tex;
    float du_dy = dudy * w_tex;
    float dv_dy = dvdy * h_tex;

    float A = du_dx * du_dx + dv_dx * dv_dx;
    float B = du_dy * du_dy + dv_dy * dv_dy;
    float C = du_dx * du_dy + dv_dx * dv_dy;

    float disc = std::sqrt(std::max(0.0f, (A - B) * (A - B) + 4.0f * C * C));
    float l1   = 0.5f * (A + B + disc);
    float l2   = 0.5f * std::max(0.0f, A + B - disc);

    if (desc.max_anisotropy <= 1 || l1 < 1e-6f) {
        float lod = (l1 > 1.0f) ? (0.5f * std::log2(l1)) : 0.0f;
        return sample_2d_fast(tex, base_mip, mip_count, layer, u, v, lod);
    }

    bool  is_major_x   = (A >= B);
    float len_major_sq = is_major_x ? A : B;
    float len_major    = std::sqrt(len_major_sq);

    float p_min = std::sqrt(l2);

    float max_aniso = static_cast<float>(desc.max_anisotropy);
    float aniso     = (p_min > 1e-6f) ? (len_major / p_min) : max_aniso;

    float len_minor;
    if (aniso > max_aniso) {
        aniso     = max_aniso;
        len_minor = len_major / aniso;
    } else {
        len_minor = p_min;
    }

    if (len_minor < 1.0f) {
        aniso     = std::max(1.0f, aniso * len_minor);
        len_minor = (aniso > 1e-6f) ? (len_major / aniso) : 1.0f;
    }

    float lod = std::max(0.0f, (len_minor > 1e-6f) ? std::log2(len_minor) : 0.0f);

    if (aniso <= 1.0f) {
        return sample_2d_fast(tex, base_mip, mip_count, layer, u, v, lod);
    }

    // Screen-aligned major axis direction
    float dir_u = is_major_x ? dudx : dudy;
    float dir_v = is_major_x ? dvdx : dvdy;

    auto sample_at = [&](int n) -> Vector4 {
        if (n <= 1) {
            return sample_2d_fast(tex, base_mip, mip_count, layer, u, v, lod);
        }
        Vector4 accum{0.0f};
        for (int i = 0; i < n; ++i) {
            float t        = (static_cast<float>(i) - (static_cast<float>(n) - 1.0f) * 0.5f) / static_cast<float>(n);
            float sample_u = u + t * dir_u;
            float sample_v = v + t * dir_v;
            accum += sample_2d_fast(tex, base_mip, mip_count, layer, sample_u, sample_v, lod);
        }
        return accum * (1.0f / static_cast<float>(n));
    };

    float n_exact = std::clamp(aniso, 1.0f, max_aniso);
    int   n_floor = static_cast<int>(std::floor(n_exact));
    int   n_ceil  = std::min(n_floor + 1, static_cast<int>(desc.max_anisotropy));

    if (n_floor == n_ceil) {
        return sample_at(n_floor);
    }
    float f = n_exact - static_cast<float>(n_floor);
    return glm::mix(sample_at(n_floor), sample_at(n_ceil), f);
}

Vector4 SoftSampler::sample_2d_grad(const SoftTexture& tex, const SoftTextureView& view, float u, float v,
    float dudx, float dvdx, float dudy, float dvdy) const
{
    return sample_2d_grad_fast(tex, view.base_mip_level, view.mip_level_count, view.base_array_layer, u, v, dudx, dvdx, dudy, dvdy);
}
