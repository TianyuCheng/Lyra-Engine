import lyra;
import Common.BSDF;
import Common.Noise;
import Common.Camera;
import Common.Lighting;
import Common.Material;
import Common.Sampling;
import Common.RayTracing;
import Common.RadianceCache;
import Common.Volumetric;
using namespace lyra;

// Hardware-accelerated Path Tracer (RayGen, ClosestHit, Miss, Compute)
// Multi-bounce Monte Carlo global illumination with BSDF importance sampling and Next-Event Estimation

public struct PathTracerVertex
{
    public float4 position_mat;
    public float4 normal_pad;
    public float4 color_pad;
    public float4 emission_pad;

    public property float3 position    { get { return position_mat.xyz; } }
    public property uint   material_id { get { return asuint(position_mat.w); } }
    public property float3 normal      { get { return normal_pad.xyz; } }
    public property float3 color       { get { return color_pad.xyz; } }
    public property float3 emission    { get { return emission_pad.xyz; } }
};

public struct EmissiveTriangle
{
    public float3 p0;
    public float3 p1;
    public float3 p2;
    public float3 normal;
    public float3 emission;
    public float  area;
};

public struct PathTracerPushConstants
{
    public uint  width;
    public uint  height;
    public uint  sample_index;
    public uint  max_bounces;
    public uint  frame_seed;
    public float exposure;
    public uint  debug_mode;
    public uint  num_emissive_triangles;
    public uint  samples_per_pixel;
    public uint  rr_min_depth;
    public float rr_threshold;
    public uint  flags; // bit 0: vndf, bit 1: mis, bit 2: restir_di, bit 3: has_materials, bit 4: restir_gi, bit 5: radiance_cache, bit 6: has_env_map, bit 7: restir_pt
    public float radiance_cache_cell_size;
    public uint  radiance_cache_capacity;
    public uint  radiance_cache_min_samples;
    public uint  background_mode;
    public float4 clear_color;
    public uint  volume_count;
    public uint3 _volume_pad;
};

[[lyra::immediates]]
ConstantBuffer<PathTracerPushConstants> push;

[[lyra::binding(0, 0)]]
ConstantBuffer<CameraUniforms> camera;

[[lyra::binding(1, 0)]]
RaytracingAccelerationStructure scene_tlas;

[[lyra::binding(2, 0)]]
RWTexture2D<float4> accumulation_buffer;

[[lyra::binding(3, 0)]]
RWTexture2D<float4> output_target;

[[lyra::binding(4, 0)]]
StructuredBuffer<PathTracerVertex> scene_vertices;

[[lyra::binding(5, 0)]]
StructuredBuffer<uint> scene_indices;

[[lyra::binding(6, 0)]]
StructuredBuffer<EmissiveTriangle> emissive_triangles;

[[lyra::binding(7, 0)]]
Texture2D<float4> restir_direct_lighting;

[[lyra::binding(8, 0)]]
StructuredBuffer<MaterialParams> scene_materials;

[[lyra::binding(9, 0)]]
Texture2D<float4> restir_gi_lighting;

[[lyra::binding(10, 0)]]
StructuredBuffer<RadianceCacheCell> radiance_cache_cells;

[[lyra::binding(11, 0)]]
RWStructuredBuffer<RadianceCacheAccum> radiance_cache_accum;

[[lyra::binding(12, 0)]]
Texture2D<float4> background_texture;

[[lyra::binding(13, 0)]]
TextureCube<float4> environment_cubemap;

[[lyra::binding(14, 0)]]
SamplerState env_sampler;

[[lyra::binding(15, 0)]]
StructuredBuffer<GPUVolumeMedium> scene_volumes;

[[lyra::binding(16, 0)]]
Texture2D<float4> restir_pt_lighting;

static const float3 SUN_DIRECTION      = normalize(float3(0.4, 0.8, 0.3));
static const float3 SUN_EMISSION       = float3(12.0, 11.5, 10.0);
static const float  SUN_ANGULAR_RADIUS = 0.00925; // ~0.53 degrees

// Random number generator helpers
uint step_rng(inout uint state)
{
    state = pcg_hash(state);
    return state;
}

float rand_f(inout uint state)
{
    return float(step_rng(state)) * 2.3283064365386963e-10;
}

float2 rand_f2(inout uint state)
{
    return float2(rand_f(state), rand_f(state));
}

