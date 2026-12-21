#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_ANIMATIONCLIPASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_ANIMATIONCLIPASSET_H

#include <Lyra/Assets/AMSAPI.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    /**
     * @brief Keyframe interpolation mode matching glTF animation samplers.
     */
    enum struct AnimationInterpolation : uint
    {
        LINEAR,
        STEP,
        CUBICSPLINE,
    };

    /**
     * @brief Typed keyframe track for a single TRS property.
     *
     * When interpolation is CUBICSPLINE, values stores 3 elements per keyframe
     * in order: (in_tangent, value, out_tangent).
     */
    template <typename T>
    struct AnimationTrack
    {
        AnimationInterpolation interpolation = AnimationInterpolation::LINEAR;
        Vector<float>          times;
        Vector<T>              values;

        bool empty() const { return times.empty() || values.empty(); }
    };

    /**
     * @brief Per-bone animation channels for translation, rotation, and scale.
     */
    struct AnimationChannel
    {
        String                     target_bone;
        AnimationTrack<Vector3>    translation;
        AnimationTrack<Quaternion> rotation;
        AnimationTrack<Vector3>    scale;
    };

    /**
     * @brief A skeletal animation clip asset containing keyframe channels.
     */
    struct AnimationClipAsset
    {
        static constexpr CString     name               = "AnimationClipAsset";
        static constexpr AssetTypeID type               = make_uuid("a9c372f8-0003-4f6e-9821-3810a9c8f003");
        static constexpr uint        ANIM_MAGIC         = 0x4D4E594C; // 'LYNM'
        static constexpr uint        ANIM_ASSET_VERSION = 1;

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;

        String                   clip_name;
        float                    duration = 0.0f;
        Vector<AnimationChannel> channels;
    };

    using AnimationClipAssetHandle = AssetHandle<AnimationClipAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_ANIMATIONCLIPASSET_H
