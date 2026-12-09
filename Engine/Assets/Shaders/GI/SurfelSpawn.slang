import lyra;
import GI.SurfelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SurfelGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>              color_tex;
[[lyra::binding(2, 0)]]
Texture2D<float>               depth_tex;
[[lyra::binding(3, 0)]]
RWStructuredBuffer<GPUSurfel>  surfels;
[[lyra::binding(4, 0)]]
RWStructuredBuffer<uint>       counters;
[[lyra::binding(5, 0)]]
StructuredBuffer<uint>         hash_table;
[[lyra::binding(6, 0)]]
StructuredBuffer<uint>         free_list;

float3 reconstruct_world_pos(int2 pix, float raw_depth)
{
    float2 uv      = (float2(pix) + 0.5) / max(params.screen_res, float2(1.0));
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    return world_h.xyz / max(abs(world_h.w), 1e-6);
}

float3 reconstruct_world_normal(int2 pix, uint2 screen_dim, float3 world_p, float raw_depth, float3 view_dir)
{
    int2 px_l = int2(max(pix.x - 1, 0), pix.y);
    int2 px_r = int2(min(uint(pix.x + 1), screen_dim.x - 1u), pix.y);
    int2 px_u = int2(pix.x, max(pix.y - 1, 0));
    int2 px_d = int2(pix.x, min(uint(pix.y + 1), screen_dim.y - 1u));

    float dl = depth_tex.Load(int3(px_l, 0));
    float dr = depth_tex.Load(int3(px_r, 0));
    float du = depth_tex.Load(int3(px_u, 0));
    float dd = depth_tex.Load(int3(px_d, 0));

    bool  use_l = abs(dl - raw_depth) < abs(dr - raw_depth);
    bool  use_u = abs(du - raw_depth) < abs(dd - raw_depth);
    int2  px_h  = use_l ? px_l : px_r;
    int2  px_v  = use_u ? px_u : px_d;
    float dh    = use_l ? dl : dr;
    float dv    = use_u ? du : dd;

    float3 ph = (dh < 0.99999 && dh > 0.0) ? reconstruct_world_pos(px_h, dh) : world_p;
    float3 pv = (dv < 0.99999 && dv > 0.0) ? reconstruct_world_pos(px_v, dv) : world_p;

    float3 dx = use_l ? (world_p - ph) : (ph - world_p);
    float3 dy = use_u ? (world_p - pv) : (pv - world_p);

    float3 n    = cross(dy, dx);
    float  len2 = dot(n, n);
    if (len2 < 1e-10) {
        return view_dir;
    }
    n *= rsqrt(len2);
    if (dot(n, view_dir) < 0.0) {
        n = -n;
    }
    return n;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    uint  tile_size  = 8u;
    uint2 tile_base  = tid.xy * tile_size;
    if (tile_base.x >= screen_dim.x || tile_base.y >= screen_dim.y) {
        return;
    }

    uint   seed   = (tid.x * 1973u + tid.y * 9277u + params.frame_index * 26699u) | 1u;
    float2 jitter = surfel_oct_rand(seed);
    int2   pix    = int2(min(tile_base + uint2(jitter * float(tile_size)), screen_dim - 1u));

    float raw_depth = depth_tex.Load(int3(pix, 0));
    if (raw_depth >= 0.99999 || raw_depth <= 0.0) {
        return;
    }

    float3 world_p  = reconstruct_world_pos(pix, raw_depth);
    float3 view_dir = normalize(params.camera_pos_max_dist.xyz - world_p);
    float3 normal   = reconstruct_world_normal(pix, screen_dim, world_p, raw_depth, view_dir);

    // Check 3x3x3 neighboring hash cells for existing surfel coverage
    int3  center_cell = world_to_surfel_cell(world_p, params.cell_size);
    float coverage    = 0.0;

    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                uint h = surfel_hash_cell(center_cell + int3(dx, dy, dz));
                for (uint slot = 0u; slot < SURFEL_BUCKET_SLOTS; ++slot) {
                    uint sid = hash_table[h * SURFEL_BUCKET_SLOTS + slot];
                    if (sid == SURFEL_INVALID_ID) {
                        break;
                    }
                    GPUSurfel s = surfels[sid];
                    float3 diff = world_p - s.pos_radius.xyz;
                    float  dist = length(diff);
                    if (dist < s.pos_radius.w && dot(normal, s.normal_frame.xyz) > 0.7) {
                        coverage += 1.0 - (dist / max(s.pos_radius.w, 1e-4));
                    }
                }
            }
        }
    }

    if (coverage >= 0.35) {
        return;
    }

    uint new_id = SURFEL_INVALID_ID;
    while (true) {
        uint cur_free = counters[1];
        if (cur_free == 0u) {
            break;
        }
        uint orig_free;
        InterlockedCompareExchange(counters[1], cur_free, cur_free - 1u, orig_free);
        if (orig_free == cur_free) {
            new_id = free_list[cur_free - 1u];
            break;
        }
    }

    if (new_id == SURFEL_INVALID_ID) {
        InterlockedAdd(counters[0], 1u, new_id);
        if (new_id >= params.max_surfels) {
            return;
        }
    }

    float3 surface_rad = clamp(color_tex.Load(int3(pix, 0)).rgb, float3(0.0), float3(64.0));

    GPUSurfel out_s;
    out_s.pos_radius       = float4(world_p, params.surfel_radius);
    out_s.normal_frame     = float4(normal, asfloat(params.frame_index));
    out_s.irradiance_count = float4(0.0, 0.0, 0.0, 0.0);
    out_s.albedo_valid     = float4(surface_rad, 1.0);
    surfels[new_id]        = out_s;
}
