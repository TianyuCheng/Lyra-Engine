module VisibilityShading;

import lyra;
import GPUDriven.GPUDrivenCommon;
import Common.Material;
import Common.ShadingModel;
import Shading.BuiltinShading;

[[lyra::binding(0, 0)]]
ConstantBuffer<VisCameraData> camera;

[[lyra::binding(1, 0)]]
Texture2D<uint2> vis_buffer;

[[lyra::binding(2, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(3, 0)]]
StructuredBuffer<MaterialParams> materials;

[[lyra::binding(4, 0)]]
ByteAddressBuffer vertex_buffer;

[[lyra::binding(5, 0)]]
ByteAddressBuffer index_buffer;

[[lyra::binding(6, 0)]]
Texture2D<float> shadow_map;

[[lyra::binding(7, 0)]]
SamplerState shadow_sampler;

public struct VisFullScreenOutput
{
    public float4 position : SV_Position;
    public float2 uv       : TEXCOORD0;
};

[shader("vertex")]
public VisFullScreenOutput vsmain(uint vertex_id : SV_VertexID)
{
    VisFullScreenOutput output;
    float2 uv       = float2((vertex_id << 1) & 2, vertex_id & 2);
    output.uv       = uv;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

uint load_index(uint byte_offset, uint index_stride, uint idx_pos)
{
    uint offset = byte_offset + idx_pos * index_stride;
    if (index_stride == 2u) {
        uint aligned = offset & ~3u;
        uint word    = index_buffer.Load<uint>(aligned);
        return (offset & 2u) != 0u ? (word >> 16u) : (word & 0xFFFFu);
    }
    return index_buffer.Load<uint>(offset);
}

/**
 * @brief Perspective-correct screen-space barycentrics from clip-space triangle vertices.
 */
float3 compute_barycentrics(float4 c0, float4 c1, float4 c2, float2 pixel_pos, float2 screen_size)
{
    float2 p0 = c0.xy / max(abs(c0.w), 1e-6);
    float2 p1 = c1.xy / max(abs(c1.w), 1e-6);
    float2 p2 = c2.xy / max(abs(c2.w), 1e-6);

    float2 ndc = float2(
        (pixel_pos.x / max(screen_size.x, 1.0)) * 2.0 - 1.0,
        1.0 - (pixel_pos.y / max(screen_size.y, 1.0)) * 2.0
    );

    float2 e0 = p2 - p1;
    float2 e1 = p0 - p2;
    float2 e2 = p1 - p0;

    float area = e2.x * (-e1.y) - e2.y * (-e1.x);
    if (abs(area) < 1e-9) {
        return float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0);
    }

    float inv_area = -1.0 / area;
    float l0       = ((ndc.x - p1.x) * e0.y - (ndc.y - p1.y) * e0.x) * inv_area;
    float l1       = ((ndc.x - p2.x) * e1.y - (ndc.y - p2.y) * e1.x) * inv_area;
    float l2       = 1.0 - l0 - l1;

    float w0 = l0 / max(c0.w, 1e-6);
    float w1 = l1 / max(c1.w, 1e-6);
    float w2 = l2 / max(c2.w, 1e-6);
    float sum = w0 + w1 + w2;
    if (abs(sum) < 1e-9) {
        return float3(l0, l1, l2);
    }
    return float3(w0, w1, w2) / sum;
}

float evaluate_vis_shadow(float3 world_pos)
{
    if (camera.ambient_color_pad.w < 0.5) {
        return 1.0;
    }

    float4 light_clip = mul(float4(world_pos, 1.0), camera.light_view_proj);
    if (light_clip.w <= 0.0) return 1.0;
    float3 shadow_coords = light_clip.xyz / light_clip.w;

#if defined(__spirv__) || defined(LYRA_VULKAN)
    float2 shadow_uv = float2(shadow_coords.x * 0.5 + 0.5, shadow_coords.y * 0.5 + 0.5);
#else
    float2 shadow_uv = float2(shadow_coords.x * 0.5 + 0.5, 0.5 - shadow_coords.y * 0.5);
#endif

    if (shadow_uv.x < 0.0 || shadow_uv.x > 1.0 || shadow_uv.y < 0.0 || shadow_uv.y > 1.0) {
        return 1.0;
    }

    float current_depth = shadow_coords.z;
    if (current_depth > 1.0) return 1.0;

    float  shadow     = 0.0;
    float  bias       = 0.002;
    float2 texel_size = float2(1.0 / 2048.0, 1.0 / 2048.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float depth_sample = shadow_map.SampleLevel(shadow_sampler, shadow_uv + float2(x, y) * texel_size, 0).r;
            shadow += (current_depth - bias <= depth_sample) ? 1.0 : 0.0;
        }
    }
    return shadow / 9.0;
}

/**
 * @brief Generic deferred Visibility Buffer shading treating all IShadingModel implementations equally.
 */
