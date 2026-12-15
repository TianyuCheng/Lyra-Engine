#pragma once

#ifndef LYRA_ENGINE_RENDERING_SYSTEM_RESOURCES_H
#define LYRA_ENGINE_RENDERING_SYSTEM_RESOURCES_H

namespace lyra
{
    struct SystemTextures;
    struct SystemSamplers;
    struct MaterialTextureTable;

    /**
     * @brief Non-owning view bundling engine-wide SystemTextures, SystemSamplers, and MaterialTextureTable.
     */
    struct SystemResources
    {
        const SystemTextures*       textures          = nullptr;
        const SystemSamplers*       samplers          = nullptr;
        const MaterialTextureTable* material_textures = nullptr;

        bool valid() const { return textures != nullptr && samplers != nullptr; }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_SYSTEM_RESOURCES_H
