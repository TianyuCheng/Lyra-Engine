module Forward;

import lyra;
import Common.BSDF;
import Common.Frame;
import Common.Froxel;
import Common.Lighting;
import Common.Shadows;
import Common.MaterialShader;
import Common.SphericalHarmonics;

public struct Camera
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

    public property float3 pos           { get { return pos_and_intensity.xyz; } }
    public property float  sun_intensity { get { return pos_and_intensity.w; } }
    public property float3 sun_dir       { get { return sun_dir_and_pad.xyz; } }
    public property float3 sun_color     { get { return sun_color_and_pad.xyz; } }
    public property float2 screen_size   { get { return froxel.screen_resolution; } }
    public property float  near_plane    { get { return froxel.near_plane; } }
    public property float  far_plane     { get { return froxel.far_plane; } }
    public property uint3  grid_dim      { get { return froxel.grid_dim; } }
};

[[lyra::binding(0, 0)]]
public ConstantBuffer<Camera> camera;

[[lyra::binding(1, 0)]]
public Texture2D<float> shadow_map;

[[lyra::binding(2, 0)]]
public SamplerState shadow_sampler;

[[lyra::binding(3, 0)]]
public StructuredBuffer<ClusterRecord> cluster_grid;

[[lyra::binding(4, 0)]]
public StructuredBuffer<uint> light_index_list;

[[lyra::binding(5, 0)]]
public StructuredBuffer<LightData> lights;

[[lyra::binding(6, 0)]]
public TextureCube<float4> environment_map;

[[lyra::binding(7, 0)]]
public Texture2D<float4> brdf_lut;

[[lyra::binding(8, 0)]]
public SamplerState environment_sampler;

[[lyra::binding(9, 0)]]
public Texture2DArray<float> spot_shadow_maps;

[[lyra::binding(10, 0)]]
public TextureCubeArray<float> point_shadow_cubes;

[[lyra::binding(11, 0)]]
public StructuredBuffer<SpotShadowData> spot_shadows;

[[lyra::binding(12, 0)]]
public ByteAddressBuffer material_params;

[[lyra::binding(13, 0)]]
public ConstantBuffer<FrameUniforms> frame;

[[lyra::binding(0, 1)]]
public ByteAddressBuffer vertex_buffer;

public struct InstanceData
{
    public float4x4 model;
    public float4   base_color;
    public float    roughness;
    public float    metallic;
    public float    clear_coat;
    public uint     material_id;
    public uint     position_offset;
    public uint     normal_offset;
    public uint     uv_offset;
    public uint     params_offset;
};

[[lyra::immediates]]
public ConstantBuffer<InstanceData> instance_data;

public struct VertexOutput
{
    public float4 position  : SV_Position;
    public float3 normal    : NORMAL;
    public float2 uv        : TEXCOORD0;
    public float3 world_pos : TEXCOORD1;
};

public float evaluate_shadow(float3 world_pos)
{
    float4 light_clip = mul(float4(world_pos, 1.0), camera.light_view_proj);
    if (light_clip.w <= 0.0) return 1.0;
    float3 shadow_coords = light_clip.xyz / light_clip.w;

    float2 shadow_uv = float2(shadow_coords.x * 0.5 + 0.5, 0.5 - shadow_coords.y * 0.5);

    if (shadow_uv.x < 0.0 || shadow_uv.x > 1.0 || shadow_uv.y < 0.0 || shadow_uv.y > 1.0) {
        return 1.0;
    }

    float current_depth = shadow_coords.z;
    if (current_depth > 1.0) return 1.0;

    float shadow = 0.0;
    float bias = 0.002;
    float2 texel_size = float2(1.0 / 2048.0, 1.0 / 2048.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float depth_sample = shadow_map.SampleLevel(shadow_sampler, shadow_uv + float2(x, y) * texel_size, 0).r;
            shadow += (current_depth - bias <= depth_sample) ? 1.0 : 0.0;
        }
    }
    return shadow / 9.0;
}

// ---------------------------------------------------------------------------
// Generic IMaterialShader Forward+ pass template (specialized per .matshader)
// ---------------------------------------------------------------------------

