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
    public int    light_id;    // >= 0: emissive triangle index, -1: directional sun, -2: invalid / emissive surface
    public float2 light_uv;    // barycentric (u, v) on triangle or sun disk random sample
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
