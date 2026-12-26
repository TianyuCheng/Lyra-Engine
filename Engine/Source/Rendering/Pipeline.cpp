#include <Lyra/Utilities/Logger.h>
#include <Lyra/Rendering/Pipeline.h>

using namespace lyra;

#pragma region PreparedShader
struct PreparedShader
{
    ReflectedPipelineLayout     layout;
    Optional<ShaderAsset>       cached_shader;
    Optional<Own<ShaderModule>> compiled_module;

    Optional<ShaderBlob> blob(CString entry_point) const;
};

Optional<ShaderBlob> PreparedShader::blob(CString entry_point) const
{
    if (cached_shader) {
        return cached_shader->find_blob(entry_point);
    }
    if (compiled_module && *compiled_module) {
        auto res = (*compiled_module)->get_shader_blob(entry_point);
        if (res) {
            return *res;
        }
    }
    return std::nullopt;
}
#pragma endregion PreparedShader

#pragma region PipelineBuildContext
static Result<ReflectedPipelineLayout> reflect_layout_from_module(
    GPUDevice                       device,
    Compiler                        compiler,
    const PipelineShaderDescriptor& shader_desc,
    const ShaderModule&             module,
    View<ShaderEntryPoint>          extra_entries = {});

struct PipelineBuildContext
{
    GPUDevice    device;
    Compiler     compiler;
    FileLoader*  loader = nullptr;
    ShaderCache* cache  = nullptr;

    const PipelineShaderDescriptor& shader;

    Result<ReflectedPipelineLayout> synthesize_layout(const ShaderAsset& shader_asset) const;
    Optional<Result<ShaderAsset>>   resolve_shader(View<StringView> entry_points) const;
    Result<PreparedShader>          prepare(View<StringView> entry_points, bool is_compute);
    Result<GPUShaderModule>         create_stage(const PreparedShader& prepared, StringView entry_name) const;
};

Result<ReflectedPipelineLayout> PipelineBuildContext::synthesize_layout(const ShaderAsset& shader_asset) const
{
    ReflectedPipelineLayout result{};
    result.immediate_size = shader_asset.immediate_size;

    Vector<GPUBindGroupLayoutHandle> bgl_handles;
    for (usize i = 0; i < shader_asset.bind_group_layouts.size(); ++i) {
        const auto& info = shader_asset.bind_group_layouts[i];

        GPUBindGroupLayoutDescriptor bg_desc{};
        bg_desc.label   = info.label.empty() ? nullptr : info.label.c_str();
        bg_desc.entries = Span<GPUBindGroupLayoutEntry>(
            const_cast<GPUBindGroupLayoutEntry*>(info.entries.data()),
            info.entries.size());

        auto bgl = device.create_bind_group_layout(bg_desc);
        if (!bgl.valid()) {
            result.destroy();
            return tl::make_unexpected("failed to create bind group layout index " + std::to_string(i));
        }

        result.bind_group_layouts.push_back(bgl);
        bgl_handles.push_back(bgl.handle);

        if (!info.label.empty()) {
            result.bind_group_locations[info.label] = static_cast<uint>(i);
        }
    }

    GPUPipelineLayoutDescriptor playout_desc{};
    playout_desc.bind_group_layouts = Span<GPUBindGroupLayoutHandle>(bgl_handles.data(), bgl_handles.size());
    playout_desc.immediate_size     = result.immediate_size;

    result.layout = device.create_pipeline_layout(playout_desc);
    if (!result.layout.valid()) {
        result.destroy();
        return tl::make_unexpected("failed to create hardware pipeline layout for " + shader.module);
    }

    return result;
}

Optional<Result<ShaderAsset>> PipelineBuildContext::resolve_shader(View<StringView> entry_points) const
{
    // aot cooked .shader loaded directly via VFS without invoking Slang
    if (loader && StringView(shader.module).ends_with(".shader")) {
        auto content = loader->read<uint8_t>(shader.module.c_str());
        if (!content || content->empty()) {
            return tl::make_unexpected("failed to read cooked shader asset '" + shader.module + "'");
        }
        return ShaderAsset::deserialize_binary(content->data(), content->size());
    }

    // jit disk cache (if enabled and attached)
    if (cache && cache->is_enabled()) {
        auto target = resolve_compile_target(CompileTarget::AUTO, device.backend());
        return ShaderCache::compile(cache, compiler, loader, target,
            {.path = shader.module.c_str(), .defines = shader.defines}, entry_points);
    }

    return std::nullopt;
}

