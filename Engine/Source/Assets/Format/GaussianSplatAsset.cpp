#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

using namespace lyra;

// forward declarations for inlined plugins
FORWARD_DECLARE_API(lyra::gsplat::loader, AssetLoaderAPI)
FORWARD_DECLARE_API(lyra::gsplat::saver, AssetSaverAPI)
FORWARD_DECLARE_API(lyra::gsplat::ply::cooker, AssetCookerAPI)
FORWARD_DECLARE_API(lyra::gsplat::splat::cooker, AssetCookerAPI)

using GaussianSplatLoaderPlugin = BuiltinPlugin<AssetLoaderAPI>;
using GaussianSplatSaverPlugin  = BuiltinPlugin<AssetSaverAPI>;
using GaussianSplatCookerPlugin = BuiltinPlugin<AssetCookerAPI>;

AssetLoaderAPI GaussianSplatAsset::loader()
{
    static Own<GaussianSplatLoaderPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<GaussianSplatLoaderPlugin>(
            lyra::gsplat::loader::create,
            lyra::gsplat::loader::prepare,
            lyra::gsplat::loader::cleanup);
    return *PLUGIN->get_api();
}

AssetSaverAPI GaussianSplatAsset::saver()
{
    static Own<GaussianSplatSaverPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<GaussianSplatSaverPlugin>(
            lyra::gsplat::saver::create,
            lyra::gsplat::saver::prepare,
            lyra::gsplat::saver::cleanup);
    return *PLUGIN->get_api();
}

AssetCookerAPI GaussianSplatAsset::ply::cooker()
{
    static Own<GaussianSplatCookerPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<GaussianSplatCookerPlugin>(
            lyra::gsplat::ply::cooker::create,
            lyra::gsplat::ply::cooker::prepare,
            lyra::gsplat::ply::cooker::cleanup);
    return *PLUGIN->get_api();
}

AssetCookerAPI GaussianSplatAsset::splat::cooker()
{
    static Own<GaussianSplatCookerPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<GaussianSplatCookerPlugin>(
            lyra::gsplat::splat::cooker::create,
            lyra::gsplat::splat::cooker::prepare,
            lyra::gsplat::splat::cooker::cleanup);
    return *PLUGIN->get_api();
}
