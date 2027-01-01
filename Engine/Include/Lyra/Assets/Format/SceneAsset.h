#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_SCENEASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_SCENEASSET_H

#include <map>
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
        static constexpr uint        VERSION = 1;

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;

        struct CameraData
        {
            uint  type       = 0;
            float fov        = 60.0f;
            float size       = 10.0f;
            float aspect     = 1.777f;
            float near_plane = 0.1f;
            float far_plane  = 1000.0f;
            int   priority   = 0;
            bool  active     = true;
        };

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

        struct PointLightData
        {
            Vector3 position  = Vector3(0.0f);
            Vector3 color     = Vector3(1.0f);
            Vector3 direction = Vector3(0.0f, -1.0f, 0.0f);
            float   falloff   = 10.0f;
            float   intensity = 100.0f;
            uint    profile   = 0;
        };

        struct SpotLightData
        {
            Vector3 position  = Vector3(0.0f);
            Vector3 color     = Vector3(1.0f);
            Vector3 direction = Vector3(0.0f, -1.0f, 0.0f);
            Vector2 angle     = Vector2(0.0f);
            float   falloff   = 10.0f;
            float   intensity = 100.0f;
            uint    profile   = 0;
        };

        struct SkyLightData
        {
            float             intensity = 1.0f;
            Vector3           color     = Vector3(1.0f);
            Array<Vector4, 9> sh9{};
        };

        struct SunData
        {
            float angular_radius = 0.004675f;
            float halo_size      = 10.0f;
            float halo_falloff   = 80.0f;
            float limb_darkening = 0.6f;
        };

        struct VolumeMediumData
        {
            uint    shape          = 0;
            Vector3 extents        = Vector3(5.0f);
            Vector3 albedo         = Vector3(0.85f, 0.88f, 0.92f);
            float   density        = 0.02f;
            float   anisotropy     = 0.3f;
            Vector3 emission       = Vector3(0.0f);
            float   height_falloff = 0.1f;
            float   base_height    = 0.0f;
            float   edge_falloff   = 0.25f;
        };

        struct CloudscapeData
        {
            float   bottom_altitude       = 1.5f;
            float   top_altitude          = 4.0f;
            float   coverage              = 0.48f;
            float   density_scale         = 0.55f;
            float   cloud_type            = 0.7f;
            float   shape_scale           = 0.35f;
            float   detail_scale          = 2.8f;
            float   detail_strength       = 0.35f;
            float   curl_strength         = 0.15f;
            Vector3 wind_direction        = Vector3(1.0f, 0.0f, 0.4f);
            float   wind_speed            = 0.04f;
            float   height_shear          = 0.3f;
            float   multi_scatter_boost   = 0.5f;
            float   powder_scale          = 1.5f;
            float   phase_g_forward       = 0.82f;
            float   phase_g_backward      = -0.22f;
            float   phase_blend           = 0.72f;
            float   horizon_fade_distance = 60.0f;
            float   aerial_perspective    = 1.0f;
            uint    max_steps             = 32;
        };

        struct Node
        {
            String              name;
            Matrix4x4           transform = Matrix4x4(1.0f);
            ModelAssetHandle    model;                        ///< Optional prefab reference.
            MeshAssetHandle     mesh;                         ///< Direct mesh reference.
            MaterialAssetHandle material;                     ///< Direct material reference.
            bool                has_mesh             = false; ///< True if node carries a Mesh component (even if mesh handle is empty).
            uint                mesh_preferred_forms = 1u;    ///< Bitmask of GeometryForm flags.
            bool                mesh_cast_shadows    = true;  ///< Whether Mesh casts shadows.
            Vector<uint>        children;                     ///< Indices into the nodes array.
            bool                has_camera = false;           ///< Legacy v2 camera presence flag.

            Optional<CameraData>           camera;
            Optional<FlyCameraData>        fly_camera;
            Optional<CameraExposureData>   camera_exposure;
            Optional<DirectionalLightData> directional_light;
            Optional<PointLightData>       point_light;
            Optional<SpotLightData>        spot_light;
            Optional<SkyLightData>         sky_light;
            Optional<SunData>              sun;
            Optional<VolumeMediumData>     volume_medium;
            Optional<CloudscapeData>       cloudscape;
            // Namespaced numeric properties for generated component adapters.
            std::map<String, String> component_fields;
            Vector<String>           disabled_components;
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
