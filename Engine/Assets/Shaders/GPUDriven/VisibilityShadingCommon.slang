module VisibilityShadingCommon;

import lyra;
import Common.Frame;
import Common.Packing;
import Common.Material;
import Common.MaterialShader;
import GPUDriven.GPUDrivenCommon;

public uint load_vis_index(ByteAddressBuffer index_buffer, uint byte_offset, uint index_stride, uint idx_pos)
{
    uint offset = byte_offset + idx_pos * index_stride;
    if (index_stride == 2u) {
        uint aligned = offset & ~3u;
        uint word    = index_buffer.Load<uint>(aligned);
        return (offset & 2u) != 0u ? (word >> 16u) : (word & 0xFFFFu);
    }
    return index_buffer.Load<uint>(offset);
}

public float3 compute_vis_barycentrics(float4 cp0, float4 cp1, float4 cp2, float2 pixel_pos, float2 screen_size)
{
    float2 ndc0 = cp0.xy / max(abs(cp0.w), 1e-6) * sign(cp0.w);
    float2 ndc1 = cp1.xy / max(abs(cp1.w), 1e-6) * sign(cp1.w);
    float2 ndc2 = cp2.xy / max(abs(cp2.w), 1e-6) * sign(cp2.w);

    float2 s0 = float2(ndc0.x * 0.5 + 0.5, 0.5 - ndc0.y * 0.5) * screen_size;
    float2 s1 = float2(ndc1.x * 0.5 + 0.5, 0.5 - ndc1.y * 0.5) * screen_size;
    float2 s2 = float2(ndc2.x * 0.5 + 0.5, 0.5 - ndc2.y * 0.5) * screen_size;

    float2 v0   = s1 - s0;
    float2 v1   = s2 - s0;
    float2 vp   = pixel_pos - s0;
    float  area = v0.x * v1.y - v0.y * v1.x;
    if (abs(area) < 1e-6) {
        return float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0);
    }

    float inv_area = -1.0 / area;
    float l1       = (v1.x * vp.y - v1.y * vp.x) * inv_area;
    float l2       = (vp.x * v0.y - vp.y * v0.x) * inv_area;
    float l0       = 1.0 - l1 - l2;

    float w0 = l0 / max(cp0.w, 1e-6);
    float w1 = l1 / max(cp1.w, 1e-6);
    float w2 = l2 / max(cp2.w, 1e-6);
    float sum = w0 + w1 + w2;
    if (abs(sum) < 1e-9) {
        return float3(l0, l1, l2);
    }
    return float3(w0, w1, w2) / sum;
}

public float evaluate_vis_shadow_map(
    VisCameraData   camera,
    Texture2D<float> shadow_map,
    SamplerState    shadow_sampler,
    float3          world_pos)
{
    if (camera.ambient_color_pad.w < 0.5) {
        return 1.0;
    }

    float4 light_clip = mul(float4(world_pos, 1.0), camera.light_view_proj);
    if (light_clip.w <= 0.0) return 1.0;
    float3 shadow_coords = light_clip.xyz / light_clip.w;

    float2 shadow_uv = float2(shadow_coords.x * 0.5 + 0.5, 0.5 - shadow_coords.y * 0.5);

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

struct VisSurfaceEvalInput
{
    SurfaceInput   si;
    MaterialParams mat;
};

bool prepare_vis_surface_input(
    VisCameraData                    camera,
    FrameUniforms                    frame,
    Texture2D<uint2>                 vis_buffer,
    StructuredBuffer<InstanceData>   instances,
    StructuredBuffer<MaterialParams> materials,
    ByteAddressBuffer                vertex_buffer,
    ByteAddressBuffer                index_buffer,
    float2                           pixel_pos,
    out VisSurfaceEvalInput          out_eval)
{
    out_eval = (VisSurfaceEvalInput)0;

    int3  coord = int3(int2(pixel_pos), 0);
    uint2 vis   = vis_buffer.Load(coord);
    if (vis.x == 0u) {
        return false;
    }

    uint         inst_id = vis.x - 1u;
    uint         prim_id = vis.y;
    InstanceData inst    = instances[inst_id];

    uint target_bucket = asuint(camera.screen_size_params.z);
    if (inst.shading_model_bucket != target_bucket) {
        return false;
    }

    MaterialParams mat = materials[inst.material_id];
    if ((mat.flags & 2u) != 0u && mat.base_color.a < mat.alpha_cutoff) {
        return false;
    }

    uint i0 = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 0u);
    uint i1 = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 1u);
    uint i2 = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 2u);

    float3 lp0 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i0 * 12u);
    float3 lp1 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i1 * 12u);
    float3 lp2 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i2 * 12u);

    float4 wp0 = mul(float4(lp0, 1.0), inst.model);
    float4 wp1 = mul(float4(lp1, 1.0), inst.model);
    float4 wp2 = mul(float4(lp2, 1.0), inst.model);

    float4 cp0 = mul(wp0, camera.view_proj);
    float4 cp1 = mul(wp1, camera.view_proj);
    float4 cp2 = mul(wp2, camera.view_proj);

    float3 bary      = compute_vis_barycentrics(cp0, cp1, cp2, pixel_pos, camera.screen_size_params.xy);
    float3 world_pos = wp0.xyz * bary.x + wp1.xyz * bary.y + wp2.xyz * bary.z;

    float3 world_normal;
    if (inst.normal_byte_offset != 0xFFFFFFFFu) {
        float3 n0    = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + i0 * 12u);
        float3 n1    = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + i1 * 12u);
        float3 n2    = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + i2 * 12u);
        float3 ln    = n0 * bary.x + n1 * bary.y + n2 * bary.z;
        world_normal = normalize(mul(ln, (float3x3)inst.model));
    } else {
        world_normal = normalize(cross(wp1.xyz - wp0.xyz, wp2.xyz - wp0.xyz));
    }

    float2 uv     = float2(0.0, 0.0);
    float2 duv_dx = float2(0.0, 0.0);
    float2 duv_dy = float2(0.0, 0.0);
    if (inst.uv_byte_offset != 0xFFFFFFFFu) {
        float2 uv0    = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + i0 * 8u);
        float2 uv1    = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + i1 * 8u);
        float2 uv2    = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + i2 * 8u);
        uv            = uv0 * bary.x + uv1 * bary.y + uv2 * bary.z;
        float3 bary_x = compute_vis_barycentrics(cp0, cp1, cp2, pixel_pos + float2(1.0, 0.0), camera.screen_size_params.xy);
        float3 bary_y = compute_vis_barycentrics(cp0, cp1, cp2, pixel_pos + float2(0.0, 1.0), camera.screen_size_params.xy);
        duv_dx        = (uv0 * bary_x.x + uv1 * bary_x.y + uv2 * bary_x.z) - uv;
        duv_dy        = (uv0 * bary_y.x + uv1 * bary_y.y + uv2 * bary_y.z) - uv;
    }

    SurfaceInput si;
    si.world_pos        = world_pos;
    si.normal           = world_normal;
    si.tangent          = float4(1.0, 0.0, 0.0, 1.0);
    si.uv               = uv;
    si.duv_dx           = duv_dx;
    si.duv_dy           = duv_dy;
    si.mip_lod          = 0.0;
    si.use_explicit_lod = 0u;
    si.view_dir         = normalize(camera.camera_pos_fov.xyz - world_pos);
    si.material_id      = inst.material_id;
    si.time             = frame.time;
    si.prev_time        = frame.prev_time;
    si.delta_time       = frame.delta_time;

    out_eval.si  = si;
    out_eval.mat = mat;
    return true;
}

