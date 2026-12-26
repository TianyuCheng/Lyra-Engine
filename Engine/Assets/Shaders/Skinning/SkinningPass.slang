import lyra;
import Common.Skinning;

static const uint OMITTED = 0xFFFFFFFFu;

struct SkinningParams
{
    uint vertex_count;
    uint src_pos_offset;
    uint src_norm_offset;
    uint src_tangent_offset;
    uint src_joints0_offset;
    uint src_weights0_offset;
    uint src_joints1_offset;
    uint src_weights1_offset;
    uint dst_pos_offset;
    uint dst_norm_offset;
    uint dst_tangent_offset;
    uint tangent_components;
    uint bone_count;
    uint pad[3];
};

[[lyra::immediates]]
ConstantBuffer<SkinningParams> params;

[[lyra::binding(0, 0)]]
ByteAddressBuffer src_vertex_buffer;

[[lyra::binding(1, 0)]]
StructuredBuffer<float4> bone_data;

[[lyra::binding(2, 0)]]
RWByteAddressBuffer dst_vertex_buffer;

uint4 load_joints_u16x4(uint base_offset, uint vertex_idx)
{
    uint2 packed = src_vertex_buffer.Load2(base_offset + vertex_idx * 8u);
    return uint4(
        packed.x & 0xFFFFu,
        (packed.x >> 16u) & 0xFFFFu,
        packed.y & 0xFFFFu,
        (packed.y >> 16u) & 0xFFFFu);
}

float4x4 load_bone_matrix(uint bone_idx)
{
    uint     base = bone_idx * 4u;
    float4   c0   = bone_data[base + 0u];
    float4   c1   = bone_data[base + 1u];
    float4   c2   = bone_data[base + 2u];
    float4   c3   = bone_data[base + 3u];
    // GLM stores column-major matrices: transpose columns into Slang row-major float4x4
    return transpose(float4x4(c0, c1, c2, c3));
}

DualQuat load_bone_dq(uint bone_idx)
{
    uint     base = bone_idx * 2u;
    DualQuat dq;
    dq.real = bone_data[base + 0u];
    dq.dual = bone_data[base + 1u];
    return dq;
}

void load_vertex_inputs(uint vid, out float3 pos, out float3 norm, out float3 tang, out float tang_w)
{
    pos = asfloat(src_vertex_buffer.Load3(params.src_pos_offset + vid * 12u));

    norm = float3(0.0, 1.0, 0.0);
    if (params.src_norm_offset != OMITTED) {
        norm = asfloat(src_vertex_buffer.Load3(params.src_norm_offset + vid * 12u));
    }

    tang   = float3(1.0, 0.0, 0.0);
    tang_w = 1.0;
    if (params.src_tangent_offset != OMITTED) {
        if (params.tangent_components == 4u) {
            float4 t4 = asfloat(src_vertex_buffer.Load4(params.src_tangent_offset + vid * 16u));
            tang      = t4.xyz;
            tang_w    = t4.w;
        } else {
            tang = asfloat(src_vertex_buffer.Load3(params.src_tangent_offset + vid * 12u));
        }
    }
}

