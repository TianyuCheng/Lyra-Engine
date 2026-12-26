#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_LIGHT_CULLING_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_LIGHT_CULLING_PASS_H

#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Froxel.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/SceneLighting.h>

namespace lyra
{
    /**
     * @brief Index-list storage strategy for clustered light culling.
     */
    enum struct LightCullingAllocationMode : uint
    {
        FIXED   = 0, ///< Reserves `max_lights_per_cluster` slots per cluster (legacy fixed grid).
        COMPACT = 1, ///< Two-pass compacted global index list sized from expected occupancy.
    };

    /**
     * @brief Configuration for clustered light culling grid dimensions and memory allocation.
     */
    struct LightCullingConfig
    {
        FroxelGridConfig           froxel                         = {};
        LightCullingAllocationMode allocation_mode                = LightCullingAllocationMode::COMPACT;
        uint                       max_lights_per_cluster         = 64;                 ///< Per-cluster cap used in FIXED mode.
        uint                       compact_avg_lights_per_cluster = 8;                  ///< Target average occupancy used to size COMPACT mode.
        uint                       compact_min_index_capacity     = 2u * 1024u * 1024u; ///< Floor for COMPACT list (clamped to worst-case total_clusters * local_lights).
        uint                       compact_max_index_capacity     = 8u * 1024u * 1024u; ///< Hard upper cap for COMPACT list (32 MiB default).
        uint                       explicit_index_capacity        = 0;                  ///< When non-zero, overrides computed COMPACT list capacity (in indices).
    };

    /**
     * @brief GPU telemetry counters emitted by `LightCullingPass` matching `LightCullingStats` in `LightCulling.slang`.
     * Total size: 32 bytes, 16-byte aligned.
     */
    struct alignas(16) LightCullingStats
    {
        uint allocated_indices      = 0; ///< Global atomic cursor advanced during COMPACT allocation.
        uint total_light_refs       = 0; ///< Exact total cluster-light intersections across all clusters (before capping).
        uint written_light_refs     = 0; ///< Light index entries actually written into `light_index_list`.
        uint overflow_clusters      = 0; ///< Number of clusters that dropped one or more intersecting lights.
        uint dropped_light_refs     = 0; ///< Total light references dropped due to per-cluster or global capacity.
        uint max_lights_per_cluster = 0; ///< Peak true intersecting local lights in any single cluster.
        uint non_empty_clusters     = 0; ///< Number of clusters intersecting at least one local light.
        uint capacity_indices       = 0; ///< Allocated capacity of `light_index_list` in `uint` entries.

        /// Returns true if any cluster dropped one or more lights.
        bool has_overflow() const
        {
            return overflow_clusters > 0u || dropped_light_refs > 0u;
        }

        /// Returns fraction of allocated index list entries actually used.
        double occupancy_ratio() const
        {
            return capacity_indices > 0u ? static_cast<double>(written_light_refs) / static_cast<double>(capacity_indices) : 0.0;
        }

        /// Returns average intersecting local lights per cluster across the entire froxel grid.
        double average_lights_per_cluster(uint total_clusters) const
        {
            return total_clusters > 0u ? static_cast<double>(total_light_refs) / static_cast<double>(total_clusters) : 0.0;
        }

        /// Returns average intersecting local lights across non-empty clusters only.
        double average_lights_per_non_empty_cluster() const
        {
            return non_empty_clusters > 0u ? static_cast<double>(total_light_refs) / static_cast<double>(non_empty_clusters) : 0.0;
        }
    };

    static_assert(sizeof(LightCullingStats) == 32, "LightCullingStats must be 32 bytes");
    static_assert(alignof(LightCullingStats) == 16, "LightCullingStats must be 16-byte aligned");

    /**
     * @brief Outputs of the clustered light culling pass for Forward+ and Deferred Shading.
     */
    struct LightCullingData
    {
        FrameGraphHandle<FrameGraphBuffer> cluster_grid_buffer;
        FrameGraphHandle<FrameGraphBuffer> light_index_list;
        FrameGraphHandle<FrameGraphBuffer> stats_buffer;
        FroxelGridDesc                     froxel{};
        uint                               cluster_grid_x      = 0;
        uint                               cluster_grid_y      = 0;
        uint                               cluster_grid_z      = 24;
        uint                               index_list_capacity = 0;
        LightCullingAllocationMode         allocation_mode     = LightCullingAllocationMode::COMPACT;
    };

