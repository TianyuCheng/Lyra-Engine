#include <Lyra/Lyra.hpp>
#include <doctest/doctest.h>
#include <Lyra/Rendering/MeshPass.h>
#include <Lyra/Rendering/FrameUniforms.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>

using namespace lyra;

TEST_CASE("rendering::shading_model_registry" * doctest::description("Verify equal treatment of builtin and custom shading models"))
{
    static_assert(std::is_same_v<ShadingModelID, lyra::GUID>, "ShadingModelID must be an alias of GUID");

    ShadingModelRegistry::init();

    SUBCASE("Data-driven models from Engine/Assets/Shading are queryable by shader_id")
    {
        auto standard_id = ShadingModelRegistry::resolve_id("lyra:Standard");
        REQUIRE(standard_id.has_value());
        auto standard_opt = ShadingModelRegistry::get_model(*standard_id);
        REQUIRE(standard_opt.has_value());
        CHECK_EQ(standard_opt->name, "Standard");
        CHECK_EQ(standard_opt->shader_id, "lyra:Standard");
        CHECK_EQ(standard_opt->shader_module_path, "sys://Shaders/Shading/Standard.slang");
        CHECK_EQ(standard_opt->struct_name, "StandardMaterial");

        auto clearcoat_id = ShadingModelRegistry::resolve_id("lyra:Clearcoat");
        REQUIRE(clearcoat_id.has_value());
        auto clearcoat_opt = ShadingModelRegistry::get_model(*clearcoat_id);
        REQUIRE(clearcoat_opt.has_value());
        CHECK_EQ(clearcoat_opt->name, "Clearcoat");
        CHECK_EQ(clearcoat_opt->shader_id, "lyra:Clearcoat");
        CHECK_EQ(clearcoat_opt->shader_module_path, "sys://Shaders/Shading/Clearcoat.slang");
        CHECK_EQ(clearcoat_opt->struct_name, "ClearcoatMaterial");

        auto subsurface_id = ShadingModelRegistry::resolve_id("lyra:Subsurface");
        REQUIRE(subsurface_id.has_value());
        auto subsurface_opt = ShadingModelRegistry::get_model(*subsurface_id);
        REQUIRE(subsurface_opt.has_value());
        CHECK_EQ(subsurface_opt->name, "Subsurface");
        CHECK_EQ(subsurface_opt->shader_id, "lyra:Subsurface");
        CHECK_EQ(subsurface_opt->shader_module_path, "sys://Shaders/Shading/Subsurface.slang");
        CHECK_EQ(subsurface_opt->struct_name, "SubsurfaceMaterial");

        auto unlit_id = ShadingModelRegistry::resolve_id("lyra:Unlit");
        REQUIRE(unlit_id.has_value());
        auto unlit_opt = ShadingModelRegistry::get_model(*unlit_id);
        REQUIRE(unlit_opt.has_value());
        CHECK_EQ(unlit_opt->name, "Unlit");
        CHECK_EQ(unlit_opt->shader_id, "lyra:Unlit");
        CHECK_EQ(unlit_opt->shader_module_path, "sys://Shaders/Shading/Unlit.slang");
        CHECK_EQ(unlit_opt->struct_name, "UnlitMaterial");

        auto toon_id = ShadingModelRegistry::resolve_id("lyra:Toon");
        REQUIRE(toon_id.has_value());
        auto toon_opt = ShadingModelRegistry::get_model(*toon_id);
        REQUIRE(toon_opt.has_value());
        CHECK_EQ(toon_opt->name, "Toon");
        CHECK_EQ(toon_opt->shader_id, "lyra:Toon");
        CHECK_EQ(toon_opt->shader_module_path, "sys://Shaders/Shading/Toon.slang");
        CHECK_EQ(toon_opt->struct_name, "ToonMaterial");
    }

    SUBCASE("Custom user shading models register identically without distinction")
    {
        constexpr ShadingModelID CUSTOM_GUID = 0x9876543210ULL;
        ShadingModelInfo         custom_info{
                    .id                 = CUSTOM_GUID,
                    .shader_id          = "app:Hologram",
                    .name               = "Hologram",
                    .shader_module_path = "app://Shaders/Hologram.slang",
                    .struct_name        = "HologramMaterial",
        };

        ShadingModelRegistry::register_model(custom_info);

        auto retrieved = ShadingModelRegistry::get_model(CUSTOM_GUID);
        REQUIRE(retrieved.has_value());
        CHECK_EQ(retrieved->name, "Hologram");
        CHECK_EQ(retrieved->shader_module_path, "app://Shaders/Hologram.slang");
        CHECK_EQ(retrieved->struct_name, "HologramMaterial");

        auto all = ShadingModelRegistry::all_models();
        CHECK(all.size() >= 4);
    }

    SUBCASE("resolve_id maps namespaced info:id to deterministic ShadingModelID")
    {
        CHECK_EQ(ShadingModelRegistry::resolve_id("lyra:Standard"), ShadingModelRegistry::id_from_shader_id("lyra:Standard"));
        CHECK_EQ(ShadingModelRegistry::resolve_id("lyra:Clearcoat"), ShadingModelRegistry::id_from_shader_id("lyra:Clearcoat"));
        CHECK_EQ(ShadingModelRegistry::resolve_id("lyra:Subsurface"), ShadingModelRegistry::id_from_shader_id("lyra:Subsurface"));
        CHECK_EQ(ShadingModelRegistry::resolve_id("lyra:Unlit"), ShadingModelRegistry::id_from_shader_id("lyra:Unlit"));
        CHECK_EQ(ShadingModelRegistry::resolve_id("lyra:Toon"), ShadingModelRegistry::id_from_shader_id("lyra:Toon"));
    }
}

