#include <cstring>
#include <glm/gtc/packing.hpp>

#include "SoftSampler.h"
#include "SoftTexture.h"
#include "SoftThreadPool.h"

#if defined(__AVX2__)
#include <immintrin.h>
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

using namespace lyra;
using namespace lyra::softgpu;

static inline Vector4 unpack_rgba16f(const ushort* h)
{
#if defined(__AVX2__)
    __m128i           v16 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(h));
    __m128            v32 = _mm_cvtph_ps(v16);
    alignas(16) float f[4];
    _mm_store_ps(f, v32);
    return Vector4(f[0], f[1], f[2], f[3]);
#elif (defined(__ARM_NEON) || defined(_M_ARM64)) && !defined(_MSC_VER)
    float16x4_t       v16 = vld1_f16(reinterpret_cast<const __fp16*>(h));
    float32x4_t       v32 = vcvt_f32_f16(v16);
    alignas(16) float f[4];
    vst1q_f32(f, v32);
    return Vector4(f[0], f[1], f[2], f[3]);
#else
    return Vector4(
        glm::unpackHalf1x16(h[0]),
        glm::unpackHalf1x16(h[1]),
        glm::unpackHalf1x16(h[2]),
        glm::unpackHalf1x16(h[3]));
#endif
}

static inline void pack_rgba16f(ushort* h, const Vector4& c)
{
#if defined(__AVX2__)
    __m128  v32 = _mm_setr_ps(c.r, c.g, c.b, c.a);
    __m128i v16 = _mm_cvtps_ph(v32, _MM_FROUND_TO_NEAREST_INT);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(h), v16);
#elif (defined(__ARM_NEON) || defined(_M_ARM64)) && !defined(_MSC_VER)
    alignas(16) float f[4] = {c.r, c.g, c.b, c.a};
    float32x4_t       v32  = vld1q_f32(f);
    float16x4_t       v16  = vcvt_f16_f32(v32);
    vst1_f16(reinterpret_cast<__fp16*>(h), v16);
#else
    h[0] = glm::packHalf1x16(c.r);
    h[1] = glm::packHalf1x16(c.g);
    h[2] = glm::packHalf1x16(c.b);
    h[3] = glm::packHalf1x16(c.a);
#endif
}

static inline bool is_direct_rw_format(GPUTextureFormat format)
{
    switch (format) {
        case GPUTextureFormat::RGBA32FLOAT:
        case GPUTextureFormat::RGBA32UINT:
        case GPUTextureFormat::RGBA32SINT:
        case GPUTextureFormat::RG32FLOAT:
        case GPUTextureFormat::RG32UINT:
        case GPUTextureFormat::RG32SINT:
        case GPUTextureFormat::R32FLOAT:
        case GPUTextureFormat::R32UINT:
        case GPUTextureFormat::R32SINT:
            return true;
        default:
            return false;
    }
}

static void fill_pattern_rect(ubyte* base, usize width, usize height, usize depth, usize row_pitch, usize bpp, const ubyte* pattern)
{
    if (width == 0 || height == 0 || depth == 0 || bpp == 0) return;

    bool all_same_byte = true;
    for (usize i = 1; i < bpp; ++i) {
        if (pattern[i] != pattern[0]) {
            all_same_byte = false;
            break;
        }
    }

    const usize slice_pitch = row_pitch * height;
    if (all_same_byte) {
        std::memset(base, pattern[0], slice_pitch * depth);
        return;
    }

    // Fill row 0 once
    if (bpp == 4) {
        uint v;
        std::memcpy(&v, pattern, 4);
        std::fill_n(reinterpret_cast<uint*>(base), width, v);
    } else if (bpp == 8) {
        ulong v;
        std::memcpy(&v, pattern, 8);
        std::fill_n(reinterpret_cast<ulong*>(base), width, v);
    } else if (bpp == 2) {
        ushort v;
        std::memcpy(&v, pattern, 2);
        std::fill_n(reinterpret_cast<ushort*>(base), width, v);
    } else if (bpp == 1) {
        std::memset(base, pattern[0], width);
    } else {
        for (usize x = 0; x < width; ++x) {
            std::memcpy(base + x * bpp, pattern, bpp);
        }
    }

    // Replicate row 0 to remaining rows of slice 0
    for (usize y = 1; y < height; ++y) {
        std::memcpy(base + y * row_pitch, base, row_pitch);
    }

    // Replicate slice 0 to remaining slices
    for (usize z = 1; z < depth; ++z) {
        std::memcpy(base + z * slice_pitch, base, slice_pitch);
    }
}

static void dir_to_cube_face_uv(float dx, float dy, float dz, uint& out_face, float& out_u, float& out_v)
{
    float ax = std::fabs(dx);
    float ay = std::fabs(dy);
    float az = std::fabs(dz);
    float ma = 1.0f;
    float sc = 0.0f;
    float tc = 0.0f;

    if (ax >= ay && ax >= az) {
        ma = std::max(ax, 1e-6f);
        if (dx >= 0.0f) {
            out_face = 0;
            sc       = -dz;
            tc       = -dy;
        } else {
            out_face = 1;
            sc       = dz;
            tc       = -dy;
        }
    } else if (ay >= ax && ay >= az) {
        ma = std::max(ay, 1e-6f);
        if (dy >= 0.0f) {
            out_face = 2;
            sc       = dx;
            tc       = dz;
        } else {
            out_face = 3;
            sc       = dx;
            tc       = -dz;
        }
    } else {
        ma = std::max(az, 1e-6f);
        if (dz >= 0.0f) {
            out_face = 4;
            sc       = dx;
            tc       = -dy;
        } else {
            out_face = 5;
            sc       = -dx;
            tc       = -dy;
        }
    }

    out_u = 0.5f * (sc / ma + 1.0f);
    out_v = 0.5f * (tc / ma + 1.0f);
}

static usize get_bytes_per_pixel(GPUTextureFormat format)
{
    switch (format) {
        case GPUTextureFormat::R8UNORM:
        case GPUTextureFormat::R8UINT:
            return 1;
        case GPUTextureFormat::RG8UNORM:
        case GPUTextureFormat::RG8UINT:
        case GPUTextureFormat::R16UINT:
        case GPUTextureFormat::DEPTH16UNORM:
            return 2;
        case GPUTextureFormat::RGBA8UNORM:
        case GPUTextureFormat::RGBA8UNORM_SRGB:
        case GPUTextureFormat::BGRA8UNORM:
        case GPUTextureFormat::BGRA8UNORM_SRGB:
        case GPUTextureFormat::R32FLOAT:
        case GPUTextureFormat::R32UINT:
        case GPUTextureFormat::R32SINT:
        case GPUTextureFormat::RG16FLOAT:
        case GPUTextureFormat::RG11B10UFLOAT:
        case GPUTextureFormat::DEPTH32FLOAT:
        case GPUTextureFormat::DEPTH24PLUS_STENCIL8:
            return 4;
        case GPUTextureFormat::RGBA16FLOAT:
        case GPUTextureFormat::RGBA16UNORM:
        case GPUTextureFormat::RGBA16SNORM:
        case GPUTextureFormat::RG32FLOAT:
        case GPUTextureFormat::RG32UINT:
        case GPUTextureFormat::RG32SINT:
        case GPUTextureFormat::DEPTH32FLOAT_STENCIL8:
            return 8;
        case GPUTextureFormat::RGBA32FLOAT:
        case GPUTextureFormat::RGBA32UINT:
        case GPUTextureFormat::RGBA32SINT:
            return 16;
        default:
            return 4;
    }
}

