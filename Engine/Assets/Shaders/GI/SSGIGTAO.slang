import lyra;
import Common.Constants;
import Common.Packing;
import Common.ScreenSpace;
import GI.SSGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SSGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>          in_color;
[[lyra::binding(2, 0)]]
Texture2D<float>           depth_tex;
[[lyra::binding(3, 0)]]
Texture2D<float4>          normal_tex;
[[lyra::binding(4, 0)]]
SamplerState               linear_sampler;
[[lyra::binding(5, 0)]]
SamplerState               point_sampler;
[[lyra::binding(6, 0)]]
RWTexture2D<float4>        rw_raw_ssgi;

static float gtao_arc_half(float h, float n_proj)
{
    return 0.25 * (-cos(2.0 * h - n_proj) + cos(n_proj) + 2.0 * h * sin(n_proj));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    int2  pix       = int2(tid.xy);
    float raw_depth = depth_tex.Load(int3(pix, 0));
    if (raw_depth >= 0.99999 || raw_depth <= 0.0) {
        rw_raw_ssgi[tid.xy] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float2 uv          = (float2(pix) + 0.5) * params.inv_screen_res;
    float3 world_pos   = ssgi_reconstruct_world_pos(pix, raw_depth, params);
    float3 view_pos    = mul(float4(world_pos, 1.0), params.view_matrix).xyz;
    float3 cam_pos_ws  = ssgi_camera_world_pos(params.view_matrix);
    float3 view_dir_ws = normalize(cam_pos_ws - world_pos);

    float3 world_normal = view_dir_ws;
    if (params.has_normal_tex != 0u) {
        float2 oct_n  = normal_tex.Load(int3(pix, 0)).rg;
        float3 gbuf_n = oct_decode(oct_n);
        if (dot(gbuf_n, gbuf_n) > 1e-4) {
            world_normal = normalize(gbuf_n);
        } else {
            world_normal = ssgi_reconstruct_world_normal(pix, screen_dim, depth_tex, world_pos, raw_depth, view_dir_ws, params);
        }
    } else {
        world_normal = ssgi_reconstruct_world_normal(pix, screen_dim, depth_tex, world_pos, raw_depth, view_dir_ws, params);
    }

    float3 n_vs = normalize(mul(float4(world_normal, 0.0), params.view_matrix).xyz);
    float3 v_vs = normalize(-view_pos);

    // Project world-space search radius to screen pixels
    float view_dist     = max(abs(view_pos.z), 0.1);
    float max_px        = min(params.screen_res.x, params.screen_res.y) * 0.45;
    float radius_pixels = clamp(params.radius * params.proj_scale.y * 0.5 * params.screen_res.y / view_dist, 8.0, max_px);
    float ao_radius     = min(params.radius, 1.25);

    uint pix_seed  = uint(pix.x) * 1973u + uint(pix.y) * 9277u + params.frame_index * 26699u;
    float noise_phi = ssgi_ign(pix, params.frame_index);

    float  ao_sum = 0.0;
    float3 gi_sum = float3(0.0);
    uint   dirs   = max(params.num_directions, 1u);
    uint   steps  = max(params.num_steps, 1u);

    for (uint d = 0u; d < dirs; ++d) {
        float  phi       = (float(d) + noise_phi) * (PI / float(dirs));
        float2 omega     = float2(cos(phi), sin(phi));
        float3 slice_dir = float3(omega.x, -omega.y, 0.0);

        // Slice plane normal and projected surface normal
        float3 ortho_dir  = slice_dir - dot(slice_dir, v_vs) * v_vs;
        float3 axis_vs    = normalize(cross(slice_dir, v_vs));
        float3 proj_n     = n_vs - axis_vs * dot(n_vs, axis_vs);
        float  proj_n_len = length(proj_n);

        float cos_n  = clamp(dot(proj_n, v_vs) / max(proj_n_len, 1e-4), -1.0, 1.0);
        float sgn_n  = sign(dot(ortho_dir, proj_n));
        float n_proj = sgn_n * acos(cos_n);

        // Horizon angles initialized to the tangent plane on each side
        float h_min   = n_proj - PI * 0.5;
        float h_max   = n_proj + PI * 0.5;
        float ao_h[2] = { h_max, h_min }; // [0]: +omega (h2 >= 0), [1]: -omega (h1 <= 0)
        float gi_h[2] = { h_max, h_min };

        for (int side = 0; side < 2; ++side) {
            float dir_sign  = (side == 0) ? 1.0 : -1.0;
            uint  side_seed = pix_seed ^ (d * 374761393u + uint(side) * 668265263u);

            for (uint s = 0u; s < steps; ++s) {
                float  step_jitt = ssgi_hash(side_seed + s * 1274126177u);
                float  t_norm    = (float(s) + step_jitt) / float(steps);
                float  step_px   = max(1.5, pow(t_norm, 1.5) * radius_pixels);
                float2 sample_uv = uv + omega * (dir_sign * step_px) * params.inv_screen_res;

                if (any(sample_uv <= 0.001) || any(sample_uv >= 0.999)) {
                    break;
                }

                // Point-sample depth to avoid phantom interpolated depths across silhouettes
                float s_depth = depth_tex.SampleLevel(point_sampler, sample_uv, 0.0);
                if (s_depth >= 0.99999 || s_depth <= 0.0) {
                    continue;
                }

                float3 s_world = ssgi_reconstruct_world_pos_uv(sample_uv, s_depth, params);
                float3 s_view  = mul(float4(s_world, 1.0), params.view_matrix).xyz;
                float3 delta   = s_view - view_pos;
                float  dist2   = dot(delta, delta);
                if (dist2 < 1e-4) {
                    continue;
                }
                float dist = sqrt(dist2);
                if (dist > params.radius) {
                    continue;
                }

                float3 dir_vs = delta / dist;
                float  n_dot_l = dot(n_vs, dir_vs);
                if (n_dot_l <= 0.02) {
                    continue;
                }

                float cos_h = clamp(dot(dir_vs, v_vs), -1.0, 1.0);
                float h_cand = (side == 0)
                                   ? clamp( acos(cos_h), max(0.0, h_min), h_max)
                                   : clamp(-acos(cos_h), h_min, min(0.0, h_max));

                // Smooth distance falloff for full-radius GI
                float norm_d_gi = dist / max(params.radius, 1e-4);
                float gi_fall   = saturate(1.0 - norm_d_gi * norm_d_gi);

                // Horizon-Based Indirect Lighting (HBIL): exact cosine-weighted arc delta
                bool gi_higher = (side == 0) ? (h_cand < gi_h[0]) : (h_cand > gi_h[1]);
                if (gi_higher) {
                    float prev_h    = gi_h[side];
                    float delta_vis = max(0.0, gtao_arc_half(prev_h, n_proj) - gtao_arc_half(h_cand, n_proj));
                    gi_h[side]      = h_cand;

                    if (delta_vis > 1e-4) {
                        // Sender-normal backface check prevents light leaking across sharp edges & silhouettes
                        float sender_weight = 1.0;
                        if (params.has_normal_tex != 0u) {
                            float2 s_oct_n = normal_tex.SampleLevel(point_sampler, sample_uv, 0.0).rg;
                            float3 s_n_ws  = normalize(oct_decode(s_oct_n));
                            float3 s_n_vs  = normalize(mul(float4(s_n_ws, 0.0), params.view_matrix).xyz);
                            sender_weight  = smoothstep(0.0, 0.25, dot(s_n_vs, -dir_vs));
                        }

                        if (sender_weight > 1e-4) {
                            float3 s_col = in_color.SampleLevel(linear_sampler, sample_uv, 0.0).rgb;
                            s_col        = min(s_col, float3(8.0)); // firefly clamp
                            gi_sum += s_col * (proj_n_len * delta_vis * gi_fall * sender_weight);
                        }
                    }
                }

                // Short-range GTAO with foreground thickness attenuation to prevent silhouette halos
                if (dist < ao_radius) {
                    float norm_d_ao = dist / max(ao_radius, 1e-4);
                    float ao_fall   = saturate(1.0 - norm_d_ao * norm_d_ao);
                    float fg_delta  = max(0.0, (s_view.z - view_pos.z) - params.thickness);
                    float ao_thick  = saturate(1.0 - fg_delta / max(params.thickness, 0.05));
                    float ao_w      = ao_fall * ao_thick;
                    float h_ao      = lerp(ao_h[side], h_cand, ao_w);
                    if ((side == 0 && h_ao < ao_h[0]) || (side == 1 && h_ao > ao_h[1])) {
                        ao_h[side] = h_ao;
                    }
                }
            }
        }

        ao_sum += proj_n_len * gtao_integrate_arc(ao_h[1], ao_h[0], n_proj);
    }

    float  ao_out = saturate(ao_sum / float(dirs));
    float3 gi_out = gi_sum / float(dirs);
    rw_raw_ssgi[tid.xy] = float4(gi_out, ao_out);
}