public float4 evaluate_vis_surface_material<TMat : IMaterialShader>(
    VisCameraData                    camera,
    FrameUniforms                    frame,
    Texture2D<uint2>                 vis_buffer,
    StructuredBuffer<InstanceData>   instances,
    StructuredBuffer<MaterialParams> materials,
    ByteAddressBuffer                material_params,
    ByteAddressBuffer                vertex_buffer,
    ByteAddressBuffer                index_buffer,
    Texture2D<float>                 shadow_map,
    SamplerState                     shadow_sampler,
    float2                           pixel_pos,
    out bool                         out_discard)
{
    VisSurfaceEvalInput eval;
    if (!prepare_vis_surface_input(camera, frame, vis_buffer, instances, materials, vertex_buffer, index_buffer, pixel_pos, eval)) {
        out_discard = true;
        return float4(0.0);
    }
    out_discard = false;

    TMat.Params params = material_params.Load<TMat.Params>(eval.mat.custom_params_offset);
    var         surf   = TMat.evaluate_surface(eval.si, params);

    if ((eval.mat.flags & 4u) != 0u) {
        return float4(surf.get_emissive(), surf.get_opacity());
    }

    LightSample light;
    light.direction = normalize(camera.light_dir_intensity.xyz);
    light.radiance  = camera.light_color_ambient.rgb * camera.light_dir_intensity.w;
    light.shadow    = evaluate_vis_shadow_map(camera, shadow_map, shadow_sampler, eval.si.world_pos);

    float3 direct  = TMat.evaluate_direct(surf, params, eval.si.view_dir, light);
    float3 ambient = surf.get_albedo_hint() * (
        max(camera.light_dir_intensity.w * 0.03, 0.04) * light.shadow +
        max(camera.light_dir_intensity.w * 0.12, 0.02) +
        camera.ambient_color_pad.rgb * camera.light_color_ambient.w);
    return float4(direct + ambient + surf.get_emissive(), surf.get_opacity());
}

public struct VisGBufferOutput
{
    public float4 albedo_occlusion          : SV_Target0;
    public float4 normal_roughness_metallic : SV_Target1;
    public float4 emissive                  : SV_Target2;
    public uint2  shading_model_clearcoat   : SV_Target3;
};

public VisGBufferOutput evaluate_vis_gbuffer<TMat : IMaterialShader>(
    VisCameraData                    camera,
    FrameUniforms                    frame,
    Texture2D<uint2>                 vis_buffer,
    StructuredBuffer<InstanceData>   instances,
    StructuredBuffer<MaterialParams> materials,
    ByteAddressBuffer                material_params,
    ByteAddressBuffer                vertex_buffer,
    ByteAddressBuffer                index_buffer,
    float2                           pixel_pos)
{
    VisSurfaceEvalInput eval;
    if (!prepare_vis_surface_input(camera, frame, vis_buffer, instances, materials, vertex_buffer, index_buffer, pixel_pos, eval)) {
        discard;
    }

    TMat.Params params = material_params.Load<TMat.Params>(eval.mat.custom_params_offset);
    var         surf   = TMat.evaluate_surface(eval.si, params);

    VisGBufferOutput output;
    output.albedo_occlusion          = float4(surf.get_albedo_hint(), 1.0);
    output.normal_roughness_metallic = float4(oct_encode(surf.get_world_normal()), eval.mat.roughness, eval.mat.metallic);
    output.emissive                  = float4(surf.get_emissive(), 1.0);
    uint clear_coat_quantized        = uint(clamp(eval.mat.clear_coat, 0.0, 1.0) * 255.0 + 0.5);
    uint shading_model               = ((eval.mat.flags & 4u) != 0u) ? 0u : 1u;
    output.shading_model_clearcoat   = uint2(shading_model, clear_coat_quantized);
    return output;
}
