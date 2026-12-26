#include <chrono>
#include <doctest/doctest.h>
#include <Lyra/Scene/World.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Rendering/MeshPass.h>
#include <Lyra/Rendering/SceneCull.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/Passes/PathTracerTypes.h>

using namespace lyra;

static MeshPrimitive make_mesh(const Vector3& center, const Vector3& half_extents, bool cast_shadows = true)
{
    MeshPrimitive prim{};
    prim.world_bounds = Bounds3D(center - half_extents, center + half_extents);
    prim.cast_shadows = cast_shadows;
    return prim;
}

TEST_CASE("rendering::scene_cull_composable_queries")
{
    ResourceRetire retire;
    GeometryCache  cache(retire);
    RenderWorld    rw(cache);
    MemoryArena    arena(4096);

    auto& scene = rw.get_scene();
    // 0: inside frustum, inside sphere, inside bounds, casts shadow
    scene.meshes.push_back(make_mesh(Vector3(0.0f, 0.0f, -5.0f), Vector3(1.0f), true));
    // 1: inside frustum, inside sphere, inside bounds, does NOT cast shadow
    scene.meshes.push_back(make_mesh(Vector3(1.0f, 0.0f, -6.0f), Vector3(1.0f), false));
    // 2: inside frustum, OUTSIDE sphere (far away)
    scene.meshes.push_back(make_mesh(Vector3(0.0f, 0.0f, -50.0f), Vector3(1.0f), true));
    // 3: BEHIND camera (outside frustum), inside sphere
    scene.meshes.push_back(make_mesh(Vector3(0.0f, 0.0f, 5.0f), Vector3(1.0f), true));
    // 4: inside frustum, inside sphere, OUTSIDE sub-bounds (x = 15)
    scene.meshes.push_back(make_mesh(Vector3(15.0f, 0.0f, -15.0f), Vector3(1.0f), true));

    // Set up a camera at origin looking down -Z
    const Matrix4x4 proj    = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 100.0f);
    const Matrix4x4 view    = glm::lookAt(Vector3(0.0f), Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 1.0f, 0.0f));
    const Frustum   frustum = Frustum::from_view_projection(proj * view);

    auto& rv = rw.get_view();
    for (uint i = 0; i < 6; ++i) {
        rv.frustum_planes[i] = Vector4(frustum.planes[i].normal, frustum.planes[i].distance);
    }

    SUBCASE("frustum culling via RenderView")
    {
        CullResult res = CullQuery(&rw)
                             .frustum(rv)
                             .primitives(CullPrimitiveType::MESH)
                             .execute(&arena);
        REQUIRE_EQ(res.mesh_indices.size(), 4u);
        CHECK_EQ(res.mesh_indices[0], 0u);
        CHECK_EQ(res.mesh_indices[1], 1u);
        CHECK_EQ(res.mesh_indices[2], 2u);
        CHECK_EQ(res.mesh_indices[3], 4u);
    }

    SUBCASE("single-pass chained bounds + sphere + frustum")
    {
        Bounds3D   region(Vector3(-10.0f, -10.0f, -30.0f), Vector3(10.0f, 10.0f, 10.0f));
        CullResult res = CullQuery(&rw)
                             .bounds(region)
                             .sphere(Vector3(0.0f), 25.0f)
                             .frustum(frustum)
                             .execute(&arena);
        REQUIRE_EQ(res.mesh_indices.size(), 2u);
        CHECK_EQ(res.mesh_indices[0], 0u);
        CHECK_EQ(res.mesh_indices[1], 1u);
    }

    SUBCASE("post-filter chaining with .from() and shadows_only()")
    {
        CullResult primary = CullQuery(&rw)
                                 .frustum(rv)
                                 .execute(&arena);
        REQUIRE_EQ(primary.mesh_indices.size(), 4u);

        CullResult local_shadows = CullQuery(&rw)
                                       .from(primary)
                                       .sphere(Vector3(0.0f), 15.0f)
                                       .shadows_only()
                                       .execute(&arena);
        REQUIRE_EQ(local_shadows.mesh_indices.size(), 1u);
        CHECK_EQ(local_shadows.mesh_indices[0], 0u);
    }
}

