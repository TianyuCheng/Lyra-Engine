#include <Lyra/Geometry.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

GeometryCache::GeometryCache(ResourceRetire& resource_retire, GPUSize64 slab_size)
    : retire(resource_retire), buffer_pool(resource_retire, slab_size)
{
    // do nothing else
}

GeometryCache::~GeometryCache()
{
    clear();
}

const MeshGeometryEntry* GeometryCache::acquire(
    const MeshAssetHandle& handle,
    const MeshAsset&       asset,
    GeometryForms          forms)
{
    if (!handle.valid() || asset.lods.empty()) {
        return nullptr;
    }

    // 1. check active cache
    auto active_it = active_cache.find(handle);
    if (active_it != active_cache.end()) {
        ++active_it->second.ref_count;
        active_it->second.last_used_frame = current_frame;

        if ((active_it->second.loaded_forms & forms) != forms) {
            upload_forms(active_it->second, asset, forms);
        }
        return &active_it->second;
    }

    // 2. check standby cache (hit without re-allocation)
    auto standby_it = standby_cache.find(handle);
    if (standby_it != standby_cache.end()) {
        MeshGeometryEntry entry = std::move(standby_it->second);
        standby_cache.erase(standby_it);

        entry.ref_count       = 1;
        entry.last_used_frame = current_frame;

        if ((entry.loaded_forms & forms) != forms) {
            upload_forms(entry, asset, forms);
        }

        auto [inserted_it, _] = active_cache.emplace(handle, std::move(entry));
        return &inserted_it->second;
    }

    // 3. new entry
    MeshGeometryEntry entry;
    entry.ref_count       = 1;
    entry.last_used_frame = current_frame;
    entry.local_bounds    = Bounds3D(asset.min_bounds, asset.max_bounds);
    entry.lods.resize(asset.lods.size());

    upload_forms(entry, asset, forms);

    auto [inserted_it, _] = active_cache.emplace(handle, std::move(entry));
    return &inserted_it->second;
}

bool GeometryCache::acquire_meshlet(const MeshAssetHandle& handle, const MeshAsset& asset)
{
    auto it = active_cache.find(handle);
    if (it == active_cache.end()) {
        return false;
    }

    if (it->second.loaded_forms.contains(GeometryForm::MESHLET)) {
        return true;
    }

    upload_forms(it->second, asset, GeometryForm::MESHLET);
    return it->second.loaded_forms.contains(GeometryForm::MESHLET);
}

bool GeometryCache::acquire_ray_tracing(const MeshAssetHandle& handle, const MeshAsset& asset)
{
    auto it = active_cache.find(handle);
    if (it == active_cache.end()) {
        return false;
    }

    if (it->second.loaded_forms.contains(GeometryForm::RAY_TRACING)) {
        return true;
    }

    upload_forms(it->second, asset, GeometryForm::RAY_TRACING);
    return it->second.loaded_forms.contains(GeometryForm::RAY_TRACING);
}

void GeometryCache::release(const MeshAssetHandle& handle)
{
    auto it = active_cache.find(handle);
    if (it == active_cache.end()) {
        return;
    }

    if (it->second.ref_count > 1) {
        --it->second.ref_count;
        return;
    }

    // ref count drops to zero: move to standby LRU cache
    it->second.ref_count       = 0;
    it->second.last_used_frame = current_frame;

    standby_cache.emplace(handle, std::move(it->second));
    active_cache.erase(it);
}

const MeshGeometryEntry* GeometryCache::get(const MeshAssetHandle& handle) const
{
    auto it = active_cache.find(handle);
    if (it != active_cache.end()) {
        return &it->second;
    }

    auto standby_it = standby_cache.find(handle);
    if (standby_it != standby_cache.end()) {
        return &standby_it->second;
    }

    return nullptr;
}

bool GeometryCache::contains(const MeshAssetHandle& handle) const
{
    return active_cache.find(handle) != active_cache.end() ||
           standby_cache.find(handle) != standby_cache.end();
}

