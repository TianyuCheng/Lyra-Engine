#include <Lyra/Utilities/Collections.h>

#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Graphics/RHIUtils.h>

#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/GeometryBufferPool.h>
#include <Lyra/Rendering/GeometryBufferPoolImpl.h>

using namespace lyra;

GeometryBufferPool::GeometryBufferPool(ResourceRetire& resource_retire, GPUSize64 slab_size)
    : impl(std::make_unique<Impl>(resource_retire, slab_size))
{
}

GeometryBufferPool::~GeometryBufferPool() = default;

GeometryBufferPool::GeometryBufferPool(GeometryBufferPool&&) noexcept = default;

BufferSlice GeometryBufferPool::allocate(GPUSize64 size, GPUSize64 alignment)
{
    return impl->allocate(size, alignment);
}

void GeometryBufferPool::free(const BufferSlice& slice)
{
    impl->free(slice);
}

void GeometryBufferPool::clear()
{
    if (impl) {
        impl->clear();
    }
}

GPUSize64 GeometryBufferPool::get_total_allocated() const
{
    return impl->total_capacity;
}

GPUSize64 GeometryBufferPool::get_used_bytes() const
{
    return impl->used_bytes;
}

usize GeometryBufferPool::get_slab_count() const
{
    return impl->slabs.size();
}
