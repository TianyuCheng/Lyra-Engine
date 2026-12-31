#pragma once

#ifndef LYRA_MODULES_RENDERING_FORWARD_RENDERER_H
#define LYRA_MODULES_RENDERING_FORWARD_RENDERER_H

#include "ForwardSettings.h"
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Passes/Pass.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Features/ForwardFeature.h>
#include <Lyra/Rendering/Passes/MotionVectorPass.h>
#include <Lyra/Rendering/Features/GPUDrivenFeature.h>

using namespace lyra;

/**
 * @brief Forward and Forward+ scene renderer composing modular engine passes.
 */
struct ForwardRenderer
{
    ForwardRenderer()  = default;
    ~ForwardRenderer() = default;

    auto init(
        GPUDevice                   device,
        Compiler                    compiler,
        const SystemTextures*       system_textures,
        GPUTextureFormat            color_format      = GPUTextureFormat::RGBA8UNORM,
        GPUTextureFormat            depth_format      = GPUTextureFormat::DEPTH32FLOAT,
        ShaderCache*                shader_cache      = nullptr,
        FileLoader*                 file_loader       = nullptr,
        const SystemSamplers*       system_samplers   = nullptr,
        const MaterialTextureTable* material_textures = nullptr) -> bool;
    void shutdown();

    auto render(const RenderFrameContext& ctx) -> RenderFrameOutputs;
    void resize(uint width, uint height);
    void invalidate_shaders(Optional<ShadingModelID> model_id = std::nullopt, ResourceRetire* retire = nullptr)
    {
        forward_feature.invalidate_pipelines(model_id, retire);
    }

    auto get_settings() -> ForwardSettings& { return settings; }
    auto get_settings() const -> const ForwardSettings& { return settings; }
    void set_settings(const ForwardSettings& s) { settings = s; }

    void get_statistics(RendererStats& out) const { out = stats; }

    bool configure(const TOML& config)
    {
        settings.from_toml(config);
        bool gpu_cfg_ok = true;
        if (auto features_tbl = config["features"].as_table()) {
            if (auto gpu_tbl = (*features_tbl)["GPUDriven"].as_table()) {
                gpu_cfg_ok = gpudriven_feature.configure(*gpu_tbl);
            }
        } else {
            gpu_cfg_ok = gpudriven_feature.configure(config);
        }
        if (!gpu_cfg_ok) {
            spdlog::error("ForwardRenderer::configure failed for GPUDrivenFeature");
            return false;
        }
        if (auto res = features.configure(config); !res) {
            spdlog::error("ForwardRenderer::configure failed: {}", res.error());
            return false;
        }
        return !is_initialized() || ensure_gpu_driven();
    }

    TOML serialize() const
    {
        TOML out = settings.to_toml();
        features.serialize(out);
        if (settings.use_gpu_driven || gpudriven_feature.valid()) {
            TOML features_tbl;
            if (auto existing = out["features"].as_table()) {
                features_tbl = *existing;
            }
            features_tbl.insert_or_assign("GPUDriven", gpudriven_feature.serialize());
            out.insert_or_assign("features", std::move(features_tbl));
        }
        return out;
    }

    bool is_initialized() const { return forward_feature.valid(); }
    auto get_color_format() const -> GPUTextureFormat { return cached_color_format; }
    auto get_depth_format() const -> GPUTextureFormat { return cached_depth_format; }

    void draw_inspector();

private:
    bool ensure_gpu_driven();

    GPUDevice                   device;
    Compiler                    compiler;
    ForwardSettings             settings;
    RendererStats               stats;
    GPUTextureFormat            cached_color_format      = GPUTextureFormat::RGBA8UNORM;
    GPUTextureFormat            cached_depth_format      = GPUTextureFormat::DEPTH32FLOAT;
    const SystemTextures*       cached_system_textures   = nullptr;
    const SystemSamplers*       cached_system_samplers   = nullptr;
    const MaterialTextureTable* cached_material_textures = nullptr;
    ShaderCache*                cached_shader_cache      = nullptr;
    FileLoader*                 cached_file_loader       = nullptr;

    // composed engine passes & core feature
    ForwardFeature              forward_feature;
    GPUDrivenFeature            gpudriven_feature;
    ShadowMapPass               shadow_pass;
    LightCullingPass            light_culling_pass;
    SkyPass                     skybox_pass;
    MotionVectorPass            motion_vector_pass;
    TAAPass                     taa_pass;
    TonemappingPass             tonemap_pass;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;
    RenderFeatureSet            features;
};

#endif // LYRA_MODULES_RENDERING_FORWARD_RENDERER_H
