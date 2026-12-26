#pragma once

#ifndef LYRA_ENGINE_RENDERING_GEOMETRY_BUFFER_POOL_H
#define LYRA_ENGINE_RENDERING_GEOMETRY_BUFFER_POOL_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Rendering/Geometry.h>

namespace lyra
{
    struct ResourceRetire;

    /**
     * @brief Manages large pooled GPU buffer slabs and sub-allocates aligned BufferSlice ranges.
     */
    struct GeometryBufferPool
    {
    public:
        static constexpr GPUSize64 DEFAULT_SLAB_SIZE = 32 * 1024 * 1024; // 32 MB

        explicit GeometryBufferPool(ResourceRetire& resource_retire, GPUSize64 slab_size = DEFAULT_SLAB_SIZE);
        virtual ~GeometryBufferPool();

        GeometryBufferPool(const GeometryBufferPool&)            = delete;
        GeometryBufferPool& operator=(const GeometryBufferPool&) = delete;

        GeometryBufferPool(GeometryBufferPool&&) noexcept;
        GeometryBufferPool& operator=(GeometryBufferPool&&) = delete;

        /**
         * @brief Sub-allocate a range from pooled slabs with specified alignment.
         */
        auto allocate(GPUSize64 size, GPUSize64 alignment = 16) -> BufferSlice;

        /**
         * @brief Sub-allocate contiguous element storage with matching struct alignment.
         */
        template <typename T>
        BufferSlice allocate_typed(usize count = 1)
        {
            return allocate(static_cast<GPUSize64>(sizeof(T) * count), static_cast<GPUSize64>(alignof(T)));
        }

        /**
         * @brief Release a sub-allocated slice back to the pool free list.
         */
        void free(const BufferSlice& slice);

        /**
         * @brief Immediately destroy or retire all slabs and reset allocations.
         */
        void clear();

        /**
         * @brief Total memory allocated across all GPU buffer slabs in bytes.
         */
        auto get_total_allocated() const -> GPUSize64;

        /**
         * @brief Total active bytes sub-allocated across all slices.
         */
        auto get_used_bytes() const -> GPUSize64;

        /**
         * @brief Number of active buffer slabs.
         */
        usize get_slab_count() const;

    private:
        struct Impl;
        Own<Impl> impl;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_GEOMETRY_BUFFER_POOL_H
