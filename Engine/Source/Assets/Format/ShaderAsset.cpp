#include <cstring>
#include <fstream>

#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Assets/Format/ShaderAsset.h>

using namespace lyra;

namespace
{
    struct BinaryWriter
    {
        Vector<uint8_t> buffer;

        template <typename T>
        void write(const T& value)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
            buffer.insert(buffer.end(), bytes, bytes + sizeof(T));
        }

        void write_bytes(const void* data, usize size)
        {
            if (size == 0) return;
            const auto* bytes = reinterpret_cast<const uint8_t*>(data);
            buffer.insert(buffer.end(), bytes, bytes + size);
        }

        void write_string(StringView str)
        {
            uint32_t len = static_cast<uint32_t>(str.size());
            write(len);
            write_bytes(str.data(), len);
        }
    };

    struct BinaryReader
    {
        const uint8_t* data = nullptr;
        usize          size = 0;
        usize          pos  = 0;

        template <typename T>
        bool read(T& out)
        {
            if (pos + sizeof(T) > size) return false;
            std::memcpy(&out, data + pos, sizeof(T));
            pos += sizeof(T);
            return true;
        }

        bool read_bytes(void* out, usize count)
        {
            if (pos + count > size) return false;
            if (count > 0) {
                std::memcpy(out, data + pos, count);
                pos += count;
            }
            return true;
        }

        bool read_string(String& out)
        {
            uint32_t len = 0;
            if (!read(len)) return false;
            if (pos + len > size) return false;
            out.assign(reinterpret_cast<const char*>(data + pos), len);
            pos += len;
            return true;
        }
    };

    void write_layout_entry(BinaryWriter& w, const GPUBindGroupLayoutEntry& entry)
    {
        w.write(static_cast<uint32_t>(entry.type));
        w.write(entry.binding);
        w.write(entry.visibility.value);
        w.write(entry.count);

        switch (entry.type) {
            case GPUResourceType::BUFFER:
                w.write(static_cast<uint32_t>(entry.buffer.type));
                w.write(static_cast<uint8_t>(entry.buffer.has_dynamic_offset ? 1 : 0));
                w.write(entry.buffer.min_binding_size);
                break;
            case GPUResourceType::SAMPLER:
                w.write(static_cast<uint32_t>(entry.sampler.type));
                break;
            case GPUResourceType::TEXTURE:
                w.write(static_cast<uint32_t>(entry.texture.sample_type));
                w.write(static_cast<uint32_t>(entry.texture.view_dimension));
                w.write(static_cast<uint8_t>(entry.texture.multisampled ? 1 : 0));
                break;
            case GPUResourceType::STORAGE_TEXTURE:
                w.write(static_cast<uint32_t>(entry.storage_texture.access));
                w.write(static_cast<uint32_t>(entry.storage_texture.format));
                w.write(static_cast<uint32_t>(entry.storage_texture.view_dimension));
                break;
            case GPUResourceType::ACCELERATION_STRUCTURE:
                w.write(static_cast<uint8_t>(entry.bvh.vertex_return ? 1 : 0));
                break;
        }
    }

    bool read_layout_entry(BinaryReader& r, GPUBindGroupLayoutEntry& entry)
    {
        uint32_t type_val = 0;
        if (!r.read(type_val)) return false;
        entry.type = static_cast<GPUResourceType>(type_val);

        if (!r.read(entry.binding)) return false;
        if (!r.read(entry.visibility.value)) return false;
        if (!r.read(entry.count)) return false;

        switch (entry.type) {
            case GPUResourceType::BUFFER:
            {
                uint32_t btype   = 0;
                uint8_t  dynamic = 0;
                if (!r.read(btype) || !r.read(dynamic) || !r.read(entry.buffer.min_binding_size)) return false;
                entry.buffer.type               = static_cast<GPUBufferBindingType>(btype);
                entry.buffer.has_dynamic_offset = dynamic != 0;
                return true;
            }
            case GPUResourceType::SAMPLER:
            {
                uint32_t stype = 0;
                if (!r.read(stype)) return false;
                entry.sampler.type = static_cast<GPUSamplerBindingType>(stype);
                return true;
            }
            case GPUResourceType::TEXTURE:
            {
                uint32_t sample_type = 0;
                uint32_t view_dim    = 0;
                uint8_t  ms          = 0;
                if (!r.read(sample_type) || !r.read(view_dim) || !r.read(ms)) return false;
                entry.texture.sample_type    = static_cast<GPUTextureSampleType>(sample_type);
                entry.texture.view_dimension = static_cast<GPUTextureViewDimension>(view_dim);
                entry.texture.multisampled   = ms != 0;
                return true;
            }
            case GPUResourceType::STORAGE_TEXTURE:
            {
                uint32_t access   = 0;
                uint32_t format   = 0;
                uint32_t view_dim = 0;
                if (!r.read(access) || !r.read(format) || !r.read(view_dim)) return false;
                entry.storage_texture.access         = static_cast<GPUStorageTextureAccess>(access);
                entry.storage_texture.format         = static_cast<GPUTextureFormat>(format);
                entry.storage_texture.view_dimension = static_cast<GPUTextureViewDimension>(view_dim);
                return true;
            }
            case GPUResourceType::ACCELERATION_STRUCTURE:
            {
                uint8_t vr = 0;
                if (!r.read(vr)) return false;
                entry.bvh.vertex_return = vr != 0;
                return true;
            }
        }
        return false;
    }
} // namespace

bool ShaderAsset::valid() const
{
    if (entries.empty()) return false;
    for (const auto& e : entries) {
        if (e.entry_point.empty() || e.bytecode.empty()) return false;
    }
    return true;
}