TEST_CASE("rendering::render_sort_key" * doctest::description("Verify bitwise sorting and state-change minimization"))
{
    SUBCASE("Opaque sorting minimizes pipeline changes, then buffer changes, then front-to-back depth")
    {
        // pipeline 1 vs pipeline 2
        auto key_p1 = RenderSortKey::make(1, 10, 0.9f, false);
        auto key_p2 = RenderSortKey::make(2, 5, 0.1f, false);
        CHECK(key_p1 < key_p2);

        // same pipeline, buffer 1 vs buffer 2
        auto key_b1 = RenderSortKey::make(1, 10, 0.9f, false);
        auto key_b2 = RenderSortKey::make(1, 20, 0.1f, false);
        CHECK(key_b1 < key_b2);

        // same pipeline and buffer, front-to-back depth
        auto key_near = RenderSortKey::make(1, 10, 0.2f, false);
        auto key_far  = RenderSortKey::make(1, 10, 0.8f, false);
        CHECK(key_near < key_far);
    }

    SUBCASE("Translucent sorting sorts back-to-front depth")
    {
        auto key_near = RenderSortKey::make(1, 10, 0.2f, true);
        auto key_far  = RenderSortKey::make(1, 10, 0.8f, true);
        CHECK(key_far < key_near);
    }
}

TEST_CASE("rendering::mesh_pass_pipeline_resolver" * doctest::description("Verify MeshPass delegates pipeline resolution to caller without manager coupling"))
{
    MeshPass pass;

    RenderScene   scene;
    MeshPrimitive prim{};
    prim.geometry.index_count         = 6;
    prim.geometry.vertex_slice.buffer = GPUBufferHandle{1};
    prim.geometry.vertex_slice.size   = 1024;
    prim.geometry.index_slice.buffer  = GPUBufferHandle{2};
    prim.geometry.index_slice.size    = 24;
    prim.index_count                  = 6;
    auto standard_id                  = ShadingModelRegistry::id_from_shader_id("lyra:Standard");
    prim.shading_model_id             = standard_id;
    scene.meshes.push_back(prim);

    RenderView view{};
    view.camera_position = Vector3(0.0f, 0.0f, 5.0f);

    uint resolve_called = 0;
    pass.prepare(GPUDevice{}, scene, view, [&](const MeshPrimitive& mesh) -> GPURenderPipeline {
        resolve_called++;
        CHECK_EQ(mesh.shading_model_id, standard_id);
        GPURenderPipeline pipe{};
        pipe.handle = GPURenderPipelineHandle{42};
        return pipe;
    });

    CHECK_EQ(resolve_called, 1);
    CHECK_EQ(pass.get_draw_call_count(), 1);
    CHECK_EQ(pass.get_triangle_count(), 2);
}

TEST_CASE("rendering::shading_model_variant_compilation" * doctest::description("Verify compilation and reflection across specialized shading model variants without module collisions"))
{
    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("sys://", "Engine/Assets", 0);

    static CString     includes[] = {"Engine/Assets/Shaders"};
    CompilerDescriptor cdesc{};
    cdesc.target    = CompileTarget::SPIRV;
    cdesc.includes  = includes;
    cdesc.fs_loader = &loader;
    auto compiler   = Compiler::init(cdesc);
    REQUIRE(compiler != nullptr);

    // 1. Specialize & reflect Forward+ pass for all data-driven shading models via MaterialShaderCompiler
    for (CString shader_id : {
             "lyra:Standard",
             "lyra:Clearcoat",
             "lyra:Subsurface",
             "lyra:Unlit",
             "lyra:Toon"}) {
        auto model_id = ShadingModelRegistry::resolve_id(shader_id);
        REQUIRE(model_id.has_value());
        auto info = ShadingModelRegistry::get_model(*model_id);
        REQUIRE(info.has_value());
        auto spec_mod = MaterialShaderCompiler::specialize_pass(*compiler, MaterialPassKind::FORWARD, *info);
        REQUIRE(spec_mod.has_value());
        auto spec_refl = compiler->reflect({
            {*spec_mod, "vsmain"},
            {*spec_mod, "fsmain"},
        });
        REQUIRE(spec_refl.has_value());
        if (StringView(shader_id) == "lyra:Standard") {
            CHECK_EQ(*(*spec_refl)->get_immediate_size(), sizeof(MeshDrawInstance));
            CHECK_EQ(sizeof(MeshDrawInstance), 112);
            auto layouts = (*spec_refl)->get_bind_group_layouts();
            REQUIRE(layouts.has_value());
            REQUIRE_EQ(layouts->size(), 3);
            CHECK_EQ((*layouts)[0].entries.size(), 14);
            CHECK_EQ((*layouts)[1].entries.size(), 1);
            CHECK_EQ((*layouts)[2].entries.size(), 2);
        }
    }

    // 5. Compile and reflect Skybox shader
    CompileDescriptor sky_desc{};
    sky_desc.module = "AtmosphereSkyPass";
    sky_desc.path   = "sys://Shaders/Sky/AtmosphereSkyPass.slang";
    auto sky_mod    = compiler->compile(sky_desc);
    REQUIRE(sky_mod.has_value());

    auto refl_sky = compiler->reflect({
        {*sky_mod, "vsmain"},
        {*sky_mod, "fsmain"},
    });
    REQUIRE(refl_sky.has_value());

    // 6. Compile Clouds shader module
    CompileDescriptor cloud_desc{};
    cloud_desc.module = "Clouds";
    cloud_desc.path   = "sys://Shaders/Sky/Clouds.slang";
    auto cloud_mod    = compiler->compile(cloud_desc);
    REQUIRE(cloud_mod.has_value());
}

