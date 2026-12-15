#pragma once

#ifndef LYRA_PRIVATE_RENDERING_GEOMETRY_BUFFER_POOL_IMPL_H
#define LYRA_PRIVATE_RENDERING_GEOMETRY_BUFFER_POOL_IMPL_H

#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/GeometryBufferPool.h>

namespace lyra
{
    struct GeometryBufferPool::Impl
    {
        struct FreeBlock
        {
            GPUSize64 offset = 0;
            GPUSize64 size   = 0;
        };

        struct Slab
        {
            uint              id = 0;
            GPUBuffer         buffer;
            GPUSize64         capacity        = 0;
            GPUSize64         allocated_bytes = 0;
            Vector<FreeBlock> free_blocks;
            bool              is_dedicated = false;
        };

        Impl(ResourceRetire& in_retire, GPUSize64 slab_size)
            : resource_retire(in_retire), default_slab_size(slab_size)
        {
        }

        ~Impl()
        {
            clear();
        }

        auto allocate(GPUSize64 size, GPUSize64 alignment) -> BufferSlice;
        void free(const BufferSlice& slice);
        void clear();
        auto create_slab(GPUSize64 capacity, bool dedicated = false) -> Slab&;
        void destroy_buffer(GPUBuffer& buffer);
        auto try_allocate_from_slab(Slab& slab, GPUSize64 size, GPUSize64 alignment) -> Optional<BufferSlice>;
        void coalesce_free_blocks(Slab& slab);

        ResourceRetire& resource_retire;
        GPUSize64       default_slab_size;
        GPUSize64       total_capacity = 0;
        GPUSize64       used_bytes     = 0;
        uint            next_slab_id   = 1;
        Vector<Slab>    slabs;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_RENDERING_GEOMETRY_BUFFER_POOL_IMPL_H