static inline Vector4 decode_texel(const ubyte* ptr, GPUTextureFormat format)
{
    constexpr float INV_255   = 1.0f / 255.0f;
    constexpr float INV_65535 = 1.0f / 65535.0f;
    switch (format) {
        case GPUTextureFormat::RGBA8UNORM:
        case GPUTextureFormat::RGBA8UNORM_SRGB:
            return Vector4(ptr[0] * INV_255, ptr[1] * INV_255, ptr[2] * INV_255, ptr[3] * INV_255);
        case GPUTextureFormat::BGRA8UNORM:
        case GPUTextureFormat::BGRA8UNORM_SRGB:
            return Vector4(ptr[2] * INV_255, ptr[1] * INV_255, ptr[0] * INV_255, ptr[3] * INV_255);
        case GPUTextureFormat::R8UNORM:
            return Vector4(ptr[0] * INV_255, 0.0f, 0.0f, 1.0f);
        case GPUTextureFormat::RG8UNORM:
            return Vector4(ptr[0] * INV_255, ptr[1] * INV_255, 0.0f, 1.0f);
        case GPUTextureFormat::RGBA32FLOAT:
        {
            const float* f = reinterpret_cast<const float*>(ptr);
            return Vector4(f[0], f[1], f[2], f[3]);
        }
        case GPUTextureFormat::R32FLOAT:
        {
            const float* f = reinterpret_cast<const float*>(ptr);
            return Vector4(f[0], 0.0f, 0.0f, 1.0f);
        }
        case GPUTextureFormat::RG32FLOAT:
        {
            const float* f = reinterpret_cast<const float*>(ptr);
            return Vector4(f[0], f[1], 0.0f, 1.0f);
        }
        case GPUTextureFormat::RG16FLOAT:
        {
            const ushort* h = reinterpret_cast<const ushort*>(ptr);
            return Vector4(glm::unpackHalf1x16(h[0]), glm::unpackHalf1x16(h[1]), 0.0f, 1.0f);
        }
        case GPUTextureFormat::RGBA16FLOAT:
            return unpack_rgba16f(reinterpret_cast<const ushort*>(ptr));
        case GPUTextureFormat::RGBA16UNORM:
        {
            const ushort* u = reinterpret_cast<const ushort*>(ptr);
            return Vector4(u[0] * INV_65535, u[1] * INV_65535, u[2] * INV_65535, u[3] * INV_65535);
        }
        case GPUTextureFormat::RGBA16SNORM:
        {
            const short* s = reinterpret_cast<const short*>(ptr);
            return Vector4(
                std::clamp(s[0] / 32767.0f, -1.0f, 1.0f),
                std::clamp(s[1] / 32767.0f, -1.0f, 1.0f),
                std::clamp(s[2] / 32767.0f, -1.0f, 1.0f),
                std::clamp(s[3] / 32767.0f, -1.0f, 1.0f));
        }
        case GPUTextureFormat::RG11B10UFLOAT:
        {
            uint      packed = *reinterpret_cast<const uint*>(ptr);
            glm::vec3 rgb    = glm::unpackF2x11_1x10(packed);
            return Vector4(rgb.r, rgb.g, rgb.b, 1.0f);
        }
        case GPUTextureFormat::R8UINT:
            return Vector4(static_cast<float>(ptr[0]), 0.0f, 0.0f, 1.0f);
        case GPUTextureFormat::RG8UINT:
            return Vector4(static_cast<float>(ptr[0]), static_cast<float>(ptr[1]), 0.0f, 1.0f);
        case GPUTextureFormat::RGBA32UINT:
        {
            const uint* u = reinterpret_cast<const uint*>(ptr);
            return Vector4(static_cast<float>(u[0]), static_cast<float>(u[1]), static_cast<float>(u[2]), static_cast<float>(u[3]));
        }
        case GPUTextureFormat::RG32UINT:
        {
            const uint* u = reinterpret_cast<const uint*>(ptr);
            return Vector4(static_cast<float>(u[0]), static_cast<float>(u[1]), 0.0f, 1.0f);
        }
        case GPUTextureFormat::R32UINT:
        {
            const uint* u = reinterpret_cast<const uint*>(ptr);
            return Vector4(static_cast<float>(u[0]), 0.0f, 0.0f, 1.0f);
        }
        case GPUTextureFormat::DEPTH32FLOAT:
        case GPUTextureFormat::DEPTH32FLOAT_STENCIL8:
        {
            float d = *reinterpret_cast<const float*>(ptr);
            return Vector4(d, d, d, 1.0f);
        }
        case GPUTextureFormat::DEPTH24PLUS_STENCIL8:
        {
            uint  val = *reinterpret_cast<const uint*>(ptr);
            float d   = static_cast<float>(val & 0x00FFFFFFu) / 16777215.0f;
            return Vector4(d, d, d, 1.0f);
        }
        case GPUTextureFormat::DEPTH16UNORM:
        {
            ushort d16 = *reinterpret_cast<const ushort*>(ptr);
            float  d   = static_cast<float>(d16) * INV_65535;
            return Vector4(d, d, d, 1.0f);
        }
        default:
            return Vector4(ptr[0] * INV_255, ptr[1] * INV_255, ptr[2] * INV_255, ptr[3] * INV_255);
    }
}

SoftTexture::SoftTexture(const GPUTextureDescriptor& desc)
    : extent(desc.size),
      mip_level_count(std::max(1u, desc.mip_level_count)),
      array_layers(std::max(1u, desc.array_layers)),
      dimension(desc.dimension),
      format(desc.format),
      usage(desc.usage),
      label(desc.label),
      bpp(get_bytes_per_pixel(desc.format))
{
    mips.resize(mip_level_count);

    usize current_offset = 0;

    uint w = std::max(1u, extent.width);
    uint h = std::max(1u, extent.height);
    uint d = std::max(1u, extent.depth);

    for (uint mip = 0; mip < mip_level_count; ++mip) {
        auto& m       = mips[mip];
        m.width       = std::max(1u, w >> mip);
        m.height      = std::max(1u, h >> mip);
        m.depth       = std::max(1u, d >> mip);
        m.row_pitch   = static_cast<usize>(m.width) * bpp;
        m.layer_pitch = m.row_pitch * m.height * m.depth;
        m.byte_offset = current_offset;
        m.byte_size   = m.layer_pitch * array_layers;

        current_offset += m.byte_size;
    }

    data.resize(current_offset, 0);
}

const SoftMipLevel& SoftTexture::get_mip(uint mip) const
{
    uint idx = std::min(mip, mip_level_count - 1);
    return mips[idx];
}

ubyte* SoftTexture::get_texel_ptr(uint x, uint y, uint z, uint mip, uint layer)
{
    if (mip >= mip_level_count || layer >= array_layers) return nullptr;
    const auto& m = mips[mip];
    if (x >= m.width || y >= m.height || z >= m.depth) return nullptr;

    usize bpp    = pixel_bytes();
    usize offset = m.byte_offset + layer * m.layer_pitch + z * (m.row_pitch * m.height) + y * m.row_pitch + x * bpp;
    if (offset >= data.size()) return nullptr;
    return data.data() + offset;
}

const ubyte* SoftTexture::get_texel_ptr(uint x, uint y, uint z, uint mip, uint layer) const
{
    if (mip >= mip_level_count || layer >= array_layers) return nullptr;
    const auto& m = mips[mip];
    if (x >= m.width || y >= m.height || z >= m.depth) return nullptr;

    usize bpp    = pixel_bytes();
    usize offset = m.byte_offset + layer * m.layer_pitch + z * (m.row_pitch * m.height) + y * m.row_pitch + x * bpp;
    if (offset >= data.size()) return nullptr;
    return data.data() + offset;
}

Vector4 SoftTexture::read_rgba(uint x, uint y, uint z, uint mip, uint layer) const
{
    const ubyte* ptr = get_texel_ptr(x, y, z, mip, layer);
    if (!ptr) return Vector4(0.0f);
    return decode_texel(ptr, format);
}