Optional<ShaderBlob> ShaderAsset::find_blob(StringView entry_point) const
{
    for (const auto& e : entries) {
        if (e.entry_point == entry_point) {
            return ShaderBlob{
                .data = const_cast<uint8_t*>(e.bytecode.data()),
                .size = static_cast<uint>(e.bytecode.size()),
            };
        }
    }
    return std::nullopt;
}

Vector<uint8_t> ShaderAsset::serialize_binary() const
{
    BinaryWriter w;
    w.write(MAGIC);
    w.write(VERSION);
    w.write(static_cast<uint32_t>(target));
    w.write(static_cast<uint32_t>(immediate_size));
    w.write(static_cast<uint32_t>(entries.size()));
    w.write(static_cast<uint32_t>(bind_group_layouts.size()));

    for (const auto& entry : entries) {
        w.write_string(entry.entry_point);
        uint32_t byte_len = static_cast<uint32_t>(entry.bytecode.size());
        w.write(byte_len);
        w.write_bytes(entry.bytecode.data(), byte_len);
    }

    for (const auto& layout : bind_group_layouts) {
        w.write_string(layout.label);
        uint32_t count = static_cast<uint32_t>(layout.entries.size());
        w.write(count);
        for (const auto& bgl_entry : layout.entries) {
            write_layout_entry(w, bgl_entry);
        }
    }

    return std::move(w.buffer);
}

Result<ShaderAsset> ShaderAsset::deserialize_binary(const uint8_t* data, usize size)
{
    if (!data || size < sizeof(uint32_t) * 6) {
        return tl::make_unexpected("ShaderAsset: buffer too small");
    }

    BinaryReader r{data, size, 0};
    uint32_t     magic        = 0;
    uint32_t     version      = 0;
    uint32_t     target_val   = 0;
    uint32_t     imm_size     = 0;
    uint32_t     entry_count  = 0;
    uint32_t     layout_count = 0;

    if (!r.read(magic) || !r.read(version) || !r.read(target_val) ||
        !r.read(imm_size) || !r.read(entry_count) || !r.read(layout_count)) {
        return tl::make_unexpected("ShaderAsset: failed to read header");
    }

    if (magic != MAGIC) {
        return tl::make_unexpected("ShaderAsset: invalid magic header");
    }
    if (version != VERSION) {
        return tl::make_unexpected("ShaderAsset: unsupported format version");
    }

    ShaderAsset asset{};
    asset.target         = static_cast<CompileTarget>(target_val);
    asset.immediate_size = imm_size;
    asset.entries.resize(entry_count);

    for (uint32_t i = 0; i < entry_count; ++i) {
        if (!r.read_string(asset.entries[i].entry_point)) {
            return tl::make_unexpected("ShaderAsset: failed to read entry point name");
        }
        uint32_t byte_len = 0;
        if (!r.read(byte_len) || r.pos + byte_len > r.size) {
            return tl::make_unexpected("ShaderAsset: invalid bytecode length");
        }
        asset.entries[i].bytecode.resize(byte_len);
        if (!r.read_bytes(asset.entries[i].bytecode.data(), byte_len)) {
            return tl::make_unexpected("ShaderAsset: failed to read bytecode");
        }
    }

    asset.bind_group_layouts.resize(layout_count);
    for (uint32_t i = 0; i < layout_count; ++i) {
        if (!r.read_string(asset.bind_group_layouts[i].label)) {
            return tl::make_unexpected("ShaderAsset: failed to read bind group label");
        }
        uint32_t count = 0;
        if (!r.read(count)) {
            return tl::make_unexpected("ShaderAsset: failed to read bind group entry count");
        }
        asset.bind_group_layouts[i].entries.resize(count);
        for (uint32_t j = 0; j < count; ++j) {
            if (!read_layout_entry(r, asset.bind_group_layouts[i].entries[j])) {
                return tl::make_unexpected("ShaderAsset: failed to read bind group entry");
            }
        }
    }

    return asset;
}

Result<ShaderAsset> ShaderAsset::deserialize_binary(View<uint8_t> bytes)
{
    return deserialize_binary(bytes.data(), bytes.size());
}

// ==============================================================================
// asset pipeline integration (loader, saver, cooker)
// ==============================================================================

static void* load_shader_asset(FileLoader* loader, FSPath path)
{
    if (!loader) return new ShaderAsset{};
    auto content = loader->read<uint8_t>(path);
    if (!content || content->empty()) {
        return new ShaderAsset{};
    }
    auto parsed = ShaderAsset::deserialize_binary(content->data(), content->size());
    if (!parsed) {
        return new ShaderAsset{};
    }
    return new ShaderAsset(std::move(*parsed));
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

AssetLoaderAPI ShaderAsset::loader()
{
    auto api      = AssetLoaderAPI{};
    api.configure = nullptr;
    api.load      = load_shader_asset;
    api.unload    = [](void* asset) {
        delete reinterpret_cast<ShaderAsset*>(asset);
    };
    api.get_supported_extensions = get_shader_extensions;
    return api;
}

AssetCookerAPI ShaderAsset::cooker()
{
    auto api                     = AssetCookerAPI{};
    api.configure                = nullptr;
    api.process                  = shader_process;
    api.get_supported_extensions = get_shader_extensions;
    return api;
}

AssetSaverAPI ShaderAsset::saver()
{
    auto api                     = AssetSaverAPI{};
    api.configure                = nullptr;
    api.save                     = save_shader_asset;
    api.get_supported_extensions = get_shader_extensions;
    return api;
}
