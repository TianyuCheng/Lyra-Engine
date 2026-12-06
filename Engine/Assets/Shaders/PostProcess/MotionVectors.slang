import lyra;

struct CameraMotionParams
{
    float4x4 unjittered_inv_view_proj;
    float4x4 prev_view_proj;
    uint     width;
    uint     height;
    uint     pad0;
    uint     pad1;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<CameraMotionParams> cam_params;

[[lyra::binding(1, 0)]]
Texture2D<float> depth_buffer;

[[lyra::binding(2, 0)]]
RWTexture2D<float2> out_motion_vectors;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_camera_motion(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= cam_params.width || tid.y >= cam_params.height) {
        return;
    }

    int2   pixel       = int2(tid.xy);
    float2 screen_size = float2(float(cam_params.width), float(cam_params.height));
    float2 curr_uv     = (float2(pixel) + 0.5) / screen_size;
    float  depth       = depth_buffer.Load(int3(pixel, 0));

    float2 ndc       = float2(curr_uv.x * 2.0 - 1.0, 1.0 - curr_uv.y * 2.0);
    float4 world_h   = mul(float4(ndc, depth, 1.0), cam_params.unjittered_inv_view_proj);
    float3 world_pos = world_h.xyz / max(abs(world_h.w), 1e-6);

    float4 prev_clip = mul(float4(world_pos, 1.0), cam_params.prev_view_proj);
    float2 prev_ndc  = prev_clip.xy / max(abs(prev_clip.w), 1e-6);
    float2 prev_uv   = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);

    out_motion_vectors[pixel] = curr_uv - prev_uv;
}

struct ObjectMotionParams
{
    float4x4 model;
    float4x4 prev_model;
    float4x4 view_proj;
    float4x4 unjittered_view_proj;
    float4x4 prev_view_proj;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<ObjectMotionParams> obj_params;

struct VSInput
{
    [[lyra::location(0)]] float3 position : POSITION;
};

struct VSOutput
{
    float4 position  : SV_Position;
    float4 curr_clip : TEXCOORD0;
    float4 prev_clip : TEXCOORD1;
};

[shader("vertex")]
VSOutput vs_object_motion(VSInput input)
{
    VSOutput output;
    float4   curr_world = mul(float4(input.position, 1.0), obj_params.model);
    float4   prev_world = mul(float4(input.position, 1.0), obj_params.prev_model);
    output.position     = mul(curr_world, obj_params.view_proj);
    output.curr_clip    = mul(curr_world, obj_params.unjittered_view_proj);
    output.prev_clip    = mul(prev_world, obj_params.prev_view_proj);
    return output;
}

[shader("fragment")]
float2 fs_object_motion(VSOutput input) : SV_Target0
{
    float2 curr_ndc = input.curr_clip.xy / max(abs(input.curr_clip.w), 1e-6);
    float2 prev_ndc = input.prev_clip.xy / max(abs(input.prev_clip.w), 1e-6);
    float2 curr_uv  = float2(curr_ndc.x * 0.5 + 0.5, 0.5 - curr_ndc.y * 0.5);
    float2 prev_uv  = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    return curr_uv - prev_uv;
}