Result<PreparedShader> PipelineBuildContext::prepare(View<StringView> entry_points, bool is_compute)
{
    if (auto resolved = resolve_shader(entry_points)) {
        if (!*resolved) {
            return tl::make_unexpected(resolved->error());
        }
        auto synth = synthesize_layout(**resolved);
        if (!synth) {
            return tl::make_unexpected("layout synthesis failed for '" + shader.module + "': " + synth.error());
        }
        return PreparedShader{
            .layout          = std::move(*synth),
            .cached_shader   = std::move(**resolved),
            .compiled_module = std::nullopt,
        };
    }

    CompileDescriptor cdesc{};
    cdesc.path    = shader.module.c_str();
    cdesc.defines = shader.defines;

    auto mod = compiler.compile(cdesc);
    if (!mod) {
        return tl::make_unexpected("failed to compile shader module '" + shader.module + "': " + mod.error());
    }

    PipelineShaderDescriptor refl_shader = shader;
    if (is_compute) {
        refl_shader.vertex_entry.clear();
        refl_shader.fragment_entry.clear();
    } else {
        refl_shader.compute_entry.clear();
    }

    auto refl_layout = reflect_layout_from_module(device, compiler, refl_shader, **mod);
    if (!refl_layout) {
        return tl::make_unexpected("reflection failed for '" + shader.module + "': " + refl_layout.error());
    }

    return PreparedShader{
        .layout          = std::move(*refl_layout),
        .cached_shader   = std::nullopt,
        .compiled_module = std::move(*mod),
    };
}

Result<GPUShaderModule> PipelineBuildContext::create_stage(const PreparedShader& prepared, StringView entry_name) const
{
    String entry_str(entry_name);
    auto   blob = prepared.blob(entry_str.c_str());
    if (!blob || !blob->data || blob->size == 0) {
        return tl::make_unexpected("failed to get shader blob for entry '" + entry_str + "'");
    }

    auto label_str = shader.module + ":" + entry_str;

    GPUShaderModuleDescriptor desc{};
    desc.label = label_str.c_str();
    desc.data  = blob->data;
    desc.size  = blob->size;

    auto stage = device.create_shader_module(desc);
    if (!stage.valid()) {
        return tl::make_unexpected("device failed to create shader module: " + label_str);
    }
    return stage;
}
#pragma endregion PipelineBuildContext

#pragma region PipelineReflection
static Result<ReflectedPipelineLayout> reflect_layout_from_module(
    GPUDevice                       device,
    Compiler                        compiler,
    const PipelineShaderDescriptor& shader_desc,
    const ShaderModule&             module,
    View<ShaderEntryPoint>          extra_entries)
{
    Vector<ShaderEntryPoint> entries;
    if (!shader_desc.vertex_entry.empty() && !shader_desc.fragment_entry.empty()) {
        entries.push_back({module, shader_desc.vertex_entry.c_str()});
        entries.push_back({module, shader_desc.fragment_entry.c_str()});
    } else if (!shader_desc.compute_entry.empty()) {
        entries.push_back({module, shader_desc.compute_entry.c_str()});
    } else if (!shader_desc.vertex_entry.empty()) {
        entries.push_back({module, shader_desc.vertex_entry.c_str()});
    }
    for (const auto& extra : extra_entries) {
        entries.push_back(extra);
    }

    auto reflection = compiler.reflect(entries);
    if (!reflection) {
        return tl::make_unexpected("compiler reflection query failed for " + shader_desc.module + ": " + reflection.error());
    }

    ReflectedPipelineLayout result{};

    auto bg_layouts = (*reflection)->get_bind_group_layouts();
    if (!bg_layouts) {
        return tl::make_unexpected("failed to get bind group layouts: " + bg_layouts.error());
    }
    result.bind_group_descriptors.assign(bg_layouts->begin(), bg_layouts->end());
    result.immediate_size = (*reflection)->get_immediate_size().value_or(0);

    Vector<GPUBindGroupLayoutHandle> bgl_handles;
    for (usize i = 0; i < result.bind_group_descriptors.size(); ++i) {
        const auto& bg_desc = result.bind_group_descriptors[i];
        auto        bgl     = device.create_bind_group_layout(bg_desc);
        if (!bgl.valid()) {
            result.destroy();
            return tl::make_unexpected("failed to create bind group layout index " + std::to_string(i));
        }

        result.bind_group_layouts.push_back(bgl);
        bgl_handles.push_back(bgl.handle);

        if (bg_desc.label) {
            result.bind_group_locations[bg_desc.label] = static_cast<uint>(i);
        }
    }

    GPUPipelineLayoutDescriptor playout_desc{};
    playout_desc.bind_group_layouts = Span<GPUBindGroupLayoutHandle>(bgl_handles.data(), bgl_handles.size());
    playout_desc.immediate_size     = result.immediate_size;

    result.layout = device.create_pipeline_layout(playout_desc);
    if (!result.layout.valid()) {
        result.destroy();
        return tl::make_unexpected("failed to create hardware pipeline layout for " + shader_desc.module);
    }

    return result;
}

