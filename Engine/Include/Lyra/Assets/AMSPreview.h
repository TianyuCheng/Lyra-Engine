#pragma once

#ifndef LYRA_ENGINE_ASSETS_AMSPREVIEW_H
#define LYRA_ENGINE_ASSETS_AMSPREVIEW_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Compiler/SLCUtils.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Raw pixel container for preview images and texture buffers.
     */
    struct PreviewTexture
    {
        uint            width    = 0;
        uint            height   = 0;
        uint            channels = 4;
        Vector<uint8_t> pixels; // RGBA8
    };

    /**
     * @brief Surface material properties for preview rendering.
     */
    struct PreviewMaterial
    {
        Vector4 base_color_factor = Vector4(1.0f);
        float   roughness         = 1.0f;
        float   metallic          = 0.0f;
        int     albedo_texture_id = -1; // Index into PreviewScene::textures
    };

    /**
     * @brief Mesh geometry container for offline preview rendering.
     */
    struct PreviewMesh
    {
        Vector<Vector3> positions;
        Vector<Vector3> normals;
        Vector<Vector2> uvs;
        Vector<uint>    indices;
        Matrix4x4       transform   = Matrix4x4(1.0f);
        int             material_id = -1; // Index into PreviewScene::materials
    };

    /**
     * @brief Complete preview scene containing meshes, materials, and textures.
     */
    struct PreviewScene
    {
        Vector<PreviewMesh>     meshes;
        Vector<PreviewMaterial> materials;
        Vector<PreviewTexture>  textures;
        bool                    is_flat = false; ///< True for 2D flat textured quad (e.g. image previews)

        // Cookers supply the destination cache, including private duplication stages.
        Path thumbnail_root;

        auto calculate_bounds() const -> std::pair<Vector3, Vector3>;

        /// Convenience helper: create a textured quad (e.g. for image preview)
        static auto make_textured_quad(PreviewTexture texture) -> PreviewScene;

        /// Convenience helper: create a single mesh preview scene
        static auto make_mesh(
            Vector<Vector3> positions,
            Vector<Vector3> normals = {},
            Vector<Vector2> uvs     = {},
            Vector<uint>    indices = {}) -> PreviewScene;
    };

    /**
     * @brief Configuration descriptor for offline preview rasterizer.
     */
    struct PreviewDescriptor
    {
        static constexpr AssetTypeID type = make_uuid("10020030-4050-6070-8090-a0b0c0d0e0f0");

        OSPath  caches_root = nullptr;
        uint    width       = 128;
        uint    height      = 128;
        float   pitch_deg   = 25.0f;
        float   yaw_deg     = 45.0f;
        float   fov_deg     = 35.0f;
        Vector4 clear_color = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        bool    enable_ssaa = true;

        CompilerHandle compiler = {};
    };

    /**
     * @brief Retrieve the global AssetPreviewAPI instance.
     */
    auto preview_api() -> AssetPreviewAPI&;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_AMSPREVIEW_H
