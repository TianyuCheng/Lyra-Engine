import lyra;
import Common.BSDF;
import Common.Material;
import Common.Noise;
import Common.Camera;
import Common.Sampling;
import Common.RayTracing;
import Common.ReSTIR;

// ReSTIR DI (Direct Illumination) compute passes:
//   1. cs_restir_initial  : Primary ray G-buffer + RIS initial light candidates + visibility
//   2. cs_restir_temporal : Temporal reprojection & reservoir combination
//   3. cs_restir_spatial  : Spatial neighbor resampling, final visibility & direct shading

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

public struct ReSTIRDIPushConstants
{
    public uint  width;
    public uint  height;
    public uint  frame_seed;
    public uint  num_emissive_triangles;
    public uint  initial_candidates;
    public uint  temporal_max_m;
    public uint  spatial_neighbors;
    public float spatial_radius;
    public uint  has_history;
    public uint  reserved0;
    public uint  reserved1;
    public uint  reserved2;
};

[[lyra::immediates]]
ConstantBuffer<ReSTIRDIPushConstants> push;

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
RWStructuredBuffer<DIReservoir> cur_reservoirs;

[[lyra::binding(8, 0)]]
StructuredBuffer<DIReservoir> prev_reservoirs;

[[lyra::binding(9, 0)]]
RWStructuredBuffer<DIReservoir> temp_reservoirs;

[[lyra::binding(10, 0)]]
RWTexture2D<float4> direct_lighting_out;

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

PBRMaterial make_surface_material(float3 albedo)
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
    return mat;
}

// Evaluates unoccluded direct illumination integrand g(y) and shadow ray parameters for a light sample
float3 evaluate_light_integrand(
    in  SurfaceSample surf,
    in  float3        V,
    in  int           light_id,
    in  float2        light_uv,
    out float3        out_L,
    out float         out_dist)
{
    out_L    = float3(0.0, 1.0, 0.0);
    out_dist = 0.0;

    if (surf.valid == 0u || light_id == -2) {
        return float3(0.0);
    }

    PBRMaterial mat = make_surface_material(surf.albedo);

    if (light_id >= 0 && uint(light_id) < push.num_emissive_triangles) {
        EmissiveTriangle tri = emissive_triangles[uint(light_id)];
        float3 bary_light    = sample_triangle_uniform(light_uv);
        float3 light_pos     = tri.p0 * bary_light.x + tri.p1 * bary_light.y + tri.p2 * bary_light.z;

        float3 light_dir = light_pos - surf.position;
        float  dist_sq   = dot(light_dir, light_dir);
        if (dist_sq <= 1e-8) return float3(0.0);

        float  dist      = sqrt(dist_sq);
        float3 L         = light_dir / dist;
        float  NoL       = dot(surf.normal, L);
        float  cos_light = max(dot(tri.normal, -L), 0.0);
        if (NoL <= 0.0 || cos_light <= 0.0) return float3(0.0);

        out_L    = L;
        out_dist = dist;

        float3 f = mat.evaluate(V, L, surf.normal);
        return f * tri.emission * (cos_light / dist_sq);
    }

    if (light_id == -1 && push.num_emissive_triangles == 0u) {
        LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, light_uv);
        if (dot(surf.normal, ls.direction) <= 0.0 || ls.pdf <= 0.0) return float3(0.0);
        out_L    = ls.direction;
        out_dist = 10000.0;
        return mat.evaluate(V, ls.direction, surf.normal) * ls.radiance;
    }

    return float3(0.0);
}

bool trace_shadow_ray(float3 origin, float3 normal, float3 dir, float dist, bool is_area_light)
{
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
    RayDesc sray;
    sray.Origin    = offset_ray_origin(origin, normal, dir);
    sray.Direction = dir;
    sray.TMin      = 0.01;
    sray.TMax      = is_area_light ? max(dist - 0.05, 0.01) : 10000.0;
    sq.TraceRayInline(scene_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, sray);
    sq.Proceed();
    return sq.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

// =============================================================================
// Pass 1: Initial Candidates + Visibility
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_initial(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint idx       = pixel.y * push.width + pixel.x;
    uint rng_state = pcg_hash(idx ^ (push.frame_seed * 1999u + 17u));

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

    SurfaceSample surf;
    surf.position = float3(0.0);
    surf.depth    = 0.0;
    surf.normal   = float3(0.0, 1.0, 0.0);
    surf.valid    = 0u;
    surf.albedo   = float3(0.0);
    surf.prim_id  = 0u;

    DIReservoir res = DIReservoir::create_empty();

    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        cur_surfaces[idx]   = surf;
        cur_reservoirs[idx] = res;
        return;
    }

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

    float3 albedo   = v0.color * w.x + v1.color * w.y + v2.color * w.z;
    float3 emission = v0.emission * w.x + v1.emission * w.y + v2.emission * w.z;

    if (any(emission > 0.0)) {
        cur_surfaces[idx]   = surf;
        cur_reservoirs[idx] = res;
        return;
    }

    surf.position = hit_pos;
    surf.depth    = hit_t;
    surf.normal   = N;
    surf.valid    = 1u;
    surf.albedo   = albedo;
    surf.prim_id  = v0.material_id;
    cur_surfaces[idx] = surf;

    uint num_candidates = max(push.initial_candidates, 1u);
    for (uint c = 0; c < num_candidates; ++c) {
        int    cand_id  = -2;
        float2 cand_uv  = rand_f2(rng_state);
        float  inv_pdf  = 0.0;

        if (push.num_emissive_triangles > 0u) {
            float u_pick = rand_f(rng_state);
            uint  tri_i  = min(uint(u_pick * float(push.num_emissive_triangles)), push.num_emissive_triangles - 1u);
            cand_id      = int(tri_i);
            inv_pdf      = float(push.num_emissive_triangles) * emissive_triangles[tri_i].area;
        } else {
            cand_id      = -1;
            LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, cand_uv);
            inv_pdf      = ls.pdf > 0.0 ? (1.0 / ls.pdf) : 0.0;
        }

        float3 L;
        float  dist;
        float3 g          = evaluate_light_integrand(surf, V, cand_id, cand_uv, L, dist);
        float  target_pdf = luminance(g);
        float  ris_w      = target_pdf * inv_pdf;

        res.update(cand_id, cand_uv, target_pdf, ris_w, rand_f(rng_state));
    }

    res.finalize();

    // Visibility reuse: clear occluded winning sample before temporal/spatial sharing
    if (res.is_valid() && res.W > 0.0) {
        float3 L;
        float  dist;
        evaluate_light_integrand(surf, V, res.light_id, res.light_uv, L, dist);
        if (!trace_shadow_ray(surf.position, surf.normal, L, dist, res.light_id >= 0)) {
            res.W          = 0.0;
            res.weight_sum = 0.0;
        }
    }

    cur_reservoirs[idx] = res;
}

