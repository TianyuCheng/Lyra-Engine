#include <limits>

#include <Lyra/Utilities/Macros.h>
#include <Lyra/Assets/Format/TextureAsset.h>

#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Graphics/RHIUtils.h>

#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Rendering/MaterialTextureTable.h>

using namespace lyra;

static bool upload_texture_asset_gpu(
    GPUDevice           device,
    ResourceRetire*     retire,
    const TextureAsset& asset,
    GPUTexture&         out_texture,
    GPUTextureView&     out_view)
{
    if (!device.valid() || asset.subresources.empty() || asset.binary.empty()) {
        return false;
    }

    const auto& mip0 = asset.subresources[0];
    if (mip0.width == 0 || mip0.height == 0) {
        return false;
    }

    constexpr uint row_align = 256u;
    const uint     bw        = texture_block_width(asset.format);
    const uint     bh        = texture_block_height(asset.format);
    const uint     bsize     = texture_block_bytes(asset.format);

    struct MipUpload
    {
        uint      mip_level     = 0;
        uint      width         = 0;
        uint      height        = 0;
        uint      block_rows    = 0;
        uint      src_offset    = 0;
        uint      src_pitch     = 0;
        uint      aligned_pitch = 0;
        GPUSize64 staging_off   = 0;
    };

    // Validate the complete mip chain before creating or replacing any GPU resource.
    Vector<MipUpload> uploads;
    uploads.reserve(asset.subresources.size());
    GPUSize64 total_bytes = 0;
    for (uint i = 0; i < static_cast<uint>(asset.subresources.size()); ++i) {
        const auto& sub = asset.subresources[i];
        if (sub.width == 0 || sub.height == 0 || sub.pitch == 0) {
            return false;
        }
        const uint blocks_x   = (sub.width + bw - 1u) / bw;
        const uint block_rows = (sub.height + bh - 1u) / bh;
        if (bsize > 0u && sub.pitch < blocks_x * bsize) {
            return false;
        }
        const GPUSize64 src_bytes = static_cast<GPUSize64>(sub.pitch) * static_cast<GPUSize64>(block_rows);
        if (static_cast<GPUSize64>(sub.offset) + src_bytes > asset.binary.size()) {
            return false;
        }
        const uint aligned_pitch = (sub.pitch + (row_align - 1u)) & ~(row_align - 1u);
        uploads.push_back(MipUpload{
            .mip_level     = i,
            .width         = sub.width,
            .height        = sub.height,
            .block_rows    = block_rows,
            .src_offset    = sub.offset,
            .src_pitch     = sub.pitch,
            .aligned_pitch = aligned_pitch,
            .staging_off   = total_bytes,
        });
        total_bytes += static_cast<GPUSize64>(aligned_pitch) * static_cast<GPUSize64>(block_rows);
    }

    if (uploads.empty() || total_bytes == 0) {
        return false;
    }

    GPUTextureDescriptor tex_desc{};
    tex_desc.label           = "material_texture_asset";
    tex_desc.dimension       = GPUTextureDimension::x2D;
    tex_desc.size            = {mip0.width, mip0.height, 1};
    tex_desc.format          = asset.format;
    tex_desc.mip_level_count = static_cast<uint>(asset.subresources.size());
    tex_desc.sample_count    = 1;
    tex_desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;

    GPUTexture texture = device.create_texture(tex_desc);
    if (!texture.valid()) {
        return false;
    }

    GPUTextureView view = texture.create_view();
    if (!view.valid()) {
        texture.destroy();
        return false;
    }

    GPUBufferDescriptor staging_desc{};
    staging_desc.label              = "material_texture_upload_staging";
    staging_desc.size               = total_bytes;
    staging_desc.usage              = GPUBufferUsage::MAP_WRITE | GPUBufferUsage::COPY_SRC;
    staging_desc.mapped_at_creation = true;

    GPUBuffer staging = device.create_buffer(staging_desc);
    if (!staging.valid()) {
        view.destroy();
        texture.destroy();
        return false;
    }

    auto mapped = staging.get_mapped_range();
    if (!mapped.data) {
        staging.destroy();
        view.destroy();
        texture.destroy();
        return false;
    }

    auto dst_base = static_cast<uint8_t*>(mapped.data);
    for (const auto& up : uploads) {
        const uint8_t* src_row = asset.binary.data() + up.src_offset;
        uint8_t*       dst_row = dst_base + up.staging_off;
        for (uint row = 0; row < up.block_rows; ++row) {
            std::memcpy(dst_row + static_cast<usize>(row) * up.aligned_pitch,
                src_row + static_cast<usize>(row) * up.src_pitch,
                up.src_pitch);
        }
    }
    staging.unmap();

    GPUCommandBufferDescriptor cmd_desc{};
    cmd_desc.label = "material_texture_upload_cmd";
    cmd_desc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf    = device.create_command_buffer(cmd_desc);

    cmdbuf.resource_barrier(state_transition(texture, undefined_texture_state(), copy_dst_texture_state()));
    for (const auto& up : uploads) {
        GPUTexelCopyBufferInfo src{};
        src.buffer         = staging;
        src.offset         = up.staging_off;
        src.bytes_per_row  = up.aligned_pitch;
        src.rows_per_image = up.block_rows;

        GPUTexelCopyTextureInfo dst{};
        dst.texture   = texture;
        dst.aspect    = GPUTextureAspect::COLOR;
        dst.mip_level = up.mip_level;
        dst.origin    = {0, 0, 0};

        cmdbuf.copy_buffer_to_texture(src, dst, {up.width, up.height, 1});
    }
    cmdbuf.resource_barrier(state_transition(texture, copy_dst_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
    cmdbuf.submit();

    if (retire) {
        retire->retire(staging);
    } else {
        device.wait();
        staging.destroy();
    }

    out_texture = texture;
    out_view    = view;
    return true;
}

MaterialTextureTable::~MaterialTextureTable()
{
    destroy();
}

GPUBindGroupLayout MaterialTextureTable::create_bind_group_layout(GPUDevice dev)
{
    Array<GPUBindGroupLayoutEntry, 2> entries{};
    for (uint i = 0; i < 2; ++i) {
        entries[i].binding                      = GPUBindingIndex{static_cast<ushort>(i)};
        entries[i].binding.from_argument_buffer = true;
        entries[i].type                         = GPUResourceType::BUFFER;
        entries[i].count                        = 1u;
        entries[i].visibility                   = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT | GPUShaderStage::COMPUTE;
        entries[i].buffer.type                  = GPUBufferBindingType::READ_ONLY_STORAGE;
        entries[i].buffer.has_dynamic_offset    = false;
        entries[i].buffer.min_binding_size      = 0;
    }

    auto bgl_desc    = GPUBindGroupLayoutDescriptor{};
    bgl_desc.label   = "material_texture_table_bgl";
    bgl_desc.entries = entries;
    return dev.create_bind_group_layout(bgl_desc);
}

bool MaterialTextureTable::init(
    GPUDevice              dev,
    const SystemResources& system_resources,
    uint                   max_texture_capacity,
    ResourceRetire*        in_retire,
    uint                   in_frames_in_flight)
{
    if (valid()) {
        destroy();
    }

    if (!dev.valid() || max_texture_capacity <= FIRST_USER_SLOT || !system_resources.valid()) {
        return false;
    }

    const auto& system_textures = *system_resources.textures;
    const auto& system_samplers = *system_resources.samplers;

    if (!system_textures.get_white_view().valid() ||
        !system_textures.get_normal_view().valid() ||
        !system_textures.get_black_view().valid() ||
        !system_samplers.valid()) {
        return false;
    }

    device           = dev;
    max_textures     = max_texture_capacity;
    retire           = in_retire;
    frames_in_flight = in_frames_in_flight;
    if (frames_in_flight == 0u && retire != nullptr) {
        frames_in_flight = retire->get_queue<GPUResourceTable>().get_frames_in_flight();
    }
    current_frame = 0u;
    pending_free_slots.clear();
    if (frames_in_flight > 0u) {
        pending_free_slots.resize(frames_in_flight);
    }

    fallback_view_handles[SLOT_WHITE]       = system_textures.get_white_view();
    fallback_view_handles[SLOT_FLAT_NORMAL] = system_textures.get_normal_view();
    fallback_view_handles[SLOT_BLACK]       = system_textures.get_black_view();

    auto make_sampler_desc = [&](CString label, GPUFilterMode filter, GPUMipmapFilterMode mip, GPUAddressMode addr) -> GPUSamplerDescriptor {
        auto desc           = GPUSamplerDescriptor{};
        desc.label          = label;
        desc.min_filter     = filter;
        desc.mag_filter     = filter;
        desc.mipmap_filter  = mip;
        desc.address_mode_u = addr;
        desc.address_mode_v = addr;
        desc.address_mode_w = addr;
        return desc;
    };

    bind_group_layout = create_bind_group_layout(device);

    max_samplers             = DEFAULT_MAX_SAMPLERS;
    auto rt_desc             = GPUResourceTableDescriptor{};
    rt_desc.label            = "material_texture_resource_table";
    rt_desc.size             = max_textures;
    rt_desc.sampler_capacity = max_samplers;
    rt_desc.layout           = bind_group_layout.handle;
    resource_table           = device.create_resource_table(rt_desc);

    slots.assign(max_textures, fallback_view_handles[SLOT_WHITE]);
    slots[SLOT_WHITE]       = fallback_view_handles[SLOT_WHITE];
    slots[SLOT_FLAT_NORMAL] = fallback_view_handles[SLOT_FLAT_NORMAL];
    slots[SLOT_BLACK]       = fallback_view_handles[SLOT_BLACK];

    free_slots.clear();
    free_slots.reserve(max_textures - FIRST_USER_SLOT);
    for (uint i = max_textures; i > FIRST_USER_SLOT; --i) {
        free_slots.push_back(i - 1u);
    }

    samplers.clear();
    sampler_descs.clear();
    const auto d0 = make_sampler_desc("mat_sampler_linear_repeat", GPUFilterMode::LINEAR, GPUMipmapFilterMode::LINEAR, GPUAddressMode::REPEAT);
    const auto d1 = make_sampler_desc("mat_sampler_linear_clamp", GPUFilterMode::LINEAR, GPUMipmapFilterMode::LINEAR, GPUAddressMode::CLAMP_TO_EDGE);
    const auto d2 = make_sampler_desc("mat_sampler_nearest_repeat", GPUFilterMode::NEAREST, GPUMipmapFilterMode::NEAREST, GPUAddressMode::REPEAT);
    const auto d3 = make_sampler_desc("mat_sampler_nearest_clamp", GPUFilterMode::NEAREST, GPUMipmapFilterMode::NEAREST, GPUAddressMode::CLAMP_TO_EDGE);

    auto seed_sampler = [&](uint slot_idx, GPUSamplerHandle handle, const GPUSamplerDescriptor& desc) {
        GPUSampler s{};
        s.handle = handle;
        samplers.push_back(s);
        sampler_descs.push_back(desc);

        if (resource_table.valid()) {
            GPUResourceTableEntry entry{};
            entry.binding = BINDING_SAMPLERS;
            entry.index   = slot_idx;
            entry.type    = GPUResourceType::SAMPLER;
            entry.sampler = handle;
            resource_table.update(entry);
        }
    };
    seed_sampler(SAMPLER_LINEAR_REPEAT, system_samplers.get_linear_repeat(), d0);
    seed_sampler(SAMPLER_LINEAR_CLAMP, system_samplers.get_linear_clamp(), d1);
    seed_sampler(SAMPLER_NEAREST_REPEAT, system_samplers.get_nearest_repeat(), d2);
    seed_sampler(SAMPLER_NEAREST_CLAMP, system_samplers.get_nearest_clamp(), d3);

    if (resource_table.valid()) {
        Array<GPUResourceTableEntry, FIRST_USER_SLOT> init_entries{};
        for (uint i = 0; i < FIRST_USER_SLOT; ++i) {
            auto& e   = init_entries[i];
            e.binding = BINDING_TEXTURES;
            e.index   = i;
            e.type    = GPUResourceType::TEXTURE;
            e.texture = slots[i];
        }
        resource_table.update(init_entries);
    }

    guid_to_slot.clear();
    return valid();
}

void MaterialTextureTable::destroy()
{
    if (!device.valid()) {
        return;
    }

    if (resource_table.valid()) {
        resource_table.destroy();
        resource_table = {};
    }
    if (bind_group_layout.valid()) {
        bind_group_layout.destroy();
        bind_group_layout = {};
    }
    for (usize i = FIRST_USER_SAMPLER; i < samplers.size(); ++i) {
        if (samplers[i].valid()) {
            samplers[i].destroy();
            samplers[i] = {};
        }
    }
    for (auto& [_, owned] : owned_textures) {
        if (owned.view.valid()) {
            owned.view.destroy();
            owned.view = {};
        }
        if (owned.texture.valid()) {
            owned.texture.destroy();
            owned.texture = {};
        }
    }
    owned_textures.clear();
    samplers.clear();
    sampler_descs.clear();
    fallback_view_handles.fill({});
    guid_to_slot.clear();
    free_slots.clear();
    pending_free_slots.clear();
    slots.clear();
    retire           = nullptr;
    frames_in_flight = 0u;
    current_frame    = 0u;
    max_textures     = 0u;
    device           = {};
}

void MaterialTextureTable::tick()
{
    if (frames_in_flight == 0u || pending_free_slots.empty()) {
        return;
    }

    current_frame = (current_frame + 1u) % frames_in_flight;
    auto& ready   = pending_free_slots[current_frame];
    for (uint slot : ready) {
        free_slots.push_back(slot);
    }
    ready.clear();
}

uint MaterialTextureTable::register_texture(AssetID texture_guid, GPUTextureViewHandle view)
{
    if (!valid() || !view.valid() || texture_guid == 0) {
        return INVALID_TEXTURE_INDEX;
    }

    if (auto it = guid_to_slot.find(texture_guid); it != guid_to_slot.end()) {
        const uint slot = it->second;
        slots[slot]     = view;

        GPUResourceTableEntry entry{};
        entry.binding = BINDING_TEXTURES;
        entry.index   = slot;
        entry.type    = GPUResourceType::TEXTURE;
        entry.texture = view;
        resource_table.update(entry);
        return slot;
    }

    if (free_slots.empty()) {
        constexpr uint k_max_uint = std::numeric_limits<uint>::max();
        if (max_textures >= k_max_uint) {
            return INVALID_TEXTURE_INDEX;
        }
        const uint next_capacity = max_textures > k_max_uint / 2u ? k_max_uint : max_textures * 2u;
        if (!reserve(next_capacity)) {
            return INVALID_TEXTURE_INDEX;
        }
    }

    const uint slot = free_slots.back();
    free_slots.pop_back();
    slots[slot]                = view;
    guid_to_slot[texture_guid] = slot;

    GPUResourceTableEntry entry{};
    entry.binding = BINDING_TEXTURES;
    entry.index   = slot;
    entry.type    = GPUResourceType::TEXTURE;
    entry.texture = view;
    resource_table.update(entry);
    return slot;
}

void MaterialTextureTable::retire_owned_texture(OwnedTexture& owned)
{
    if (owned.view.valid()) {
        if (retire) {
            retire->retire(owned.view);
        } else {
            owned.view.destroy();
        }
        owned.view = {};
    }
    if (owned.texture.valid()) {
        if (retire) {
            retire->retire(owned.texture);
        } else {
            owned.texture.destroy();
        }
        owned.texture = {};
    }
}

uint MaterialTextureTable::upload_texture(AssetID texture_guid, const TextureAsset& asset)
{
    if (!valid() || texture_guid == 0) {
        return INVALID_TEXTURE_INDEX;
    }

    GPUTexture     new_tex{};
    GPUTextureView new_view{};
    if (!upload_texture_asset_gpu(device, retire, asset, new_tex, new_view)) {
        return INVALID_TEXTURE_INDEX;
    }

    uint slot = register_texture(texture_guid, new_view.handle);
    if (slot == INVALID_TEXTURE_INDEX) {
        new_view.destroy();
        new_tex.destroy();
        return INVALID_TEXTURE_INDEX;
    }

    if (auto it = owned_textures.find(texture_guid); it != owned_textures.end()) {
        retire_owned_texture(it->second);
    }
    owned_textures[texture_guid] = OwnedTexture{new_tex, new_view};
    return slot;
}

bool MaterialTextureTable::reload_texture(AssetID texture_guid, const TextureAsset& asset)
{
    return upload_texture(texture_guid, asset) != INVALID_TEXTURE_INDEX;
}

bool MaterialTextureTable::invalidate_texture(AssetID texture_guid)
{
    bool had_owned = false;
    if (auto it = owned_textures.find(texture_guid); it != owned_textures.end()) {
        retire_owned_texture(it->second);
        owned_textures.erase(it);
        had_owned = true;
    }

    bool had_slot = (guid_to_slot.find(texture_guid) != guid_to_slot.end());
    if (had_slot) {
        unregister_texture(texture_guid);
    }
    return had_owned || had_slot;
}

void MaterialTextureTable::unregister_texture(AssetID texture_guid)
{
    auto it = guid_to_slot.find(texture_guid);
    if (it == guid_to_slot.end()) {
        return;
    }

    const uint slot = it->second;
    guid_to_slot.erase(it);
    if (slot >= FIRST_USER_SLOT && slot < max_textures) {
        slots[slot] = fallback_view_handles[SLOT_WHITE];
        if (frames_in_flight > 0u && !pending_free_slots.empty()) {
            pending_free_slots[current_frame].push_back(slot);
        } else {
            free_slots.push_back(slot);
        }

        GPUResourceTableEntry entry{};
        entry.binding = BINDING_TEXTURES;
        entry.index   = slot;
        entry.type    = GPUResourceType::TEXTURE;
        entry.texture = slots[slot];
        resource_table.update(entry);
    }
}

uint MaterialTextureTable::register_sampler(const GPUSamplerDescriptor& desc)
{
    if (!valid()) {
        return INVALID_SAMPLER_INDEX;
    }

    auto same_sampler = [](const GPUSamplerDescriptor& a, const GPUSamplerDescriptor& b) -> bool {
        return a.address_mode_u == b.address_mode_u &&
               a.address_mode_v == b.address_mode_v &&
               a.address_mode_w == b.address_mode_w &&
               a.mag_filter == b.mag_filter &&
               a.min_filter == b.min_filter &&
               a.mipmap_filter == b.mipmap_filter &&
               a.lod_min_clamp == b.lod_min_clamp &&
               a.lod_max_clamp == b.lod_max_clamp &&
               a.compare_enable == b.compare_enable &&
               a.compare == b.compare &&
               a.max_anisotropy == b.max_anisotropy;
    };

    for (uint i = 0; i < static_cast<uint>(sampler_descs.size()); ++i) {
        if (same_sampler(sampler_descs[i], desc)) {
            return i;
        }
    }

    if (samplers.size() >= max_samplers) {
        return INVALID_SAMPLER_INDEX;
    }

    GPUSampler smp = device.create_sampler(desc);
    if (!smp.valid()) {
        return INVALID_SAMPLER_INDEX;
    }

    const uint slot = static_cast<uint>(samplers.size());
    samplers.push_back(smp);
    sampler_descs.push_back(desc);

    GPUResourceTableEntry entry{};
    entry.binding = BINDING_SAMPLERS;
    entry.index   = slot;
    entry.type    = GPUResourceType::SAMPLER;
    entry.sampler = smp.handle;
    resource_table.update(entry);
    return slot;
}

uint MaterialTextureTable::lookup(AssetID texture_guid) const
{
    auto it = guid_to_slot.find(texture_guid);
    return it != guid_to_slot.end() ? it->second : INVALID_TEXTURE_INDEX;
}

bool MaterialTextureTable::reserve(uint new_capacity)
{
    if (!valid()) {
        return false;
    }
    if (new_capacity <= max_textures) {
        return true;
    }

    auto rt_desc             = GPUResourceTableDescriptor{};
    rt_desc.label            = "material_texture_resource_table";
    rt_desc.size             = new_capacity;
    rt_desc.sampler_capacity = max_samplers;
    rt_desc.layout           = bind_group_layout.handle;
    auto new_table           = device.create_resource_table(rt_desc);
    if (!new_table.valid()) {
        return false;
    }

    Vector<GPUResourceTableEntry> init_entries;
    init_entries.reserve(samplers.size() + max_textures);
    for (uint i = 0; i < static_cast<uint>(samplers.size()); ++i) {
        GPUResourceTableEntry e{};
        e.binding = BINDING_SAMPLERS;
        e.index   = i;
        e.type    = GPUResourceType::SAMPLER;
        e.sampler = samplers[i].handle;
        init_entries.push_back(e);
    }
    for (uint i = 0; i < max_textures; ++i) {
        if (slots[i].valid()) {
            GPUResourceTableEntry e{};
            e.binding = BINDING_TEXTURES;
            e.index   = i;
            e.type    = GPUResourceType::TEXTURE;
            e.texture = slots[i];
            init_entries.push_back(e);
        }
    }
    new_table.update(init_entries);

    const uint old_capacity = max_textures;
    slots.resize(new_capacity, fallback_view_handles[SLOT_WHITE]);
    free_slots.reserve(free_slots.size() + (new_capacity - old_capacity));
    for (uint i = new_capacity; i > old_capacity; --i) {
        free_slots.push_back(i - 1u);
    }
    max_textures = new_capacity;

    if (retire != nullptr) {
        retire->retire(resource_table);
    } else {
        resource_table.destroy();
    }
    resource_table = new_table;
    return true;
}
