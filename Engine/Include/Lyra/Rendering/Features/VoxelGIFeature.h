#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_VOXEL_GI_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_VOXEL_GI_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/VoxelGIPass.h>

namespace lyra
{
    /**
     * @brief Pluggable cascaded Voxel GI (clipmap + cone tracing) feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space (prior to volumetrics and clouds)
     * and composites indirect diffuse/specular irradiance onto SceneTargets::color.
     */
    struct VoxelGIFeature : public RenderFeature
    {
        VoxelGIFeature()           = default;
        ~VoxelGIFeature() override = default;

        auto get_name() const -> StringView override { return "VoxelGI"; }
        auto priority(RenderEvent event) const -> int override { return -30; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) -> bool override;
        auto shutdown() -> void override;
        auto resize(uint width, uint height) -> void override;

        auto inspect() -> void override;
        auto configure(const TOML& config) -> bool override;
        auto serialize() const -> TOML override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OPAQUE_POST.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        VoxelGIPassParams settings;

    private:
        VoxelGIPass      pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        bool             initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_VOXEL_GI_FEATURE_H
