#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_GAUSSIAN_SPLAT_ASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_GAUSSIAN_SPLAT_ASSET_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Rendering/GaussianSplat.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Bounds.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief A cooked 3D Gaussian Splatting asset containing GPU-ready splat records and SH coefficients.
     */
    struct GaussianSplatAsset
    {
        static constexpr CString name = "GaussianSplatAsset";

        static constexpr AssetTypeID type = make_uuid("b7e41a20-0001-4d8a-9c31-3810a9c8f010");

        static constexpr uint GSPLAT_ASSET_VERSION = 1;
        static constexpr uint GSPLAT_MAGIC         = 0x5347594C; // 'LYGS'

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;

        struct ply
        {
            static auto cooker() -> AssetCookerAPI;
        };

        struct splat
        {
            static auto cooker() -> AssetCookerAPI;
        };

        Vector<GPUGaussianSplat> splats;        ///< Core 64-byte per-splat records.
        Vector<Vector4>          sh_rest;       ///< Packed float4 auxiliary SH bands (degrees 1..3).
        uint                     sh_degree = 0; ///< Active Spherical Harmonics degree (0..3).
        Bounds3D                 bounds    = {};
    };

    using GaussianSplatAssetHandle = AssetHandle<GaussianSplatAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_GAUSSIAN_SPLAT_ASSET_H
