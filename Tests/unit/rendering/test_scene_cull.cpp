#include <algorithm>
#include <doctest/doctest.h>
#include <Lyra/Scene/World.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Rendering/SceneCull.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/ResourceRetire.h>

using namespace lyra;

namespace
{
    MeshPrimitive make_mesh(const Vector3& center, const Vector3& half_extents, bool cast_shadows = true)
    {
        MeshPrimitive prim{};
        prim.world_bounds = Bounds3D(center - half_extents, center + half_extents);
        prim.cast_shadows = cast_shadows;
        return prim;
    }
} // namespace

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