Vector4 SoftTexture::sample_mip_nearest(uint cx, uint cy, uint cz, uint mip, uint layer) const
{
    const auto&  m   = mips[mip];
    const usize  off = m.byte_offset + layer * m.layer_pitch + cz * (m.row_pitch * m.height) + cy * m.row_pitch + cx * bpp;
    const ubyte* ptr = data.data() + off;
    return decode_texel(ptr, format);
}

Vector4 SoftTexture::sample_mip_bilinear(uint cx0, uint cx1, uint cy0, uint cy1, float fx, float fy, uint cz, uint mip, uint layer) const
{
    const auto&  m     = mips[mip];
    const usize  base  = m.byte_offset + layer * m.layer_pitch + cz * (m.row_pitch * m.height);
    const ubyte* row0  = data.data() + base + cy0 * m.row_pitch;
    const ubyte* row1  = data.data() + base + cy1 * m.row_pitch;
    const float  inv_x = 1.0f - fx;
    const float  inv_y = 1.0f - fy;
    const float  w00   = inv_x * inv_y;
    const float  w10   = fx * inv_y;
    const float  w01   = inv_x * fy;
    const float  w11   = fx * fy;

    constexpr float INV_255 = 1.0f / 255.0f;

    switch (format) {
        case GPUTextureFormat::RGBA8UNORM:
        case GPUTextureFormat::RGBA8UNORM_SRGB:
        {
            const ubyte* p00 = row0 + cx0 * 4;
            const ubyte* p10 = row0 + cx1 * 4;
            const ubyte* p01 = row1 + cx0 * 4;
            const ubyte* p11 = row1 + cx1 * 4;
            return Vector4(
                (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) * INV_255,
                (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) * INV_255,
                (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) * INV_255,
                (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11) * INV_255);
        }
        case GPUTextureFormat::BGRA8UNORM:
        case GPUTextureFormat::BGRA8UNORM_SRGB:
        {
            const ubyte* p00 = row0 + cx0 * 4;
            const ubyte* p10 = row0 + cx1 * 4;
            const ubyte* p01 = row1 + cx0 * 4;
            const ubyte* p11 = row1 + cx1 * 4;
            return Vector4(
                (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) * INV_255,
                (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) * INV_255,
                (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) * INV_255,
                (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11) * INV_255);
        }
        case GPUTextureFormat::RG16FLOAT:
        {
            const ushort* h00 = reinterpret_cast<const ushort*>(row0 + cx0 * 4);
            const ushort* h10 = reinterpret_cast<const ushort*>(row0 + cx1 * 4);
            const ushort* h01 = reinterpret_cast<const ushort*>(row1 + cx0 * 4);
            const ushort* h11 = reinterpret_cast<const ushort*>(row1 + cx1 * 4);
            return Vector4(
                glm::unpackHalf1x16(h00[0]) * w00 + glm::unpackHalf1x16(h10[0]) * w10 + glm::unpackHalf1x16(h01[0]) * w01 + glm::unpackHalf1x16(h11[0]) * w11,
                glm::unpackHalf1x16(h00[1]) * w00 + glm::unpackHalf1x16(h10[1]) * w10 + glm::unpackHalf1x16(h01[1]) * w01 + glm::unpackHalf1x16(h11[1]) * w11,
                0.0f, 1.0f);
        }
        case GPUTextureFormat::RGBA16FLOAT:
        {
            Vector4 c00 = unpack_rgba16f(reinterpret_cast<const ushort*>(row0 + cx0 * 8));
            Vector4 c10 = unpack_rgba16f(reinterpret_cast<const ushort*>(row0 + cx1 * 8));
            Vector4 c01 = unpack_rgba16f(reinterpret_cast<const ushort*>(row1 + cx0 * 8));
            Vector4 c11 = unpack_rgba16f(reinterpret_cast<const ushort*>(row1 + cx1 * 8));
            return c00 * w00 + c10 * w10 + c01 * w01 + c11 * w11;
        }
        case GPUTextureFormat::RGBA32FLOAT:
        {
            const float* f00 = reinterpret_cast<const float*>(row0 + cx0 * 16);
            const float* f10 = reinterpret_cast<const float*>(row0 + cx1 * 16);
            const float* f01 = reinterpret_cast<const float*>(row1 + cx0 * 16);
            const float* f11 = reinterpret_cast<const float*>(row1 + cx1 * 16);
            return Vector4(
                f00[0] * w00 + f10[0] * w10 + f01[0] * w01 + f11[0] * w11,
                f00[1] * w00 + f10[1] * w10 + f01[1] * w01 + f11[1] * w11,
                f00[2] * w00 + f10[2] * w10 + f01[2] * w01 + f11[2] * w11,
                f00[3] * w00 + f10[3] * w10 + f01[3] * w01 + f11[3] * w11);
        }
        case GPUTextureFormat::DEPTH32FLOAT:
        {
            float d00 = *reinterpret_cast<const float*>(row0 + cx0 * 4);
            float d10 = *reinterpret_cast<const float*>(row0 + cx1 * 4);
            float d01 = *reinterpret_cast<const float*>(row1 + cx0 * 4);
            float d11 = *reinterpret_cast<const float*>(row1 + cx1 * 4);
            float d   = d00 * w00 + d10 * w10 + d01 * w01 + d11 * w11;
            return Vector4(d, d, d, 1.0f);
        }
        case GPUTextureFormat::R32FLOAT:
        {
            float r00 = *reinterpret_cast<const float*>(row0 + cx0 * 4);
            float r10 = *reinterpret_cast<const float*>(row0 + cx1 * 4);
            float r01 = *reinterpret_cast<const float*>(row1 + cx0 * 4);
            float r11 = *reinterpret_cast<const float*>(row1 + cx1 * 4);
            return Vector4(r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11, 0.0f, 0.0f, 1.0f);
        }
        case GPUTextureFormat::RG32FLOAT:
        {
            const float* f00 = reinterpret_cast<const float*>(row0 + cx0 * 8);
            const float* f10 = reinterpret_cast<const float*>(row0 + cx1 * 8);
            const float* f01 = reinterpret_cast<const float*>(row1 + cx0 * 8);
            const float* f11 = reinterpret_cast<const float*>(row1 + cx1 * 8);
            return Vector4(
                f00[0] * w00 + f10[0] * w10 + f01[0] * w01 + f11[0] * w11,
                f00[1] * w00 + f10[1] * w10 + f01[1] * w01 + f11[1] * w11,
                0.0f, 1.0f);
        }
        case GPUTextureFormat::R8UNORM:
        {
            float r = (row0[cx0] * w00 + row0[cx1] * w10 + row1[cx0] * w01 + row1[cx1] * w11) * INV_255;
            return Vector4(r, 0.0f, 0.0f, 1.0f);
        }
        case GPUTextureFormat::RG8UNORM:
        {
            const ubyte* p00 = row0 + cx0 * 2;
            const ubyte* p10 = row0 + cx1 * 2;
            const ubyte* p01 = row1 + cx0 * 2;
            const ubyte* p11 = row1 + cx1 * 2;
            return Vector4(
                (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) * INV_255,
                (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) * INV_255,
                0.0f, 1.0f);
        }
        default:
        {
            Vector4 c00 = decode_texel(row0 + cx0 * bpp, format);
            Vector4 c10 = decode_texel(row0 + cx1 * bpp, format);
            Vector4 c01 = decode_texel(row1 + cx0 * bpp, format);
            Vector4 c11 = decode_texel(row1 + cx1 * bpp, format);
            return c00 * w00 + c10 * w10 + c01 * w01 + c11 * w11;
        }
    }
}

