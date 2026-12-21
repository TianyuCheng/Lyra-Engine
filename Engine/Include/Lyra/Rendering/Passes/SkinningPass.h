#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_SKINNINGPASS_H
#define LYRA_ENGINE_RENDERING_PASSES_SKINNINGPASS_H

#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Components/SkinnedMesh.h>

#include <Lyra/Rendering/Geometry.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameArena.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/ResourceRetire.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Per-instance GPU compute skinning dispatch payload.
     */
    struct SkinningJob
    {
        uint              entity_id         = 0;
        IndexedGeometry   source_geometry   = {};
        IndexedGeometry   deformed_geometry = {};
        Vector<Matrix4x4> bone_matrices;
        SkinningMode      mode               = SkinningMode::LBS;
        uint              tangent_components = 4;
        bool              needs_static_copy  = false;
    };

    /**
     * @brief initialization descriptor for SkinningPass.
     */
    struct SkinningPassDesc
    {
        ResourceRetire* retire = nullptr;
    };

    /**
     * @brief Compute pass that pre-skins skeletal meshes into per-instance deformed vertex buffers.
     *
     * Downstream renderers (Forward, Deferred, GPUDriven, PathTracer) consume the deformed
     * IndexedGeometry identically to static geometry without any vertex shader changes.
     */
    struct SkinningPass
    {
    public:
        bool init(const RenderInitContext& ctx, const SkinningPassDesc& desc = {});
        void destroy();

        /**
         * @brief Acquire or allocate a per-entity deformed geometry slice matching the source layout.
         */
        IndexedGeometry acquire_deformed_geometry(
            uint                   entity_id,
            const IndexedGeometry& src,
            bool&                  out_needs_static_copy);

        /**
         * @brief Upload bone palettes and dispatch compute skinning for all jobs.
         */
        void execute(GPUCommandBuffer& cmd, View<SkinningJob> jobs, FrameArena& arena);

        /**
         * @brief Retire deformed buffers for entities no longer active in the scene.
         */
        void prune_unused(const HashSet<uint>& active_entities);

        bool is_initialized() const { return pipeline_lbs.valid() && pipeline_dqs.valid(); }

    private:
        struct DeformedEntry
        {
            GPUBuffer vertex_buffer;
            GPUSize64 vertex_size = 0;
        };

        GPUDevice                    device;
        ResourceRetire*              retire = nullptr;
        ComputePipelineBundle        pipeline_lbs;
        ComputePipelineBundle        pipeline_dqs;
        HashMap<uint, DeformedEntry> entries;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_SKINNINGPASS_H
