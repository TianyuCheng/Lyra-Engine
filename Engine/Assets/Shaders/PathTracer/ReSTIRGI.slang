import lyra;
import Common.BSDF;
import Common.Material;
import Common.Noise;
import Common.Camera;
import Common.Lighting;
import Common.Sampling;
import Common.RayTracing;
import Common.ReSTIR;

// ReSTIR GI (Global Illumination) compute passes:
//   1. cs_restir_gi_initial  : Primary ray (if needed) + 1-bounce secondary vertex + multi-bounce suffix radiance
//   2. cs_restir_gi_temporal : Temporal reprojection, Jacobian shift, and GI reservoir combination
//   3. cs_restir_gi_spatial  : Spatial neighbor resampling with reconnection visibility + indirect shading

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

public struct ReSTIRGIPushConstants
{
    public uint  width;
    public uint  height;
    public uint  frame_seed;
    public uint  max_bounces;
    public uint  num_emissive_triangles;
    public uint  temporal_max_m;
    public uint  spatial_neighbors;
    public float spatial_radius;
    public uint  has_history;
    public uint  has_surfaces;
    public uint  has_materials;
    public uint  reserved;
};

[[lyra::immediates]]
ConstantBuffer<ReSTIRGIPushConstants> push;

[[lyra::binding(0, 0)]]
ConstantBuffer<CameraUniforms> camera;

[[lyra::binding(1, 0)]]
RaytracingAccelerationStructure scene_tlas;

[[lyra::binding(2, 0)]]
StructuredBuffer<PathTracerVertex> scene_vertices;

[[lyra::binding(3, 0)]]
StructuredBuffer<uint> scene_indices;

[[lyra::binding(4, 0)]]
StructuredBuffer<EmissiveTriangle> emissive_triangles;

[[lyra::binding(5, 0)]]
RWStructuredBuffer<SurfaceSample> cur_surfaces;

[[lyra::binding(6, 0)]]
StructuredBuffer<SurfaceSample> prev_surfaces;

[[lyra::binding(7, 0)]]
RWStructuredBuffer<GIReservoir> cur_gi_reservoirs;

[[lyra::binding(8, 0)]]
StructuredBuffer<GIReservoir> prev_gi_reservoirs;

[[lyra::binding(9, 0)]]
RWStructuredBuffer<GIReservoir> temp_gi_reservoirs;

[[lyra::binding(10, 0)]]
RWTexture2D<float4> gi_lighting_out;

[[lyra::binding(11, 0)]]
StructuredBuffer<MaterialParams> scene_materials;

static const float3 SUN_DIRECTION      = normalize(float3(0.4, 0.8, 0.3));
static const float3 SUN_EMISSION       = float3(12.0, 11.5, 10.0);
static const float  SUN_ANGULAR_RADIUS = 0.00925;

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

