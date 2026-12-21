#pragma once

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Macros.h>

namespace lyra
{
    struct [[lyra::component("Spin", category = "Demo", icon = "LYRA_ICON_TRANSFORM")]] SpinComponent
    {
        [[lyra::label("Speed (deg/s)")]]
        float speed = 45.0f;

        [[lyra::label("Axis")]]
        Vector3 axis = Vector3(0.0f, 1.0f, 0.0f);
    };
} // namespace lyra
