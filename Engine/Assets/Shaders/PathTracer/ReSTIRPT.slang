import lyra;
import Common.BSDF;
import Common.Material;
import Common.Noise;
import Common.Camera;
import Common.Lighting;
import Common.Sampling;
import Common.RayTracing;
import Common.ReSTIR;
import Common.RadianceCache;

// ReSTIR PT (Spatiotemporal Path Resampling) compute passes:
//   1. cs_restir_pt_initial  : Primary ray + full candidate indirect path trace with vertex roughness classification
//   2. cs_restir_pt_temporal : Temporal reprojection + hybrid shift (reconnection / RNG replay) + pairwise MIS
//   3. cs_restir_pt_spatial  : Spatial neighbor resampling + hybrid shift + pairwise MIS + direct NEE + resolved output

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

public struct ReSTIRPTPushConstants
{
    public uint  width;
    public uint  height;
    public uint  frame_seed;
    public uint  max_bounces;
    public uint  num_emissive_triangles;
    public uint  temporal_max_m;
    public uint  spatial_neighbors;
    public float spatial_radius;
    public float roughness_threshold;
    public uint  has_history;
    public uint  has_materials;
    public uint  use_radiance_cache;
    public float radiance_cache_cell_size;
    public uint  radiance_cache_capacity;
    public uint  radiance_cache_min_samples;
    public uint  reserved;
};

[[lyra::immediates]]
ConstantBuffer<ReSTIRPTPushConstants> push;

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
RWStructuredBuffer<PTReservoir> cur_pt_reservoirs;

[[lyra::binding(8, 0)]]
StructuredBuffer<PTReservoir> prev_pt_reservoirs;

[[lyra::binding(9, 0)]]
RWStructuredBuffer<PTReservoir> temp_pt_reservoirs;

[[lyra::binding(10, 0)]]
RWTexture2D<float4> pt_lighting_out;

[[lyra::binding(11, 0)]]
StructuredBuffer<MaterialParams> scene_materials;

[[lyra::binding(12, 0)]]
StructuredBuffer<RadianceCacheCell> radiance_cache_cells;

static const float3 SUN_DIRECTION      = normalize(float3(0.4, 0.8, 0.3));
static const float3 SUN_EMISSION       = float3(12.0, 11.5, 10.0);
static const float  SUN_ANGULAR_RADIUS = 0.00925;
static const float  PI_INV             = 0.31830988618;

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

