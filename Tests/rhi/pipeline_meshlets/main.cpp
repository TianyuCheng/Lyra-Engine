#include "helper.h"
#include <cmath>
#include <algorithm>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Geometry/MeshProcessor.h>

/**
 * @file main.cpp
 * @brief RHI validation test for meshlet partitioning, MikkTSpace tangent space generation,
 *        and on-demand flattening across four quadrants.
 *
 * Quadrants:
 * - Quadrant 0 (Top-Left): Meshlet cluster partition visualization with distinct cluster colors.
 * - Quadrant 1 (Top-Right): MikkTSpace standard tangent space field visualization (tangent vector mapped to RGB).
 * - Quadrant 2 (Bottom-Left): Normal cone cluster orientation bounds visualization.
 * - Quadrant 3 (Bottom-Right): Lit surface reconstructed seamlessly from flattened meshlet topology.
 */

using namespace lyra;

namespace
{

    CString meshlet_shader_program = R"""(
struct VertexInput
{
    float3 position : POSITION;
    float4 color    : COLOR0;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float4 color    : COLOR0;
};

[shader("vertex")]
VertexOutput vsmain(VertexInput input)
{
    VertexOutput output;
    output.position = float4(input.position, 1.0);
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 fsmain(VertexOutput input) : SV_Target0
{
    return input.color;
}
)""";

    struct MeshletVertex
    {
        glm::vec3 position;
        glm::vec4 color;
    };

    struct PipelineMeshletsApp : public TestApp
    {
        GPUBuffer            card_vbuffer;
        GPUBuffer            card_ibuffer;
        SimpleRenderPipeline card_pipeline;

        GPUBuffer            mesh_vbuffer;
        GPUBuffer            mesh_ibuffer;
        uint                 mesh_index_count = 0;
        SimpleRenderPipeline mesh_pipeline;

        explicit PipelineMeshletsApp(const TestAppDescriptor& desc) : TestApp(desc)
        {
            setup_cards();
            setup_meshlet_geometry();
            setup_pipeline();
        }

        void setup_cards()
        {
            auto& device = RHI::get_current_device();

            Vector<MeshletVertex> card_verts;
            Vector<uint>          card_indices;

            const glm::vec4 card_color{0.09f, 0.10f, 0.14f, 1.0f};
            const float     hw = 0.36f;
            const float     hh = 0.36f;

            auto add_card = [&](float cx, float cy) {
                uint base = static_cast<uint>(card_verts.size());
                card_verts.push_back({{cx - hw, cy - hh, 0.0f}, card_color});
                card_verts.push_back({{cx + hw, cy - hh, 0.0f}, card_color});
                card_verts.push_back({{cx + hw, cy + hh, 0.0f}, card_color});
                card_verts.push_back({{cx - hw, cy + hh, 0.0f}, card_color});

                card_indices.push_back(base + 0);
                card_indices.push_back(base + 1);
                card_indices.push_back(base + 2);
                card_indices.push_back(base + 0);
                card_indices.push_back(base + 2);
                card_indices.push_back(base + 3);
            };

            add_card(-0.5f, 0.5f);
            add_card(0.5f, 0.5f);
            add_card(-0.5f, -0.5f);
            add_card(0.5f, -0.5f);

            auto vdesc               = GPUBufferDescriptor{};
            vdesc.size               = card_verts.size() * sizeof(MeshletVertex);
            vdesc.usage              = GPUBufferUsage::VERTEX | GPUBufferUsage::MAP_WRITE;
            vdesc.mapped_at_creation = true;
            card_vbuffer             = device.create_buffer(vdesc);
            auto mapped_v            = card_vbuffer.get_mapped_range<MeshletVertex>();
            std::memcpy(mapped_v.data, card_verts.data(), vdesc.size);

            auto idesc               = GPUBufferDescriptor{};
            idesc.size               = card_indices.size() * sizeof(uint);
            idesc.usage              = GPUBufferUsage::INDEX | GPUBufferUsage::MAP_WRITE;
            idesc.mapped_at_creation = true;
            card_ibuffer             = device.create_buffer(idesc);
            auto mapped_i            = card_ibuffer.get_mapped_range<uint>();
            std::memcpy(mapped_i.data, card_indices.data(), idesc.size);
        }

