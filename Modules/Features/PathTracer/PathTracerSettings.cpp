#include <sstream>

#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering/Passes/PathTracerSettings.h>

using namespace lyra;

void PathTracerSettings::draw_inspector()
{
    ui::section("Path Tracing Integrator", LYRA_ICON_CAMERA, [&]() {
        ui::properties([&]() {
            ui::integer("Max Bounces", (int&)max_bounces, 1, 1, 32);
            ui::integer("Samples Per Pixel (SPP)", (int&)samples_per_pixel, 1, 1, 64);
            ui::integer("Russian Roulette Min Depth", (int&)rr_min_depth, 1, 1, 16);
            ui::number("Russian Roulette Threshold", rr_threshold, {.speed = 0.01f, .min = 0.01f, .max = 1.0f});
            ui::toggle("VNDF Importance Sampling", enable_vndf_sampling);
            ui::toggle("Multiple Importance Sampling (MIS)", enable_mis);
        });
    });

    ui::section("ReSTIR DI", LYRA_ICON_SETTINGS, [&]() {
        ui::properties([&]() {
            ui::toggle("Enable ReSTIR DI", enable_restir_di);
            ui::integer("Initial Candidates", (int&)restir_initial_candidates, 1, 1, 64);
            ui::integer("Temporal Max M", (int&)restir_temporal_max_m, 1, 1, 64);
            ui::integer("Spatial Neighbors", (int&)restir_spatial_neighbors, 1, 0, 16);
            ui::number("Spatial Radius", restir_spatial_radius, {.speed = 0.5f, .min = 1.0f, .max = 64.0f});
        });
    });

    ui::section("ReSTIR GI", LYRA_ICON_SETTINGS, [&]() {
        ui::properties([&]() {
            ui::toggle("Enable ReSTIR GI", enable_restir_gi);
            ui::integer("GI Temporal Max M", (int&)restir_gi_temporal_max_m, 1, 1, 64);
            ui::integer("GI Spatial Neighbors", (int&)restir_gi_spatial_neighbors, 1, 0, 16);
            ui::number("GI Spatial Radius", restir_gi_spatial_radius, {.speed = 0.5f, .min = 1.0f, .max = 64.0f});
        });
    });

    ui::section("ReSTIR PT", LYRA_ICON_SETTINGS, [&]() {
        ui::properties([&]() {
            ui::toggle("Enable ReSTIR PT (Overrides DI/GI)", enable_restir_pt);
            ui::integer("PT Temporal Max M", (int&)restir_pt_temporal_max_m, 1, 1, 64);
            ui::integer("PT Spatial Neighbors", (int&)restir_pt_spatial_neighbors, 1, 0, 16);
            ui::number("PT Spatial Radius", restir_pt_spatial_radius, {.speed = 0.5f, .min = 1.0f, .max = 64.0f});
            ui::number("PT Roughness Threshold", restir_pt_roughness_threshold, {.speed = 0.01f, .min = 0.01f, .max = 1.0f});
        });
    });

    ui::section("World-Space Radiance Cache", LYRA_ICON_SETTINGS, [&]() {
        ui::properties([&]() {
            ui::toggle("Enable Radiance Cache", enable_radiance_cache);
            ui::number("Cell Size", radiance_cache_cell_size, {.speed = 0.05f, .min = 0.05f, .max = 10.0f});
            ui::integer("Min Samples", (int&)radiance_cache_min_samples, 1, 1, 32);
            ui::integer("Max Samples", (int&)radiance_cache_max_samples, 1, 1, 256);
            ui::integer("Max Age (Frames)", (int&)radiance_cache_max_age, 1, 10, 1000);
        });
    });

    ui::section("À-Trous Denoiser", LYRA_ICON_SETTINGS, [&]() {
        ui::properties([&]() {
            ui::toggle("Enable Denoiser", enable_denoiser);
            ui::integer("Iterations", (int&)denoiser_iterations, 1, 1, 8);
            ui::number("Sigma Luma", denoiser_sigma_luma, {.speed = 0.1f, .min = 0.1f, .max = 20.0f});
            ui::number("Sigma Normal", denoiser_sigma_normal, {.speed = 1.0f, .min = 1.0f, .max = 128.0f});
            ui::number("Sigma Depth", denoiser_sigma_depth, {.speed = 0.05f, .min = 0.01f, .max = 5.0f});
        });
    });

    background.inspect();
    tonemapping.inspect();

    ui::section("Display", LYRA_ICON_CAMERA, [&]() {
        ui::properties([&]() {
            ui::integer("Debug Mode (0=Lit,1=N,2=Alb,3=Heat)", (int&)debug_mode, 1, 0, 3);
        });
    });
}

