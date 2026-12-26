#include <fstream>

#include <Lyra/Assets.hpp>
#include <Lyra/Utilities.hpp>
#include <Lyra/FileSystem.hpp>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("GaussianSplat", LogLevel::trace);
    return logger;
}

struct GsplatHeader
{
    uint    magic       = GaussianSplatAsset::GSPLAT_MAGIC;
    uint    version     = GaussianSplatAsset::GSPLAT_ASSET_VERSION;
    uint    splat_count = 0;
    uint    sh_degree   = 0;
    Vector3 min_bounds  = Vector3(0.0f);
    Vector3 max_bounds  = Vector3(0.0f);
    uint    sh_rest_f4  = 0;
    uint    reserved    = 0;
};

static void* load_gsplat_asset(FileLoader* vfs, FSPath path)
{
    if (!vfs || !path) {
        return nullptr;
    }

    auto content = vfs->read<ubyte>(path);
    if (!content || content->size() < sizeof(GsplatHeader)) {
        get_logger()->error("Failed to open cooked GaussianSplat asset: {}", path);
        return nullptr;
    }

    const ubyte* ptr   = content->data();
    const usize  total = content->size();

    GsplatHeader hdr{};
    std::memcpy(&hdr, ptr, sizeof(GsplatHeader));
    usize offset = sizeof(GsplatHeader);

    if (hdr.magic != GaussianSplatAsset::GSPLAT_MAGIC || hdr.version != GaussianSplatAsset::GSPLAT_ASSET_VERSION) {
        get_logger()->error("Invalid GaussianSplat asset magic/version: {}", path);
        return nullptr;
    }

    auto asset       = std::make_unique<GaussianSplatAsset>();
    asset->sh_degree = std::min(hdr.sh_degree, GAUSSIAN_SPLAT_MAX_SH_DEGREE);
    asset->bounds    = Bounds3D(hdr.min_bounds, hdr.max_bounds);
    asset->splats.resize(hdr.splat_count);
    asset->sh_rest.resize(hdr.sh_rest_f4);

    if (hdr.splat_count > 0u) {
        const usize splat_bytes = static_cast<usize>(hdr.splat_count) * sizeof(GPUGaussianSplat);
        if (offset + splat_bytes > total) {
            get_logger()->error("Truncated splat payload in {}", path);
            return nullptr;
        }
        std::memcpy(asset->splats.data(), ptr + offset, splat_bytes);
        offset += splat_bytes;
    }

    if (hdr.sh_rest_f4 > 0u) {
        const usize sh_bytes = static_cast<usize>(hdr.sh_rest_f4) * sizeof(Vector4);
        if (offset + sh_bytes > total) {
            get_logger()->error("Truncated SH rest payload in {}", path);
            return nullptr;
        }
        std::memcpy(asset->sh_rest.data(), ptr + offset, sh_bytes);
        offset += sh_bytes;
    }

    return asset.release();
}

static void unload_gsplat_asset(void* ptr)
{
    delete static_cast<GaussianSplatAsset*>(ptr);
}

static bool save_gsplat_asset(const void* in_asset, OSPath path)
{
    if (!in_asset || !path) {
        return false;
    }

    auto            asset = static_cast<const GaussianSplatAsset*>(in_asset);
    Path            out_path(path);
    std::error_code ec;
    fs::create_directories(out_path.parent_path(), ec);

    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        get_logger()->error("Failed to open output GaussianSplat file: {}", out_path.string());
        return false;
    }

    GsplatHeader hdr{};
    hdr.splat_count = static_cast<uint>(asset->splats.size());
    hdr.sh_degree   = std::min(asset->sh_degree, GAUSSIAN_SPLAT_MAX_SH_DEGREE);
    hdr.min_bounds  = asset->bounds.min;
    hdr.max_bounds  = asset->bounds.max;
    hdr.sh_rest_f4  = static_cast<uint>(asset->sh_rest.size());

    out.write(reinterpret_cast<const char*>(&hdr), sizeof(GsplatHeader));
    if (!asset->splats.empty()) {
        out.write(reinterpret_cast<const char*>(asset->splats.data()), static_cast<std::streamsize>(asset->splats.size() * sizeof(GPUGaussianSplat)));
    }
    if (!asset->sh_rest.empty()) {
        out.write(reinterpret_cast<const char*>(asset->sh_rest.data()), static_cast<std::streamsize>(asset->sh_rest.size() * sizeof(Vector4)));
    }

    return out.good();
}

static uint get_gsplat_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".gsplat";
    }
    return 1;
}

namespace lyra::gsplat::loader
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetLoaderAPI create()
    {
        auto api                     = AssetLoaderAPI{};
        api.load                     = load_gsplat_asset;
        api.unload                   = unload_gsplat_asset;
        api.get_supported_extensions = get_gsplat_extensions;
        return api;
    }
} // namespace lyra::gsplat::loader

namespace lyra::gsplat::saver
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetSaverAPI create()
    {
        auto api = AssetSaverAPI{};
        api.save = save_gsplat_asset;
        return api;
    }
} // namespace lyra::gsplat::saver
