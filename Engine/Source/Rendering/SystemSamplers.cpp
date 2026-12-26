#include <Lyra/Rendering/SystemSamplers.h>

using namespace lyra;

SystemSamplers::~SystemSamplers()
{
    shutdown();
}

SystemSamplers::SystemSamplers(SystemSamplers&& other) noexcept
    : linear_repeat(other.linear_repeat),
      linear_clamp(other.linear_clamp),
      nearest_repeat(other.nearest_repeat),
      nearest_clamp(other.nearest_clamp),
      shadow_compare(other.shadow_compare)
{
    other.linear_repeat  = {};
    other.linear_clamp   = {};
    other.nearest_repeat = {};
    other.nearest_clamp  = {};
    other.shadow_compare = {};
}

SystemSamplers& SystemSamplers::operator=(SystemSamplers&& other) noexcept
{
    if (this != &other) {
        shutdown();
        linear_repeat        = other.linear_repeat;
        linear_clamp         = other.linear_clamp;
        nearest_repeat       = other.nearest_repeat;
        nearest_clamp        = other.nearest_clamp;
        shadow_compare       = other.shadow_compare;
        other.linear_repeat  = {};
        other.linear_clamp   = {};
        other.nearest_repeat = {};
        other.nearest_clamp  = {};
        other.shadow_compare = {};
    }
    return *this;
}

bool SystemSamplers::init(GPUDevice device)
{
    shutdown();

    if (!device.valid()) {
        return false;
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

    linear_repeat  = make_sampler("sys_sampler_linear_repeat", GPUFilterMode::LINEAR, GPUMipmapFilterMode::LINEAR, GPUAddressMode::REPEAT);
    linear_clamp   = make_sampler("sys_sampler_linear_clamp", GPUFilterMode::LINEAR, GPUMipmapFilterMode::LINEAR, GPUAddressMode::CLAMP_TO_EDGE);
    nearest_repeat = make_sampler("sys_sampler_nearest_repeat", GPUFilterMode::NEAREST, GPUMipmapFilterMode::NEAREST, GPUAddressMode::REPEAT);
    nearest_clamp  = make_sampler("sys_sampler_nearest_clamp", GPUFilterMode::NEAREST, GPUMipmapFilterMode::NEAREST, GPUAddressMode::CLAMP_TO_EDGE);

    auto shadow_desc           = GPUSamplerDescriptor{};
    shadow_desc.label          = "sys_sampler_shadow_compare";
    shadow_desc.min_filter     = GPUFilterMode::LINEAR;
    shadow_desc.mag_filter     = GPUFilterMode::LINEAR;
    shadow_desc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
    shadow_desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    shadow_desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    shadow_desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    shadow_desc.compare_enable = true;
    shadow_desc.compare        = GPUCompareFunction::LESS_EQUAL;
    shadow_compare             = device.create_sampler(shadow_desc);

    if (!valid()) {
        shutdown();
        return false;
    }

    return true;
}

void SystemSamplers::shutdown()
{
    if (linear_repeat.valid()) {
        linear_repeat.destroy();
        linear_repeat = {};
    }
    if (linear_clamp.valid()) {
        linear_clamp.destroy();
        linear_clamp = {};
    }
    if (nearest_repeat.valid()) {
        nearest_repeat.destroy();
        nearest_repeat = {};
    }
    if (nearest_clamp.valid()) {
        nearest_clamp.destroy();
        nearest_clamp = {};
    }
    if (shadow_compare.valid()) {
        shadow_compare.destroy();
        shadow_compare = {};
    }
}