void SoftTexture::write_texel_direct(ubyte* ptr, const Vector4& color) const
{
    auto clamp01 = [](float v) -> float {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    };

    switch (format) {
        case GPUTextureFormat::RGBA8UNORM:
        case GPUTextureFormat::RGBA8UNORM_SRGB:
            ptr[0] = static_cast<ubyte>(clamp01(color.r) * 255.0f + 0.5f);
            ptr[1] = static_cast<ubyte>(clamp01(color.g) * 255.0f + 0.5f);
            ptr[2] = static_cast<ubyte>(clamp01(color.b) * 255.0f + 0.5f);
            ptr[3] = static_cast<ubyte>(clamp01(color.a) * 255.0f + 0.5f);
            break;
        case GPUTextureFormat::BGRA8UNORM:
        case GPUTextureFormat::BGRA8UNORM_SRGB:
            ptr[0] = static_cast<ubyte>(clamp01(color.b) * 255.0f + 0.5f);
            ptr[1] = static_cast<ubyte>(clamp01(color.g) * 255.0f + 0.5f);
            ptr[2] = static_cast<ubyte>(clamp01(color.r) * 255.0f + 0.5f);
            ptr[3] = static_cast<ubyte>(clamp01(color.a) * 255.0f + 0.5f);
            break;
        case GPUTextureFormat::RG16FLOAT:
        {
            ushort* h = reinterpret_cast<ushort*>(ptr);
            h[0]      = glm::packHalf1x16(color.r);
            h[1]      = glm::packHalf1x16(color.g);
            break;
        }
        case GPUTextureFormat::RGBA16FLOAT:
            pack_rgba16f(reinterpret_cast<ushort*>(ptr), color);
            break;
        case GPUTextureFormat::RGBA32FLOAT:
        {
            float* f = reinterpret_cast<float*>(ptr);
            f[0]     = color.r;
            f[1]     = color.g;
            f[2]     = color.b;
            f[3]     = color.a;
            break;
        }
        case GPUTextureFormat::R32FLOAT:
            *reinterpret_cast<float*>(ptr) = color.r;
            break;
        case GPUTextureFormat::RG32FLOAT:
        {
            float* f = reinterpret_cast<float*>(ptr);
            f[0]     = color.r;
            f[1]     = color.g;
            break;
        }
        case GPUTextureFormat::RG11B10UFLOAT:
            *reinterpret_cast<uint*>(ptr) = glm::packF2x11_1x10(glm::vec3(std::max(0.0f, color.r), std::max(0.0f, color.g), std::max(0.0f, color.b)));
            break;
        case GPUTextureFormat::R8UNORM:
            ptr[0] = static_cast<ubyte>(clamp01(color.r) * 255.0f + 0.5f);
            break;
        case GPUTextureFormat::RG8UNORM:
            ptr[0] = static_cast<ubyte>(clamp01(color.r) * 255.0f + 0.5f);
            ptr[1] = static_cast<ubyte>(clamp01(color.g) * 255.0f + 0.5f);
            break;
        case GPUTextureFormat::RGBA16UNORM:
        {
            ushort* u = reinterpret_cast<ushort*>(ptr);
            u[0]      = static_cast<ushort>(clamp01(color.r) * 65535.0f + 0.5f);
            u[1]      = static_cast<ushort>(clamp01(color.g) * 65535.0f + 0.5f);
            u[2]      = static_cast<ushort>(clamp01(color.b) * 65535.0f + 0.5f);
            u[3]      = static_cast<ushort>(clamp01(color.a) * 65535.0f + 0.5f);
            break;
        }
        case GPUTextureFormat::RGBA16SNORM:
        {
            short* s           = reinterpret_cast<short*>(ptr);
            auto   clamp_snorm = [](float v) -> short {
                return static_cast<short>(std::clamp(v, -1.0f, 1.0f) * 32767.0f + (v >= 0.0f ? 0.5f : -0.5f));
            };
            s[0] = clamp_snorm(color.r);
            s[1] = clamp_snorm(color.g);
            s[2] = clamp_snorm(color.b);
            s[3] = clamp_snorm(color.a);
            break;
        }
        case GPUTextureFormat::R8UINT:
            ptr[0] = static_cast<ubyte>(std::clamp(color.r, 0.0f, 255.0f) + 0.5f);
            break;
        case GPUTextureFormat::RG8UINT:
            ptr[0] = static_cast<ubyte>(std::clamp(color.r, 0.0f, 255.0f) + 0.5f);
            ptr[1] = static_cast<ubyte>(std::clamp(color.g, 0.0f, 255.0f) + 0.5f);
            break;
        case GPUTextureFormat::RGBA32UINT:
        {
            uint* u = reinterpret_cast<uint*>(ptr);
            u[0]    = static_cast<uint>(color.r);
            u[1]    = static_cast<uint>(color.g);
            u[2]    = static_cast<uint>(color.b);
            u[3]    = static_cast<uint>(color.a);
            break;
        }
        case GPUTextureFormat::RG32UINT:
        {
            uint* u = reinterpret_cast<uint*>(ptr);
            u[0]    = static_cast<uint>(color.r);
            u[1]    = static_cast<uint>(color.g);
            break;
        }
        case GPUTextureFormat::R32UINT:
            *reinterpret_cast<uint*>(ptr) = static_cast<uint>(color.r);
            break;
        default:
            ptr[0] = static_cast<ubyte>(clamp01(color.r) * 255.0f + 0.5f);
            ptr[1] = static_cast<ubyte>(clamp01(color.g) * 255.0f + 0.5f);
            ptr[2] = static_cast<ubyte>(clamp01(color.b) * 255.0f + 0.5f);
            ptr[3] = static_cast<ubyte>(clamp01(color.a) * 255.0f + 0.5f);
            break;
    }
}

void SoftTexture::write_rgba(uint x, uint y, const Vector4& color, uint z, uint mip, uint layer)
{
    ubyte* ptr = get_texel_ptr(x, y, z, mip, layer);
    if (!ptr) return;
    write_texel_direct(ptr, color);
}

float SoftTexture::read_depth(uint x, uint y, uint mip, uint layer) const
{
    const ubyte* ptr = get_texel_ptr(x, y, 0, mip, layer);
    if (!ptr) return 1.0f;

    if (format == GPUTextureFormat::DEPTH32FLOAT || format == GPUTextureFormat::DEPTH32FLOAT_STENCIL8) {
        return *reinterpret_cast<const float*>(ptr);
    } else if (format == GPUTextureFormat::DEPTH24PLUS_STENCIL8) {
        uint val = *reinterpret_cast<const uint*>(ptr);
        uint d24 = val & 0x00FFFFFF;
        return static_cast<float>(d24) / 16777215.0f;
    } else if (format == GPUTextureFormat::DEPTH16UNORM) {
        ushort d16 = *reinterpret_cast<const ushort*>(ptr);
        return static_cast<float>(d16) / 65535.0f;
    }
    return 1.0f;
}

void SoftTexture::write_depth(uint x, uint y, float depth, uint mip, uint layer)
{
    ubyte* ptr = get_texel_ptr(x, y, 0, mip, layer);
    if (!ptr) return;

    if (format == GPUTextureFormat::DEPTH32FLOAT || format == GPUTextureFormat::DEPTH32FLOAT_STENCIL8) {
        *reinterpret_cast<float*>(ptr) = depth;
    } else if (format == GPUTextureFormat::DEPTH24PLUS_STENCIL8) {
        uint* p   = reinterpret_cast<uint*>(ptr);
        uint  d24 = static_cast<uint>(std::clamp(depth, 0.0f, 1.0f) * 16777215.0f);
        *p        = (*p & 0xFF000000) | (d24 & 0x00FFFFFF);
    } else if (format == GPUTextureFormat::DEPTH16UNORM) {
        *reinterpret_cast<ushort*>(ptr) = static_cast<ushort>(std::clamp(depth, 0.0f, 1.0f) * 65535.0f);
    }
}