Result<ReflectedPipelineLayout> PipelineReflection::reflect_layout(
    GPUDevice                       device,
    Compiler                        compiler,
    FileLoader*                     loader,
    const PipelineShaderDescriptor& shader_desc,
    View<ShaderEntryPoint>          extra_entries)
{
    CompileDescriptor desc{};
    desc.path    = shader_desc.module.c_str();
    desc.defines = shader_desc.defines;

    auto module = compiler.compile(desc);
    if (!module) {
        return tl::make_unexpected("reflection failed, cannot compile module '" + shader_desc.module + "': " + module.error());
    }

    return reflect_layout_from_module(device, compiler, shader_desc, **module, extra_entries);
}

Result<ReflectedPipelineLayout> PipelineReflection::reflect_render_layout(
    GPUDevice                       device,
    Compiler                        compiler,
    FileLoader*                     loader,
    const PipelineShaderDescriptor& shader_desc)
{
    PipelineShaderDescriptor render_shader = shader_desc;
    render_shader.compute_entry.clear();
    return reflect_layout(device, compiler, loader, render_shader);
}

Result<ReflectedPipelineLayout> PipelineReflection::reflect_compute_layout(
    GPUDevice                       device,
    Compiler                        compiler,
    FileLoader*                     loader,
    const PipelineShaderDescriptor& shader_desc)
{
    PipelineShaderDescriptor compute_shader = shader_desc;
    compute_shader.vertex_entry.clear();
    compute_shader.fragment_entry.clear();
    return reflect_layout(device, compiler, loader, compute_shader);
}
#pragma endregion PipelineReflection

#pragma region RenderPipelineBuilder
RenderPipelineBuilder::RenderPipelineBuilder(GPUDevice dev, Compiler comp, FileLoader* loader)
    : device(dev), compiler(comp), loader(loader)
{
    asset.pipeline_type = PipelineType::RENDER;
}

