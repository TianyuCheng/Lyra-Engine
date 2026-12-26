module GaussianSplat;

// =============================================================================
// 1. GPU Splat Buffer Layout (Mirrors Engine/Include/Lyra/Rendering/GaussianSplat.h)
// =============================================================================

/**
 * @brief Core per-splat GPU record (64 bytes, 16-byte aligned).
 */
public struct GPUGaussianSplat
{
    public float4 position_radius; // xyz = position, w = 3-sigma bounding radius
    public float4 scale_opacity;   // xyz = linear scale, w = linear opacity [0, 1]
    public float4 rotation;        // xyzw = unit quaternion
    public float4 sh0_flags;       // xyz = SH0 DC coefficients, w = packed flags
};

/**
 * @brief Result of projecting a 3D Gaussian covariance into 2D screen space.
 */
public struct ProjectedGaussian2D
{
    public float3 cov2d;   // (cov_xx, cov_xy, cov_yy)
    public float3 conic;   // inverse 2x2 covariance (inv_xx, inv_xy, inv_yy)
    public float  radius;  // 3-sigma bounding radius in pixels
    public bool   valid;   // false if determinant is degenerate
};

// =============================================================================
// 2. Covariance Construction & EWA Splatting 2D Projection
// =============================================================================

/**
 * @brief Convert a quaternion (x, y, z, w) into a 3x3 rotation matrix.
 */
public float3x3 quaternion_to_matrix3(float4 q)
{
    float4 nq = normalize(q);
    float  x  = nq.x;
    float  y  = nq.y;
    float  z  = nq.z;
    float  w  = nq.w;

    float xx = x * x;
    float yy = y * y;
    float zz = z * z;
    float xy = x * y;
    float xz = x * z;
    float yz = y * z;
    float wx = w * x;
    float wy = w * y;
    float wz = w * z;

    return float3x3(
        1.0 - 2.0 * (yy + zz), 2.0 * (xy - wz),       2.0 * (xz + wy),
        2.0 * (xy + wz),       1.0 - 2.0 * (xx + zz), 2.0 * (yz - wx),
        2.0 * (xz - wy),       2.0 * (yz + wx),       1.0 - 2.0 * (xx + yy));
}

/**
 * @brief Compute symmetric 3D covariance matrix Sigma = R * S * S^T * R^T.
 */
public float3x3 compute_covariance_3d(float3 scale, float4 rotation)
{
    float3x3 R = quaternion_to_matrix3(rotation);
    float3x3 M = float3x3(
        R[0] * scale.x,
        R[1] * scale.y,
        R[2] * scale.z);
    // Reinterpret M columns/rows: M_col = R * diag(scale), Sigma = M_col * M_col^T
    float3x3 RS = float3x3(
        R[0][0] * scale.x, R[0][1] * scale.y, R[0][2] * scale.z,
        R[1][0] * scale.x, R[1][1] * scale.y, R[1][2] * scale.z,
        R[2][0] * scale.x, R[2][1] * scale.y, R[2][2] * scale.z);
    return mul(RS, transpose(RS));
}

/**
 * @brief Project 3D world-space covariance to 2D screen-space covariance (EWA splatting).
 * @param mean_view   Gaussian center in camera view space (negative Z forward or positive Z forward).
 * @param cov3d_world Symmetric 3x3 world-space covariance matrix.
 * @param view3x3     Upper-left 3x3 of the camera view matrix.
 * @param focal       Focal length in pixels (fx, fy).
 * @param tan_fov     Tangent of half field-of-view (tan(fov_x * 0.5), tan(fov_y * 0.5)).
 */
public ProjectedGaussian2D project_covariance_2d(
    float3   mean_view,
    float3x3 cov3d_world,
    float3x3 view3x3,
    float2   focal,
    float2   tan_fov)
{
    ProjectedGaussian2D out_proj;
    out_proj.cov2d  = float3(0.0);
    out_proj.conic  = float3(0.0);
    out_proj.radius = 0.0;
    out_proj.valid  = false;

    float z = abs(mean_view.z);
    if (z < 1e-4) {
        return out_proj;
    }

    float lim_x = 1.3 * tan_fov.x;
    float lim_y = 1.3 * tan_fov.y;
    float tx    = clamp(mean_view.x / z, -lim_x, lim_x) * z;
    float ty    = clamp(mean_view.y / z, -lim_y, lim_y) * z;

    float inv_z  = 1.0 / z;
    float inv_z2 = inv_z * inv_z;

    float3x3 J = float3x3(
        focal.x * inv_z, 0.0,             -(focal.x * tx) * inv_z2,
        0.0,             focal.y * inv_z, -(focal.y * ty) * inv_z2,
        0.0,             0.0,             0.0);

    float3x3 T     = mul(J, view3x3);
    float3x3 cov2d = mul(mul(T, cov3d_world), transpose(T));

    // Low-pass filter to ensure minimum 0.3px variance and numerical stability
    float xx = cov2d[0][0] + 0.3;
    float xy = cov2d[0][1];
    float yy = cov2d[1][1] + 0.3;

    float det = xx * yy - xy * xy;
    if (det <= 1e-6) {
        return out_proj;
    }

    float inv_det = 1.0 / det;
    float mid     = 0.5 * (xx + yy);
    float disc    = sqrt(max(0.1, mid * mid - det));
    float lambda1 = mid + disc;
    float lambda2 = max(0.0, mid - disc);

    out_proj.cov2d  = float3(xx, xy, yy);
    out_proj.conic  = float3(yy * inv_det, -xy * inv_det, xx * inv_det);
    out_proj.radius = ceil(3.0 * sqrt(max(lambda1, lambda2)));
    out_proj.valid  = true;
    return out_proj;
}

