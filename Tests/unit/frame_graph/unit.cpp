#include <doctest/doctest.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/ViewUniforms.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/FrameGraphMemory.h>

using namespace lyra;

TEST_CASE("fg::execution_order" * doctest::description("FrameGraph Execution Order & Topological Sort"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;
    Vector<int>         execution_trace;

    FrameGraphTexture imported_tex;
    imported_tex.texture = GPUTextureHandle{1};
    auto base_tex        = builder.import(imported_tex);

    struct PassDataA
    {
        FrameGraph::TextureHandle tex;
    };

    struct PassDataB
    {
        FrameGraph::TextureHandle tex;
    };

    auto data_a = builder.add_pass<PassDataA>(
        "PassA",
        [&](PassDataA& data, FrameGraphPassBuilder& pb) {
            data.tex = pb.render(base_tex);
        },
        [&](const PassDataA&, FrameGraphResources&, FrameGraphContext*) {
            execution_trace.push_back(1);
        });

    builder.add_pass<PassDataB>(
        "PassB",
        [&](PassDataB& data, FrameGraphPassBuilder& pb) {
            data.tex = pb.sample(data_a.tex);
            pb.preserve(); // preserve final output
        },
        [&](const PassDataB&, FrameGraphResources&, FrameGraphContext*) {
            execution_trace.push_back(2);
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    graph->execute(nullptr, &allocator);

    REQUIRE_EQ(execution_trace.size(), 2);
    CHECK_EQ(execution_trace[0], 1);
    CHECK_EQ(execution_trace[1], 2);
}

TEST_CASE("fg::culling" * doctest::description("FrameGraph Dead Pass Culling"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;
    Vector<String>      executed_passes;

    FrameGraphTexture imported_tex;
    imported_tex.texture = GPUTextureHandle{1};
    auto tex             = builder.import(imported_tex);

    // Pass 1: Writes to a texture that is never consumed or preserved -> should be culled!
    builder.add_pass(
        "CulledPass",
        [&](FrameGraphPassBuilder& pb) {
            tex = pb.render(tex);
        },
        [&](FrameGraphResources&, FrameGraphContext*) {
            executed_passes.push_back("CulledPass");
        });

    // Pass 2: Preserved pass -> must execute
    builder.add_pass(
        "ActivePass",
        [&](FrameGraphPassBuilder& pb) {
            pb.preserve();
        },
        [&](FrameGraphResources&, FrameGraphContext*) {
            executed_passes.push_back("ActivePass");
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    graph->execute(nullptr, &allocator);

    REQUIRE_EQ(executed_passes.size(), 1);
    CHECK_EQ(executed_passes[0], "ActivePass");
}

TEST_CASE("fg::ssa_write_after_read" * doctest::description("FrameGraph SSA Anti-Dependency & No False Cycles"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;
    Vector<int>         execution_trace;

    FrameGraphBuffer imported_buf;
    imported_buf.buffer = GPUBufferHandle{1};
    imported_buf.size   = 1024;
    auto buf            = builder.import(imported_buf);

    // Pass 1: writes buffer v0 -> produces v1
    builder.add_pass(
        "PassWrite1",
        [&](FrameGraphPassBuilder& pb) {
            buf = pb.write(buf);
        },
        [&](FrameGraphResources&, FrameGraphContext*) {
            execution_trace.push_back(1);
        });

    // Pass 2: reads buffer v1
    builder.add_pass(
        "PassRead1",
        [&](FrameGraphPassBuilder& pb) {
            buf = pb.read(buf);
            pb.preserve();
        },
        [&](FrameGraphResources&, FrameGraphContext*) {
            execution_trace.push_back(2);
        });

    // Pass 3: writes buffer v1 -> produces v2 (Write-after-read hazard against Pass 2)
    builder.add_pass(
        "PassWrite2",
        [&](FrameGraphPassBuilder& pb) {
            buf = pb.write(buf);
            pb.preserve();
        },
        [&](FrameGraphResources&, FrameGraphContext*) {
            execution_trace.push_back(3);
        });

    // Pass 4: reads buffer v2
    builder.add_pass(
        "PassRead2",
        [&](FrameGraphPassBuilder& pb) {
            buf = pb.read(buf);
            pb.preserve();
        },
        [&](FrameGraphResources&, FrameGraphContext*) {
            execution_trace.push_back(4);
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    graph->execute(nullptr, &allocator);

    REQUIRE_EQ(execution_trace.size(), 4);
    CHECK_EQ(execution_trace[0], 1);
    CHECK_EQ(execution_trace[1], 2);
    CHECK_EQ(execution_trace[2], 3);
    CHECK_EQ(execution_trace[3], 4);
}

TEST_CASE("fg::buffer_barriers" * doctest::description("FrameGraph Buffer State Transitions & Barriers"))
{
    FrameGraphBuffer buffer;
    buffer.size  = 2048;
    buffer.state = undefined_buffer_state();

    FrameGraphBarrierBatch barriers;

    // Transition from undefined to shader resource read
    buffer.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);

    CHECK_EQ(barriers.buffer_barriers.size(), 1);
    CHECK_EQ(barriers.buffer_barriers[0].size, 2048);
    CHECK_EQ(buffer.state.access, shader_resource_buffer_state(GPUBarrierSync::ALL).access);
    CHECK_EQ(buffer.state.sync, shader_resource_buffer_state(GPUBarrierSync::ALL).sync);

    // Transition from shader resource read to unordered access write
    buffer.pre_write(nullptr, nullptr, FrameGraphWriteOp::WRITE, &barriers);

    CHECK_EQ(barriers.buffer_barriers.size(), 2);
    CHECK_EQ(buffer.state.access, unordered_access_buffer_state(GPUBarrierSync::ALL).access);
    CHECK_EQ(buffer.state.sync, unordered_access_buffer_state(GPUBarrierSync::ALL).sync);
}

TEST_CASE("rhi::new_transition_states" * doctest::description("New RHI Transition States"))
{
    auto ds_read = depth_stencil_read_texture_state();
    CHECK_EQ(ds_read.layout, GPUBarrierLayout::DEPTH_STENCIL_READ);
    CHECK_EQ(ds_read.access, GPUBarrierAccess::DEPTH_STENCIL_READ);
    CHECK_EQ(ds_read.sync, GPUBarrierSync::DEPTH_STENCIL);

    auto vb_state = vertex_buffer_state();
    CHECK_EQ(vb_state.access, GPUBarrierAccess::VERTEX_BUFFER);
    CHECK_EQ(vb_state.sync, GPUBarrierSync::VERTEX_SHADING);

    auto ib_state = index_buffer_state();
    CHECK_EQ(ib_state.access, GPUBarrierAccess::INDEX_BUFFER);
    CHECK_EQ(ib_state.sync, GPUBarrierSync::INDEX_INPUT);

    auto indirect_state = indirect_argument_state();
    CHECK_EQ(indirect_state.access, GPUBarrierAccess::INDIRECT_ARGUMENT);
    CHECK_EQ(indirect_state.sync, GPUBarrierSync::EXECUTE_INDIRECT);

    auto ub_state = uniform_buffer_state();
    CHECK_EQ(ub_state.access, GPUBarrierAccess::UNIFORM_BUFFER);

    auto as_build = acceleration_structure_build_state();
    CHECK_EQ(as_build.access, GPUBarrierAccess::ACCELERATION_STRUCTURE_WRITE);
    CHECK_EQ(as_build.sync, GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD);

    auto as_read = acceleration_structure_read_state();
    CHECK_EQ(as_read.access, GPUBarrierAccess::ACCELERATION_STRUCTURE_READ);
    CHECK_EQ(as_read.sync, GPUBarrierSync::RAYTRACING);

    auto resolve_src = resolve_src_texture_state();
    CHECK_EQ(resolve_src.layout, GPUBarrierLayout::RESOLVE_SOURCE);
    CHECK_EQ(resolve_src.access, GPUBarrierAccess::RESOLVE_SOURCE);
    CHECK_EQ(resolve_src.sync, GPUBarrierSync::RESOLVE);

    auto resolve_dst = resolve_dst_texture_state();
    CHECK_EQ(resolve_dst.layout, GPUBarrierLayout::RESOLVE_DEST);
    CHECK_EQ(resolve_dst.access, GPUBarrierAccess::RESOLVE_DEST);
    CHECK_EQ(resolve_dst.sync, GPUBarrierSync::RESOLVE);

    CHECK_EQ(get_index_format_size(GPUIndexFormat::UINT16), 2);
    CHECK_EQ(get_index_format_size(GPUIndexFormat::UINT32), 4);
}

TEST_CASE("fg::direct_import" * doctest::description("FrameGraph Direct Builder Import & TLAS Resource"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;
    bool                pass_executed = false;

    // Direct import before any passes exist
    FrameGraphTexture imported_tex;
    imported_tex.texture = GPUTextureHandle{123};
    auto tex_handle      = builder.import(imported_tex);

    FrameGraphTlas imported_tlas;
    imported_tlas.tlas = GPUTlasHandle{456};
    auto tlas_handle   = builder.import(imported_tlas);

    builder.add_pass(
        "DirectImportConsumerPass",
        [&](FrameGraphPassBuilder& pb) {
            tex_handle  = pb.read(tex_handle);
            tlas_handle = pb.read(tlas_handle);
            pb.preserve();
        },
        [&](FrameGraphResources& res, FrameGraphContext*) {
            auto t = res.get<FrameGraphTexture>(tex_handle);
            REQUIRE(t != nullptr);
            CHECK_EQ(t->texture.value, 123);
            auto a = res.get<FrameGraphTlas>(tlas_handle);
            REQUIRE(a != nullptr);
            CHECK_EQ(a->tlas.value, 456);
            pass_executed = true;
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    graph->execute(nullptr, &allocator);
    CHECK(pass_executed);
}

TEST_CASE("fg::redundant_barriers_and_depth" * doctest::description("Skip Redundant Barriers and Depth Read State"))
{
    // 1. Redundant texture barrier skip on Read-after-Read
    FrameGraphTexture tex;
    tex.format = GPUTextureFormat::RGBA8UNORM;
    tex.state  = undefined_texture_state();

    FrameGraphBarrierBatch barriers;
    tex.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);
    CHECK_EQ(barriers.texture_barriers.size(), 1);
    CHECK_EQ(tex.state.layout, GPUBarrierLayout::SHADER_RESOURCE);

    // Second sample to the same texture should be skipped (no redundant barrier)
    tex.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);
    CHECK_EQ(barriers.texture_barriers.size(), 1); // still 1!

    // 2. Depth texture read should transition to depth_stencil_read_texture_state, not UAV!
    FrameGraphTexture depth_tex;
    depth_tex.format = GPUTextureFormat::DEPTH24PLUS_STENCIL8;
    depth_tex.state  = undefined_texture_state();

    depth_tex.pre_read(nullptr, nullptr, FrameGraphReadOp::READ, &barriers);
    CHECK_EQ(barriers.texture_barriers.size(), 2);
    CHECK_EQ(depth_tex.state.layout, GPUBarrierLayout::DEPTH_STENCIL_READ);
    CHECK_EQ(depth_tex.state.access, GPUBarrierAccess::DEPTH_STENCIL_READ);

    // 3. FrameGraphAllocator reclaim, tick, clear, and destruction safety
    {
        FrameGraphAllocator alloc;
        CHECK_EQ(alloc.allocated_texture_count(), 0);
        CHECK_EQ(alloc.allocated_buffer_count(), 0);
        alloc.reclaim_unused();
        alloc.reclaim_unused_if([](const GPUTextureDescriptor&) {
            return true;
        });
        alloc.reclaim_unused_if([](const GPUBufferDescriptor&) {
            return true;
        });
        alloc.reclaim_unused_if([](const GPUTextureDescriptor&) {
            return true;
        },
            [](const GPUBufferDescriptor&) {
                return true;
            });
        alloc.tick(60);
        alloc.clear();
        CHECK_EQ(alloc.allocated_texture_count(), 0);
        CHECK_EQ(alloc.allocated_buffer_count(), 0);
    }
}

TEST_CASE("fg::allocator_real_resources" * doctest::description("FrameGraphAllocator real allocation, pooling, and recycling"))
{
    FrameGraphAllocator allocator;

    SUBCASE("Buffer allocation and pooling reuse")
    {
        GPUBufferDescriptor desc{};
        desc.label = "fg_test_buffer";
        desc.size  = 256;
        desc.usage = GPUBufferUsage::STORAGE;

        auto buf1 = allocator.allocate(desc);
        CHECK(buf1.value != 0);
        CHECK_EQ(allocator.allocated_buffer_count(), 1);

        // recycle buf1
        allocator.recycle(desc, buf1);

        // re-allocating identical descriptor must reuse buf1
        auto buf2 = allocator.allocate(desc);
        CHECK_EQ(buf1, buf2);
        CHECK_EQ(allocator.allocated_buffer_count(), 1);

        // allocating different descriptor creates a second buffer
        GPUBufferDescriptor desc2 = desc;
        desc2.size                = 512;
        auto buf3                 = allocator.allocate(desc2);
        CHECK_NE(buf1, buf3);
        CHECK_EQ(allocator.allocated_buffer_count(), 2);
    }

    SUBCASE("Texture allocation, recycling, and aging reclamation")
    {
        GPUTextureDescriptor desc{};
        desc.label        = "fg_test_tex";
        desc.size         = GPUExtent3D{64, 64, 1};
        desc.format       = GPUTextureFormat::RGBA8UNORM;
        desc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
        desc.sample_count = 1;

        auto tex1 = allocator.allocate(desc);
        CHECK(tex1.texture.value != 0);
        CHECK(tex1.view.value != 0);
        CHECK_EQ(allocator.allocated_texture_count(), 1);

        allocator.recycle(desc, tex1);

        // re-allocate reuses existing texture and view
        auto tex2 = allocator.allocate(desc);
        CHECK_EQ(tex1.texture, tex2.texture);
        CHECK_EQ(tex1.view, tex2.view);
        CHECK_EQ(allocator.allocated_texture_count(), 1);

        // recycle and age
        allocator.recycle(desc, tex2);
        allocator.tick(2); // age unused frames
        allocator.tick(2);
        allocator.reclaim_unused();
        CHECK_EQ(allocator.allocated_texture_count(), 0);
    }
}

TEST_CASE("fg::frame_arena" * doctest::description("FrameArena transient bind group allocation, ring buffering, and reset"))
{
    FrameArena arena(3, 1024, 65536);
    CHECK_EQ(arena.current_slot(), 0);
    CHECK_EQ(arena.heap_count(), 0);
    CHECK_EQ(arena.uniform_page_count(), 0);

    GPUBindGroupDescriptor desc{};
    auto                   bg = arena.allocate(desc);
    CHECK(bg.handle.valid());
    CHECK_EQ(arena.heap_count(), 3);
    CHECK_EQ(arena.current_slot(), 0);

    // 1. test uniform allocation and alignment
    struct DummyCam
    {
        float view[16];
        float proj[16];
    };
    DummyCam cam_data{};
    cam_data.view[0] = 42.0f;
    cam_data.proj[0] = 84.0f;

    auto u1 = arena.create_uniform(cam_data);
    CHECK(u1.valid());
    CHECK_EQ(u1.offset, 0);
    CHECK_EQ(u1.size, sizeof(DummyCam));
    CHECK_EQ(u1.as<DummyCam>()->view[0], 42.0f);
    CHECK_EQ(u1.as<DummyCam>()->proj[0], 84.0f);

    auto u2 = arena.allocate_uniform(128, 256);
    CHECK(u2.valid());
    CHECK_EQ(u2.offset, 256); // aligned to 256 bytes after sizeof(DummyCam) = 128
    CHECK_EQ(u2.size, 128);

    // 2. advance frames and check ring buffering
    arena.tick();
    CHECK_EQ(arena.current_slot(), 1);

    auto u_slot1 = arena.allocate_uniform(64, 256);
    CHECK(u_slot1.valid());
    CHECK_EQ(u_slot1.offset, 0);

    arena.tick();
    CHECK_EQ(arena.current_slot(), 2);

    auto u_slot2 = arena.allocate_uniform(64, 256);
    CHECK(u_slot2.valid());
    CHECK_EQ(u_slot2.offset, 0);

    // wrap around back to slot 0
    arena.tick();
    CHECK_EQ(arena.current_slot(), 0);

    // slot 0 was reset, next allocation starts back at offset 0
    auto u_slot0_reset = arena.allocate_uniform(64, 256);
    CHECK(u_slot0_reset.valid());
    CHECK_EQ(u_slot0_reset.offset, 0);

    // 3. test CameraUniforms from view
    RenderView view{};
    view.camera_position = Vector3(1.0f, 2.0f, 3.0f);
    view.near_plane      = 0.5f;
    view.far_plane       = 500.0f;
    auto cu              = CameraUniforms::from_view(view);
    CHECK_EQ(cu.camera_pos.x, 1.0f);
    CHECK_EQ(cu.camera_pos.y, 2.0f);
    CHECK_EQ(cu.camera_pos.z, 3.0f);
    CHECK_EQ(cu.near_plane, 0.5f);
    CHECK_EQ(cu.far_plane, 500.0f);

    auto cu_slice = arena.create_uniform(cu);
    CHECK(cu_slice.valid());
    CHECK_EQ(cu_slice.size, sizeof(CameraUniforms));
    CHECK_EQ(cu_slice.as<CameraUniforms>()->camera_pos.x, 1.0f);

    // 4. test ViewUniforms caching and re-use
    ViewUniforms vu{};
    vu.init(view, arena);
    CHECK(vu.slice.valid());
    CHECK_EQ(vu.slice.size, sizeof(CameraUniforms));
    CHECK_EQ(vu.slice.as<CameraUniforms>()->camera_pos.x, 1.0f);

    GPUBindGroupLayout layout1{};
    layout1.handle.value = 1001;

    GPUBindGroupLayout layout2{};
    layout2.handle.value = 1002;

    auto bg1_a = vu.bind_group(layout1, arena);
    CHECK(bg1_a.handle.valid());

    auto bg1_b = vu.bind_group(layout1, arena);
    CHECK_EQ(bg1_a.handle.value, bg1_b.handle.value); // Re-uses exact same bind group!

    auto bg2 = vu.bind_group(layout2, arena);
    CHECK(bg2.handle.valid());
    CHECK_NE(bg1_a.handle.value, bg2.handle.value);

    // FrameGraphContext integration
    FrameGraphContext fg_ctx{};
    fg_ctx.arena         = &arena;
    fg_ctx.view_uniforms = &vu;
    auto bg_ctx          = fg_ctx.view_uniforms->bind_group(layout1, *fg_ctx.arena);
    CHECK_EQ(bg_ctx.handle.value, bg1_a.handle.value);
}

TEST_CASE("fg::transient_resource_lifecycle" * doctest::description("FrameGraph Transient Resource Allocation & Recycling"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;
    bool                producer_executed = false;
    bool                consumer_executed = false;

    GPUTextureDescriptor tex_desc{};
    tex_desc.label        = "transient_color";
    tex_desc.size         = GPUExtent3D{128, 128, 1};
    tex_desc.format       = GPUTextureFormat::RGBA8UNORM;
    tex_desc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
    tex_desc.sample_count = 1;

    struct PassDataA
    {
        FrameGraph::TextureHandle tex;
    };

    auto data_a = builder.add_pass<PassDataA>(
        "TransientProducer",
        [&](PassDataA& data, FrameGraphPassBuilder& pb) {
            data.tex = pb.create<FrameGraphTexture>(tex_desc);
            data.tex = pb.render(data.tex);
        },
        [&](const PassDataA&, FrameGraphResources&, FrameGraphContext*) {
            producer_executed = true;
        });

    struct PassDataB
    {
        FrameGraph::TextureHandle tex;
    };

    builder.add_pass<PassDataB>(
        "TransientConsumer",
        [&](PassDataB& data, FrameGraphPassBuilder& pb) {
            data.tex = pb.sample(data_a.tex);
            pb.preserve(); // ensure pass and resource are preserved
        },
        [&](const PassDataB&, FrameGraphResources&, FrameGraphContext*) {
            consumer_executed = true;
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    graph->execute(nullptr, &allocator);

    CHECK(producer_executed);
    CHECK(consumer_executed);
    // Transient texture should have been allocated and then recycled into the allocator
    CHECK_EQ(allocator.allocated_texture_count(), 1);
}

TEST_CASE("fg::memory_hint_semantics" * doctest::description("GPUMemoryHint Size and Semantics"))
{
    CHECK_EQ(sizeof(GPUMemoryHint), sizeof(uint));

    auto dedicated = GPUMemoryHint::dedicated();
    CHECK(dedicated.is_dedicated());
    CHECK_FALSE(dedicated.is_aliased());
    CHECK_EQ(dedicated.slot, 0);

    auto aliased = GPUMemoryHint::aliased(3);
    CHECK(aliased.is_aliased());
    CHECK_FALSE(aliased.is_dedicated());
    CHECK_EQ(aliased.slot, 3);

    CHECK_EQ(dedicated, GPUMemoryHint{0});
    CHECK_EQ(aliased, GPUMemoryHint{3});
    CHECK_NE(dedicated, aliased);
}

TEST_CASE("fg::memory_planner_disjoint_and_overlapping" * doctest::description("FrameGraphMemoryPlanner Interval Graph Coloring"))
{
    // Test 1: Two disjoint intervals should share the same alias slot
    {
        Vector<ResourceLifetimeInterval> intervals(2);
        intervals[0] = {0, 0, 1, true}; // [0, 1]
        intervals[1] = {1, 2, 3, true}; // [2, 3]

        auto plan = FrameGraphMemoryPlanner::compute_plan(intervals);
        REQUIRE_EQ(plan.resource_hints.size(), 2);
        CHECK(plan.resource_hints[0].is_aliased());
        CHECK(plan.resource_hints[1].is_aliased());
        // Disjoint -> same slot
        CHECK_EQ(plan.resource_hints[0].slot, plan.resource_hints[1].slot);
        CHECK_EQ(plan.max_color_slots, 1);
    }

    // Test 2: Two overlapping intervals must receive distinct alias slots
    {
        Vector<ResourceLifetimeInterval> intervals(2);
        intervals[0] = {0, 0, 2, true}; // [0, 2]
        intervals[1] = {1, 1, 3, true}; // [1, 3]

        auto plan = FrameGraphMemoryPlanner::compute_plan(intervals);
        REQUIRE_EQ(plan.resource_hints.size(), 2);
        CHECK(plan.resource_hints[0].is_aliased());
        CHECK(plan.resource_hints[1].is_aliased());
        // Overlapping -> different slots
        CHECK_NE(plan.resource_hints[0].slot, plan.resource_hints[1].slot);
        CHECK_EQ(plan.max_color_slots, 2);
    }

    // Test 3: Complex chain: A:[0, 1], B:[1, 2], C:[2, 3]
    // A and B overlap at pass 1 -> distinct slots
    // B and C overlap at pass 2 -> distinct slots
    // A:[0, 1] and C:[2, 3] are disjoint -> can share slot!
    {
        Vector<ResourceLifetimeInterval> intervals(3);
        intervals[0] = {0, 0, 1, true};
        intervals[1] = {1, 1, 2, true};
        intervals[2] = {2, 2, 3, true};

        auto plan = FrameGraphMemoryPlanner::compute_plan(intervals);
        REQUIRE_EQ(plan.resource_hints.size(), 3);
        CHECK_NE(plan.resource_hints[0].slot, plan.resource_hints[1].slot);
        CHECK_NE(plan.resource_hints[1].slot, plan.resource_hints[2].slot);
        // A and C can share slot
        CHECK_EQ(plan.resource_hints[0].slot, plan.resource_hints[2].slot);
        CHECK_EQ(plan.max_color_slots, 2);
    }
}

TEST_CASE("fg::transient_memory_aliasing_integration" * doctest::description("FrameGraph Transient Memory Aliasing Integration"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;

    GPUTextureDescriptor tex_desc{};
    tex_desc.label        = "chain_tex";
    tex_desc.size         = GPUExtent3D{64, 64, 1};
    tex_desc.format       = GPUTextureFormat::RGBA8UNORM;
    tex_desc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
    tex_desc.sample_count = 1;

    struct PassDataA
    {
        FrameGraph::TextureHandle tex;
    };
    struct PassDataB
    {
        FrameGraph::TextureHandle in_tex;
        FrameGraph::TextureHandle out_tex;
    };
    struct PassDataC
    {
        FrameGraph::TextureHandle in_tex;
        FrameGraph::TextureHandle out_tex;
    };
    struct PassDataD
    {
        FrameGraph::TextureHandle in_tex;
    };

    // Pass A: creates and writes TexA (lifetime: Pass A .. Pass B)
    auto pass_a = builder.add_pass<PassDataA>(
        "PassA",
        [&](PassDataA& data, FrameGraphPassBuilder& pb) {
            data.tex = pb.create<FrameGraphTexture>(tex_desc);
            data.tex = pb.render(data.tex);
        },
        [&](const PassDataA&, FrameGraphResources&, FrameGraphContext*) {
        });

    // Pass B: reads TexA, creates and writes TexB (TexA ends here; TexB lifetime: Pass B .. Pass C)
    auto pass_b = builder.add_pass<PassDataB>(
        "PassB",
        [&](PassDataB& data, FrameGraphPassBuilder& pb) {
            data.in_tex  = pb.sample(pass_a.tex);
            data.out_tex = pb.create<FrameGraphTexture>(tex_desc);
            data.out_tex = pb.render(data.out_tex);
        },
        [&](const PassDataB&, FrameGraphResources&, FrameGraphContext*) {
        });

    // Pass C: reads TexB, creates and writes TexC (TexB ends here; TexC lifetime: Pass C .. Pass D)
    auto pass_c = builder.add_pass<PassDataC>(
        "PassC",
        [&](PassDataC& data, FrameGraphPassBuilder& pb) {
            data.in_tex  = pb.sample(pass_b.out_tex);
            data.out_tex = pb.create<FrameGraphTexture>(tex_desc);
            data.out_tex = pb.render(data.out_tex);
        },
        [&](const PassDataC&, FrameGraphResources&, FrameGraphContext*) {
        });

    // Pass D: reads TexC and preserves it
    builder.add_pass<PassDataD>(
        "PassD",
        [&](PassDataD& data, FrameGraphPassBuilder& pb) {
            data.in_tex = pb.sample(pass_c.out_tex);
            pb.preserve();
        },
        [&](const PassDataD&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    // Verify physical resources got assigned aliased memory hints
    REQUIRE_GE(graph->physical_resource_count(), 3);

    auto res_a = graph->get_physical_resource(0);
    auto res_b = graph->get_physical_resource(1);
    auto res_c = graph->get_physical_resource(2);

    REQUIRE(res_a != nullptr);
    REQUIRE(res_b != nullptr);
    REQUIRE(res_c != nullptr);

    auto hint_a = res_a->get_memory_hint();
    auto hint_b = res_b->get_memory_hint();
    auto hint_c = res_c->get_memory_hint();

    CHECK(hint_a.is_aliased());
    CHECK(hint_b.is_aliased());
    CHECK(hint_c.is_aliased());

    // TexA (Pass A..B) and TexB (Pass B..C) overlap at Pass B -> distinct slots!
    CHECK_NE(hint_a.slot, hint_b.slot);
    // TexB (Pass B..C) and TexC (Pass C..D) overlap at Pass C -> distinct slots!
    CHECK_NE(hint_b.slot, hint_c.slot);
    // TexA (Pass A..B) and TexC (Pass C..D) are disjoint -> must share the same slot!
    CHECK_EQ(hint_a.slot, hint_c.slot);

    // Execute the graph with allocator
    graph->execute(nullptr, &allocator);
}

TEST_CASE("fg::aliased_barrier_transitions" * doctest::description("Aliasing Barrier Transitions for Transient Resources"))
{
    // Verify aliased undefined transition states
    auto tex_aliased_state = aliased_undefined_texture_state();
    CHECK_EQ(tex_aliased_state.layout, GPUBarrierLayout::UNDEFINED);
    CHECK_EQ(tex_aliased_state.sync, GPUBarrierSync::ALL);
    CHECK_EQ(tex_aliased_state.access, GPUBarrierAccess::NO_ACCESS);

    auto buf_aliased_state = aliased_undefined_buffer_state();
    CHECK_EQ(buf_aliased_state.sync, GPUBarrierSync::ALL);
    CHECK_EQ(buf_aliased_state.access, GPUBarrierAccess::NO_ACCESS);

    // Verify dedicated undefined transition states
    auto tex_dedicated_state = undefined_texture_state();
    CHECK_EQ(tex_dedicated_state.layout, GPUBarrierLayout::UNDEFINED);
    CHECK_EQ(tex_dedicated_state.sync, GPUBarrierSync::NONE);
    CHECK_EQ(tex_dedicated_state.access, GPUBarrierAccess::NO_ACCESS);

    FrameGraphAllocator allocator;

    // Test 1: Dedicated texture initial transition
    {
        GPUTextureDescriptor desc{};
        desc.label       = "dedicated_tex";
        desc.size        = GPUExtent3D{32, 32, 1};
        desc.format      = GPUTextureFormat::RGBA8UNORM;
        desc.usage       = GPUTextureUsage::RENDER_ATTACHMENT;
        desc.memory_hint = GPUMemoryHint::dedicated();

        FrameGraphTexture tex;
        tex.create(&allocator, desc);
        CHECK_EQ(tex.state.sync, GPUBarrierSync::NONE);

        FrameGraphBarrierBatch barriers;
        tex.pre_write(nullptr, nullptr, FrameGraphWriteOp::RENDER, &barriers);

        REQUIRE_EQ(barriers.texture_barriers.size(), 1);
        const auto& b = barriers.texture_barriers[0];
        CHECK_EQ(b.src_layout, GPUBarrierLayout::UNDEFINED);
        CHECK_EQ(b.src_sync, GPUBarrierSync::NONE);
        CHECK_EQ(b.dst_layout, GPUBarrierLayout::RENDER_TARGET);
        CHECK_EQ(b.dst_sync, GPUBarrierSync::RENDER_TARGET);

        tex.destroy(&allocator, desc);
    }

    // Test 2: Aliased texture initial transition must emit an execution barrier (ALL -> target)
    {
        GPUTextureDescriptor desc{};
        desc.label       = "aliased_tex";
        desc.size        = GPUExtent3D{32, 32, 1};
        desc.format      = GPUTextureFormat::RGBA8UNORM;
        desc.usage       = GPUTextureUsage::RENDER_ATTACHMENT;
        desc.memory_hint = GPUMemoryHint::aliased(1);

        FrameGraphTexture tex;
        tex.create(&allocator, desc);
        // Aliased texture starts with ALL sync to synchronize against previous memory owner
        CHECK_EQ(tex.state.sync, GPUBarrierSync::ALL);

        FrameGraphBarrierBatch barriers;
        tex.pre_write(nullptr, nullptr, FrameGraphWriteOp::RENDER, &barriers);

        REQUIRE_EQ(barriers.texture_barriers.size(), 1);
        const auto& b = barriers.texture_barriers[0];
        CHECK_EQ(b.src_layout, GPUBarrierLayout::UNDEFINED);
        CHECK_EQ(b.src_sync, GPUBarrierSync::ALL);
        CHECK_EQ(b.dst_layout, GPUBarrierLayout::RENDER_TARGET);
        CHECK_EQ(b.dst_sync, GPUBarrierSync::RENDER_TARGET);

        tex.destroy(&allocator, desc);
    }

    // Test 3: Aliased buffer initial transition
    {
        GPUBufferDescriptor desc{};
        desc.label       = "aliased_buf";
        desc.size        = 1024;
        desc.usage       = GPUBufferUsage::STORAGE;
        desc.memory_hint = GPUMemoryHint::aliased(2);

        FrameGraphBuffer buf;
        buf.create(&allocator, desc);
        CHECK_EQ(buf.state.sync, GPUBarrierSync::ALL);

        FrameGraphBarrierBatch barriers;
        buf.pre_write(nullptr, nullptr, FrameGraphWriteOp::WRITE, &barriers);

        REQUIRE_EQ(barriers.buffer_barriers.size(), 1);
        const auto& b = barriers.buffer_barriers[0];
        CHECK_EQ(b.src_sync, GPUBarrierSync::ALL);
        CHECK_EQ(b.dst_sync, GPUBarrierSync::ALL);

        buf.destroy(&allocator, desc);
    }
}

TEST_CASE("fg::aliased_hazard_tracking" * doctest::description("Aliasing Hazard Tracking & Predecessor Identification"))
{
    // A:[0, 1], B:[1, 2], C:[2, 3]
    Vector<ResourceLifetimeInterval> intervals(3);
    intervals[0] = {10, 0, 1, true}; // pid 10
    intervals[1] = {20, 1, 2, true}; // pid 20
    intervals[2] = {30, 2, 3, true}; // pid 30

    auto plan = FrameGraphMemoryPlanner::compute_plan(intervals);
    REQUIRE_EQ(plan.resource_hints.size(), 3);
    REQUIRE_EQ(plan.has_aliased_predecessor.size(), 3);
    REQUIRE_EQ(plan.predecessor_physical_id.size(), 3);

    // Resource 0 (A) is the first occupant of slot 1 -> no predecessor
    CHECK_FALSE(plan.has_aliased_predecessor[0]);
    CHECK_EQ(plan.predecessor_physical_id[0], ~0u);

    // Resource 1 (B) is the first occupant of slot 2 -> no predecessor
    CHECK_FALSE(plan.has_aliased_predecessor[1]);
    CHECK_EQ(plan.predecessor_physical_id[1], ~0u);

    // Resource 2 (C) reuses slot 1 from Resource 0 (A) -> aliased predecessor is pid 10!
    CHECK(plan.has_aliased_predecessor[2]);
    CHECK_EQ(plan.predecessor_physical_id[2], 10);
    CHECK_EQ(plan.resource_hints[2].slot, plan.resource_hints[0].slot);
}

TEST_CASE("fg::async_compute_pass_declaration" * doctest::description("Async Compute Pass Queue Declaration & Builders"))
{
    FrameGraphBuilder builder;

    struct PassData
    {
    };

    auto p1 = builder.add_pass<PassData>(
        "GraphicsPass",
        [](PassData&, FrameGraphPassBuilder& pb) {
            CHECK_EQ(pb.get_queue(), GPUQueueType::DEFAULT);
        },
        [](const PassData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto p2 = builder.add_pass<PassData>(
        "ExplicitComputePass",
        [](PassData&, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            CHECK_EQ(pb.get_queue(), GPUQueueType::COMPUTE);
        },
        [](const PassData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    CHECK_FALSE(graph->has_async_compute()); // culled because unreferenced
}

TEST_CASE("fg::async_compute_single_queue_batch" * doctest::description("Single-Queue Fast Path Batch Generation"))
{
    ResourceRetire retire;
    retire.init(2u);

    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator(&retire);

    GPUTextureDescriptor desc{};
    desc.label  = "tex";
    desc.size   = GPUExtent3D{16, 16, 1};
    desc.format = GPUTextureFormat::RGBA8UNORM;
    desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT;

    struct Data
    {
        FrameGraph::TextureHandle tex;
    };

    builder.add_pass<Data>(
        "GPass1",
        [&](Data& d, FrameGraphPassBuilder& pb) {
            d.tex = pb.create<FrameGraphTexture>(desc);
            d.tex = pb.render(d.tex);
            pb.preserve();
        },
        [](const Data&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    CHECK_FALSE(graph->has_async_compute());
    CHECK_EQ(graph->get_sync_points().size(), 0);
    REQUIRE_EQ(graph->get_queue_batches().size(), 1);
    CHECK_EQ(graph->get_queue_batches()[0].queue_type, GPUQueueType::DEFAULT);

    graph->execute(nullptr, &allocator);
}

TEST_CASE("fg::async_compute_cross_queue_sync" * doctest::description("Async Compute Cross-Queue Synchronization & Batching"))
{
    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator;

    GPUTextureDescriptor tex_desc{};
    tex_desc.label  = "depth_tex";
    tex_desc.size   = GPUExtent3D{32, 32, 1};
    tex_desc.format = GPUTextureFormat::DEPTH32FLOAT;
    tex_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;

    GPUBufferDescriptor buf_desc{};
    buf_desc.label = "light_grid";
    buf_desc.size  = 256;
    buf_desc.usage = GPUBufferUsage::STORAGE;

    struct PassAData
    {
        FrameGraph::TextureHandle depth;
    };

    struct PassBData
    {
        FrameGraph::TextureHandle depth;
        FrameGraph::BufferHandle  grid;
    };

    struct PassCData
    {
        FrameGraph::TextureHandle depth;
        FrameGraph::BufferHandle  grid;
    };

    // Pass A: Graphics queue produces depth
    auto pass_a = builder.add_pass<PassAData>(
        "DepthPrepass",
        [&](PassAData& d, FrameGraphPassBuilder& pb) {
            d.depth = pb.create<FrameGraphTexture>(tex_desc);
            d.depth = pb.render(d.depth);
        },
        [](const PassAData&, FrameGraphResources&, FrameGraphContext*) {
        });

    // Pass B: Async Compute queue reads depth, produces light grid buffer
    auto pass_b = builder.add_pass<PassBData>(
        "ClusteredLightCulling",
        [&](PassBData& d, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            d.depth = pb.read(pass_a.depth);
            d.grid  = pb.create<FrameGraphBuffer>(buf_desc);
            d.grid  = pb.write(d.grid);
        },
        [](const PassBData&, FrameGraphResources&, FrameGraphContext*) {
        });

    // Pass C: Graphics queue reads light grid buffer and preserves
    builder.add_pass<PassCData>(
        "DeferredLighting",
        [&](PassCData& d, FrameGraphPassBuilder& pb) {
            d.grid = pb.read(pass_b.grid);
            pb.preserve();
        },
        [](const PassCData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);

    // Multi-queue async compute detected
    CHECK(graph->has_async_compute());

    // Should create 2 cross-queue sync points:
    // S0: DEFAULT (Pass A) -> COMPUTE (Pass B)
    // S1: COMPUTE (Pass B) -> DEFAULT (Pass C)
    auto sync_points = graph->get_sync_points();
    REQUIRE_EQ(sync_points.size(), 2);

    CHECK_EQ(sync_points[0].from_queue, GPUQueueType::DEFAULT);
    CHECK_EQ(sync_points[0].to_queue, GPUQueueType::COMPUTE);

    CHECK_EQ(sync_points[1].from_queue, GPUQueueType::COMPUTE);
    CHECK_EQ(sync_points[1].to_queue, GPUQueueType::DEFAULT);

    // Should partition into 3 discrete queue batches:
    // Batch 0: DEFAULT (DepthPrepass), signals S0
    // Batch 1: COMPUTE (ClusteredLightCulling), waits S0, signals S1
    // Batch 2: DEFAULT (DeferredLighting), waits S1
    auto batches = graph->get_queue_batches();
    REQUIRE_EQ(batches.size(), 3);

    CHECK_EQ(batches[0].queue_type, GPUQueueType::DEFAULT);
    CHECK_EQ(batches[0].wait_syncs.size(), 0);
    REQUIRE_EQ(batches[0].signal_syncs.size(), 1);
    CHECK_EQ(batches[0].signal_syncs[0], 0);

    CHECK_EQ(batches[1].queue_type, GPUQueueType::COMPUTE);
    REQUIRE_EQ(batches[1].wait_syncs.size(), 1);
    CHECK_EQ(batches[1].wait_syncs[0], 0);
    REQUIRE_EQ(batches[1].signal_syncs.size(), 1);
    CHECK_EQ(batches[1].signal_syncs[0], 1);

    CHECK_EQ(batches[2].queue_type, GPUQueueType::DEFAULT);
    REQUIRE_EQ(batches[2].wait_syncs.size(), 1);
    CHECK_EQ(batches[2].wait_syncs[0], 1);
    CHECK_EQ(batches[2].signal_syncs.size(), 0);

    // Execute multi-queue graph with allocator
    graph->execute(nullptr, &allocator);
}

TEST_CASE("fg::multi_queue_concurrent_aliasing_prevented" * doctest::description("Unsynchronized Multi-Queue Passes Must Not Share Alias Slots"))
{
    ResourceRetire retire;
    retire.init(2u);

    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator(&retire);

    GPUTextureDescriptor desc{};
    desc.label  = "concurrent_tex";
    desc.size   = GPUExtent3D{64, 64, 1};
    desc.format = GPUTextureFormat::RGBA8UNORM;
    desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::STORAGE_BINDING;

    struct Data
    {
        FrameGraph::TextureHandle tex;
    };

    // Independent Pass A on Graphics queue
    builder.add_pass<Data>(
        "GraphicsBranch",
        [&](Data& d, FrameGraphPassBuilder& pb) {
            d.tex = pb.create<FrameGraphTexture>(desc);
            d.tex = pb.render(d.tex);
            pb.preserve();
        },
        [](const Data&, FrameGraphResources&, FrameGraphContext*) {
        });

    // Independent Pass B on Async Compute queue (no dependency edge from GraphicsBranch)
    builder.add_pass<Data>(
        "ComputeBranch",
        [&](Data& d, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            d.tex = pb.create<FrameGraphTexture>(desc);
            d.tex = pb.write(d.tex);
            pb.preserve();
        },
        [](const Data&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    CHECK(graph->has_async_compute());
    CHECK_EQ(graph->get_sync_points().size(), 0);
    REQUIRE_EQ(graph->physical_resource_count(), 2);

    auto hint0 = graph->get_physical_resource(0)->get_memory_hint();
    auto hint1 = graph->get_physical_resource(1)->get_memory_hint();
    CHECK(hint0.is_aliased());
    CHECK(hint1.is_aliased());
    CHECK_NE(hint0.slot, hint1.slot);

    graph->execute(nullptr, &allocator);
}

TEST_CASE("fg::multi_queue_synced_aliasing_allowed" * doctest::description("Synchronized Cross-Queue Passes May Share Alias Slots"))
{
    ResourceRetire retire;
    retire.init(2u);

    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator(&retire);

    GPUTextureDescriptor desc{};
    desc.label  = "synced_tex";
    desc.size   = GPUExtent3D{64, 64, 1};
    desc.format = GPUTextureFormat::RGBA8UNORM;
    desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;

    struct PassAData
    {
        FrameGraph::TextureHandle tex_a;
        FrameGraph::TextureHandle sync_token;
    };

    struct PassBData
    {
        FrameGraph::TextureHandle sync_token;
        FrameGraph::TextureHandle tex_b;
    };

    auto pass_a = builder.add_pass<PassAData>(
        "GraphicsProducer",
        [&](PassAData& d, FrameGraphPassBuilder& pb) {
            d.tex_a      = pb.create<FrameGraphTexture>(desc);
            d.tex_a      = pb.render(d.tex_a);
            d.sync_token = pb.create<FrameGraphTexture>(desc);
            d.sync_token = pb.render(d.sync_token);
        },
        [](const PassAData&, FrameGraphResources&, FrameGraphContext*) {
        });

    builder.add_pass<PassBData>(
        "ComputeConsumer",
        [&](PassBData& d, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            d.sync_token = pb.read(pass_a.sync_token);
            d.tex_b      = pb.create<FrameGraphTexture>(desc);
            d.tex_b      = pb.write(d.tex_b);
            pb.preserve();
        },
        [](const PassBData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    CHECK(graph->has_async_compute());
    REQUIRE_EQ(graph->get_sync_points().size(), 1);
    REQUIRE_EQ(graph->physical_resource_count(), 3);

    // tex_a (pid 0) is only used in Pass A, which happens-before Pass B via sync_token (pid 1).
    // tex_b (pid 2) is only used in Pass B, so it can safely alias tex_a's slot.
    auto hint_a = graph->get_physical_resource(0)->get_memory_hint();
    auto hint_b = graph->get_physical_resource(2)->get_memory_hint();
    CHECK(hint_a.is_aliased());
    CHECK(hint_b.is_aliased());
    CHECK_EQ(hint_a.slot, hint_b.slot);

    graph->execute(nullptr, &allocator);
}

TEST_CASE("fg::multi_queue_transitive_aliasing_allowed" * doctest::description("Transitive Cross-Queue Dependencies Allow Safe Aliasing"))
{
    ResourceRetire retire;
    retire.init(2u);

    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator(&retire);

    GPUTextureDescriptor desc{};
    desc.label  = "transitive_tex";
    desc.size   = GPUExtent3D{64, 64, 1};
    desc.format = GPUTextureFormat::RGBA8UNORM;
    desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;

    struct PassAData
    {
        FrameGraph::TextureHandle tex_a;
        FrameGraph::TextureHandle token_ab;
    };

    struct PassBData
    {
        FrameGraph::TextureHandle token_ab;
        FrameGraph::TextureHandle token_bc;
    };

    struct PassCData
    {
        FrameGraph::TextureHandle token_bc;
        FrameGraph::TextureHandle tex_c;
    };

    FrameGraphTexture imported_ab{};
    imported_ab.texture = GPUTextureHandle{1001};
    auto tok_ab         = builder.import(imported_ab);

    FrameGraphTexture imported_bc{};
    imported_bc.texture = GPUTextureHandle{1002};
    auto tok_bc         = builder.import(imported_bc);

    // Graphics A -> Compute B -> Graphics C: tex_a (A) happens-before tex_c (C) transitively
    auto pass_a = builder.add_pass<PassAData>(
        "GraphicsA",
        [&](PassAData& d, FrameGraphPassBuilder& pb) {
            d.tex_a    = pb.create<FrameGraphTexture>(desc);
            d.tex_a    = pb.render(d.tex_a);
            d.token_ab = pb.write(tok_ab);
        },
        [](const PassAData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto pass_b = builder.add_pass<PassBData>(
        "ComputeB",
        [&](PassBData& d, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            d.token_ab = pb.read(pass_a.token_ab);
            d.token_bc = pb.write(tok_bc);
        },
        [](const PassBData&, FrameGraphResources&, FrameGraphContext*) {
        });

    builder.add_pass<PassCData>(
        "GraphicsC",
        [&](PassCData& d, FrameGraphPassBuilder& pb) {
            d.token_bc = pb.read(pass_b.token_bc);
            d.tex_c    = pb.create<FrameGraphTexture>(desc);
            d.tex_c    = pb.render(d.tex_c);
            pb.preserve();
        },
        [](const PassCData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    REQUIRE_EQ(graph->physical_resource_count(), 4);

    // pid 0 = imported_ab, pid 1 = imported_bc, pid 2 = tex_a, pid 3 = tex_c
    auto hint_a = graph->get_physical_resource(2)->get_memory_hint();
    auto hint_c = graph->get_physical_resource(3)->get_memory_hint();
    CHECK(hint_a.is_aliased());
    CHECK(hint_c.is_aliased());
    CHECK_EQ(hint_a.slot, hint_c.slot);
}

TEST_CASE("fg::multi_queue_fanout_consumer_aliasing" * doctest::description("Resource Read by Multiple Queues Must Not Alias While Any Consumer Is Unsynchronized"))
{
    ResourceRetire retire;
    retire.init(2u);

    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator(&retire);

    GPUTextureDescriptor desc{};
    desc.label  = "fanout_tex";
    desc.size   = GPUExtent3D{64, 64, 1};
    desc.format = GPUTextureFormat::RGBA8UNORM;
    desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;

    struct ProducerData
    {
        FrameGraph::TextureHandle shared_tex;
    };

    struct GraphicsConsumerData
    {
        FrameGraph::TextureHandle shared_tex;
        FrameGraph::TextureHandle gfx_out;
    };

    struct ComputeConsumerData
    {
        FrameGraph::TextureHandle shared_tex;
        FrameGraph::TextureHandle cmp_out;
    };

    auto prod = builder.add_pass<ProducerData>(
        "GraphicsProducer",
        [&](ProducerData& d, FrameGraphPassBuilder& pb) {
            d.shared_tex = pb.create<FrameGraphTexture>(desc);
            d.shared_tex = pb.render(d.shared_tex);
        },
        [](const ProducerData&, FrameGraphResources&, FrameGraphContext*) {
        });

    builder.add_pass<GraphicsConsumerData>(
        "GraphicsConsumer",
        [&](GraphicsConsumerData& d, FrameGraphPassBuilder& pb) {
            d.shared_tex = pb.read(prod.shared_tex);
            d.gfx_out    = pb.create<FrameGraphTexture>(desc);
            d.gfx_out    = pb.render(d.gfx_out);
            pb.preserve();
        },
        [](const GraphicsConsumerData&, FrameGraphResources&, FrameGraphContext*) {
        });

    builder.add_pass<ComputeConsumerData>(
        "ComputeConsumer",
        [&](ComputeConsumerData& d, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            d.shared_tex = pb.read(prod.shared_tex);
            d.cmp_out    = pb.create<FrameGraphTexture>(desc);
            d.cmp_out    = pb.write(d.cmp_out);
            pb.preserve();
        },
        [](const ComputeConsumerData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    REQUIRE_EQ(graph->physical_resource_count(), 3);

    // shared_tex (pid 0) is read by both GraphicsConsumer and ComputeConsumer, which are concurrent
    // with each other -> neither gfx_out (pid 1) nor cmp_out (pid 2) may alias shared_tex (pid 0).
    auto hint_shared = graph->get_physical_resource(0)->get_memory_hint();
    auto hint_gfx    = graph->get_physical_resource(1)->get_memory_hint();
    auto hint_cmp    = graph->get_physical_resource(2)->get_memory_hint();
    CHECK_NE(hint_shared.slot, hint_gfx.slot);
    CHECK_NE(hint_shared.slot, hint_cmp.slot);
}

TEST_CASE("fg::multi_queue_sync_fence_retirement" * doctest::description("Multi-Queue FrameGraph Retires Sync Fences via ResourceRetire"))
{
    auto device = RHI::get_current_device();

    ResourceRetire retire;
    retire.init(2u);

    FrameGraphBuilder   builder;
    FrameGraphAllocator allocator(&retire);

    GPUTextureDescriptor desc{};
    desc.label  = "fence_retire_tex";
    desc.size   = GPUExtent3D{32, 32, 1};
    desc.format = GPUTextureFormat::RGBA8UNORM;
    desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;

    struct PassAData
    {
        FrameGraph::TextureHandle token;
    };

    struct PassBData
    {
        FrameGraph::TextureHandle token;
    };

    auto pass_a = builder.add_pass<PassAData>(
        "GraphicsProducer",
        [&](PassAData& d, FrameGraphPassBuilder& pb) {
            d.token = pb.create<FrameGraphTexture>(desc);
            d.token = pb.render(d.token);
        },
        [](const PassAData&, FrameGraphResources&, FrameGraphContext*) {
        });

    builder.add_pass<PassBData>(
        "ComputeConsumer",
        [&](PassBData& d, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            d.token = pb.read(pass_a.token);
            pb.preserve();
        },
        [](const PassBData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    REQUIRE_EQ(graph->get_sync_points().size(), 1u);

    FrameGraphContext ctx{};
    ctx.device = device;

    graph->execute(&ctx, &allocator);
    CHECK_EQ(retire.get_queue<GPUFence>().size(), 1u);

    retire.tick();
    CHECK_EQ(retire.get_queue<GPUFence>().size(), 1u);

    retire.tick();
    CHECK_EQ(retire.get_queue<GPUFence>().size(), 0u);
}

TEST_CASE("fg::allocator_retire_and_cross_queue_timeline" * doctest::description("FrameGraphAllocator defers reclamation via ResourceRetire and prevents unsafe cross-queue aliasing"))
{
    auto device = RHI::get_current_device();

    ResourceRetire retire;
    retire.init(2u);

    FrameGraphAllocator allocator(&retire);

    SUBCASE("Reclamation routes through ResourceRetire instead of immediate delete")
    {
        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "fg_retire_buf";
        buf_desc.size  = 128;
        buf_desc.usage = GPUBufferUsage::STORAGE;
        auto buf       = allocator.allocate(buf_desc);
        allocator.recycle(buf_desc, buf);

        GPUTextureDescriptor tex_desc{};
        tex_desc.label  = "fg_retire_tex";
        tex_desc.size   = GPUExtent3D{32, 32, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
        auto tex        = allocator.allocate(tex_desc);
        allocator.recycle(tex_desc, tex);

        allocator.reclaim_unused();
        CHECK_EQ(allocator.allocated_buffer_count(), 0u);
        CHECK_EQ(allocator.allocated_texture_count(), 0u);
        CHECK_EQ(retire.get_queue<GPUBuffer>().size(), 1u);
        CHECK_EQ(retire.get_queue<GPUTexture>().size(), 1u);
        CHECK_EQ(retire.get_queue<GPUTextureView>().size(), 1u);

        retire.tick();
        CHECK_EQ(retire.size(), 3u);
        retire.tick();
        CHECK(retire.empty());
    }

    SUBCASE("Cross-queue reuse waits for producer queue timeline completion")
    {
        GPUTextureDescriptor tex_desc{};
        tex_desc.label  = "fg_cross_queue_tex";
        tex_desc.size   = GPUExtent3D{16, 16, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;

        auto        cmd_cmp  = device.create_command_buffer({.queue = GPUQueueType::COMPUTE});
        const ulong cmp_tick = allocator.get_timeline().signal(device, cmd_cmp, GPUQueueType::COMPUTE);

        auto tex1 = allocator.allocate(tex_desc, GPUQueueType::COMPUTE);
        allocator.recycle(tex_desc, tex1, GPUQueueType::COMPUTE, cmp_tick);

        // Compute timeline has not been polled yet -> DEFAULT queue must NOT alias tex1
        auto tex2 = allocator.allocate(tex_desc, GPUQueueType::DEFAULT);
        CHECK_NE(tex1.texture, tex2.texture);
        CHECK_EQ(allocator.allocated_texture_count(), 2u);

        allocator.recycle(tex_desc, tex2, GPUQueueType::DEFAULT, 0);

        // Advance allocator timeline (polls COMPUTE fence -> completes cmp_tick)
        allocator.tick();
        CHECK(allocator.get_timeline().is_completed(GPUQueueType::COMPUTE, cmp_tick));

        // Now DEFAULT queue can safely reuse tex1
        auto tex3 = allocator.allocate(tex_desc, GPUQueueType::DEFAULT);
        CHECK_EQ(tex3.texture, tex1.texture);
        CHECK_EQ(allocator.allocated_texture_count(), 2u);
    }
}

TEST_CASE("fg::barrier_dependency_elision" * doctest::description("Unified Read/Write Barrier Elision & Dependency Separation"))
{
    SUBCASE("Texture Write-after-Write in same state is NOT elided")
    {
        FrameGraphTexture tex;
        tex.format = GPUTextureFormat::RGBA8UNORM;
        tex.state  = undefined_texture_state();

        FrameGraphBarrierBatch barriers;
        tex.pre_write(nullptr, nullptr, FrameGraphWriteOp::WRITE, &barriers);
        REQUIRE_EQ(barriers.texture_barriers.size(), 1);
        CHECK(tex.written);

        // Consecutive WRITE in the same UNORDERED_ACCESS state must still emit memory + execution barrier
        tex.pre_write(nullptr, nullptr, FrameGraphWriteOp::WRITE, &barriers);
        REQUIRE_EQ(barriers.texture_barriers.size(), 2);
        const auto& waw = barriers.texture_barriers[1];
        CHECK_EQ(waw.src_layout, GPUBarrierLayout::UNORDERED_ACCESS);
        CHECK_EQ(waw.dst_layout, GPUBarrierLayout::UNORDERED_ACCESS);
        CHECK_EQ(waw.src_access, GPUBarrierAccess::UNORDERED_ACCESS);
        CHECK_EQ(waw.dst_access, GPUBarrierAccess::UNORDERED_ACCESS);

        // Consecutive RENDER in the same RENDER_TARGET state must also NOT be elided
        tex.pre_write(nullptr, nullptr, FrameGraphWriteOp::RENDER, &barriers);
        REQUIRE_EQ(barriers.texture_barriers.size(), 3);
        tex.pre_write(nullptr, nullptr, FrameGraphWriteOp::RENDER, &barriers);
        REQUIRE_EQ(barriers.texture_barriers.size(), 4);
        const auto& render_waw = barriers.texture_barriers[3];
        CHECK_EQ(render_waw.src_layout, GPUBarrierLayout::RENDER_TARGET);
        CHECK_EQ(render_waw.dst_layout, GPUBarrierLayout::RENDER_TARGET);
        CHECK_EQ(render_waw.src_access, GPUBarrierAccess::RENDER_TARGET);
        CHECK_EQ(render_waw.dst_access, GPUBarrierAccess::RENDER_TARGET);
    }

    SUBCASE("Buffer RaR elision, WaR execution-only, WaW non-elision, and RaW memory+execution")
    {
        FrameGraphBuffer buf;
        buf.size  = 1024;
        buf.state = undefined_buffer_state();

        FrameGraphBarrierBatch barriers;

        // Initial SAMPLE from undefined -> 1 barrier, written=false
        buf.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);
        REQUIRE_EQ(barriers.buffer_barriers.size(), 1);
        CHECK_FALSE(buf.written);

        // Read-after-Read in same state -> elided
        buf.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);
        CHECK_EQ(barriers.buffer_barriers.size(), 1);

        // Write-after-Read -> execution-only barrier (NO_ACCESS -> NO_ACCESS)
        buf.pre_write(nullptr, nullptr, FrameGraphWriteOp::WRITE, &barriers);
        REQUIRE_EQ(barriers.buffer_barriers.size(), 2);
        CHECK(buf.written);
        CHECK_EQ(barriers.buffer_barriers[1].src_access, GPUBarrierAccess::NO_ACCESS);
        CHECK_EQ(barriers.buffer_barriers[1].dst_access, GPUBarrierAccess::NO_ACCESS);

        // Write-after-Write in same state -> NOT elided, full memory + execution barrier
        buf.pre_write(nullptr, nullptr, FrameGraphWriteOp::WRITE, &barriers);
        REQUIRE_EQ(barriers.buffer_barriers.size(), 3);
        CHECK_EQ(barriers.buffer_barriers[2].src_access, GPUBarrierAccess::UNORDERED_ACCESS);
        CHECK_EQ(barriers.buffer_barriers[2].dst_access, GPUBarrierAccess::UNORDERED_ACCESS);

        // Read-after-Write -> memory + execution barrier, resets written=false
        buf.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);
        REQUIRE_EQ(barriers.buffer_barriers.size(), 4);
        CHECK_FALSE(buf.written);
        CHECK_EQ(barriers.buffer_barriers[3].src_access, GPUBarrierAccess::UNORDERED_ACCESS);
        CHECK_EQ(barriers.buffer_barriers[3].dst_access, GPUBarrierAccess::SHADER_RESOURCE);
    }

    SUBCASE("Aliased buffer initial pre_read emits execution barrier")
    {
        FrameGraphBuffer buf;
        buf.size  = 512;
        buf.state = aliased_undefined_buffer_state();

        FrameGraphBarrierBatch barriers;
        buf.pre_read(nullptr, nullptr, FrameGraphReadOp::SAMPLE, &barriers);
        REQUIRE_EQ(barriers.buffer_barriers.size(), 1);
        CHECK_EQ(barriers.buffer_barriers[0].src_sync, GPUBarrierSync::ALL);
        CHECK_EQ(barriers.buffer_barriers[0].src_access, GPUBarrierAccess::NO_ACCESS);
        CHECK_EQ(barriers.buffer_barriers[0].dst_access, GPUBarrierAccess::NO_ACCESS);
    }

    SUBCASE("Cross-queue transition clears src_sync on destination queue")
    {
        FrameGraphPass compute_pass("ComputeWrite");
        compute_pass.set_queue(GPUQueueType::COMPUTE);

        FrameGraphPass graphics_pass("GraphicsRead");
        graphics_pass.set_queue(GPUQueueType::DEFAULT);

        FrameGraphTexture tex;
        tex.format = GPUTextureFormat::RGBA8UNORM;
        tex.state  = undefined_texture_state();

        FrameGraphBarrierBatch barriers;
        tex.pre_write(nullptr, &compute_pass, FrameGraphWriteOp::WRITE, &barriers);
        CHECK_EQ(tex.queue, GPUQueueType::COMPUTE);

        tex.pre_read(nullptr, &graphics_pass, FrameGraphReadOp::SAMPLE, &barriers);
        REQUIRE_EQ(barriers.texture_barriers.size(), 2);
        CHECK_EQ(tex.queue, GPUQueueType::DEFAULT);
        CHECK_EQ(barriers.texture_barriers[1].src_sync, GPUBarrierSync::NONE);
        CHECK_EQ(barriers.texture_barriers[1].src_access, GPUBarrierAccess::UNORDERED_ACCESS);
        CHECK_EQ(barriers.texture_barriers[1].dst_access, GPUBarrierAccess::SHADER_RESOURCE);
    }
}

TEST_CASE("fg::multi_queue_execute_and_allocator_reuse" * doctest::description("Multi-queue execute signals timeline and gates cross-queue allocator reuse"))
{
    auto device = RHI::get_current_device();
    REQUIRE(device.valid());

    ResourceRetire      retire;
    FrameGraphAllocator allocator(&retire);
    FrameGraphBuilder   builder;

    GPUBufferDescriptor buf_desc{};
    buf_desc.size  = 256;
    buf_desc.usage = GPUBufferUsage::STORAGE;

    struct ComputeData
    {
        FrameGraph::BufferHandle shared_buf;
    };
    struct GraphicsData
    {
        FrameGraph::BufferHandle read_buf;
    };

    auto cmp_data = builder.add_pass<ComputeData>(
        "ComputeProduce",
        [&](ComputeData& data, FrameGraphPassBuilder& pb) {
            pb.set_queue(GPUQueueType::COMPUTE);
            data.shared_buf = pb.create<FrameGraphBuffer>(buf_desc);
            data.shared_buf = pb.write(data.shared_buf);
        },
        [](const ComputeData&, FrameGraphResources&, FrameGraphContext*) {
        });

    builder.add_pass<GraphicsData>(
        "GraphicsConsume",
        [&](GraphicsData& data, FrameGraphPassBuilder& pb) {
            data.read_buf = pb.read(cmp_data.shared_buf);
            pb.preserve();
        },
        [](const GraphicsData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto graph = builder.build();
    REQUIRE(graph != nullptr);
    CHECK(graph->has_async_compute());

    FrameGraphContext ctx{};
    ctx.device = device;
    graph->execute(&ctx, &allocator);

    // Both COMPUTE and DEFAULT queues should have recorded pending timeline checkpoints
    const ulong cmp_submitted = allocator.get_timeline().submitted(GPUQueueType::COMPUTE);
    const ulong gfx_submitted = allocator.get_timeline().submitted(GPUQueueType::DEFAULT);
    CHECK_GE(cmp_submitted, 1u);
    CHECK_GE(gfx_submitted, 1u);
    CHECK_GE(allocator.get_timeline().pending_checkpoints(), 2u);

    // Recycle a COMPUTE buffer at the pending timeline value: DEFAULT queue must NOT reuse it yet
    GPUBufferDescriptor pool_desc{};
    pool_desc.size  = 512;
    pool_desc.usage = GPUBufferUsage::STORAGE;

    auto obj_cmp = allocator.allocate(pool_desc, GPUQueueType::COMPUTE);
    REQUIRE(obj_cmp.valid());
    allocator.recycle(pool_desc, obj_cmp, GPUQueueType::COMPUTE, cmp_submitted);

    auto obj_gfx_while_pending = allocator.allocate(pool_desc, GPUQueueType::DEFAULT);
    REQUIRE(obj_gfx_while_pending.valid());
    CHECK_NE(obj_gfx_while_pending.value, obj_cmp.value);
    allocator.recycle(pool_desc, obj_gfx_while_pending, GPUQueueType::DEFAULT, gfx_submitted);

    // Polling completes MockGPU fences and unblocks cross-queue reuse of obj_cmp on DEFAULT
    allocator.get_timeline().poll();
    auto obj_gfx_after_poll = allocator.allocate(pool_desc, GPUQueueType::DEFAULT);
    CHECK_EQ(obj_gfx_after_poll.value, obj_cmp.value);

    retire.drain();
}

TEST_CASE("fg::multi_queue_external_swapchain_sync" * doctest::description("External swapchain wait/signal attach to first consumer and final writer/present batch"))
{
    auto device = RHI::get_current_device();
    REQUIRE(device.valid());

    struct SyncEvent
    {
        enum Kind
        {
            WAIT,
            SIGNAL,
            PRESENT_BARRIER,
            PASS_DRAW,
            PASS_COMPUTE,
            SUBMIT,
        };
        Kind                    kind;
        GPUCommandEncoderHandle cmd;
        GPUFenceHandle          fence;
    };

    struct ScopedCmdSyncHooks
    {
        RenderAPI*                                 api    = RHI::api();
        decltype(RenderAPI::cmd_wait_fence)        wait   = api->cmd_wait_fence;
        decltype(RenderAPI::cmd_signal_fence)      signal = api->cmd_signal_fence;
        decltype(RenderAPI::cmd_texture_barrier)   texbar = api->cmd_texture_barrier;
        decltype(RenderAPI::submit_command_buffer) submit = api->submit_command_buffer;

        ~ScopedCmdSyncHooks()
        {
            api->cmd_wait_fence        = wait;
            api->cmd_signal_fence      = signal;
            api->cmd_texture_barrier   = texbar;
            api->submit_command_buffer = submit;
        }
    };

    static Vector<SyncEvent> events;
    static GPUFenceHandle    watched_acquire{};
    static GPUFenceHandle    watched_complete{};
    events.clear();

    GPUFence acquire_fence  = device.create_fence();
    GPUFence complete_fence = device.create_fence();
    REQUIRE(acquire_fence.valid());
    REQUIRE(complete_fence.valid());
    watched_acquire  = acquire_fence.handle;
    watched_complete = complete_fence.handle;

    ScopedCmdSyncHooks hooks;
    hooks.api->cmd_wait_fence = [](GPUCommandEncoderHandle cmd, GPUFenceHandle fence, GPUBarrierSyncFlags) {
        if (fence == watched_acquire || fence == watched_complete) {
            events.push_back({SyncEvent::WAIT, cmd, fence});
        }
    };
    hooks.api->cmd_signal_fence = [](GPUCommandEncoderHandle cmd, GPUFenceHandle fence, GPUBarrierSyncFlags) {
        if (fence == watched_acquire || fence == watched_complete) {
            events.push_back({SyncEvent::SIGNAL, cmd, fence});
        }
    };
    hooks.api->cmd_texture_barrier = [](GPUCommandEncoderHandle cmd, GPUTextureBarriers barriers) {
        for (const auto& b : barriers) {
            if (b.dst_layout == GPUBarrierLayout::PRESENT) {
                events.push_back({SyncEvent::PRESENT_BARRIER, cmd, {}});
            }
        }
    };
    hooks.api->submit_command_buffer = [](GPUCommandEncoderHandle cmd) {
        events.push_back({SyncEvent::SUBMIT, cmd, {}});
        return true;
    };

    GPUTextureDescriptor sc_desc{};
    sc_desc.label          = "mock_swapchain";
    sc_desc.size           = GPUExtent3D{64, 64, 1};
    sc_desc.format         = GPUTextureFormat::RGBA8UNORM;
    sc_desc.usage          = GPUTextureUsage::RENDER_ATTACHMENT;
    GPUTexture     sc_tex  = device.create_texture(sc_desc);
    GPUTextureView sc_view = sc_tex.create_view();

    GPUBufferDescriptor buf_desc{};
    buf_desc.size  = 256;
    buf_desc.usage = GPUBufferUsage::STORAGE;

    SUBCASE("multi-queue compute producer followed by swapchain draw and present")
    {
        ResourceRetire      retire;
        FrameGraphAllocator allocator(&retire);
        FrameGraphBuilder   builder;

        FrameGraphTexture imported{};
        imported.texture = sc_tex;
        imported.view    = sc_view;
        imported.format  = GPUTextureFormat::RGBA8UNORM;
        imported.state   = undefined_texture_state();
        auto swapchain   = builder.import(imported);

        struct ComputeData
        {
            FrameGraph::BufferHandle buf;
        };
        struct DrawData
        {
            FrameGraph::BufferHandle  buf;
            FrameGraph::TextureHandle target;
        };

        auto cmp = builder.add_pass<ComputeData>(
            "ComputeProducer",
            [&](ComputeData& d, FrameGraphPassBuilder& pb) {
                pb.set_queue(GPUQueueType::COMPUTE);
                d.buf = pb.create<FrameGraphBuffer>(buf_desc);
                d.buf = pb.write(d.buf);
            },
            [](const ComputeData&, FrameGraphResources&, FrameGraphContext* ctx) {
                events.push_back({SyncEvent::PASS_COMPUTE, ctx->cmdlist.handle, {}});
            });

        auto draw = builder.add_pass<DrawData>(
            "BackbufferDraw",
            [&](DrawData& d, FrameGraphPassBuilder& pb) {
                d.buf    = pb.read(cmp.buf);
                d.target = pb.render(swapchain);
            },
            [](const DrawData&, FrameGraphResources&, FrameGraphContext* ctx) {
                events.push_back({SyncEvent::PASS_DRAW, ctx->cmdlist.handle, {}});
            });

        builder.add_pass(
            "PresentPass",
            [&](FrameGraphPassBuilder& pb) {
                (void)pb.present(draw.target);
                pb.preserve();
            },
            [](FrameGraphResources&, FrameGraphContext*) {
            });

        auto graph = builder.build();
        REQUIRE(graph != nullptr);
        REQUIRE(graph->has_async_compute());

        GPUCommandBuffer  caller_cmd = device.create_command_buffer({.queue = GPUQueueType::DEFAULT});
        FrameGraphContext ctx{};
        ctx.device  = device;
        ctx.cmdlist = caller_cmd;
        ctx.external_waits.push_back({acquire_fence, GPUBarrierSync::PIXEL_SHADING, swapchain});
        ctx.external_signals.push_back({complete_fence, GPUBarrierSync::RENDER_TARGET, swapchain});

        graph->execute(&ctx, &allocator);

        // Caller command must be restored and must not carry the swapchain wait or signal
        CHECK_EQ(ctx.cmdlist.handle, caller_cmd.handle);

        usize                   wait_idx    = ~0ull;
        usize                   draw_idx    = ~0ull;
        usize                   present_idx = ~0ull;
        usize                   signal_idx  = ~0ull;
        usize                   submit_idx  = ~0ull;
        GPUCommandEncoderHandle draw_cmd{};
        GPUCommandEncoderHandle compute_cmd{};

        for (usize i = 0; i < events.size(); ++i) {
            const auto& e = events[i];
            if (e.kind == SyncEvent::PASS_COMPUTE) compute_cmd = e.cmd;
            if (e.kind == SyncEvent::PASS_DRAW) {
                draw_idx = i;
                draw_cmd = e.cmd;
            }
            if (e.kind == SyncEvent::WAIT && e.fence == acquire_fence.handle) {
                CHECK_EQ(wait_idx, ~0ull);
                wait_idx = i;
            }
            if (e.kind == SyncEvent::PRESENT_BARRIER) present_idx = i;
            if (e.kind == SyncEvent::SIGNAL && e.fence == complete_fence.handle) {
                CHECK_EQ(signal_idx, ~0ull);
                signal_idx = i;
            }
        }

        REQUIRE_NE(wait_idx, ~0ull);
        REQUIRE_NE(draw_idx, ~0ull);
        REQUIRE_NE(present_idx, ~0ull);
        REQUIRE_NE(signal_idx, ~0ull);

        // Wait must be on the draw batch (not compute, not caller) before the draw executes
        CHECK_NE(events[wait_idx].cmd, caller_cmd.handle);
        CHECK_NE(events[wait_idx].cmd, compute_cmd);
        CHECK_EQ(events[wait_idx].cmd, draw_cmd);
        CHECK_LT(wait_idx, draw_idx);

        // Signal must follow both the draw and the PRESENT_SRC barrier on the same batch, before submit
        CHECK_NE(events[signal_idx].cmd, caller_cmd.handle);
        CHECK_EQ(events[signal_idx].cmd, events[present_idx].cmd);
        CHECK_LT(draw_idx, signal_idx);
        CHECK_LT(present_idx, signal_idx);

        for (usize i = signal_idx + 1; i < events.size(); ++i) {
            if (events[i].kind == SyncEvent::SUBMIT && events[i].cmd == events[signal_idx].cmd) {
                submit_idx = i;
                break;
            }
        }
        CHECK_NE(submit_idx, ~0ull);

        retire.drain();
    }

    SUBCASE("single-queue swapchain draw and present")
    {
        ResourceRetire      retire;
        FrameGraphAllocator allocator(&retire);
        FrameGraphBuilder   builder;

        FrameGraphTexture imported{};
        imported.texture = sc_tex;
        imported.view    = sc_view;
        imported.format  = GPUTextureFormat::RGBA8UNORM;
        imported.state   = undefined_texture_state();
        auto swapchain   = builder.import(imported);

        struct DrawData
        {
            FrameGraph::TextureHandle target;
        };

        auto draw = builder.add_pass<DrawData>(
            "BackbufferDraw",
            [&](DrawData& d, FrameGraphPassBuilder& pb) {
                d.target = pb.render(swapchain);
            },
            [](const DrawData&, FrameGraphResources&, FrameGraphContext* ctx) {
                events.push_back({SyncEvent::PASS_DRAW, ctx->cmdlist.handle, {}});
            });

        builder.add_pass(
            "PresentPass",
            [&](FrameGraphPassBuilder& pb) {
                (void)pb.present(draw.target);
                pb.preserve();
            },
            [](FrameGraphResources&, FrameGraphContext*) {
            });

        auto graph = builder.build();
        REQUIRE(graph != nullptr);
        CHECK_FALSE(graph->has_async_compute());

        GPUCommandBuffer  caller_cmd = device.create_command_buffer({.queue = GPUQueueType::DEFAULT});
        FrameGraphContext ctx{};
        ctx.device  = device;
        ctx.cmdlist = caller_cmd;
        ctx.external_waits.push_back({acquire_fence, GPUBarrierSync::PIXEL_SHADING, swapchain});
        ctx.external_signals.push_back({complete_fence, GPUBarrierSync::RENDER_TARGET, swapchain});

        graph->execute(&ctx, &allocator);

        usize wait_idx    = ~0ull;
        usize draw_idx    = ~0ull;
        usize present_idx = ~0ull;
        usize signal_idx  = ~0ull;

        for (usize i = 0; i < events.size(); ++i) {
            const auto& e = events[i];
            if (e.kind == SyncEvent::WAIT && e.fence == acquire_fence.handle) wait_idx = i;
            if (e.kind == SyncEvent::PASS_DRAW) draw_idx = i;
            if (e.kind == SyncEvent::PRESENT_BARRIER) present_idx = i;
            if (e.kind == SyncEvent::SIGNAL && e.fence == complete_fence.handle) signal_idx = i;
        }

        REQUIRE_NE(wait_idx, ~0ull);
        REQUIRE_NE(draw_idx, ~0ull);
        REQUIRE_NE(present_idx, ~0ull);
        REQUIRE_NE(signal_idx, ~0ull);

        CHECK_EQ(events[wait_idx].cmd, caller_cmd.handle);
        CHECK_EQ(events[signal_idx].cmd, caller_cmd.handle);
        CHECK_LT(wait_idx, draw_idx);
        CHECK_LT(draw_idx, signal_idx);
        CHECK_LT(present_idx, signal_idx);

        retire.drain();
    }

    sc_view.destroy();
    sc_tex.destroy();
    acquire_fence.destroy();
    complete_fence.destroy();
}

TEST_CASE("fg::allocator_device_ownership" * doctest::description("A6: Backend slot uniqueness and FrameGraphAllocator device-bound ownership"))
{
    auto mock_dev = RHI::get_current_device();
    REQUIRE(mock_dev.valid());
    CHECK_EQ(mock_dev.backend(), RHIBackend::MOCKGPU);

    // Reject duplicate live instance of the same backend
    RHIDescriptor dup_mock_desc{};
    dup_mock_desc.backend = RHIBackend::MOCKGPU;
    auto dup_mock         = RHI::init(dup_mock_desc);
    CHECK(!dup_mock);

    // Initialize SoftGPU alongside MockGPU (SoftGPU becomes the global active backend)
    RHIDescriptor soft_desc{};
    soft_desc.backend = RHIBackend::SOFTGPU;
    auto soft_rhi     = RHI::init(soft_desc);
    REQUIRE(soft_rhi);

    auto soft_adapter = soft_rhi->request_adapter();
    auto soft_dev     = soft_adapter.request_device({});
    REQUIRE(soft_dev.valid());
    CHECK_NE(mock_dev.rhi, soft_dev.rhi);

    // Reject duplicate live SoftGPU too
    auto dup_soft = RHI::init(soft_desc);
    CHECK(!dup_soft);

    const ubyte soft_slot = soft_dev.rhi;

    // 1. Allocate on MockGPU while SoftGPU is global current device; destroy MockGPU pool first
    {
        FrameGraphAllocator mock_alloc(nullptr, mock_dev);

        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "fg_a6_mock_buf";
        buf_desc.size  = 128;
        buf_desc.usage = GPUBufferUsage::STORAGE;

        auto buf = mock_alloc.allocate(buf_desc);
        CHECK(buf.valid());
        CHECK_EQ(buf.rhi(), mock_dev.rhi);

        GPUTextureDescriptor tex_desc{};
        tex_desc.label  = "fg_a6_mock_tex";
        tex_desc.size   = GPUExtent3D{16, 16, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;

        auto tex = mock_alloc.allocate(tex_desc);
        CHECK(tex.texture.valid());
        CHECK(tex.view.valid());
        CHECK_EQ(tex.texture.rhi(), mock_dev.rhi);
        CHECK_EQ(tex.view.rhi(), mock_dev.rhi);

        mock_alloc.clear();
        CHECK_EQ(mock_alloc.allocated_buffer_count(), 0);
        CHECK_EQ(mock_alloc.allocated_texture_count(), 0);
    }

    // 2. Allocate on SoftGPU, destroy SoftGPU BEFORE allocator clear (must not fall back to MockGPU)
    {
        FrameGraphAllocator soft_alloc(nullptr, soft_dev);

        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "fg_a6_soft_buf";
        buf_desc.size  = 128;
        buf_desc.usage = GPUBufferUsage::STORAGE;

        auto buf = soft_alloc.allocate(buf_desc);
        CHECK(buf.valid());
        CHECK_EQ(buf.rhi(), soft_slot);

        soft_rhi.reset();
        CHECK(RHI::api(soft_slot) == nullptr);

        // Must be a safe no-op rather than dispatching delete into MockGPU
        soft_alloc.clear();
        CHECK_EQ(soft_alloc.allocated_buffer_count(), 0);
    }

    CHECK(RHI::api(mock_dev.rhi) != nullptr);
    CHECK(RHI::api(255u) == nullptr);
}