ubyte SoftTexture::read_stencil(uint x, uint y, uint mip, uint layer) const
{
    const ubyte* ptr = get_texel_ptr(x, y, 0, mip, layer);
    if (!ptr) return 0;

    if (format == GPUTextureFormat::DEPTH24PLUS_STENCIL8) {
        return ptr[3];
    } else if (format == GPUTextureFormat::DEPTH32FLOAT_STENCIL8) {
        return ptr[4];
    }
    return 0;
}

void SoftTexture::write_stencil(uint x, uint y, ubyte stencil, uint mip, uint layer)
{
    ubyte* ptr = get_texel_ptr(x, y, 0, mip, layer);
    if (!ptr) return;

    if (format == GPUTextureFormat::DEPTH24PLUS_STENCIL8) {
        ptr[3] = stencil;
    } else if (format == GPUTextureFormat::DEPTH32FLOAT_STENCIL8) {
        ptr[4] = stencil;
    }
}

void SoftTexture::clear_color(const GPUColor& color, uint mip, uint layer)
{
    if (mip >= mip_level_count || layer >= array_layers) return;
    const auto& m = mips[mip];
    if (m.width == 0 || m.height == 0 || m.depth == 0) return;

    ubyte* base = get_texel_ptr(0, 0, 0, mip, layer);
    if (!base) return;

    Vector4 c(static_cast<float>(color.r), static_cast<float>(color.g), static_cast<float>(color.b), static_cast<float>(color.a));
    // Pack pixel (0, 0) once using format-exact conversion, then replicate across rows/slices
    write_rgba(0, 0, c, 0, mip, layer);
    ubyte pattern[16] = {};
    std::memcpy(pattern, base, std::min(bpp, sizeof(pattern)));
    fill_pattern_rect(base, m.width, m.height, m.depth, m.row_pitch, bpp, pattern);
}

void SoftTexture::clear_depth_stencil(float depth, ubyte stencil, bool clear_d, bool clear_s, int target_layer)
{
    if (!clear_d && !clear_s) return;

    for (uint mip = 0; mip < mip_level_count; ++mip) {
        const auto& m = mips[mip];
        if (m.width == 0 || m.height == 0) continue;

        uint start_layer = (target_layer >= 0 && static_cast<uint>(target_layer) < array_layers) ? static_cast<uint>(target_layer) : 0u;
        uint end_layer   = (target_layer >= 0 && static_cast<uint>(target_layer) < array_layers) ? (start_layer + 1u) : array_layers;

        for (uint layer = start_layer; layer < end_layer; ++layer) {
            ubyte* base = get_texel_ptr(0, 0, 0, mip, layer);
            if (!base) continue;

            if (format == GPUTextureFormat::DEPTH32FLOAT) {
                if (clear_d) {
                    ubyte pattern[4];
                    std::memcpy(pattern, &depth, 4);
                    fill_pattern_rect(base, m.width, m.height, 1, m.row_pitch, 4, pattern);
                }
            } else if (format == GPUTextureFormat::DEPTH16UNORM) {
                if (clear_d) {
                    ushort d16 = static_cast<ushort>(std::clamp(depth, 0.0f, 1.0f) * 65535.0f);
                    ubyte  pattern[2];
                    std::memcpy(pattern, &d16, 2);
                    fill_pattern_rect(base, m.width, m.height, 1, m.row_pitch, 2, pattern);
                }
            } else if (format == GPUTextureFormat::DEPTH24PLUS_STENCIL8) {
                if (clear_d && clear_s) {
                    uint  d24 = static_cast<uint>(std::clamp(depth, 0.0f, 1.0f) * 16777215.0f);
                    uint  val = (static_cast<uint>(stencil) << 24) | (d24 & 0x00FFFFFFu);
                    ubyte pattern[4];
                    std::memcpy(pattern, &val, 4);
                    fill_pattern_rect(base, m.width, m.height, 1, m.row_pitch, 4, pattern);
                } else if (clear_d) {
                    uint d24 = static_cast<uint>(std::clamp(depth, 0.0f, 1.0f) * 16777215.0f) & 0x00FFFFFFu;
                    for (uint y = 0; y < m.height; ++y) {
                        uint* row = reinterpret_cast<uint*>(base + y * m.row_pitch);
                        for (uint x = 0; x < m.width; ++x) {
                            row[x] = (row[x] & 0xFF000000u) | d24;
                        }
                    }
                } else if (clear_s) {
                    for (uint y = 0; y < m.height; ++y) {
                        ubyte* row = base + y * m.row_pitch;
                        for (uint x = 0; x < m.width; ++x) {
                            row[x * 4 + 3] = stencil;
                        }
                    }
                }
            } else if (format == GPUTextureFormat::DEPTH32FLOAT_STENCIL8) {
                if (clear_d && clear_s) {
                    ubyte pattern[8] = {};
                    std::memcpy(pattern, &depth, 4);
                    pattern[4] = stencil;
                    fill_pattern_rect(base, m.width, m.height, 1, m.row_pitch, 8, pattern);
                } else if (clear_d) {
                    for (uint y = 0; y < m.height; ++y) {
                        ubyte* row = base + y * m.row_pitch;
                        for (uint x = 0; x < m.width; ++x) {
                            std::memcpy(row + x * 8, &depth, 4);
                        }
                    }
                } else if (clear_s) {
                    for (uint y = 0; y < m.height; ++y) {
                        ubyte* row = base + y * m.row_pitch;
                        for (uint x = 0; x < m.width; ++x) {
                            row[x * 8 + 4] = stencil;
                        }
                    }
                }
            } else {
                for (uint y = 0; y < m.height; ++y) {
                    for (uint x = 0; x < m.width; ++x) {
                        if (clear_d) write_depth(x, y, depth, mip, layer);
                        if (clear_s) write_stencil(x, y, stencil, mip, layer);
                    }
                }
            }
        }
    }
}

void SoftTexture::destroy()
{
    data.clear();
    data.shrink_to_fit();
    mips.clear();
}

SoftTextureView::SoftTextureView(GPUTextureHandle tex, const GPUTextureViewDescriptor& desc, const SoftTexture& parent)
    : texture(tex),
      format(desc.format),
      dimension(desc.dimension),
      aspect(desc.aspect),
      base_mip_level(desc.base_mip_level),
      mip_level_count(std::max(1u, desc.mip_level_count)),
      base_array_layer(desc.base_array_layer),
      array_layer_count(std::max(1u, desc.array_layer_count)),
      label(desc.label)
{
}

SlangTextureDimensions SoftHostTextureWrapper::GetDimensions(int mipLevel)
{
    if (!tex) return {2, 0, 0, 0, 0, 0};
    uint base_mip = view ? view->base_mip_level : 0u;
    uint mip_cnt  = view ? view->mip_level_count : tex->mip_level_count;
    uint m        = base_mip + ((mipLevel >= 0) ? static_cast<uint>(mipLevel) : 0u);
    if (m >= tex->mip_level_count) m = tex->mip_level_count - 1;
    const auto& mip   = (m < tex->mips.size()) ? tex->mips[m] : SoftMipLevel{tex->extent.width, tex->extent.height, tex->extent.depth};
    bool        is_3d = (tex->dimension == GPUTextureDimension::x3D) || (view && view->dimension == GPUTextureViewDimension::x3D);
    uint        shape = is_3d ? 3u : 2u;
    return {shape, mip.width, mip.height, mip.depth, mip_cnt, tex->array_layers};
}