// =============================================================================
// 3. Spherical Harmonics Color Evaluation (Degrees 0..3)
// =============================================================================

static const float SH_C0 = 0.28209479177387814;
static const float SH_C1 = 0.4886025119029199;
static const float SH_C2[5] = {
    1.0925484305920792,
    -1.0925484305920792,
    0.31539156525252005,
    -1.0925484305920792,
    0.5462742152960396,
};
static const float SH_C3[7] = {
    -0.5900435899266435,
    2.890611442640554,
    -0.4570457994644658,
    0.3731763325901154,
    -0.4570457994644658,
    1.445305721320277,
    -0.5900435899266435,
};

/**
 * @brief Fetch scalar float from packed float4 SH rest buffer.
 */
float fetch_sh_scalar(StructuredBuffer<float4> sh_rest, uint base_float4, uint scalar_idx)
{
    float4 v = sh_rest[base_float4 + (scalar_idx >> 2u)];
    uint   c = scalar_idx & 3u;
    if (c == 0u) return v.x;
    if (c == 1u) return v.y;
    if (c == 2u) return v.z;
    return v.w;
}

float3 fetch_sh_rgb(StructuredBuffer<float4> sh_rest, uint base_float4, uint coeff_idx)
{
    uint s = coeff_idx * 3u;
    return float3(
        fetch_sh_scalar(sh_rest, base_float4, s + 0u),
        fetch_sh_scalar(sh_rest, base_float4, s + 1u),
        fetch_sh_scalar(sh_rest, base_float4, s + 2u));
}

/**
 * @brief Evaluate view-dependent RGB color from SH0 + optional SH1..3 coefficients.
 */
public float3 evaluate_gaussian_sh(
    uint                     splat_idx,
    uint                     sh_degree,
    float3                   dir,
    float3                   sh0,
    StructuredBuffer<float4> sh_rest)
{
    float3 result = SH_C0 * sh0;
    if (sh_degree == 0u) {
        return max(result + 0.5, float3(0.0));
    }

    uint float4_stride = (sh_degree == 1u) ? 3u : ((sh_degree == 2u) ? 6u : 12u);
    uint base_f4       = splat_idx * float4_stride;

    float x = dir.x;
    float y = dir.y;
    float z = dir.z;

    // Band 1 (coefficients 0..2)
    result = result
        - SH_C1 * y * fetch_sh_rgb(sh_rest, base_f4, 0u)
        + SH_C1 * z * fetch_sh_rgb(sh_rest, base_f4, 1u)
        - SH_C1 * x * fetch_sh_rgb(sh_rest, base_f4, 2u);

    if (sh_degree >= 2u) {
        float xx = x * x;
        float yy = y * y;
        float zz = z * z;
        float xy = x * y;
        float yz = y * z;
        float xz = x * z;

        // Band 2 (coefficients 3..7)
        result = result
            + SH_C2[0] * xy * fetch_sh_rgb(sh_rest, base_f4, 3u)
            + SH_C2[1] * yz * fetch_sh_rgb(sh_rest, base_f4, 4u)
            + SH_C2[2] * (2.0 * zz - xx - yy) * fetch_sh_rgb(sh_rest, base_f4, 5u)
            + SH_C2[3] * xz * fetch_sh_rgb(sh_rest, base_f4, 6u)
            + SH_C2[4] * (xx - yy) * fetch_sh_rgb(sh_rest, base_f4, 7u);

        if (sh_degree >= 3u) {
            // Band 3 (coefficients 8..14)
            result = result
                + SH_C3[0] * y * (3.0 * xx - yy) * fetch_sh_rgb(sh_rest, base_f4, 8u)
                + SH_C3[1] * xy * z * fetch_sh_rgb(sh_rest, base_f4, 9u)
                + SH_C3[2] * y * (4.0 * zz - xx - yy) * fetch_sh_rgb(sh_rest, base_f4, 10u)
                + SH_C3[3] * z * (2.0 * zz - 3.0 * xx - 3.0 * yy) * fetch_sh_rgb(sh_rest, base_f4, 11u)
                + SH_C3[4] * x * (4.0 * zz - xx - yy) * fetch_sh_rgb(sh_rest, base_f4, 12u)
                + SH_C3[5] * z * (xx - yy) * fetch_sh_rgb(sh_rest, base_f4, 13u)
                + SH_C3[6] * x * (xx - 3.0 * yy) * fetch_sh_rgb(sh_rest, base_f4, 14u);
        }
    }

    return max(result + 0.5, float3(0.0));
}
