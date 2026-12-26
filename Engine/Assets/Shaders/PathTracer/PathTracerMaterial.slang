module PathTracerMaterial;

import lyra;
import Common.Frame;
import Common.MaterialShader;

public struct PathHitRecord
{
    public float3 world_pos;
    public uint   material_id;
    public float3 normal;
    public uint   rng_state;
    public float3 view_dir;
    public uint   pixel_index;
    public float2 uv;
    public uint   shading_slot;
    public uint   pad0;
};

public struct PathBounceOutput
{
    public float3 next_dir;
    public float  pdf;
    public float3 throughput_weight;
    public uint   next_rng_state;
    public float3 emitted_and_direct;
    public uint   flags;
};

public struct PathShadeUniforms
{
    public float3 sun_dir;
    public float  sun_intensity;
    public float3 sun_color;
    public uint   hit_count;
};

[[lyra::binding(0, 0)]] public ConstantBuffer<PathShadeUniforms>  shade_uniforms;
[[lyra::binding(1, 0)]] public StructuredBuffer<PathHitRecord>    hit_queue;
[[lyra::binding(2, 0)]] public RWStructuredBuffer<PathBounceOutput> bounce_out;
[[lyra::binding(3, 0)]] public ConstantBuffer<FrameUniforms>      frame;

[[lyra::binding(0, 1)]] public ByteAddressBuffer                  material_params_buf;
[[lyra::binding(1, 1)]] public StructuredBuffer<uint>             material_param_offsets;

public void evaluate_pathtracer_material<TMat : IMaterialShader>(uint3 tid)
{
    uint idx = tid.x;
    if (idx >= shade_uniforms.hit_count) {
        return;
    }

    PathHitRecord hit          = hit_queue[idx];
    uint          param_offset = material_param_offsets[hit.material_id];
    TMat.Params   params       = material_params_buf.Load<TMat.Params>(param_offset);

    SurfaceInput si;
    si.world_pos        = hit.world_pos;
    si.normal           = normalize(hit.normal);
    si.tangent          = float4(1.0, 0.0, 0.0, 1.0);
    si.uv               = hit.uv;
    si.duv_dx           = float2(0.0);
    si.duv_dy           = float2(0.0);
    si.mip_lod          = 0.0;
    si.use_explicit_lod = 1u;
    si.view_dir         = normalize(hit.view_dir);
    si.material_id      = hit.material_id;
    si.time             = frame.time;
    si.prev_time        = frame.prev_time;
    si.delta_time       = frame.delta_time;

    var surf = TMat.evaluate_surface(si, params);

    LightSample sun_light;
    sun_light.direction = normalize(shade_uniforms.sun_dir);
    sun_light.radiance  = shade_uniforms.sun_color * shade_uniforms.sun_intensity;
    sun_light.shadow    = 1.0;

    float3 direct = TMat.evaluate_direct(surf, params, si.view_dir, sun_light);

    uint       rng = hit.rng_state;
    BSDFSample bs  = TMat.sample_bsdf(surf, params, si.view_dir, rng);

    PathBounceOutput out_rec;
    out_rec.next_dir           = bs.direction;
    out_rec.pdf                = bs.pdf;
    out_rec.throughput_weight  = bs.weight;
    out_rec.next_rng_state     = rng;
    out_rec.emitted_and_direct = surf.get_emissive() + direct;
    out_rec.flags              = bs.is_delta ? 1u : 0u;
    bounce_out[idx]            = out_rec;
}