TEST_CASE("rendering::render_world_incremental_extraction")
{
    ResourceRetire retire;
    GeometryCache  cache(retire);
    init_procedural_meshes(cache);
    RenderWorld rw(cache);

    World                ecs_world;
    RendererCapabilities caps{};
    caps.supported_primitives = PrimitiveSupport::MESH;

    const MeshAssetHandle cube_handle(PROCEDURAL_CUBE_GUID);

    auto e0 = ecs_world.create();
    ecs_world.registry.emplace<Mesh>(e0, Mesh{.mesh = cube_handle});
    ecs_world.registry.get<TransformWorld>(e0).xform = glm::translate(Matrix4x4(1.0f), Vector3(0.0f, 0.0f, 0.0f));

    auto e1 = ecs_world.create();
    ecs_world.registry.emplace<Mesh>(e1, Mesh{.mesh = cube_handle});
    ecs_world.registry.get<TransformWorld>(e1).xform = glm::translate(Matrix4x4(1.0f), Vector3(5.0f, 0.0f, 0.0f));

    // Frame 1: full initial extraction
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 2u);
    REQUIRE_EQ(rw.get_scene().meshes.size(), 2u);

    // Frame 2: nothing dirty -> 0 entities re-extracted
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 0u);
    REQUIRE_EQ(rw.get_scene().meshes.size(), 2u);

    // Frame 3: move only e0 -> only 1 entity re-extracted, prev_transform preserved
    const Matrix4x4 old_xform = ecs_world.registry.get<TransformWorld>(e0).xform;
    const Matrix4x4 new_xform = glm::translate(Matrix4x4(1.0f), Vector3(2.0f, 0.0f, 0.0f));
    ecs_world.registry.patch<TransformWorld>(e0, [&](TransformWorld& tw) {
        tw.xform = new_xform;
    });

    auto find_mesh = [&](Entity e) -> const MeshPrimitive* {
        const uint id = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : rw.get_scene().meshes) {
            if (m.instance_id == id) {
                return &m;
            }
        }
        return nullptr;
    };

    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 1u);
    REQUIRE_EQ(rw.get_scene().meshes.size(), 2u);
    const MeshPrimitive* m0 = find_mesh(e0);
    REQUIRE(m0 != nullptr);
    CHECK_EQ(m0->transform[3][0], doctest::Approx(2.0f));
    CHECK_EQ(m0->prev_transform[3][0], doctest::Approx(old_xform[3][0]));

    // Frame 4: e0 stopped moving -> 0 re-extracted, prev_transform synced to new_xform
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 0u);
    m0 = find_mesh(e0);
    REQUIRE(m0 != nullptr);
    CHECK_EQ(m0->prev_transform[3][0], doctest::Approx(2.0f));

    // Frame 5: destroy e0 -> compacted down to 1 mesh (e1)
    ecs_world.registry.destroy(e0);
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 0u);
    REQUIRE_EQ(rw.get_scene().meshes.size(), 1u);
    CHECK_EQ(rw.get_scene().meshes[0].transform[3][0], doctest::Approx(5.0f));
}

