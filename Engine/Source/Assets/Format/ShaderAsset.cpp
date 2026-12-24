#include <Lyra/Assets/Format/ShaderAsset.h>

#include <Lyra/Utilities/Binary.h>
#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Plugin.h>

using namespace lyra;

// forward declarations for inlined plugins
FORWARD_DECLARE_API(lyra::shader::loader, AssetLoaderAPI)
FORWARD_DECLARE_API(lyra::shader::saver, AssetSaverAPI)
FORWARD_DECLARE_API(lyra::shader::cooker, AssetCookerAPI)

using ShaderLoaderPlugin = BuiltinPlugin<AssetLoaderAPI>;
using ShaderSaverPlugin  = BuiltinPlugin<AssetSaverAPI>;
using ShaderCookerPlugin = BuiltinPlugin<AssetCookerAPI>;

static void write_layout_entry(BinaryWriter& w, const GPUBindGroupLayoutEntry& entry)
{
    w.write(static_cast<uint>(entry.type));
    w.write(entry.binding);
    w.write(entry.visibility.value);
    w.write(entry.count);

    switch (entry.type) {
        case GPUResourceType::BUFFER:
            w.write(static_cast<uint>(entry.buffer.type));
            w.write(static_cast<ubyte>(entry.buffer.has_dynamic_offset ? 1 : 0));
            w.write(entry.buffer.min_binding_size);
            break;
        case GPUResourceType::SAMPLER:
            w.write(static_cast<uint>(entry.sampler.type));
            break;
        case GPUResourceType::TEXTURE:
            w.write(static_cast<uint>(entry.texture.sample_type));
            w.write(static_cast<uint>(entry.texture.view_dimension));
            w.write(static_cast<ubyte>(entry.texture.multisampled ? 1 : 0));
            break;
        case GPUResourceType::STORAGE_TEXTURE:
            w.write(static_cast<uint>(entry.storage_texture.access));
            w.write(static_cast<uint>(entry.storage_texture.format));
            w.write(static_cast<uint>(entry.storage_texture.view_dimension));
            break;
        case GPUResourceType::ACCELERATION_STRUCTURE:
            w.write(static_cast<ubyte>(entry.bvh.vertex_return ? 1 : 0));
            break;
    }
}

static bool read_layout_entry(BinaryReader& r, GPUBindGroupLayoutEntry& entry)
{
    uint type_val = 0;
    if (!r.read(type_val)) return false;
    entry.type = static_cast<GPUResourceType>(type_val);

    if (!r.read(entry.binding)) return false;
    if (!r.read(entry.visibility.value)) return false;
    if (!r.read(entry.count)) return false;

    switch (entry.type) {
        case GPUResourceType::BUFFER:
        {
            uint  btype   = 0;
            ubyte dynamic = 0;
            if (!r.read(btype) || !r.read(dynamic) || !r.read(entry.buffer.min_binding_size)) return false;
            entry.buffer.type               = static_cast<GPUBufferBindingType>(btype);
            entry.buffer.has_dynamic_offset = dynamic != 0;
            return true;
        }
        case GPUResourceType::SAMPLER:
        {
            uint stype = 0;
            if (!r.read(stype)) return false;
            entry.sampler.type = static_cast<GPUSamplerBindingType>(stype);
            return true;
        }
        case GPUResourceType::TEXTURE:
        {
            uint  sample_type = 0;
            uint  view_dim    = 0;
            ubyte ms          = 0;
            if (!r.read(sample_type) || !r.read(view_dim) || !r.read(ms)) return false;
            entry.texture.sample_type    = static_cast<GPUTextureSampleType>(sample_type);
            entry.texture.view_dimension = static_cast<GPUTextureViewDimension>(view_dim);
            entry.texture.multisampled   = ms != 0;
            return true;
        }
        case GPUResourceType::STORAGE_TEXTURE:
        {
            uint access   = 0;
            uint format   = 0;
            uint view_dim = 0;
            if (!r.read(access) || !r.read(format) || !r.read(view_dim)) return false;
            entry.storage_texture.access         = static_cast<GPUStorageTextureAccess>(access);
            entry.storage_texture.format         = static_cast<GPUTextureFormat>(format);
            entry.storage_texture.view_dimension = static_cast<GPUTextureViewDimension>(view_dim);
            return true;
        }
        case GPUResourceType::ACCELERATION_STRUCTURE:
        {
            ubyte vr = 0;
            if (!r.read(vr)) return false;
            entry.bvh.vertex_return = vr != 0;
            return true;
        }
    }
    return false;
}

static void write_shader_entry(BinaryWriter& w, const ShaderEntryBlob& entry)
{
    w.write_string(entry.entry_point);
    uint byte_len = static_cast<uint>(entry.bytecode.size());
    w.write(byte_len);
    w.write_bytes(entry.bytecode.data(), byte_len);
}

static Result<void> read_shader_entry(BinaryReader& r, ShaderEntryBlob& entry)
{
    if (!r.read_string(entry.entry_point)) {
        return tl::make_unexpected("ShaderAsset: failed to read entry point name");
    }
    uint byte_len = 0;
    if (!r.read(byte_len) || byte_len > r.remaining()) {
        return tl::make_unexpected("ShaderAsset: invalid bytecode length");
    }
    entry.bytecode.resize(byte_len);
    if (!r.read_bytes(entry.bytecode.data(), byte_len)) {
        return tl::make_unexpected("ShaderAsset: failed to read bytecode");
    }
    return {};
}