    /**
     * @brief Light culling pass divides camera view frustum into a 3D froxel grid
     * and assigns analytical local lights (point, spot) to each cluster via compute shaders.
     */
    struct LightCullingPass
    {
    public:
        static constexpr uint DEFAULT_MAX_LIGHTS_PER_CLUSTER = 64;

        LightCullingPass()          = default;
        virtual ~LightCullingPass() = default;

        LightCullingPass(const LightCullingPass&)            = delete;
        LightCullingPass& operator=(const LightCullingPass&) = delete;

        LightCullingPass(LightCullingPass&&) noexcept            = default;
        LightCullingPass& operator=(LightCullingPass&&) noexcept = default;

        bool init(const RenderInitContext& ctx);
        void destroy();

        bool valid() const
        {
            const bool base_ok = count_pipeline.valid() && write_pipeline.valid() && clear_pipeline.valid();
            return use_cpu_finalize ? (base_ok && finalize_pipeline.valid()) : base_ok;
        }

        auto get_lights_slice() const -> GPUBufferSlice { return lights_slice; }

        /**
         * @brief Computes the index list capacity (in `uint` entries) for the given grid, local light count, and config.
         */
        static uint compute_index_list_capacity(
            uint                      total_clusters,
            uint                      local_light_count,
            const LightCullingConfig& config = {})
        {
            if (total_clusters == 0u) {
                return 1u;
            }

            if (config.allocation_mode == LightCullingAllocationMode::FIXED) {
                const uint  per_cluster = std::max(1u, config.max_lights_per_cluster);
                const ulong total       = static_cast<ulong>(total_clusters) * static_cast<ulong>(per_cluster);
                return static_cast<uint>(std::min<ulong>(total, 0x3FFFFFFFu));
            }

            if (config.explicit_index_capacity > 0u) {
                return config.explicit_index_capacity;
            }

            if (local_light_count == 0u) {
                return 1u;
            }

            const ulong worst_case = static_cast<ulong>(total_clusters) * static_cast<ulong>(local_light_count);
            const ulong avg_budget = static_cast<ulong>(total_clusters) * static_cast<ulong>(std::max(1u, config.compact_avg_lights_per_cluster));
            const ulong max_cap    = std::max<ulong>(1u, config.compact_max_index_capacity);
            const ulong min_cap    = std::min<ulong>(std::max<ulong>(1u, config.compact_min_index_capacity), max_cap);
            const ulong target     = std::clamp(avg_budget, min_cap, max_cap);
            return static_cast<uint>(std::max<ulong>(1u, std::min<ulong>(worst_case, target)));
        }

        /**
         * @brief Records clustered light culling into the frame graph with full allocation & froxel config.
         */
        auto add(
            FrameGraphBuilder&        builder,
            const RenderView&         view,
            const RenderScene&        scene,
            GPUBufferSlice            in_lights_slice = {},
            const LightCullingConfig& config          = {}) -> LightCullingData;

        /**
         * @brief Convenience overload accepting a `FroxelGridConfig` with default compact allocation settings.
         */
        auto add(
            FrameGraphBuilder&      builder,
            const RenderView&       view,
            const RenderScene&      scene,
            GPUBufferSlice          in_lights_slice,
            const FroxelGridConfig& froxel_config) -> LightCullingData;

    private:
        /**
         * @brief Uniform buffer layout matching `LightCullingParams` in `sys://Shaders/Forward/LightCulling.slang`.
         * Total size: 192 bytes, 16-byte aligned.
         */
        struct alignas(16) LightCullingUniforms
        {
            Matrix4x4          view_matrix;
            Matrix4x4          inv_proj_matrix;
            FroxelGridUniforms froxel;
            uint               num_lights             = 0;
            uint               max_lights_per_cluster = DEFAULT_MAX_LIGHTS_PER_CLUSTER;
            uint               max_index_count        = 0;
            uint               allocation_mode        = static_cast<uint>(LightCullingAllocationMode::COMPACT);
        };

        static_assert(sizeof(LightCullingUniforms) == 192, "LightCullingUniforms must be 192 bytes");
        static_assert(alignof(LightCullingUniforms) == 16, "LightCullingUniforms must be 16-byte aligned");

        GPUDevice             device;
        ComputePipelineBundle clear_pipeline;
        ComputePipelineBundle count_pipeline;
        ComputePipelineBundle finalize_pipeline;
        ComputePipelineBundle write_pipeline;
        bool                  use_cpu_finalize = false;
        GPUBufferSlice        lights_slice{};
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_LIGHT_CULLING_PASS_H