        void setup_meshlet_geometry()
        {
            auto& device = RHI::get_current_device();

            MeshLOD         lod;
            Vector<Vector3> positions;
            Vector<Vector3> normals;
            Vector<Vector2> uvs;
            Vector<uint>    indices;

            const uint  rings   = 10;
            const uint  sectors = 14;
            const float R       = 0.22f;

            for (uint r = 0; r <= rings; ++r) {
                float theta = static_cast<float>(r) * 3.1415926535f / static_cast<float>(rings);
                float sin_t = std::sin(theta);
                float cos_t = std::cos(theta);

                for (uint s = 0; s <= sectors; ++s) {
                    float phi   = static_cast<float>(s) * 2.0f * 3.1415926535f / static_cast<float>(sectors);
                    float sin_p = std::sin(phi);
                    float cos_p = std::cos(phi);

                    Vector3 norm(sin_t * cos_p, cos_t, sin_t * sin_p);
                    Vector3 pos = norm * R;
                    Vector2 uv(static_cast<float>(s) / static_cast<float>(sectors), static_cast<float>(r) / static_cast<float>(rings));

                    positions.push_back(pos);
                    normals.push_back(norm);
                    uvs.push_back(uv);
                }
            }

            uint num_verts_per_ring = sectors + 1;
            for (uint r = 0; r < rings; ++r) {
                for (uint s = 0; s < sectors; ++s) {
                    uint p0 = r * num_verts_per_ring + s;
                    uint p1 = r * num_verts_per_ring + (s + 1);
                    uint p2 = (r + 1) * num_verts_per_ring + (s + 1);
                    uint p3 = (r + 1) * num_verts_per_ring + s;

                    indices.push_back(p0);
                    indices.push_back(p1);
                    indices.push_back(p2);

                    indices.push_back(p0);
                    indices.push_back(p2);
                    indices.push_back(p3);
                }
            }

            MeshAttribute pos_attr;
            pos_attr.semantics     = MeshSemantics::POSITION;
            pos_attr.format        = GPUVertexFormat::FLOAT32x3;
            pos_attr.element_count = static_cast<uint>(positions.size());
            pos_attr.data.resize(positions.size() * sizeof(Vector3));
            std::memcpy(pos_attr.data.data(), positions.data(), pos_attr.data.size());
            lod.attributes.push_back(std::move(pos_attr));

            MeshAttribute norm_attr;
            norm_attr.semantics     = MeshSemantics::NORMAL;
            norm_attr.format        = GPUVertexFormat::FLOAT32x3;
            norm_attr.element_count = static_cast<uint>(normals.size());
            norm_attr.data.resize(normals.size() * sizeof(Vector3));
            std::memcpy(norm_attr.data.data(), normals.data(), norm_attr.data.size());
            lod.attributes.push_back(std::move(norm_attr));

            MeshAttribute uv_attr;
            uv_attr.semantics     = MeshSemantics::TEXCOORD0;
            uv_attr.format        = GPUVertexFormat::FLOAT32x2;
            uv_attr.element_count = static_cast<uint>(uvs.size());
            uv_attr.data.resize(uvs.size() * sizeof(Vector2));
            std::memcpy(uv_attr.data.data(), uvs.data(), uv_attr.data.size());
            lod.attributes.push_back(std::move(uv_attr));

            IndexedTopology indexed;
            indexed.index_format = GPUIndexFormat::UINT32;
            indexed.index_data.resize(indices.size() * sizeof(uint));
            std::memcpy(indexed.index_data.data(), indices.data(), indexed.index_data.size());
            lod.topology = std::move(indexed);

            // Generate MikkTSpace standard tangents
            MeshProcessor::generate_mikktspace_tangents(lod);

            // Partition into meshlets with meshoptimizer
            MeshProcessor::build_meshlets(lod, 32, 48, 0.5f);

            const auto meshlet_topo = lod.get_meshlets();
            if (!meshlet_topo) return;

            // Retrieve tangents
            const Vector4* tangents_ptr = nullptr;
            for (const auto& attr : lod.attributes) {
                if (attr.semantics == MeshSemantics::TANGENT) {
                    tangents_ptr = reinterpret_cast<const Vector4*>(attr.data.data());
                    break;
                }
            }

            static constexpr glm::vec4 cluster_colors[8] = {
                {0.95f, 0.20f, 0.30f, 1.0f}, // Crimson Red
                {0.15f, 0.85f, 0.40f, 1.0f}, // Vibrant Green
                {0.20f, 0.55f, 1.00f, 1.0f}, // Electric Blue
                {1.00f, 0.80f, 0.10f, 1.0f}, // Golden Amber
                {0.85f, 0.20f, 0.90f, 1.0f}, // Vivid Purple
                {0.10f, 0.85f, 0.85f, 1.0f}, // Cyan Turquoise
                {1.00f, 0.45f, 0.15f, 1.0f}, // Bright Coral
                {0.60f, 0.30f, 0.95f, 1.0f}, // Violet
            };

            Vector<MeshletVertex> mesh_verts;
            Vector<uint>          mesh_indices;

            const glm::vec3 light_dir = glm::normalize(glm::vec3(0.5f, 0.8f, 0.6f));

            auto emit_quadrant = [&](glm::vec3 center, int quadrant_mode) {
                for (usize k = 0; k < meshlet_topo->meshlets.size(); ++k) {
                    const auto& m = meshlet_topo->meshlets[k];

                    glm::vec4 cluster_col = cluster_colors[k % 8];
                    glm::vec3 cone_axis(m.cone_axis[0] / 127.0f, m.cone_axis[1] / 127.0f, m.cone_axis[2] / 127.0f);
                    glm::vec4 cone_col(cone_axis * 0.5f + 0.5f, 1.0f);

                    for (uint t = 0; t < static_cast<uint>(m.triangle_count) * 3u; ++t) {
                        ubyte local_idx = meshlet_topo->meshlet_triangles[m.triangle_offset + t];
                        uint  vert_idx  = meshlet_topo->meshlet_vertices[m.vertex_offset + local_idx];

                        glm::vec3 pos(positions[vert_idx].x, positions[vert_idx].y, positions[vert_idx].z);
                        glm::vec3 norm(normals[vert_idx].x, normals[vert_idx].y, normals[vert_idx].z);
                        glm::vec4 col{1.0f};

                        if (quadrant_mode == 0) {
                            // Q0: Meshlet cluster partition visualization
                            col = cluster_col;
                        } else if (quadrant_mode == 1) {
                            // Q1: MikkTSpace tangent field visualization
                            if (tangents_ptr) {
                                Vector4 tan = tangents_ptr[vert_idx];
                                col         = glm::vec4(tan.x * 0.5f + 0.5f, tan.y * 0.5f + 0.5f, tan.z * 0.5f + 0.5f, 1.0f);
                            }
                        } else if (quadrant_mode == 2) {
                            // Q2: Normal cone cluster bounds orientation
                            col = cone_col;
                        } else {
                            // Q3: Shaded reconstructed surface from flattened meshlets
                            float diff = std::max(0.18f, glm::dot(norm, light_dir));
                            col        = glm::vec4(glm::vec3(0.35f, 0.65f, 0.95f) * diff, 1.0f);
                        }

                        mesh_indices.push_back(static_cast<uint>(mesh_verts.size()));
                        mesh_verts.push_back({pos + center, col});
                    }
                }
            };

            // Q0: Top-Left (-0.5, 0.5)
            emit_quadrant(glm::vec3(-0.5f, 0.5f, 0.0f), 0);
            // Q1: Top-Right (0.5, 0.5)
            emit_quadrant(glm::vec3(0.5f, 0.5f, 0.0f), 1);
            // Q2: Bottom-Left (-0.5, -0.5)
            emit_quadrant(glm::vec3(-0.5f, -0.5f, 0.0f), 2);
            // Q3: Bottom-Right (0.5, -0.5)
            emit_quadrant(glm::vec3(0.5f, -0.5f, 0.0f), 3);

            mesh_index_count = static_cast<uint>(mesh_indices.size());

            auto vdesc               = GPUBufferDescriptor{};
            vdesc.size               = mesh_verts.size() * sizeof(MeshletVertex);
            vdesc.usage              = GPUBufferUsage::VERTEX | GPUBufferUsage::MAP_WRITE;
            vdesc.mapped_at_creation = true;
            mesh_vbuffer             = device.create_buffer(vdesc);
            auto mapped_v            = mesh_vbuffer.get_mapped_range<MeshletVertex>();
            std::memcpy(mapped_v.data, mesh_verts.data(), vdesc.size);

            auto idesc               = GPUBufferDescriptor{};
            idesc.size               = mesh_indices.size() * sizeof(uint);
            idesc.usage              = GPUBufferUsage::INDEX | GPUBufferUsage::MAP_WRITE;
            idesc.mapped_at_creation = true;
            mesh_ibuffer             = device.create_buffer(idesc);
            auto mapped_i            = mesh_ibuffer.get_mapped_range<uint>();
            std::memcpy(mapped_i.data, mesh_indices.data(), idesc.size);
        }