TEST_CASE("rendering::octree_cull_matches_bruteforce")
{
    ResourceRetire retire;
    GeometryCache  cache(retire);
    init_procedural_meshes(cache);
    RenderWorld rw(cache);

    World                ecs_world;
    RendererCapabilities caps{};
    caps.supported_primitives = PrimitiveSupport::MESH;
    const MeshAssetHandle cube_handle(PROCEDURAL_CUBE_GUID);

    // Camera at origin looking down -Z
    auto cam_e = ecs_world.create();
    ecs_world.registry.emplace<Camera>(cam_e);
    ecs_world.registry.get<TransformWorld>(cam_e).xform = Matrix4x4(1.0f);

    // Grid of 6x6x6 = 216 entities spanning [-50, 50]^3
    Vector<Entity> entities;
    for (int x = -2; x <= 3; ++x) {
        for (int y = -2; y <= 3; ++y) {
            for (int z = -5; z <= 0; ++z) {
                auto e = ecs_world.create();
                ecs_world.registry.emplace<Mesh>(e, Mesh{.mesh = cube_handle, .cast_shadows = ((x + y + z) % 2 == 0)});
                ecs_world.registry.get<TransformWorld>(e).xform =
                    glm::translate(Matrix4x4(1.0f), Vector3(x * 15.0f, y * 15.0f, z * 15.0f));
                entities.push_back(e);
            }
        }
    }

    rw.extract(ecs_world, caps);
    REQUIRE_EQ(rw.get_scene().meshes.size(), entities.size());

    // Move one entity into the query region and destroy another
    ecs_world.registry.patch<TransformWorld>(entities.front(), [](TransformWorld& tw) {
        tw.xform = glm::translate(Matrix4x4(1.0f), Vector3(0.0f, 0.0f, -10.0f));
    });
    ecs_world.registry.destroy(entities.back());
    rw.extract(ecs_world, caps);

    MemoryArena arena(16384);

    const Bounds3D region(Vector3(-40.0f, -40.0f, -80.0f), Vector3(40.0f, 40.0f, 5.0f));
    const Sphere   sphere(Vector3(0.0f, 0.0f, -20.0f), 45.0f);

    CullResult octree_res = CullQuery(&rw)
                                .bounds(region)
                                .sphere(sphere)
                                .frustum(rw.get_view())
                                .shadows_only()
                                .execute(&arena);

    // Compare against brute-force over all scene.meshes
    const auto&   meshes = rw.get_scene().meshes;
    CullQueryDesc desc{};
    desc.bounds                   = region;
    desc.sphere                   = sphere;
    desc.filter.cast_shadows_only = true;
    Frustum frustum;
    for (uint i = 0; i < 6; ++i) {
        const Vector4& p  = rw.get_view().frustum_planes[i];
        frustum.planes[i] = Plane(Vector3(p.x, p.y, p.z), p.w);
    }
    desc.frustum = frustum;

    Vector<uint> expected;
    for (uint i = 0; i < static_cast<uint>(meshes.size()); ++i) {
        if (meshes[i].cast_shadows && desc.test_bounds(meshes[i].world_bounds)) {
            expected.push_back(i);
        }
    }

    Vector<uint> actual(octree_res.mesh_indices.begin(), octree_res.mesh_indices.end());
    std::sort(actual.begin(), actual.end());
    CHECK_EQ(actual.size(), expected.size());
    CHECK(actual == expected);
}

