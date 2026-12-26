#include <doctest/doctest.h>
#include <Lyra/Scene/World.h>
#include <Lyra/Components/Sun.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Runtime/AppTypes.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/SDFVolume.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/RendererManager.h>
#include <Lyra/Rendering/PerViewResourceMap.h>

using namespace lyra;

TEST_CASE("rendering::renderer_plugins" * doctest::description("Renderer plugin dynamic loading and capability verification"))
{
    SUBCASE("Load and verify lyra-forward")
    {
        RendererPlugin plugin;
        REQUIRE(plugin.load("lyra-forward"));

        auto api = plugin.get_api();
        REQUIRE(api != nullptr);
        REQUIRE(api->get_name != nullptr);
        CHECK(StringView(api->get_name()).find("Forward") != StringView::npos);

        REQUIRE(api->get_requirements != nullptr);
        REQUIRE(api->get_capabilities != nullptr);
        auto caps = api->get_capabilities();
        CHECK(caps.features.contains(RendererCapabilityFlag::RASTERIZATION));
        CHECK(caps.supported_primitives.contains(PrimitiveSupport::MESH));

        REQUIRE(api->create_renderer != nullptr);
        REQUIRE(api->delete_renderer != nullptr);

        RendererHandle     handle{};
        RendererDescriptor desc{};
        CHECK(api->create_renderer(handle, desc));
        CHECK(handle.valid());

        REQUIRE(api->configure != nullptr);
        REQUIRE(api->serialize != nullptr);
        REQUIRE(api->inspect != nullptr);

        CHECK(api->configure(handle, toml::parse("exposure = 2.5\n")));
        CHECK(api->serialize(handle)["exposure"].value<double>() == doctest::Approx(2.5));

        // test render with frame graph builder and logical context
        REQUIRE(api->build_frame != nullptr);
        FrameGraphBuilder  builder;
        RenderView         view{};
        RenderScene        scene{};
        RenderFrameContext ctx{
            .builder        = builder,
            .view           = view,
            .scene          = scene,
            .color_target   = {},
            .depth_target   = {},
            .color_format   = GPUTextureFormat::RGBA8UNORM,
            .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
            .render_extent  = {1920, 1080},
            .display_extent = {1920, 1080},
        };
        auto out_target = api->build_frame(handle, ctx);
        (void)out_target;

        REQUIRE(api->get_statistics != nullptr);
        RendererStats stats{};
        api->get_statistics(handle, stats);
        CHECK_GE(stats.primitives_count, 0);

        api->delete_renderer(handle);
    }

    SUBCASE("Verify Forward GPU-Driven execution strategy")
    {
        RendererPlugin plugin;
        REQUIRE(plugin.load("lyra-forward"));

        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        REQUIRE(api->get_capabilities != nullptr);
        auto caps = api->get_capabilities();
        CHECK(caps.features.contains(RendererCapabilityFlag::COMPUTE_CULLING));
        CHECK(caps.supported_primitives.contains(PrimitiveSupport::MESHLET));

        RendererHandle     handle{};
        RendererDescriptor desc{};
        CHECK(api->create_renderer(handle, desc));
        CHECK(handle.valid());

        REQUIRE(api->configure != nullptr);
        REQUIRE(api->serialize != nullptr);

        CHECK(api->configure(handle, toml::parse("use_gpu_driven = true\nenable_two_phase_cull = true\nexposure = 2.5\n")));
        auto serialized = api->serialize(handle);
        CHECK(serialized["use_gpu_driven"].value<bool>() == true);
        REQUIRE(serialized["features"].as_table() != nullptr);
        REQUIRE((*serialized["features"].as_table())["GPUDriven"].as_table() != nullptr);
        auto gpu_tbl = *(*serialized["features"].as_table())["GPUDriven"].as_table();
        CHECK(gpu_tbl["exposure"].value<double>() == doctest::Approx(2.5));

        api->delete_renderer(handle);
    }

    SUBCASE("Verify Deferred GPU-Driven G-Buffer execution strategy")
    {
        RendererPlugin plugin;
        REQUIRE(plugin.load("lyra-deferred"));

        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        REQUIRE(api->get_capabilities != nullptr);
        auto caps = api->get_capabilities();
        CHECK(caps.features.contains(RendererCapabilityFlag::COMPUTE_CULLING));
        CHECK(caps.features.contains(RendererCapabilityFlag::MESH_SHADERS));
        CHECK(caps.supported_primitives.contains(PrimitiveSupport::MESHLET));

        RendererHandle     handle{};
        RendererDescriptor desc{};
        CHECK(api->create_renderer(handle, desc));
        CHECK(handle.valid());

        REQUIRE(api->configure != nullptr);
        REQUIRE(api->serialize != nullptr);

        CHECK(api->configure(handle, toml::parse("use_gpu_driven = true\nenable_two_phase_cull = true\n")));
        auto serialized = api->serialize(handle);
        CHECK(serialized["use_gpu_driven"].value<bool>() == true);
        REQUIRE(serialized["features"].as_table() != nullptr);
        REQUIRE((*serialized["features"].as_table())["GPUDriven"].as_table() != nullptr);

        api->delete_renderer(handle);
    }

    SUBCASE("Load and verify lyra-deferred")
    {
        RendererPlugin plugin;
        REQUIRE(plugin.load("lyra-deferred"));

        auto api = plugin.get_api();
        REQUIRE(api != nullptr);
        REQUIRE(api->get_name != nullptr);
        CHECK(StringView(api->get_name()).find("Deferred") != StringView::npos);

        REQUIRE(api->get_requirements != nullptr);
        REQUIRE(api->get_capabilities != nullptr);
        auto caps = api->get_capabilities();
        CHECK(caps.features.contains(RendererCapabilityFlag::HARDWARE_RAYTRACING));
        CHECK(caps.supported_primitives.contains(PrimitiveSupport::BVH));

        RendererHandle     handle{};
        RendererDescriptor desc{};
        CHECK(api->create_renderer(handle, desc));
        CHECK(handle.valid());

        REQUIRE(api->configure != nullptr);
        REQUIRE(api->serialize != nullptr);
        REQUIRE(api->inspect != nullptr);

        CHECK(api->configure(handle, toml::parse("exposure = 2.5\n")));
        CHECK(api->serialize(handle)["exposure"].value<double>() == doctest::Approx(2.5));

        // test render with frame graph builder and logical context
        REQUIRE(api->build_frame != nullptr);
        FrameGraphBuilder  builder;
        RenderView         view{};
        RenderScene        scene{};
        RenderFrameContext ctx{
            .builder        = builder,
            .view           = view,
            .scene          = scene,
            .color_target   = {},
            .depth_target   = {},
            .color_format   = GPUTextureFormat::RGBA8UNORM,
            .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
            .render_extent  = {1920, 1080},
            .display_extent = {1920, 1080},
        };
        auto out_target = api->build_frame(handle, ctx);
        (void)out_target;

        REQUIRE(api->get_statistics != nullptr);
        RendererStats stats{};
        api->get_statistics(handle, stats);
        CHECK_GE(stats.primitives_count, 0);

        api->delete_renderer(handle);
    }

    SUBCASE("Load and verify lyra-pathtracer")
    {
        RendererPlugin plugin;
        REQUIRE(plugin.load("lyra-pathtracer"));

        auto api = plugin.get_api();
        REQUIRE(api != nullptr);
        REQUIRE(api->get_name != nullptr);
        CHECK(StringView(api->get_name()).find("PathTracer") != StringView::npos);

        REQUIRE(api->get_requirements != nullptr);
        REQUIRE(api->get_capabilities != nullptr);
        auto reqs       = api->get_requirements();
        auto device     = RHI::get_current_device();
        device.features = {};
        CHECK_FALSE(check_renderer_requirements(reqs, device));
        device.features.acceleration_structure = true;
        auto missing_query                     = check_renderer_requirements(reqs, device);
        REQUIRE_FALSE(missing_query);
        CHECK(missing_query.error().find(to_string(GPUFeatureName::RAY_QUERY)) != String::npos);
        device.features.ray_query = true;
        CHECK(check_renderer_requirements(reqs, device));
        auto caps = api->get_capabilities();
        CHECK(caps.features.contains(RendererCapabilityFlag::ACCUMULATION));
        CHECK(caps.supported_primitives.contains(PrimitiveSupport::BVH));

        RendererHandle     handle{};
        RendererDescriptor desc{};
        CHECK(api->create_renderer(handle, desc));
        CHECK(handle.valid());

        REQUIRE(api->configure != nullptr);
        REQUIRE(api->serialize != nullptr);
        REQUIRE(api->inspect != nullptr);

        CHECK(api->configure(handle, toml::parse("exposure = 2.5\n")));
        CHECK(api->serialize(handle)["exposure"].value<double>() == doctest::Approx(2.5));

        // test render with frame graph builder and logical context
        REQUIRE(api->build_frame != nullptr);
        FrameGraphBuilder  builder;
        RenderView         view{};
        RenderScene        scene{};
        RenderFrameContext ctx{
            .builder        = builder,
            .view           = view,
            .scene          = scene,
            .color_target   = {},
            .depth_target   = {},
            .color_format   = GPUTextureFormat::RGBA8UNORM,
            .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
            .render_extent  = {1920, 1080},
            .display_extent = {1920, 1080},
        };
        auto out_target = api->build_frame(handle, ctx);
        (void)out_target;

        REQUIRE(api->get_statistics != nullptr);
        RendererStats stats{};
        api->get_statistics(handle, stats);
        CHECK_GE(stats.primitives_count, 0);

        api->delete_renderer(handle);
    }

    SUBCASE("RendererBackend enum struct conversions and RendererManager lifecycle")
    {
        // Enum to string
        CHECK_EQ(StringView(to_string(RendererBackend::FORWARD)), "Forward");
        CHECK_EQ(StringView(to_string(RendererBackend::DEFERRED)), "Deferred");
        CHECK_EQ(StringView(to_string(RendererBackend::PATH_TRACER)), "PathTracer");

        // Enum to module plugin name
        CHECK_EQ(StringView(get_renderer_plugin_name(RendererBackend::FORWARD)), "lyra-forward");
        CHECK_EQ(StringView(get_renderer_plugin_name(RendererBackend::DEFERRED)), "lyra-deferred");
        CHECK_EQ(StringView(get_renderer_plugin_name(RendererBackend::PATH_TRACER)), "lyra-pathtracer");

        // String to enum
        CHECK_EQ(to_renderer_backend("lyra-forward"), RendererBackend::FORWARD);
        CHECK_EQ(to_renderer_backend("forward"), RendererBackend::FORWARD);
        CHECK_EQ(to_renderer_backend("lyra-deferred"), RendererBackend::DEFERRED);
        CHECK_EQ(to_renderer_backend("deferred"), RendererBackend::DEFERRED);
        CHECK_FALSE(to_renderer_backend("lyra-gpudriven").has_value());
        CHECK_FALSE(to_renderer_backend("gpudriven").has_value());
        CHECK_EQ(to_renderer_backend("lyra-pathtracer"), RendererBackend::PATH_TRACER);
        CHECK_EQ(to_renderer_backend("pathtracer"), RendererBackend::PATH_TRACER);
        CHECK_FALSE(to_renderer_backend("invalid_plugin").has_value());

        // RendererManager load & switch using both AppContext first and RendererBackend enum
        AppContext      context;
        RendererManager rm;
        CHECK_FALSE(rm.has_active_renderer());
        CHECK_FALSE(rm.get_active_backend().has_value());

        CHECK(rm.load_renderer(context, RendererBackend::FORWARD).has_value());
        CHECK(rm.has_active_renderer());
        CHECK_EQ(rm.get_active_name(), "lyra-forward");
        REQUIRE(rm.get_active_backend().has_value());
        CHECK_EQ(*rm.get_active_backend(), RendererBackend::FORWARD);

        CHECK(rm.switch_renderer(context, RendererBackend::DEFERRED).has_value());
        CHECK(rm.has_active_renderer());
        CHECK_EQ(rm.get_active_name(), "lyra-deferred");
        REQUIRE(rm.get_active_backend().has_value());
        CHECK_EQ(*rm.get_active_backend(), RendererBackend::DEFERRED);

        CHECK(rm.switch_renderer(context, "lyra-forward").has_value());
        CHECK(rm.has_active_renderer());
        CHECK_EQ(rm.get_active_name(), "lyra-forward");
        REQUIRE(rm.get_active_backend().has_value());
        CHECK_EQ(*rm.get_active_backend(), RendererBackend::FORWARD);

        rm.shutdown(context);
        CHECK_FALSE(rm.has_active_renderer());
        CHECK_FALSE(rm.get_active_backend().has_value());
    }
}