RenderPipelineBuilder& RenderPipelineBuilder::from_asset(const PipelineAsset& a)
{
    asset          = a;
    custom_targets = !a.targets.empty();
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::from_asset(StringView virtual_path)
{
    if (!loader) {
        error_message = "no FileLoader available to read pipeline asset: " + String(virtual_path);
        return *this;
    }
    auto data = loader->read<char>(String(virtual_path).c_str());
    if (!data || data->empty()) {
        error_message = "failed to read pipeline asset file: " + String(virtual_path);
        return *this;
    }
    String text(data->data(), data->size());
    asset          = PipelineAsset::deserialize_toml(text);
    custom_targets = !asset.targets.empty();
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_shader(const PipelineShaderDescriptor& shader)
{
    asset.shader = shader;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_shader_module(StringView module_path)
{
    asset.shader.module = String(module_path);
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_vertex_entry(StringView entry)
{
    asset.shader.vertex_entry = String(entry);
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_fragment_entry(StringView entry)
{
    asset.shader.fragment_entry = String(entry);
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_macro(StringView key, StringView value)
{
    return with_define(key, value);
}

RenderPipelineBuilder& RenderPipelineBuilder::with_define(StringView key, StringView value)
{
    for (auto& def : asset.shader.defines) {
        if (def.key == key) {
            def.value = String(value);
            return *this;
        }
    }
    asset.shader.defines.push_back(ShaderDefine{String(key), String(value)});
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_defines(View<ShaderDefine> defs)
{
    for (const auto& def : defs) {
        with_define(def.key, def.value);
    }
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_vertex_layouts(View<GPUVertexBufferLayout> layouts)
{
    vertex_layouts.assign(layouts.begin(), layouts.end());
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_vertex_layout(const GPUVertexBufferLayout& layout)
{
    vertex_layouts.push_back(layout);
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_primitive(const GPUPrimitiveState& primitive)
{
    asset.primitive = primitive;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_topology(GPUPrimitiveTopology topology)
{
    asset.primitive.topology = topology;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_cull_mode(GPUCullMode cull_mode)
{
    asset.primitive.cull_mode = cull_mode;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_front_face(GPUFrontFace front_face)
{
    asset.primitive.front_face = front_face;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_depth_stencil(const GPUDepthStencilState& ds)
{
    asset.depth_stencil = ds;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_depth_stencil(
    GPUTextureFormat   format,
    bool               write_enabled,
    GPUCompareFunction compare)
{
    GPUDepthStencilState ds{};
    ds.format              = format;
    ds.depth_write_enabled = write_enabled;
    ds.depth_compare       = compare;
    asset.depth_stencil    = ds;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::without_depth_stencil()
{
    asset.depth_stencil = std::nullopt;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_multisample(const GPUMultisampleState& ms)
{
    asset.multisample = ms;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_targets(View<GPUColorTargetState> targets)
{
    asset.targets.assign(targets.begin(), targets.end());
    custom_targets = true;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_target(const GPUColorTargetState& target)
{
    if (!custom_targets) {
        asset.targets.clear();
        custom_targets = true;
    }
    asset.targets.push_back(target);
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_target(
    GPUTextureFormat   format,
    BlendPreset        blend,
    GPUColorWriteFlags write_mask)
{
    GPUColorTargetState target{};
    target.format       = format;
    target.blend        = get_blend_preset(blend);
    target.blend_enable = (blend != BlendPreset::NONE);
    target.write_mask   = write_mask;
    return with_target(target);
}

RenderPipelineBuilder& RenderPipelineBuilder::with_label(CString l)
{
    label = l;
    return *this;
}

RenderPipelineBuilder& RenderPipelineBuilder::with_shader_cache(ShaderCache* cache)
{
    shader_cache = cache;
    return *this;
}

Result<RenderPipelineBundle> RenderPipelineBuilder::build()
{
    if (error_message) {
        return make_unexpected("RenderPipelineBuilder: {}", *error_message);
    }

    PipelineBuildContext ctx{device, compiler, loader, shader_cache, asset.shader};

    StringView entry_points[] = {
        asset.shader.vertex_entry,
        asset.shader.fragment_entry,
    };

    auto prepared = ctx.prepare(entry_points, false);
    if (!prepared) {
        return make_unexpected("RenderPipelineBuilder: {}", prepared.error());
    }

    auto vshader = ctx.create_stage(*prepared, asset.shader.vertex_entry);
    if (!vshader) {
        prepared->layout.destroy();
        return make_unexpected("RenderPipelineBuilder: {}", vshader.error());
    }

    auto fshader = ctx.create_stage(*prepared, asset.shader.fragment_entry);
    if (!fshader) {
        vshader->destroy();
        prepared->layout.destroy();
        return make_unexpected("RenderPipelineBuilder: {}", fshader.error());
    }

    // construct GPURenderPipelineDescriptor
    Vector<GPUColorTargetState> target_storage;

    auto pdesc                 = asset.to_render_descriptor(target_storage);
    pdesc.layout               = prepared->layout.layout.handle;
    pdesc.vertex.module        = vshader->handle;
    pdesc.vertex.entry_point   = asset.shader.vertex_entry.c_str();
    pdesc.vertex.buffers       = vertex_layouts;
    pdesc.fragment.module      = fshader->handle;
    pdesc.fragment.entry_point = asset.shader.fragment_entry.c_str();
    pdesc.label                = label ? label : asset.shader.module.c_str();

    auto pipeline = device.create_render_pipeline(pdesc);

    if (!pipeline.valid()) {
        vshader->destroy();
        fshader->destroy();
        prepared->layout.destroy();
        return make_unexpected("RenderPipelineBuilder: device failed to create render pipeline: {}", pdesc.label ? pdesc.label : "(unlabeled)");
    }

    Vector<GPUShaderModule> sms;
    sms.push_back(*vshader);
    sms.push_back(*fshader);

    return RenderPipelineBundle{
        .pipeline = pipeline,
        .layout   = std::move(prepared->layout),
        .shaders  = std::move(sms),
    };
}
#pragma endregion RenderPipelineBuilder

#pragma region ComputePipelineBuilder

ComputePipelineBuilder::ComputePipelineBuilder(GPUDevice dev, Compiler comp, FileLoader* loader)
    : device(dev), compiler(comp), loader(loader)
{
    asset.pipeline_type = PipelineType::COMPUTE;
}

ComputePipelineBuilder& ComputePipelineBuilder::from_asset(const PipelineAsset& a)
{
    asset = a;
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::from_asset(StringView virtual_path)
{
    if (!loader) {
        error_message = "no FileLoader available to read pipeline asset: " + String(virtual_path);
        return *this;
    }
    auto data = loader->read<char>(String(virtual_path).c_str());
    if (!data || data->empty()) {
        error_message = "failed to read pipeline asset file: " + String(virtual_path);
        return *this;
    }
    String text(data->data(), data->size());
    asset = PipelineAsset::deserialize_toml(text);
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_shader(const PipelineShaderDescriptor& shader)
{
    asset.shader = shader;
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_shader_module(StringView module_path)
{
    asset.shader.module = String(module_path);
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_compute_entry(StringView entry)
{
    asset.shader.compute_entry = String(entry);
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_macro(StringView key, StringView value)
{
    return with_define(key, value);
}

ComputePipelineBuilder& ComputePipelineBuilder::with_define(StringView key, StringView value)
{
    for (auto& def : asset.shader.defines) {
        if (def.key == key) {
            def.value = String(value);
            return *this;
        }
    }
    asset.shader.defines.push_back(ShaderDefine{String(key), String(value)});
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_defines(View<ShaderDefine> defs)
{
    for (const auto& def : defs) {
        with_define(def.key, def.value);
    }
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_label(CString l)
{
    label = l;
    return *this;
}

ComputePipelineBuilder& ComputePipelineBuilder::with_shader_cache(ShaderCache* cache)
{
    shader_cache = cache;
    return *this;
}

Result<ComputePipelineBundle> ComputePipelineBuilder::build()
{
    if (error_message) {
        return make_unexpected("ComputePipelineBuilder: {}", *error_message);
    }

    PipelineBuildContext ctx{device, compiler, loader, shader_cache, asset.shader};
    StringView           entry_points[] = {asset.shader.compute_entry};

    auto prepared = ctx.prepare(entry_points, true);
    if (!prepared) {
        return make_unexpected("ComputePipelineBuilder: {}", prepared.error());
    }

    auto cshader = ctx.create_stage(*prepared, asset.shader.compute_entry);
    if (!cshader) {
        prepared->layout.destroy();
        return make_unexpected("ComputePipelineBuilder: {}", cshader.error());
    }

    // construct GPUComputePipelineDescriptor
    auto pdesc                = asset.to_compute_descriptor();
    pdesc.layout              = prepared->layout.layout.handle;
    pdesc.compute.module      = cshader->handle;
    pdesc.compute.entry_point = asset.shader.compute_entry.c_str();
    pdesc.label               = label ? label : asset.shader.module.c_str();

    auto pipeline = device.create_compute_pipeline(pdesc);
    if (!pipeline.valid()) {
        cshader->destroy();
        prepared->layout.destroy();
        return make_unexpected("ComputePipelineBuilder: device failed to create compute pipeline: {}", pdesc.label ? pdesc.label : "(unlabeled)");
    }

    Vector<GPUShaderModule> sms;
    sms.push_back(*cshader);

    return ComputePipelineBundle{
        .pipeline = pipeline,
        .layout   = std::move(prepared->layout),
        .shaders  = std::move(sms),
    };
}

#pragma endregion ComputePipelineBuilder