TEST_CASE("rendering::ray_tracing_scene_extraction")
{
    // Observe the real extraction and submission paths on MockGPU.
    auto& features = RHI::get_current_device().features;
    auto  api      = RHI::api();
    struct Restore
    {
        GPUSupportedFeatures                  features;
        decltype(RenderAPI::cmd_build_blases) blas;
        decltype(RenderAPI::cmd_build_tlases) tlas;
        ~Restore()
        {
            RHI::get_current_device().features = features;
            RHI::api()->cmd_build_blases       = blas;
            RHI::api()->cmd_build_tlases       = tlas;
        }
    } restore{features, api->cmd_build_blases, api->cmd_build_tlases};
    features.acceleration_structure = features.ray_query = true;
    static uint                    builds;
    static Vector<GPUTlasInstance> submitted;
    builds = 0;
    submitted.clear();
    api->cmd_build_blases = [](GPUCommandEncoderHandle, GPUBufferHandle, GPUBlasBuildEntries entries) {
        builds += entries.size();
    };
    api->cmd_build_tlases = [](GPUCommandEncoderHandle, GPUBufferHandle, GPUTlasBuildEntries entries) {
        REQUIRE_EQ(builds, 2u);
        REQUIRE_EQ(entries.size(), 1u);
        submitted.assign(entries[0].instances.begin(), entries[0].instances.end());
    };

    ResourceRetire retire;
    retire.init(3);
    GeometryCache        cache(retire, 65536);
    RenderWorld          rw(cache);
    World                world;
    RendererCapabilities caps{};
    caps.features             = RendererCapabilityFlag::HARDWARE_RAYTRACING;
    caps.supported_primitives = PrimitiveSupport::MESH | PrimitiveSupport::BVH;
    auto cube                 = world.create();
    auto sphere               = world.create();
    world.registry.emplace<Mesh>(cube, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_CUBE_GUID), .material = MaterialAssetHandle(PROCEDURAL_MATERIAL_CUBE_GUID)});
    world.registry.emplace<Mesh>(sphere, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_SPHERE_GUID), .material = MaterialAssetHandle(PROCEDURAL_MATERIAL_SPHERE_GUID)});
    const auto& scene = rw.get_scene();
    rw.extract(world, caps);
    REQUIRE(scene.has_ray_tracing_scene());
    REQUIRE_EQ(submitted.size(), 2u);
    REQUIRE_NE(submitted[0].custom_data, submitted[1].custom_data);
    REQUIRE_EQ(scene.scene_materials.size, 2 * sizeof(MaterialParams));
    const auto revision = scene.ray_tracing_revision;
    rw.extract(world, caps);
    CHECK_EQ(scene.ray_tracing_revision, revision);

    world.registry.patch<TransformWorld>(cube, [](TransformWorld& tw) {
        tw.xform = glm::translate(Matrix4x4(1), Vector3(4, 0, 0));
    });
    rw.extract(world, caps);
    REQUIRE(scene.has_ray_tracing_scene());
    CHECK_GT(scene.ray_tracing_revision, revision);
    CHECK_EQ(builds, 2u);
    REQUIRE_EQ(submitted.size(), 2u);
    MappedBufferRange vb{}, ib{}, mb{};
    api->get_mapped_range(scene.scene_vbuffer.buffer.raw(), vb);
    api->get_mapped_range(scene.scene_ibuffer.buffer.raw(), ib);
    api->get_mapped_range(scene.scene_materials.buffer.raw(), mb);
    REQUIRE(vb.data);
    REQUIRE(ib.data);
    REQUIRE(mb.data);
    uint moved = 0;
    for (const auto& inst : submitted) {
        const auto  idx    = reinterpret_cast<const uint*>(ib.data)[3 * inst.custom_data];
        const auto& vertex = reinterpret_cast<const PathTracerVertex*>(vb.data)[idx];
        const auto  mat    = std::bit_cast<uint>(vertex.position_mat.w);
        REQUIRE_LT(mat, 2u);
        const auto& params = reinterpret_cast<const MaterialParams*>(mb.data)[mat];
        if (inst.transform[0][3] == 4) {
            ++moved;
            CHECK_GT(vertex.position_mat.x, 3.0f);
            CHECK_EQ(params.metallic, 0.0f);
        } else {
            CHECK_LT(vertex.position_mat.x, 1.0f);
            CHECK_GT(params.metallic, 0.9f);
        }
    }
    CHECK_EQ(moved, 1u);
    world.registry.remove<Mesh>(cube);
    rw.extract(world, caps);
    REQUIRE_EQ(submitted.size(), 1u);
    CHECK_EQ(submitted[0].custom_data, 0u);
    world.registry.remove<Mesh>(sphere);
    rw.extract(world, caps);
    CHECK_FALSE(scene.has_ray_tracing_scene());
    CHECK_FALSE(scene.scene_tlas.valid());
}