bool is_rough_reconnectable(in PBRMaterial mat)
{
    return mat.roughness >= push.roughness_threshold && mat.metallic < 0.95;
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

// Samples a 1-bounce direct-light reconnection candidate at `surf` (emissive triangle or sun).
bool sample_di_candidate(
    in SurfaceSample surf,
    float3           V,
    in PBRMaterial   mat0,
    inout uint       rng_state,
    out float3       out_light_pos,
    out float3       out_light_normal,
    out float3       out_light_rad,
    out float        out_target_pdf,
    out float        out_ris_weight)
{
    out_light_pos    = float3(0.0);
    out_light_normal = float3(0.0, 1.0, 0.0);
    out_light_rad    = float3(0.0);
    out_target_pdf   = 0.0;
    out_ris_weight   = 0.0;

    if (push.num_emissive_triangles > 0u) {
        float u_pick = rand_f(rng_state);
        uint  tri_i  = min(uint(u_pick * float(push.num_emissive_triangles)), push.num_emissive_triangles - 1u);
        EmissiveTriangle tri = emissive_triangles[tri_i];

        float2 u_tri      = rand_f2(rng_state);
        float3 bary_light = sample_triangle_uniform(u_tri);
        float3 light_pos  = tri.p0 * bary_light.x + tri.p1 * bary_light.y + tri.p2 * bary_light.z;

        float3 light_dir = light_pos - surf.position;
        float  dist_sq   = dot(light_dir, light_dir);
        float  dist      = sqrt(dist_sq);
        if (dist <= 1e-4) return false;
        float3 L         = light_dir / dist;

        float NoL       = dot(surf.normal, L);
        float cos_light = max(dot(tri.normal, -L), 0.0);
        if (NoL <= 0.0 || cos_light <= 0.0) return false;
        if (!trace_visibility(surf.position, surf.normal, light_pos)) return false;

        float  light_pdf = (dist_sq / (tri.area * cos_light)) * (1.0 / float(push.num_emissive_triangles));
        float3 f0        = mat0.evaluate(V, L, surf.normal);
        float  mis_w     = power_heuristic(light_pdf, mat0.pdf(V, L, surf.normal));
        float3 contrib   = f0 * tri.emission * mis_w;

        out_light_pos    = light_pos;
        out_light_normal = tri.normal;
        out_light_rad    = tri.emission * mis_w;
        out_target_pdf   = luminance(contrib);
        out_ris_weight   = out_target_pdf / max(light_pdf, 1e-6);
        return out_target_pdf > 0.0;
    } else {
        float2 u_light = rand_f2(rng_state);
        LightSample ls = sample_directional_sun(SUN_DIRECTION, SUN_ANGULAR_RADIUS, SUN_EMISSION, u_light);
        if (dot(surf.normal, ls.direction) <= 0.0 || ls.pdf <= 0.0) return false;

        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> sq;
        RayDesc sray;
        sray.Origin    = offset_ray_origin(surf.position, surf.normal, ls.direction);
        sray.Direction = ls.direction;
        sray.TMin      = 0.01;
        sray.TMax      = 10000.0;
        sq.TraceRayInline(scene_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, sray);
        sq.Proceed();
        if (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT) return false;

        float3 f0      = mat0.evaluate(V, ls.direction, surf.normal);
        float  mis_w   = power_heuristic(ls.pdf, mat0.pdf(V, ls.direction, surf.normal));
        float3 contrib = f0 * ls.radiance * mis_w;

        out_light_pos    = surf.position + ls.direction * 5000.0;
        out_light_normal = -ls.direction;
        out_light_rad    = ls.radiance * mis_w;
        out_target_pdf   = luminance(contrib);
        out_ris_weight   = out_target_pdf / max(ls.pdf, 1e-6);
        return out_target_pdf > 0.0;
    }
}

// Traces a unified candidate path (both 1-bounce DI and multi-bounce GI) from `surf` using `rng_seed`.
// Both DI and GI candidates are combined into a single PTReservoir so ReSTIR PT resamples both.
void trace_candidate_path(
    in SurfaceSample surf,
    uint             rng_seed,
    uint             max_bounces,
    out PTReservoir  out_res)
{
    out_res          = PTReservoir::create_empty();
    out_res.rng_seed = rng_seed;

    if (surf.valid == 0u || max_bounces == 0u) return;

    uint        rng_state = rng_seed;
    float3      V         = normalize(camera.camera_pos - surf.position);
    PBRMaterial mat0      = make_surface_material(surf.albedo, surf.prim_id);

    // 1. Sample 4 DI candidates at primary hit (for rough surfaces) into a DI branch
    float  di_weight_sum = 0.0;
    float  di_best_pdf   = 0.0;
    float3 di_best_pos   = float3(0.0);
    float3 di_best_norm  = float3(0.0, 1.0, 0.0);
    float3 di_best_rad   = float3(0.0);
    const uint DI_CANDS  = 4u;

    if (is_rough_reconnectable(mat0)) {
        for (uint c = 0u; c < DI_CANDS; ++c) {
            float3 lpos, lnorm, lrad;
            float  lpdf, lw;
            if (sample_di_candidate(surf, V, mat0, rng_state, lpos, lnorm, lrad, lpdf, lw)) {
                di_weight_sum += lw;
                if (rand_f(rng_state) * di_weight_sum < lw) {
                    di_best_pdf  = lpdf;
                    di_best_pos  = lpos;
                    di_best_norm = lnorm;
                    di_best_rad  = lrad;
                }
            }
        }
    }
    float di_branch_w = di_weight_sum / float(DI_CANDS);

    if (max_bounces <= 1u) {
        if (di_branch_w > 0.0 && di_best_pdf > 0.0) {
            out_res.rc_pos        = di_best_pos;
            out_res.rc_normal     = di_best_norm;
            out_res.rc_vertex_idx = 1u;
            out_res.rc_roughness  = 1.0;
            out_res.prev_pos      = surf.position;
            out_res.path_length   = 2u;
            out_res.rc_radiance   = di_best_rad;
            out_res.target_pdf    = di_best_pdf;
            out_res.weight_sum    = di_branch_w;
            out_res.M             = 1u;
            out_res.finalize_mis();
        }
        return;
    }

    float3 next_L;
    float  bsdf_pdf;
    float3 bsdf_val = mat0.sample(V, surf.normal, rand_f2(rng_state), next_L, bsdf_pdf);
    if (bsdf_pdf <= 0.0 || dot(bsdf_val, bsdf_val) <= 0.0) {
        if (di_branch_w > 0.0 && di_best_pdf > 0.0) {
            out_res.rc_pos        = di_best_pos;
            out_res.rc_normal     = di_best_norm;
            out_res.rc_vertex_idx = 1u;
            out_res.rc_roughness  = 1.0;
            out_res.prev_pos      = surf.position;
            out_res.path_length   = 2u;
            out_res.rc_radiance   = di_best_rad;
            out_res.target_pdf    = di_best_pdf;
            out_res.weight_sum    = di_branch_w;
            out_res.M             = 1u;
            out_res.finalize_mis();
        }
        return;
    }

    Ray ray;
    ray.origin    = offset_ray_origin(surf.position, surf.normal, next_L);
    ray.direction = next_L;

    // `prefix_tp_before_rc` holds BSDF/pdf up to x_{k-2}; `last_bsdf_val` & `last_bsdf_pdf`
    // hold the edge (x_{k-1} -> x_k) so that f(X) and W = 1/last_bsdf_pdf match shift_pt_reservoir!
    float3 prefix_tp_before_rc = float3(1.0);
    float3 last_bsdf_val       = bsdf_val;
    float  last_bsdf_pdf       = bsdf_pdf;
    float3 full_mc_indirect    = float3(0.0);
    float3 suffix_radiance     = float3(0.0);
    float3 suffix_throughput   = float3(1.0);
    float  prev_pdf            = bsdf_pdf;
    float3 prev_hit_pos        = surf.position;
    bool   prev_was_rough      = is_rough_reconnectable(mat0);

    uint   rc_idx       = RESTIR_PT_NO_RECONNECTION;
    float3 rc_pos       = float3(0.0);
    float3 rc_normal    = float3(0.0, 1.0, 0.0);
    float  rc_roughness = 0.0;
    float  rc_edge_pdf  = 1.0;
    float3 rc_prefix_f  = float3(0.0);
    uint   path_len     = 1u;

    for (uint bounce = 1u; bounce < max_bounces; ++bounce) {
        RayQuery<RAY_FLAG_NONE> q;
        RayDesc rdesc;
        rdesc.Origin    = ray.origin;
        rdesc.Direction = ray.direction;
        rdesc.TMin      = 0.01;
        rdesc.TMax      = 10000.0;
        q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, rdesc);
        q.Proceed();

        float3 prefix_mc = prefix_tp_before_rc * (last_bsdf_val / last_bsdf_pdf);

        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            if (push.num_emissive_triangles == 0u) {
                float3 sky = evaluate_sky(ray.direction);
                full_mc_indirect += prefix_mc * suffix_throughput * sky;
                if (rc_idx != RESTIR_PT_NO_RECONNECTION) {
                    suffix_radiance += suffix_throughput * sky;
                }
            }
            break;
        }

        path_len       = bounce + 1u;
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

        float2 bary  = q.CommittedTriangleBarycentrics();
        float3 w     = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
        float3 N_hit = normalize(v0.normal * w.x + v1.normal * w.y + v2.normal * w.z);
        if (dot(N_hit, V_hit) < 0.0) N_hit = -N_hit;

        float3 albedo_hit   = v0.color * w.x + v1.color * w.y + v2.color * w.z;
        float3 emission_hit = v0.emission * w.x + v1.emission * w.y + v2.emission * w.z;

        if (any(emission_hit > 0.0)) {
            float3 contrib = emission_hit;
            if (bounce > 1u && push.num_emissive_triangles > 0u && prev_pdf > 0.0) {
                float3 e1        = v1.position - v0.position;
                float3 e2        = v2.position - v0.position;
                float3 cross_e   = cross(e1, e2);
                float  tri_area  = 0.5 * length(cross_e);
                float3 tri_n     = tri_area > 1e-6 ? normalize(cross_e) : N_hit;
                float  cos_light = abs(dot(tri_n, -ray.direction));
                if (tri_area > 1e-6 && cos_light > 1e-6) {
                    float light_pdf = (hit_t * hit_t) / (tri_area * cos_light * float(push.num_emissive_triangles));
                    float mis_w     = power_heuristic(prev_pdf, light_pdf);
                    contrib        *= mis_w;
                }
            }
            full_mc_indirect += prefix_mc * suffix_throughput * contrib;
            if (rc_idx != RESTIR_PT_NO_RECONNECTION) {
                suffix_radiance += suffix_throughput * contrib;
            } else if (bounce == 1u && prev_was_rough) {
                rc_idx          = 1u;
                rc_pos          = hit_pos;
                rc_normal       = N_hit;
                rc_roughness    = 1.0;
                rc_edge_pdf     = last_bsdf_pdf;
                rc_prefix_f     = prefix_tp_before_rc * last_bsdf_val;
                suffix_radiance = contrib;
                prev_hit_pos    = surf.position;
            }
            break;
        }

        PBRMaterial mat_hit = make_surface_material(albedo_hit, v0.material_id);

        if (rc_idx == RESTIR_PT_NO_RECONNECTION && prev_was_rough && is_rough_reconnectable(mat_hit)) {
            rc_idx            = bounce;
            rc_pos            = hit_pos;
            rc_normal         = N_hit;
            rc_roughness      = mat_hit.roughness;
            rc_edge_pdf       = last_bsdf_pdf;
            rc_prefix_f       = prefix_tp_before_rc * last_bsdf_val;
            suffix_throughput = float3(1.0);
        }

        // Optional early termination into World-Space Radiance Cache at deeper diffuse bounces
        if (push.use_radiance_cache != 0u && bounce >= 2u && is_rough_reconnectable(mat_hit)) {
            float3 cached_irrad = float3(0.0);
            if (radiance_cache_lookup(
                    radiance_cache_cells,
                    push.radiance_cache_capacity,
                    hit_pos,
                    N_hit,
                    camera.camera_pos,
                    push.radiance_cache_cell_size,
                    max(push.radiance_cache_min_samples, 1u),
                    cached_irrad)) {
                float3 cached_rad = (mat_hit.base_color * PI_INV) * cached_irrad;
                full_mc_indirect += prefix_mc * suffix_throughput * cached_rad;
                if (rc_idx != RESTIR_PT_NO_RECONNECTION) {
                    suffix_radiance += suffix_throughput * cached_rad;
                }
                break;
            }
        }

        float3 nee = evaluate_nee_at(hit_pos, N_hit, V_hit, mat_hit, rng_state);
        full_mc_indirect += prefix_mc * suffix_throughput * nee;
        if (rc_idx != RESTIR_PT_NO_RECONNECTION) {
            suffix_radiance += suffix_throughput * nee;
        }

        float3 sub_L;
        float  sub_pdf;
        float3 sub_f = mat_hit.sample(V_hit, N_hit, rand_f2(rng_state), sub_L, sub_pdf);
        if (sub_pdf <= 0.0 || dot(sub_f, sub_f) <= 0.0) break;

        if (rc_idx == RESTIR_PT_NO_RECONNECTION) {
            prefix_tp_before_rc = prefix_mc;
            last_bsdf_val       = sub_f;
            last_bsdf_pdf       = sub_pdf;
            prev_hit_pos        = hit_pos;
            prev_was_rough      = is_rough_reconnectable(mat_hit);
        } else {
            suffix_throughput *= (sub_f / sub_pdf);
        }
        prev_pdf      = sub_pdf;
        ray.origin    = offset_ray_origin(hit_pos, N_hit, sub_L);
        ray.direction = sub_L;
    }

    // Combine the DI branch (1-bounce light reconnection) and GI branch (multi-bounce path)
    float gi_target_pdf = 0.0;
    float gi_branch_w   = 0.0;
    if (rc_idx != RESTIR_PT_NO_RECONNECTION) {
        float3 f_path = rc_prefix_f * suffix_radiance;
        gi_target_pdf = luminance(f_path);
        gi_branch_w   = gi_target_pdf / max(rc_edge_pdf, 1e-6);
    } else {
        gi_target_pdf = luminance(full_mc_indirect);
        gi_branch_w   = gi_target_pdf;
    }

    float total_w = di_branch_w + gi_branch_w;
    if (total_w <= 0.0) return;

    bool pick_gi = (gi_branch_w > 0.0) && (di_branch_w <= 0.0 || rand_f(rng_state) * total_w < gi_branch_w);
    if (pick_gi) {
        out_res.rc_pos        = rc_pos;
        out_res.rc_normal     = rc_normal;
        out_res.rc_vertex_idx = rc_idx;
        out_res.rc_roughness  = rc_roughness;
        out_res.prev_pos      = prev_hit_pos;
        out_res.path_length   = path_len;
        out_res.rc_radiance   = (rc_idx != RESTIR_PT_NO_RECONNECTION) ? suffix_radiance : full_mc_indirect;
        out_res.target_pdf    = gi_target_pdf;
        out_res.weight_sum    = total_w;
        out_res.M             = 1u;
        out_res.finalize_mis();
    } else {
        out_res.rc_pos        = di_best_pos;
        out_res.rc_normal     = di_best_norm;
        out_res.rc_vertex_idx = 1u;
        out_res.rc_roughness  = 1.0;
        out_res.prev_pos      = surf.position;
        out_res.path_length   = 2u;
        out_res.rc_radiance   = di_best_rad;
        out_res.target_pdf    = di_best_pdf;
        out_res.weight_sum    = total_w;
        out_res.M             = 1u;
        out_res.finalize_mis();
    }
}