float luminance(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 evaluate_sky(float3 direction)
{
    float  t       = 0.5 * (direction.y + 1.0);
    float3 horizon = float3(0.7, 0.8, 0.95);
    float3 zenith  = float3(0.18, 0.42, 0.85);
    return lerp(horizon, zenith, clamp(t, 0.0, 1.0)) * 0.8;
}

PBRMaterial make_surface_material(float3 albedo, uint mat_id)
{
    PBRMaterial mat;
    mat.base_color           = albedo;
    mat.metallic             = 0.0;
    mat.roughness            = 0.5;
    mat.reflectance          = 0.5;
    mat.clear_coat.factor    = 0.0;
    mat.clear_coat.roughness = 0.04;
    mat.clear_coat.tint      = float3(0.0);
    mat.clear_coat.thickness = 0.0;

    if (push.has_materials != 0u) {
        MaterialParams mp = scene_materials[mat_id];
        mat.base_color           = albedo * mp.base_color.rgb;
        mat.metallic             = clamp(mp.metallic, 0.0, 1.0);
        mat.roughness            = clamp(mp.roughness, 0.04, 1.0);
        mat.clear_coat.factor    = clamp(mp.clear_coat, 0.0, 1.0);
        mat.clear_coat.roughness = clamp(mp.clear_coat_roughness, 0.04, 1.0);
    }
    return mat;
}

bool trace_visibility(float3 origin, float3 normal, float3 target_pos)
{
    float3 to_target = target_pos - origin;
    float  dist      = length(to_target);
    if (dist <= 0.05) return true;

    float3 dir = to_target / dist;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
    RayDesc sray;
    sray.Origin    = offset_ray_origin(origin, normal, dir);
    sray.Direction = dir;
    sray.TMin      = 0.01;
    sray.TMax      = max(dist - 0.05, 0.01);
    sq.TraceRayInline(scene_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, sray);
    sq.Proceed();
    return sq.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

float3 evaluate_nee_at(float3 hit_pos, float3 N, float3 V, in PBRMaterial mat, inout uint rng_state)
{
    if (push.num_emissive_triangles > 0u) {
        float u_pick = rand_f(rng_state);
        uint  tri_i  = min(uint(u_pick * float(push.num_emissive_triangles)), push.num_emissive_triangles - 1u);
        EmissiveTriangle tri = emissive_triangles[tri_i];

        float2 u_tri      = rand_f2(rng_state);
        float3 bary_light = sample_triangle_uniform(u_tri);
        float3 light_pos  = tri.p0 * bary_light.x + tri.p1 * bary_light.y + tri.p2 * bary_light.z;

        float3 light_dir = light_pos - hit_pos;
        float  dist_sq   = dot(light_dir, light_dir);
        float  dist      = sqrt(dist_sq);
        if (dist <= 1e-4) return float3(0.0);
        float3 L         = light_dir / dist;

        float NoL       = dot(N, L);
        float cos_light = max(dot(tri.normal, -L), 0.0);
        if (NoL > 0.0 && cos_light > 0.0 && trace_visibility(hit_pos, N, light_pos)) {
            float  light_pdf = (dist_sq / (tri.area * cos_light)) * (1.0 / float(push.num_emissive_triangles));
            float3 f         = mat.evaluate(V, L, N);
            float  mis_w     = power_heuristic(light_pdf, mat.pdf(V, L, N));
            return f * (tri.emission * mis_w / light_pdf);
        }
    } else {
        float2 u_light = rand_f2(rng_state);
        LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, u_light);
        if (dot(N, ls.direction) > 0.0 && ls.pdf > 0.0) {
            RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
            RayDesc sray;
            sray.Origin    = offset_ray_origin(hit_pos, N, ls.direction);
            sray.Direction = ls.direction;
            sray.TMin      = 0.01;
            sray.TMax      = 10000.0;
            sq.TraceRayInline(scene_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, sray);
            sq.Proceed();
            if (sq.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
                float3 f     = mat.evaluate(V, ls.direction, N);
                float  mis_w = power_heuristic(ls.pdf, mat.pdf(V, ls.direction, N));
                return f * (ls.radiance * mis_w / ls.pdf);
            }
        }
    }
    return float3(0.0);
}

// =============================================================================
// Pass 1: Initial GI Sample Generation (Bounce 1 vertex + Multi-Bounce Suffix)
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_gi_initial(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint idx       = pixel.y * push.width + pixel.x;
    uint rng_state = pcg_hash(idx ^ (push.frame_seed * 2713u + 41u));

    SurfaceSample surf;
    if (push.has_surfaces != 0u) {
        surf = cur_surfaces[idx];
    } else {
        float2 jitter      = rand_f2(rng_state) - 0.5;
        float2 pixel_coord = float2(pixel) + 0.5 + jitter;
        float2 uv          = pixel_coord / float2(push.width, push.height);
        Ray    ray         = generate_camera_ray(uv, camera.inv_view, camera.inv_proj);

        RayQuery<RAY_FLAG_NONE> q;
        RayDesc ray_desc;
        ray_desc.Origin    = ray.origin;
        ray_desc.Direction = ray.direction;
        ray_desc.TMin      = 0.01;
        ray_desc.TMax      = 10000.0;
        q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, ray_desc);
        q.Proceed();

        surf.position = float3(0.0);
        surf.depth    = 0.0;
        surf.normal   = float3(0.0, 1.0, 0.0);
        surf.valid    = 0u;
        surf.albedo   = float3(0.0);
        surf.prim_id  = 0u;

        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            float  hit_t   = q.CommittedRayT();
            uint   prim_id = q.CommittedInstanceID() + q.CommittedPrimitiveIndex();
            float3 hit_pos = ray.origin + ray.direction * hit_t;
            float3 V       = -ray.direction;

            uint i0 = scene_indices[prim_id * 3 + 0];
            uint i1 = scene_indices[prim_id * 3 + 1];
            uint i2 = scene_indices[prim_id * 3 + 2];
            PathTracerVertex v0 = scene_vertices[i0];
            PathTracerVertex v1 = scene_vertices[i1];
            PathTracerVertex v2 = scene_vertices[i2];

            float2 bary = q.CommittedTriangleBarycentrics();
            float3 w    = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
            float3 N    = normalize(v0.normal * w.x + v1.normal * w.y + v2.normal * w.z);
            if (dot(N, V) < 0.0) N = -N;

            float3 emission = v0.emission * w.x + v1.emission * w.y + v2.emission * w.z;
            if (!any(emission > 0.0)) {
                surf.position = hit_pos;
                surf.depth    = hit_t;
                surf.normal   = N;
                surf.valid    = 1u;
                surf.albedo   = v0.color * w.x + v1.color * w.y + v2.color * w.z;
                surf.prim_id  = v0.material_id;
            }
        }
        cur_surfaces[idx] = surf;
    }

    GIReservoir res = GIReservoir::create_empty();
    if (surf.valid == 0u || push.max_bounces <= 1u) {
        cur_gi_reservoirs[idx] = res;
        return;
    }

    float3      V   = normalize(camera.camera_pos - surf.position);
    PBRMaterial mat = make_surface_material(surf.albedo, surf.prim_id);

    float3 next_L;
    float  bsdf_pdf;
    float3 bsdf_val = mat.sample(V, surf.normal, rand_f2(rng_state), next_L, bsdf_pdf);
    if (bsdf_pdf <= 0.0 || dot(bsdf_val, bsdf_val) <= 0.0) {
        cur_gi_reservoirs[idx] = res;
        return;
    }

    Ray ray;
    ray.origin    = offset_ray_origin(surf.position, surf.normal, next_L);
    ray.direction = next_L;

    float3 sample_pos    = surf.position + next_L * 1000.0;
    float3 sample_normal = -next_L;
    float3 radiance      = float3(0.0);
    float3 throughput    = float3(1.0);
    float  prev_pdf      = bsdf_pdf;

    for (uint bounce = 1u; bounce < push.max_bounces; ++bounce) {
        RayQuery<RAY_FLAG_NONE> q;
        RayDesc rdesc;
        rdesc.Origin    = ray.origin;
        rdesc.Direction = ray.direction;
        rdesc.TMin      = 0.01;
        rdesc.TMax      = 10000.0;
        q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, rdesc);
        q.Proceed();

        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            if (push.num_emissive_triangles == 0u) {
                radiance += throughput * evaluate_sky(ray.direction);
            }
            break;
        }

        float  hit_t   = q.CommittedRayT();
        uint   prim_id = q.CommittedInstanceID() + q.CommittedPrimitiveIndex();
        float3 hit_pos = ray.origin + ray.direction * hit_t;
        float3 V_hit   = -ray.direction;

        uint i0 = scene_indices[prim_id * 3 + 0];
        uint i1 = scene_indices[prim_id * 3 + 1];
        uint i2 = scene_indices[prim_id * 3 + 2];
        PathTracerVertex v0 = scene_vertices[i0];
        PathTracerVertex v1 = scene_vertices[i1];
        PathTracerVertex v2 = scene_vertices[i2];

        float2 bary = q.CommittedTriangleBarycentrics();
        float3 w    = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
        float3 N_hit = normalize(v0.normal * w.x + v1.normal * w.y + v2.normal * w.z);
        if (dot(N_hit, V_hit) < 0.0) N_hit = -N_hit;

        if (bounce == 1u) {
            sample_pos    = hit_pos;
            sample_normal = N_hit;
        }

        float3 albedo_hit   = v0.color * w.x + v1.color * w.y + v2.color * w.z;
        float3 emission_hit = v0.emission * w.x + v1.emission * w.y + v2.emission * w.z;

        if (any(emission_hit > 0.0)) {
            if (bounce == 1u) {
                // ReSTIR DI only handles bounce 0 direct NEE, so bounce 1 emissive hit is unoccluded indirect
                radiance += throughput * emission_hit;
            } else if (push.num_emissive_triangles > 0u && prev_pdf > 0.0) {
                float3 e1        = v1.position - v0.position;
                float3 e2        = v2.position - v0.position;
                float3 cross_e   = cross(e1, e2);
                float  tri_area  = 0.5 * length(cross_e);
                float3 tri_n     = tri_area > 1e-6 ? normalize(cross_e) : N_hit;
                float  cos_light = abs(dot(tri_n, -ray.direction));
                if (tri_area > 1e-6 && cos_light > 1e-6) {
                    float light_pdf = (hit_t * hit_t) / (tri_area * cos_light * float(push.num_emissive_triangles));
                    float mis_w     = power_heuristic(prev_pdf, light_pdf);
                    radiance       += throughput * emission_hit * mis_w;
                }
            }
            break;
        }

        PBRMaterial mat_hit = make_surface_material(albedo_hit, v0.material_id);
        radiance += throughput * evaluate_nee_at(hit_pos, N_hit, V_hit, mat_hit, rng_state);

        float3 sub_L;
        float  sub_pdf;
        float3 sub_f = mat_hit.sample(V_hit, N_hit, rand_f2(rng_state), sub_L, sub_pdf);
        if (sub_pdf <= 0.0 || dot(sub_f, sub_f) <= 0.0) break;

        prev_pdf    = sub_pdf;
        throughput *= sub_f / sub_pdf;

        if (bounce >= 2u && !evaluate_russian_roulette(throughput, rand_f(rng_state), bounce, 3u)) {
            break;
        }

        ray.origin    = offset_ray_origin(hit_pos, N_hit, sub_L);
        ray.direction = sub_L;
    }

    float target_pdf = luminance(bsdf_val * radiance);
    res.sample_pos    = sample_pos;
    res.sample_normal = sample_normal;
    res.radiance      = radiance;
    res.owner_pos     = surf.position;
    res.target_pdf    = target_pdf;
    res.weight_sum    = bsdf_pdf > 0.0 ? (target_pdf / bsdf_pdf) : 0.0;
    res.M             = 1u;
    res.finalize();

    cur_gi_reservoirs[idx] = res;
}

