#pragma once

#ifndef LYRA_ENGINE_RENDERING_PIPELINE_H
#define LYRA_ENGINE_RENDERING_PIPELINE_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/Assets/Format/PipelineAsset.h>
#include <Lyra/Compiler/ShaderCache.h>

namespace lyra
{
    struct RenderPipelineBuilder;
    struct ComputePipelineBuilder;

    /**
     * @brief Synthesized layout reflection data derived directly from Slang metadata.
     */
    struct ReflectedPipelineLayout
    {
        GPUPipelineLayout                    layout;
        Vector<GPUBindGroupLayout>           bind_group_layouts;
        Vector<GPUBindGroupLayoutDescriptor> bind_group_descriptors;
        HashMap<String, uint>                bind_group_locations;
        uint                                 immediate_size = 0;

        GPUBindGroupLayout get_bind_group_layout(uint group) const
        {
            if (group < bind_group_layouts.size()) {
                return bind_group_layouts[group];
            }
            return GPUBindGroupLayout{};
        }

        Optional<uint> get_bind_group_location(StringView name) const
        {
            auto it = bind_group_locations.find(String(name));
            if (it != bind_group_locations.end()) {
                return it->second;
            }
            return std::nullopt;
        }

        bool valid() const { return layout.valid(); }

        void destroy()
        {
            if (layout.valid()) {
                layout.destroy();
                layout = {};
            }
            for (auto& bgl : bind_group_layouts) {
                if (bgl.valid()) {
                    bgl.destroy();
                }
            }
            bind_group_layouts.clear();
            bind_group_descriptors.clear();
            bind_group_locations.clear();
            immediate_size = 0;
        }

        void destroy(GPUDevice) { destroy(); }
    };

    /**
     * @brief Complete GPU render pipeline package containing the pipeline and its reflected layout hierarchy.
     */
    struct PipelineBundle
    {
        GPURenderPipeline       pipeline;
        ReflectedPipelineLayout layout;
        Vector<GPUShaderModule> shader_modules;

        bool valid() const { return pipeline.valid(); }
        operator GPURenderPipeline() const { return pipeline; }

        void destroy()
        {
            if (pipeline.valid()) {
                pipeline.destroy();
                pipeline = {};
            }
            for (auto& sm : shader_modules) {
                if (sm.valid()) {
                    sm.destroy();
                }
            }
            shader_modules.clear();
            layout.destroy();
        }

        void destroy(GPUDevice) { destroy(); }
    };

    /**
     * @brief Complete GPU compute pipeline package containing the compute pipeline and its reflected layout hierarchy.
     */
    struct ComputePipelineBundle
    {
        GPUComputePipeline      pipeline;
        ReflectedPipelineLayout layout;
        Vector<GPUShaderModule> shader_modules;

        bool valid() const { return pipeline.valid(); }

        operator GPUComputePipeline() const { return pipeline; }

        void destroy()
        {
            if (pipeline.valid()) {
                pipeline.destroy();
                pipeline = {};
            }
            for (auto& sm : shader_modules) {
                if (sm.valid()) {
                    sm.destroy();
                }
            }
            shader_modules.clear();
            layout.destroy();
        }

        void destroy(GPUDevice) { destroy(); }
    };

    /**
     * @brief Stateless reflection and shader synthesis helpers.
     */
    namespace PipelineReflection
    {
        auto reflect_layout(
            GPUDevice                       device,
            Compiler                        compiler,
            FileLoader*                     loader,
            const PipelineShaderDescriptor& shader_desc,
            View<ShaderEntryPoint>          extra_entries = {}) -> Result<ReflectedPipelineLayout>;

        auto reflect_render_layout(
            GPUDevice                       device,
            Compiler                        compiler,
            FileLoader*                     loader,
            const PipelineShaderDescriptor& shader_desc) -> Result<ReflectedPipelineLayout>;

        auto reflect_compute_layout(
            GPUDevice                       device,
            Compiler                        compiler,
            FileLoader*                     loader,
            const PipelineShaderDescriptor& shader_desc) -> Result<ReflectedPipelineLayout>;
    } // namespace PipelineReflection

    /**
     * @brief Fluent standalone builder for constructing GPURenderPipeline instances declaratively.
     */
    struct RenderPipelineBuilder
    {
    public:
        explicit RenderPipelineBuilder(GPUDevice device, Compiler compiler, FileLoader* loader = nullptr);

        auto from_asset(const PipelineAsset& asset) -> RenderPipelineBuilder&;
        auto from_asset(StringView virtual_path) -> RenderPipelineBuilder&;