void GeometryCache::tick(uint current_frame_idx)
{
    current_frame = current_frame_idx;

    // 1. evict expired standby meshes based on TTL
    for (auto it = standby_cache.begin(); it != standby_cache.end();) {
        if (standby_ttl_frames > 0 && current_frame >= it->second.last_used_frame + standby_ttl_frames) {
            free_entry_geometry(it->second);
            standby_cache.erase(it++);
        } else {
            ++it;
        }
    }

    // 2. evict least recently used standby meshes if VRAM budget exceeded
    if (buffer_pool.get_used_bytes() > vram_budget && !standby_cache.empty()) {
        Vector<std::pair<MeshAssetHandle, uint>> lru_candidates;
        lru_candidates.reserve(standby_cache.size());

        for (const auto& [handle, entry] : standby_cache) {
            lru_candidates.emplace_back(handle, entry.last_used_frame);
        }

        std::sort(lru_candidates.begin(), lru_candidates.end(), [](const auto& a, const auto& b) {
            return a.second < b.second; // oldest frame first
        });

        for (const auto& [handle, _] : lru_candidates) {
            if (buffer_pool.get_used_bytes() <= vram_budget) {
                break;
            }

            auto it = standby_cache.find(handle);
            if (it != standby_cache.end()) {
                free_entry_geometry(it->second);
                standby_cache.erase(it);
            }
        }
    }
}

void GeometryCache::clear()
{
    for (auto& [_, entry] : active_cache) {
        free_entry_geometry(entry);
    }
    active_cache.clear();

    for (auto& [_, entry] : standby_cache) {
        free_entry_geometry(entry);
    }
    standby_cache.clear();

    for (auto& [_, entry] : gaussian_splat_cache) {
        if (entry.splat_buffer.valid()) {
            entry.splat_buffer.destroy();
        }
        if (entry.sh_rest_buffer.valid()) {
            entry.sh_rest_buffer.destroy();
        }
    }
    gaussian_splat_cache.clear();

    buffer_pool.clear();
}

const GaussianSplatEntry* GeometryCache::get_gaussian_splat(const GaussianSplatAssetHandle& handle) const
{
    auto it = gaussian_splat_cache.find(handle);
    return (it != gaussian_splat_cache.end()) ? &it->second : nullptr;
}

const GaussianSplatEntry* GeometryCache::acquire_gaussian_splat(
    const GaussianSplatAssetHandle& handle,
    const GaussianSplatAsset&       asset)
{
    if (!handle.valid() || asset.splats.empty()) {
        return nullptr;
    }

    if (auto existing = get_gaussian_splat(handle)) {
        return existing;
    }

    auto& device = RHI::get_current_device();
    if (!device.valid()) {
        return nullptr;
    }

    auto upload_buf = [&](const void* data, GPUSize64 bytes, CString label) -> GPUBuffer {
        GPUBufferDescriptor desc{};
        desc.label              = label;
        desc.size               = std::max<GPUSize64>(bytes, 16);
        desc.usage              = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_WRITE;
        desc.mapped_at_creation = true;
        GPUBuffer buf           = device.create_buffer(desc);
        auto      mapped        = buf.get_mapped_range();
        if (mapped.data && data && bytes > 0) {
            std::memcpy(mapped.data, data, static_cast<usize>(bytes));
        }
        buf.unmap();
        return buf;
    };

    GaussianSplatEntry entry{};
    entry.bounds               = asset.bounds;
    entry.geometry.splat_count = static_cast<uint>(asset.splats.size());
    entry.geometry.sh_degree   = asset.sh_degree;

    const GPUSize64 splat_bytes  = static_cast<GPUSize64>(asset.splats.size()) * sizeof(GPUGaussianSplat);
    entry.splat_buffer           = upload_buf(asset.splats.data(), splat_bytes, "gsplat_buffer");
    entry.geometry.splats.buffer = entry.splat_buffer.handle;
    entry.geometry.splats.size   = splat_bytes;

    if (!asset.sh_rest.empty()) {
        const GPUSize64 sh_bytes      = static_cast<GPUSize64>(asset.sh_rest.size()) * sizeof(Vector4);
        entry.sh_rest_buffer          = upload_buf(asset.sh_rest.data(), sh_bytes, "gsplat_sh_rest");
        entry.geometry.sh_rest.buffer = entry.sh_rest_buffer.handle;
        entry.geometry.sh_rest.size   = sh_bytes;
    }

    auto [it, _] = gaussian_splat_cache.emplace(handle, std::move(entry));
    return &it->second;
}