// Hybrid shift mapping (indirect path only):
//   - rc_vertex_idx == RESTIR_PT_NO_RECONNECTION : full RNG replay from dst_surf
//   - rc_vertex_idx == 1u                        : direct reconnection x_0^dst -> x_1^src
//   - rc_vertex_idx > 1u                         : RNG replay through specular prefix x_0..x_{k-1}, then reconnect x_{k-1} -> x_k^src
bool shift_pt_reservoir(
    in PTReservoir   src,
    in SurfaceSample dst_surf,
    out float3       out_indirect_radiance,
    out float        out_target_pdf,
    out float        out_jacobian,
    out float3       out_new_prev_pos,
    out float3       out_rc_radiance)
{
    out_indirect_radiance = float3(0.0);
    out_target_pdf        = 0.0;
    out_jacobian          = 0.0;
    out_new_prev_pos      = dst_surf.position;
    out_rc_radiance       = src.rc_radiance;

    if (src.M == 0u || dst_surf.valid == 0u) return false;

    // Case A: Pure specular / no-reconnection path -> full RNG replay
    if (src.rc_vertex_idx == RESTIR_PT_NO_RECONNECTION) {
        PTReservoir replayed;
        trace_candidate_path(dst_surf, src.rng_seed, push.max_bounces, replayed);
        if (replayed.rc_vertex_idx != RESTIR_PT_NO_RECONNECTION || replayed.target_pdf <= 0.0) return false;
        out_indirect_radiance = replayed.rc_radiance;
        out_rc_radiance       = replayed.rc_radiance;
        out_target_pdf        = replayed.target_pdf;
        out_jacobian          = 1.0;
        out_new_prev_pos      = dst_surf.position;
        return true;
    }

    // Case B & C: Hybrid shift (replay prefix 0 .. rc_vertex_idx - 1, then reconnect to src.rc_pos)
    uint        rng_state = src.rng_seed;
    float3      cur_pos   = dst_surf.position;
    float3      cur_normal = dst_surf.normal;
    float3      cur_V     = normalize(camera.camera_pos - dst_surf.position);
    PBRMaterial cur_mat   = make_surface_material(dst_surf.albedo, dst_surf.prim_id);
    float3      prefix_tp = float3(1.0);

    for (uint b = 1u; b < src.rc_vertex_idx; ++b) {
        float3 next_L;
        float  bsdf_pdf;
        float3 bsdf_val = cur_mat.sample(cur_V, cur_normal, rand_f2(rng_state), next_L, bsdf_pdf);
        if (bsdf_pdf <= 0.0 || dot(bsdf_val, bsdf_val) <= 0.0) return false;

        prefix_tp *= (bsdf_val / bsdf_pdf);

        RayQuery<RAY_FLAG_NONE> q;
        RayDesc rdesc;
        rdesc.Origin    = offset_ray_origin(cur_pos, cur_normal, next_L);
        rdesc.Direction = next_L;
        rdesc.TMin      = 0.01;
        rdesc.TMax      = 10000.0;
        q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, rdesc);
        q.Proceed();
        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return false;

        float  hit_t   = q.CommittedRayT();
        uint   prim_id = q.CommittedInstanceID() + q.CommittedPrimitiveIndex();
        cur_pos        = rdesc.Origin + rdesc.Direction * hit_t;
        cur_V          = -next_L;

        uint i0 = scene_indices[prim_id * 3 + 0];
        uint i1 = scene_indices[prim_id * 3 + 1];
        uint i2 = scene_indices[prim_id * 3 + 2];
        PathTracerVertex v0 = scene_vertices[i0];
        PathTracerVertex v1 = scene_vertices[i1];
        PathTracerVertex v2 = scene_vertices[i2];

        float2 bary = q.CommittedTriangleBarycentrics();
        float3 w    = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
        cur_normal  = normalize(v0.normal * w.x + v1.normal * w.y + v2.normal * w.z);
        if (dot(cur_normal, cur_V) < 0.0) cur_normal = -cur_normal;

        float3 albedo_hit = v0.color * w.x + v1.color * w.y + v2.color * w.z;
        cur_mat = make_surface_material(albedo_hit, v0.material_id);

        // Advance RNG state past NEE at prefix vertex to keep RNG stream aligned
        evaluate_nee_at(cur_pos, cur_normal, cur_V, cur_mat, rng_state);
    }

    if (!is_rough_reconnectable(cur_mat)) return false;

    // Reconnect cur_pos (x_{k-1}^dst) -> src.rc_pos (x_k^src)
    float3 to_rc = src.rc_pos - cur_pos;
    float  dist  = length(to_rc);
    if (dist <= 0.05) return false;

    float3 L_rc = to_rc / dist;
    float  NoL  = dot(cur_normal, L_rc);
    if (NoL <= 0.0) return false;

    if (!trace_visibility(cur_pos, cur_normal, src.rc_pos)) return false;

    float jac = compute_gi_jacobian(cur_pos, src.prev_pos, src.rc_pos, src.rc_normal);
    if (jac <= 0.0) return false;

    float3 f_km1          = cur_mat.evaluate(cur_V, L_rc, cur_normal);
    out_indirect_radiance = prefix_tp * f_km1 * src.rc_radiance;
    out_target_pdf        = luminance(out_indirect_radiance);
    out_jacobian          = jac;
    out_new_prev_pos      = cur_pos;
    out_rc_radiance       = src.rc_radiance;
    return out_target_pdf > 0.0;
}

