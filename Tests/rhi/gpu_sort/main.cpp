#include <algorithm>
#include <cmath>
#include <random>

#include <doctest/doctest.h>

#include <Lyra/Rendering/Passes/GPUSortPass.h>

#include "app.h"
#include "pipeline.h"

using namespace lyra;

namespace
{
    static CString visualize_shader_source = R"""(
import lyra;

[[lyra::binding(0, 0)]]
RWTexture2D<float4> output_image;

[[lyra::binding(1, 0)]]
StructuredBuffer<uint> radix_values;

[[lyra::binding(2, 0)]]
StructuredBuffer<uint> bitonic_values;

[[lyra::binding(3, 0)]]
StructuredBuffer<uint> prefix_values;

float4 unpack_rgba8(uint packed)
{
    float r = float((packed >> 0u) & 0xFFu) / 255.0;
    float g = float((packed >> 8u) & 0xFFu) / 255.0;
    float b = float((packed >> 16u) & 0xFFu) / 255.0;
    return float4(r, g, b, 1.0);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint width, height;
    output_image.GetDimensions(width, height);
    if (tid.x >= width || tid.y >= height) {
        return;
    }

    uint idx = min(511u, (tid.x * 512u) / max(1u, width));
    uint band = (tid.y * 3u) / max(1u, height);

    float4 color = float4(0.0, 0.0, 0.0, 1.0);
    if (band == 0u) {
        color = unpack_rgba8(radix_values[idx]);
    } else if (band == 1u) {
        color = unpack_rgba8(bitonic_values[idx]);
    } else {
        float v = float(prefix_values[idx]) / 511.0;
        color   = float4(v, v, v, 1.0);
    }

    // thin black separator lines between bands
    uint band_height = height / 3u;
    if (abs(int(tid.y) - int(band_height)) <= 1 || abs(int(tid.y) - int(band_height * 2u)) <= 1) {
        color = float4(0.05, 0.05, 0.05, 1.0);
    }

    output_image[tid.xy] = color;
}
)""";