TEST_CASE("rendering::gpu_driven_shaders_compile")
{
    FileLoader loader(FSLoader::NATIVE);
    REQUIRE(loader.mount("sys://", "Engine/Assets", 0).has_value());
    CString     includes[] = {"sys://Shaders"};
    ShaderCache cache({.search_dirs = {"sys://Shaders"}, .compile_flags = CompileFlag::REFLECT});

    for (auto target : {
             CompileTarget::SPIRV,
#ifdef __APPLE__
             CompileTarget::MSL,
#endif
         }) {
        CAPTURE(target);
        auto compiler = Compiler::init({
            .flags     = CompileFlag::REFLECT,
            .target    = target,
            .includes  = includes,
            .fs_loader = &loader,
        });
        REQUIRE(compiler != nullptr);

        // The renderer can still present a frame when these optional pipelines fail.
        constexpr StringView cull_entries[] = {"cs_meshlet_cull"};
        auto                 cull           = ShaderCache::compile(&cache, *compiler, &loader, target,
                                      {.path = "sys://Shaders/GPUDriven/MeshletCulling.slang"}, cull_entries);
        REQUIRE(cull.has_value());
        CHECK(cull->find_blob("cs_meshlet_cull").has_value());

        constexpr StringView render_entries[] = {"vsmain", "fsmain"};
        auto                 translucent      = ShaderCache::compile(&cache, *compiler, &loader, target,
                                 {.path = "sys://Shaders/GPUDriven/VisibilityTranslucent.slang"}, render_entries);
        REQUIRE(translucent.has_value());
        for (auto entry : render_entries)
            CHECK(translucent->find_blob(entry).has_value());

        for (CString name : {"lyra:Standard", "lyra:Clearcoat", "lyra:Subsurface", "lyra:Unlit", "lyra:Toon"}) {
            CAPTURE(name);
            auto model = ShadingModelRegistry::get_model(ShadingModelRegistry::id_from_shader_id(name));
            REQUIRE(model.has_value());
            auto gbuffer = MaterialShaderCompiler::specialize_asset(
                *compiler, &cache, &loader, target, MaterialPassKind::VIS_GBUFFER, *model);
            REQUIRE(gbuffer.has_value());
            for (auto entry : render_entries)
                CHECK(gbuffer->find_blob(entry).has_value());
        }
    }
}

TEST_CASE("rendering::frame_uniforms_data_layout_and_values")
{
    FrameTimeContext active{};
    active.total_time          = 2.5f;
    active.delta_time          = 0.016f;
    active.time_scale          = 1.0f;
    active.interpolation_alpha = 0.25f;
    active.frame_index         = 42;
    active.paused              = false;

    const auto u = FrameUniformsData::from_time(active);
    CHECK_EQ(u.time, doctest::Approx(2.5f));
    CHECK_EQ(u.delta_time, doctest::Approx(0.016f));
    CHECK_EQ(u.prev_time, doctest::Approx(2.484f));
    CHECK_EQ(u.inv_delta_time, doctest::Approx(1.0f / 0.016f));
    CHECK_EQ(u.sin_time, doctest::Approx(std::sin(2.5f)));
    CHECK_EQ(u.cos_time, doctest::Approx(std::cos(2.5f)));
    CHECK_EQ(u.time_scale, doctest::Approx(1.0f));
    CHECK_EQ(u.interpolation_alpha, doctest::Approx(0.25f));
    CHECK_EQ(u.frame_index, 42u);
    CHECK_EQ(u.paused, 0u);

    FrameTimeContext paused = active;
    paused.paused           = true;
    const auto p            = FrameUniformsData::from_time(paused);
    CHECK_EQ(p.delta_time, doctest::Approx(0.0f));
    CHECK_EQ(p.inv_delta_time, doctest::Approx(0.0f));
    CHECK_EQ(p.prev_time, doctest::Approx(2.5f));
    CHECK_EQ(p.paused, 1u);
}
