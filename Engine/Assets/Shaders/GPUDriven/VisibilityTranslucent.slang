module VisibilityTranslucent;

import lyra;
import Common.Frame;
import Common.Material;
import Common.MaterialShader;
import Shading.Standard;
import GPUDriven.GPUDrivenCommon;
import GPUDriven.VisibilityShadingCommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VisCameraData> camera;

[[lyra::binding(1, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(2, 0)]]
StructuredBuffer<MaterialParams> materials;

[[lyra::binding(3, 0)]]
ByteAddressBuffer vertex_buffer;

[[lyra::binding(4, 0)]]
ByteAddressBuffer index_buffer;

[[lyra::binding(5, 0)]]
Texture2D<float> shadow_map;

[[lyra::binding(6, 0)]]
SamplerState shadow_sampler;

[[lyra::binding(7, 0)]]
ConstantBuffer<FrameUniforms> frame;

public struct VisTranslucentOutput
{
    public float4 position                  : SV_Position;
    public float3 world_pos                 : TEXCOORD0;
    public float3 world_normal              : TEXCOORD1;
    public float2 uv                        : TEXCOORD2;
    public nointerpolation uint instance_id : INSTANCE_ID;
};

[shader("vertex")]
public VisTranslucentOutput vsmain(uint vertex_id : SV_VertexID)
{
    VisTranslucentOutput output;
    uint                 inst_id = asuint(camera.screen_size_params.w);
    InstanceData         inst    = instances[inst_id];

    uint   idx       = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + vertex_id);
    float3 pos       = vertex_buffer.Load<float3>(inst.vertex_byte_offset + idx * 12u);
    float4 world_pos = mul(float4(pos, 1.0), inst.model);

    float3 world_normal = float3(0.0, 1.0, 0.0);
    if (inst.normal_byte_offset != 0xFFFFFFFFu) {
        float3 ln = vertex_buffer.Load<float3>(inst.vertex_byte_offset + inst.normal_byte_offset + idx * 12u);
        world_normal = normalize(mul(ln, (float3x3)inst.model));
    }

    float2 uv = float2(0.0, 0.0);
    if (inst.uv_byte_offset != 0xFFFFFFFFu) {
        uv = vertex_buffer.Load<float2>(inst.vertex_byte_offset + inst.uv_byte_offset + idx * 8u);
    }

    output.position     = mul(world_pos, camera.view_proj);
    output.world_pos    = world_pos.xyz;
    output.world_normal = world_normal;
    output.uv           = uv;
    output.instance_id  = inst_id;
    return output;
}

[shader("fragment")]
public float4 fsmain(VisTranslucentOutput input) : SV_Target0
{
    InstanceData   inst = instances[input.instance_id];
    MaterialParams mat  = materials[inst.material_id];

    SurfaceInput si;
    si.world_pos        = input.world_pos;
    si.normal           = normalize(input.world_normal);
    si.tangent          = float4(1.0, 0.0, 0.0, 1.0);
    si.uv               = input.uv;
    si.duv_dx           = float2(0.0);
    si.duv_dy           = float2(0.0);
    si.mip_lod          = 0.0;
    si.use_explicit_lod = 1u;
    si.view_dir         = normalize(camera.camera_pos_fov.xyz - input.world_pos);
    si.material_id      = inst.material_id;
    si.time             = frame.time;
    si.prev_time        = frame.prev_time;
    si.delta_time       = frame.delta_time;

    StandardParams params;
    params.base_color                    = mat.base_color;
    params.emissive                      = mat.emissive;
    params.metallic                      = mat.metallic;
    params.roughness                     = mat.roughness;
    params.occlusion                     = 1.0;
    params.alpha_cutoff                  = mat.alpha_cutoff;
    params.normal_scale                  = 1.0;
    params.base_color_tex.index          = INVALID_TEXTURE_INDEX;
    params.base_color_tex.sampler        = 0u;
    params.metallic_roughness_tex.index   = INVALID_TEXTURE_INDEX;
    params.metallic_roughness_tex.sampler = 0u;

    PBRSurface surf = StandardMaterial.evaluate_surface(si, params);

    LightSample light;
    light.direction = normalize(camera.light_dir_intensity.xyz);
    light.radiance  = camera.light_color_ambient.rgb * camera.light_dir_intensity.w;
    light.shadow    = evaluate_vis_shadow_map(camera, shadow_map, shadow_sampler, input.world_pos);

    float3 direct  = StandardMaterial.evaluate_direct(surf, params, si.view_dir, light);
    float3 ambient = surf.base_color.rgb * (max(camera.light_dir_intensity.w * 0.12, 0.02) + camera.ambient_color_pad.rgb * camera.light_color_ambient.w);
    return float4(direct + ambient + surf.emissive, mat.base_color.a);
}
