module RadianceCache;

import Common.Noise;

// World-Space Radiance Cache (Spatial Hash Grid with Distance-Based LOD).
// Stores and queries multi-bounce outgoing radiance at quantized world-space (position, normal, lod) cells.

public struct RadianceCacheCell
{
    public uint   key_hash;     // 0 = empty, non-zero = checksum
    public uint   sample_count; // accumulated effective sample count
    public uint   last_frame;   // frame index of last update
    public uint   pad0;
    public float3 radiance;     // cached outgoing radiance
    public float  pad1;
};

public struct RadianceCacheAccum
{
    public uint key_hash;
    public uint r_fixed;
    public uint g_fixed;
    public uint b_fixed;
    public uint count;
    public uint pad0;
    public uint pad1;
    public uint pad2;
};

static const uint  RADIANCE_CACHE_PROBE_STEPS = 8u;
static const float RADIANCE_CACHE_FIXED_SCALE = 1024.0;
static const float RADIANCE_CACHE_MAX_VALUE   = 64.0;

uint hash_combine(uint h, uint k)
{
    return pcg_hash(h ^ (k * 0x9e3779b9u));
}

public void radiance_cache_hash(
    float3   world_pos,
    float3   normal,
    float3   camera_pos,
    float    base_cell_size,
    uint     capacity,
    out uint out_checksum,
    out uint out_slot_base)
{
    float safe_cell = max(base_cell_size, 0.01);
    float dist      = length(world_pos - camera_pos);
    uint  lod       = uint(clamp(floor(log2(max(dist / (safe_cell * 16.0), 1.0))), 0.0, 6.0));
    float cell_size = safe_cell * exp2(float(lod));

    int3 qpos  = int3(floor(world_pos / cell_size + 0.0001));
    int3 qnorm = int3(round(clamp(normal, float3(-1.0), float3(1.0)) * 2.0));

    uint h0 = 0x12345678u;
    h0      = hash_combine(h0, asuint(qpos.x));
    h0      = hash_combine(h0, asuint(qpos.y));
    h0      = hash_combine(h0, asuint(qpos.z));
    h0      = hash_combine(h0, asuint(qnorm.x + 4));
    h0      = hash_combine(h0, asuint(qnorm.y + 4));
    h0      = hash_combine(h0, asuint(qnorm.z + 4));
    h0      = hash_combine(h0, lod);

    uint h1 = 0x87654321u;
    h1      = hash_combine(h1, asuint(qpos.z));
    h1      = hash_combine(h1, asuint(qpos.x));
    h1      = hash_combine(h1, asuint(qpos.y));
    h1      = hash_combine(h1, asuint((qnorm.x + 4) * 25u + (qnorm.y + 4) * 5u + (qnorm.z + 4)));
    h1      = hash_combine(h1, lod + 17u);

    out_slot_base = h0 % max(capacity, 1u);
    out_checksum  = max(h1, 1u);
}

public bool radiance_cache_lookup(
    StructuredBuffer<RadianceCacheCell> cells,
    uint                                capacity,
    float3                              world_pos,
    float3                              normal,
    float3                              camera_pos,
    float                               base_cell_size,
    uint                                min_samples,
    out float3                          out_radiance)
{
    out_radiance = float3(0.0);
    if (capacity == 0u) return false;

    uint checksum  = 0u;
    uint slot_base = 0u;
    radiance_cache_hash(world_pos, normal, camera_pos, base_cell_size, capacity, checksum, slot_base);

    for (uint probe = 0u; probe < RADIANCE_CACHE_PROBE_STEPS; ++probe) {
        uint              slot = (slot_base + probe) % capacity;
        RadianceCacheCell cell = cells[slot];
        if (cell.key_hash == checksum) {
            if (cell.sample_count >= min_samples) {
                out_radiance = cell.radiance;
                return true;
            }
            return false;
        }
        if (cell.key_hash == 0u) {
            return false;
        }
    }
    return false;
}

public void radiance_cache_insert(
    StructuredBuffer<RadianceCacheCell>    cells,
    RWStructuredBuffer<RadianceCacheAccum> accum,
    uint                                   capacity,
    float3                                 world_pos,
    float3                                 normal,
    float3                                 camera_pos,
    float                                  base_cell_size,
    float3                                 radiance)
{
    if (capacity == 0u) return;

    float3 clamped = clamp(radiance, float3(0.0), float3(RADIANCE_CACHE_MAX_VALUE));
    if (any(isnan(clamped)) || any(isinf(clamped))) return;

    uint checksum  = 0u;
    uint slot_base = 0u;
    radiance_cache_hash(world_pos, normal, camera_pos, base_cell_size, capacity, checksum, slot_base);

    uint3 q = uint3(clamped * RADIANCE_CACHE_FIXED_SCALE + 0.5);

    for (uint probe = 0u; probe < RADIANCE_CACHE_PROBE_STEPS; ++probe) {
        uint slot          = (slot_base + probe) % capacity;
        uint existing_hash = cells[slot].key_hash;
        if (existing_hash != 0u && existing_hash != checksum) {
            continue;
        }
        uint prev = 0u;
        for (uint attempt = 0u; attempt < 16u; ++attempt) {
            InterlockedCompareExchange(accum[slot].key_hash, 0u, checksum, prev);
            if (prev != 0u) break;
        }
        if (prev == checksum) {
            InterlockedAdd(accum[slot].r_fixed, q.x);
            InterlockedAdd(accum[slot].g_fixed, q.y);
            InterlockedAdd(accum[slot].b_fixed, q.z);
            InterlockedAdd(accum[slot].count, 1u);
            return;
        }
    }
}
