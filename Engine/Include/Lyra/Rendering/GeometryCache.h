#pragma once

#ifndef LYRA_ENGINE_RENDERING_GEOMETRY_CACHE_H
#define LYRA_ENGINE_RENDERING_GEOMETRY_CACHE_H

#include <Lyra/Assets/Format/GaussianSplatAsset.h>

#include <Lyra/Rendering/Geometry.h>
#include <Lyra/Rendering/GaussianSplat.h>
#include <Lyra/Rendering/GeometryBufferPool.h>

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct ResourceRetire;

    /**
     * @brief Staging copy descriptor for geometry uploads.
     */
    struct GeometryCopy
    {
        GPUBufferHandle dst_buffer;
        GPUSize64       src_offset = 0;
        GPUSize64       dst_offset = 0;
        GPUSize64       size       = 0;
    };

    /**
     * @brief Cached GPU buffers and metadata for an uploaded GaussianSplatAsset.
     */
    struct GaussianSplatEntry
    {
        GaussianSplatGeometry geometry;
        Bounds3D              bounds = {};
        GPUBuffer             splat_buffer;
        GPUBuffer             sh_rest_buffer;
    };

    /**
     * @brief GeometryCache manages GPU memory residency, sub-allocation, multi-presentation,
     * and two-tier LRU caching for MeshAssets and GaussianSplatAssets.
     */
    struct GeometryCache
    {
    public:
        static constexpr usize DEFAULT_VRAM_BUDGET = 512 * 1024 * 1024; // 512 MB
        static constexpr uint  DEFAULT_STANDBY_TTL = 300;               // 300 frames (~5s at 60fps)

        explicit GeometryCache(ResourceRetire& resource_retire, GPUSize64 slab_size = GeometryBufferPool::DEFAULT_SLAB_SIZE);
        virtual ~GeometryCache();

        GeometryCache(const GeometryCache&)            = delete;
        GeometryCache& operator=(const GeometryCache&) = delete;

        GeometryCache(GeometryCache&&) noexcept;
        GeometryCache& operator=(GeometryCache&&) = delete;

        /**
         * @brief Acquire or upload GPU representations for a MeshAsset.
         * Increments the reference count if already uploaded.
         */
        auto acquire(
            const MeshAssetHandle& handle,
            const MeshAsset&       asset,
            GeometryForms          forms = GeometryForm::INDEXED)
            -> const MeshGeometryEntry*;

        /**
         * @brief On-demand acquisition of meshlet presentation for an asset.
         */
        bool acquire_meshlet(const MeshAssetHandle& handle, const MeshAsset& asset);

        /**
         * @brief On-demand acquisition/build of BLAS for ray tracing.
         */
        bool acquire_ray_tracing(const MeshAssetHandle& handle, const MeshAsset& asset);

        /**
         * @brief Release a reference. When ref_count drops to 0, moves entry to standby LRU cache.
         */
        void release(const MeshAssetHandle& handle);

        /**
         * @brief Fast lookup of an already resident mesh without modifying reference count.
         */
        auto get(const MeshAssetHandle& handle) const -> const MeshGeometryEntry*;

        /**
         * @brief Acquire or upload GPU buffers for a GaussianSplatAsset.
         */
        auto acquire_gaussian_splat(
            const GaussianSplatAssetHandle& handle,
            const GaussianSplatAsset&       asset)
            -> const GaussianSplatEntry*;

        /**
         * @brief Fast lookup of an already resident GaussianSplatAsset.
         */
        auto get_gaussian_splat(const GaussianSplatAssetHandle& handle) const -> const GaussianSplatEntry*;

        /**
         * @brief Check if a mesh is currently GPU resident (active or standby).
         */
        bool contains(const MeshAssetHandle& handle) const;

        /**
         * @brief Periodic frame tick for standby LRU eviction and memory budget maintenance.
         */
        void tick(uint current_frame = 0);

        /**
         * @brief Set maximum VRAM budget for pooled geometry in bytes.
         */
        void set_vram_budget(usize bytes);

        /**
         * @brief Set time-to-live for standby meshes in frames.
         */
        void set_standby_ttl_frames(uint frames);

        /**
         * @brief Immediately drain and clear all active and standby cached GPU meshes.
         */
        void clear();

        /**
         * @brief Number of active cached meshes (ref_count > 0).
         */
        usize active_count() const;

        /**
         * @brief Number of standby cached meshes (ref_count == 0).
         */
        usize standby_count() const;

        /**
         * @brief Total count of active references across all cached meshes.
         */
        usize total_references() const;

        /**
         * @brief Total allocated VRAM capacity across buffer slabs in bytes.
         */
        auto get_vram_allocated() const -> GPUSize64;

        /**
         * @brief Active sub-allocated geometry bytes.
         */
        auto get_vram_used() const -> GPUSize64;

        /**
         * @brief Direct access to underlying GeometryBufferPool.
         */
        auto get_buffer_pool() -> GeometryBufferPool&;
        auto get_buffer_pool() const -> const GeometryBufferPool&;

    private:
        struct Impl;
        Own<Impl> impl;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_GEOMETRY_CACHE_H
