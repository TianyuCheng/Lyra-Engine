#include <fstream>

#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Assets/Format/ShaderAsset.h>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("Shader", LogLevel::trace);
    return logger;
}

static void* load_shader_asset(FileLoader* loader, FSPath path)
{
    if (!loader) return new ShaderAsset{};
    auto content = loader->read<ubyte>(path);
    if (!content || content->empty()) {
        return new ShaderAsset{};
    }
    auto parsed = ShaderAsset::deserialize_binary(content->data(), content->size());
    if (!parsed) {
        return new ShaderAsset{};
    }
    return new ShaderAsset(std::move(*parsed));
}

static void unload_shader_asset(void* asset)
{
    delete reinterpret_cast<ShaderAsset*>(asset);
}

static uint get_shader_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".shader";
    }
    return 1;
}

static bool shader_process(JSON& metadata, OSPath source_path, OSPath)
{
    metadata["path"] = reinterpret_cast<CString>(source_path);
    return true;
}

static bool save_shader_asset(const void* raw_asset, OSPath path)
{
    const auto asset = reinterpret_cast<const ShaderAsset*>(raw_asset);
    if (!asset) return false;

    auto bytes = asset->serialize_binary();

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) return false;

    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file.close();
    return !file.fail();
}

namespace lyra::shader::loader
{
    void prepare()
    {
        get_logger()->set_level(parse_log_level_from_env("LYRA_SHADER_VERBOSITY"));
    }

    void cleanup() {}

    AssetLoaderAPI create()
    {
        auto api                     = AssetLoaderAPI{};
        api.configure                = nullptr;
        api.load                     = load_shader_asset;
        api.unload                   = unload_shader_asset;
        api.get_supported_extensions = get_shader_extensions;
        return api;
    }
} // namespace lyra::shader::loader

namespace lyra::shader::saver
{
    void prepare() {}
    void cleanup() {}

    AssetSaverAPI create()
    {
        auto api                     = AssetSaverAPI{};
        api.configure                = nullptr;
        api.save                     = save_shader_asset;
        api.get_supported_extensions = get_shader_extensions;
        return api;
    }
} // namespace lyra::shader::saver

namespace lyra::shader::cooker
{
    void prepare() {}
    void cleanup() {}

    AssetCookerAPI create()
    {
        auto api                     = AssetCookerAPI{};
        api.configure                = nullptr;
        api.process                  = shader_process;
        api.get_supported_extensions = get_shader_extensions;
        return api;
    }
} // namespace lyra::shader::cooker
