#pragma once

#ifndef LYRA_ENGINE_RENDERING_MATERIAL_TEXTURE_TABLE_H
#define LYRA_ENGINE_RENDERING_MATERIAL_TEXTURE_TABLE_H

#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    struct TextureAsset;
    struct ResourceRetire;

    /**
     * @brief GPU handle layout matching Slang `TextureHandle` in `Common/MaterialShader.slang`.
     */
    struct MaterialTextureHandle
    {
        uint index   = 0xFFFFFFFFu;
        uint sampler = 0u;
    };

    /**
     * @brief Engine-wide bindless material texture & sampler table (Set 2 across all renderers).
     *
     * Maps texture AssetIDs and sampler descriptors to stable slot indices inside
     * GPUResourceTable-backed bindless handle buffers (`samplers` at binding 0,
     * `textures` at binding 1), with built-in fallback textures (white, flat normal, black)
     * at texture slots 0..2 and default samplers at sampler slots 0..3.
     */
    struct MaterialTextureTable
    {
        static constexpr uint DEFAULT_MAX_TEXTURES  = 4096u;
        static constexpr uint DEFAULT_MAX_SAMPLERS  = 256u;
        static constexpr uint MAX_SAMPLERS          = 4u;
        static constexpr uint INVALID_TEXTURE_INDEX = 0xFFFFFFFFu;
        static constexpr uint INVALID_SAMPLER_INDEX = 0xFFFFFFFFu;

        static constexpr uint BINDING_SAMPLERS = 0u;
        static constexpr uint BINDING_TEXTURES = 1u;

        static constexpr uint SLOT_WHITE       = 0u;
        static constexpr uint SLOT_FLAT_NORMAL = 1u;
        static constexpr uint SLOT_BLACK       = 2u;
        static constexpr uint FIRST_USER_SLOT  = 3u;

        static constexpr uint SAMPLER_LINEAR_REPEAT  = 0u;
        static constexpr uint SAMPLER_LINEAR_CLAMP   = 1u;
        static constexpr uint SAMPLER_NEAREST_REPEAT = 2u;
        static constexpr uint SAMPLER_NEAREST_CLAMP  = 3u;
        static constexpr uint FIRST_USER_SAMPLER     = 4u;

        MaterialTextureTable() = default;
        ~MaterialTextureTable();

        MaterialTextureTable(const MaterialTextureTable&)            = delete;
        MaterialTextureTable& operator=(const MaterialTextureTable&) = delete;

        MaterialTextureTable(MaterialTextureTable&&)            = delete;
        MaterialTextureTable& operator=(MaterialTextureTable&&) = delete;

        /**
         * @brief Initialize fallback textures and default samplers from SystemResources,
         *        bind group layout, and GPUResourceTable.
         */
        bool init(
            GPUDevice              dev,
            const SystemResources& system_resources,
            uint                   max_texture_capacity = DEFAULT_MAX_TEXTURES,
            ResourceRetire*        in_retire            = nullptr,
            uint                   in_frames_in_flight  = 0u);

        /**
         * @brief Advance one frame for deferred bindless slot reclamation.
         */
        void tick();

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
        uint register_texture(AssetID texture_guid, GPUTextureViewHandle view);

        /**
         * @brief Upload a TextureAsset into an owned GPU texture and register it under its AssetID.
         *
         * If already uploaded, retires the previous GPU texture and view via ResourceRetire and
         * updates the existing bindless slot in place.
         */
        uint upload_texture(AssetID texture_guid, const TextureAsset& asset);

        /**
         * @brief Re-upload a reloaded TextureAsset into its bindless slot, retiring previous GPU objects.
         * @return true if upload succeeded and slot was updated.
         */
        bool reload_texture(AssetID texture_guid, const TextureAsset& asset);

        /**
         * @brief Invalidate and retire any owned GPU texture for an AssetID, resetting its slot to fallback.
         * @return true if a resident texture was invalidated.
         */
        bool invalidate_texture(AssetID texture_guid);

        /**
         * @brief Unregister a texture by AssetID, returning its slot to the free list.
         */
        void unregister_texture(AssetID texture_guid);

        /**
         * @brief Register a sampler descriptor (deduplicated) and return its bindless sampler slot index.
         */
        uint register_sampler(const GPUSamplerDescriptor& desc);

        /**
         * @brief Look up the bindless slot index for an AssetID (or INVALID_TEXTURE_INDEX).
         */
        uint lookup(AssetID texture_guid) const;

        /**
         * @brief Return the Set 2 GPUResourceTable handle.
         */
        auto get_resource_table() const -> GPUResourceTable { return resource_table; }

        /**
         * @brief Return the canonical Set 2 GPUBindGroupLayoutHandle.
         */
        auto get_layout() const -> GPUBindGroupLayoutHandle { return bind_group_layout.handle; }

        /**
         * @brief Return the configured texture slot capacity.
         */
        uint capacity() const { return max_textures; }

        /**
         * @brief Grow the backing GPUResourceTable capacity while preserving existing slots.
         */
        bool reserve(uint new_capacity);

        /**
         * @brief Create the canonical Set 2 bind group layout for bindless material textures & samplers.
         */
        static auto create_bind_group_layout(GPUDevice dev) -> GPUBindGroupLayout;

        /**
         * @brief Check whether the table has been initialized.
         */
        bool valid() const { return device.valid() && bind_group_layout.valid() && resource_table.valid(); }

    private:
        struct OwnedTexture
        {
            GPUTexture     texture;
            GPUTextureView view;
        };

        void retire_owned_texture(OwnedTexture& owned);

        GPUDevice                      device;
        GPUBindGroupLayout             bind_group_layout;
        GPUResourceTable               resource_table;
        Array<GPUTextureViewHandle, 3> fallback_view_handles{};
        Vector<GPUSampler>             samplers;
        Vector<GPUSamplerDescriptor>   sampler_descs;
        Vector<GPUTextureViewHandle>   slots;
        HashMap<AssetID, uint>         guid_to_slot;
        HashMap<AssetID, OwnedTexture> owned_textures;
        Vector<uint>                   free_slots;
        SmallVector<Vector<uint>, 4>   pending_free_slots;
        ResourceRetire*                retire           = nullptr;
        uint                           frames_in_flight = 0u;
        uint                           current_frame    = 0u;
        uint                           max_textures     = 0u;
        uint                           max_samplers     = DEFAULT_MAX_SAMPLERS;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_MATERIAL_TEXTURE_TABLE_H
