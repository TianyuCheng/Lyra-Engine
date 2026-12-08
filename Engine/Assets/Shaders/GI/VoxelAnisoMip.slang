import lyra;

struct AnisoMipPush
{
    uint dst_res;
    uint dir_index; // 0:+X, 1:-X, 2:+Y, 3:-Y, 4:+Z, 5:-Z
    uint _pad0;
    uint _pad1;
};

[[lyra::immediates]]
ConstantBuffer<AnisoMipPush> push;

[[lyra::binding(0, 0)]]
Texture3D<float4>   src_tex;
[[lyra::binding(1, 0)]]
RWTexture3D<float4> dst_tex;

static const int3 k_offsets[8] = {
    int3(0, 0, 0), int3(1, 0, 0), int3(0, 1, 0), int3(1, 1, 0),
    int3(0, 0, 1), int3(1, 0, 1), int3(0, 1, 1), int3(1, 1, 1)
};

float4 alpha_over(float4 front, float4 back)
{
    return float4(front.rgb + (1.0 - front.a) * back.rgb, front.a + (1.0 - front.a) * back.a);
}

[shader("compute")]
[numthreads(4, 4, 4)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= push.dst_res || tid.y >= push.dst_res || tid.z >= push.dst_res) {
        return;
    }

    int3 base = int3(tid) * 2;
    float4 v[8];
    [unroll]
    for (int i = 0; i < 8; ++i) {
        v[i] = src_tex.Load(int4(base + k_offsets[i], 0));
    }

    float4 result = float4(0.0);
    if (push.dir_index == 0u) { // +X: front x=0, back x=1
        result = 0.25 * (alpha_over(v[0], v[1]) + alpha_over(v[2], v[3]) + alpha_over(v[4], v[5]) + alpha_over(v[6], v[7]));
    } else if (push.dir_index == 1u) { // -X: front x=1, back x=0
        result = 0.25 * (alpha_over(v[1], v[0]) + alpha_over(v[3], v[2]) + alpha_over(v[5], v[4]) + alpha_over(v[7], v[6]));
    } else if (push.dir_index == 2u) { // +Y: front y=0, back y=1
        result = 0.25 * (alpha_over(v[0], v[2]) + alpha_over(v[1], v[3]) + alpha_over(v[4], v[6]) + alpha_over(v[5], v[7]));
    } else if (push.dir_index == 3u) { // -Y: front y=1, back y=0
        result = 0.25 * (alpha_over(v[2], v[0]) + alpha_over(v[3], v[1]) + alpha_over(v[6], v[4]) + alpha_over(v[7], v[5]));
    } else if (push.dir_index == 4u) { // +Z: front z=0, back z=1
        result = 0.25 * (alpha_over(v[0], v[4]) + alpha_over(v[1], v[5]) + alpha_over(v[2], v[6]) + alpha_over(v[3], v[7]));
    } else { // -Z: front z=1, back z=0
        result = 0.25 * (alpha_over(v[4], v[0]) + alpha_over(v[5], v[1]) + alpha_over(v[6], v[2]) + alpha_over(v[7], v[3]));
    }

    dst_tex[tid] = result;
}