static void write_bind_group_layout(BinaryWriter& w, const ShaderBindGroupLayoutInfo& layout)
{
    w.write_string(layout.label);
    w.write(static_cast<uint>(layout.entries.size()));
    for (const auto& bgl_entry : layout.entries) {
        write_layout_entry(w, bgl_entry);
    }
}

static Result<void> read_bind_group_layout(BinaryReader& r, ShaderBindGroupLayoutInfo& layout)
{
    if (!r.read_string(layout.label)) {
        return tl::make_unexpected("ShaderAsset: failed to read bind group label");
    }
    uint count = 0;
    if (!r.read(count)) {
        return tl::make_unexpected("ShaderAsset: failed to read bind group entry count");
    }
    layout.entries.resize(count);
    for (uint i = 0; i < count; ++i) {
        if (!read_layout_entry(r, layout.entries[i])) {
            return tl::make_unexpected("ShaderAsset: failed to read bind group entry");
        }
    }
    return {};
}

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
                .data = const_cast<ubyte*>(e.bytecode.data()),
                .size = static_cast<uint>(e.bytecode.size()),
            };
        }
    }
    return std::nullopt;
}

Vector<ubyte> ShaderAsset::serialize_binary() const
{
    BinaryWriter w;
    w.write(MAGIC);
    w.write(VERSION);
    w.write(static_cast<uint>(target));
    w.write(static_cast<uint>(immediate_size));
    w.write(static_cast<uint>(entries.size()));
    w.write(static_cast<uint>(bind_group_layouts.size()));
    w.write(static_cast<uint>(vertex_inputs.size()));

    for (const auto& entry : entries) {
        write_shader_entry(w, entry);
    }

    for (const auto& layout : bind_group_layouts) {
        write_bind_group_layout(w, layout);
    }

    for (const auto& input : vertex_inputs) {
        w.write_string(input.name);
        w.write_string(input.semantic);
        w.write(static_cast<uint>(input.format));
        w.write(input.location);
    }

    return std::move(w.buffer);
}

Result<ShaderAsset> ShaderAsset::deserialize_binary(const ubyte* data, usize size)
{
    if (!data || size < sizeof(uint) * 7) {
        return tl::make_unexpected("ShaderAsset: buffer too small");
    }

    BinaryReader r{data, size, 0};
    uint         magic        = 0;
    uint         version      = 0;
    uint         target_val   = 0;
    uint         imm_size     = 0;
    uint         entry_count  = 0;
    uint         layout_count = 0;
    uint         input_count  = 0;

    if (!r.read(magic) || !r.read(version) || !r.read(target_val) ||
        !r.read(imm_size) || !r.read(entry_count) || !r.read(layout_count) || !r.read(input_count)) {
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
    for (uint i = 0; i < entry_count; ++i) {
        auto res = read_shader_entry(r, asset.entries[i]);
        if (!res) return tl::make_unexpected(res.error());
    }

    asset.bind_group_layouts.resize(layout_count);
    for (uint i = 0; i < layout_count; ++i) {
        auto res = read_bind_group_layout(r, asset.bind_group_layouts[i]);
        if (!res) return tl::make_unexpected(res.error());
    }

    for (uint i = 0; i < input_count; ++i) {
        ShaderVertexInput input{};
        uint              format = 0;
        if (!r.read_string(input.name) || !r.read_string(input.semantic) || !r.read(format) || !r.read(input.location)) {
            return tl::make_unexpected("ShaderAsset: failed to read vertex input");
        }
        input.format = static_cast<GPUVertexFormat>(format);
        asset.vertex_inputs.push_back(std::move(input));
    }

    return asset;
}

Result<ShaderAsset> ShaderAsset::deserialize_binary(View<ubyte> bytes)
{
    return deserialize_binary(bytes.data(), bytes.size());
}

// ==============================================================================
// asset pipeline integration (loader, saver, cooker)
// ==============================================================================

AssetLoaderAPI ShaderAsset::loader()
{
    static Own<ShaderLoaderPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<ShaderLoaderPlugin>(
            lyra::shader::loader::create,
            lyra::shader::loader::prepare,
            lyra::shader::loader::cleanup);
    return *PLUGIN->get_api();
}

AssetSaverAPI ShaderAsset::saver()
{
    static Own<ShaderSaverPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<ShaderSaverPlugin>(
            lyra::shader::saver::create,
            lyra::shader::saver::prepare,
            lyra::shader::saver::cleanup);
    return *PLUGIN->get_api();
}

AssetCookerAPI ShaderAsset::cooker()
{
    static Own<ShaderCookerPlugin> PLUGIN;
    if (!PLUGIN)
        PLUGIN = std::make_unique<ShaderCookerPlugin>(
            lyra::shader::cooker::create,
            lyra::shader::cooker::prepare,
            lyra::shader::cooker::cleanup);
    return *PLUGIN->get_api();
}
