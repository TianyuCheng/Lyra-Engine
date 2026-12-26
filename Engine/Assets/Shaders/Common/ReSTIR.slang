module ReSTIR;

// Common ReSTIR (Reservoir-Based Spatio-Temporal Importance Resampling) data structures and helpers.

public struct SurfaceSample
{
    public float3 position;
    public float  depth;
    public float3 normal;
    public uint   valid;
    public float3 albedo;
    public uint   prim_id;
};

public struct DIReservoir
{
    public float2 light_uv;    // barycentric (u, v) on triangle or sun disk random sample (8-byte aligned)
    public int    light_id;    // >= 0: emissive triangle index, -1: directional sun, -2: invalid / emissive surface
    public float  weight_sum;  // sum of RIS weights
    public uint   M;           // total candidate count
    public float  W;           // unbiased contribution weight: weight_sum / (target_pdf * M)
    public float  target_pdf;  // p_hat(y) at the reservoir's shading point
    public uint   padding;

    public static DIReservoir create_empty()
    {
        DIReservoir r;
        r.light_id   = -2;
        r.light_uv   = float2(0.0);
        r.weight_sum = 0.0;
        r.M          = 0u;
        r.W          = 0.0;
        r.target_pdf = 0.0;
        r.padding    = 0u;
        return r;
    }

    public bool is_valid()
    {
        return light_id != -2 && M > 0u;
    }

    [mutating]
    public bool update(int candidate_light_id, float2 candidate_uv, float candidate_target_pdf, float ris_weight, float rand_u)
    {
        weight_sum += ris_weight;
        M          += 1u;
        if (ris_weight > 0.0 && rand_u * weight_sum < ris_weight) {
            light_id   = candidate_light_id;
            light_uv   = candidate_uv;
            target_pdf = candidate_target_pdf;
            return true;
        }
        return false;
    }

    [mutating]
    public void finalize()
    {
        if (M == 0u || target_pdf <= 0.0 || weight_sum <= 0.0) {
            W = 0.0;
        } else {
            W = weight_sum / (target_pdf * float(M));
        }
    }
};

/**
 * @brief Combines a neighbor/history reservoir into a destination reservoir using RIS.
 * @param dst Destination reservoir (updated in-place; dst.M accumulates src.M)
 * @param src Source reservoir to merge
 * @param target_pdf_at_dst Target PDF of src's selected sample evaluated at dst's surface
 * @param rand_u Uniform random number in [0, 1)
 */
public bool combine_di_reservoir(inout DIReservoir dst, in DIReservoir src, float target_pdf_at_dst, float rand_u)
{
    if (src.M == 0u) return false;

    float ris_weight = target_pdf_at_dst * src.W * float(src.M);
    dst.weight_sum  += ris_weight;
    dst.M           += src.M;

    if (ris_weight > 0.0 && rand_u * dst.weight_sum < ris_weight) {
        dst.light_id   = src.light_id;
        dst.light_uv   = src.light_uv;
        dst.target_pdf = target_pdf_at_dst;
        return true;
    }
    return false;
}

/**
 * @brief Geometric similarity test for temporal/spatial reuse neighbor validation.
 */
public bool is_surface_similar(in SurfaceSample a, in SurfaceSample b, float normal_cos_threshold = 0.9, float rel_depth_threshold = 0.1)
{
    if (a.valid == 0u || b.valid == 0u) return false;
    if (dot(a.normal, b.normal) < normal_cos_threshold) return false;
    float max_d = max(abs(a.depth), abs(b.depth));
    if (max_d > 1e-4 && abs(a.depth - b.depth) / max_d > rel_depth_threshold) return false;
    return true;
}

// =============================================================================
// ReSTIR GI (1-Bounce / Multi-Bounce Indirect Illumination Reservoir, 64 bytes)
// =============================================================================

public struct GIReservoir
{
    public float4 pos_weight;    // xyz = secondary hit sample_pos (x_s), w = weight_sum
    public float4 normal_m;      // xyz = sample_normal (n_s), w = asfloat(M)
    public float4 radiance_w;    // xyz = outgoing indirect radiance L_o, w = W
    public float4 owner_pos_pdf; // xyz = owner primary hit pos (x_v), w = target_pdf

