#include <Lyra/Geometry.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Rendering/GeometryCacheImpl.h>

using namespace lyra;

GeometryCache::GeometryCache(ResourceRetire& resource_retire, GPUSize64 slab_size)
    : impl(std::make_unique<Impl>(resource_retire, slab_size))
{
}

GeometryCache::~GeometryCache() = default;

GeometryCache::GeometryCache(GeometryCache&&) noexcept = default;

const MeshGeometryEntry* GeometryCache::acquire(const MeshAssetHandle& handle, const MeshAsset& asset, GeometryForms forms)
{
    return impl->acquire(handle, asset, forms);
}

bool GeometryCache::acquire_meshlet(const MeshAssetHandle& handle, const MeshAsset& asset)
{
    return impl->acquire_meshlet(handle, asset);
}

bool GeometryCache::acquire_ray_tracing(const MeshAssetHandle& handle, const MeshAsset& asset)
{
    return impl->acquire_ray_tracing(handle, asset);
}

void GeometryCache::release(const MeshAssetHandle& handle)
{
    impl->release(handle);
}

const MeshGeometryEntry* GeometryCache::get(const MeshAssetHandle& handle) const
{
    return impl->get(handle);
}

const GaussianSplatEntry* GeometryCache::acquire_gaussian_splat(const GaussianSplatAssetHandle& handle, const GaussianSplatAsset& asset)
{
    return impl->acquire_gaussian_splat(handle, asset);
}

const GaussianSplatEntry* GeometryCache::get_gaussian_splat(const GaussianSplatAssetHandle& handle) const
{
    return impl->get_gaussian_splat(handle);
}

bool GeometryCache::invalidate(const MeshAssetHandle& handle)
{
    return impl->invalidate(handle);
}

bool GeometryCache::invalidate(const GaussianSplatAssetHandle& handle)
{
    return impl->invalidate(handle);
}

bool GeometryCache::contains(const MeshAssetHandle& handle) const
{
    return impl->contains(handle);
}

void GeometryCache::tick(uint current_frame_idx)
{
    impl->tick(current_frame_idx);
}

void GeometryCache::set_vram_budget(usize bytes)
{
    impl->vram_budget = bytes;
}

void GeometryCache::set_standby_ttl_frames(uint frames)
{
    impl->standby_ttl_frames = frames;
}

void GeometryCache::clear()
{
    if (impl) {
        impl->clear();
    }
}

usize GeometryCache::active_count() const
{
    return impl->active_cache.size();
}

usize GeometryCache::standby_count() const
{
    return impl->standby_cache.size();
}

usize GeometryCache::total_references() const
{
    return impl->total_references();
}

GPUSize64 GeometryCache::get_vram_allocated() const
{
    return impl->buffer_pool.get_total_allocated();
}

GPUSize64 GeometryCache::get_vram_used() const
{
    return impl->buffer_pool.get_used_bytes();
}

GeometryBufferPool& GeometryCache::get_buffer_pool()
{
    return impl->buffer_pool;
}

const GeometryBufferPool& GeometryCache::get_buffer_pool() const
{
    return impl->buffer_pool;
}

void GeometryCache::begin_upload_batch()
{
    impl->begin_upload_batch();
}

bool GeometryCache::end_upload_batch()
{
    return impl->end_upload_batch();
}

bool GeometryCache::flush_uploads()
{
    return impl->flush_uploads();
}

bool GeometryCache::has_pending_uploads() const
{
    return !impl->pending_entries.empty() || !impl->pending_copy_ops.empty();
}

const GeometryUploadStats& GeometryCache::get_upload_stats() const
{
    return impl->upload_stats;
}

void GeometryCache::reset_upload_stats()
{
    impl->upload_stats = {};
}