        void setup_pipeline()
        {
            auto& device = RHI::get_current_device();

            auto module = execute([&]() {
                auto desc   = CompileDescriptor{};
                desc.module = "test_meshlet";
                desc.path   = "test_meshlet.slang";
                desc.source = meshlet_shader_program;
                return compiler->compile(desc);
            });

            auto reflection = compiler->reflect({
                {*module, "vsmain"},
                {*module, "fsmain"},
            });

            // Mesh pipeline
            mesh_pipeline.vstride = sizeof(MeshletVertex);
            mesh_pipeline.attributes.push_back({"position", offsetof(MeshletVertex, position)});
            mesh_pipeline.attributes.push_back({"color", offsetof(MeshletVertex, color)});

            auto prim               = GPUPrimitiveState{};
            prim.topology           = GPUPrimitiveTopology::TRIANGLE_LIST;
            prim.cull_mode          = GPUCullMode::NONE;
            mesh_pipeline.primitive = prim;

            mesh_pipeline.init_color_state(get_backbuffer_format());
            mesh_pipeline.init_vshader(device, module->get(), "vsmain");
            mesh_pipeline.init_fshader(device, module->get(), "fsmain");
            mesh_pipeline.init_playout(device, reflection->get());
            mesh_pipeline.init_pipeline(device, reflection->get());

            // Card pipeline
            card_pipeline.vstride = sizeof(MeshletVertex);
            card_pipeline.attributes.push_back({"position", offsetof(MeshletVertex, position)});
            card_pipeline.attributes.push_back({"color", offsetof(MeshletVertex, color)});
            card_pipeline.primitive = prim;

            card_pipeline.init_color_state(get_backbuffer_format());
            card_pipeline.init_vshader(device, module->get(), "vsmain");
            card_pipeline.init_fshader(device, module->get(), "fsmain");
            card_pipeline.init_playout(device, reflection->get());
            card_pipeline.init_pipeline(device, reflection->get());
        }

