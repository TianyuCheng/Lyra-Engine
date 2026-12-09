import lyra;
import Common.Sort;
import Common.GaussianSplat;

struct GaussianSplatCullParams
{
    float4x4 view;
    float4x4 proj;
    float4x4 model;
    float4   camera_pos_near; // xyz = camera world pos, w = near plane
    float4   screen_opacity;  // xy = screen_size, z = opacity_scale, w = sh_degree
    uint     splat_count;
    uint     pad0;
    uint     pad1;
    uint     pad2;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<GaussianSplatCullParams> params;

[[lyra::binding(1, 0)]]
StructuredBuffer<GPUGaussianSplat> splats;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<uint> out_keys;

[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint> out_values;

[[lyra::binding(4, 0)]]
RWStructuredBuffer<uint> out_visible_count;

[shader("compute")]
[numthreads(256, 1, 1)]
void cs_cull_and_key(uint3 tid : SV_DispatchThreadID)
{
    uint idx = tid.x;
    if (idx >= params.splat_count) {
        return;
    }

    GPUGaussianSplat s       = splats[idx];
    float            opacity = s.scale_opacity.w * params.screen_opacity.z;
    if (opacity <= (1.0 / 255.0)) {
        return;
    }

    float4 world_pos = mul(float4(s.position_radius.xyz, 1.0), params.model);
    float4 view_pos  = mul(world_pos, params.view);

    // Camera looks down -Z in view space; reject splats behind near plane
    float depth = -view_pos.z;
    if (depth <= max(params.camera_pos_near.w, 0.05)) {
        return;
    }

    float4 clip_pos = mul(view_pos, params.proj);
    if (clip_pos.w <= 1e-4) {
        return;
    }

    // Generous NDC frustum guard (accounts for 3-sigma splat screen extent)
    float3 ndc = clip_pos.xyz / clip_pos.w;
    if (abs(ndc.x) > 1.35 || abs(ndc.y) > 1.35 || ndc.z < 0.0 || ndc.z > 1.0) {
        return;
    }

    uint dst = 0u;
    InterlockedAdd(out_visible_count[0], 1u, dst);
    out_keys[dst]   = float_to_sortable_uint_desc(depth); // back-to-front
    out_values[dst] = idx;
}