float pairwise_mis_weight(float target_pdf_at_dst, float jacobian, uint src_m, float src_target_pdf, uint dst_m)
{
    float num   = float(src_m) * src_target_pdf;
    float denom = num + float(dst_m) * target_pdf_at_dst * jacobian;
    return denom > 0.0 ? (num / denom) : 0.0;
}

// =============================================================================
// Pass 1: Initial Path Generation & Vertex Classification
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_pt_initial(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint idx      = pixel.y * push.width + pixel.x;
    uint rng_seed = pcg_hash(idx ^ (push.frame_seed * 3571u + 97u));
    uint rng_cam  = rng_seed;

    float2 jitter      = rand_f2(rng_cam) - 0.5;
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

    PTReservoir res;
    trace_candidate_path(surf, rng_cam, push.max_bounces, res);
    cur_pt_reservoirs[idx] = res;
}

// =============================================================================
// Pass 2: Temporal Path Resampling (Reprojection + Hybrid Shift + Pairwise MIS)
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_pt_temporal(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint          idx  = pixel.y * push.width + pixel.x;
    SurfaceSample surf = cur_surfaces[idx];
    PTReservoir   res  = cur_pt_reservoirs[idx];

    if (surf.valid == 0u || push.has_history == 0u) {
        temp_pt_reservoirs[idx] = res;
        return;
    }

    float4 prev_clip = mul(camera.prev_view_proj, float4(surf.position, 1.0));
    if (prev_clip.w <= 1e-5) {
        temp_pt_reservoirs[idx] = res;
        return;
    }

    float2 prev_ndc = prev_clip.xy / prev_clip.w;
    float2 prev_uv  = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    if (prev_uv.x < 0.0 || prev_uv.x >= 1.0 || prev_uv.y < 0.0 || prev_uv.y >= 1.0) {
        temp_pt_reservoirs[idx] = res;
        return;
    }

    int2 prev_pixel = int2(prev_uv * float2(push.width, push.height));
    prev_pixel      = clamp(prev_pixel, int2(0, 0), int2(int(push.width) - 1, int(push.height) - 1));
    uint prev_idx   = uint(prev_pixel.y) * push.width + uint(prev_pixel.x);

    SurfaceSample prev_surf = prev_surfaces[prev_idx];
    if (!is_surface_similar(surf, prev_surf, 0.9, 0.1)) {
        temp_pt_reservoirs[idx] = res;
        return;
    }

    PTReservoir prev_res = prev_pt_reservoirs[prev_idx];
    if (prev_res.M > 0u) {
        prev_res.M = min(prev_res.M, push.temporal_max_m);

        float3 shifted_indirect;
        float  shifted_pdf;
        float  jacobian;
        float3 new_prev_pos;
        float3 shifted_rc_rad;

        if (shift_pt_reservoir(prev_res, surf, shifted_indirect, shifted_pdf, jacobian, new_prev_pos, shifted_rc_rad)) {
            uint  rng_state = pcg_hash(idx ^ (push.frame_seed * 6131u + 173u));
            float mis_n     = pairwise_mis_weight(shifted_pdf, jacobian, prev_res.M, prev_res.target_pdf, res.M);
            float mis_c     = 1.0 - mis_n;
            res.weight_sum  = mis_c * res.target_pdf * res.W;
            combine_pt_reservoir(
                res,
                prev_res,
                shifted_pdf,
                jacobian,
                mis_n,
                shifted_rc_rad,
                new_prev_pos,
                rand_f(rng_state));
        }
    }

    res.finalize_mis();
    temp_pt_reservoirs[idx] = res;
}

