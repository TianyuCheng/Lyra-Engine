#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_SKELETONASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_SKELETONASSET_H

#include <Lyra/Assets/AMSAPI.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    /**
     * @brief A single bone/joint in a skeletal hierarchy.
     */
    struct Bone
    {
        String     name;
        int        parent              = -1; ///< Index of parent bone, or -1 for root.
        Vector3    bind_translation    = Vector3(0.0f);
        Quaternion bind_rotation       = Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
        Vector3    bind_scale          = Vector3(1.0f);
        Matrix4x4  inverse_bind_matrix = Matrix4x4(1.0f);
    };

    /**
     * @brief A skeleton asset containing bone hierarchy and inverse bind matrices.
     */
    struct SkeletonAsset
    {
        static constexpr CString     name                   = "SkeletonAsset";
        static constexpr AssetTypeID type                   = make_uuid("a9c372f8-0002-4f6e-9821-3810a9c8f002");
        static constexpr uint        SKELETON_MAGIC         = 0x4B53594C; // 'LYSK'
        static constexpr uint        SKELETON_ASSET_VERSION = 1;

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;

        /**
         * @brief Find a bone index by name.
         * @param bone_name Name of the bone to search for.
         * @return Bone index if found, or -1 otherwise.
         */
        int find_bone(StringView bone_name) const
        {
            for (usize i = 0; i < bones.size(); ++i) {
                if (bones[i].name == bone_name) {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        Vector<Bone> bones;
    };

    using SkeletonAssetHandle = AssetHandle<SkeletonAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_SKELETONASSET_H