float3 evaluate_sky(float3 direction)
{
    if (push.background_mode == 0u) {
        return push.clear_color.rgb;
    }
    float t = 0.5 * (direction.y + 1.0);
    float3 horizon = float3(0.7, 0.8, 0.95);
    float3 zenith  = float3(0.18, 0.42, 0.85);
    return lerp(horizon, zenith, clamp(t, 0.0, 1.0)) * 0.8;
}

float3 evaluate_environment(float3 direction)
{
    if (push.background_mode == 0u) {
        return push.clear_color.rgb;
    }
    if (push.background_mode == 2u && (push.flags & 64u) != 0u) {
        return environment_cubemap.SampleLevel(env_sampler, direction, 0.0).rgb;
    }
    return evaluate_sky(direction);
}

public struct RayPayload
{
    public float3  radiance;
    public float3  throughput;
    public uint    bounce_count;
    public uint    rng_state;
    public RayCone cone;
    public bool    terminated;
};

#if defined(__spirv__) || defined(__dxil__)

[shader("raygeneration")]
void raygen_main()
{
    uint2 pixel = DispatchRaysIndex().xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    float2 uv  = (float2(pixel) + 0.5) / float2(push.width, push.height);
    Ray    ray = generate_camera_ray(uv, camera.inv_view, camera.inv_proj);

    RayPayload payload;
    payload.radiance     = float3(0.0);
    payload.throughput   = float3(1.0);
    payload.bounce_count = 0;
    payload.rng_state    = pcg_hash(pixel.y * push.width + pixel.x + push.frame_seed);
    payload.cone         = RayCone::from_camera(camera.fov * (3.14159265 / 180.0), float(push.height));
    payload.terminated   = false;

    RayDesc ray_desc;
    ray_desc.Origin    = ray.origin;
    ray_desc.Direction = ray.direction;
    ray_desc.TMin      = 0.001;
    ray_desc.TMax      = 10000.0;

    TraceRay(scene_tlas, RAY_FLAG_NONE, 0xFF, 0, 1, 0, ray_desc, payload);

    if (payload.terminated && payload.bounce_count == 0) {
        payload.radiance += payload.throughput * background_texture.Load(int3(pixel, 0)).rgb;
    }

    float4 color = float4(payload.radiance, 1.0);
    if (push.sample_index == 0) {
        accumulation_buffer[pixel] = color;
        output_target[pixel]       = float4(color.rgb, 1.0);
    } else {
        float4 prev_sum            = accumulation_buffer[pixel];
        float4 new_sum             = prev_sum + color;
        accumulation_buffer[pixel] = new_sum;
        float3 avg_color           = new_sum.rgb / float(push.sample_index + 1);
        output_target[pixel]       = float4(avg_color, 1.0);
    }
}

[shader("miss")]
void miss_main(inout RayPayload payload)
{
    if (payload.bounce_count > 0) {
        payload.radiance += payload.throughput * evaluate_environment(WorldRayDirection());
    }
    payload.terminated = true;
}

[shader("closesthit")]
void closesthit_main(inout RayPayload payload, in BuiltInTriangleIntersectionAttributes attribs)
{
    float3 hit_pos = WorldRayOrigin() + WorldRayDirection() * RayTCurrent();
    float3 V       = -WorldRayDirection();
    uint   prim_id = InstanceID() + PrimitiveIndex();

    uint i0 = scene_indices[prim_id * 3 + 0];
    uint i1 = scene_indices[prim_id * 3 + 1];
    uint i2 = scene_indices[prim_id * 3 + 2];
    PathTracerVertex v0 = scene_vertices[i0];
    PathTracerVertex v1 = scene_vertices[i1];
    PathTracerVertex v2 = scene_vertices[i2];

    float2 bary = attribs.barycentrics;
    float3 w    = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    float3 N    = normalize(v0.normal * w.x + v1.normal * w.y + v2.normal * w.z);
    if (dot(N, V) < 0.0) N = -N;

    float3 albedo   = v0.color * w.x + v1.color * w.y + v2.color * w.z;
    float3 emission = v0.emission * w.x + v1.emission * w.y + v2.emission * w.z;

    if (any(emission > 0.0)) {
        if (payload.bounce_count == 0) {
            payload.radiance += payload.throughput * emission;
        }
        payload.terminated = true;
        return;
    }

    PBRMaterial mat;
    mat.base_color           = albedo;
    mat.metallic             = 0.0;
    mat.roughness            = 0.5;
    mat.reflectance          = 0.5;
    mat.clear_coat.factor    = 0.0;
    mat.clear_coat.roughness = 0.04;
    mat.clear_coat.tint      = float3(0.0);
    mat.clear_coat.thickness = 0.0;

    // Next-Event Estimation
    if (push.num_emissive_triangles > 0) {
        float u_pick = rand_f(payload.rng_state);
        uint tri_idx = min(uint(u_pick * float(push.num_emissive_triangles)), push.num_emissive_triangles - 1);
        EmissiveTriangle tri = emissive_triangles[tri_idx];

        float2 u_tri = rand_f2(payload.rng_state);
        float3 bary_light = sample_triangle_uniform(u_tri);
        float3 light_pos = tri.p0 * bary_light.x + tri.p1 * bary_light.y + tri.p2 * bary_light.z;

        float3 light_dir = light_pos - hit_pos;
        float  dist_sq   = dot(light_dir, light_dir);
        float  dist      = sqrt(dist_sq);
        float3 L         = light_dir / dist;

        float NoL       = dot(N, L);
        float cos_light = max(dot(tri.normal, -L), 0.0);

        if (NoL > 0.0 && cos_light > 0.0) {
            float pdf = (dist_sq / (tri.area * cos_light)) * (1.0 / float(push.num_emissive_triangles));
            float3 f = mat.evaluate(V, L, N);
            payload.radiance += payload.throughput * f * (tri.emission / pdf);
        }
    } else {
        float2 u_light = rand_f2(payload.rng_state);
        LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, u_light);
        if (dot(N, ls.direction) > 0.0 && ls.pdf > 0.0) {
            float3 f = mat.evaluate(V, ls.direction, N);
            payload.radiance += payload.throughput * f * (ls.radiance / ls.pdf);
        }
    }

    payload.terminated = true;
}