TEST_CASE("rendering::unsupported_path_tracer_preserves_active_renderer")
{
    AppContext         context;
    RendererManager    manager;
    RendererDescriptor desc{};
    desc.device                                 = RHI::get_current_device();
    desc.device.features.acceleration_structure = true;
    desc.device.features.ray_query              = false;
    manager.init(context, desc);
    REQUIRE(manager.load_renderer(context, RendererBackend::FORWARD));
    const auto original = manager.get_active_handle();
    auto       result   = manager.switch_renderer(context, RendererBackend::PATH_TRACER);
    REQUIRE_FALSE(result);
    CHECK(result.error().find(to_string(GPUFeatureName::RAY_QUERY)) != String::npos);
    CHECK_EQ(manager.get_active_handle().pointer, original.pointer);
    CHECK_EQ(manager.get_active_backend(), RendererBackend::FORWARD);
    manager.shutdown(context);
}

TEST_CASE("rendering::procedural_mesh" * doctest::description("Verify generation of procedural mesh primitives including icosphere"))
{
    SUBCASE("Procedural mesh lookup via find_procedural_mesh")
    {
        CHECK(find_procedural_mesh(PROCEDURAL_CUBE_GUID) != nullptr);
        CHECK(find_procedural_mesh(PROCEDURAL_SPHERE_GUID) != nullptr);
        CHECK(find_procedural_mesh(PROCEDURAL_PLANE_GUID) != nullptr);
        CHECK(find_procedural_mesh(PROCEDURAL_CYLINDER_GUID) != nullptr);
        CHECK(find_procedural_mesh(PROCEDURAL_ICOSPHERE_GUID) != nullptr);
        CHECK(find_procedural_mesh(0xDEADBEEFULL) == nullptr);
    }

    SUBCASE("Icosphere mesh generation")
    {
        auto ico0 = create_icosphere_mesh(1.0f, 0);
        REQUIRE_EQ(ico0.lods.size(), 1);
        CHECK_EQ(ico0.lods[0].surfaces[0].slice.index_count, 60); // 20 faces * 3
        CHECK_EQ(ico0.lods[0].attributes[0].element_count, 12);   // 12 base vertices

        auto ico1 = create_icosphere_mesh(2.0f, 1);
        REQUIRE_EQ(ico1.lods.size(), 1);
        CHECK_EQ(ico1.lods[0].surfaces[0].slice.index_count, 240); // 20 * 4 * 3
        CHECK_EQ(ico1.lods[0].attributes[0].element_count, 42);    // 12 + 30 midpoints
        CHECK_EQ(ico1.min_bounds.x, doctest::Approx(-2.0f));
        CHECK_EQ(ico1.max_bounds.x, doctest::Approx(2.0f));

        auto ico2 = create_icosphere_mesh(0.5f, 2);
        REQUIRE_EQ(ico2.lods.size(), 1);
        CHECK_EQ(ico2.lods[0].surfaces[0].slice.index_count, 960); // 240 * 4
        CHECK_GT(ico2.lods[0].attributes[0].element_count, 42);
        CHECK_EQ(ico2.lods[0].surfaces.size(), 1);
        CHECK_EQ(ico2.lods[0].surfaces[0].slice.index_count, 960);
    }

    SUBCASE("Cube, UV Sphere, Plane, Cylinder mesh generation")
    {
        auto cube = create_cube_mesh(1.0f);
        CHECK_EQ(cube.lods[0].surfaces[0].slice.index_count, 36);
        CHECK_EQ(cube.lods[0].attributes[0].element_count, 24);

        auto sphere = create_sphere_mesh(1.0f, 8, 8);
        CHECK_GT(sphere.lods[0].surfaces[0].slice.index_count, 0);

        auto plane = create_plane_mesh(5.0f, 5.0f, 2, 2);
        CHECK_EQ(plane.lods[0].surfaces[0].slice.index_count, 24);

        auto cyl = create_cylinder_mesh(1.0f, 2.0f, 12);
        CHECK_GT(cyl.lods[0].surfaces[0].slice.index_count, 0);
    }
}