usize GeometryCache::total_references() const
{
    usize total = 0;
    for (const auto& [_, entry] : active_cache) {
        total += entry.ref_count;
    }
    return total;
}

void GeometryCache::upload_forms(
    MeshGeometryEntry& entry,
    const MeshAsset&   asset,
    GeometryForms      requested)
{
    Vector<GeometryCopy> copy_ops;
    Vector<ubyte>        cpu_staging;

    if (entry.lods.size() < asset.lods.size()) {
        entry.lods.resize(asset.lods.size());
    }

    for (uint i = 0; i < asset.lods.size(); ++i) {
        auto&       gpu_lod = entry.lods[i];
        const auto& lod     = asset.lods[i];
        gpu_lod.surfaces    = lod.surfaces;
        gpu_lod.screen_size = lod.screen_size;

        // 1. Indexed Presentation
        if (requested.contains(GeometryForm::INDEXED) && !gpu_lod.indexed.has_value()) {
            upload_indexed_lod(gpu_lod, lod, copy_ops, cpu_staging);
        }

        // 2. Meshlet Presentation
        if (requested.contains(GeometryForm::MESHLET) && !gpu_lod.meshlet.has_value()) {
            upload_meshlet_lod(gpu_lod, lod, copy_ops, cpu_staging);
        }

        // 3. Ray Tracing (BLAS) Presentation
        if (requested.contains(GeometryForm::RAY_TRACING) && !gpu_lod.ray_tracing.has_value()) {
            if (!gpu_lod.indexed.has_value()) {
                upload_indexed_lod(gpu_lod, lod, copy_ops, cpu_staging);
            }
            upload_ray_tracing_lod(gpu_lod, lod);
        }
    }

    // execute staging upload to device-local VRAM
    if (RHI::api() && !cpu_staging.empty() && !copy_ops.empty()) {
        auto& device = RHI::get_current_device();

        auto staging_desc               = GPUBufferDescriptor{};
        staging_desc.label              = "geometry_staging_upload";
        staging_desc.size               = cpu_staging.size();
        staging_desc.usage              = GPUBufferUsage::MAP_WRITE | GPUBufferUsage::COPY_SRC;
        staging_desc.mapped_at_creation = true;

        auto staging = device.create_buffer(staging_desc);
        if (staging.valid()) {
            auto mapped = staging.get_mapped_range();
            if (mapped.data) {
                std::memcpy(mapped.data, cpu_staging.data(), cpu_staging.size());
            }
            staging.unmap();

            auto cmd_desc  = GPUCommandBufferDescriptor{};
            cmd_desc.label = "geometry_upload_copy_cmd";
            auto cmd       = device.create_command_buffer(cmd_desc);

            for (const auto& op : copy_ops) {
                if (op.dst_buffer.valid() && op.size > 0) {
                    GPUBuffer dst_buf;
                    dst_buf.handle = op.dst_buffer;
                    cmd.copy_buffer_to_buffer(staging, op.src_offset, dst_buf, op.dst_offset, op.size);
                }
            }

            cmd.submit();
            device.wait();
            staging.destroy();
        }
    }

    entry.loaded_forms |= requested;
}

