#pragma once

#ifndef LYRA_PRIVATE_RENDERING_GEOMETRY_CACHE_IMPL_H
#define LYRA_PRIVATE_RENDERING_GEOMETRY_CACHE_IMPL_H

#include <Lyra/Rendering/GeometryCache.h>

namespace lyra
{
    struct GeometryCache::Impl
    {
        struct PendingLodUpload
        {
            uint lod_index      = 0;
            bool staged_indexed = false;
            bool staged_meshlet = false;
        };

        struct PendingEntryUpload
        {
            MeshGeometryEntry*       entry = nullptr;
            GeometryForms            attempted_forms{};
            Vector<PendingLodUpload> lod_uploads;
        };

        Impl(ResourceRetire& resource_retire, GPUSize64 slab_size)
            : retire(resource_retire), buffer_pool(resource_retire, slab_size)
        {
        }

        ~Impl()
        {
            clear();
        }

        auto  acquire(const MeshAssetHandle& handle, const MeshAsset& asset, GeometryForms forms) -> const MeshGeometryEntry*;
        bool  acquire_meshlet(const MeshAssetHandle& handle, const MeshAsset& asset);
        bool  acquire_ray_tracing(const MeshAssetHandle& handle, const MeshAsset& asset);
        void  release(const MeshAssetHandle& handle);
        auto  get(const MeshAssetHandle& handle) const -> const MeshGeometryEntry*;
        auto  acquire_gaussian_splat(const GaussianSplatAssetHandle& handle, const GaussianSplatAsset& asset) -> const GaussianSplatEntry*;
        auto  get_gaussian_splat(const GaussianSplatAssetHandle& handle) const -> const GaussianSplatEntry*;
        bool  invalidate(const MeshAssetHandle& handle);
        bool  invalidate(const GaussianSplatAssetHandle& handle);
        bool  contains(const MeshAssetHandle& handle) const;
        void  tick(uint current_frame_idx);
        void  clear();
        usize total_references() const;

        void begin_upload_batch();
        bool end_upload_batch();
        bool flush_uploads();

        void upload_forms(MeshGeometryEntry& entry, const MeshAsset& asset, GeometryForms requested);
        bool upload_indexed_lod(GeometryLOD& gpu_lod, const MeshLOD& lod, Vector<GeometryCopy>& copy_ops, Vector<ubyte>& cpu_staging);
        bool upload_meshlet_lod(GeometryLOD& gpu_lod, const MeshLOD& lod, Vector<GeometryCopy>& copy_ops, Vector<ubyte>& cpu_staging);
        bool upload_ray_tracing_lod(GeometryLOD& gpu_lod, const MeshLOD& lod);
        void rollback_pending_uploads();
        void free_indexed_lod(GeometryLOD& lod);
        void free_meshlet_lod(GeometryLOD& lod);
        void free_entry_geometry(MeshGeometryEntry& entry);

        ResourceRetire&                                       retire;
        GeometryBufferPool                                    buffer_pool;
        HashMap<MeshAssetHandle, Own<MeshGeometryEntry>>      active_cache;
        HashMap<MeshAssetHandle, Own<MeshGeometryEntry>>      standby_cache;
        HashMap<GaussianSplatAssetHandle, GaussianSplatEntry> gaussian_splat_cache;
        Vector<GeometryCopy>                                  pending_copy_ops;
        Vector<ubyte>                                         pending_cpu_staging;
        Vector<PendingEntryUpload>                            pending_entries;
        uint                                                  upload_batch_depth = 0;
        GeometryUploadStats                                   upload_stats       = {};
        usize                                                 vram_budget        = GeometryCache::DEFAULT_VRAM_BUDGET;
        uint                                                  standby_ttl_frames = GeometryCache::DEFAULT_STANDBY_TTL;
        uint                                                  current_frame      = 0;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_RENDERING_GEOMETRY_CACHE_IMPL_H