TEST_CASE("rendering::mesh_pass_visibility_culling_one_percent")
{
    auto           device = RHI::get_current_device();
    ResourceRetire retire;
    GeometryCache  cache(retire);
    RenderWorld    rw(cache);
    MemoryArena    arena(16384);

    // Create minimal valid mock GPU buffers for MeshPass::prepare
    GPUBufferDescriptor vb_desc{};
    vb_desc.size  = 256;
    vb_desc.usage = GPUBufferUsage::VERTEX | GPUBufferUsage::STORAGE;
    auto vb       = device.create_buffer(vb_desc);

    GPUBufferDescriptor ib_desc{};
    ib_desc.size  = 256;
    ib_desc.usage = GPUBufferUsage::INDEX;
    auto ib       = device.create_buffer(ib_desc);

    GPUBindGroupLayoutDescriptor bgl_desc{};
    auto                         bgl = device.create_bind_group_layout(bgl_desc);

    // Only a non-null pipeline handle is needed; MeshPass::prepare never records draws.
    GPURenderPipeline rp{};
    rp.handle = GPURenderPipelineHandle{1};

    auto&                 scene    = rw.get_scene();
    constexpr usize       TOTAL    = 100;
    constexpr const float HALF_EXT = 1.0f;
    for (usize i = 0; i < TOTAL; ++i) {
        MeshPrimitive prim{};
        // Only index 0 (1% of meshes) sits in front of the camera.
        const Vector3 center         = (i == 0)
                                           ? Vector3(0.0f, 0.0f, -5.0f)
                                           : Vector3(0.0f, 0.0f, 10.0f + static_cast<float>(i) * 3.0f);
        prim.world_bounds            = Bounds3D(center - Vector3(HALF_EXT), center + Vector3(HALF_EXT));
        prim.cast_shadows            = true;
        prim.index_count             = 3;
        prim.geometry.vertex_slice   = BufferSlice{vb.handle, 0, 256};
        prim.geometry.index_slice    = BufferSlice{ib.handle, 0, 256};
        prim.geometry.stream_offsets = {.position = 0, .normal = 12, .texcoord0 = 24};
        scene.meshes.push_back(prim);
    }

    auto set_frustum = [](RenderView& rv, const Vector3& target) {
        const Matrix4x4 proj    = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 50.0f);
        const Matrix4x4 view    = glm::lookAt(Vector3(0.0f), target, Vector3(0.0f, 1.0f, 0.0f));
        const Frustum   frustum = Frustum::from_view_projection(proj * view);
        for (uint i = 0; i < 6; ++i) {
            rv.frustum_planes[i] = Vector4(frustum.planes[i].normal, frustum.planes[i].distance);
        }
    };

    auto& rv = rw.get_view();
    set_frustum(rv, Vector3(0.0f, 0.0f, -1.0f));

    MeshPass pass;
    REQUIRE(pass.init(device, bgl.handle));
    auto resolve = [&](const MeshPrimitive&) -> GPURenderPipeline {
        return rp;
    };

    // 1. No visibility query: processes the full mesh list (100 draw calls).
    pass.prepare(device, scene, rv, resolve, {}, false);
    CHECK_EQ(pass.get_draw_call_count(), TOTAL);

    // 2. Frustum query with 1% visible: processes only the single visible mesh.
    CullResult vis_1pct = CullQuery(&rw)
                              .frustum(rv)
                              .primitives(CullPrimitiveType::MESH)
                              .execute(&arena);
    REQUIRE_EQ(vis_1pct.mesh_indices.size(), 1u);
    CHECK_EQ(vis_1pct.mesh_indices[0], 0u);
    pass.prepare(device, scene, rv, resolve, vis_1pct.mesh_indices, true);
    CHECK_EQ(pass.get_draw_call_count(), 1u);

    // 3. Frustum query with 0% visible: must produce 0 draws, distinct from "no query".
    set_frustum(rv, Vector3(1.0f, 0.0f, 0.0f));
    arena.reset();
    CullResult vis_zero = CullQuery(&rw)
                              .frustum(rv)
                              .primitives(CullPrimitiveType::MESH)
                              .execute(&arena);
    REQUIRE(vis_zero.mesh_indices.empty());
    pass.prepare(device, scene, rv, resolve, vis_zero.mesh_indices, true);
    CHECK_EQ(pass.get_draw_call_count(), 0u);

    pass.destroy();
    bgl.destroy();
    ib.destroy();
    vb.destroy();
}