void GeometryCache::upload_indexed_lod(
    GeometryLOD&          gpu_lod,
    const MeshLOD&        lod,
    Vector<GeometryCopy>& copy_ops,
    Vector<ubyte>&        cpu_staging)
{
    IndexedGeometry geom;
    auto            indexed = lod.get_indexed();
    IndexedTopology flattened_topo;
    if (!indexed) {
        if (const auto meshlets = lod.get_meshlets()) {
            flattened_topo = MeshProcessor::flatten_meshlets_to_indexed(*meshlets);
            indexed        = &flattened_topo;
        }
    }
    if (indexed) {
        geom.index_format = indexed->index_format;
    }

    // 1. Identify present attribute streams
    const MeshAttribute* pos_attr       = nullptr;
    const MeshAttribute* norm_attr      = nullptr;
    const MeshAttribute* tangent_attr   = nullptr;
    const MeshAttribute* bitangent_attr = nullptr;
    const MeshAttribute* uv0_attr       = nullptr;
    const MeshAttribute* uv1_attr       = nullptr;
    const MeshAttribute* color0_attr    = nullptr;
    const MeshAttribute* joints0_attr   = nullptr;
    const MeshAttribute* weights0_attr  = nullptr;
    const MeshAttribute* joints1_attr   = nullptr;
    const MeshAttribute* weights1_attr  = nullptr;

    for (const auto& attr : lod.attributes) {
        if (attr.element_count == 0 || attr.data.empty()) {
            continue;
        }
        // clang-format off
        switch (attr.semantics) {
            case MeshSemantics::POSITION:   pos_attr       = &attr; break;
            case MeshSemantics::NORMAL:     norm_attr      = &attr; break;
            case MeshSemantics::TANGENT:    tangent_attr   = &attr; break;
            case MeshSemantics::BITANGENT:  bitangent_attr = &attr; break;
            case MeshSemantics::TEXCOORD0:  uv0_attr       = &attr; break;
            case MeshSemantics::TEXCOORD1:  uv1_attr       = &attr; break;
            case MeshSemantics::COLOR0:     color0_attr    = &attr; break;
            case MeshSemantics::JOINTS0:    joints0_attr   = &attr; break;
            case MeshSemantics::JOINTS1:    joints1_attr   = &attr; break;
            case MeshSemantics::WEIGHTS0:   weights0_attr  = &attr; break;
            case MeshSemantics::WEIGHTS1:   weights1_attr  = &attr; break;
            default:
                break;
        }
        // clang-format on
    }

    uint vertex_count = pos_attr ? pos_attr->element_count : 0;
    if (vertex_count == 0) {
        for (const auto& attr : lod.attributes) {
            if (attr.element_count > 0) {
                vertex_count = std::max(vertex_count, attr.element_count);
            }
        }
    }
    geom.vertex_count = vertex_count;

    auto align_up = [](GPUSize64 val, GPUSize64 align) -> GPUSize64 {
        return (val + align - 1) & ~(align - 1);
    };

    // 2. Compute stream offsets and total allocation size for represented attributes
    VertexStreamOffsets stream_offsets;
    GPUSize64           current_offset = 0;

    if (pos_attr && !pos_attr->data.empty()) {
        stream_offsets.position = static_cast<uint>(current_offset);
        current_offset += align_up(pos_attr->data.size(), 16);
    }
    if (norm_attr && !norm_attr->data.empty()) {
        stream_offsets.normal = static_cast<uint>(current_offset);
        current_offset += align_up(norm_attr->data.size(), 16);
    }
    if (tangent_attr && !tangent_attr->data.empty()) {
        stream_offsets.tangent = static_cast<uint>(current_offset);
        current_offset += align_up(tangent_attr->data.size(), 16);
    }
    if (bitangent_attr && !bitangent_attr->data.empty()) {
        stream_offsets.bitangent = static_cast<uint>(current_offset);
        current_offset += align_up(bitangent_attr->data.size(), 16);
    }
    if (uv0_attr && !uv0_attr->data.empty()) {
        stream_offsets.texcoord0 = static_cast<uint>(current_offset);
        current_offset += align_up(uv0_attr->data.size(), 16);
    }
    if (uv1_attr && !uv1_attr->data.empty()) {
        stream_offsets.texcoord1 = static_cast<uint>(current_offset);
        current_offset += align_up(uv1_attr->data.size(), 16);
    }
    if (color0_attr && !color0_attr->data.empty()) {
        stream_offsets.color0 = static_cast<uint>(current_offset);
        current_offset += align_up(color0_attr->data.size(), 16);
    }
    if (joints0_attr && !joints0_attr->data.empty()) {
        stream_offsets.joints0 = static_cast<uint>(current_offset);
        current_offset += align_up(joints0_attr->data.size(), 16);
    }
    if (weights0_attr && !weights0_attr->data.empty()) {
        stream_offsets.weights0 = static_cast<uint>(current_offset);
        current_offset += align_up(weights0_attr->data.size(), 16);
    }
    if (joints1_attr && !joints1_attr->data.empty()) {
        stream_offsets.joints1 = static_cast<uint>(current_offset);
        current_offset += align_up(joints1_attr->data.size(), 16);
    }
    if (weights1_attr && !weights1_attr->data.empty()) {
        stream_offsets.weights1 = static_cast<uint>(current_offset);
        current_offset += align_up(weights1_attr->data.size(), 16);
    }

    geom.stream_offsets = stream_offsets;

    if (vertex_count > 0 && current_offset > 0) {
        GPUSize64 total_vb_size = current_offset;
        geom.vertex_slice       = buffer_pool.allocate(total_vb_size, 16);

        GPUSize64 vb_staging_offset = cpu_staging.size();
        cpu_staging.resize(vb_staging_offset + total_vb_size, 0);
        ubyte* dst = cpu_staging.data() + vb_staging_offset;

        if (pos_attr && !pos_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.position, pos_attr->data.data(), pos_attr->data.size());
        }
        if (norm_attr && !norm_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.normal, norm_attr->data.data(), norm_attr->data.size());
        }
        if (tangent_attr && !tangent_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.tangent, tangent_attr->data.data(), tangent_attr->data.size());
        }
        if (bitangent_attr && !bitangent_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.bitangent, bitangent_attr->data.data(), bitangent_attr->data.size());
        }
        if (uv0_attr && !uv0_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.texcoord0, uv0_attr->data.data(), uv0_attr->data.size());
        }
        if (uv1_attr && !uv1_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.texcoord1, uv1_attr->data.data(), uv1_attr->data.size());
        }
        if (color0_attr && !color0_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.color0, color0_attr->data.data(), color0_attr->data.size());
        }
        if (joints0_attr && !joints0_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.joints0, joints0_attr->data.data(), joints0_attr->data.size());
        }
        if (weights0_attr && !weights0_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.weights0, weights0_attr->data.data(), weights0_attr->data.size());
        }
        if (joints1_attr && !joints1_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.joints1, joints1_attr->data.data(), joints1_attr->data.size());
        }
        if (weights1_attr && !weights1_attr->data.empty()) {
            std::memcpy(dst + stream_offsets.weights1, weights1_attr->data.data(), weights1_attr->data.size());
        }

        // position_slice aliases the continuous position chunk
        if (stream_offsets.has_position() && pos_attr) {
            geom.position_slice.buffer  = geom.vertex_slice.buffer;
            geom.position_slice.offset  = geom.vertex_slice.offset + stream_offsets.position;
            geom.position_slice.size    = pos_attr->data.size();
            geom.position_slice.slab_id = geom.vertex_slice.slab_id;
        }

        GeometryCopy op;
        op.src_offset = vb_staging_offset;
        op.dst_buffer = geom.vertex_slice.buffer;
        op.dst_offset = geom.vertex_slice.offset;
        op.size       = total_vb_size;
        copy_ops.push_back(op);
    }

    // 2. Upload index buffer
    if (indexed && !indexed->index_data.empty()) {
        uint index_stride = get_index_format_size(indexed->index_format);
        geom.index_count  = (index_stride > 0) ? static_cast<uint>(indexed->index_data.size() / index_stride) : 0;
        geom.index_slice  = buffer_pool.allocate(indexed->index_data.size(), 4);

        GPUSize64 ib_staging_offset = cpu_staging.size();
        cpu_staging.insert(cpu_staging.end(), indexed->index_data.begin(), indexed->index_data.end());

        GeometryCopy op;
        op.src_offset = ib_staging_offset;
        op.dst_buffer = geom.index_slice.buffer;
        op.dst_offset = geom.index_slice.offset;
        op.size       = indexed->index_data.size();
        copy_ops.push_back(op);
    }

    gpu_lod.indexed = std::move(geom);
}

