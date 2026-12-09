#pragma once

#ifndef LYRA_ENGINE_COMPONENTS_GAUSSIAN_SPLAT_H
#define LYRA_ENGINE_COMPONENTS_GAUSSIAN_SPLAT_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

namespace lyra
{
    /**
     * @brief ECS component representing a 3D Gaussian Splatting cloud in the scene.
     */
    struct [[lyra::component("Gaussian Splat", category = "Rendering", icon = "LYRA_ICON_SPARKLES")]] GaussianSplatComponent
    {
        GaussianSplatAssetHandle asset; ///< Reference to cooked GaussianSplatAsset.

        [[lyra::speed(0.01f), lyra::range(0.0f, 2.0f), lyra::label("Opacity Scale")]]
        float opacity_scale = 1.0f; ///< Global opacity multiplier for this splat cloud.

        [[lyra::range(0, 3), lyra::label("Max SH Degree")]]
        uint max_sh_degree = GAUSSIAN_SPLAT_MAX_SH_DEGREE; ///< Maximum Spherical Harmonics degree to evaluate.

        [[lyra::label("Visible")]]
        bool visible = true; ///< Toggle visibility without removing the component.
    };

} // namespace lyra

#endif // LYRA_ENGINE_COMPONENTS_GAUSSIAN_SPLAT_H