    static uint pack_hsv_rgb8(float h)
    {
        float s = 0.9f;
        float v = 0.95f;
        float c = v * s;
        float x = c * (1.0f - std::abs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
        float m = v - c;
        float r = 0.0f, g = 0.0f, b = 0.0f;
        int   sector = static_cast<int>(h * 6.0f) % 6;
        switch (sector) {
            case 0:
                r = c;
                g = x;
                b = 0;
                break;
            case 1:
                r = x;
                g = c;
                b = 0;
                break;
            case 2:
                r = 0;
                g = c;
                b = x;
                break;
            case 3:
                r = 0;
                g = x;
                b = c;
                break;
            case 4:
                r = x;
                g = 0;
                b = c;
                break;
            default:
                r = c;
                g = 0;
                b = x;
                break;
        }
        uint ri = static_cast<uint>(std::clamp((r + m) * 255.0f, 0.0f, 255.0f));
        uint gi = static_cast<uint>(std::clamp((g + m) * 255.0f, 0.0f, 255.0f));
        uint bi = static_cast<uint>(std::clamp((b + m) * 255.0f, 0.0f, 255.0f));
        return ri | (gi << 8u) | (bi << 16u) | (0xFFu << 24u);
    }

    struct GPUSortApp : public TestApp
    {
        FrameArena      arena;
        PrefixSumPass   prefix_sum;
        BitonicSortPass bitonic_sort;
        RadixSortPass   radix_sort;

        SimpleComputePipeline vis_pipeline;
        GPUBindGroupHeap      vis_heap;
        GPUBindGroup          vis_bg;

        GPUBuffer vis_radix_vals;
        GPUBuffer vis_bitonic_vals;
        GPUBuffer vis_prefix_vals;

        explicit GPUSortApp(const TestAppDescriptor& desc) : TestApp(desc)
        {
            auto& device = RHI::get_current_device();
            arena.init(device);

            RenderInitContext init_ctx{.device = device, .compiler = *compiler, .shader_cache = cache.get(), .file_loader = loader};
            REQUIRE(prefix_sum.init(init_ctx));
            REQUIRE(bitonic_sort.init(init_ctx));
            REQUIRE(radix_sort.init(init_ctx));

            verify_numeric_correctness();
            prepare_visual_buffers();
            setup_visualize_pipeline();
        }

        ~GPUSortApp() override
        {
            auto& device = RHI::get_current_device();
            device.wait();
            if (vis_radix_vals.valid()) vis_radix_vals.destroy();
            if (vis_bitonic_vals.valid()) vis_bitonic_vals.destroy();
            if (vis_prefix_vals.valid()) vis_prefix_vals.destroy();
            if (vis_pipeline.pipeline.valid()) vis_pipeline.pipeline.destroy();
            if (vis_pipeline.playout.valid()) vis_pipeline.playout.destroy();
            if (vis_pipeline.cshader.valid()) vis_pipeline.cshader.destroy();
            if (vis_heap.valid()) vis_heap.destroy();
            radix_sort.destroy();
            bitonic_sort.destroy();
            prefix_sum.destroy();
            arena.destroy();
        }

        static GPUBuffer upload_storage(GPUDevice device, const Vector<uint>& data, CString label)
        {
            const GPUSize64     bytes = data.size() * sizeof(uint);
            GPUBufferDescriptor bdesc{};
            bdesc.label = label;
            bdesc.size  = std::max<GPUSize64>(bytes, 16);
            bdesc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST;
            auto buf    = device.create_buffer(bdesc);

            GPUBufferDescriptor sdesc{};
            sdesc.label              = "upload_staging";
            sdesc.size               = bdesc.size;
            sdesc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
            sdesc.mapped_at_creation = true;
            auto staging             = device.create_buffer(sdesc);
            std::memcpy(staging.get_mapped_range().data, data.data(), bytes);
            staging.unmap();

            auto cmd = device.create_command_buffer({});
            cmd.copy_buffer_to_buffer(staging, 0, buf, 0, bytes);
            cmd.submit();
            device.wait();
            staging.destroy();
            return buf;
        }

        static Vector<uint> readback_storage(GPUDevice device, GPUBuffer buf, usize count)
        {
            const GPUSize64     bytes = count * sizeof(uint);
            GPUBufferDescriptor rdesc{};
            rdesc.label  = "readback_staging";
            rdesc.size   = std::max<GPUSize64>(bytes, 16);
            rdesc.usage  = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;
            auto staging = device.create_buffer(rdesc);

            auto cmd = device.create_command_buffer({});
            cmd.copy_buffer_to_buffer(buf, 0, staging, 0, bytes);
            cmd.submit();
            device.wait();

            staging.map(GPUMapMode::READ, 0, bytes);
            Vector<uint> out(count);
            std::memcpy(out.data(), staging.get_mapped_range().data, bytes);
            staging.unmap();
            staging.destroy();
            return out;
        }

        void verify_numeric_correctness()
        {
            auto& device = RHI::get_current_device();

            // 1. PrefixSumPass (multi-block: 5000 elements)
            {
                const uint   N = 5000;
                Vector<uint> input(N);
                for (uint i = 0; i < N; ++i) {
                    input[i] = (i % 7u) + 1u;
                }
                Vector<uint> expected(N);
                uint         running = 0;
                for (uint i = 0; i < N; ++i) {
                    expected[i] = running;
                    running += input[i];
                }

                auto src = upload_storage(device, input, "ps_src");
                auto dst = upload_storage(device, Vector<uint>(N, 0u), "ps_dst");

                auto cmd = device.create_command_buffer({});
                prefix_sum.execute(cmd, arena, src.handle, dst.handle, N);
                cmd.submit();
                device.wait();

                CHECK(readback_storage(device, dst, N) == expected);
                src.destroy();
                dst.destroy();
            }

            // 2. BitonicSortPass (non-pow2 count = 300, padded to 512)
            {
                const uint   N      = 300;
                const uint   PADDED = 512;
                Vector<uint> keys(PADDED, 0u);
                Vector<uint> vals(PADDED, 0u);
                std::mt19937 rng(42);
                for (uint i = 0; i < N; ++i) {
                    keys[i] = rng() % 100000u;
                    vals[i] = i;
                }

                Vector<std::pair<uint, uint>> expected(N);
                for (uint i = 0; i < N; ++i) {
                    expected[i] = {keys[i], vals[i]};
                }
                std::sort(expected.begin(), expected.end(), [](const auto& a, const auto& b) {
                    return a.first < b.first;
                });

                auto kbuf = upload_storage(device, keys, "bitonic_keys");
                auto vbuf = upload_storage(device, vals, "bitonic_vals");

                auto cmd = device.create_command_buffer({});
                bitonic_sort.execute(cmd, arena, kbuf.handle, vbuf.handle, N, false);
                cmd.submit();
                device.wait();

                auto out_k = readback_storage(device, kbuf, N);
                for (uint i = 0; i < N; ++i) {
                    CHECK(out_k[i] == expected[i].first);
                }

                kbuf.destroy();
                vbuf.destroy();
            }

            // 3. RadixSortPass (multi-block stable key-value sort: 2000 elements)
            {
                const uint   N = 2000;
                Vector<uint> keys(N);
                Vector<uint> vals(N);
                std::mt19937 rng(1337);
                for (uint i = 0; i < N; ++i) {
                    keys[i] = rng();
                    vals[i] = i;
                }

                Vector<std::pair<uint, uint>> expected(N);
                for (uint i = 0; i < N; ++i) {
                    expected[i] = {keys[i], vals[i]};
                }
                std::stable_sort(expected.begin(), expected.end(), [](const auto& a, const auto& b) {
                    return a.first < b.first;
                });

                auto kbuf = upload_storage(device, keys, "radix_keys");
                auto vbuf = upload_storage(device, vals, "radix_vals");

                auto cmd = device.create_command_buffer({});
                radix_sort.execute(cmd, arena, kbuf.handle, vbuf.handle, N);
                cmd.submit();
                device.wait();

                auto out_k = readback_storage(device, kbuf, N);
                auto out_v = readback_storage(device, vbuf, N);
                for (uint i = 0; i < N; ++i) {
                    CHECK(out_k[i] == expected[i].first);
                    CHECK(out_v[i] == expected[i].second);
                }

                kbuf.destroy();
                vbuf.destroy();
            }

            // 4. RadixSortPass::execute_indirect (GPU count + GPUDrawIndirectCommand)
            {
                const uint   max_count    = 1500;
                const uint   active_count = 777;
                Vector<uint> keys(max_count);
                Vector<uint> vals(max_count);
                std::mt19937 rng(4242);
                for (uint i = 0; i < max_count; ++i) {
                    keys[i] = rng();
                    vals[i] = i;
                }

                Vector<std::pair<uint, uint>> expected(active_count);
                for (uint i = 0; i < active_count; ++i) {
                    expected[i] = {keys[i], vals[i]};
                }
                std::stable_sort(expected.begin(), expected.end(), [](const auto& a, const auto& b) {
                    return a.first < b.first;
                });

                Vector<uint> count_data = {active_count};
                auto         kbuf       = upload_storage(device, keys, "radix_indirect_keys");
                auto         vbuf       = upload_storage(device, vals, "radix_indirect_vals");
                auto         cbuf       = upload_storage(device, count_data, "radix_indirect_count");

                GPUBufferDescriptor draw_desc{};
                draw_desc.label = "radix_indirect_draw";
                draw_desc.size  = sizeof(GPUDrawIndirectCommand);
                draw_desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::INDIRECT | GPUBufferUsage::COPY_SRC;
                auto draw_buf   = device.create_buffer(draw_desc);

                auto cmd = device.create_command_buffer({});
                radix_sort.execute_indirect(cmd, arena, kbuf.handle, vbuf.handle, cbuf.handle, max_count, 0u, draw_buf.handle);
                cmd.submit();
                device.wait();

                auto out_k    = readback_storage(device, kbuf, active_count);
                auto out_v    = readback_storage(device, vbuf, active_count);
                auto out_draw = readback_storage(device, draw_buf, 4);
                for (uint i = 0; i < active_count; ++i) {
                    CHECK(out_k[i] == expected[i].first);
                    CHECK(out_v[i] == expected[i].second);
                }
                CHECK(out_draw[0] == 6u);
                CHECK(out_draw[1] == active_count);
                CHECK(out_draw[2] == 0u);
                CHECK(out_draw[3] == 0u);

                kbuf.destroy();
                vbuf.destroy();
                cbuf.destroy();
                draw_buf.destroy();
            }
        }

        void prepare_visual_buffers()
        {
            auto&      device = RHI::get_current_device();
            const uint N      = 512;

            Vector<uint> keys(N);
            Vector<uint> vals(N);
            for (uint i = 0; i < N; ++i) {
                keys[i] = i;
                vals[i] = pack_hsv_rgb8(static_cast<float>(i) / static_cast<float>(N));
            }

            // Deterministic shuffle of (key, value) pairs
            Vector<uint> perm(N);
            for (uint i = 0; i < N; ++i)
                perm[i] = i;
            std::mt19937 rng(2026);
            std::shuffle(perm.begin(), perm.end(), rng);

            Vector<uint> shuf_keys(N), shuf_vals(N);
            for (uint i = 0; i < N; ++i) {
                shuf_keys[i] = keys[perm[i]];
                shuf_vals[i] = vals[perm[i]];
            }

            auto radix_keys   = upload_storage(device, shuf_keys, "vis_radix_keys");
            vis_radix_vals    = upload_storage(device, shuf_vals, "vis_radix_vals");
            auto bitonic_keys = upload_storage(device, shuf_keys, "vis_bitonic_keys");
            vis_bitonic_vals  = upload_storage(device, shuf_vals, "vis_bitonic_vals");
            auto prefix_src   = upload_storage(device, Vector<uint>(N, 1u), "vis_prefix_src");
            vis_prefix_vals   = upload_storage(device, Vector<uint>(N, 0u), "vis_prefix_vals");

            auto cmd = device.create_command_buffer({});
            radix_sort.execute(cmd, arena, radix_keys.handle, vis_radix_vals.handle, N);
            bitonic_sort.execute(cmd, arena, bitonic_keys.handle, vis_bitonic_vals.handle, N, true);
            prefix_sum.execute(cmd, arena, prefix_src.handle, vis_prefix_vals.handle, N);
            cmd.submit();
            device.wait();

            radix_keys.destroy();
            bitonic_keys.destroy();
            prefix_src.destroy();
        }

        void setup_visualize_pipeline()
        {
            auto& device = RHI::get_current_device();

            auto module = execute([&]() {
                auto cdesc   = CompileDescriptor{};
                cdesc.module = "gpu_sort_visualize_shader";
                cdesc.path   = "gpu_sort_visualize.slang";
                cdesc.source = visualize_shader_source;
                return compiler->compile(cdesc);
            });

            auto reflection = compiler->reflect({{*module, "csmain"}});
            vis_pipeline.init_cshader(device, module->get(), "csmain");
            vis_pipeline.init_playout(device, reflection->get());
            vis_pipeline.init_pipeline(device, reflection->get());

            auto heap_desc      = GPUBindGroupHeapDescriptor{};
            heap_desc.page_size = 16;
            vis_heap            = device.create_bind_group_heap(heap_desc);

            Array<GPUBindGroupEntry, 4> entries{};
            entries[0].type          = GPUResourceType::STORAGE_TEXTURE;
            entries[0].binding       = 0;
            entries[0].texture       = render_target.view.handle;
            entries[1].type          = GPUResourceType::BUFFER;
            entries[1].binding       = 1;
            entries[1].buffer.buffer = vis_radix_vals.handle;
            entries[2].type          = GPUResourceType::BUFFER;
            entries[2].binding       = 2;
            entries[2].buffer.buffer = vis_bitonic_vals.handle;
            entries[3].type          = GPUResourceType::BUFFER;
            entries[3].binding       = 3;
            entries[3].buffer.buffer = vis_prefix_vals.handle;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.heap    = vis_heap;
            bg_desc.layout  = vis_pipeline.blayouts.at(0);
            bg_desc.entries = entries;
            vis_bg          = device.create_bind_group(bg_desc);
        }

        void render(const GPUSurfaceTexture& backbuffer) override
        {
            auto& device = RHI::get_current_device();
            auto  cmd    = device.create_command_buffer({});

            cmd.resource_barrier(state_transition(
                render_target.texture,
                undefined_texture_state(),
                unordered_access_texture_state(GPUBarrierSync::COMPUTE)));

            cmd.set_pipeline(vis_pipeline.pipeline);
            cmd.set_bind_group(0, vis_bg);
            cmd.dispatch_workgroups((desc.width + 15) / 16, (desc.height + 15) / 16, 1);

            postprocessing_compute(cmd, backbuffer.texture);
            cmd.submit();
        }
    };
} // namespace

#ifdef __APPLE__
TEST_CASE("rhi::metal::gpu_sort" * doctest::description("Verify and visualize PrefixSumPass, BitonicSortPass, and RadixSortPass on Metal"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    GPUSortApp(desc).run();
}
#endif

TEST_CASE("rhi::vulkan::gpu_sort" * doctest::description("Verify and visualize PrefixSumPass, BitonicSortPass, and RadixSortPass on Vulkan"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    GPUSortApp(desc).run();
}
