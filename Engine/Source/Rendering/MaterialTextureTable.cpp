#include <Lyra/Utilities/Macros.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Rendering/MaterialTextureTable.h>

using namespace lyra;

static auto create_solid_fallback_texture(
    GPUDevice        device,
    CString          label,
    uint8_t          r,
    uint8_t          g,
    uint8_t          b,
    uint8_t          a,
    GPUTexture&      out_tex,
    GPUTextureView&  out_view) -> bool
{
    auto tdesc      = GPUTextureDescriptor{};
    tdesc.label     = label;
    tdesc.size      = {1, 1, 1};
    tdesc.dimension = GPUTextureDimension::x2D;
    tdesc.format    = GPUTextureFormat::RGBA8UNORM;
    tdesc.usage     = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
    out_tex         = device.create_texture(tdesc);
    if (!out_tex.valid()) {
        return false;
    }

    out_view = out_tex.create_view();
    if (!out_view.valid()) {
        out_tex.destroy();
        out_tex = {};
        return false;
    }

    // Upload 1x1 pixel via staging buffer (256-byte row alignment for WebGPU/Vulkan/Metal)
    auto sdesc              = GPUBufferDescriptor{};
    sdesc.label             = "material_tex_table_staging";
    sdesc.size              = 256;
    sdesc.usage             = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
    sdesc.mapped_at_creation = true;
    auto staging            = device.create_buffer(sdesc);
    if (staging.valid()) {
        if (auto range = staging.get_mapped_range<uint8_t>(); range.data) {
            range.data[0] = r;
            range.data[1] = g;
            range.data[2] = b;
            range.data[3] = a;
        }
        staging.unmap();

        auto cdesc  = GPUCommandBufferDescriptor{};
        cdesc.label = "material_tex_table_upload_cmd";
        cdesc.queue = GPUQueueType::DEFAULT;
        auto cmd    = device.create_command_buffer(cdesc);
        cmd.resource_barrier(state_transition(out_tex, undefined_texture_state(), copy_dst_texture_state()));

        GPUTexelCopyTextureInfo dst{};
        dst.texture   = out_tex.handle;
        dst.aspect    = GPUTextureAspect::COLOR;
        dst.mip_level = 0;
        dst.origin    = {0, 0, 0};

        GPUTexelCopyBufferInfo src{};
        src.buffer         = staging.handle;
        src.offset         = 0;
        src.bytes_per_row  = 256;
        src.rows_per_image = 1;

        cmd.copy_buffer_to_texture(src, dst, {1, 1, 1});
        cmd.resource_barrier(state_transition(out_tex, copy_dst_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
        cmd.submit();
        device.wait();
        staging.destroy();
    }

    return true;
}

MaterialTextureTable::~MaterialTextureTable()
{
    destroy();
}

bool MaterialTextureTable::init(GPUDevice dev, const SystemTextures* system_textures)
{
    if (valid()) {
        destroy();
    }

    if (!dev.valid()) {
        return false;
    }

    device = dev;

    if (system_textures &&
        system_textures->get_white_view().valid() &&
        system_textures->get_normal_view().valid() &&
        system_textures->get_black_view().valid()) {
        fallback_view_handles[SLOT_WHITE]       = system_textures->get_white_view();
        fallback_view_handles[SLOT_FLAT_NORMAL] = system_textures->get_normal_view();
        fallback_view_handles[SLOT_BLACK]       = system_textures->get_black_view();
    } else {
        if (!create_solid_fallback_texture(device, "mat_fallback_white", 255, 255, 255, 255, owned_fallback_textures[SLOT_WHITE], owned_fallback_views[SLOT_WHITE]) ||
            !create_solid_fallback_texture(device, "mat_fallback_normal", 128, 128, 255, 255, owned_fallback_textures[SLOT_FLAT_NORMAL], owned_fallback_views[SLOT_FLAT_NORMAL]) ||
            !create_solid_fallback_texture(device, "mat_fallback_black", 0, 0, 0, 255, owned_fallback_textures[SLOT_BLACK], owned_fallback_views[SLOT_BLACK])) {
            destroy();
            return false;
        }
        fallback_view_handles[SLOT_WHITE]       = owned_fallback_views[SLOT_WHITE].handle;
        fallback_view_handles[SLOT_FLAT_NORMAL] = owned_fallback_views[SLOT_FLAT_NORMAL].handle;
        fallback_view_handles[SLOT_BLACK]       = owned_fallback_views[SLOT_BLACK].handle;
    }

    auto make_sampler = [&](CString label, GPUFilterMode filter, GPUMipmapFilterMode mip, GPUAddressMode addr) -> GPUSampler {
        auto desc           = GPUSamplerDescriptor{};
        desc.label          = label;
        desc.min_filter     = filter;
        desc.mag_filter     = filter;
        desc.mipmap_filter  = mip;
        desc.address_mode_u = addr;
        desc.address_mode_v = addr;
        desc.address_mode_w = addr;
        return device.create_sampler(desc);
    };

    samplers[SAMPLER_LINEAR_REPEAT]  = make_sampler("mat_sampler_linear_repeat", GPUFilterMode::LINEAR, GPUMipmapFilterMode::LINEAR, GPUAddressMode::REPEAT);
    samplers[SAMPLER_LINEAR_CLAMP]   = make_sampler("mat_sampler_linear_clamp", GPUFilterMode::LINEAR, GPUMipmapFilterMode::LINEAR, GPUAddressMode::CLAMP_TO_EDGE);
    samplers[SAMPLER_NEAREST_REPEAT] = make_sampler("mat_sampler_nearest_repeat", GPUFilterMode::NEAREST, GPUMipmapFilterMode::NEAREST, GPUAddressMode::REPEAT);
    samplers[SAMPLER_NEAREST_CLAMP]  = make_sampler("mat_sampler_nearest_clamp", GPUFilterMode::NEAREST, GPUMipmapFilterMode::NEAREST, GPUAddressMode::CLAMP_TO_EDGE);

    Array<GPUBindGroupLayoutEntry, MAX_SAMPLERS + 1> entries{};
    for (uint i = 0; i < MAX_SAMPLERS; ++i) {
        entries[i].binding      = GPUBindingIndex{static_cast<ushort>(i)};
        entries[i].type         = GPUResourceType::SAMPLER;
        entries[i].count        = 1u;
        entries[i].visibility   = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT | GPUShaderStage::COMPUTE;
        entries[i].sampler.type = GPUSamplerBindingType::FILTERING;
    }

    entries[MAX_SAMPLERS].binding                = GPUBindingIndex{static_cast<ushort>(MAX_SAMPLERS)};
    entries[MAX_SAMPLERS].type                   = GPUResourceType::TEXTURE;
    entries[MAX_SAMPLERS].count                  = MAX_TEXTURES;
    entries[MAX_SAMPLERS].visibility             = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT | GPUShaderStage::COMPUTE;
    entries[MAX_SAMPLERS].texture.sample_type    = GPUTextureSampleType::FLOAT;
    entries[MAX_SAMPLERS].texture.view_dimension = GPUTextureViewDimension::x2D;

    auto bgl_desc     = GPUBindGroupLayoutDescriptor{};
    bgl_desc.label    = "material_texture_table_bgl";
    bgl_desc.entries  = entries;
    bind_group_layout = device.create_bind_group_layout(bgl_desc);

    auto heap_desc     = GPUBindGroupHeapDescriptor{};
    heap_desc.label    = "material_texture_table_heap";
    heap_desc.page_size = 64;
    bind_group_heap    = device.create_bind_group_heap(heap_desc);

    slots[SLOT_WHITE]       = fallback_view_handles[SLOT_WHITE];
    slots[SLOT_FLAT_NORMAL] = fallback_view_handles[SLOT_FLAT_NORMAL];
    slots[SLOT_BLACK]       = fallback_view_handles[SLOT_BLACK];
    for (uint i = FIRST_USER_SLOT; i < MAX_TEXTURES; ++i) {
        slots[i] = fallback_view_handles[SLOT_WHITE];
    }

    free_slots.clear();
    free_slots.reserve(MAX_TEXTURES - FIRST_USER_SLOT);
    for (uint i = MAX_TEXTURES; i > FIRST_USER_SLOT; --i) {
        free_slots.push_back(i - 1u);
    }

    guid_to_slot.clear();
    dirty = true;
    return valid();
}

void MaterialTextureTable::destroy()
{
    if (!device.valid()) {
        return;
    }

    cached_bind_group = {};
    if (bind_group_heap.valid()) {
        bind_group_heap.destroy();
        bind_group_heap = {};
    }
    if (bind_group_layout.valid()) {
        bind_group_layout.destroy();
        bind_group_layout = {};
    }
    for (auto& s : samplers) {
        if (s.valid()) {
            s.destroy();
            s = {};
        }
    }
    for (auto& v : owned_fallback_views) {
        if (v.valid()) {
            v.destroy();
            v = {};
        }
    }
    for (auto& t : owned_fallback_textures) {
        if (t.valid()) {
            t.destroy();
            t = {};
        }
    }
    fallback_view_handles.fill({});
    guid_to_slot.clear();
    free_slots.clear();
    slots.fill({});
    dirty  = true;
    device = {};
}

auto MaterialTextureTable::register_texture(AssetID texture_guid, GPUTextureViewHandle view) -> uint
{
    if (!valid() || !view.valid() || texture_guid == 0) {
        return INVALID_TEXTURE_INDEX;
    }

    if (auto it = guid_to_slot.find(texture_guid); it != guid_to_slot.end()) {
        slots[it->second] = view;
        dirty             = true;
        return it->second;
    }

    if (free_slots.empty()) {
        return INVALID_TEXTURE_INDEX;
    }

    const uint slot = free_slots.back();
    free_slots.pop_back();
    slots[slot]                = view;
    guid_to_slot[texture_guid] = slot;
    dirty                      = true;
    return slot;
}

void MaterialTextureTable::unregister_texture(AssetID texture_guid)
{
    auto it = guid_to_slot.find(texture_guid);
    if (it == guid_to_slot.end()) {
        return;
    }

    const uint slot = it->second;
    guid_to_slot.erase(it);
    if (slot >= FIRST_USER_SLOT && slot < MAX_TEXTURES) {
        slots[slot] = fallback_view_handles[SLOT_WHITE];
        free_slots.push_back(slot);
        dirty = true;
    }
}

auto MaterialTextureTable::lookup(AssetID texture_guid) const -> uint
{
    auto it = guid_to_slot.find(texture_guid);
    return it != guid_to_slot.end() ? it->second : INVALID_TEXTURE_INDEX;
}

auto MaterialTextureTable::get_bind_group() -> GPUBindGroup
{
    if (!valid()) {
        return {};
    }

    if (!dirty && cached_bind_group.valid()) {
        return cached_bind_group;
    }

    bind_group_heap.reset();

    Array<GPUBindGroupEntry, MAX_SAMPLERS + MAX_TEXTURES> entries{};
    for (uint i = 0; i < MAX_SAMPLERS; ++i) {
        auto& e   = entries[i];
        e.type    = GPUResourceType::SAMPLER;
        e.binding = i;
        e.index   = 0;
        e.sampler = samplers[i].handle;
    }
    for (uint i = 0; i < MAX_TEXTURES; ++i) {
        auto& e   = entries[MAX_SAMPLERS + i];
        e.type    = GPUResourceType::TEXTURE;
        e.binding = MAX_SAMPLERS;
        e.index   = i;
        e.texture = slots[i].valid() ? slots[i] : fallback_view_handles[SLOT_WHITE];
    }

    auto desc         = GPUBindGroupDescriptor{};
    desc.heap         = bind_group_heap;
    desc.layout       = bind_group_layout;
    desc.entries      = entries;
    cached_bind_group = device.create_bind_group(desc);
    dirty             = false;
    return cached_bind_group;
}
