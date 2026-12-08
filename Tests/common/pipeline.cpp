#include "pipeline.h"

static GPUShaderModule create_shader_from_blob(GPUDevice& device, CString label, const ShaderBlob& code)
{
    auto desc  = GPUShaderModuleDescriptor{};
    desc.label = label;
    desc.data  = code.data;
    desc.size  = code.size;
    return device.create_shader_module(desc);
}

void SimplePipeline::init_color_state(GPUTextureFormat format, bool color_write)
{
    auto color_state         = GPUColorTargetState{};
    color_state.format       = format;
    color_state.blend_enable = false;
    if (!color_write)
        color_state.write_mask = GPUColorWrite::NONE;
    rstates.push_back(color_state);
}

void SimplePipeline::init_color_state(GPUTextureFormat format, GPUColorWriteFlags write_mask)
{
    auto color_state         = GPUColorTargetState{};
    color_state.format       = format;
    color_state.blend_enable = false;
    color_state.write_mask   = write_mask;
    rstates.push_back(color_state);
}

void SimplePipeline::init_blend_state(GPUTextureFormat format, const GPUBlendState& blend, bool color_write)
{
    auto color_state         = GPUColorTargetState{};
    color_state.format       = format;
    color_state.blend_enable = true;
    color_state.blend        = blend;
    if (!color_write)
        color_state.write_mask = GPUColorWrite::NONE;
    rstates.push_back(color_state);
}

void SimplePipeline::init_depth_state(GPUTextureFormat format)
{
    init_depth_state(format, GPUCompareFunction::LESS, true);
}

void SimplePipeline::init_depth_state(GPUTextureFormat format, GPUCompareFunction compare, bool depth_write)
{
    if (!dsstate.has_value()) dsstate = GPUDepthStencilState{};

    auto& state               = dsstate.value();
    state.format              = format;
    state.depth_compare       = compare;
    state.depth_write_enabled = depth_write;
}

void SimplePipeline::init_stencil_state(GPUTextureFormat format)
{
    if (!dsstate.has_value()) dsstate = GPUDepthStencilState{};

    auto& state                       = dsstate.value();
    state.format                      = format;
    state.depth_compare               = GPUCompareFunction::ALWAYS;
    state.depth_write_enabled         = false;
    state.stencil_read_mask           = 0x0;
    state.stencil_write_mask          = 0x1;
    state.stencil_front.depth_fail_op = GPUStencilOperation::KEEP;
    state.stencil_front.compare       = GPUCompareFunction::ALWAYS;
    state.stencil_front.pass_op       = GPUStencilOperation::REPLACE;
    state.stencil_front.fail_op       = GPUStencilOperation::REPLACE;
    state.stencil_back                = state.stencil_front;
}

void SimplePipeline::init_depth_stencil_state(GPUTextureFormat format)
{
    if (!dsstate.has_value()) dsstate = GPUDepthStencilState{};

    auto& state                       = dsstate.value();
    state.format                      = format;
    state.depth_compare               = GPUCompareFunction::ALWAYS;
    state.depth_write_enabled         = true;
    state.stencil_read_mask           = 0x1;
    state.stencil_write_mask          = 0x0;
    state.stencil_front.depth_fail_op = GPUStencilOperation::KEEP;
    state.stencil_front.compare       = GPUCompareFunction::EQUAL;
    state.stencil_front.pass_op       = GPUStencilOperation::KEEP; // don't modify stencil
    state.stencil_front.fail_op       = GPUStencilOperation::KEEP; // don't modify stencil
    state.stencil_back                = state.stencil_front;
}

void SimplePipeline::init_vshader(GPUDevice& device, ShaderModule* module, CString entry)
{
    auto code = module->get_shader_blob(entry);
    if (!code) return;
    vshader       = create_shader_from_blob(device, "vertex_shader", *code);
    vshader_entry = entry;
}

void SimplePipeline::init_fshader(GPUDevice& device, ShaderModule* module, CString entry)
{
    auto code = module->get_shader_blob(entry);
    if (!code) return;
    fshader       = create_shader_from_blob(device, "fragment_shader", *code);
    fshader_entry = entry;
}

void SimplePipeline::init_cshader(GPUDevice& device, ShaderModule* module, CString entry)
{
    auto code = module->get_shader_blob(entry);
    if (!code) return;
    cshader       = create_shader_from_blob(device, "compute_shader", *code);
    cshader_entry = entry;
}

