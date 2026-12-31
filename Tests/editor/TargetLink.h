#pragma once

#include <Lyra/Scene/SceneNode.h>

namespace lyra
{
    struct [[lyra::component("TargetLink")]] TargetLink
    {
        [[lyra::hidden]] Entity target = entt::null;
    };
} // namespace lyra
