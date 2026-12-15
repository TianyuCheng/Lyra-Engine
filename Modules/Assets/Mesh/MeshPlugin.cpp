#include <fstream>

// library headers
#include <Lyra/Assets.hpp>
#include <Lyra/Utilities.hpp>
#include <Lyra/FileSystem.hpp>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("Mesh", LogLevel::trace);
    return logger;
}

struct ChunkHeader
{
    uint type;
    uint size;
};

struct MeshReader
{
    const Vector<ubyte>& content;
    usize&               offset;

    bool read_raw(void* dest, usize size)
    {
        if (offset + size > content.size()) return false;
        memcpy(dest, content.data() + offset, size);
        offset += size;
        return true;
    }

    template <typename T>
    bool read(T& dest)
    {
        return read_raw(&dest, sizeof(T));
    }
};

static bool read_bbox_chunk(MeshReader& reader, MeshAsset* asset)
{
    if (!reader.read(asset->min_bounds)) return false;
    if (!reader.read(asset->max_bounds)) return false;
    return true;
}

static bool read_mesh_attribute(MeshReader& reader, MeshAttribute& attr)
{
    if (!reader.read(attr.semantics)) return false;
    if (!reader.read(attr.format)) return false;
    if (!reader.read(attr.element_count)) return false;

    uint data_size = 0;
    if (!reader.read(data_size)) return false;

    attr.data.resize(data_size);
    if (!reader.read_raw(attr.data.data(), data_size)) return false;

    return true;
}

static bool read_mesh_surface(MeshReader& reader, MeshSurface& surf)
{
    if (!reader.read(surf.slice)) return false;

    AssetID material_id;
    if (!reader.read(material_id)) return false;
    surf.material = AssetHandle<MaterialAsset>(material_id);

    if (!reader.read(surf.min_bounds)) return false;
    if (!reader.read(surf.max_bounds)) return false;
    if (!reader.read(surf.first_meshlet)) return false;
    if (!reader.read(surf.meshlet_count)) return false;

    return true;
}

static bool read_mesh_lod(MeshReader& reader, MeshLOD& lod)
{
    // read attributes
    uint attr_count = 0;
    if (!reader.read(attr_count)) return false;
    lod.attributes.resize(attr_count);
    for (uint i = 0; i < attr_count; ++i) {
        if (!read_mesh_attribute(reader, lod.attributes[i])) return false;
    }

    // read indices
    IndexedTopology indexed;
    if (!reader.read(indexed.index_format)) return false;
    uint index_data_size = 0;
    if (!reader.read(index_data_size)) return false;
    indexed.index_data.resize(index_data_size);
    if (!reader.read_raw(indexed.index_data.data(), index_data_size)) return false;
    lod.topology = std::move(indexed);

    // read surfaces
    uint surface_count = 0;
    if (!reader.read(surface_count)) return false;
    lod.surfaces.resize(surface_count);
    for (uint i = 0; i < surface_count; ++i) {
        if (!read_mesh_surface(reader, lod.surfaces[i])) return false;
    }

    return true;
}

static bool read_lods_chunk(MeshReader& reader, MeshAsset* asset)
{
    uint lod_count = 0;
    if (!reader.read(lod_count)) return false;
    asset->lods.resize(lod_count);
    for (uint i = 0; i < lod_count; ++i) {
        if (!read_mesh_lod(reader, asset->lods[i])) return false;
        asset->lods[i].screen_size = (i == 0) ? 1.0f : (1.0f / static_cast<float>(1u << i));
    }
    return true;
}

static bool read_lodi_chunk(MeshReader& reader, MeshAsset* asset)
{
    uint lod_count = 0;
    if (!reader.read(lod_count)) return false;
    for (uint i = 0; i < lod_count; ++i) {
        float screen_size = 1.0f;
        if (!reader.read(screen_size)) return false;
        if (i < asset->lods.size()) {
            asset->lods[i].screen_size = screen_size;
        }
    }
    return true;
}