void GeometryCache::upload_ray_tracing_lod(GeometryLOD& gpu_lod, const MeshLOD& lod)
{
    if (!RHI::api()) {
        return;
    }

    auto& device = RHI::get_current_device();
    if (!device.features.acceleration_structure) {
        return;
    }

    uint vertex_count = 0;
    for (const auto& attr : lod.attributes) {
        if (attr.element_count > 0) {
            vertex_count = std::max(vertex_count, attr.element_count);
        }
    }

    auto            indexed = lod.get_indexed();
    IndexedTopology flattened_topo;
    if (!indexed) {
        if (const auto meshlets = lod.get_meshlets()) {
            flattened_topo = MeshProcessor::flatten_meshlets_to_indexed(*meshlets);
            indexed        = &flattened_topo;
        }
    }

    if (!indexed) return;

    uint index_stride = get_index_format_size(indexed->index_format);
    uint index_count  = (index_stride > 0) ? static_cast<uint>(indexed->index_data.size() / index_stride) : 0;

    if (vertex_count == 0 || index_count == 0) {
        return;
    }

    auto desc  = GPUBlasDescriptor{};
    desc.label = "mesh_geometry_blas";
    desc.flags = GPUBVHFlag::PREFER_FAST_TRACE;

    auto size                    = GPUBlasGeometrySizeDescriptor{};
    size.type                    = GPUBlasType::TRIANGLE;
    size.triangles.flags         = GPUBVHGeometryFlag::BVH_OPAQUE;
    size.triangles.vertex_format = GPUVertexFormat::FLOAT32x3;
    size.triangles.vertex_count  = vertex_count;
    size.triangles.index_count   = index_count;
    size.triangles.index_format  = indexed->index_format;

    Vector<GPUBlasGeometrySizeDescriptor> sizes = {size};

    RayTracingGeometry rt_geom;
    rt_geom.blas     = device.create_blas(desc, sizes);
    rt_geom.is_built = false;

    gpu_lod.ray_tracing = std::move(rt_geom);
}