void SoftHostTextureWrapper::Load(const int32_t* v, void* outData, usize dataSize)
{
    if (!tex || !outData || !v) return;
    const bool is_3d    = (tex->dimension == GPUTextureDimension::x3D) || (view && view->dimension == GPUTextureViewDimension::x3D);
    int32_t    x        = v[0];
    int32_t    y        = v[1];
    int32_t    z        = is_3d ? v[2] : 0;
    uint       base_mip = view ? view->base_mip_level : 0u;
    uint       mip      = base_mip + static_cast<uint>(is_3d ? ((v[3] >= 0) ? v[3] : 0) : ((v[2] >= 0) ? v[2] : 0));
    uint       layer    = view ? view->base_array_layer : 0u;
    if (x < 0 || y < 0 || z < 0) return;

    if (tex->format == GPUTextureFormat::DEPTH32FLOAT ||
        tex->format == GPUTextureFormat::DEPTH24PLUS_STENCIL8 ||
        tex->format == GPUTextureFormat::DEPTH16UNORM) {
        float d = tex->read_depth(static_cast<uint>(x), static_cast<uint>(y), mip, layer);
        if (dataSize == sizeof(float)) {
            *reinterpret_cast<float*>(outData) = d;
        } else if (dataSize >= sizeof(Vector4)) {
            *reinterpret_cast<Vector4*>(outData) = Vector4(d, d, d, 1.0f);
        }
    } else if (tex->format == GPUTextureFormat::RGBA32UINT) {
        const ubyte* ptr = tex->get_texel_ptr(static_cast<uint>(x), static_cast<uint>(y), static_cast<uint>(z), mip, layer);
        if (ptr) {
            std::memcpy(outData, ptr, std::min(dataSize, sizeof(uint) * 4));
        } else {
            std::memset(outData, 0, dataSize);
        }
    } else if (tex->format == GPUTextureFormat::RG32UINT) {
        const ubyte* ptr = tex->get_texel_ptr(static_cast<uint>(x), static_cast<uint>(y), static_cast<uint>(z), mip, layer);
        if (ptr) {
            std::memcpy(outData, ptr, std::min(dataSize, sizeof(uint) * 2));
        } else {
            std::memset(outData, 0, dataSize);
        }
    } else if (tex->format == GPUTextureFormat::R8UINT) {
        const ubyte* ptr = tex->get_texel_ptr(static_cast<uint>(x), static_cast<uint>(y), static_cast<uint>(z), mip, layer);
        uint         val = ptr ? static_cast<uint>(*ptr) : 0u;
        if (dataSize == sizeof(uint)) {
            *reinterpret_cast<uint*>(outData) = val;
        } else if (dataSize >= sizeof(Vector4)) {
            *reinterpret_cast<Vector4*>(outData) = Vector4(static_cast<float>(val), 0.0f, 0.0f, 1.0f);
        } else {
            std::memcpy(outData, &val, std::min(dataSize, sizeof(uint)));
        }
    } else if (tex->format == GPUTextureFormat::RG8UINT) {
        const ubyte* ptr     = tex->get_texel_ptr(static_cast<uint>(x), static_cast<uint>(y), static_cast<uint>(z), mip, layer);
        uint         vals[2] = {ptr ? static_cast<uint>(ptr[0]) : 0u, ptr ? static_cast<uint>(ptr[1]) : 0u};
        if (dataSize == sizeof(uint) * 2) {
            std::memcpy(outData, vals, sizeof(uint) * 2);
        } else if (dataSize == sizeof(uint)) {
            *reinterpret_cast<uint*>(outData) = vals[0];
        } else if (dataSize >= sizeof(Vector4)) {
            *reinterpret_cast<Vector4*>(outData) = Vector4(static_cast<float>(vals[0]), static_cast<float>(vals[1]), 0.0f, 1.0f);
        } else {
            std::memcpy(outData, vals, std::min(dataSize, sizeof(vals)));
        }
    } else {
        Vector4 c = tex->read_rgba(static_cast<uint>(x), static_cast<uint>(y), static_cast<uint>(z), mip, layer);
        if (dataSize == sizeof(float)) {
            *reinterpret_cast<float*>(outData) = c.r;
        } else if (dataSize >= sizeof(Vector4)) {
            *reinterpret_cast<Vector4*>(outData) = c;
        } else {
            std::memcpy(outData, &c, dataSize);
        }
    }
}

void SoftHostTextureWrapper::Sample(void* samplerState, const float* loc, void* outData, usize dataSize)
{
    if (!tex || !outData || !loc) return;
    const SoftSampler*            s        = reinterpret_cast<const SoftSampler*>(samplerState);
    const GPUTextureViewDimension dim      = view ? view->dimension : GPUTextureViewDimension::x2D;
    const uint                    base_mip = view ? view->base_mip_level : 0u;
    const uint                    mip_cnt  = view ? view->mip_level_count : tex->mip_level_count;
    uint                          layer    = view ? view->base_array_layer : 0u;
    float                         u        = loc[0];
    float                         v        = loc[1];

    Vector4 c;
    if (dim == GPUTextureViewDimension::x3D || tex->dimension == GPUTextureDimension::x3D) {
        if (s) {
            c = s->sample_3d_fast(*tex, base_mip, mip_cnt, u, v, loc[2], 0.0f);
        } else {
            uint px = static_cast<uint>(std::clamp(u * tex->extent.width, 0.0f, float(tex->extent.width > 0 ? tex->extent.width - 1 : 0)));
            uint py = static_cast<uint>(std::clamp(v * tex->extent.height, 0.0f, float(tex->extent.height > 0 ? tex->extent.height - 1 : 0)));
            uint pz = static_cast<uint>(std::clamp(loc[2] * tex->extent.depth, 0.0f, float(tex->extent.depth > 0 ? tex->extent.depth - 1 : 0)));
            c       = tex->read_rgba(px, py, pz, base_mip, 0);
        }
    } else {
        if (dim != GPUTextureViewDimension::x2D) {
            if (dim == GPUTextureViewDimension::x2D_ARRAY) {
                uint l = static_cast<uint>(std::max(0.0f, std::round(loc[2])));
                if (view && view->array_layer_count > 0) l = std::min(l, view->array_layer_count - 1);
                layer = std::min(layer + l, tex->array_layers - 1);
            } else if (dim == GPUTextureViewDimension::CUBE) {
                uint face = 0;
                dir_to_cube_face_uv(loc[0], loc[1], loc[2], face, u, v);
                layer = std::min(layer + face, tex->array_layers - 1);
            } else if (dim == GPUTextureViewDimension::CUBE_ARRAY) {
                uint face = 0;
                dir_to_cube_face_uv(loc[0], loc[1], loc[2], face, u, v);
                uint cube_idx = static_cast<uint>(std::max(0.0f, std::round(loc[3])));
                layer         = std::min(layer + cube_idx * 6 + face, tex->array_layers - 1);
            }
        }

        if (s) {
            if (SoftSamplerTLS::current_gradients.has_gradients &&
                dim != GPUTextureViewDimension::CUBE && dim != GPUTextureViewDimension::CUBE_ARRAY) {
                const auto& g = SoftSamplerTLS::current_gradients;
                c             = s->sample_2d_grad_fast(*tex, base_mip, mip_cnt, layer, u, v, g.dudx, g.dvdx, g.dudy, g.dvdy);
            } else {
                c = s->sample_2d_fast(*tex, base_mip, mip_cnt, layer, u, v, 0.0f);
            }
        } else {
            uint px = static_cast<uint>(std::clamp(u * tex->extent.width, 0.0f, float(tex->extent.width > 0 ? tex->extent.width - 1 : 0)));
            uint py = static_cast<uint>(std::clamp(v * tex->extent.height, 0.0f, float(tex->extent.height > 0 ? tex->extent.height - 1 : 0)));
            c       = tex->read_rgba(px, py, 0, base_mip, layer);
        }
    }

    if (dataSize == sizeof(float)) {
        *reinterpret_cast<float*>(outData) = c.r;
    } else if (dataSize >= sizeof(Vector4)) {
        *reinterpret_cast<Vector4*>(outData) = c;
    } else {
        std::memcpy(outData, &c, dataSize);
    }
}