// =============================================================================
// Pass 3: Spatial Path Resampling + Direct NEE + Final Path Radiance Resolve
// =============================================================================
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_restir_pt_spatial(uint3 dispatch_id : SV_DispatchThreadID)
{
    uint2 pixel = dispatch_id.xy;
    if (pixel.x >= push.width || pixel.y >= push.height) return;

    uint          idx   = pixel.y * push.width + pixel.x;
    SurfaceSample surf  = cur_surfaces[idx];
    PTReservoir   canon = temp_pt_reservoirs[idx];

    if (surf.valid == 0u) {
        cur_pt_reservoirs[idx] = canon;
        pt_lighting_out[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    uint rng_state = pcg_hash(idx ^ (push.frame_seed * 8863u + 313u));

    PTReservoir res     = canon;
    res.weight_sum      = 0.0;
    float canon_mis_sum = 0.0;
    uint  valid_nbs     = 0u;

    for (uint n = 0u; n < push.spatial_neighbors; ++n) {
        float2 u_disk = rand_f2(rng_state);
        float  angle  = u_disk.x * 6.28318530718;
        float  rad    = sqrt(u_disk.y) * push.spatial_radius;
        int2   offset = int2(round(float2(cos(angle), sin(angle)) * rad));
        int2   nb_px  = int2(pixel) + offset;

        if (nb_px.x < 0 || nb_px.x >= int(push.width) || nb_px.y < 0 || nb_px.y >= int(push.height)) continue;
        if (nb_px.x == int(pixel.x) && nb_px.y == int(pixel.y)) continue;

        uint          nb_idx  = uint(nb_px.y) * push.width + uint(nb_px.x);
        SurfaceSample nb_surf = cur_surfaces[nb_idx];
        if (!is_surface_similar(surf, nb_surf, 0.9, 0.1)) continue;

        PTReservoir nb_res = temp_pt_reservoirs[nb_idx];
        if (nb_res.M == 0u) continue;

        float3 shifted_indirect;
        float  shifted_pdf;
        float  jacobian;
        float3 new_prev_pos;
        float3 shifted_rc_rad;

        if (shift_pt_reservoir(nb_res, surf, shifted_indirect, shifted_pdf, jacobian, new_prev_pos, shifted_rc_rad)) {
            float pair_n   = pairwise_mis_weight(shifted_pdf, jacobian, nb_res.M, nb_res.target_pdf, canon.M);
            float mis_w    = pair_n / float(max(push.spatial_neighbors, 1u));
            canon_mis_sum += (1.0 - pair_n);
            valid_nbs++;

            combine_pt_reservoir(
                res,
                nb_res,
                shifted_pdf,
                jacobian,
                mis_w,
                shifted_rc_rad,
                new_prev_pos,
                rand_f(rng_state));
        }
    }

    float canon_mis = (valid_nbs > 0u)
        ? ((canon_mis_sum + float(push.spatial_neighbors - valid_nbs)) / float(max(push.spatial_neighbors, 1u)))
        : 1.0;
    float canon_w = canon_mis * canon.target_pdf * canon.W;
    res.weight_sum += canon_w;
    if (canon_w > 0.0 && rand_f(rng_state) * res.weight_sum < canon_w) {
        res.rc_pos        = canon.rc_pos;
        res.rng_seed      = canon.rng_seed;
        res.rc_normal     = canon.rc_normal;
        res.rc_vertex_idx = canon.rc_vertex_idx;
        res.rc_radiance   = canon.rc_radiance;
        res.prev_pos      = canon.prev_pos;
        res.target_pdf    = canon.target_pdf;
        res.path_length   = canon.path_length;
        res.rc_roughness  = canon.rc_roughness;
    }

    res.finalize_mis();
    cur_pt_reservoirs[idx] = res;

    // Resolve final unified path radiance (DI + GI) from the selected reservoir
    float3 out_radiance = float3(0.0);
    if (res.is_valid()) {
        if (res.rc_vertex_idx == RESTIR_PT_NO_RECONNECTION) {
            out_radiance = res.rc_radiance * res.W;
        } else {
            float3 path_rad;
            float  tmp_pdf;
            float  tmp_jac;
            float3 tmp_prev;
            float3 tmp_rc;
            if (shift_pt_reservoir(res, surf, path_rad, tmp_pdf, tmp_jac, tmp_prev, tmp_rc)) {
                out_radiance = path_rad * res.W;
            }
        }
    }

    // Clamp fireflies safely for real-time stability
    float lum = luminance(out_radiance);
    if (lum > 100.0) {
        out_radiance *= (100.0 / lum);
    }

    pt_lighting_out[pixel] = float4(max(out_radiance, float3(0.0)), 1.0);
}
