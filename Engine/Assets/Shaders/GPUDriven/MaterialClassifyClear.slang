module MaterialClassifyClear;

public struct MaterialClassifyClearParams
{
    public uint num_buckets;
    public uint pad0;
    public uint pad1;
    public uint pad2;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<MaterialClassifyClearParams> params;

[[lyra::binding(1, 0)]]
RWStructuredBuffer<uint> dispatch_args;

[shader("compute")]
[numthreads(32, 1, 1)]
public void cs_clear_buckets(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x < params.num_buckets) {
        uint base_idx                = tid.x * 3u;
        dispatch_args[base_idx + 0u] = 0u;
        dispatch_args[base_idx + 1u] = 1u;
        dispatch_args[base_idx + 2u] = 1u;
    }
}