static bool read_mshl_chunk(MeshReader& reader, MeshAsset* asset)
{
    uint lod_count = 0;
    if (!reader.read(lod_count)) return false;
    for (uint i = 0; i < lod_count; ++i) {
        if (i >= asset->lods.size()) {
            asset->lods.resize(i + 1);
        }
        auto& lod = asset->lods[i];

        MeshletTopology meshlets;

        uint meshlet_count = 0;
        if (!reader.read(meshlet_count)) return false;
        meshlets.meshlets.resize(meshlet_count);
        if (meshlet_count > 0) {
            if (!reader.read_raw(meshlets.meshlets.data(), meshlet_count * sizeof(MeshletDesc))) return false;
        }

        uint vertex_count = 0;
        if (!reader.read(vertex_count)) return false;
        meshlets.meshlet_vertices.resize(vertex_count);
        if (vertex_count > 0) {
            if (!reader.read_raw(meshlets.meshlet_vertices.data(), vertex_count * sizeof(uint))) return false;
        }

        uint triangle_byte_count = 0;
        if (!reader.read(triangle_byte_count)) return false;
        meshlets.meshlet_triangles.resize(triangle_byte_count);
        if (triangle_byte_count > 0) {
            if (!reader.read_raw(meshlets.meshlet_triangles.data(), triangle_byte_count * sizeof(ubyte))) return false;
        }

        lod.topology = std::move(meshlets);
    }
    return true;
}

static void* load_mesh_asset(FileLoader* loader, FSPath path)
{
    auto content = loader->read<ubyte>(path);
    if (!content || content->empty()) {
        return nullptr;
    }

    auto asset = new MeshAsset();

    usize      offset = 0;
    MeshReader reader{*content, offset};

    // header: magic + version
    uint magic   = 0;
    uint version = 0;

    if (!reader.read(magic) || magic != MeshAsset::MESH_MAGIC) {
        get_logger()->error("failed to load MeshAsset {}: invalid magic", path);
        delete asset;
        return nullptr;
    }

    if (!reader.read(version) || version != MeshAsset::MESH_ASSET_VERSION) {
        get_logger()->error("failed to load MeshAsset {}: unsupported version (found {}, expected {})", path, version, MeshAsset::MESH_ASSET_VERSION);
        delete asset;
        return nullptr;
    }

    // chunk-based parsing
    while (offset < content->size()) {
        ChunkHeader chunk;
        if (!reader.read(chunk)) break;

        usize next_chunk_offset = offset + chunk.size;
        bool  success           = true;

        if (chunk.type == MeshAsset::CHUNK_BBOX) {
            success = read_bbox_chunk(reader, asset);
        } else if (chunk.type == MeshAsset::CHUNK_LODS) {
            success = read_lods_chunk(reader, asset);
        } else if (chunk.type == MeshAsset::CHUNK_LODI) {
            success = read_lodi_chunk(reader, asset);
        } else if (chunk.type == MeshAsset::CHUNK_MSHL) {
            success = read_mshl_chunk(reader, asset);
        }

        if (!success) {
            get_logger()->error("failed to load MeshAsset {}: error reading chunk 0x{:08X}", path, chunk.type);
            delete asset;
            return nullptr;
        }

        // always jump to the next chunk start to skip unknown chunks or padding
        offset = next_chunk_offset;
    }

    return asset;
}

static void unload_mesh_asset(void* asset)
{
    delete reinterpret_cast<MeshAsset*>(asset);
}

static uint get_mesh_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".mesh";
    }
    return 1;
}

struct MeshWriter
{
    std::ofstream& file;

    void write_raw(const void* data, usize size)
    {
        file.write(reinterpret_cast<const char*>(data), size);
    }

    template <typename T>
    void write(const T& data)
    {
        write_raw(&data, sizeof(T));
    }

    void write_uint(uint data)
    {
        write(data);
    }

    template <typename F>
    void write_chunk(uint type, F&& write_body)
    {
        ChunkHeader header;
        header.type = type;

        auto start_pos = file.tellp();
        write(header);
        auto body_start = file.tellp();

        write_body();

        auto body_end = file.tellp();
        header.size   = static_cast<uint>(body_end - body_start);

        file.seekp(start_pos);
        write(header);
        file.seekp(body_end);
    }
};

static void write_bbox_chunk(MeshWriter& writer, const MeshAsset* asset)
{
    writer.write_chunk(MeshAsset::CHUNK_BBOX, [&]() {
        writer.write(asset->min_bounds);
        writer.write(asset->max_bounds);
    });
}

static void write_mesh_attribute(MeshWriter& writer, const MeshAttribute& attr)
{
    writer.write(attr.semantics);
    writer.write(attr.format);
    writer.write_uint(attr.element_count);
    writer.write_uint(static_cast<uint>(attr.data.size()));
    writer.write_raw(attr.data.data(), attr.data.size());
}

static void write_mesh_surface(MeshWriter& writer, const MeshSurface& surf)
{
    writer.write(surf.slice);
    writer.write(surf.material.guid);
    writer.write(surf.min_bounds);
    writer.write(surf.max_bounds);
    writer.write_uint(surf.first_meshlet);
    writer.write_uint(surf.meshlet_count);
}