void GeometryCache::upload_meshlet_lod(
    GeometryLOD&          gpu_lod,
    const MeshLOD&        lod,
    Vector<GeometryCopy>& copy_ops,
    Vector<ubyte>&        cpu_staging)
{
    MeshletGeometry meshlet_geom;
    const auto      meshlet_topo = lod.get_meshlets();

    if (meshlet_topo && !meshlet_topo->meshlets.empty()) {
        uint total_meshlets        = static_cast<uint>(meshlet_topo->meshlets.size());
        meshlet_geom.meshlet_count = total_meshlets;

        // 1. descriptors
        GPUSize64 desc_size        = sizeof(MeshletDesc) * total_meshlets;
        meshlet_geom.meshlet_slice = buffer_pool.allocate(desc_size, 64);

        GPUSize64 desc_staging_offset = cpu_staging.size();
        cpu_staging.resize(desc_staging_offset + desc_size);
        std::memcpy(cpu_staging.data() + desc_staging_offset, meshlet_topo->meshlets.data(), desc_size);

        GeometryCopy op_desc;
        op_desc.src_offset = desc_staging_offset;
        op_desc.dst_buffer = meshlet_geom.meshlet_slice.buffer;
        op_desc.dst_offset = meshlet_geom.meshlet_slice.offset;
        op_desc.size       = desc_size;
        copy_ops.push_back(op_desc);

        // 2. vertex indirection table
        if (!meshlet_topo->meshlet_vertices.empty()) {
            GPUSize64 vert_size               = sizeof(uint) * meshlet_topo->meshlet_vertices.size();
            meshlet_geom.meshlet_vertex_slice = buffer_pool.allocate(vert_size, 16);

            GPUSize64 vert_staging_offset = cpu_staging.size();
            cpu_staging.resize(vert_staging_offset + vert_size);
            std::memcpy(cpu_staging.data() + vert_staging_offset, meshlet_topo->meshlet_vertices.data(), vert_size);

            GeometryCopy op_vert;
            op_vert.src_offset = vert_staging_offset;
            op_vert.dst_buffer = meshlet_geom.meshlet_vertex_slice.buffer;
            op_vert.dst_offset = meshlet_geom.meshlet_vertex_slice.offset;
            op_vert.size       = vert_size;
            copy_ops.push_back(op_vert);
        }

        // 3. triangle micro-indices
        if (!meshlet_topo->meshlet_triangles.empty()) {
            GPUSize64 tri_size                  = meshlet_topo->meshlet_triangles.size();
            meshlet_geom.meshlet_triangle_slice = buffer_pool.allocate(tri_size, 16);

            GPUSize64 tri_staging_offset = cpu_staging.size();
            cpu_staging.resize(tri_staging_offset + tri_size);
            std::memcpy(cpu_staging.data() + tri_staging_offset, meshlet_topo->meshlet_triangles.data(), tri_size);

            GeometryCopy op_tri;
            op_tri.src_offset = tri_staging_offset;
            op_tri.dst_buffer = meshlet_geom.meshlet_triangle_slice.buffer;
            op_tri.dst_offset = meshlet_geom.meshlet_triangle_slice.offset;
            op_tri.size       = tri_size;
            copy_ops.push_back(op_tri);
        }
    } else {
        uint total_meshlets = 0;
        for (const auto& surf : lod.surfaces) {
            total_meshlets += surf.meshlet_count;
        }
        meshlet_geom.meshlet_count = total_meshlets;

        if (total_meshlets > 0) {
            GPUSize64 desc_size        = sizeof(MeshletDesc) * total_meshlets;
            meshlet_geom.meshlet_slice = buffer_pool.allocate(desc_size, 64);
        }
    }

    gpu_lod.meshlet = std::move(meshlet_geom);
}

void GeometryCache::free_entry_geometry(MeshGeometryEntry& entry)
{
    for (auto& lod : entry.lods) {
        if (lod.indexed.has_value()) {
            buffer_pool.free(lod.indexed->vertex_slice);
            if (lod.indexed->position_slice.valid() && lod.indexed->position_slice.buffer != lod.indexed->vertex_slice.buffer) {
                buffer_pool.free(lod.indexed->position_slice);
            }
            buffer_pool.free(lod.indexed->index_slice);
            lod.indexed.reset();
        }

        if (lod.meshlet.has_value()) {
            buffer_pool.free(lod.meshlet->meshlet_slice);
            buffer_pool.free(lod.meshlet->meshlet_vertex_slice);
            buffer_pool.free(lod.meshlet->meshlet_triangle_slice);
            buffer_pool.free(lod.meshlet->vertex_storage_slice);
            lod.meshlet.reset();
        }

        if (lod.ray_tracing.has_value()) {
            if (lod.ray_tracing->blas.valid()) {
                retire.retire(lod.ray_tracing->blas);
            }
            lod.ray_tracing.reset();
        }
    }
}
