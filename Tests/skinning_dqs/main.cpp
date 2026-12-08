#include "../skinning_lbs/SkinningTestApp.h"

using namespace lyra;
using namespace lyra::skinning_test;

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::skinning_dqs" * doctest::description("GPU compute DQS skinning with bent 2-bone procedural cylinder"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SkinningTestApp(desc, SkinningMode::DQS).run();
}
#endif

#ifdef LYRA_D3D12_SUPPORT
TEST_CASE("rhi::d3d12::skinning_dqs" * doctest::description("GPU compute DQS skinning with bent 2-bone procedural cylinder"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SkinningTestApp(desc, SkinningMode::DQS).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::skinning_dqs" * doctest::description("GPU compute DQS skinning with bent 2-bone procedural cylinder"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SkinningTestApp(desc, SkinningMode::DQS).run();
}
#endif

TEST_CASE("rhi::softgpu::skinning_dqs" * doctest::description("GPU compute DQS skinning with bent 2-bone procedural cylinder"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SkinningTestApp(desc, SkinningMode::DQS).run();
}