void SoftHostTextureWrapper::SampleLevel(void* samplerState, const float* loc, float level, void* outData, usize dataSize)
{
    if (!tex || !outData || !loc) return;
    const SoftSampler*            s        = reinterpret_cast<const SoftSampler*>(samplerState);
    const GPUTextureViewDimension dim      = view ? view->dimension : GPUTextureViewDimension::x2D;
    const uint                    base_mip = view ? view->base_mip_level : 0u;
    const uint                    mip_cnt  = view ? view->mip_level_count : tex->mip_level_count;
    uint                          layer    = view ? view->base_array_layer : 0u;
    float                         u        = loc[0];
    float                         v        = loc[1];

    Vector4 c;
    if (dim == GPUTextureViewDimension::x3D || tex->dimension == GPUTextureDimension::x3D) {
        if (s) {
            c = s->sample_3d_fast(*tex, base_mip, mip_cnt, u, v, loc[2], level);
        } else {
            uint        mip = std::min(base_mip + static_cast<uint>(std::max(0.0f, level)), tex->mip_level_count - 1);
            const auto& m   = tex->mips[mip];
            uint        px  = static_cast<uint>(std::clamp(u * m.width, 0.0f, float(m.width > 0 ? m.width - 1 : 0)));
            uint        py  = static_cast<uint>(std::clamp(v * m.height, 0.0f, float(m.height > 0 ? m.height - 1 : 0)));
            uint        pz  = static_cast<uint>(std::clamp(loc[2] * m.depth, 0.0f, float(m.depth > 0 ? m.depth - 1 : 0)));
            c               = tex->read_rgba(px, py, pz, mip, 0);
        }
    } else {
        if (dim != GPUTextureViewDimension::x2D) {
            if (dim == GPUTextureViewDimension::x2D_ARRAY) {
                uint l = static_cast<uint>(std::max(0.0f, std::round(loc[2])));
                if (view && view->array_layer_count > 0) l = std::min(l, view->array_layer_count - 1);
                layer = std::min(layer + l, tex->array_layers - 1);
            } else if (dim == GPUTextureViewDimension::CUBE) {
                uint face = 0;
                dir_to_cube_face_uv(loc[0], loc[1], loc[2], face, u, v);
                layer = std::min(layer + face, tex->array_layers - 1);
            } else if (dim == GPUTextureViewDimension::CUBE_ARRAY) {
                uint face = 0;
                dir_to_cube_face_uv(loc[0], loc[1], loc[2], face, u, v);
                uint cube_idx = static_cast<uint>(std::max(0.0f, std::round(loc[3])));
                layer         = std::min(layer + cube_idx * 6 + face, tex->array_layers - 1);
            }
        }

        if (s) {
            c = s->sample_2d_fast(*tex, base_mip, mip_cnt, layer, u, v, level);
        } else {
            uint px = static_cast<uint>(std::clamp(u * tex->extent.width, 0.0f, float(tex->extent.width > 0 ? tex->extent.width - 1 : 0)));
            uint py = static_cast<uint>(std::clamp(v * tex->extent.height, 0.0f, float(tex->extent.height > 0 ? tex->extent.height - 1 : 0)));
            c       = tex->read_rgba(px, py, 0, static_cast<uint>(std::max(0.0f, level)), layer);
        }
    }

    if (dataSize == sizeof(float)) {
        *reinterpret_cast<float*>(outData) = c.r;
    } else if (dataSize >= sizeof(Vector4)) {
        *reinterpret_cast<Vector4*>(outData) = c;
    } else {
        std::memcpy(outData, &c, dataSize);
    }
}

SoftHostRWTextureWrapper::SoftHostRWTextureWrapper(SoftTexture* t, const SoftTextureView* v, SoftThreadPool* thread_pool)
{
    reset(t, v, thread_pool);
}

void SoftHostRWTextureWrapper::release_binding()
{
    tex           = nullptr;
    view          = nullptr;
    pool          = nullptr;
    direct_base   = nullptr;
    row_pitch     = 0;
    slice_pitch   = 0;
    bpp           = 0;
    mip           = 0;
    layer         = 0;
    width         = 0;
    height        = 0;
    depth         = 1;
    is_3d         = false;
    direct_access = false;
}

void SoftHostRWTextureWrapper::reset(SoftTexture* t, const SoftTextureView* v, SoftThreadPool* thread_pool)
{
    tex           = t;
    view          = v;
    pool          = thread_pool;
    direct_base   = nullptr;
    row_pitch     = 0;
    slice_pitch   = 0;
    bpp           = 0;
    mip           = view ? view->base_mip_level : 0;
    layer         = view ? view->base_array_layer : 0;
    width         = 0;
    height        = 0;
    depth         = 1;
    is_3d         = false;
    direct_access = false;
    if (!tex) return;

    const auto& ml = (mip < tex->mips.size()) ? tex->mips[mip] : SoftMipLevel{std::max(1u, tex->extent.width >> mip), std::max(1u, tex->extent.height >> mip), std::max(1u, tex->extent.depth >> mip)};
    width          = ml.width;
    height         = ml.height;
    depth          = std::max(1u, ml.depth);
    is_3d          = (tex->dimension == GPUTextureDimension::x3D) || (view && view->dimension == GPUTextureViewDimension::x3D);
    bpp            = tex->bpp;
    row_pitch      = ml.row_pitch;
    slice_pitch    = ml.row_pitch * ml.height;

    if (is_direct_rw_format(tex->format)) {
        direct_base = tex->get_texel_ptr(0, 0, 0, mip, layer);
        if (direct_base) {
            direct_access = true;
            return;
        }
    }

    const usize total_texels = static_cast<usize>(width) * height * depth;
    if (storage.size() < total_texels) {
        storage.resize(total_texels);
    }

    const ubyte* base_ptr = tex->get_texel_ptr(0, 0, 0, mip, layer);
    if (!base_ptr) return;

    auto unpack_row = [&](uint z, uint y) {
        Vector4*     dst = storage.data() + (static_cast<usize>(z) * height + y) * width;
        const ubyte* src = base_ptr + static_cast<usize>(z) * slice_pitch + static_cast<usize>(y) * row_pitch;
        switch (tex->format) {
            case GPUTextureFormat::RGBA8UNORM:
            case GPUTextureFormat::RGBA8UNORM_SRGB:
                for (uint x = 0; x < width; ++x) {
                    const ubyte* p = src + x * 4;
                    dst[x]         = Vector4(p[0] * (1.0f / 255.0f), p[1] * (1.0f / 255.0f), p[2] * (1.0f / 255.0f), p[3] * (1.0f / 255.0f));
                }
                break;
            case GPUTextureFormat::BGRA8UNORM:
            case GPUTextureFormat::BGRA8UNORM_SRGB:
                for (uint x = 0; x < width; ++x) {
                    const ubyte* p = src + x * 4;
                    dst[x]         = Vector4(p[2] * (1.0f / 255.0f), p[1] * (1.0f / 255.0f), p[0] * (1.0f / 255.0f), p[3] * (1.0f / 255.0f));
                }
                break;
            case GPUTextureFormat::RG16FLOAT:
                for (uint x = 0; x < width; ++x) {
                    const ushort* h = reinterpret_cast<const ushort*>(src + x * 4);
                    dst[x]          = Vector4(glm::unpackHalf1x16(h[0]), glm::unpackHalf1x16(h[1]), 0.0f, 1.0f);
                }
                break;
            case GPUTextureFormat::RGBA16FLOAT:
                for (uint x = 0; x < width; ++x) {
                    dst[x] = unpack_rgba16f(reinterpret_cast<const ushort*>(src + x * 8));
                }
                break;
            default:
                for (uint x = 0; x < width; ++x) {
                    dst[x] = tex->read_rgba(x, y, z, mip, layer);
                }
                break;
        }
    };

    const uint total_rows = height * depth;
    if (pool && pool->thread_count() > 1 && total_texels >= 16384) {
        pool->parallel_for(total_rows, [&](uint row_idx) {
            unpack_row(row_idx / height, row_idx % height);
        });
    } else {
        for (uint z = 0; z < depth; ++z) {
            for (uint y = 0; y < height; ++y) {
                unpack_row(z, y);
            }
        }
    }
}