TEST_CASE("rendering::render_world" * doctest::description("Verify RenderWorld multi-form geometry extraction and ECS synchronization"))
{
    static_assert(!std::is_move_constructible_v<RenderWorld>);
    static_assert(!std::is_move_assignable_v<RenderWorld>);
    World          ecs_world;
    ResourceRetire retire;
    GeometryCache  cache(retire);
    RenderWorld    render_world(cache);

    SUBCASE("Extract view, directional lights, and point lights")
    {
        auto  cam_entity = ecs_world.create("Camera");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 60.0f;
        cam.near_plane   = 0.1f;
        cam.far_plane    = 1000.0f;

        auto  light_entity = ecs_world.create("Sun");
        auto& dir          = ecs_world.add_component<DirectionalLight>(light_entity);
        dir.color          = Vector3(1.0f, 0.95f, 0.9f);
        dir.intensity      = 5.0f;
        auto& sun          = ecs_world.add_component<Sun>(light_entity);
        sun.angular_radius = 0.005f;
        sun.halo_size      = 12.0f;
        sun.halo_falloff   = 90.0f;
        sun.limb_darkening = 0.5f;

        RendererCapabilities caps{};
        render_world.extract(ecs_world, caps);

        CHECK_EQ(render_world.get_scene().directional_lights.size(), 1);
        CHECK_EQ(render_world.get_scene().directional_lights[0].intensity, 5.0f);
        CHECK_EQ(render_world.get_scene().directional_lights[0].angular_radius, doctest::Approx(0.005f));
        CHECK_EQ(render_world.get_scene().directional_lights[0].halo_size, doctest::Approx(12.0f));
        CHECK_EQ(render_world.get_scene().directional_lights[0].halo_falloff, doctest::Approx(90.0f));
        CHECK_EQ(render_world.get_scene().directional_lights[0].limb_darkening, doctest::Approx(0.5f));
        CHECK_EQ(render_world.get_view().fov, 60.0f);
        CHECK_EQ(render_world.get_view().near_plane, 0.1f);
    }

    SUBCASE("Extract procedural meshes (Trimesh form)")
    {
        auto  cube_entity = ecs_world.create("TestCube");
        auto& cube_mesh   = ecs_world.add_component<Mesh>(cube_entity);
        cube_mesh.mesh    = MeshAssetHandle(PROCEDURAL_CUBE_GUID);

        auto  ico_entity = ecs_world.create("TestIcosphere");
        auto& ico_mesh   = ecs_world.add_component<Mesh>(ico_entity);
        ico_mesh.mesh    = MeshAssetHandle(PROCEDURAL_ICOSPHERE_GUID);

        RendererCapabilities caps{};
        caps.supported_primitives = PrimitiveSupport::MESH;
        render_world.extract(ecs_world, caps);

        CHECK_EQ(render_world.get_scene().meshes.size(), 2);
    }

    SUBCASE("Extract SDF volume (SDF form)")
    {
        auto  sdf_entity = ecs_world.create("TestSDFSphere");
        auto& sdf        = ecs_world.add_component<SDFVolume>(sdf_entity);
        sdf.shape_type   = SDFShapeType::SPHERE;
        sdf.blend_op     = SDFBlendOp::SMOOTH_UNION;
        sdf.parameters   = Vector4(2.5f, 0.0f, 0.0f, 0.2f);

        RendererCapabilities caps{};
        caps.supported_primitives = PrimitiveSupport::SDF;
        render_world.extract(ecs_world, caps);

        CHECK_EQ(render_world.get_scene().sdfs.size(), 1);
        CHECK_EQ(render_world.get_scene().sdfs[0].shape_type, SDFShapeType::SPHERE);
        CHECK_EQ(render_world.get_scene().sdfs[0].blend_op, SDFBlendOp::SMOOTH_UNION);
        CHECK_EQ(render_world.get_scene().sdfs[0].parameters.x, 2.5f);
    }

    SUBCASE("Dynamic LOD selection by camera distance")
    {
        MeshAsset lod_mesh{};
        lod_mesh.min_bounds = Vector3(-1.0f);
        lod_mesh.max_bounds = Vector3(1.0f);

        auto make_dummy_lod = [&](uint index_count, float screen_size) {
            MeshLOD lod{};
            lod.screen_size = screen_size;

            Vector<Vector3> verts = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
            MeshAttribute   pos{};
            pos.semantics     = MeshSemantics::POSITION;
            pos.format        = GPUVertexFormat::FLOAT32x3;
            pos.element_count = static_cast<uint>(verts.size());
            pos.data.resize(verts.size() * sizeof(Vector3));
            std::memcpy(pos.data.data(), verts.data(), pos.data.size());
            lod.attributes.push_back(std::move(pos));

            Vector<uint>    idxs(index_count, 0u);
            IndexedTopology topo{};
            topo.index_format = GPUIndexFormat::UINT32;
            topo.index_data.resize(idxs.size() * sizeof(uint));
            std::memcpy(topo.index_data.data(), idxs.data(), topo.index_data.size());
            lod.topology = std::move(topo);
            return lod;
        };

        lod_mesh.lods.push_back(make_dummy_lod(12, 1.0f));
        lod_mesh.lods.push_back(make_dummy_lod(6, 0.5f));

        MeshAssetHandle lod_handle(0x12345678ABCDEF01ull);
        cache.acquire(lod_handle, lod_mesh, GeometryForm::INDEXED);

        auto  cam_entity = ecs_world.create("LODCam");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 60.0f;
        cam.aspect       = 1.0f;
        cam.near_plane   = 0.1f;
        cam.far_plane    = 500.0f;
        auto& cam_xform  = ecs_world.add_component<TransformLocal>(cam_entity);

        auto  mesh_entity = ecs_world.create("LODMesh");
        auto& mesh_comp   = ecs_world.add_component<Mesh>(mesh_entity);
        mesh_comp.mesh    = lod_handle;

        RendererCapabilities caps{};
        caps.supported_primitives = PrimitiveSupport::MESH;

        // Close camera -> LOD 0 (12 indices)
        cam_xform.position = Vector3(0.0f, 0.0f, 3.0f);
        render_world.extract(ecs_world, caps);
        REQUIRE_EQ(render_world.get_scene().meshes.size(), 1);
        CHECK_EQ(render_world.get_scene().meshes[0].index_count, 12);

        // Far camera -> LOD 1 (6 indices)
        cam_xform.position = Vector3(0.0f, 0.0f, 50.0f);
        render_world.extract(ecs_world, caps);
        REQUIRE_EQ(render_world.get_scene().meshes.size(), 1);
        CHECK_EQ(render_world.get_scene().meshes[0].index_count, 6);
    }

    SUBCASE("TAA jitter and temporal transform tracking")
    {
        auto  cam_entity   = ecs_world.create("TAACam");
        auto& cam          = ecs_world.add_component<Camera>(cam_entity);
        cam.fov            = 60.0f;
        cam.aspect         = 1.0f;
        cam.near_plane     = 0.1f;
        cam.far_plane      = 500.0f;
        auto& cam_xform    = ecs_world.add_component<TransformLocal>(cam_entity);
        cam_xform.position = Vector3(0.0f, 0.0f, 5.0f);

        auto  cube_entity   = ecs_world.create("TAACube");
        auto& cube_mesh     = ecs_world.add_component<Mesh>(cube_entity);
        cube_mesh.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
        auto& cube_xform    = ecs_world.add_component<TransformLocal>(cube_entity);
        cube_xform.position = Vector3(0.0f, 0.0f, 0.0f);

        RendererCapabilities caps{};
        caps.supported_primitives = PrimitiveSupport::MESH;

        render_world.reset_temporal_history();
        render_world.set_taa_jitter(true);

        // Frame 0: prev_view_projection == unjittered_view_projection, prev_transform == transform
        render_world.extract(ecs_world, caps);
        const Matrix4x4 frame0_unjittered_vp = render_world.get_view().unjittered_view_projection;
        CHECK(render_world.get_view().jitter_offset != Vector2(0.0f));
        CHECK(render_world.get_view().prev_view_projection == frame0_unjittered_vp);
        REQUIRE_EQ(render_world.get_scene().meshes.size(), 1);
        CHECK(render_world.get_scene().meshes[0].prev_transform == render_world.get_scene().meshes[0].transform);

        // Frame 1: move camera and cube; verify previous matrices are preserved
        ecs_world.registry.patch<TransformLocal>(cam_entity, [](TransformLocal& tl) {
            tl.position = Vector3(1.0f, 0.0f, 5.0f);
        });
        ecs_world.registry.patch<TransformLocal>(cube_entity, [](TransformLocal& tl) {
            tl.position = Vector3(2.0f, 0.0f, 0.0f);
        });
        render_world.extract(ecs_world, caps);
        CHECK(render_world.get_view().prev_view_projection == frame0_unjittered_vp);
        REQUIRE_EQ(render_world.get_scene().meshes.size(), 1);
        CHECK_EQ(render_world.get_scene().meshes[0].prev_transform[3][0], doctest::Approx(0.0f));
        CHECK_EQ(render_world.get_scene().meshes[0].transform[3][0], doctest::Approx(2.0f));
    }

    SUBCASE("Multi-view independent temporal history and camera priority")
    {
        auto  cam_low_ent  = ecs_world.create("LowPrioCam");
        auto& cam_low      = ecs_world.add_component<Camera>(cam_low_ent);
        cam_low.fov        = 45.0f;
        cam_low.priority   = 1;
        auto& low_xform    = ecs_world.add_component<TransformLocal>(cam_low_ent);
        low_xform.position = Vector3(0.0f, 0.0f, 5.0f);

        auto  cam_high_ent  = ecs_world.create("HighPrioCam");
        auto& cam_high      = ecs_world.add_component<Camera>(cam_high_ent);
        cam_high.fov        = 75.0f;
        cam_high.priority   = 10;
        auto& high_xform    = ecs_world.add_component<TransformLocal>(cam_high_ent);
        high_xform.position = Vector3(0.0f, 2.0f, 8.0f);

        RendererCapabilities caps{};
        caps.supported_primitives = PrimitiveSupport::MESH;

        // Primary view picks highest-priority active camera
        render_world.extract(ecs_world, caps);
        CHECK_EQ(render_world.get_view().status, RenderViewStatus::VALID);
        CHECK_EQ(render_world.get_view().fov, doctest::Approx(75.0f));

        // Deactivating high-priority camera falls back to low-priority camera
        cam_high.active = false;
        render_world.extract(ecs_world, caps);
        CHECK_EQ(render_world.get_view().fov, doctest::Approx(45.0f));
        cam_high.active = true;

        // Create two independent views with TAA jitter enabled
        const RenderViewID view_a = render_world.create_view({.taa_jitter_enabled = true});
        const RenderViewID view_b = render_world.create_view({.taa_jitter_enabled = true});
        REQUIRE(view_a.valid());
        REQUIRE(view_b.valid());
        CHECK_NE(view_a, view_b);

        // Extract view_a at 1280x720 and view_b at 640x480
        render_world.extract_scene(ecs_world, caps);
        render_world.extract_view(view_a, ecs_world, cam_low_ent, {1280, 720});
        render_world.extract_view(view_b, ecs_world, cam_high_ent, {640, 480});

        const RenderView* va0 = render_world.get_view(view_a);
        const RenderView* vb0 = render_world.get_view(view_b);
        REQUIRE(va0 != nullptr);
        REQUIRE(vb0 != nullptr);
        CHECK_EQ(va0->view_id, view_a);
        CHECK_EQ(vb0->view_id, view_b);
        CHECK_EQ(va0->fov, doctest::Approx(45.0f));
        CHECK_EQ(vb0->fov, doctest::Approx(75.0f));
        CHECK_EQ(va0->frame_index, 0u);
        CHECK_EQ(vb0->frame_index, 0u);

        const Matrix4x4 va_vp0 = va0->unjittered_view_projection;
        const Matrix4x4 vb_vp0 = vb0->unjittered_view_projection;

        // Move only cam_low; advance both views
        low_xform.position = Vector3(3.0f, 0.0f, 5.0f);
        render_world.extract_view(view_a, ecs_world, cam_low_ent, {1280, 720});
        render_world.extract_view(view_b, ecs_world, cam_high_ent, {640, 480});

        const RenderView* va1 = render_world.get_view(view_a);
        const RenderView* vb1 = render_world.get_view(view_b);
        CHECK_EQ(va1->prev_view_projection, va_vp0);
        CHECK_EQ(vb1->prev_view_projection, vb_vp0);
        CHECK_EQ(va1->frame_index, 1u);
        CHECK_EQ(vb1->frame_index, 1u);

        // Suspended (0x0) invalidates temporal history
        render_world.extract_view(view_a, ecs_world, cam_low_ent, {0, 0});
        CHECK_EQ(render_world.get_view(view_a)->status, RenderViewStatus::SUSPENDED);
        CHECK_FALSE(render_world.get_view(view_a)->is_valid());

        // Missing camera sets NO_CAMERA status
        render_world.extract_view(view_a, ecs_world, entt::null, {1280, 720});
        CHECK_EQ(render_world.get_view(view_a)->status, RenderViewStatus::NO_CAMERA);
        CHECK_FALSE(render_world.get_view(view_a)->is_valid());

        // Default view cannot be destroyed; custom views can
        CHECK_FALSE(render_world.destroy_view(render_world.get_default_view_id()));
        CHECK(render_world.destroy_view(view_a));
        CHECK(render_world.destroy_view(view_b));
        CHECK_EQ(render_world.get_view(view_a), nullptr);
    }

    SUBCASE("PerViewResourceMap extent recreation and GC")
    {
        struct DummyRes
        {
            int  id      = 0;
            bool retired = false;
        };

        PerViewResourceMap<DummyRes> map;
        int                          next_id     = 1;
        int                          retired_cnt = 0;

        auto create_fn = [&](GPUExtent2D) {
            return DummyRes{next_id++, false};
        };
        auto retire_fn = [&](DummyRes& r) {
            r.retired = true;
            ++retired_cnt;
        };

        const RenderViewID v1{1};
        const RenderViewID v2{2};

        auto& e1 = map.get_or_create(v1, {800, 600}, create_fn, retire_fn);
        CHECK_EQ(e1.resource.id, 1);
        auto& e2 = map.get_or_create(v2, {1024, 768}, create_fn, retire_fn);
        CHECK_EQ(e2.resource.id, 2);
        CHECK_EQ(retired_cnt, 0);

        // Same extent reuses existing entry
        auto& e1_same = map.get_or_create(v1, {800, 600}, create_fn, retire_fn);
        CHECK_EQ(e1_same.resource.id, 1);
        CHECK_EQ(retired_cnt, 0);

        // Changed extent retires old and creates new
        auto& e1_resized = map.get_or_create(v1, {1280, 720}, create_fn, retire_fn);
        CHECK_EQ(e1_resized.resource.id, 3);
        CHECK_EQ(retired_cnt, 1);

        // Advance frames while touching v1; GC should retire only v2 after max_unused_frames
        map.gc(1, retire_fn);
        CHECK_EQ(map.size(), 2);
        (void)map.get_or_create(v1, {1280, 720}, create_fn, retire_fn);
        map.gc(1, retire_fn);
        CHECK_EQ(map.size(), 1);
        CHECK_EQ(retired_cnt, 2);
        CHECK_EQ(map.find(v2), nullptr);
        CHECK(map.find(v1) != nullptr);

        map.clear(retire_fn);
        CHECK_EQ(retired_cnt, 3);
        CHECK(map.empty());
    }
}