#endif

float3 heatmap_color(float t)
{
    float3 c0 = float3(0.0, 0.0, 1.0);
    float3 c1 = float3(0.0, 1.0, 1.0);
    float3 c2 = float3(0.0, 1.0, 0.0);
    float3 c3 = float3(1.0, 1.0, 0.0);
    float3 c4 = float3(1.0, 0.0, 0.0);
    t = clamp(t, 0.0, 1.0) * 4.0;
    if (t < 1.0) return lerp(c0, c1, t);
    if (t < 2.0) return lerp(c1, c2, t - 1.0);
    if (t < 3.0) return lerp(c2, c3, t - 2.0);
    return lerp(c3, c4, t - 3.0);
}

float3 trace_shadow_transmittance(float3 origin, float3 normal, float3 dir, float max_dist, bool has_materials)
{
    float3 transmittance = float3(1.0);
    float  t_min         = 0.01;
    float3 ray_origin    = offset_ray_origin(origin, normal, dir);

    for (uint step = 0u; step < 6u; ++step) {
        if (t_min >= max_dist) break;

        RayQuery<RAY_FLAG_NONE> sq;
        RayDesc sray;
        sray.Origin    = ray_origin;
        sray.Direction = dir;
        sray.TMin      = t_min;
        sray.TMax      = max_dist;
        sq.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, sray);
        sq.Proceed();

        if (sq.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            return transmittance;
        }

        if (!has_materials) {
            return float3(0.0);
        }

        uint             prim_id = sq.CommittedInstanceID() + sq.CommittedPrimitiveIndex();
        uint             i0      = scene_indices[prim_id * 3 + 0];
        PathTracerVertex v0      = scene_vertices[i0];
        MaterialParams   mp      = scene_materials[v0.material_id];
        bool             is_trans = ((mp.flags & 32u) != 0u) && (mp.custom_data.x > 0.0);
        if (!is_trans) {
            return float3(0.0);
        }

        transmittance *= mp.base_color.rgb * clamp(mp.custom_data.x, 0.0, 1.0);
        if (dot(transmittance, transmittance) <= 1e-6) {
            return float3(0.0);
        }

        t_min = sq.CommittedRayT() + 0.02;
    }

    return transmittance;
}

/**
 * @brief Computes active ray interval [t_min, t_max] and combined majorant sigma_maj across scene volumes.
 */
bool compute_volume_interval_and_majorant(
    float3    origin,
    float3    dir,
    float     max_dist,
    out float out_t_min,
    out float out_t_max,
    out float out_majorant)
{
    out_t_min    = max_dist;
    out_t_max    = 0.0;
    out_majorant = 0.0;

    uint count = min(push.volume_count, 256u);
    for (uint i = 0u; i < count; ++i) {
        float t0, t1;
        if (intersect_volume_bounds(scene_volumes[i], origin, dir, max_dist, t0, t1)) {
            out_t_min     = min(out_t_min, t0);
            out_t_max     = max(out_t_max, t1);
            out_majorant += max(0.0, scene_volumes[i].falloff_params.w);
        }
    }

    return out_majorant > 1e-6 && out_t_max > out_t_min;
}

