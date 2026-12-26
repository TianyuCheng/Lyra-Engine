#pragma once

#ifndef LYRA_ENGINE_SCENE_ANIMATIONSYSTEM_H
#define LYRA_ENGINE_SCENE_ANIMATIONSYSTEM_H

#include <Lyra/Scene/World.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Collections.h>

#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>

namespace lyra
{
    /**
     * @brief Evaluate a skeleton's bind-pose skinning matrices.
     * @param skeleton Target skeleton asset.
     * @param out_skin_matrices Output span sized to skeleton.bones.size().
     */
    void evaluate_bind_pose(const SkeletonAsset& skeleton, Span<Matrix4x4> out_skin_matrices);

    /**
     * @brief Evaluate an animation clip at a given timestamp into skinning matrices.
     * @param skeleton Target skeleton asset.
     * @param clip Animation clip asset to sample.
     * @param time Playback timestamp in seconds.
     * @param out_skin_matrices Output span sized to skeleton.bones.size().
     */
    void evaluate_animation_clip(
        const SkeletonAsset&      skeleton,
        const AnimationClipAsset& clip,
        float                     time,
        Span<Matrix4x4>           out_skin_matrices);

    /**
     * @brief Advance Animator components and update SkinnedMesh bone palettes in the World.
     * @param world ECS world containing SkinnedMesh and Animator components.
     * @param ams Optional AssetServer for resolving skeleton and clip handles.
     * @param delta_time Frame delta time in seconds.
     */
    void update_skinned_animations(World& world, AssetServer* ams, float delta_time);

} // namespace lyra

#endif // LYRA_ENGINE_SCENE_ANIMATIONSYSTEM_H
