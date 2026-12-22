#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_SCENEASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_SCENEASSET_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/ModelAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    /**
     * @brief A scene asset representing an authored scene.
     *
     * Stored in Assets/ directory as a USDA file (.scene).
     * Composes entities, lights, cameras, and can instantiate ModelAsset prefabs.
     */
    struct SceneAsset
    {
        static constexpr CString     name    = "SceneAsset";
        static constexpr AssetTypeID type    = make_uuid("f1a23b4c-0008-4187-f665-8374a9c8f008");
        static constexpr uint        VERSION = 2;

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;

        struct FlyCameraData
        {
            float move_speed       = 10.0f;
            float boost_multiplier = 2.5f;
            float look_sensitivity = 0.15f;
            float move_damping     = 10.0f;
            float look_damping     = 15.0f;
            float yaw              = 0.0f;
            float pitch            = 0.0f;
            float target_yaw       = 0.0f;
            float target_pitch     = 0.0f;
        };

        struct CameraExposureData
        {
            uint  exposure_mode         = 0;
            float aperture              = 4.0f;
            float shutter_speed         = 1.0f / 125.0f;
            float iso                   = 100.0f;
            float manual_ev100          = 9.7f;
            float exposure_compensation = 0.0f;
            float min_ev                = -4.0f;
            float max_ev                = 16.0f;
            float speed_up              = 3.0f;
            float speed_down            = 1.0f;
            float low_percent           = 0.10f;
            float high_percent          = 0.90f;
        };

        struct DirectionalLightData
        {
            Vector3 direction = Vector3(0.0f, -1.0f, 0.0f);
            Vector3 color     = Vector3(1.0f);
            float   intensity = 110000.0f;
            uint    profile   = 0;
        };

        struct SunData
        {
            float angular_radius = 0.004675f;
            float halo_size      = 10.0f;
            float halo_falloff   = 80.0f;
            float limb_darkening = 0.6f;
        };

        struct Node
        {
            String              name;
            Matrix4x4           transform = Matrix4x4(1.0f);
            ModelAssetHandle    model;              ///< Optional prefab reference.
            MeshAssetHandle     mesh;               ///< Direct mesh reference.
            MaterialAssetHandle material;           ///< Direct material reference.
            Vector<uint>        children;           ///< Indices into the nodes array.
            bool                has_camera = false; ///< True if this node contains a Camera component.

            Optional<FlyCameraData>        fly_camera;
            Optional<CameraExposureData>   camera_exposure;
            Optional<DirectionalLightData> directional_light;
            Optional<SunData>              sun;
        };

        uint         version = VERSION;
        uint         root    = 0;
        Vector<Node> nodes;

        /**
         * @brief Create a SceneAsset by converting a ModelAsset prefab.
         */
        static auto from_model(const ModelAsset& model) -> SceneAsset;
    };

    using SceneAssetHandle = AssetHandle<SceneAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_SCENEASSET_H