public float4 evaluate_visibility_shading<TModel : IShadingModel>(VisFullScreenOutput input, out bool out_discard)
{
    out_discard = false;

    int3  coord = int3(int2(input.position.xy), 0);
    uint2 vis   = vis_buffer.Load(coord);
    if (vis.x == 0u) {
        out_discard = true;
        return float4(0.0);
    }

    uint         inst_id = vis.x - 1u;
    uint         prim_id = vis.y;
    InstanceData inst    = instances[inst_id];

    uint target_bucket = asuint(camera.screen_size_params.z);
    if (inst.shading_model_bucket != target_bucket) {
        out_discard = true;
        return float4(0.0);
    }

    MaterialParams mat = materials[inst.material_id];
    if ((mat.flags & 2u) != 0u && mat.base_color.a < mat.alpha_cutoff) {
        out_discard = true;
        return float4(0.0);
    }

    // Random-access triangle indices and vertex attributes
    uint i0 = load_index(inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 0u);
    uint i1 = load_index(inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 1u);
    uint i2 = load_index(inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 2u);

    float3 lp0 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i0 * 12u);
    float3 lp1 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i1 * 12u);
    float3 lp2 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i2 * 12u);

    float4 wp0 = mul(float4(lp0, 1.0), inst.model);
    float4 wp1 = mul(float4(lp1, 1.0), inst.model);
    float4 wp2 = mul(float4(lp2, 1.0), inst.model);

    float4 cp0 = mul(wp0, camera.view_proj);
    float4 cp1 = mul(wp1, camera.view_proj);
    float4 cp2 = mul(wp2, camera.view_proj);

    float3 bary = compute_barycentrics(cp0, cp1, cp2, input.position.xy, camera.screen_size_params.xy);

    float3 world_pos = wp0.xyz * bary.x + wp1.xyz * bary.y + wp2.xyz * bary.z;

    float3 world_normal;
    if (inst.normal_byte_offset != 0xFFFFFFFFu) {
        float3 n0 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + i0 * 12u);
        float3 n1 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + i1 * 12u);
        float3 n2 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + i2 * 12u);
        float3 ln = n0 * bary.x + n1 * bary.y + n2 * bary.z;
        world_normal = normalize(mul(ln, (float3x3)inst.model));
    } else {
        world_normal = normalize(cross(wp1.xyz - wp0.xyz, wp2.xyz - wp0.xyz));
    }

    float2 uv = float2(0.0, 0.0);
    if (inst.uv_byte_offset != 0xFFFFFFFFu) {
        float2 uv0 = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + i0 * 8u);
        float2 uv1 = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + i1 * 8u);
        float2 uv2 = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + i2 * 8u);
        uv = uv0 * bary.x + uv1 * bary.y + uv2 * bary.z;
    }

    SurfaceData surface;
    surface.world_pos   = world_pos;
    surface.normal      = world_normal;
    surface.uv          = uv;
    surface.view_dir    = normalize(camera.camera_pos_fov.xyz - world_pos);
    surface.base_color  = mat.base_color;
    surface.roughness   = mat.roughness;
    surface.metallic    = mat.metallic;
    surface.clear_coat  = mat.clear_coat;
    surface.custom_data = mat.custom_data;

    LightingContext lighting;
    lighting.sun_dir       = normalize(camera.light_dir_intensity.xyz);
    lighting.sun_color     = camera.light_color_ambient.rgb;
    lighting.sun_intensity = camera.light_dir_intensity.w;

    TModel model;
    float4 result = model.evaluate(surface, lighting);
    if ((mat.flags & 4u) == 0u) {
        float shadow = evaluate_vis_shadow(world_pos);
        float3 ambient_fill = surface.base_color.rgb * max(lighting.sun_intensity * 0.12, 0.02);
        result.rgb = result.rgb * shadow + ambient_fill;
        result.rgb += surface.base_color.rgb * camera.ambient_color_pad.rgb * camera.light_color_ambient.w;
    }
    result.rgb += mat.emissive.rgb;
    return result;
}

[shader("fragment")]
public float4 fs_standard(VisFullScreenOutput input) : SV_Target0
{
    bool   should_discard = false;
    float4 color          = evaluate_visibility_shading<StandardShadingModel>(input, should_discard);
    if (should_discard) discard;
    return color;
}

[shader("fragment")]
public float4 fs_clearcoat(VisFullScreenOutput input) : SV_Target0
{
    bool   should_discard = false;
    float4 color          = evaluate_visibility_shading<ClearcoatShadingModel>(input, should_discard);
    if (should_discard) discard;
    return color;
}

[shader("fragment")]
public float4 fs_subsurface(VisFullScreenOutput input) : SV_Target0
{
    bool   should_discard = false;
    float4 color          = evaluate_visibility_shading<SubsurfaceShadingModel>(input, should_discard);
    if (should_discard) discard;
    return color;
}

[shader("fragment")]
public float4 fs_unlit(VisFullScreenOutput input) : SV_Target0
{
    bool   should_discard = false;
    float4 color          = evaluate_visibility_shading<UnlitShadingModel>(input, should_discard);
    if (should_discard) discard;
    return color;
}

[shader("fragment")]
public float4 fsmain(VisFullScreenOutput input) : SV_Target0
{
    bool   should_discard = false;
    float4 color          = evaluate_visibility_shading<StandardShadingModel>(input, should_discard);
    if (should_discard) discard;
    return color;
}
