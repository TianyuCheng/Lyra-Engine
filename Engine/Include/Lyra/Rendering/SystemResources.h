#pragma once

#ifndef LYRA_ENGINE_RENDERING_SYSTEM_RESOURCES_H
#define LYRA_ENGINE_RENDERING_SYSTEM_RESOURCES_H

namespace lyra
{
    struct SystemTextures;
    struct SystemSamplers;

    /**
     * @brief Non-owning view bundling engine-wide SystemTextures and SystemSamplers.
     */
    struct SystemResources
    {
        const SystemTextures* textures = nullptr;
        const SystemSamplers* samplers = nullptr;

        bool valid() const { return textures != nullptr && samplers != nullptr; }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_SYSTEM_RESOURCES_H
