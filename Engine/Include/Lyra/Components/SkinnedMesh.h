#pragma once

#ifndef LYRA_ENGINE_COMPONENTS_SKINNEDMESH_H
#define LYRA_ENGINE_COMPONENTS_SKINNEDMESH_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Rendering/Geometry.h>
#include <Lyra/Utilities/Collections.h>

#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>

namespace lyra
{
    /**
     * @brief Vertex skinning algorithm selection.
     */
    enum struct SkinningMode : uint
    {
        LBS, ///< Linear Blend Skinning (4x4 bone matrices).
        DQS, ///< Dual Quaternion Skinning (volume-preserving).
    };

    /**
     * @brief Component representing a skeletal-animated mesh surface with a GPU bone palette.
     */
    struct [[lyra::component("SkinnedMesh", category = "Rendering", icon = "LYRA_ICON_MESH")]] SkinnedMesh
    {
        MeshAssetHandle     mesh;                                    ///< Reference to MeshAsset.
        SkeletonAssetHandle skeleton;                                ///< Reference to SkeletonAsset (overrides mesh.skeleton if valid).
        MaterialAssetHandle material;                                ///< Reference to MaterialAsset.
        GeometryForms       preferred_forms = GeometryForm::INDEXED; ///< Requested geometry forms.
        SkinningMode        mode            = SkinningMode::LBS;     ///< Skinning deformation algorithm.
        bool                cast_shadows    = true;                  ///< Whether this mesh casts shadows.

        [[lyra::hidden]] Vector<Matrix4x4> bone_matrices;      ///< Current frame skinning matrices (world_bone * IBM).
        [[lyra::hidden]] Vector<Matrix4x4> prev_bone_matrices; ///< Previous frame skinning matrices for motion vectors.
        [[lyra::hidden]] bool              has_prev_bones = false;
    };

    inline usize snapshot_heap_bytes(const SkinnedMesh& mesh)
    {
        return (mesh.bone_matrices.capacity() + mesh.prev_bone_matrices.capacity()) * sizeof(Matrix4x4);
    }

    /**
     * @brief Component driving skeletal animation playback on a SkinnedMesh entity.
     */
    struct [[lyra::component("Animator", category = "Animation", icon = "LYRA_ICON_PLAY")]] Animator
    {
        AnimationClipAssetHandle clip;
        float                    time    = 0.0f;
        float                    speed   = 1.0f;
        bool                     playing = true;
        bool                     loop    = true;
    };

} // namespace lyra

#endif // LYRA_ENGINE_COMPONENTS_SKINNEDMESH_H