        void render(const GPUSurfaceTexture& backbuffer) override
        {
            auto& device = RHI::get_current_device();

            auto command = execute([&]() {
                auto desc  = GPUCommandBufferDescriptor{};
                desc.queue = GPUQueueType::DEFAULT;
                return device.create_command_buffer(desc);
            });

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.clear_value = GPUColor{0.06f, 0.07f, 0.09f, 1.0f};
            color_attachment.load_op     = GPULoadOp::CLEAR;
            color_attachment.store_op    = GPUStoreOp::STORE;
            color_attachment.view        = backbuffer.view;

            auto render_pass              = GPURenderPassDescriptor{};
            render_pass.color_attachments = color_attachment;

            if (desc.window) {
                command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
                command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);
            }

            command.resource_barrier(state_transition(backbuffer.texture, undefined_texture_state(), color_attachment_texture_state()));

            command.begin_render_pass(render_pass);
            command.set_viewport(0, 0, static_cast<float>(desc.width), static_cast<float>(desc.height));
            command.set_scissor_rect(0, 0, desc.width, desc.height);

            // 1. Draw background cards (24 indices)
            command.set_pipeline(card_pipeline.pipeline);
            command.set_vertex_buffer(0, card_vbuffer);
            command.set_index_buffer(card_ibuffer, GPUIndexFormat::UINT32, 0);
            command.draw_indexed(24, 1, 0, 0, 0);

            // 2. Draw meshlets across four quadrants
            if (mesh_index_count > 0) {
                command.set_pipeline(mesh_pipeline.pipeline);
                command.set_vertex_buffer(0, mesh_vbuffer);
                command.set_index_buffer(mesh_ibuffer, GPUIndexFormat::UINT32, 0);
                command.draw_indexed(mesh_index_count, 1, 0, 0, 0);
            }

            command.end_render_pass();

            postprocessing(command, backbuffer.texture);

            command.submit();
        }
    };

} // namespace

#if defined(LYRA_VULKAN_SUPPORT)
TEST_CASE("rhi::vulkan::pipeline_meshlets" * doctest::description("Testing meshlet cluster partitioning and MikkTSpace tangent space."))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    PipelineMeshletsApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::pipeline_meshlets" * doctest::description("Testing meshlet cluster partitioning and MikkTSpace tangent space."))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    PipelineMeshletsApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::pipeline_meshlets" * doctest::description("Testing meshlet cluster partitioning and MikkTSpace tangent space."))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    PipelineMeshletsApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::pipeline_meshlets" * doctest::description("Testing meshlet cluster partitioning and MikkTSpace tangent space."))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    PipelineMeshletsApp(desc).run();
}
