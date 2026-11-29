#pragma once

#ifndef LYRA_MODULES_RENDERING_FORWARD_RENDERER_H
#define LYRA_MODULES_RENDERING_FORWARD_RENDERER_H

#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/Passes/Pass.h>
#include "ForwardSettings.h"

using namespace lyra;

/**
 * @brief Forward and Forward+ scene renderer composing modular engine passes.
 */
struct ForwardRenderer
{
    ForwardRenderer()  = default;
    ~ForwardRenderer() = default;

    auto init(
        GPUDevice        device,
        Compiler         compiler,
        GPUTextureFormat color_format = GPUTextureFormat::RGBA8UNORM,
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT) -> bool;
    auto shutdown() -> void;

    auto render(const RenderFrameContext& ctx) -> FrameGraphHandle<FrameGraphTexture>;
    auto resize(uint width, uint height) -> void;

    auto get_settings() -> ForwardSettings& { return settings; }
    auto get_settings() const -> const ForwardSettings& { return settings; }
    auto set_settings(const ForwardSettings& s) -> void { settings = s; }

    auto get_statistics(RendererStats& out) const -> void { out = stats; }

    auto set_config_toml(CString toml_str) -> bool
    {
        if (!toml_str) return false;
        try {
            auto parsed = toml::parse(toml_str);
            settings.from_toml(parsed);
            return true;
        } catch (...) {
            return false;
        }
    }

    auto is_initialized() const -> bool { return initialized; }
    auto get_color_format() const -> GPUTextureFormat { return cached_color_format; }
    auto get_depth_format() const -> GPUTextureFormat { return cached_depth_format; }

    auto draw_inspector() -> void;

private:
        GPUDevice        device;
        Compiler         compiler;
        ForwardSettings  settings;
        RendererStats    stats;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;

        // composed engine passes
        passes::ForwardPass         forward_pass;
        passes::DepthPrepass        depth_prepass;
        passes::ShadowMapPass       shadow_pass;
        passes::LightCullingPass    light_culling_pass;
        passes::SkyboxPass          skybox_pass;
        passes::TonemappingPass     tonemap_pass;
        Ref<GeometryBindGroupCache> geometry_bind_group_cache;

        bool initialized = false;
    };

#endif // LYRA_MODULES_RENDERING_FORWARD_RENDERER_H
