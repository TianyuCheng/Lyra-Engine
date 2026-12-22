#pragma once

#ifndef LYRA_PRIVATE_RENDERING_GEOMETRY_CACHE_IMPL_H
#define LYRA_PRIVATE_RENDERING_GEOMETRY_CACHE_IMPL_H

#include <Lyra/Rendering/GeometryCache.h>

namespace lyra
{
    struct GeometryCache::Impl
    {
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
        bool  contains(const MeshAssetHandle& handle) const;
        void  tick(uint current_frame_idx);
        void  clear();
        usize total_references() const;

        void upload_forms(MeshGeometryEntry& entry, const MeshAsset& asset, GeometryForms requested);
        void upload_indexed_lod(GeometryLOD& gpu_lod, const MeshLOD& lod, Vector<GeometryCopy>& copy_ops, Vector<ubyte>& cpu_staging);
        void upload_meshlet_lod(GeometryLOD& gpu_lod, const MeshLOD& lod, Vector<GeometryCopy>& copy_ops, Vector<ubyte>& cpu_staging);
        void upload_ray_tracing_lod(GeometryLOD& gpu_lod, const MeshLOD& lod);
        void free_entry_geometry(MeshGeometryEntry& entry);

        ResourceRetire&                                       retire;
        GeometryBufferPool                                    buffer_pool;
        HashMap<MeshAssetHandle, Own<MeshGeometryEntry>>      active_cache;
        HashMap<MeshAssetHandle, Own<MeshGeometryEntry>>      standby_cache;
        HashMap<GaussianSplatAssetHandle, GaussianSplatEntry> gaussian_splat_cache;
        usize                                                 vram_budget        = GeometryCache::DEFAULT_VRAM_BUDGET;
        uint                                                  standby_ttl_frames = GeometryCache::DEFAULT_STANDBY_TTL;
        uint                                                  current_frame      = 0;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_RENDERING_GEOMETRY_CACHE_IMPL_H
