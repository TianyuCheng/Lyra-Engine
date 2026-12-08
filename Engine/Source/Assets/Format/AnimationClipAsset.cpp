#include <fstream>
#include <cstring>

#include <Lyra/Utilities/Logger.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>

using namespace lyra;

struct AnimReader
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

    template <typename T>
    bool read_track(AnimationTrack<T>& track)
    {
        if (!read(track.interpolation)) return false;
        uint time_count = 0;
        if (!read(time_count)) return false;
        track.times.resize(time_count);
        if (time_count > 0 && !read_raw(track.times.data(), time_count * sizeof(float))) return false;

        uint val_count = 0;
        if (!read(val_count)) return false;
        track.values.resize(val_count);
        if (val_count > 0 && !read_raw(track.values.data(), val_count * sizeof(T))) return false;
        return true;
    }
};

struct AnimWriter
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

    template <typename T>
    void write_track(const AnimationTrack<T>& track)
    {
        write(track.interpolation);
        uint time_count = static_cast<uint>(track.times.size());
        write(time_count);
        if (time_count > 0) {
            out.write(reinterpret_cast<const char*>(track.times.data()), static_cast<std::streamsize>(time_count * sizeof(float)));
        }

        uint val_count = static_cast<uint>(track.values.size());
        write(val_count);
        if (val_count > 0) {
            out.write(reinterpret_cast<const char*>(track.values.data()), static_cast<std::streamsize>(val_count * sizeof(T)));
        }
    }
};

static Logger get_logger()
{
    static Logger logger = create_logger("AnimationClipAsset", LogLevel::trace);
    return logger;
}

static void anim_configure(const AssetConfigContext&)
{
}

static void* anim_load(FileLoader* loader, FSPath path)
{
    if (!loader || !path) return nullptr;

    auto read_res = loader->read<ubyte>(path);
    if (!read_res || read_res->empty()) {
        get_logger()->error("failed to read animation clip file: {}", path);
        return nullptr;
    }
    const Vector<ubyte>& content = *read_res;

    AnimReader reader{content};
    uint       magic   = 0;
    uint       version = 0;
    if (!reader.read(magic) || !reader.read(version)) return nullptr;
    if (magic != AnimationClipAsset::ANIM_MAGIC || version != AnimationClipAsset::ANIM_ASSET_VERSION) {
        get_logger()->error("invalid animation clip header: {}", path);
        return nullptr;
    }

    auto* asset = new AnimationClipAsset();
    if (!reader.read_string(asset->clip_name) || !reader.read(asset->duration)) {
        delete asset;
        return nullptr;
    }

    uint channel_count = 0;
    if (!reader.read(channel_count)) {
        delete asset;
        return nullptr;
    }

    asset->channels.resize(channel_count);
    for (uint i = 0; i < channel_count; ++i) {
        auto& ch = asset->channels[i];
        if (!reader.read_string(ch.target_bone) ||
            !reader.read_track(ch.translation) ||
            !reader.read_track(ch.rotation) ||
            !reader.read_track(ch.scale)) {
            delete asset;
            return nullptr;
        }
    }

    return asset;
}

static void anim_unload(void* data)
{
    delete static_cast<AnimationClipAsset*>(data);
}

static uint anim_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".anim";
    }
    return 1;
}

static bool anim_save(const void* data, OSPath path)
{
    if (!data || !path) return false;
    const auto* asset = static_cast<const AnimationClipAsset*>(data);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        get_logger()->error("failed to open animation clip file for writing: {}", path);
        return false;
    }

    AnimWriter writer{out};
    writer.write(AnimationClipAsset::ANIM_MAGIC);
    writer.write(AnimationClipAsset::ANIM_ASSET_VERSION);
    writer.write_string(asset->clip_name);
    writer.write(asset->duration);

    uint channel_count = static_cast<uint>(asset->channels.size());
    writer.write(channel_count);
    for (const auto& ch : asset->channels) {
        writer.write_string(ch.target_bone);
        writer.write_track(ch.translation);
        writer.write_track(ch.rotation);
        writer.write_track(ch.scale);
    }

    return out.good();
}

static uint anim_saver_extensions(CString* extensions)
{
    return anim_extensions(extensions);
}

AssetLoaderAPI AnimationClipAsset::loader()
{
    AssetLoaderAPI api{};
    api.configure                = anim_configure;
    api.load                     = anim_load;
    api.unload                   = anim_unload;
    api.get_supported_extensions = anim_extensions;
    return api;
}

AssetSaverAPI AnimationClipAsset::saver()
{
    AssetSaverAPI api{};
    api.configure                = anim_configure;
    api.save                     = anim_save;
    api.get_supported_extensions = anim_saver_extensions;
    return api;
}