        auto with_shader(const PipelineShaderDescriptor& shader) -> RenderPipelineBuilder&;
        auto with_shader_module(StringView module_path) -> RenderPipelineBuilder&;
        auto with_vertex_entry(StringView entry) -> RenderPipelineBuilder&;
        auto with_fragment_entry(StringView entry) -> RenderPipelineBuilder&;
        auto with_macro(StringView key, StringView value) -> RenderPipelineBuilder&;
        auto with_define(StringView key, StringView value) -> RenderPipelineBuilder&;
        auto with_defines(View<ShaderDefine> defines) -> RenderPipelineBuilder&;

        auto with_vertex_layouts(View<GPUVertexBufferLayout> layouts) -> RenderPipelineBuilder&;
        auto with_vertex_layout(const GPUVertexBufferLayout& layout) -> RenderPipelineBuilder&;

        auto with_primitive(const GPUPrimitiveState& primitive) -> RenderPipelineBuilder&;
        auto with_topology(GPUPrimitiveTopology topology) -> RenderPipelineBuilder&;
        auto with_cull_mode(GPUCullMode cull_mode) -> RenderPipelineBuilder&;
        auto with_front_face(GPUFrontFace front_face) -> RenderPipelineBuilder&;

        auto without_depth_stencil() -> RenderPipelineBuilder&;
        auto with_depth_stencil(const GPUDepthStencilState& ds) -> RenderPipelineBuilder&;
        auto with_depth_stencil(
            GPUTextureFormat   format        = GPUTextureFormat::DEPTH32FLOAT,
            bool               write_enabled = true,
            GPUCompareFunction compare       = GPUCompareFunction::GREATER_EQUAL) -> RenderPipelineBuilder&;

        auto with_multisample(const GPUMultisampleState& ms) -> RenderPipelineBuilder&;

        auto with_targets(View<GPUColorTargetState> targets) -> RenderPipelineBuilder&;
        auto with_target(const GPUColorTargetState& target) -> RenderPipelineBuilder&;
        auto with_target(
            GPUTextureFormat   format,
            BlendPreset        blend      = BlendPreset::NONE,
            GPUColorWriteFlags write_mask = GPUColorWrite::ALL) -> RenderPipelineBuilder&;

        auto with_label(CString label) -> RenderPipelineBuilder&;
        auto with_shader_cache(ShaderCache* cache) -> RenderPipelineBuilder&;

        /**
         * @brief Builds pipeline and reflected layout into a self-contained PipelineBundle.
         * Logs errors directly via spdlog on failure and returns an invalid bundle.
         */
        auto build() -> PipelineBundle;

    private:
        GPUDevice                     device;
        Compiler                      compiler;
        FileLoader*                   loader       = nullptr;
        ShaderCache*                  shader_cache = nullptr;
        PipelineAsset                 asset;
        Vector<GPUVertexBufferLayout> vertex_layouts;
        CString                       label          = nullptr;
        bool                          custom_targets = false;
        Optional<String>              error_message;
    };

    /**
     * @brief Fluent standalone builder for constructing GPUComputePipeline instances declaratively.
     */
    struct ComputePipelineBuilder
    {
    public:
        explicit ComputePipelineBuilder(GPUDevice device, Compiler compiler, FileLoader* loader = nullptr);

        auto from_asset(const PipelineAsset& asset) -> ComputePipelineBuilder&;
        auto from_asset(StringView virtual_path) -> ComputePipelineBuilder&;

        auto with_shader(const PipelineShaderDescriptor& shader) -> ComputePipelineBuilder&;
        auto with_shader_module(StringView module_path) -> ComputePipelineBuilder&;
        auto with_compute_entry(StringView entry) -> ComputePipelineBuilder&;
        auto with_macro(StringView key, StringView value) -> ComputePipelineBuilder&;
        auto with_define(StringView key, StringView value) -> ComputePipelineBuilder&;
        auto with_defines(View<ShaderDefine> defines) -> ComputePipelineBuilder&;

        auto with_label(CString label) -> ComputePipelineBuilder&;
        auto with_shader_cache(ShaderCache* cache) -> ComputePipelineBuilder&;

        /**
         * @brief Builds compute pipeline and reflected layout into a ComputePipelineBundle.
         * Logs errors directly via spdlog on failure and returns an invalid bundle.
         */
        auto build() -> ComputePipelineBundle;

    private:
        GPUDevice        device;
        Compiler         compiler;
        FileLoader*      loader       = nullptr;
        ShaderCache*     shader_cache = nullptr;
        PipelineAsset    asset;
        CString          label = nullptr;
        Optional<String> error_message;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PIPELINE_H