static void write_mesh_lod(MeshWriter& writer, const MeshLOD& lod)
{
    // attributes
    writer.write_uint(static_cast<uint>(lod.attributes.size()));
    for (const auto& attr : lod.attributes) {
        write_mesh_attribute(writer, attr);
    }

    // indices
    const auto     indexed  = lod.get_indexed();
    GPUIndexFormat idx_fmt  = indexed ? indexed->index_format : GPUIndexFormat::UINT32;
    uint           idx_size = indexed ? static_cast<uint>(indexed->index_data.size()) : 0;
    writer.write(idx_fmt);
    writer.write_uint(idx_size);
    if (idx_size > 0 && indexed) {
        writer.write_raw(indexed->index_data.data(), idx_size);
    }

    // surfaces
    writer.write_uint(static_cast<uint>(lod.surfaces.size()));
    for (const auto& surf : lod.surfaces) {
        write_mesh_surface(writer, surf);
    }
}

static void write_lods_chunk(MeshWriter& writer, const MeshAsset* asset)
{
    writer.write_chunk(MeshAsset::CHUNK_LODS, [&]() {
        writer.write_uint(static_cast<uint>(asset->lods.size()));
        for (const auto& lod : asset->lods) {
            write_mesh_lod(writer, lod);
        }
    });
}

static void write_lodi_chunk(MeshWriter& writer, const MeshAsset* asset)
{
    writer.write_chunk(MeshAsset::CHUNK_LODI, [&]() {
        writer.write_uint(static_cast<uint>(asset->lods.size()));
        for (const auto& lod : asset->lods) {
            writer.write(lod.screen_size);
        }
    });
}

static void write_mshl_chunk(MeshWriter& writer, const MeshAsset* asset)
{
    bool has_meshlets = false;
    for (const auto& lod : asset->lods) {
        if (lod.get_meshlets() != nullptr) {
            has_meshlets = true;
            break;
        }
    }
    if (!has_meshlets) return;

    writer.write_chunk(MeshAsset::CHUNK_MSHL, [&]() {
        writer.write_uint(static_cast<uint>(asset->lods.size()));
        for (const auto& lod : asset->lods) {
            if (const auto meshlets = lod.get_meshlets()) {
                writer.write_uint(static_cast<uint>(meshlets->meshlets.size()));
                if (!meshlets->meshlets.empty()) {
                    writer.write_raw(meshlets->meshlets.data(), meshlets->meshlets.size() * sizeof(MeshletDesc));
                }
                writer.write_uint(static_cast<uint>(meshlets->meshlet_vertices.size()));
                if (!meshlets->meshlet_vertices.empty()) {
                    writer.write_raw(meshlets->meshlet_vertices.data(), meshlets->meshlet_vertices.size() * sizeof(uint));
                }
                writer.write_uint(static_cast<uint>(meshlets->meshlet_triangles.size()));
                if (!meshlets->meshlet_triangles.empty()) {
                    writer.write_raw(meshlets->meshlet_triangles.data(), meshlets->meshlet_triangles.size() * sizeof(ubyte));
                }
            } else {
                writer.write_uint(0);
                writer.write_uint(0);
                writer.write_uint(0);
            }
        }
    });
}

static bool save_mesh_asset(const void* raw_asset, OSPath path)
{
    const auto asset = reinterpret_cast<const MeshAsset*>(raw_asset);
    if (!asset) return false;

    std::ofstream file(path, std::ios::binary);
    if (!file.is_open()) return false;

    MeshWriter writer{file};
    writer.write_uint(MeshAsset::MESH_MAGIC);
    writer.write_uint(MeshAsset::MESH_ASSET_VERSION);

    write_bbox_chunk(writer, asset);
    write_lods_chunk(writer, asset);
    write_lodi_chunk(writer, asset);
    write_mshl_chunk(writer, asset);

    file.close();
    return !file.fail();
}

namespace lyra::mesh::loader
{
    void prepare()
    {
        get_logger()->set_level(parse_log_level_from_env("LYRA_MESH_VERBOSITY"));
    }

    void cleanup()
    {
    }

    AssetLoaderAPI create()
    {
        auto api                     = AssetLoaderAPI{};
        api.configure                = nullptr;
        api.load                     = load_mesh_asset;
        api.unload                   = unload_mesh_asset;
        api.get_supported_extensions = get_mesh_extensions;
        return api;
    }
} // namespace lyra::mesh::loader

namespace lyra::mesh::saver
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetSaverAPI create()
    {
        auto api                     = AssetSaverAPI{};
        api.configure                = nullptr;
        api.save                     = save_mesh_asset;
        api.get_supported_extensions = get_mesh_extensions;
        return api;
    }
} // namespace lyra::mesh::saver
