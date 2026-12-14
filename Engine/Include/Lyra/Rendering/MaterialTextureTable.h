#pragma once

#ifndef LYRA_ENGINE_RENDERING_MATERIAL_TEXTURE_TABLE_H
#define LYRA_ENGINE_RENDERING_MATERIAL_TEXTURE_TABLE_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Graphics/RHITypes.h>

namespace lyra
{
    struct SystemTextures;

    /**
     * @brief GPU handle layout matching Slang `TextureHandle` in `Common/MaterialShader.slang`.
     */
    struct MaterialTextureHandle
    {
        uint index   = 0xFFFFFFFFu;
        uint sampler = 0u;
    };

    /**
     * @brief Engine-wide bindless material texture table (Set 2 across all renderers).
     *
     * Maps texture AssetIDs to stable slot indices inside a sized binding array
     * (`lyra_material_textures[64]` + `lyra_material_samplers[4]`), with built-in
     * fallback textures (white, flat normal, black) resident at slots 0..2.
     */
    struct MaterialTextureTable
    {
        static constexpr uint MAX_TEXTURES          = 64u;
        static constexpr uint MAX_SAMPLERS          = 4u;
        static constexpr uint INVALID_TEXTURE_INDEX = 0xFFFFFFFFu;

        static constexpr uint SLOT_WHITE       = 0u;
        static constexpr uint SLOT_FLAT_NORMAL = 1u;
        static constexpr uint SLOT_BLACK       = 2u;
        static constexpr uint FIRST_USER_SLOT  = 3u;

        static constexpr uint SAMPLER_LINEAR_REPEAT  = 0u;
        static constexpr uint SAMPLER_LINEAR_CLAMP   = 1u;
        static constexpr uint SAMPLER_NEAREST_REPEAT = 2u;
        static constexpr uint SAMPLER_NEAREST_CLAMP  = 3u;

        MaterialTextureTable() = default;
        ~MaterialTextureTable();

        MaterialTextureTable(const MaterialTextureTable&)            = delete;
        MaterialTextureTable& operator=(const MaterialTextureTable&) = delete;

        MaterialTextureTable(MaterialTextureTable&&) noexcept            = default;
        MaterialTextureTable& operator=(MaterialTextureTable&&) noexcept = default;

        /**
         * @brief Initialize fallback textures (reusing SystemTextures when provided), samplers,
         *        bind group layout, and heap.
         */
        bool init(GPUDevice dev, const SystemTextures* system_textures = nullptr);

        /**
         * @brief Release all GPU resources owned by this table.
         */
        void destroy();

        /**
         * @brief Register a texture view under an AssetID and return its bindless slot index.
         *
         * If the AssetID is already registered, updates its view and returns the existing slot.
         * Returns INVALID_TEXTURE_INDEX if the table is full or uninitialized.
         */
        auto register_texture(AssetID texture_guid, GPUTextureViewHandle view) -> uint;

        /**
         * @brief Unregister a texture by AssetID, returning its slot to the free list.
         */
        void unregister_texture(AssetID texture_guid);

        /**
         * @brief Look up the bindless slot index for an AssetID (or INVALID_TEXTURE_INDEX).
         */
        auto lookup(AssetID texture_guid) const -> uint;

        /**
         * @brief Return the Set 2 GPUBindGroup, rebuilding it lazily if dirty.
         */
        auto get_bind_group() -> GPUBindGroup;

        /**
         * @brief Return the canonical Set 2 GPUBindGroupLayoutHandle.
         */
        GPUBindGroupLayoutHandle get_layout() const { return bind_group_layout.handle; }

        /**
         * @brief Check whether the table has been initialized.
         */
        bool valid() const { return device.valid() && bind_group_layout.valid(); }

    private:
        GPUDevice                                 device;
        GPUBindGroupLayout                        bind_group_layout;
        GPUBindGroupHeap                          bind_group_heap;
        GPUBindGroup                              cached_bind_group;
        Array<GPUTexture, 3>                      owned_fallback_textures;
        Array<GPUTextureView, 3>                  owned_fallback_views;
        Array<GPUTextureViewHandle, 3>            fallback_view_handles{};
        Array<GPUSampler, MAX_SAMPLERS>           samplers;
        Array<GPUTextureViewHandle, MAX_TEXTURES> slots{};
        HashMap<AssetID, uint>                    guid_to_slot;
        Vector<uint>                              free_slots;
        bool                                      dirty = true;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_MATERIAL_TEXTURE_TABLE_H