// =============================================================================
// Pass 2: Temporal GI Resampling
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_gi_temporal(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint          idx  = pixel.y * push.width + pixel.x;
    SurfaceSample surf = cur_surfaces[idx];
    GIReservoir   r    = cur_gi_reservoirs[idx];

    if (surf.valid == 0u || push.has_history == 0u) {
        temp_gi_reservoirs[idx] = r;
        return;
    }

    float4 prev_clip = mul(float4(surf.position, 1.0), camera.prev_view_proj);
    if (prev_clip.w <= 1e-5) {
        temp_gi_reservoirs[idx] = r;
        return;
    }

    float2 prev_ndc = prev_clip.xy / prev_clip.w;
    float2 prev_uv  = float2(prev_ndc.x * 0.5 + 0.5, -prev_ndc.y * 0.5 + 0.5);
    if (prev_uv.x < 0.0 || prev_uv.x >= 1.0 || prev_uv.y < 0.0 || prev_uv.y >= 1.0) {
        temp_gi_reservoirs[idx] = r;
        return;
    }

    uint2         prev_px   = clamp(uint2(prev_uv * float2(push.width, push.height)), uint2(0), uint2(push.width - 1u, push.height - 1u));
    uint          prev_idx  = prev_px.y * push.width + prev_px.x;
    SurfaceSample prev_surf = prev_surfaces[prev_idx];
    if (!is_surface_similar(surf, prev_surf)) {
        temp_gi_reservoirs[idx] = r;
        return;
    }

    GIReservoir prev_r = prev_gi_reservoirs[prev_idx];
    if (prev_r.M == 0u) {
        temp_gi_reservoirs[idx] = r;
        return;
    }

    uint max_m = max(push.temporal_max_m, 1u);
    if (prev_r.M > max_m) {
        prev_r.M = max_m;
    }

    float3 to_sample = prev_r.sample_pos - surf.position;
    float  dist_sq   = dot(to_sample, to_sample);
    if (dist_sq <= 1e-6) {
        temp_gi_reservoirs[idx] = r;
        return;
    }

    float3      dir        = to_sample / sqrt(dist_sq);
    float3      V          = normalize(camera.camera_pos - surf.position);
    PBRMaterial mat        = make_surface_material(surf.albedo, surf.prim_id);
    float       target_pdf = luminance(mat.evaluate(V, dir, surf.normal) * prev_r.radiance);
    float       jacobian   = compute_gi_jacobian(surf.position, prev_r.owner_pos, prev_r.sample_pos, prev_r.sample_normal);

    uint rng_state = pcg_hash(idx ^ (push.frame_seed * 4099u + 71u));
    combine_gi_reservoir(r, prev_r, target_pdf, jacobian, rand_f(rng_state));
    r.owner_pos = surf.position;
    r.finalize();

    temp_gi_reservoirs[idx] = r;
}