/**
 * @brief Unbiased Ratio Tracking transmittance estimator for NEE shadow rays through heterogeneous media.
 */
float trace_volume_transmittance(float3 origin, float3 dir, float max_dist, inout uint rng_state)
{
    if (push.volume_count == 0u) {
        return 1.0;
    }

    float t_min, t_max, sigma_maj;
    if (!compute_volume_interval_and_majorant(origin, dir, max_dist, t_min, t_max, sigma_maj)) {
        return 1.0;
    }

    float T         = 1.0;
    float t         = t_min;
    const uint MAX_STEPS = 128u;
    for (uint step = 0u; step < MAX_STEPS; ++step) {
        float u = max(1.0 - rand_f(rng_state), 1e-7);
        t      += -log(u) / sigma_maj;
        if (t >= t_max) {
            break;
        }

        float3 sigma_s, emission;
        float  sigma_t, g;
        evaluate_total_medium_at(scene_volumes, push.volume_count, origin + dir * t, sigma_s, sigma_t, emission, g);
        T *= max(0.0, 1.0 - sigma_t / sigma_maj);
        if (T <= 1e-4) {
            return 0.0;
        }
    }

    return T;
}

/**
 * @brief Unbiased Woodcock / Delta Tracking free-flight distance sampler.
 * @return True if a real scattering/absorption collision occurred before max_dist.
 */
bool delta_track_volumes(
    float3     origin,
    float3     dir,
    float      max_dist,
    inout uint rng_state,
    out float  scatter_t,
    out float3 scatter_pos,
    out float3 scatter_albedo,
    out float  scatter_g,
    out float3 accum_emission)
{
    scatter_t      = max_dist;
    scatter_pos    = float3(0.0);
    scatter_albedo = float3(0.0);
    scatter_g      = 0.0;
    accum_emission = float3(0.0);

    if (push.volume_count == 0u) {
        return false;
    }

    float t_min, t_max, sigma_maj;
    if (!compute_volume_interval_and_majorant(origin, dir, max_dist, t_min, t_max, sigma_maj)) {
        return false;
    }

    float t              = t_min;
    const uint MAX_STEPS = 128u;
    for (uint step = 0u; step < MAX_STEPS; ++step) {
        float u = max(1.0 - rand_f(rng_state), 1e-7);
        t      += -log(u) / sigma_maj;
        if (t >= t_max) {
            return false;
        }

        float3 p = origin + dir * t;
        float3 sigma_s, emission;
        float  sigma_t, g;
        evaluate_total_medium_at(scene_volumes, push.volume_count, p, sigma_s, sigma_t, emission, g);

        if (any(emission > 0.0)) {
            accum_emission += emission / sigma_maj;
        }

        float p_real = clamp(sigma_t / sigma_maj, 0.0, 1.0);
        if (rand_f(rng_state) < p_real) {
            scatter_t      = t;
            scatter_pos    = p;
            scatter_albedo = sigma_t > 1e-6 ? (sigma_s / sigma_t) : float3(0.0);
            scatter_g      = g;
            return true;
        }
    }

    return false;
}

