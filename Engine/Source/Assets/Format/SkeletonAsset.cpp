#include <fstream>
#include <cstring>

#include <Lyra/Utilities/Logger.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>

using namespace lyra;

struct BinaryReader
{
    const Vector<ubyte>& data;
    usize                offset = 0;

    bool read_raw(void* dst, usize size)
    {
        if (offset + size > data.size()) return false;
        std::memcpy(dst, data.data() + offset, size);
        offset += size;
        return true;
    }

    template <typename T>
    bool read(T& dst)
    {
        return read_raw(&dst, sizeof(T));
    }

    bool read_string(String& dst)
    {
        uint len = 0;
        if (!read(len)) return false;
        dst.resize(len);
        if (len > 0 && !read_raw(dst.data(), len)) return false;
        return true;
    }
};

struct BinaryWriter
{
    std::ofstream& out;

    template <typename T>
    void write(const T& src)
    {
        out.write(reinterpret_cast<const char*>(&src), sizeof(T));
    }

    void write_string(const String& src)
    {
        uint len = static_cast<uint>(src.size());
        write(len);
        if (len > 0) {
            out.write(src.data(), static_cast<std::streamsize>(len));
        }
    }
};

static Logger get_logger()
{
    static Logger logger = create_logger("SkeletonAsset", LogLevel::trace);
    return logger;
}

static void skel_configure(const AssetConfigContext&)
{
}

static void* skel_load(FileLoader* loader, FSPath path)
{
    if (!loader || !path) return nullptr;

    auto read_res = loader->read<ubyte>(path);
    if (!read_res || read_res->empty()) {
        get_logger()->error("failed to read skeleton file: {}", path);
        return nullptr;
    }
    const Vector<ubyte>& content = *read_res;

    BinaryReader reader{content};
    uint         magic   = 0;
    uint         version = 0;
    if (!reader.read(magic) || !reader.read(version)) return nullptr;
    if (magic != SkeletonAsset::SKELETON_MAGIC || version != SkeletonAsset::SKELETON_ASSET_VERSION) {
        get_logger()->error("invalid skeleton header: {}", path);
        return nullptr;
    }

    uint bone_count = 0;
    if (!reader.read(bone_count)) return nullptr;

    auto* asset = new SkeletonAsset();
    asset->bones.resize(bone_count);
    for (uint i = 0; i < bone_count; ++i) {
        auto& bone = asset->bones[i];
        if (!reader.read_string(bone.name) ||
            !reader.read(bone.parent) ||
            !reader.read(bone.bind_translation) ||
            !reader.read(bone.bind_rotation) ||
            !reader.read(bone.bind_scale) ||
            !reader.read(bone.inverse_bind_matrix)) {
            delete asset;
            return nullptr;
        }
    }

    return asset;
}

static void skel_unload(void* data)
{
    delete static_cast<SkeletonAsset*>(data);
}

static uint skel_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".skel";
    }
    return 1;
}

static bool skel_save(const void* data, OSPath path)
{
    if (!data || !path) return false;
    const auto* asset = static_cast<const SkeletonAsset*>(data);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        get_logger()->error("failed to open skeleton file for writing: {}", path);
        return false;
    }

    BinaryWriter writer{out};
    writer.write(SkeletonAsset::SKELETON_MAGIC);
    writer.write(SkeletonAsset::SKELETON_ASSET_VERSION);
    uint bone_count = static_cast<uint>(asset->bones.size());
    writer.write(bone_count);

    for (const auto& bone : asset->bones) {
        writer.write_string(bone.name);
        writer.write(bone.parent);
        writer.write(bone.bind_translation);
        writer.write(bone.bind_rotation);
        writer.write(bone.bind_scale);
        writer.write(bone.inverse_bind_matrix);
    }

    return out.good();
}

static uint skel_saver_extensions(CString* extensions)
{
    return skel_extensions(extensions);
}

AssetLoaderAPI SkeletonAsset::loader()
{
    AssetLoaderAPI api{};
    api.configure                = skel_configure;
    api.load                     = skel_load;
    api.unload                   = skel_unload;
    api.get_supported_extensions = skel_extensions;
    return api;
}

AssetSaverAPI SkeletonAsset::saver()
{
    AssetSaverAPI api{};
    api.configure                = skel_configure;
    api.save                     = skel_save;
    api.get_supported_extensions = skel_saver_extensions;
    return api;
}
