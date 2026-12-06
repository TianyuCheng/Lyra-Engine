import lyra;

struct TAAParams
{
    float2 inv_screen_size;
    uint   screen_width;
    uint   screen_height;
    float  blend_factor;
    float  variance_gamma;
    uint   history_valid;
    float  padding;
};

[[lyra::immediates]]
ConstantBuffer<TAAParams> params;

[[lyra::binding(0, 0)]]
Texture2D<float4> current_color;

[[lyra::binding(1, 0)]]
Texture2D<float4> history_color;

[[lyra::binding(2, 0)]]
Texture2D<float2> motion_vectors;

[[lyra::binding(3, 0)]]
Texture2D<float> depth_buffer;

[[lyra::binding(4, 0)]]
SamplerState linear_sampler;

[[lyra::binding(5, 0)]]
RWTexture2D<float4> output_color;

float3 rgb_to_ycocg(float3 rgb)
{
    float co = rgb.r - rgb.b;
    float t  = rgb.b + co * 0.5;
    float cg = rgb.g - t;
    float y  = t + cg * 0.5;
    return float3(y, co, cg);
}

float3 ycocg_to_rgb(float3 ycocg)
{
    float t = ycocg.x - ycocg.z * 0.5;
    float g = ycocg.z + t;
    float b = t - ycocg.y * 0.5;
    float r = b + ycocg.y;
    return float3(r, g, b);
}

float3 clip_aabb(float3 aabb_min, float3 aabb_max, float3 avg, float3 history)
{
    float3 p_clip = 0.5 * (aabb_max + aabb_min);
    float3 e_clip = 0.5 * (aabb_max - aabb_min) + 1e-6;
    float3 v_clip = history - p_clip;
    float3 v_unit = v_clip / e_clip;
    float3 a_unit = abs(v_unit);
    float  ma     = max(a_unit.x, max(a_unit.y, a_unit.z));
    if (ma > 1.0) {
        return p_clip + v_clip / ma;
    }
    return history;
}

float3 sample_history_catmull_rom(float2 uv, float2 tex_size, float2 inv_tex_size)
{
    float2 position   = uv * tex_size;
    float2 center_pos = floor(position - 0.5) + 0.5;
    float2 f          = position - center_pos;
    float2 f2         = f * f;
    float2 f3         = f2 * f;

    float2 w0 = f2 - 0.5 * (f3 + f);
    float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    float2 w3 = 0.5 * (f3 - f2);
    float2 w2 = 1.0 - w0 - w1 - w3;

    float2 w12  = w1 + w2;
    float2 tc0  = (center_pos - 1.0) * inv_tex_size;
    float2 tc3  = (center_pos + 2.0) * inv_tex_size;
    float2 tc12 = (center_pos + (w2 / max(w12, float2(1e-5)))) * inv_tex_size;

    float3 result = float3(0.0);
    float  total  = 0.0;

    float4 s0 = history_color.SampleLevel(linear_sampler, float2(tc12.x, tc0.y), 0.0);
    float  k0 = w12.x * w0.y;
    result += s0.rgb * k0;
    total  += k0;

    float4 s1 = history_color.SampleLevel(linear_sampler, float2(tc0.x, tc12.y), 0.0);
    float  k1 = w0.x * w12.y;
    result += s1.rgb * k1;
    total  += k1;

    float4 s2 = history_color.SampleLevel(linear_sampler, float2(tc12.x, tc12.y), 0.0);
    float  k2 = w12.x * w12.y;
    result += s2.rgb * k2;
    total  += k2;

    float4 s3 = history_color.SampleLevel(linear_sampler, float2(tc3.x, tc12.y), 0.0);
    float  k3 = w3.x * w12.y;
    result += s3.rgb * k3;
    total  += k3;

    float4 s4 = history_color.SampleLevel(linear_sampler, float2(tc12.x, tc3.y), 0.0);
    float  k4 = w12.x * w3.y;
    result += s4.rgb * k4;
    total  += k4;

    return max(result / max(total, 1e-5), float3(0.0));
}

float karis_weight(float3 rgb)
{
    float luma = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    return rcp(1.0 + max(luma, 0.0));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= params.screen_width || tid.y >= params.screen_height) {
        return;
    }

    int2   pixel    = int2(tid.xy);
    int2   max_px   = int2(int(params.screen_width) - 1, int(params.screen_height) - 1);
    float4 curr_raw = current_color.Load(int3(pixel, 0));

    if (params.history_valid == 0u) {
        output_color[pixel] = curr_raw;
        return;
    }

    // 1. 3x3 neighborhood YCoCg variance + closest-depth velocity dilation
    float3 m1          = float3(0.0);
    float3 m2          = float3(0.0);
    float  min_depth   = 1.0;
    int2   closest_px  = pixel;

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            int2   sample_px = clamp(pixel + int2(dx, dy), int2(0, 0), max_px);
            float3 c_ycocg   = rgb_to_ycocg(max(current_color.Load(int3(sample_px, 0)).rgb, float3(0.0)));
            m1 += c_ycocg;
            m2 += c_ycocg * c_ycocg;

            float d = depth_buffer.Load(int3(sample_px, 0));
            if (d < min_depth) {
                min_depth  = d;
                closest_px = sample_px;
            }
        }
    }

    float3 mu        = m1 / 9.0;
    float3 sigma     = sqrt(max(m2 / 9.0 - mu * mu, float3(0.0)));
    float3 aabb_min  = mu - params.variance_gamma * sigma;
    float3 aabb_max  = mu + params.variance_gamma * sigma;

    float2 velocity  = motion_vectors.Load(int3(closest_px, 0));
    float2 tex_size  = float2(float(params.screen_width), float(params.screen_height));
    float2 uv        = (float2(pixel) + 0.5) * params.inv_screen_size;
    float2 prev_uv   = uv - velocity;

    if (prev_uv.x < 0.0 || prev_uv.x > 1.0 || prev_uv.y < 0.0 || prev_uv.y > 1.0) {
        output_color[pixel] = curr_raw;
        return;
    }

    // 2. Catmull-Rom history sample + YCoCg variance clipping
    float3 hist_rgb    = sample_history_catmull_rom(prev_uv, tex_size, params.inv_screen_size);
    float3 hist_ycocg  = clip_aabb(aabb_min, aabb_max, mu, rgb_to_ycocg(hist_rgb));
    float3 clipped_rgb = max(ycocg_to_rgb(hist_ycocg), float3(0.0));

    // 3. Karis luminance-weighted temporal blend
    float  speed_px    = length(velocity * tex_size);
    float  alpha       = clamp(lerp(params.blend_factor, max(params.blend_factor, 0.25), saturate(speed_px * 0.08)), 0.01, 1.0);
    float3 curr_rgb    = max(curr_raw.rgb, float3(0.0));
    float  w_curr      = alpha * karis_weight(curr_rgb);
    float  w_hist      = (1.0 - alpha) * karis_weight(clipped_rgb);
    float3 resolved    = (curr_rgb * w_curr + clipped_rgb * w_hist) / max(w_curr + w_hist, 1e-5);

    output_color[pixel] = float4(resolved, curr_raw.a);
}