    public property float3 sample_pos    { get { return pos_weight.xyz; } set { pos_weight.xyz = newValue; } }
    public property float  weight_sum    { get { return pos_weight.w; }   set { pos_weight.w = newValue; } }
    public property float3 sample_normal { get { return normal_m.xyz; }   set { normal_m.xyz = newValue; } }
    public property uint   M             { get { return asuint(normal_m.w); } set { normal_m.w = asfloat(newValue); } }
    public property float3 radiance      { get { return radiance_w.xyz; } set { radiance_w.xyz = newValue; } }
    public property float  W             { get { return radiance_w.w; }   set { radiance_w.w = newValue; } }
    public property float3 owner_pos     { get { return owner_pos_pdf.xyz; } set { owner_pos_pdf.xyz = newValue; } }
    public property float  target_pdf    { get { return owner_pos_pdf.w; }   set { owner_pos_pdf.w = newValue; } }

    public static GIReservoir create_empty()
    {
        GIReservoir r;
        r.pos_weight    = float4(0.0);
        r.normal_m      = float4(0.0, 1.0, 0.0, asfloat(0u));
        r.radiance_w    = float4(0.0);
        r.owner_pos_pdf = float4(0.0);
        return r;
    }

    public bool is_valid()
    {
        return M > 0u && W > 0.0 && any(radiance > 0.0);
    }

    [mutating]
    public void finalize()
    {
        if (M == 0u || target_pdf <= 0.0 || weight_sum <= 0.0) {
            W = 0.0;
        } else {
            W = weight_sum / (target_pdf * float(M));
        }
    }
};

/**
 * @brief Computes the geometry shift Jacobian |J| when reconnecting neighbor sample x_s
 *        from old_pos (x_q) to new_pos (x_v).
 */
public float compute_gi_jacobian(float3 new_pos, float3 old_pos, float3 sample_pos, float3 sample_normal)
{
    float3 d_new = new_pos - sample_pos;
    float3 d_old = old_pos - sample_pos;

    float dist_new_sq = dot(d_new, d_new);
    float dist_old_sq = dot(d_old, d_old);
    if (dist_new_sq <= 1e-6 || dist_old_sq <= 1e-6) return 0.0;

    float3 dir_new = d_new / sqrt(dist_new_sq);
    float3 dir_old = d_old / sqrt(dist_old_sq);

    float cos_new = abs(dot(sample_normal, dir_new));
    float cos_old = abs(dot(sample_normal, dir_old));
    if (cos_old <= 1e-4) return 0.0;

    float jacobian = (cos_new / cos_old) * (dist_old_sq / dist_new_sq);
    return clamp(jacobian, 0.0, 10.0);
}

/**
 * @brief Combines a neighbor/history GI reservoir into dst using the shift Jacobian.
 */
public bool combine_gi_reservoir(inout GIReservoir dst, in GIReservoir src, float target_pdf_at_dst, float jacobian, float rand_u)
{
    if (src.M == 0u || jacobian <= 0.0) return false;

    float effective_pdf = target_pdf_at_dst * jacobian;
    float ris_weight    = effective_pdf * src.W * float(src.M);
    dst.weight_sum     += ris_weight;
    dst.M              += src.M;

    if (ris_weight > 0.0 && rand_u * dst.weight_sum < ris_weight) {
        dst.sample_pos    = src.sample_pos;
        dst.sample_normal = src.sample_normal;
        dst.radiance      = src.radiance;
        dst.target_pdf    = target_pdf_at_dst;
        return true;
    }
    return false;
}

// =============================================================================
// ReSTIR PT (Full-Path Spatiotemporal Resampling Reservoir, 80 bytes)
// =============================================================================

public static const uint RESTIR_PT_NO_RECONNECTION = 0xFFFFFFFFu;