TEST_CASE("rendering::render_events_and_features" * doctest::description("RenderEvent binding, priority ordering, and frame_data sharing"))
{
    struct DummyPayload
    {
        int value = 0;
    };

    struct TestFeature : public RenderFeature
    {
        Vector<int>& log;
        int          prio = 0;
        int          id   = 0;

        TestFeature(Vector<int>& in_log, int in_prio, int in_id)
            : log(in_log), prio(in_prio), id(in_id)
        {
        }

        StringView get_name() const override { return "TestFeature"; }
        int        priority(RenderEvent) const override { return prio; }

        void bind(RenderFeatureSet& feature_set) override
        {
            feature_set.bind<RenderEvent::OPAQUE_POST, &TestFeature::on_opaque_post>(*this);
        }

        void on_opaque_post(const RenderFrameContext& ctx)
        {
            log.push_back(id);
            if (auto p = ctx.frame_data ? ctx.frame_data->try_get<DummyPayload>() : nullptr) {
                p->value += id;
            }
        }
    };

    RenderFeatureSet feature_set;
    Vector<int>      call_log;

    auto f_late  = feature_set.add_feature<TestFeature>(call_log, 100, 3);
    auto f_early = feature_set.add_feature<TestFeature>(call_log, -50, 1);
    auto f_mid   = feature_set.add_feature<TestFeature>(call_log, 0, 2);
    REQUIRE(f_late != nullptr);
    REQUIRE(f_early != nullptr);
    REQUIRE(f_mid != nullptr);

    FrameGraphBuilder  builder;
    RenderView         view{};
    RenderScene        scene{};
    RenderFrameData    frame_data{};
    RenderFrameContext base_ctx{
        .builder = builder,
        .view    = view,
        .scene   = scene,
    };
    RenderFrameContext ctx = feature_set.prepare_context(base_ctx, frame_data);

    ctx.publish<DummyPayload>(10);
    ctx.invoke<RenderEvent::OPAQUE_POST>();

    REQUIRE_EQ(call_log.size(), 3);
    CHECK_EQ(call_log[0], 1);
    CHECK_EQ(call_log[1], 2);
    CHECK_EQ(call_log[2], 3);

    auto payload = frame_data.try_get<DummyPayload>();
    REQUIRE(payload != nullptr);
    CHECK_EQ(payload->value, 16);

    // disabling a feature skips its bound hook
    call_log.clear();
    f_mid->enabled = false;
    ctx.invoke<RenderEvent::OPAQUE_POST>();
    REQUIRE_EQ(call_log.size(), 2);
    CHECK_EQ(call_log[0], 1);
    CHECK_EQ(call_log[1], 3);
}