public VertexOutput forward_vsmain_material<TMat : IMaterialShader>(uint vertex_id : SV_VertexID)
{
    const uint INVALID_STREAM_OFFSET = 0xFFFFFFFFu;

    VertexAttributes v;
    v.position = (instance_data.position_offset != INVALID_STREAM_OFFSET)
                     ? vertex_buffer.Load<float3>(instance_data.position_offset + vertex_id * 12)
                     : float3(0.0, 0.0, 0.0);
    v.normal   = (instance_data.normal_offset != INVALID_STREAM_OFFSET)
                     ? vertex_buffer.Load<float3>(instance_data.normal_offset + vertex_id * 12)
                     : float3(0.0, 1.0, 0.0);
    v.tangent  = float4(1.0, 0.0, 0.0, 1.0);
    v.uv       = (instance_data.uv_offset != INVALID_STREAM_OFFSET)
                     ? vertex_buffer.Load<float2>(instance_data.uv_offset + vertex_id * 8)
                     : float2(0.0, 0.0);

    GeometryContext ctx;
    ctx.model       = instance_data.model;
    ctx.time        = frame.time;
    ctx.prev_time   = frame.prev_time;
    ctx.delta_time  = frame.delta_time;
    ctx.instance_id = instance_data.material_id;
    ctx.vertex_id   = vertex_id;

    TMat.Params params = material_params.Load<TMat.Params>(instance_data.params_offset);
    TMat.deform_vertex(v, ctx, params);

    VertexOutput output;
    float4 world_pos = mul(float4(v.position, 1.0), instance_data.model);
    output.world_pos = world_pos.xyz;
    output.position  = mul(mul(world_pos, camera.view), camera.proj);
    output.normal    = mul(v.normal, (float3x3)instance_data.model);
    output.uv        = v.uv;
    return output;
}

public float4 evaluate_forward_material<TMat : IMaterialShader>(VertexOutput input)
{
    SurfaceInput si;
    si.world_pos        = input.world_pos;
    si.normal           = normalize(input.normal);
    si.tangent          = float4(1.0, 0.0, 0.0, 1.0);
    si.uv               = input.uv;
    si.duv_dx           = ddx(input.uv);
    si.duv_dy           = ddy(input.uv);
    si.mip_lod          = 0.0;
    si.use_explicit_lod = 0u;
    si.view_dir         = normalize(camera.pos - input.world_pos);
    si.material_id      = instance_data.material_id;
    si.time             = frame.time;
    si.prev_time        = frame.prev_time;
    si.delta_time       = frame.delta_time;

    TMat.Params params = material_params.Load<TMat.Params>(instance_data.params_offset);
    var         surf   = TMat.evaluate_surface(si, params);

    float3 V = si.view_dir;

    // Directional sun light
    LightSample sun_light;
    sun_light.direction = normalize(camera.sun_dir);
    sun_light.radiance  = camera.sun_color * camera.sun_intensity;
    sun_light.shadow    = evaluate_shadow(si.world_pos);
    float3 direct       = TMat.evaluate_direct(surf, params, V, sun_light);

    // Clustered point and spot lights (Forward+)
    if (camera.grid_dim.x > 0 && camera.grid_dim.y > 0 && camera.grid_dim.z > 0) {
        float4 view_pos = mul(float4(si.world_pos, 1.0), camera.view);
        uint   cluster_index = compute_cluster_index(
            input.position.xy,
            view_pos.z,
            camera.froxel
        );

        ClusterRecord record = cluster_grid[cluster_index];
        for (uint li = 0; li < record.count; ++li) {
            uint           light_idx = light_index_list[record.offset + li];
            EvaluatedLight eval_light;
            if (evaluate_analytical_light(lights[light_idx], si.world_pos, eval_light)) {
                float local_shadow = 1.0;
                if (lights[light_idx].cast_shadows != 0 && lights[light_idx].shadow_index >= 0) {
                    if (lights[light_idx].type == 2) {
                        SpotShadowData ssd = spot_shadows[lights[light_idx].shadow_index];
                        local_shadow       = sample_spot_shadow(
                            spot_shadow_maps,
                            shadow_sampler,
                            ssd,
                            lights[light_idx].shadow_index,
                            si.world_pos,
                            surf.get_world_normal(),
                            eval_light.direction);
                    } else if (lights[light_idx].type == 1) {
                        local_shadow = sample_point_shadow(
                            point_shadow_cubes,
                            shadow_sampler,
                            si.world_pos,
                            surf.get_world_normal(),
                            lights[light_idx].position,
                            lights[light_idx].range,
                            lights[light_idx].shadow_index);
                    }
                }
                LightSample local_sample;
                local_sample.direction = eval_light.direction;
                local_sample.radiance  = eval_light.radiance;
                local_sample.shadow    = local_shadow;
                direct += TMat.evaluate_direct(surf, params, V, local_sample);
            }
        }
    }

    // Indirect / IBL lighting
    IBLContext ibl;
    ibl.environment_map = environment_map;
    ibl.brdf_lut        = brdf_lut;
    ibl.sampler         = environment_sampler;
    ibl.sun_intensity   = camera.sun_intensity;
    [unroll]
    for (int i = 0; i < 9; ++i) {
        ibl.env_sh.c[i] = camera.env_sh[i].rgb;
    }

    float3 indirect = TMat.evaluate_indirect(surf, params, V, ibl);
    return float4(direct + indirect, surf.get_opacity());
}