void store_vertex_outputs(uint vid, SkinnedVertex out_v, float tang_w)
{
    dst_vertex_buffer.Store3(params.dst_pos_offset + vid * 12u, asuint(out_v.position));

    if (params.dst_norm_offset != OMITTED) {
        dst_vertex_buffer.Store3(params.dst_norm_offset + vid * 12u, asuint(out_v.normal));
    }

    if (params.dst_tangent_offset != OMITTED) {
        if (params.tangent_components == 4u) {
            dst_vertex_buffer.Store4(params.dst_tangent_offset + vid * 16u, asuint(float4(out_v.tangent, tang_w)));
        } else {
            dst_vertex_buffer.Store3(params.dst_tangent_offset + vid * 12u, asuint(out_v.tangent));
        }
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csmain_lbs(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    uint vid = dispatch_thread_id.x;
    if (vid >= params.vertex_count) return;

    float3 pos, norm, tang;
    float  tang_w;
    load_vertex_inputs(vid, pos, norm, tang, tang_w);

    uint4  j0 = min(load_joints_u16x4(params.src_joints0_offset, vid), uint4(params.bone_count - 1u));
    float4 w0 = asfloat(src_vertex_buffer.Load4(params.src_weights0_offset + vid * 16u));

    float4x4 skin_matrix;
    if (params.src_joints1_offset != OMITTED && params.src_weights1_offset != OMITTED) {
        uint4  j1 = min(load_joints_u16x4(params.src_joints1_offset, vid), uint4(params.bone_count - 1u));
        float4 w1 = asfloat(src_vertex_buffer.Load4(params.src_weights1_offset + vid * 16u));
        normalize_weights_8(w0, w1);
        skin_matrix =
            load_bone_matrix(j0.x) * w0.x + load_bone_matrix(j0.y) * w0.y +
            load_bone_matrix(j0.z) * w0.z + load_bone_matrix(j0.w) * w0.w +
            load_bone_matrix(j1.x) * w1.x + load_bone_matrix(j1.y) * w1.y +
            load_bone_matrix(j1.z) * w1.z + load_bone_matrix(j1.w) * w1.w;
    } else {
        w0 = normalize_weights_4(w0);
        skin_matrix =
            load_bone_matrix(j0.x) * w0.x + load_bone_matrix(j0.y) * w0.y +
            load_bone_matrix(j0.z) * w0.z + load_bone_matrix(j0.w) * w0.w;
    }

    SkinnedVertex out_v;
    out_v.position = mul(skin_matrix, float4(pos, 1.0)).xyz;
    out_v.normal   = normalize(mul((float3x3)skin_matrix, norm));
    out_v.tangent  = normalize(mul((float3x3)skin_matrix, tang));
    store_vertex_outputs(vid, out_v, tang_w);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csmain_dqs(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    uint vid = dispatch_thread_id.x;
    if (vid >= params.vertex_count) return;

    float3 pos, norm, tang;
    float  tang_w;
    load_vertex_inputs(vid, pos, norm, tang, tang_w);

    uint4  j0 = min(load_joints_u16x4(params.src_joints0_offset, vid), uint4(params.bone_count - 1u));
    float4 w0 = asfloat(src_vertex_buffer.Load4(params.src_weights0_offset + vid * 16u));

    DualQuat blended;
    if (params.src_joints1_offset != OMITTED && params.src_weights1_offset != OMITTED) {
        uint4  j1 = min(load_joints_u16x4(params.src_joints1_offset, vid), uint4(params.bone_count - 1u));
        float4 w1 = asfloat(src_vertex_buffer.Load4(params.src_weights1_offset + vid * 16u));
        normalize_weights_8(w0, w1);

        DualQuat dq0 = load_bone_dq(j0.x);
        DualQuat dq1 = load_bone_dq(j0.y);
        DualQuat dq2 = load_bone_dq(j0.z);
        DualQuat dq3 = load_bone_dq(j0.w);
        DualQuat dq4 = load_bone_dq(j1.x);
        DualQuat dq5 = load_bone_dq(j1.y);
        DualQuat dq6 = load_bone_dq(j1.z);
        DualQuat dq7 = load_bone_dq(j1.w);

        if (dot(dq0.real, dq1.real) < 0.0) dq1 = dq1.negate();
        if (dot(dq0.real, dq2.real) < 0.0) dq2 = dq2.negate();
        if (dot(dq0.real, dq3.real) < 0.0) dq3 = dq3.negate();
        if (dot(dq0.real, dq4.real) < 0.0) dq4 = dq4.negate();
        if (dot(dq0.real, dq5.real) < 0.0) dq5 = dq5.negate();
        if (dot(dq0.real, dq6.real) < 0.0) dq6 = dq6.negate();
        if (dot(dq0.real, dq7.real) < 0.0) dq7 = dq7.negate();

        blended.real =
            dq0.real * w0.x + dq1.real * w0.y + dq2.real * w0.z + dq3.real * w0.w +
            dq4.real * w1.x + dq5.real * w1.y + dq6.real * w1.z + dq7.real * w1.w;
        blended.dual =
            dq0.dual * w0.x + dq1.dual * w0.y + dq2.dual * w0.z + dq3.dual * w0.w +
            dq4.dual * w1.x + dq5.dual * w1.y + dq6.dual * w1.z + dq7.dual * w1.w;

        float len = length(blended.real);
        if (len > 1e-6) {
            float inv_len = 1.0 / len;
            blended.real *= inv_len;
            blended.dual *= inv_len;
        }
    } else {
        w0      = normalize_weights_4(w0);
        blended = blend_dual_quats_4(
            load_bone_dq(j0.x), load_bone_dq(j0.y),
            load_bone_dq(j0.z), load_bone_dq(j0.w), w0);
    }

    SkinnedVertex out_v;
    out_v.position = blended.transform_point(pos);
    out_v.normal   = normalize(blended.transform_vector(norm));
    out_v.tangent  = normalize(blended.transform_vector(tang));
    store_vertex_outputs(vid, out_v, tang_w);
}