TEST_CASE("RenderFeatureSet: dependency DAG resolution, capability gating, and safe toggling")
{
    struct ContractFeature final : public RenderFeature
    {
        String                  name;
        Vector<String>&         log;
        int                     prio = 0;
        Vector<StringView>      req_features;
        Vector<StringView>      opt_features;
        RendererCapabilityFlags req_caps        = RendererCapabilityFlag::NONE;
        PrimitiveSupports       req_prims       = PrimitiveSupport::NONE;
        bool                    shutdown_called = false;

        ContractFeature(String in_name, Vector<String>& in_log, int in_prio = 0)
            : name(std::move(in_name)), log(in_log), prio(in_prio)
        {
        }

        StringView              get_name() const override { return name; }
        int                     priority(RenderEvent) const override { return prio; }
        Vector<StringView>      required_features() const override { return req_features; }
        Vector<StringView>      optional_features() const override { return opt_features; }
        RendererCapabilityFlags required_capabilities() const override { return req_caps; }
        PrimitiveSupports       required_primitives() const override { return req_prims; }

        TOML describe() const override
        {
            TOML meta;
            TOML intensity;
            intensity.insert_or_assign("description", "Test intensity");
            intensity.insert_or_assign("min", 0.0);
            intensity.insert_or_assign("max", 2.0);
            meta.insert_or_assign("intensity", std::move(intensity));
            return meta;
        }

        void shutdown() override { shutdown_called = true; }

        void bind(RenderFeatureSet& feature_set) override
        {
            feature_set.bind<RenderEvent::OPAQUE_POST, &ContractFeature::on_event>(*this);
        }

        void on_event(const RenderFrameContext&) { log.push_back(name); }
    };

    // 1. Topological ordering overrides priority when a dependency exists
    {
        RenderFeatureSet fs;
        Vector<String>   log;

        // Consumer registered first with lower priority (-10), producer registered second with higher priority (+100)
        auto consumer          = fs.add_feature<ContractFeature>("taa", log, -10);
        consumer->req_features = {"gbuffer"};

        auto producer = fs.add_feature<ContractFeature>("gbuffer", log, 100);

        // Independent feature with priority 0 should still sort between/before independent hooks by priority
        auto independent = fs.add_feature<ContractFeature>("vignette", log, 50);

        auto res = fs.resolve();
        REQUIRE(res.has_value());

        FrameGraphBuilder  builder;
        RenderView         view{};
        RenderScene        scene{};
        RenderFrameData    frame_data{};
        RenderFrameContext ctx = fs.prepare_context(RenderFrameContext{.builder = builder, .view = view, .scene = scene}, frame_data);
        ctx.invoke<RenderEvent::OPAQUE_POST>();

        REQUIRE_EQ(log.size(), 3);
        // vignette (prio 50) has no deps so it can run before gbuffer (prio 100),
        // but gbuffer MUST run before taa (even though taa has prio -10)
        auto it_gbuffer = std::find(log.begin(), log.end(), "gbuffer");
        auto it_taa     = std::find(log.begin(), log.end(), "taa");
        REQUIRE(it_gbuffer != log.end());
        REQUIRE(it_taa != log.end());
        CHECK(it_gbuffer < it_taa);
    }

    // 2. Missing required feature / cycle detection & init() error propagation
    {
        RenderFeatureSet fs;
        Vector<String>   log;
        auto             a = fs.add_feature<ContractFeature>("a", log);
        a->req_features    = {"missing"};
        CHECK(!fs.resolve().has_value());
        CHECK(!fs.init(RenderInitContext{}).has_value());
        CHECK(!a->initialized);

        a->req_features = {"b"};
        auto b          = fs.add_feature<ContractFeature>("b", log);
        b->req_features = {"a"};
        CHECK(!fs.resolve().has_value());
        CHECK(!fs.init(RenderInitContext{}).has_value());
    }

    // 3. Capability & primitive gating
    {
        RenderFeatureSet fs;
        Vector<String>   log;
        auto             ddgi = fs.add_feature<ContractFeature>("ddgi", log);
        ddgi->req_caps        = RendererCapabilityFlag::HARDWARE_RAYTRACING;
        ddgi->req_prims       = PrimitiveSupport::BVH;

        RendererCapabilities raster_only;
        raster_only.features             = RendererCapabilityFlag::RASTERIZATION;
        raster_only.supported_primitives = PrimitiveSupport::MESH;
        CHECK(!fs.resolve(&raster_only).has_value());

        RendererCapabilities rt_caps;
        rt_caps.features             = RendererCapabilityFlag::RASTERIZATION | RendererCapabilityFlag::HARDWARE_RAYTRACING;
        rt_caps.supported_primitives = PrimitiveSupport::MESH | PrimitiveSupport::BVH;
        CHECK(fs.resolve(&rt_caps).has_value());
    }

    // 4. Safe runtime toggling (reject by default, cascade when requested) + trim_inactive + describe
    {
        RenderFeatureSet fs;
        Vector<String>   log;
        auto             gbuf = fs.add_feature<ContractFeature>("gbuffer", log);
        gbuf->initialized     = true;

        auto ssao          = fs.add_feature<ContractFeature>("ssao", log);
        ssao->req_features = {"gbuffer"};
        ssao->initialized  = true;

        REQUIRE(fs.resolve().has_value());

        // Reject disabling gbuffer while ssao is enabled
        CHECK(!fs.set_feature_enabled("gbuffer", false).has_value());
        CHECK(gbuf->enabled);
        CHECK(ssao->enabled);

        // Cascade disable succeeds
        CHECK(fs.set_feature_enabled("gbuffer", false, true).has_value());
        CHECK(!gbuf->enabled);
        CHECK(!ssao->enabled);

        // trim_inactive releases disabled features' resources
        fs.trim_inactive();
        CHECK(gbuf->shutdown_called);
        CHECK(!gbuf->initialized);
        CHECK(ssao->shutdown_called);
        CHECK(!ssao->initialized);

        // Re-enabling ssao without cascade fails because gbuffer is disabled
        CHECK(!fs.set_feature_enabled("ssao", true, false).has_value());

        // Describe collects TOML metadata
        TOML desc;
        fs.describe(desc);
        REQUIRE(desc.contains("features"));
        auto features_tbl = desc["features"].as_table();
        REQUIRE(features_tbl != nullptr);
        CHECK(features_tbl->contains("gbuffer"));
        CHECK(features_tbl->contains("ssao"));
    }

    // 5. Duplicate feature names are rejected, and late register_feature resolves before init
    {
        RenderFeatureSet fs;
        Vector<String>   log;
        fs.add_feature<ContractFeature>("dup", log);
        fs.add_feature<ContractFeature>("dup", log);
        CHECK(!fs.resolve().has_value());
    }
    {
        RenderFeatureSet fs;
        Vector<String>   log;
        REQUIRE(fs.init(RenderInitContext{}).has_value());

        auto late          = make_own<ContractFeature>("late_invalid", log);
        late->req_features = {"nonexistent"};
        auto late_ptr      = fs.register_feature(std::move(late));
        REQUIRE(late_ptr != nullptr);
        CHECK(!late_ptr->initialized);
    }

    // 6. Hardware capability resolution & feature availability vs enabled state + RendererRequirements
    {
        RendererRequirements reqs;
        reqs.required_gpu_features = {GPUFeatureName::MESH_SHADER};
        CHECK(check_renderer_requirements(reqs, GPUDevice{}).has_value());
    }
    {
        RendererCapabilities declared;
        declared.features             = RendererCapabilityFlag::RASTERIZATION | RendererCapabilityFlag::MESH_SHADERS | RendererCapabilityFlag::HARDWARE_RAYTRACING;
        declared.supported_primitives = PrimitiveSupport::MESH | PrimitiveSupport::BVH;

        GPUSupportedFeatures no_rt_hw{};
        no_rt_hw.mesh_shader = true;

        const RendererCapabilities resolved_no_rt = resolve_renderer_capabilities(declared, no_rt_hw);
        CHECK(resolved_no_rt.features.contains(RendererCapabilityFlag::RASTERIZATION));
        CHECK(resolved_no_rt.features.contains(RendererCapabilityFlag::MESH_SHADERS));
        CHECK(!resolved_no_rt.features.contains(RendererCapabilityFlag::HARDWARE_RAYTRACING));
        CHECK(!resolved_no_rt.supported_primitives.contains(PrimitiveSupport::BVH));

        RenderFeatureSet fs;
        Vector<String>   log;
        auto             rt_feat = fs.add_feature<ContractFeature>("rt_gi", log);
        rt_feat->req_caps        = RendererCapabilityFlag::HARDWARE_RAYTRACING;
        rt_feat->req_prims       = PrimitiveSupport::BVH;
        rt_feat->enabled         = false;

        CHECK(!fs.is_feature_available("rt_gi", &resolved_no_rt));
        CHECK(fs.is_feature_available("rt_gi", &declared));
        CHECK(!rt_feat->enabled);
    }
}