float4 trace_path(uint2 pixel, inout uint rng_state, out float3 out_primary_normal, out float3 out_primary_albedo, out uint out_bounces)
{
    out_primary_normal = float3(0.0);
    out_primary_albedo = float3(0.0);
    out_bounces        = 0;

    float2 jitter      = rand_f2(rng_state) - 0.5;
    float2 pixel_coord = float2(pixel) + 0.5 + jitter;
    float2 uv          = pixel_coord / float2(push.width, push.height);

    Ray     ray  = generate_camera_ray(uv, camera.inv_view, camera.inv_proj);
    RayCone cone = RayCone::from_camera(camera.fov * (3.14159265 / 180.0), float(push.height));

    float3 accumulated_radiance = float3(0.0);
    float3 throughput           = float3(1.0);
    float  prev_bsdf_pdf        = 0.0;
    bool   prev_is_delta        = false;
    bool   mis_enabled          = (push.flags & 2u) != 0u;
    bool   restir_di_enabled    = (push.flags & 4u) != 0u;
    bool   has_materials          = (push.flags & 8u) != 0u;
    bool   restir_gi_enabled      = (push.flags & 16u) != 0u;
    bool   radiance_cache_enabled = (push.flags & 32u) != 0u;
    bool   restir_pt_enabled      = (push.flags & 128u) != 0u;

    bool   rc_record_suffix = false;
    float3 rc_record_pos    = float3(0.0);
    float3 rc_record_normal = float3(0.0);
    float3 rc_prefix_rad    = float3(0.0);
    float3 rc_prefix_tp     = float3(1.0);

    for (uint bounce = 0; bounce < push.max_bounces; ++bounce) {
        RayQuery<RAY_FLAG_NONE> q;
        RayDesc ray_desc;
        ray_desc.Origin    = ray.origin;
        ray_desc.Direction = ray.direction;
        ray_desc.TMin      = 0.01;
        ray_desc.TMax      = 10000.0;
        q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, ray_desc);
        q.Proceed();

        bool  has_hit   = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
        float max_vol_t = has_hit ? q.CommittedRayT() : 500.0;

        // =====================================================================
        // Participating Media: Woodcock / Delta Tracking
        // =====================================================================
        if (push.volume_count > 0u) {
            float  vol_t;
            float3 vol_pos, vol_albedo, vol_emission;
            float  vol_g;
            bool   vol_scatter = delta_track_volumes(
                ray.origin,
                ray.direction,
                max_vol_t,
                rng_state,
                vol_t,
                vol_pos,
                vol_albedo,
                vol_g,
                vol_emission);

            if (any(vol_emission > 0.0)) {
                accumulated_radiance += throughput * vol_emission;
            }

            if (vol_scatter) {
                out_bounces = bounce + 1u;
                throughput *= vol_albedo;
                if (dot(throughput, throughput) <= 1e-8) {
                    break;
                }

                // Volume Next-Event Estimation (NEE) with Ratio Tracking
                float3 wo = -ray.direction;
                if (push.num_emissive_triangles > 0u) {
                    float u_pick = rand_f(rng_state);
                    uint tri_idx = min(uint(u_pick * float(push.num_emissive_triangles)), push.num_emissive_triangles - 1u);
                    EmissiveTriangle tri = emissive_triangles[tri_idx];

                    float2 u_tri      = rand_f2(rng_state);
                    float3 bary_light = sample_triangle_uniform(u_tri);
                    float3 light_pos  = tri.p0 * bary_light.x + tri.p1 * bary_light.y + tri.p2 * bary_light.z;

                    float3 light_dir = light_pos - vol_pos;
                    float  dist_sq   = dot(light_dir, light_dir);
                    float  dist      = sqrt(dist_sq);
                    float3 L         = light_dir / max(dist, 1e-6);
                    float  cos_light = max(dot(tri.normal, -L), 0.0);

                    if (cos_light > 0.0) {
                        float3 shadow_T = trace_shadow_transmittance(vol_pos, L, L, max(dist - 0.05, 0.01), has_materials);
                        shadow_T       *= trace_volume_transmittance(vol_pos, L, dist, rng_state);
                        if (any(shadow_T > 0.0)) {
                            float light_pdf = (dist_sq / (tri.area * cos_light)) * (1.0 / float(push.num_emissive_triangles));
                            float phase     = lyra::henyey_greenstein_phase(dot(-wo, L), vol_g);
                            float mis_w     = mis_enabled ? power_heuristic(light_pdf, phase) : 1.0;
                            accumulated_radiance += throughput * shadow_T * phase * (tri.emission * mis_w / light_pdf);
                        }
                    }
                } else {
                    float2 u_light = rand_f2(rng_state);
                    LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, u_light);
                    if (ls.pdf > 0.0) {
                        float3 shadow_T = trace_shadow_transmittance(vol_pos, ls.direction, ls.direction, 10000.0, has_materials);
                        shadow_T       *= trace_volume_transmittance(vol_pos, ls.direction, 500.0, rng_state);
                        if (any(shadow_T > 0.0)) {
                            float phase = lyra::henyey_greenstein_phase(dot(-wo, ls.direction), vol_g);
                            float mis_w = mis_enabled ? power_heuristic(ls.pdf, phase) : 1.0;
                            accumulated_radiance += throughput * shadow_T * phase * (ls.radiance * mis_w / ls.pdf);
                        }
                    }
                }

                // Sample next volume scattering direction
                float3 next_dir;
                float  phase_pdf;
                lyra::sample_henyey_greenstein(wo, vol_g, rand_f2(rng_state), next_dir, phase_pdf);
                if (phase_pdf <= 1e-6) {
                    break;
                }

                prev_bsdf_pdf = phase_pdf;
                prev_is_delta = false;
                ray.origin    = vol_pos;
                ray.direction = next_dir;
                continue;
            }
        }

        if (!has_hit) {
            if (push.num_emissive_triangles == 0) {
                float3 env_col = (bounce == 0)
                                     ? background_texture.Load(int3(pixel, 0)).rgb
                                     : evaluate_environment(ray.direction);
                accumulated_radiance += throughput * env_col;
            }
            break;
        }

        out_bounces = bounce + 1;

        float  hit_t   = q.CommittedRayT();
        uint   prim_id = q.CommittedInstanceID() + q.CommittedPrimitiveIndex();
        float3 hit_pos = ray.origin + ray.direction * hit_t;
        float3 V       = -ray.direction;

        cone = cone.propagate(hit_t);

        // Fetch hit triangle vertices from scene buffers
        uint i0 = scene_indices[prim_id * 3 + 0];
        uint i1 = scene_indices[prim_id * 3 + 1];
        uint i2 = scene_indices[prim_id * 3 + 2];
        PathTracerVertex v0 = scene_vertices[i0];
        PathTracerVertex v1 = scene_vertices[i1];
        PathTracerVertex v2 = scene_vertices[i2];

        float2 bary       = q.CommittedTriangleBarycentrics();
        float3 w          = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
        float3 raw_N      = normalize(v0.normal * w.x + v1.normal * w.y + v2.normal * w.z);
        bool   front_face = dot(raw_N, V) >= 0.0;
        float3 N          = front_face ? raw_N : -raw_N;

        float3 albedo   = v0.color * w.x + v1.color * w.y + v2.color * w.z;
        float3 emission = v0.emission * w.x + v1.emission * w.y + v2.emission * w.z;

        float metallic       = 0.0;
        float roughness      = 0.5;
        float clear_coat     = 0.0;
        float cc_roughness   = 0.04;
        float transmission   = 0.0;
        float ior            = 1.5;

        if (has_materials) {
            MaterialParams mp = scene_materials[v0.material_id];
            albedo           *= mp.base_color.rgb;
            emission          = max(emission, mp.emissive.rgb * max(mp.emissive.w, 1.0));
            metallic          = clamp(mp.metallic, 0.0, 1.0);
            roughness         = clamp(mp.roughness, 0.04, 1.0);
            clear_coat        = clamp(mp.clear_coat, 0.0, 1.0);
            cc_roughness      = clamp(mp.clear_coat_roughness, 0.04, 1.0);
            if ((mp.flags & 32u) != 0u) {
                transmission = clamp(mp.custom_data.x, 0.0, 1.0);
                ior          = mp.custom_data.y > 1.0 ? mp.custom_data.y : 1.5;
            }
        }

        if (bounce == 0) {
            out_primary_normal = N * 0.5 + 0.5;
            out_primary_albedo = albedo;
        }

        // Direct, delta-bounced, or MIS-weighted indirect hit on an emissive surface
        if (any(emission > 0.0)) {
            if (bounce == 0 || prev_is_delta) {
                accumulated_radiance += throughput * emission;
            } else if (mis_enabled && push.num_emissive_triangles > 0 && prev_bsdf_pdf > 0.0) {
                float3 e1        = v1.position - v0.position;
                float3 e2        = v2.position - v0.position;
                float3 cross_e   = cross(e1, e2);
                float  tri_area  = 0.5 * length(cross_e);
                float3 tri_n     = tri_area > 1e-6 ? normalize(cross_e) : N;
                float  cos_light = abs(dot(tri_n, -ray.direction));
                if (tri_area > 1e-6 && cos_light > 1e-6) {
                    float light_pdf = (hit_t * hit_t) / (tri_area * cos_light * float(push.num_emissive_triangles));
                    float mis_w     = power_heuristic(prev_bsdf_pdf, light_pdf);
                    accumulated_radiance += throughput * emission * mis_w;
                }
            }
            break;
        }

        // =====================================================================
        // Dielectric Transmission / Refraction (Glass)
        // =====================================================================
        if (transmission > 0.0 && rand_f(rng_state) < transmission) {
            float  eta_i = front_face ? 1.0 : ior;
            float  eta_t = front_face ? ior : 1.0;
            float  eta   = eta_i / eta_t;
            float  cos_i = clamp(dot(N, V), 0.0, 1.0);
            float  F     = fresnel_dielectric(cos_i, eta_i, eta_t);

            float3 refracted_dir = refract(-V, N, eta);
            bool   tir           = dot(refracted_dir, refracted_dir) <= 1e-6;

            float3 next_dir;
            float3 next_origin;
            if (tir || rand_f(rng_state) < F) {
                next_dir    = reflect(-V, N);
                next_origin = offset_ray_origin(hit_pos, N, next_dir);
            } else {
                next_dir    = normalize(refracted_dir);
                next_origin = offset_ray_origin(hit_pos, -N, next_dir);
                throughput *= albedo;
            }

            prev_bsdf_pdf = 0.0;
            prev_is_delta = true;
            ray.origin    = next_origin;
            ray.direction = next_dir;
            continue;
        }

        PBRMaterial mat;
        mat.base_color           = albedo;
        mat.metallic             = metallic;
        mat.roughness            = roughness;
        mat.reflectance          = 0.5;
        mat.clear_coat.factor    = clear_coat;
        mat.clear_coat.roughness = cc_roughness;
        mat.clear_coat.tint      = float3(0.0);
        mat.clear_coat.thickness = 0.0;

        // =====================================================================
        // World-Space Radiance Cache (Query & Suffix Recording on bounces >= 1)
        // =====================================================================
        if (radiance_cache_enabled && bounce >= 1u) {
            if (bounce == 1u && !rc_record_suffix) {
                rc_record_suffix = true;
                rc_record_pos    = hit_pos;
                rc_record_normal = N;
                rc_prefix_rad    = accumulated_radiance;
                rc_prefix_tp     = throughput;
            }

            if (mat.roughness > 0.35 && dot(emission, emission) <= 0.0) {
                if (bounce >= 2u || rand_f(rng_state) < 0.75) {
                    float3 cached_rad;
                    if (radiance_cache_lookup(
                            radiance_cache_cells,
                            push.radiance_cache_capacity,
                            hit_pos,
                            N,
                            camera.camera_pos,
                            push.radiance_cache_cell_size,
                            max(push.radiance_cache_min_samples, 1u),
                            cached_rad)) {
                        accumulated_radiance += throughput * cached_rad;
                        rc_record_suffix = false;
                        break;
                    }
                }
            }
        }

        // =====================================================================
        // ReSTIR PT (replaces full path NEE + bounces when enabled)
        // =====================================================================
        if (restir_pt_enabled && bounce == 0u) {
            accumulated_radiance += restir_pt_lighting[pixel].rgb;
            break;
        }

        // =====================================================================
        // Next-Event Estimation (NEE) - replaced by ReSTIR DI on bounce 0 if enabled
        // =====================================================================
        if (restir_di_enabled && bounce == 0u) {
            accumulated_radiance += restir_direct_lighting[pixel].rgb;
        } else if (push.num_emissive_triangles > 0) {
            float u_pick = rand_f(rng_state);
            uint tri_idx = min(uint(u_pick * float(push.num_emissive_triangles)), push.num_emissive_triangles - 1);
            EmissiveTriangle tri = emissive_triangles[tri_idx];

            float2 u_tri      = rand_f2(rng_state);
            float3 bary_light = sample_triangle_uniform(u_tri);
            float3 light_pos  = tri.p0 * bary_light.x + tri.p1 * bary_light.y + tri.p2 * bary_light.z;

            float3 light_dir = light_pos - hit_pos;
            float  dist_sq   = dot(light_dir, light_dir);
            float  dist      = sqrt(dist_sq);
            float3 L         = light_dir / dist;

            float NoL       = dot(N, L);
            float cos_light = max(dot(tri.normal, -L), 0.0);

            if (NoL > 0.0 && cos_light > 0.0) {
                float3 shadow_T = trace_shadow_transmittance(hit_pos, N, L, max(dist - 0.05, 0.01), has_materials);
                shadow_T       *= trace_volume_transmittance(hit_pos, L, dist, rng_state);
                if (any(shadow_T > 0.0)) {
                    float  light_pdf = (dist_sq / (tri.area * cos_light)) * (1.0 / float(push.num_emissive_triangles));
                    float3 f         = mat.evaluate(V, L, N);
                    float  mis_w     = mis_enabled ? power_heuristic(light_pdf, mat.pdf(V, L, N)) : 1.0;
                    accumulated_radiance += throughput * shadow_T * f * (tri.emission * mis_w / light_pdf);
                }
            }
        } else {
            float2 u_light = rand_f2(rng_state);
            LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, u_light);
            float NoL      = dot(N, ls.direction);
            if (NoL > 0.0 && ls.pdf > 0.0) {
                float3 shadow_T = trace_shadow_transmittance(hit_pos, N, ls.direction, 10000.0, has_materials);
                shadow_T       *= trace_volume_transmittance(hit_pos, ls.direction, 500.0, rng_state);
                if (any(shadow_T > 0.0)) {
                    float3 f     = mat.evaluate(V, ls.direction, N);
                    float  mis_w = mis_enabled ? power_heuristic(ls.pdf, mat.pdf(V, ls.direction, N)) : 1.0;
                    accumulated_radiance += throughput * shadow_T * f * (ls.radiance * mis_w / ls.pdf);
                }
            }
        }

        // =====================================================================
        // ReSTIR GI (replaces bounces >= 1 when enabled)
        // =====================================================================
        if (restir_gi_enabled && bounce == 0u) {
            accumulated_radiance += restir_gi_lighting[pixel].rgb;
            break;
        }

        // =====================================================================
        // BSDF Importance Sampling
        // =====================================================================
        float2 u_bsdf = rand_f2(rng_state);
        float3 next_L;
        float  bsdf_pdf;
        float3 bsdf_val = mat.sample(V, N, u_bsdf, next_L, bsdf_pdf);

        if (bsdf_pdf <= 0.0 || dot(bsdf_val, bsdf_val) <= 0.0) {
            break;
        }

        prev_bsdf_pdf = bsdf_pdf;
        prev_is_delta = false;
        throughput   *= bsdf_val / bsdf_pdf;
        cone          = cone.reflect(mat.roughness);

        // =====================================================================
        // Russian Roulette
        // =====================================================================
        if (bounce >= push.rr_min_depth) {
            float lum = dot(throughput, float3(0.2126, 0.7152, 0.0722));
            if (lum <= 1.0 - push.rr_threshold) {
                float u_rr = rand_f(rng_state);
                if (!evaluate_russian_roulette(throughput, u_rr, bounce, push.rr_min_depth)) {
                    break;
                }
            }
        }

        ray.origin    = offset_ray_origin(hit_pos, N, next_L);
        ray.direction = next_L;
    }

    if (radiance_cache_enabled && rc_record_suffix) {
        float3 suffix_rad = (accumulated_radiance - rc_prefix_rad) / max(rc_prefix_tp, float3(1e-4));
        radiance_cache_insert(
            radiance_cache_cells,
            radiance_cache_accum,
            push.radiance_cache_capacity,
            rc_record_pos,
            rc_record_normal,
            camera.camera_pos,
            push.radiance_cache_cell_size,
            suffix_rad);
    }

    return float4(accumulated_radiance, 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint   spp           = max(push.samples_per_pixel, 1u);
    float3 spp_sum       = float3(0.0);
    float3 primary_n     = float3(0.0);
    float3 primary_alb   = float3(0.0);
    uint   total_bounces = 0;

    uint active_spp = (push.debug_mode == 1 || push.debug_mode == 2) ? 1u : spp;
    for (uint s = 0; s < active_spp; ++s) {
        uint rng_state = pcg_hash((pixel.y * push.width + pixel.x) ^ (push.frame_seed * 1999u + s * 7919u + push.sample_index * 104729u));
        float3 n_hit, alb_hit;
        uint   bounces;
        spp_sum += trace_path(pixel, rng_state, n_hit, alb_hit, bounces).rgb;
        if (s == 0) {
            primary_n   = n_hit;
            primary_alb = alb_hit;
        }
        total_bounces += bounces;
    }

    if (push.debug_mode == 1) {
        output_target[pixel] = float4(primary_n, 1.0);
        return;
    }
    if (push.debug_mode == 2) {
        output_target[pixel] = float4(primary_alb, 1.0);
        return;
    }
    if (push.debug_mode == 3) {
        float avg_bounces    = float(total_bounces) / float(active_spp);
        float norm_bounces   = avg_bounces / float(max(push.max_bounces, 1u));
        output_target[pixel] = float4(heatmap_color(norm_bounces), 1.0);
        return;
    }

    float4 color = float4(spp_sum / float(active_spp), 1.0);

    if (push.sample_index == 0) {
        accumulation_buffer[pixel] = color;
        output_target[pixel]       = float4(color.rgb, 1.0);
    } else {
        float4 prev_sum            = accumulation_buffer[pixel];
        float4 new_sum             = prev_sum + color;
        accumulation_buffer[pixel] = new_sum;
        float3 avg_color           = new_sum.rgb / float(push.sample_index + 1);
        output_target[pixel]       = float4(avg_color, 1.0);
    }
}