public struct PTReservoir
{
    public float4 rc_pos_seed;   // xyz = reconnection vertex pos (x_k), w = asfloat(rng_seed)
    public float4 rc_normal_idx; // xyz = reconnection vertex normal,    w = asfloat(rc_vertex_idx)
    public float4 rc_rad_weight; // xyz = suffix/path radiance,          w = weight_sum
    public float4 prev_pos_m;    // xyz = prev vertex pos (x_{k-1}),     w = asfloat(M)
    public float4 path_meta;     // x = target_pdf, y = W, z = asfloat(path_length), w = rc_roughness

    public property float3 rc_pos        { get { return rc_pos_seed.xyz; }        set { rc_pos_seed.xyz = newValue; } }
    public property uint   rng_seed      { get { return asuint(rc_pos_seed.w); }  set { rc_pos_seed.w = asfloat(newValue); } }
    public property float3 rc_normal     { get { return rc_normal_idx.xyz; }      set { rc_normal_idx.xyz = newValue; } }
    public property uint   rc_vertex_idx { get { return asuint(rc_normal_idx.w); } set { rc_normal_idx.w = asfloat(newValue); } }
    public property float3 rc_radiance   { get { return rc_rad_weight.xyz; }      set { rc_rad_weight.xyz = newValue; } }
    public property float  weight_sum    { get { return rc_rad_weight.w; }        set { rc_rad_weight.w = newValue; } }
    public property float3 prev_pos      { get { return prev_pos_m.xyz; }         set { prev_pos_m.xyz = newValue; } }
    public property uint   M             { get { return asuint(prev_pos_m.w); }   set { prev_pos_m.w = asfloat(newValue); } }
    public property float  target_pdf    { get { return path_meta.x; }            set { path_meta.x = newValue; } }
    public property float  W             { get { return path_meta.y; }            set { path_meta.y = newValue; } }
    public property uint   path_length   { get { return asuint(path_meta.z); }    set { path_meta.z = asfloat(newValue); } }
    public property float  rc_roughness  { get { return path_meta.w; }            set { path_meta.w = newValue; } }

    public static PTReservoir create_empty()
    {
        PTReservoir r;
        r.rc_pos_seed   = float4(0.0, 0.0, 0.0, asfloat(0u));
        r.rc_normal_idx = float4(0.0, 1.0, 0.0, asfloat(RESTIR_PT_NO_RECONNECTION));
        r.rc_rad_weight = float4(0.0);
        r.prev_pos_m    = float4(0.0, 0.0, 0.0, asfloat(0u));
        r.path_meta     = float4(0.0, 0.0, asfloat(0u), 0.0);
        return r;
    }

    public bool is_valid()
    {
        return M > 0u && W > 0.0 && any(rc_radiance > 0.0);
    }

    [mutating]
    public void finalize_mis()
    {
        if (M == 0u || target_pdf <= 0.0 || weight_sum <= 0.0) {
            W = 0.0;
        } else {
            W = weight_sum / target_pdf;
        }
    }
};

/**
 * @brief Combines a shifted neighbor/history PTReservoir into dst using pairwise MIS weight.
 *        Note: `mis_weight` already incorporates M_i / (M_i + M_0), so src.W is not multiplied by src.M.
 */
public bool combine_pt_reservoir(
    inout PTReservoir dst,
    in PTReservoir    src,
    float             target_pdf_at_dst,
    float             jacobian,
    float             mis_weight,
    float3            shifted_radiance,
    float3            new_prev_pos,
    float             rand_u)
{
    if (src.M == 0u || jacobian <= 0.0 || mis_weight <= 0.0) return false;

    float effective_pdf = target_pdf_at_dst * jacobian;
    float ris_weight    = mis_weight * effective_pdf * src.W;
    dst.weight_sum     += ris_weight;
    dst.M              += src.M;

    if (ris_weight > 0.0 && rand_u * dst.weight_sum < ris_weight) {
        dst.rc_pos        = src.rc_pos;
        dst.rng_seed      = src.rng_seed;
        dst.rc_normal     = src.rc_normal;
        dst.rc_vertex_idx = src.rc_vertex_idx;
        dst.rc_radiance   = shifted_radiance;
        dst.prev_pos      = new_prev_pos;
        dst.target_pdf    = target_pdf_at_dst;
        dst.path_length   = src.path_length;
        dst.rc_roughness  = src.rc_roughness;
        return true;
    }
    return false;
}