TEST_CASE("rendering::render_world_transform_sync_and_validation")
{
    ResourceRetire retire;
    GeometryCache  cache(retire);
    init_procedural_meshes(cache);
    RenderWorld rw(cache);

    World                ecs_world;
    SceneTree            tree(ecs_world);
    RendererCapabilities caps{};
    caps.supported_primitives = PrimitiveSupport::MESH;
    const MeshAssetHandle cube_handle(PROCEDURAL_CUBE_GUID);

    auto e0 = ecs_world.create();
    auto e1 = ecs_world.create();
    ecs_world.registry.emplace<Mesh>(e0, Mesh{.mesh = cube_handle});
    ecs_world.registry.emplace<Mesh>(e1, Mesh{.mesh = cube_handle});
    tree.update();

    // Initial full build
    rw.extract(ecs_world, caps);
    REQUIRE_EQ(rw.get_scene().meshes.size(), 2u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 2u);

    // Static frame (validation off by default): 0 inspected, 0 rebuilt
    CHECK_FALSE(rw.is_validate_transform_sync_enabled());
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_inspected_record_count(), 0u);
    CHECK_EQ(rw.get_last_lod_inspected_count(), 0u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 0u);

    // Camera move with single-LOD meshes: 0 LOD records inspected
    rw.extract_scene(ecs_world, caps, {}, Vector3(10.0f, 5.0f, 20.0f));
    CHECK_EQ(rw.get_last_lod_inspected_count(), 0u);
    CHECK_EQ(rw.get_last_inspected_record_count(), 0u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 0u);

    // World::translate + SceneTree::update notifies via patch -> only e0 inspected & rebuilt
    ecs_world.translate(SceneNode(e0), Vector3(3.0f, 0.0f, 0.0f));
    tree.update();
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_inspected_record_count(), 1u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 1u);

    auto find_mesh_x = [&](Entity e) -> float {
        const uint id = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : rw.get_scene().meshes) {
            if (m.instance_id == id) {
                return m.transform[3][0];
            }
        }
        return -999.0f;
    };
    CHECK_EQ(find_mesh_x(e0), doctest::Approx(3.0f));

    // Direct mutation bypassing patch is missed when validation is off
    tree.update(); // clears WORLD_DIRTY from e0's previous update
    ecs_world.registry.get<TransformWorld>(e1).xform = glm::translate(Matrix4x4(1.0f), Vector3(7.0f, 0.0f, 0.0f));
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_inspected_record_count(), 0u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 0u);
    CHECK_EQ(find_mesh_x(e1), doctest::Approx(0.0f));

    // Enabling the optional consistency check catches the direct mutation
    rw.set_validate_transform_sync(true);
    rw.extract(ecs_world, caps);
    CHECK_EQ(rw.get_last_inspected_record_count(), 3u); // 2 scanned + 1 dirty
    CHECK_EQ(rw.get_last_extracted_entity_count(), 1u);
    CHECK_EQ(find_mesh_x(e1), doctest::Approx(7.0f));
}

TEST_CASE("rendering::render_world_static_sync_benchmark")
{
    ResourceRetire retire;
    GeometryCache  cache(retire);
    init_procedural_meshes(cache);

    RendererCapabilities caps{};
    caps.supported_primitives = PrimitiveSupport::MESH;
    const MeshAssetHandle cube_handle(PROCEDURAL_CUBE_GUID);

    constexpr uint  ENTITY_COUNTS[]  = {1000u, 10000u, 100000u};
    constexpr float MOVE_FRACTIONS[] = {0.0f, 0.01f, 1.0f};

    std::printf("\n[RenderWorld static sync benchmark]\n");
    std::printf("%-10s %-8s %-12s %-12s %-10s\n", "entities", "moving", "inspected", "rebuilt", "time_ms");

    for (uint count : ENTITY_COUNTS) {
        RenderWorld    rw(cache);
        World          ecs_world;
        Vector<Entity> entities;
        entities.reserve(count);

        for (uint i = 0; i < count; ++i) {
            auto e = ecs_world.create();
            ecs_world.registry.emplace<Mesh>(e, Mesh{.mesh = cube_handle});
            ecs_world.registry.get<TransformWorld>(e).xform =
                glm::translate(Matrix4x4(1.0f), Vector3(static_cast<float>(i % 100), 0.0f, static_cast<float>(i / 100)));
            entities.push_back(e);
        }

        // Initial build + settle frame
        rw.extract(ecs_world, caps);
        REQUIRE_EQ(rw.get_scene().meshes.size(), count);

        for (float frac : MOVE_FRACTIONS) {
            const uint move_count = static_cast<uint>(static_cast<float>(count) * frac);
            for (uint i = 0; i < move_count; ++i) {
                const float offset = 1.0f + frac;
                ecs_world.registry.patch<TransformWorld>(entities[i], [offset](TransformWorld& tw) {
                    tw.xform[3][1] += offset;
                });
            }

            const auto t0 = std::chrono::steady_clock::now();
            rw.extract(ecs_world, caps);
            const auto   t1        = std::chrono::steady_clock::now();
            const double ms        = std::chrono::duration<double, std::milli>(t1 - t0).count();
            const uint   inspected = rw.get_last_inspected_record_count();
            const uint   rebuilt   = rw.get_last_extracted_entity_count();

            std::printf("%-10u %-7.0f%% %-12u %-12u %-10.3f\n",
                count, frac * 100.0f, inspected, rebuilt, ms);

            CHECK_EQ(inspected, move_count);
            CHECK_EQ(rebuilt, move_count);
        }
    }
}

