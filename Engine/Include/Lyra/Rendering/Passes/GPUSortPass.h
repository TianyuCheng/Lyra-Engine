#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_GPUSORTPASS_H
#define LYRA_ENGINE_RENDERING_PASSES_GPUSORTPASS_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Rendering/FrameArena.h>

namespace lyra
{
    /**
     * @brief Reusable GPU exclusive prefix sum (Blelloch scan) over uint32 buffers.
     *
     * Supports arbitrary element counts up to 16M (256^3) using internal auto-growing
     * block-sum scratch buffers.
     */
    struct PrefixSumPass
    {
    public:
        PrefixSumPass()  = default;
        ~PrefixSumPass() = default;

        PrefixSumPass(const PrefixSumPass&)            = delete;
        PrefixSumPass& operator=(const PrefixSumPass&) = delete;

        PrefixSumPass(PrefixSumPass&&) noexcept            = default;
        PrefixSumPass& operator=(PrefixSumPass&&) noexcept = default;

        auto init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) -> bool;
        auto destroy() -> void;

        bool valid() const { return scan_local_pipeline.valid() && scan_add_pipeline.valid(); }

        /**
         * @brief Ensure internal scratch buffers can accommodate at least `max_count` elements.
         */
        auto ensure_capacity(uint max_count) -> void;

        /**
         * @brief Compute exclusive prefix sum of `count` uint32 elements from `src` into `dst`.
         *
         * `src` and `dst` may be distinct buffers; `dst` must be writable as STORAGE.
         */
        auto execute(
            GPUCommandBuffer cmd,
            FrameArena&      arena,
            GPUBufferHandle  src,
            GPUBufferHandle  dst,
            uint             count) -> void;

    private:
        auto scan_recursive(
            GPUCommandBuffer cmd,
            FrameArena&      arena,
            GPUBufferHandle  src,
            GPUBufferHandle  dst,
            uint             count,
            uint             level) -> void;

        GPUDevice             device;
        ComputePipelineBundle scan_local_pipeline;
        ComputePipelineBundle scan_add_pipeline;
        GPUBuffer             block_sums_l1;
        GPUBuffer             block_sums_l2;
        GPUBuffer             block_sums_l3;
        GPUBuffer             scanned_l1;
        GPUBuffer             scanned_l2;
        uint                  capacity_l1 = 0;
        uint                  capacity_l2 = 0;
    };

    /**
     * @brief In-place GPU key-value Bitonic Merge Sort over uint32 buffers.
     *
     * Suitable for small-to-medium arrays without auxiliary ping-pong memory.
     * Note: `keys` and `values` must have capacity >= next_pow2(max(256, count)) * 4 bytes.
     */
    struct BitonicSortPass
    {
    public:
        BitonicSortPass()  = default;
        ~BitonicSortPass() = default;

        BitonicSortPass(const BitonicSortPass&)            = delete;
        BitonicSortPass& operator=(const BitonicSortPass&) = delete;

        BitonicSortPass(BitonicSortPass&&) noexcept            = default;
        BitonicSortPass& operator=(BitonicSortPass&&) noexcept = default;

        auto init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) -> bool;
        auto destroy() -> void;

        bool valid() const { return local_pipeline.valid() && global_pipeline.valid(); }

        /**
         * @brief Sort `count` (key, value) pairs in-place in `keys` and `values`.
         */
        auto execute(
            GPUCommandBuffer cmd,
            FrameArena&      arena,
            GPUBufferHandle  keys,
            GPUBufferHandle  values,
            uint             count,
            bool             descending = false) -> void;

    private:
        GPUDevice             device;
        ComputePipelineBundle local_pipeline;
        ComputePipelineBundle global_pipeline;
    };

    /**
     * @brief Portable 8-pass 4-bit LSD GPU Radix Sort over (uint32 key, uint32 value) buffers.
     *
     * Owns internal ping-pong, histogram, and PrefixSumPass scratch buffers.
     * Leaves the sorted result in `keys` and `values`.
     */
    struct RadixSortPass
    {
    public:
        RadixSortPass()  = default;
        ~RadixSortPass() = default;

        RadixSortPass(const RadixSortPass&)            = delete;
        RadixSortPass& operator=(const RadixSortPass&) = delete;

        RadixSortPass(RadixSortPass&&) noexcept            = default;
        RadixSortPass& operator=(RadixSortPass&&) noexcept = default;

        auto init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) -> bool;
        auto destroy() -> void;

        bool valid() const { return histogram_pipeline.valid() && scatter_pipeline.valid() && prefix_sum.valid(); }

        /**
         * @brief Ensure internal ping-pong and histogram buffers support `max_count` elements.
         */
        auto ensure_capacity(uint max_count) -> void;

        /**
         * @brief Sort `count` (key, value) pairs ascending in-place via internal ping-pong buffers.
         */
        auto execute(
            GPUCommandBuffer cmd,
            FrameArena&      arena,
            GPUBufferHandle  keys,
            GPUBufferHandle  values,
            uint             count) -> void;

    private:
        GPUDevice             device;
        ComputePipelineBundle histogram_pipeline;
        ComputePipelineBundle scatter_pipeline;
        PrefixSumPass         prefix_sum;
        GPUBuffer             temp_keys;
        GPUBuffer             temp_values;
        GPUBuffer             histograms;
        GPUBuffer             scanned_histograms;
        uint                  element_capacity = 0;
        uint                  hist_capacity    = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_GPUSORTPASS_H
