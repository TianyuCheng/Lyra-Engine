#pragma once

#ifndef LYRA_ENGINE_RENDERING_SYSTEM_SAMPLERS_H
#define LYRA_ENGINE_RENDERING_SYSTEM_SAMPLERS_H

#include <Lyra/Graphics/RHITypes.h>

namespace lyra
{
    /**
     * @brief Centralized repository of canonical GPU sampler states shared across passes and material tables.
     */
    struct SystemSamplers
    {
    public:
        SystemSamplers() = default;
        ~SystemSamplers();

        SystemSamplers(const SystemSamplers&)            = delete;
        SystemSamplers& operator=(const SystemSamplers&) = delete;

        SystemSamplers(SystemSamplers&&) noexcept;
        SystemSamplers& operator=(SystemSamplers&&) noexcept;

        /**
         * @brief Initialize built-in immutable GPU samplers on the given device.
         */
        bool init(GPUDevice device);

        /**
         * @brief Release all owned GPU samplers.
         */
        void shutdown();

        bool valid() const
        {
            return linear_repeat.valid() &&
                   linear_clamp.valid() &&
                   nearest_repeat.valid() &&
                   nearest_clamp.valid() &&
                   shadow_compare.valid();
        }

        auto get_linear_repeat() const -> GPUSamplerHandle { return linear_repeat.handle; }
        auto get_linear_clamp() const -> GPUSamplerHandle { return linear_clamp.handle; }
        auto get_nearest_repeat() const -> GPUSamplerHandle { return nearest_repeat.handle; }
        auto get_nearest_clamp() const -> GPUSamplerHandle { return nearest_clamp.handle; }
        auto get_shadow_compare() const -> GPUSamplerHandle { return shadow_compare.handle; }

    private:
        GPUSampler linear_repeat  = {};
        GPUSampler linear_clamp   = {};
        GPUSampler nearest_repeat = {};
        GPUSampler nearest_clamp  = {};
        GPUSampler shadow_compare = {};
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_SYSTEM_SAMPLERS_H