TOML PathTracerSettings::to_toml() const
{
    TOML tbl;
    tbl.insert("max_bounces", static_cast<int64_t>(max_bounces));
    tbl.insert("samples_per_pixel", static_cast<int64_t>(samples_per_pixel));
    tbl.insert("rr_min_depth", static_cast<int64_t>(rr_min_depth));
    tbl.insert("rr_threshold", static_cast<double>(rr_threshold));
    tbl.insert("enable_vndf_sampling", enable_vndf_sampling);
    tbl.insert("enable_mis", enable_mis);
    tbl.insert("enable_restir_di", enable_restir_di);
    tbl.insert("restir_initial_candidates", static_cast<int64_t>(restir_initial_candidates));
    tbl.insert("restir_temporal_max_m", static_cast<int64_t>(restir_temporal_max_m));
    tbl.insert("restir_spatial_neighbors", static_cast<int64_t>(restir_spatial_neighbors));
    tbl.insert("restir_spatial_radius", static_cast<double>(restir_spatial_radius));
    tbl.insert("enable_restir_gi", enable_restir_gi);
    tbl.insert("restir_gi_temporal_max_m", static_cast<int64_t>(restir_gi_temporal_max_m));
    tbl.insert("restir_gi_spatial_neighbors", static_cast<int64_t>(restir_gi_spatial_neighbors));
    tbl.insert("restir_gi_spatial_radius", static_cast<double>(restir_gi_spatial_radius));
    tbl.insert("enable_restir_pt", enable_restir_pt);
    tbl.insert("restir_pt_temporal_max_m", static_cast<int64_t>(restir_pt_temporal_max_m));
    tbl.insert("restir_pt_spatial_neighbors", static_cast<int64_t>(restir_pt_spatial_neighbors));
    tbl.insert("restir_pt_spatial_radius", static_cast<double>(restir_pt_spatial_radius));
    tbl.insert("restir_pt_roughness_threshold", static_cast<double>(restir_pt_roughness_threshold));
    tbl.insert("enable_radiance_cache", enable_radiance_cache);
    tbl.insert("radiance_cache_cell_size", static_cast<double>(radiance_cache_cell_size));
    tbl.insert("radiance_cache_capacity", static_cast<int64_t>(radiance_cache_capacity));
    tbl.insert("radiance_cache_min_samples", static_cast<int64_t>(radiance_cache_min_samples));
    tbl.insert("radiance_cache_max_samples", static_cast<int64_t>(radiance_cache_max_samples));
    tbl.insert("radiance_cache_max_age", static_cast<int64_t>(radiance_cache_max_age));
    tbl.insert("enable_denoiser", enable_denoiser);
    tbl.insert("denoiser_iterations", static_cast<int64_t>(denoiser_iterations));
    tbl.insert("denoiser_sigma_luma", static_cast<double>(denoiser_sigma_luma));
    tbl.insert("denoiser_sigma_normal", static_cast<double>(denoiser_sigma_normal));
    tbl.insert("denoiser_sigma_depth", static_cast<double>(denoiser_sigma_depth));
    tbl.insert("background", background.serialize());
    tonemapping.serialize(tbl);
    tbl.insert("debug_mode", static_cast<int64_t>(debug_mode));
    return tbl;
}

String PathTracerSettings::serialize_toml() const
{
    std::stringstream ss;
    ss << to_toml() << "\n";
    return ss.str();
}

