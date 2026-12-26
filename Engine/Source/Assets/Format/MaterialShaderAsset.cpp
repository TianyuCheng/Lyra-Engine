#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

using namespace lyra;

// forward declarations for inlined plugins
FORWARD_DECLARE_API(lyra::matshader::loader, AssetLoaderAPI)
FORWARD_DECLARE_API(lyra::matshader::saver, AssetSaverAPI)
FORWARD_DECLARE_API(lyra::matshader::cooker, AssetCookerAPI)

using MaterialShaderLoaderPlugin = BuiltinPlugin<AssetLoaderAPI>;
using MaterialShaderSaverPlugin  = BuiltinPlugin<AssetSaverAPI>;
using MaterialShaderCookerPlugin = BuiltinPlugin<AssetCookerAPI>;

AssetLoaderAPI MaterialShaderAsset::loader()
{
    static Own<MaterialShaderLoaderPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<MaterialShaderLoaderPlugin>(
            lyra::matshader::loader::create,
            lyra::matshader::loader::prepare,
            lyra::matshader::loader::cleanup);
    return *PLUGIN->get_api();
}

AssetSaverAPI MaterialShaderAsset::saver()
{
    static Own<MaterialShaderSaverPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<MaterialShaderSaverPlugin>(
            lyra::matshader::saver::create,
            lyra::matshader::saver::prepare,
            lyra::matshader::saver::cleanup);
    return *PLUGIN->get_api();
}

AssetCookerAPI MaterialShaderAsset::cooker()
{
    static Own<MaterialShaderCookerPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<MaterialShaderCookerPlugin>(
            lyra::matshader::cooker::create,
            lyra::matshader::cooker::prepare,
            lyra::matshader::cooker::cleanup);
    return *PLUGIN->get_api();
}