TEST_CASE("rendering::render_world_packed_params_and_lightweight_material_dirtying")
{
    ShadingModelRegistry::init();

    // Register a synthetic reflected shading model layout (base_color: float4@0, pulse_speed: float@16, roughness: float@20)
    const ShadingModelID pulse_model_id = ShadingModelRegistry::id_from_shader_id("test:TimePulseRW");
    {
        ShadingModelInfo info{};
        info.id                 = pulse_model_id;
        info.shader_id          = "test:TimePulseRW";
        info.name               = "TimePulseRW";
        info.shader_module_path = "sys://Shaders/Shading/Standard.slang";
        info.struct_name        = "StandardMaterial";
        info.params_size        = 32u;
        info.params             = {
            ShaderParamField{.name = "base_color", .type = ShaderParamType::FLOAT4, .offset = 0u, .size = 16u},
            ShaderParamField{.name = "pulse_speed", .type = ShaderParamType::FLOAT, .offset = 16u, .size = 4u},
            ShaderParamField{.name = "roughness", .type = ShaderParamType::FLOAT, .offset = 20u, .size = 4u},
        };
        ShadingModelRegistry::register_model(info);
    }

    // Register a second model with initially empty layout to verify lazy re-packing once reflected
    const ShadingModelID lazy_model_id = ShadingModelRegistry::id_from_shader_id("test:LazyReflectRW");
    {
        ShadingModelInfo info{};
        info.id                 = lazy_model_id;
        info.shader_id          = "test:LazyReflectRW";
        info.name               = "LazyReflectRW";
        info.shader_module_path = "sys://Shaders/Shading/Standard.slang";
        info.struct_name        = "StandardMaterial";
        ShadingModelRegistry::register_model(info);
    }

    ResourceRetire retire;
    GeometryCache  cache(retire);
    init_procedural_meshes(cache);

    RenderWorld rw(cache);
    World       ecs_world;

    constexpr AssetID MAT0_GUID = 0xAA00000000000001ULL;
    constexpr AssetID MAT1_GUID = 0xAA00000000000002ULL;
    constexpr AssetID MAT2_GUID = 0xAA00000000000003ULL;

    MaterialAsset mat0{};
    mat0.shader_id         = "test:TimePulseRW";
    mat0.base_color_factor = Vector4(0.9f, 0.2f, 0.1f, 1.0f);
    mat0.roughness_factor  = 0.4f;
    mat0.set("pulse_speed", 1.5f);
    rw.register_material(MAT0_GUID, mat0);

    MaterialAsset mat1{};
    mat1.shader_id         = "test:TimePulseRW";
    mat1.base_color_factor = Vector4(0.1f, 0.8f, 0.2f, 1.0f);
    mat1.roughness_factor  = 0.7f;
    mat1.set("pulse_speed", 2.0f);
    rw.register_material(MAT1_GUID, mat1);

    MaterialAsset mat2{};
    mat2.shader_id = "test:LazyReflectRW";
    mat2.set("pulse_speed", 6.0f);
    rw.register_material(MAT2_GUID, mat2);

    auto e0 = ecs_world.create("PulseEntity0");
    ecs_world.registry.emplace<Mesh>(e0, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_CUBE_GUID), .material = MaterialAssetHandle(MAT0_GUID)});

    auto e1 = ecs_world.create("PulseEntity1");
    ecs_world.registry.emplace<Mesh>(e1, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_CUBE_GUID), .material = MaterialAssetHandle(MAT1_GUID)});

    auto e2 = ecs_world.create("LazyEntity2");
    ecs_world.registry.emplace<Mesh>(e2, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_CUBE_GUID), .material = MaterialAssetHandle(MAT2_GUID)});

    RendererCapabilities caps{};
    caps.supported_primitives = PrimitiveSupport::MESH;

    FrameTimeContext t0{.delta_time = 0.016f, .total_time = 1.25f, .frame_index = 1};
    rw.extract(ecs_world, caps, t0);

    CHECK_EQ(rw.get_scene().time.total_time, doctest::Approx(1.25f));
    CHECK_EQ(rw.get_scene().time.delta_time, doctest::Approx(0.016f));
    REQUIRE_EQ(rw.get_scene().meshes.size(), 3u);

    auto find_mesh = [&](Entity e) -> const MeshPrimitive* {
        const uint id = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : rw.get_scene().meshes) {
            if (m.instance_id == id) return &m;
        }
        return nullptr;
    };

    auto read_float = [](const Vector<uint8_t>& buf, uint offset) -> float {
        float v = 0.0f;
        std::memcpy(&v, buf.data() + offset, sizeof(float));
        return v;
    };

    // Frame 0: reflected models are packed immediately; unreflected model stays pending
    const MeshPrimitive* m0 = find_mesh(e0);
    const MeshPrimitive* m1 = find_mesh(e1);
    const MeshPrimitive* m2 = find_mesh(e2);
    REQUIRE(m0 != nullptr);
    REQUIRE(m1 != nullptr);
    REQUIRE(m2 != nullptr);

    REQUIRE_EQ(m0->packed_params.size(), 32u);
    CHECK_EQ(read_float(m0->packed_params, 0u), doctest::Approx(0.9f));
    CHECK_EQ(read_float(m0->packed_params, 16u), doctest::Approx(1.5f));
    CHECK_EQ(read_float(m0->packed_params, 20u), doctest::Approx(0.4f));

    REQUIRE_EQ(m1->packed_params.size(), 32u);
    CHECK_EQ(read_float(m1->packed_params, 16u), doctest::Approx(2.0f));

    CHECK(m2->packed_params.empty());

    // Lightweight per-frame material parameter animation: only e0 is updated
    CHECK(rw.set_material_param(MAT0_GUID, "pulse_speed", 4.25f));
    CHECK(rw.set_material_param(MAT0_GUID, "roughness", 0.15f));
    CHECK_FALSE(rw.set_material_param(AssetID{0xDEADBEEFULL}, "pulse_speed", 1.0f));

    FrameTimeContext t1{.delta_time = 0.016f, .total_time = 1.266f, .frame_index = 2};
    rw.extract(ecs_world, caps, t1);
    CHECK_EQ(rw.get_last_inspected_record_count(), 1u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 1u);

    m0 = find_mesh(e0);
    m1 = find_mesh(e1);
    REQUIRE(m0 != nullptr);
    REQUIRE(m1 != nullptr);
    CHECK_EQ(read_float(m0->packed_params, 16u), doctest::Approx(4.25f));
    CHECK_EQ(read_float(m0->packed_params, 20u), doctest::Approx(0.15f));
    CHECK_EQ(m0->material_params.roughness, doctest::Approx(0.15f));
    CHECK_EQ(read_float(m1->packed_params, 16u), doctest::Approx(2.0f));

    // Lazy reflection completion: once ShadingModelRegistry receives the layout, e2 auto-packs next frame
    ShaderStructLayout lazy_layout{};
    lazy_layout.size   = 16u;
    lazy_layout.fields = {
        ShaderParamField{.name = "pulse_speed", .type = ShaderParamType::FLOAT, .offset = 0u, .size = 4u},
    };
    ShadingModelRegistry::set_params_layout(lazy_model_id, lazy_layout);

    FrameTimeContext t2{.delta_time = 0.016f, .total_time = 1.282f, .frame_index = 3};
    rw.extract(ecs_world, caps, t2);
    CHECK_EQ(rw.get_last_inspected_record_count(), 1u);
    CHECK_EQ(rw.get_last_extracted_entity_count(), 1u);

    m2 = find_mesh(e2);
    REQUIRE(m2 != nullptr);
    REQUIRE_EQ(m2->packed_params.size(), 16u);
    CHECK_EQ(read_float(m2->packed_params, 0u), doctest::Approx(6.0f));
}
