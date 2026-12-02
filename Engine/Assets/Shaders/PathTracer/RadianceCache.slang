import lyra;
import Common.RadianceCache;

// World-Space Radiance Cache Resolve & Eviction Compute Shader

struct RadianceCachePushConstants
{
    uint  capacity;
    uint  frame_index;
    uint  max_samples;
    uint  max_age;
    float cell_size;
    uint  clear_only;
    uint  reserved0;
    uint  reserved1;
};

[[lyra::immediates]]
ConstantBuffer<RadianceCachePushConstants> push;

[[lyra::binding(0, 0)]]
RWStructuredBuffer<RadianceCacheCell> cache_cells;

[[lyra::binding(1, 0)]]
RWStructuredBuffer<RadianceCacheAccum> cache_accum;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_radiance_cache_resolve(uint3 dispatch_thread_id: SV_DispatchThreadID)
{
    uint idx = dispatch_thread_id.x;
    if (idx >= push.capacity) return;

    if (push.clear_only != 0u) {
        RadianceCacheCell empty_cell;
        empty_cell.key_hash     = 0u;
        empty_cell.sample_count = 0u;
        empty_cell.last_frame   = 0u;
        empty_cell.pad0         = 0u;
        empty_cell.radiance     = float3(0.0);
        empty_cell.pad1         = 0.0;
        cache_cells[idx]        = empty_cell;

        RadianceCacheAccum empty_accum;
        empty_accum.key_hash = 0u;
        empty_accum.r_fixed  = 0u;
        empty_accum.g_fixed  = 0u;
        empty_accum.b_fixed  = 0u;
        empty_accum.count    = 0u;
        empty_accum.pad0     = 0u;
        empty_accum.pad1     = 0u;
        empty_accum.pad2     = 0u;
        cache_accum[idx]     = empty_accum;
        return;
    }

    RadianceCacheAccum accum = cache_accum[idx];
    RadianceCacheCell  cell  = cache_cells[idx];

    if (accum.count > 0u && accum.key_hash != 0u) {
        float3 new_rad = float3(accum.r_fixed, accum.g_fixed, accum.b_fixed) / (1024.0 * float(accum.count));
        if (cell.key_hash == accum.key_hash) {
            uint  total_count = min(cell.sample_count + accum.count, max(push.max_samples, 1u));
            float alpha       = float(accum.count) / float(total_count);
            cell.radiance     = lerp(cell.radiance, new_rad, alpha);
            cell.sample_count = total_count;
            cell.last_frame   = push.frame_index;
        } else if (cell.key_hash == 0u || (push.frame_index - cell.last_frame) > push.max_age) {
            cell.key_hash     = accum.key_hash;
            cell.radiance     = new_rad;
            cell.sample_count = min(accum.count, max(push.max_samples, 1u));
            cell.last_frame   = push.frame_index;
        }
    } else if (cell.key_hash != 0u && (push.frame_index - cell.last_frame) > push.max_age) {
        cell.key_hash     = 0u;
        cell.sample_count = 0u;
        cell.last_frame   = 0u;
        cell.radiance     = float3(0.0);
    }

    cache_cells[idx] = cell;

    // Reset accumulation slot for next frame
    RadianceCacheAccum zero_accum;
    zero_accum.key_hash = 0u;
    zero_accum.r_fixed  = 0u;
    zero_accum.g_fixed  = 0u;
    zero_accum.b_fixed  = 0u;
    zero_accum.count    = 0u;
    zero_accum.pad0     = 0u;
    zero_accum.pad1     = 0u;
    zero_accum.pad2     = 0u;
    cache_accum[idx]    = zero_accum;
}
