module DeferredLightingCompute;

import lyra;
import Common.Frame;
import Common.Packing;
import Common.Froxel;
import Common.Lighting;
import Common.Shadows;
import Common.SphericalHarmonics;
import Common.MaterialShader;

public struct DeferredTileParams
{
    public uint target_shading_slot;
    public uint width;
    public uint height;
    public uint pad0;
};

public struct DeferredCameraData
{
    public float4x4 proj;
    public float4x4 view;
    public float4x4 inv_proj;
    public float4x4 inv_view;
    public float4   pos_and_intensity;
    public float4   sun_dir_and_pad;
    public float4   sun_color_and_pad;
    public float4x4         light_view_proj;
    public FroxelGridParams froxel;
    public float4           env_sh[9];
};

[[lyra::binding(0, 0)]] public Texture2D<float4>                gbuffer_normal;
[[lyra::binding(1, 0)]] public Texture2D<uint2>                 gbuffer_material_vis; // R: shading_model_slot, G: material_id
[[lyra::binding(2, 0)]] public Texture2D<float>                 gbuffer_depth;
[[lyra::binding(3, 0)]] public ConstantBuffer<DeferredCameraData> camera;
[[lyra::binding(4, 0)]] public Texture2D<float>                 shadow_map;
[[lyra::binding(5, 0)]] public SamplerState                     shadow_sampler;
[[lyra::binding(6, 0)]] public TextureCube<float4>               environment_map;
[[lyra::binding(7, 0)]] public Texture2D<float4>                 brdf_lut;
[[lyra::binding(8, 0)]] public SamplerState                      environment_sampler;
[[lyra::binding(9, 0)]] public RWTexture2D<float4>               hdr_output;
[[lyra::binding(10, 0)]] public ConstantBuffer<DeferredTileParams> tile_params;
[[lyra::binding(11, 0)]] public ConstantBuffer<FrameUniforms>      frame;

[[lyra::binding(0, 1)]] public ByteAddressBuffer                 material_params_buf;
[[lyra::binding(1, 1)]] public StructuredBuffer<uint>            material_param_offsets;

public void evaluate_deferred_tile_material<TMat : IMaterialShader>(uint3 gid, uint3 gtid)
{
    uint2 pixel = gid.xy * 8u + gtid.xy;
    if (pixel.x >= tile_params.width || pixel.y >= tile_params.height) {
        return;
    }

    int3  coord   = int3(int2(pixel), 0);
    uint2 mat_vis = gbuffer_material_vis.Load(coord);
    if (mat_vis.x != tile_params.target_shading_slot) {
        return;
    }

    float depth = gbuffer_depth.Load(coord);
    if (depth >= 1.0) {
        return;
    }

    float2 uv  = (float2(pixel) + 0.5) / float2(float(tile_params.width), float(tile_params.height));
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

    float4 clip_pos  = float4(ndc, depth, 1.0);
    float4 view_pos  = mul(clip_pos, camera.inv_proj);
    view_pos /= max(abs(view_pos.w), 1e-6);
    float3 world_pos = mul(view_pos, camera.inv_view).xyz;

    float2 oct_n  = gbuffer_normal.Load(coord).rg;
    float3 normal = oct_decode(oct_n);

    uint        mat_id       = mat_vis.y;
    uint        param_offset = material_param_offsets[mat_id];
    TMat.Params params       = material_params_buf.Load<TMat.Params>(param_offset);

    SurfaceInput si;
    si.world_pos        = world_pos;
    si.normal           = normal;
    si.tangent          = float4(1.0, 0.0, 0.0, 1.0);
    si.uv               = uv;
    si.duv_dx           = float2(1.0 / float(tile_params.width), 0.0);
    si.duv_dy           = float2(0.0, 1.0 / float(tile_params.height));
    si.mip_lod          = 0.0;
    si.use_explicit_lod = 0u;
    si.view_dir         = normalize(camera.pos_and_intensity.xyz - world_pos);
    si.material_id      = mat_id;
    si.time             = frame.time;
    si.prev_time        = frame.prev_time;
    si.delta_time       = frame.delta_time;

    var surf = TMat.evaluate_surface(si, params);

    LightSample sun_light;
    sun_light.direction = normalize(camera.sun_dir_and_pad.xyz);
    sun_light.radiance  = camera.sun_color_and_pad.rgb * camera.pos_and_intensity.w;
    sun_light.shadow    = 1.0;

    float3 direct = TMat.evaluate_direct(surf, params, si.view_dir, sun_light);

    IBLContext ibl;
    ibl.environment_map = environment_map;
    ibl.brdf_lut        = brdf_lut;
    ibl.sampler         = environment_sampler;
    ibl.sun_intensity   = camera.pos_and_intensity.w;
    [unroll]
    for (int i = 0; i < 9; ++i) {
        ibl.env_sh.c[i] = camera.env_sh[i].rgb;
    }

    float3 indirect   = TMat.evaluate_indirect(surf, params, si.view_dir, ibl);
    hdr_output[pixel] = float4(direct + indirect, surf.get_opacity());
}
