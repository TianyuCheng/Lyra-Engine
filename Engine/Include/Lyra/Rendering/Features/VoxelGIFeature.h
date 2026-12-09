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

        StringView get_name() const override { return "VoxelGI"; }
        int priority(RenderEvent event) const override { return -30; }

        void bind(RenderFeatureSet& features) override;
        bool init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) override;
        void shutdown() override;
        void resize(uint width, uint height) override;

        void inspect() override;
        bool configure(const TOML& config) override;
        auto serialize() const -> TOML override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OPAQUE_POST.
         */
        void execute(const RenderFrameContext& ctx);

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
