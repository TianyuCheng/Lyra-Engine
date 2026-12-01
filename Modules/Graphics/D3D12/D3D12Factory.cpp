// reference: https://alain.xyz/blog/raw-directx12
#include "D3D12Utils.h"

// instance apis
bool api::create_instance(const RHIDescriptor& desc)
{
    auto rhi = std::make_unique<D3D12RHI>();

    // record rhi flags
    rhi->rhiflags = desc.flags;

    uint factory_flags = 0;

    // create a Debug Controller to track errors
    if (desc.flags.contains(RHIFlag::DEBUG) || desc.flags.contains(RHIFlag::VALIDATION)) {
        ID3D12Debug* dc;
        ThrowIfFailed(D3D12GetDebugInterface(IID_PPV_ARGS(&dc)));
        ThrowIfFailed(dc->QueryInterface(IID_PPV_ARGS(&rhi->debug_control)));

        rhi->debug_control->EnableDebugLayer();

        if (desc.flags.contains(RHIFlag::VALIDATION)) {
            rhi->debug_control->SetEnableSynchronizedCommandQueueValidation(TRUE);

            // GPU-Based Validation instruments shaders/PSOs and every draw/dispatch on the GPU,
            // making execution significantly slower; keep CPU debug-layer validation on by default
            // and allow opting into GBV via LYRA_D3D12_GPU_VALIDATION=1.
            if (const char* gbv = std::getenv("LYRA_D3D12_GPU_VALIDATION"); gbv && std::string_view(gbv) == "1") {
                rhi->debug_control->SetEnableGPUBasedValidation(true);
            }
        }

        factory_flags |= DXGI_CREATE_FACTORY_DEBUG;

        dc->Release();
        dc = nullptr;
    }

    // create DXGI factory
    ThrowIfFailed(CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&rhi->factory)));

    set_rhi(rhi.release());
    return true;
}

void api::delete_instance()
{
    auto rhi = get_rhi();
    if (!rhi) return;

    if (rhi->debug_control) {
        rhi->debug_control->Release();
        rhi->debug_control = nullptr;
    }

    if (rhi->factory) {
        rhi->factory->Release();
        rhi->factory = nullptr;
    }

    delete rhi;
    set_rhi(nullptr);
}
