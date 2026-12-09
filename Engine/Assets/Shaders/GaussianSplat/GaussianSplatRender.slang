import lyra;
import Common.GaussianSplat;

struct GaussianSplatRenderParams
{
    float4x4 view;
    float4x4 proj;
    float4x4 model;
    float4   camera_pos_near; // xyz = camera world pos, w = near plane
    float4   screen_opacity;  // xy = screen_size, z = opacity_scale, w = sh_degree
    float4   focal_tan_fov;   // xy = focal (fx, fy), zw = tan_half_fov (tx, ty)
};

[[lyra::binding(0, 0)]]
ConstantBuffer<GaussianSplatRenderParams> params;

[[lyra::binding(1, 0)]]
StructuredBuffer<GPUGaussianSplat> splats;

[[lyra::binding(2, 0)]]
StructuredBuffer<float4> sh_rest;

[[lyra::binding(3, 0)]]
StructuredBuffer<uint> sorted_indices;

struct VSOutput
{
    float4 position  : SV_Position;
    float4 color_op  : COLOR0;
    float3 conic_rad : TEXCOORD0;
    float2 delta_px  : TEXCOORD1;
};

static const float2 QUAD_CORNERS[6] = {
    float2(-1.0, -1.0),
    float2( 1.0, -1.0),
    float2( 1.0,  1.0),
    float2(-1.0, -1.0),
    float2( 1.0,  1.0),
    float2(-1.0,  1.0),
};

[shader("vertex")]
VSOutput vs_splat(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID)
{
    VSOutput out_v;
    out_v.position  = float4(0.0, 0.0, 2.0, 1.0); // clipped by default
    out_v.color_op  = float4(0.0);
    out_v.conic_rad = float3(0.0);
    out_v.delta_px  = float2(0.0);

    uint             splat_idx = sorted_indices[instance_id];
    GPUGaussianSplat s         = splats[splat_idx];

    float4 world_pos = mul(float4(s.position_radius.xyz, 1.0), params.model);
    float4 view_pos  = mul(world_pos, params.view);
    if (-view_pos.z <= max(params.camera_pos_near.w, 0.05)) {
        return out_v;
    }

    float3x3 model3x3 = transpose((float3x3)params.model);
    float3x3 cov_loc  = compute_covariance_3d(s.scale_opacity.xyz, s.rotation);
    float3x3 cov_wld  = mul(mul(model3x3, cov_loc), transpose(model3x3));
    float3x3 view3x3  = transpose((float3x3)params.view);

    ProjectedGaussian2D proj2d = project_covariance_2d(
        view_pos.xyz,
        cov_wld,
        view3x3,
        params.focal_tan_fov.xy,
        params.focal_tan_fov.zw);

    if (!proj2d.valid || proj2d.radius <= 0.0) {
        return out_v;
    }

    float4 clip_pos = mul(view_pos, params.proj);
    float3 ndc      = clip_pos.xyz / max(clip_pos.w, 1e-5);

    float2 corner   = QUAD_CORNERS[vertex_id % 6u];
    float2 delta_px = corner * proj2d.radius;

    float2 screen_size = max(params.screen_opacity.xy, float2(1.0));
    float  y_flip      = (params.proj[1][1] < 0.0) ? -1.0 : 1.0;
    float2 ndc_offset  = float2(
        delta_px.x * 2.0 / screen_size.x,
        delta_px.y * y_flip * 2.0 / screen_size.y);

    float3 view_dir  = normalize(world_pos.xyz - params.camera_pos_near.xyz);
    uint   sh_degree = uint(params.screen_opacity.w);
    float3 rgb       = evaluate_gaussian_sh(splat_idx, sh_degree, view_dir, s.sh0_flags.xyz, sh_rest);
    float  opacity   = clamp(s.scale_opacity.w * params.screen_opacity.z, 0.0, 1.0);

    out_v.position  = float4(ndc.xy + ndc_offset, ndc.z, 1.0);
    out_v.color_op  = float4(rgb, opacity);
    out_v.conic_rad = proj2d.conic;
    out_v.delta_px  = delta_px;
    return out_v;
}

[shader("fragment")]
float4 fs_splat(VSOutput input) : SV_Target0
{
    float2 d     = input.delta_px;
    float3 conic = input.conic_rad;
    float  power = -0.5 * (conic.x * d.x * d.x + conic.z * d.y * d.y) - conic.y * d.x * d.y;
    if (power > 0.0) {
        discard;
    }

    float alpha = min(0.99, input.color_op.w * exp(power));
    if (alpha < (1.0 / 255.0)) {
        discard;
    }

    // Premultiplied alpha output for back-to-front Over compositing (ONE, ONE_MINUS_SRC_ALPHA)
    return float4(input.color_op.rgb * alpha, alpha);
}