// =============================================================================
// Pass 3: Spatial GI Resampling + Reconnection Visibility + Shading
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_gi_spatial(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint          idx  = pixel.y * push.width + pixel.x;
    SurfaceSample surf = cur_surfaces[idx];
    GIReservoir   r    = temp_gi_reservoirs[idx];

    if (surf.valid == 0u) {
        cur_gi_reservoirs[idx] = r;
        gi_lighting_out[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    uint        rng_state = pcg_hash(idx ^ (push.frame_seed * 7919u + 131u));
    float3      V         = normalize(camera.camera_pos - surf.position);
    PBRMaterial mat       = make_surface_material(surf.albedo, surf.prim_id);

    uint  neighbors = push.spatial_neighbors;
    float radius    = max(push.spatial_radius, 1.0);

    for (uint n = 0u; n < neighbors; ++n) {
        float2 disk  = sample_disk_concentric(rand_f2(rng_state)) * radius;
        int2   nb_px = int2(pixel) + int2(round(disk));
        if (nb_px.x < 0 || nb_px.x >= int(push.width) || nb_px.y < 0 || nb_px.y >= int(push.height)) {
            continue;
        }

        uint          nb_idx  = uint(nb_px.y) * push.width + uint(nb_px.x);
        SurfaceSample nb_surf = cur_surfaces[nb_idx];
        if (!is_surface_similar(surf, nb_surf)) {
            continue;
        }

        GIReservoir nb_r = temp_gi_reservoirs[nb_idx];
        if (nb_r.M == 0u || !any(nb_r.radiance > 0.0)) {
            continue;
        }

        float3 to_sample = nb_r.sample_pos - surf.position;
        float  dist_sq   = dot(to_sample, to_sample);
        if (dist_sq <= 1e-6) continue;

        float3 dir = to_sample / sqrt(dist_sq);
        if (dot(surf.normal, dir) <= 0.0) continue;

        // Reconnection visibility check prevents light leaks across occluders
        if (!trace_visibility(surf.position, surf.normal, nb_r.sample_pos)) {
            continue;
        }

        float target_pdf = luminance(mat.evaluate(V, dir, surf.normal) * nb_r.radiance);
        float jacobian   = compute_gi_jacobian(surf.position, nb_r.owner_pos, nb_r.sample_pos, nb_r.sample_normal);
        combine_gi_reservoir(r, nb_r, target_pdf, jacobian, rand_f(rng_state));
    }

    r.owner_pos = surf.position;
    r.finalize();

    float3 gi_radiance = float3(0.0);
    if (r.is_valid()) {
        float3 to_sample = r.sample_pos - surf.position;
        float  dist_sq   = dot(to_sample, to_sample);
        if (dist_sq > 1e-6) {
            float3 dir = to_sample / sqrt(dist_sq);
            gi_radiance = mat.evaluate(V, dir, surf.normal) * r.radiance * r.W;
        }
    }

    cur_gi_reservoirs[idx] = r;
    gi_lighting_out[pixel] = float4(gi_radiance, 1.0);
}