// =============================================================================
// Pass 2: Temporal Resampling
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_temporal(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint        idx  = pixel.y * push.width + pixel.x;
    SurfaceSample surf = cur_surfaces[idx];
    DIReservoir   r    = cur_reservoirs[idx];

    if (surf.valid == 0u || push.has_history == 0u) {
        temp_reservoirs[idx] = r;
        return;
    }

    float4 prev_clip = mul(float4(surf.position, 1.0), camera.prev_view_proj);
    if (prev_clip.w <= 1e-5) {
        temp_reservoirs[idx] = r;
        return;
    }

    float2 prev_ndc = prev_clip.xy / prev_clip.w;
    float2 prev_uv  = float2(prev_ndc.x * 0.5 + 0.5, -prev_ndc.y * 0.5 + 0.5);

    if (prev_uv.x < 0.0 || prev_uv.x >= 1.0 || prev_uv.y < 0.0 || prev_uv.y >= 1.0) {
        temp_reservoirs[idx] = r;
        return;
    }

    uint2 prev_px  = clamp(uint2(prev_uv * float2(push.width, push.height)), uint2(0), uint2(push.width - 1u, push.height - 1u));
    uint  prev_idx = prev_px.y * push.width + prev_px.x;

    SurfaceSample prev_surf = prev_surfaces[prev_idx];
    if (!is_surface_similar(surf, prev_surf)) {
        temp_reservoirs[idx] = r;
        return;
    }

    DIReservoir prev_r = prev_reservoirs[prev_idx];
    if (prev_r.M == 0u) {
        temp_reservoirs[idx] = r;
        return;
    }

    uint max_m = max(push.temporal_max_m, 1u);
    if (prev_r.M > max_m) {
        prev_r.M = max_m;
    }

    uint   rng_state = pcg_hash(idx ^ (push.frame_seed * 3571u + 53u));
    float3 V         = normalize(camera.camera_pos - surf.position);

    float3 L;
    float  dist;
    float3 g          = evaluate_light_integrand(surf, V, prev_r.light_id, prev_r.light_uv, L, dist);
    float  target_pdf = luminance(g);

    combine_di_reservoir(r, prev_r, target_pdf, rand_f(rng_state));
    r.finalize();

    temp_reservoirs[idx] = r;
}

// =============================================================================
// Pass 3: Spatial Resampling + Final Direct Shading
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_spatial(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint          idx  = pixel.y * push.width + pixel.x;
    SurfaceSample surf = cur_surfaces[idx];
    DIReservoir   r    = temp_reservoirs[idx];

    if (surf.valid == 0u) {
        cur_reservoirs[idx]        = r;
        direct_lighting_out[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    uint   rng_state = pcg_hash(idx ^ (push.frame_seed * 6173u + 101u));
    float3 V         = normalize(camera.camera_pos - surf.position);

    uint  neighbors = push.spatial_neighbors;
    float radius    = max(push.spatial_radius, 1.0);

    for (uint n = 0; n < neighbors; ++n) {
        float2 disk   = sample_disk_concentric(rand_f2(rng_state)) * radius;
        int2   nb_px  = int2(pixel) + int2(round(disk));
        if (nb_px.x < 0 || nb_px.x >= int(push.width) || nb_px.y < 0 || nb_px.y >= int(push.height)) {
            continue;
        }

        uint          nb_idx  = uint(nb_px.y) * push.width + uint(nb_px.x);
        SurfaceSample nb_surf = cur_surfaces[nb_idx];
        if (!is_surface_similar(surf, nb_surf)) {
            continue;
        }

        DIReservoir nb_r = temp_reservoirs[nb_idx];
        if (nb_r.M == 0u) {
            continue;
        }

        float3 L;
        float  dist;
        float3 g          = evaluate_light_integrand(surf, V, nb_r.light_id, nb_r.light_uv, L, dist);
        float  target_pdf = luminance(g);

        combine_di_reservoir(r, nb_r, target_pdf, rand_f(rng_state));
    }

    r.finalize();

    float3 direct_radiance = float3(0.0);
    if (r.is_valid() && r.W > 0.0) {
        float3 L;
        float  dist;
        float3 g = evaluate_light_integrand(surf, V, r.light_id, r.light_uv, L, dist);
        if (any(g > 0.0) && trace_shadow_ray(surf.position, surf.normal, L, dist, r.light_id >= 0)) {
            direct_radiance = g * r.W;
        } else {
            r.W          = 0.0;
            r.weight_sum = 0.0;
        }
    }

    cur_reservoirs[idx]        = r;
    direct_lighting_out[pixel] = float4(direct_radiance, 1.0);
}
