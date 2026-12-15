#include <doctest/doctest.h>
#include <Lyra/Rendering/RendererManager.h>
#include <Lyra/Runtime/Application.h>
#include <filesystem>
#include <fstream>

#include "../../Modules/Renderers/Forward/ForwardSettings.h"
#include "../../Modules/Renderers/Deferred/DeferredSettings.h"
#include <Lyra/Rendering/Passes/GPUDrivenSettings.h>
#include <Lyra/Rendering/Passes/PathTracerSettings.h>
#include <Lyra/Rendering/Features/SSGIFeature.h>

using namespace lyra;

TEST_SUITE("rendering::renderer_config")
{
    TEST_CASE("ForwardSettings TOML round-trip and defaults")
    {
        ForwardSettings settings{};
        CHECK_EQ(settings.max_lights_per_cluster, 256);
        CHECK_EQ(settings.cluster_slices_z, 24);
        CHECK_EQ(settings.shadow.resolution, 2048);
        CHECK(settings.shadow.enabled);
        CHECK(settings.enable_depth_prepass);

        // serialize to TOML
        String toml_str = settings.serialize_toml();
        CHECK_FALSE(toml_str.empty());

        // modify values
        settings.max_lights_per_cluster = 512;
        settings.cluster_slices_z       = 32;
        settings.shadow.enabled         = false;
        settings.shadow.resolution      = 4096;
        settings.tonemapping.exposure   = 2.5f;

        String modified_toml = settings.serialize_toml();
        CHECK(modified_toml.find("max_lights_per_cluster = 512") != String::npos);

        // deserialize back into fresh settings
        auto restored = ForwardSettings::deserialize_toml(modified_toml);
        CHECK_EQ(restored.max_lights_per_cluster, 512);
        CHECK_EQ(restored.cluster_slices_z, 32);
        CHECK_FALSE(restored.shadow.enabled);
        CHECK_EQ(restored.shadow.resolution, 4096);
        CHECK_EQ(restored.tonemapping.exposure, 2.5f);
    }

    TEST_CASE("DeferredSettings TOML round-trip and defaults")
    {
        DeferredSettings settings{};
        CHECK(settings.shadow.enabled);
        CHECK_EQ(settings.shadow.pcf_samples, 16);
        CHECK_EQ(settings.ssr_max_step, 64);

        settings.shadow.pcf_samples = 32;
        settings.ssr_max_step       = 128;
        settings.enable_ssr         = false;

        String toml_str = settings.serialize_toml();
        auto   restored = DeferredSettings::deserialize_toml(toml_str);
        CHECK_EQ(restored.shadow.pcf_samples, 32);
        CHECK_EQ(restored.ssr_max_step, 128);
        CHECK_FALSE(restored.enable_ssr);
    }

    TEST_CASE("GPUDrivenSettings TOML round-trip and defaults")
    {
        GPUDrivenSettings settings{};
        CHECK(settings.enable_hiz_culling);
        CHECK(settings.enable_cone_culling);
        CHECK_EQ(settings.max_draw_batches, 65536);

        settings.max_draw_batches   = 131072;
        settings.enable_hiz_culling = false;

        String toml_str = settings.serialize_toml();
        auto   restored = GPUDrivenSettings::deserialize_toml(toml_str);
        CHECK_EQ(restored.max_draw_batches, 131072);
        CHECK_FALSE(restored.enable_hiz_culling);
    }

    TEST_CASE("PathTracerSettings TOML round-trip and defaults")
    {
        PathTracerSettings settings{};
        CHECK_EQ(settings.max_bounces, 4);
        CHECK_EQ(settings.samples_per_pixel, 1);
        CHECK_FALSE(settings.enable_denoiser);
        CHECK_FALSE(settings.enable_radiance_cache);
        CHECK_FALSE(settings.enable_restir_pt);

        settings.max_bounces                   = 16;
        settings.samples_per_pixel             = 8;
        settings.enable_denoiser               = true;
        settings.denoiser_iterations           = 5;
        settings.enable_radiance_cache         = true;
        settings.radiance_cache_cell_size      = 0.5f;
        settings.radiance_cache_capacity       = 32768;
        settings.radiance_cache_min_samples    = 2;
        settings.radiance_cache_max_samples    = 32;
        settings.radiance_cache_max_age        = 60;
        settings.enable_restir_pt              = true;
        settings.restir_pt_temporal_max_m      = 24;
        settings.restir_pt_spatial_neighbors   = 6;
        settings.restir_pt_spatial_radius      = 24.0f;
        settings.restir_pt_roughness_threshold = 0.35f;

        String toml_str = settings.serialize_toml();
        auto   restored = PathTracerSettings::deserialize_toml(toml_str);
        CHECK_EQ(restored.max_bounces, 16);
        CHECK_EQ(restored.samples_per_pixel, 8);
        CHECK(restored.enable_denoiser);
        CHECK_EQ(restored.denoiser_iterations, 5);
        CHECK(restored.enable_radiance_cache);
        CHECK_EQ(restored.radiance_cache_cell_size, doctest::Approx(0.5f));
        CHECK_EQ(restored.radiance_cache_capacity, 32768);
        CHECK_EQ(restored.radiance_cache_min_samples, 2);
        CHECK_EQ(restored.radiance_cache_max_samples, 32);
        CHECK_EQ(restored.radiance_cache_max_age, 60);
        CHECK(restored.enable_restir_pt);
        CHECK_EQ(restored.restir_pt_temporal_max_m, 24);
        CHECK_EQ(restored.restir_pt_spatial_neighbors, 6);
        CHECK_EQ(restored.restir_pt_spatial_radius, doctest::Approx(24.0f));
        CHECK_EQ(restored.restir_pt_roughness_threshold, doctest::Approx(0.35f));
    }

    TEST_CASE("BackgroundSettings and TonemappingSettings TOML round-trip")
    {
        BackgroundSettings bg{};
        bg.mode         = BackgroundMode::CUBEMAP;
        bg.clear_color  = Vector4(0.25f, 0.5f, 0.75f, 1.0f);
        bg.sky_exposure = 2.0f;
        bg.sky_rotation = 1.5f;

        auto bg_tbl      = bg.serialize();
        auto bg_restored = BackgroundSettings{};
        bg_restored.deserialize(bg_tbl);
        CHECK_EQ(bg_restored.mode, BackgroundMode::CUBEMAP);
        CHECK_EQ(bg_restored.clear_color.x, doctest::Approx(0.25f));
        CHECK_EQ(bg_restored.clear_color.y, doctest::Approx(0.5f));
        CHECK_EQ(bg_restored.clear_color.z, doctest::Approx(0.75f));
        CHECK_EQ(bg_restored.sky_exposure, doctest::Approx(2.0f));
        CHECK_EQ(bg_restored.sky_rotation, doctest::Approx(1.5f));

        TonemappingSettings tm{};
        tm.set_operator(TonemapOperator::AGX);
        tm.exposure          = 1.75f;
        tm.use_auto_exposure = true;

        auto tm_tbl      = tm.serialize();
        auto tm_restored = TonemappingSettings{};
        tm_restored.deserialize(tm_tbl);
        CHECK_EQ(tm_restored.get_operator(), TonemapOperator::AGX);
        CHECK_EQ(tm_restored.exposure, doctest::Approx(1.75f));
        CHECK(tm_restored.use_auto_exposure);
    }

    TEST_CASE("RendererManager agnostic TOML configuration lifecycle")
    {
        AppContext         context;
        RendererManager    rm;
        RendererDescriptor desc{};
        rm.init(context, desc);

        auto load_res = rm.load_renderer(context, "lyra-forward");
        REQUIRE(load_res.has_value());
        REQUIRE(rm.has_active_renderer());

        // apply toml config
        String new_config = "max_lights_per_cluster = 128\ncluster_slices_z = 16\nenable_shadows = false\n";
        auto   apply_res  = rm.load_config_toml(new_config);
        CHECK(apply_res.has_value());

        // test loading from file
        Path tmp_path = std::filesystem::temp_directory_path() / "test_forward_cfg.toml";
        {
            std::ofstream f(tmp_path);
            f << "max_lights_per_cluster = 64\ncluster_slices_z = 8\n";
        }
        auto load_file_res = rm.load_config_file(tmp_path);
        CHECK(load_file_res.has_value());

        std::filesystem::remove(tmp_path);

        rm.shutdown(context);
    }

    TEST_CASE("SSGIFeature TOML configuration round-trip")
    {
        SSGIFeature feature;
        CHECK(feature.get_name() == "SSGI");
        CHECK(feature.enabled == true);

        TOML cfg;
        cfg.insert_or_assign("enabled", false);
        cfg.insert_or_assign("radius", 3.25);
        cfg.insert_or_assign("thickness", 0.5);
        cfg.insert_or_assign("ao_intensity", 1.4);
        cfg.insert_or_assign("indirect_intensity", 2.2);
        cfg.insert_or_assign("temporal_blend", 0.9);
        cfg.insert_or_assign("num_directions", int64_t{6});
        cfg.insert_or_assign("num_steps", int64_t{12});
        cfg.insert_or_assign("debug_mode", int64_t{1});

        CHECK(feature.configure(cfg));
        CHECK(feature.enabled == false);
        CHECK(feature.settings.radius == doctest::Approx(3.25f));
        CHECK(feature.settings.thickness == doctest::Approx(0.5f));
        CHECK(feature.settings.ao_intensity == doctest::Approx(1.4f));
        CHECK(feature.settings.indirect_intensity == doctest::Approx(2.2f));
        CHECK(feature.settings.temporal_blend == doctest::Approx(0.9f));
        CHECK_EQ(feature.settings.num_directions, 6u);
        CHECK_EQ(feature.settings.num_steps, 12u);
        CHECK_EQ(static_cast<uint>(feature.settings.debug_mode), 1u);

        TOML out = feature.serialize();
        CHECK(out["enabled"].value_or(true) == false);
        CHECK(out["radius"].value_or(0.0) == doctest::Approx(3.25));
        CHECK(out["num_directions"].value_or(int64_t{0}) == 6);
        CHECK(out["num_steps"].value_or(int64_t{0}) == 12);
    }
}