SlangTextureDimensions SoftHostRWTextureWrapper::GetDimensions(int mipLevel)
{
    if (!tex) return {2, 0, 0, 0, 0, 0};
    uint        m  = (mipLevel >= 0) ? std::min(static_cast<uint>(mipLevel), tex->mip_level_count - 1) : mip;
    const auto& ml = (m < tex->mips.size()) ? tex->mips[m] : SoftMipLevel{tex->extent.width, tex->extent.height, tex->extent.depth};
    uint        sh = is_3d ? 3u : 2u;
    return {sh, ml.width, ml.height, ml.depth, tex->mip_level_count, 0};
}

void SoftHostRWTextureWrapper::Load(const int32_t* v, void* outData, usize dataSize)
{
    if (!outData || !v) return;
    int32_t x = v[0];
    int32_t y = v[1];
    int32_t z = is_3d ? v[2] : 0;

    if (direct_access) {
        if (x >= 0 && x < static_cast<int32_t>(width) &&
            y >= 0 && y < static_cast<int32_t>(height) &&
            z >= 0 && z < static_cast<int32_t>(depth)) {
            const ubyte* ptr = direct_base + static_cast<usize>(z) * slice_pitch + static_cast<usize>(y) * row_pitch + static_cast<usize>(x) * bpp;
            if (dataSize <= bpp) {
                std::memcpy(outData, ptr, dataSize);
            } else {
                std::memset(outData, 0, dataSize);
                std::memcpy(outData, ptr, bpp);
            }
        } else {
            std::memset(outData, 0, dataSize);
        }
        return;
    }

    Vector4 c(0.0f);
    if (x >= 0 && x < static_cast<int32_t>(width) &&
        y >= 0 && y < static_cast<int32_t>(height) &&
        z >= 0 && z < static_cast<int32_t>(depth)) {
        c = storage[(static_cast<usize>(z) * height + static_cast<usize>(y)) * width + static_cast<usize>(x)];
    }
    if (dataSize == sizeof(float)) {
        *reinterpret_cast<float*>(outData) = c.r;
    } else if (dataSize >= sizeof(Vector4)) {
        *reinterpret_cast<Vector4*>(outData) = c;
    } else {
        std::memcpy(outData, &c, dataSize);
    }
}

void SoftHostRWTextureWrapper::Sample(void* samplerState, const float* loc, void* outData, usize dataSize)
{
    SoftHostTextureWrapper wrapper(tex, view);
    wrapper.Sample(samplerState, loc, outData, dataSize);
}

void SoftHostRWTextureWrapper::SampleLevel(void* samplerState, const float* loc, float level, void* outData, usize dataSize)
{
    SoftHostTextureWrapper wrapper(tex, view);
    wrapper.SampleLevel(samplerState, loc, level, outData, dataSize);
}

void* SoftHostRWTextureWrapper::refAt(const uint* loc)
{
    if (loc) {
        uint x = loc[0];
        uint y = loc[1];
        uint z = is_3d ? loc[2] : 0;
        if (x < width && y < height && z < depth) {
            if (direct_access) {
                return direct_base + static_cast<usize>(z) * slice_pitch + static_cast<usize>(y) * row_pitch + static_cast<usize>(x) * bpp;
            }
            return &storage[(static_cast<usize>(z) * height + y) * width + x];
        }
    }
    return &dummy;
}

void SoftHostRWTextureWrapper::flush()
{
    const usize total_texels = static_cast<usize>(width) * height * depth;
    if (!tex || direct_access || total_texels == 0 || storage.size() < total_texels) return;

    ubyte* base_ptr = tex->get_texel_ptr(0, 0, 0, mip, layer);
    if (!base_ptr) return;

    auto pack_row = [&](uint z, uint y) {
        const Vector4* src = storage.data() + (static_cast<usize>(z) * height + y) * width;
        ubyte*         dst = base_ptr + static_cast<usize>(z) * slice_pitch + static_cast<usize>(y) * row_pitch;
        switch (tex->format) {
            case GPUTextureFormat::RGBA8UNORM:
            case GPUTextureFormat::RGBA8UNORM_SRGB:
                for (uint x = 0; x < width; ++x) {
                    const Vector4& c = src[x];
                    ubyte*         p = dst + x * 4;
                    p[0]             = static_cast<ubyte>(std::clamp(c.r, 0.0f, 1.0f) * 255.0f + 0.5f);
                    p[1]             = static_cast<ubyte>(std::clamp(c.g, 0.0f, 1.0f) * 255.0f + 0.5f);
                    p[2]             = static_cast<ubyte>(std::clamp(c.b, 0.0f, 1.0f) * 255.0f + 0.5f);
                    p[3]             = static_cast<ubyte>(std::clamp(c.a, 0.0f, 1.0f) * 255.0f + 0.5f);
                }
                break;
            case GPUTextureFormat::BGRA8UNORM:
            case GPUTextureFormat::BGRA8UNORM_SRGB:
                for (uint x = 0; x < width; ++x) {
                    const Vector4& c = src[x];
                    ubyte*         p = dst + x * 4;
                    p[0]             = static_cast<ubyte>(std::clamp(c.b, 0.0f, 1.0f) * 255.0f + 0.5f);
                    p[1]             = static_cast<ubyte>(std::clamp(c.g, 0.0f, 1.0f) * 255.0f + 0.5f);
                    p[2]             = static_cast<ubyte>(std::clamp(c.r, 0.0f, 1.0f) * 255.0f + 0.5f);
                    p[3]             = static_cast<ubyte>(std::clamp(c.a, 0.0f, 1.0f) * 255.0f + 0.5f);
                }
                break;
            case GPUTextureFormat::RG16FLOAT:
                for (uint x = 0; x < width; ++x) {
                    ushort* h = reinterpret_cast<ushort*>(dst + x * 4);
                    h[0]      = glm::packHalf1x16(src[x].r);
                    h[1]      = glm::packHalf1x16(src[x].g);
                }
                break;
            case GPUTextureFormat::RGBA16FLOAT:
                for (uint x = 0; x < width; ++x) {
                    pack_rgba16f(reinterpret_cast<ushort*>(dst + x * 8), src[x]);
                }
                break;
            default:
                for (uint x = 0; x < width; ++x) {
                    tex->write_rgba(x, y, src[x], z, mip, layer);
                }
                break;
        }
    };

    const uint total_rows = height * depth;
    if (pool && pool->thread_count() > 1 && total_texels >= 16384) {
        pool->parallel_for(total_rows, [&](uint row_idx) {
            pack_row(row_idx / height, row_idx % height);
        });
    } else {
        for (uint z = 0; z < depth; ++z) {
            for (uint y = 0; y < height; ++y) {
                pack_row(z, y);
            }
        }
    }
}