void PathTracerSettings::from_toml(const TOML& tbl)
{
    if (auto val = tbl["max_bounces"].value<int64_t>()) max_bounces = static_cast<uint>(*val);
    if (auto val = tbl["samples_per_pixel"].value<int64_t>()) samples_per_pixel = static_cast<uint>(*val);
    if (auto val = tbl["rr_min_depth"].value<int64_t>()) rr_min_depth = static_cast<uint>(*val);
    if (auto val = tbl["rr_threshold"].value<double>()) rr_threshold = static_cast<float>(*val);
    if (auto val = tbl["enable_vndf_sampling"].value<bool>()) enable_vndf_sampling = *val;
    if (auto val = tbl["enable_mis"].value<bool>()) enable_mis = *val;
    if (auto val = tbl["enable_restir_di"].value<bool>()) enable_restir_di = *val;
    if (auto val = tbl["restir_initial_candidates"].value<int64_t>()) restir_initial_candidates = static_cast<uint>(*val);
    if (auto val = tbl["restir_temporal_max_m"].value<int64_t>()) restir_temporal_max_m = static_cast<uint>(*val);
    if (auto val = tbl["restir_spatial_neighbors"].value<int64_t>()) restir_spatial_neighbors = static_cast<uint>(*val);
    if (auto val = tbl["restir_spatial_radius"].value<double>()) restir_spatial_radius = static_cast<float>(*val);
    if (auto val = tbl["enable_restir_gi"].value<bool>()) enable_restir_gi = *val;
    if (auto val = tbl["restir_gi_temporal_max_m"].value<int64_t>()) restir_gi_temporal_max_m = static_cast<uint>(*val);
    if (auto val = tbl["restir_gi_spatial_neighbors"].value<int64_t>()) restir_gi_spatial_neighbors = static_cast<uint>(*val);
    if (auto val = tbl["restir_gi_spatial_radius"].value<double>()) restir_gi_spatial_radius = static_cast<float>(*val);
    if (auto val = tbl["enable_restir_pt"].value<bool>()) enable_restir_pt = *val;
    if (auto val = tbl["restir_pt_temporal_max_m"].value<int64_t>()) restir_pt_temporal_max_m = static_cast<uint>(*val);
    if (auto val = tbl["restir_pt_spatial_neighbors"].value<int64_t>()) restir_pt_spatial_neighbors = static_cast<uint>(*val);
    if (auto val = tbl["restir_pt_spatial_radius"].value<double>()) restir_pt_spatial_radius = static_cast<float>(*val);
    if (auto val = tbl["restir_pt_roughness_threshold"].value<double>()) restir_pt_roughness_threshold = static_cast<float>(*val);
    if (auto val = tbl["enable_radiance_cache"].value<bool>()) enable_radiance_cache = *val;
    if (auto val = tbl["radiance_cache_cell_size"].value<double>()) radiance_cache_cell_size = static_cast<float>(*val);
    if (auto val = tbl["radiance_cache_capacity"].value<int64_t>()) radiance_cache_capacity = static_cast<uint>(*val);
    if (auto val = tbl["radiance_cache_min_samples"].value<int64_t>()) radiance_cache_min_samples = static_cast<uint>(*val);
    if (auto val = tbl["radiance_cache_max_samples"].value<int64_t>()) radiance_cache_max_samples = static_cast<uint>(*val);
    if (auto val = tbl["radiance_cache_max_age"].value<int64_t>()) radiance_cache_max_age = static_cast<uint>(*val);
    if (auto val = tbl["enable_denoiser"].value<bool>()) enable_denoiser = *val;
    if (auto val = tbl["denoiser_iterations"].value<int64_t>()) denoiser_iterations = static_cast<uint>(*val);
    if (auto val = tbl["denoiser_sigma_luma"].value<double>()) denoiser_sigma_luma = static_cast<float>(*val);
    if (auto val = tbl["denoiser_sigma_normal"].value<double>()) denoiser_sigma_normal = static_cast<float>(*val);
    if (auto val = tbl["denoiser_sigma_depth"].value<double>()) denoiser_sigma_depth = static_cast<float>(*val);
    background.deserialize(tbl);
    tonemapping.deserialize(tbl);
    if (auto val = tbl["debug_mode"].value<int64_t>()) debug_mode = static_cast<uint>(*val);
}

PathTracerSettings PathTracerSettings::deserialize_toml(StringView toml_text)
{
    PathTracerSettings s;
    try {
        auto parsed = toml::parse(toml_text);
        s.from_toml(parsed);
    } catch (...) {
    }
    return s;
}