void SimplePipeline::init_vshader(GPUDevice& device, const ShaderAsset& asset, CString entry)
{
    auto code = asset.find_blob(entry);
    if (!code) return;
    vshader       = create_shader_from_blob(device, "vertex_shader", *code);
    vshader_entry = entry;
}

void SimplePipeline::init_fshader(GPUDevice& device, const ShaderAsset& asset, CString entry)
{
    auto code = asset.find_blob(entry);
    if (!code) return;
    fshader       = create_shader_from_blob(device, "fragment_shader", *code);
    fshader_entry = entry;
}

void SimplePipeline::init_cshader(GPUDevice& device, const ShaderAsset& asset, CString entry)
{
    auto code = asset.find_blob(entry);
    if (!code) return;
    cshader       = create_shader_from_blob(device, "compute_shader", *code);
    cshader_entry = entry;
}

void SimplePipeline::init_playout(GPUDevice& device, ShaderReflection* reflection)
{
    if (auto bg_layouts = reflection->get_bind_group_layouts()) {
        for (auto& desc : *bg_layouts) {
            auto blayout = device.create_bind_group_layout(desc);
            blayouts.push_back(blayout);
        }
    }

    auto desc               = GPUPipelineLayoutDescriptor{};
    desc.bind_group_layouts = blayouts;
    desc.immediate_size     = reflection->get_immediate_size().value_or(0);
    playout                 = device.create_pipeline_layout(desc);
}

void SimplePipeline::init_playout(GPUDevice& device, const ShaderAsset& asset)
{
    for (const auto& info : asset.bind_group_layouts) {
        auto desc    = GPUBindGroupLayoutDescriptor{};
        desc.label   = info.label.empty() ? nullptr : info.label.c_str();
        desc.entries = Span<GPUBindGroupLayoutEntry>(
            const_cast<GPUBindGroupLayoutEntry*>(info.entries.data()),
            info.entries.size());
        blayouts.push_back(device.create_bind_group_layout(desc));
    }

    auto desc               = GPUPipelineLayoutDescriptor{};
    desc.bind_group_layouts = blayouts;
    desc.immediate_size     = asset.immediate_size;
    playout                 = device.create_pipeline_layout(desc);
}

void SimpleComputePipeline::init_pipeline(GPUDevice& device, ShaderReflection* reflection)
{
    auto desc                = GPUComputePipelineDescriptor{};
    desc.layout              = playout;
    desc.compute.module      = cshader;
    desc.compute.entry_point = cshader_entry;

    pipeline = device.create_compute_pipeline(desc);
}

void SimpleRenderPipeline::init_pipeline(GPUDevice& device, ShaderReflection* reflection)
{
    // vertex buffer layout
    auto attribs = reflection->get_vertex_attributes(this->attributes);
    auto layout  = GPUVertexBufferLayout{};
    if (attribs) {
        layout.attributes = *attribs;
    }
    layout.array_stride = vstride;
    layout.step_mode    = GPUVertexStepMode::VERTEX;

    auto desc                         = GPURenderPipelineDescriptor{};
    desc.layout                       = playout;
    desc.primitive.cull_mode          = GPUCullMode::NONE;
    desc.primitive.topology           = GPUPrimitiveTopology::TRIANGLE_LIST;
    desc.primitive.front_face         = GPUFrontFace::CCW;
    desc.primitive.strip_index_format = GPUIndexFormat::UINT32;
    if (primitive.has_value()) desc.primitive = primitive.value();
    desc.depth_stencil.depth_compare           = GPUCompareFunction::ALWAYS;
    desc.depth_stencil.depth_write_enabled     = false;
    desc.multisample.alpha_to_coverage_enabled = false;
    desc.multisample.count                     = 1;
    desc.vertex.module                         = vshader;
    desc.vertex.entry_point                    = vshader_entry;
    desc.fragment.module                       = fshader;
    desc.fragment.entry_point                  = fshader_entry;
    desc.vertex.buffers                        = layout;
    desc.fragment.targets                      = rstates;
    if (dsstate.has_value()) desc.depth_stencil = dsstate.value();

    pipeline = device.create_render_pipeline(desc);
}
