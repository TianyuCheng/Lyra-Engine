
#include <Lyra/Graphics.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities/Hash.h>

using namespace lyra;

static Result<ShaderAsset> compile_stages(
    GPUDevice device, Compiler compiler, const RendererDescriptor& renderer,
    const CompileDescriptor& desc, View<StringView> entries)
{
    return ShaderCache::compile(renderer.shader_cache, compiler, renderer.file_loader,
        resolve_compile_target(CompileTarget::AUTO, device.backend()),
        desc, entries);
}

static String slang_module_from_shader_path(const Path& shader_path)
{
    String path_str = shader_path.string();
    if (path_str == "sys://Shaders/Forward/Forward.slang") {
        return "Shading.Standard";
    }

    auto marker = path_str.find("Shaders/");
    if (marker != String::npos) {
        path_str = path_str.substr(marker + 8);
    } else {
        auto scheme = path_str.find("://");
        if (scheme != String::npos) {
            path_str = path_str.substr(scheme + 3);
        }
    }

    const String ext = ".slang";
    if (path_str.size() >= ext.size() && path_str.compare(path_str.size() - ext.size(), ext.size(), ext) == 0) {
        path_str.resize(path_str.size() - ext.size());
    }
    std::replace(path_str.begin(), path_str.end(), '/', '.');
    return path_str;
}

static float uint_bits_as_float(uint v)
{
    float f = 0.0f;
    std::memcpy(&f, &v, sizeof(f));
    return f;
}

static float resolve_exposure_scale(const RenderView& view)
{
    return (view.exposure_scale > 0.0f) ? view.exposure_scale : (1.0f / (1.2f * 8192.0f));
}

static FrameTimeContext resolve_frame_time(const RenderFrameContext& ctx)
{
    const bool has_ctx_time = (ctx.time.total_time != 0.0f || ctx.time.delta_time != 0.0f || ctx.time.frame_index != 0);
    return has_ctx_time ? ctx.time : ctx.scene.time;
}

static GPUBufferSlice resolve_frame_uniforms_slice(const RenderFrameContext& ctx, FrameGraphContext* fctx)
{
    if (ctx.frame_uniforms && ctx.frame_uniforms->valid()) {
        return ctx.frame_uniforms->slice;
    }
    if (fctx && fctx->frame_uniforms && fctx->frame_uniforms->valid()) {
        return fctx->frame_uniforms->slice;
    }
    return fctx->create_uniform(FrameUniformsData::from_time(resolve_frame_time(ctx)));
}

static GPUVisCameraData build_vis_camera_data(const RenderFrameContext& ctx, GPUExtent2D extent)
{
    GPUVisCameraData cam{};
    cam.view_proj      = ctx.view.view_projection;
    cam.inv_view_proj  = glm::inverse(ctx.view.view_projection);
    cam.camera_pos_fov = Vector4(ctx.view.camera_position, glm::radians(ctx.view.fov));

    const float exposure_scale  = resolve_exposure_scale(ctx.view);
    Vector3     light_dir       = glm::normalize(Vector3(0.5f, 0.8f, 0.6f));
    Vector3     light_color     = Vector3(1.0f);
    float       light_intensity = 1.0f;
    if (!ctx.scene.directional_lights.empty()) {
        const auto& sun = ctx.scene.directional_lights[0];
        const float len = glm::length(sun.direction);
        if (len > 1e-5f) {
            light_dir = -sun.direction / len;
        }
        light_color     = sun.color;
        light_intensity = std::max(sun.intensity * exposure_scale, 0.0f);
    }

    cam.light_dir_intensity = Vector4(light_dir, light_intensity);
    cam.light_color_ambient = Vector4(light_color, ctx.scene.ambient_intensity);
    cam.ambient_color_pad   = Vector4(ctx.scene.ambient_color, 0.0f);
    cam.screen_size_params  = Vector4(static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 0.0f);
    return cam;
}

void GPUDrivenRenderer::set_descriptor(const RendererDescriptor& desc)
{
    descriptor = desc;
    device     = desc.device;
    compiler   = desc.compiler;
}

Result<void> GPUDrivenRenderer::init_pipelines()
{
    PipelineShaderDescriptor cull_desc{};
    cull_desc.module        = "sys://Shaders/GPUDriven/Culling.slang";
    cull_desc.compute_entry = "csmain";

    if (auto res = ComputePipelineBuilder(device, compiler, descriptor.file_loader)
            .with_shader(cull_desc)
            .with_shader_cache(descriptor.shader_cache)
            .with_label("gpu_cull_instances")
            .build()) {
        cull_instance_pipeline = std::move(*res);
    } else {
        return make_unexpected(res.error());
    }

    mesh_shader_supported = RHI::get_current_adapter().valid() &&
                            RHI::get_current_adapter().has_feature(GPUFeatureName::MESH_SHADER);
    if (mesh_shader_supported) {
        if (auto res = init_meshlet_pipeline(); !res) return res;
    }
    return init_visibility_pipelines();
}

Result<void> GPUDrivenRenderer::init_meshlet_pipeline()
{
    PipelineShaderDescriptor meshlet_cull_desc{};
    meshlet_cull_desc.module        = "sys://Shaders/GPUDriven/MeshletCulling.slang";
    meshlet_cull_desc.compute_entry = "cs_meshlet_cull";

    if (auto res = ComputePipelineBuilder(device, compiler, descriptor.file_loader)
            .with_shader(meshlet_cull_desc)
            .with_shader_cache(descriptor.shader_cache)
            .with_label("gpu_cull_meshlets")
            .build()) {
        cull_meshlet_pipeline = std::move(*res);
    } else {
        return make_unexpected(res.error());
    }

    auto desc = CompileDescriptor{};
    desc.path = "sys://Shaders/GPUDriven/Meshlet.slang";

    constexpr StringView entries[]       = {"asmain", "msmain", "fsmain"};
    auto                 compiled_module = compile_stages(device, compiler, descriptor, desc, entries);
    if (!compiled_module) {
        return make_unexpected(compiled_module.error());
    }

    auto load_stage = [&](CString entry, CString label) -> GPUShaderModule {
        auto code = compiled_module->find_blob(entry);
        if (!code) {
            return {};
        }
        auto sdesc  = GPUShaderModuleDescriptor{};
        sdesc.label = label;
        sdesc.data  = code->data;
        sdesc.size  = code->size;
        return device.create_shader_module(sdesc);
    };

    auto task_shader = load_stage("asmain", "gpudriven_meshlet_task");
    auto mesh_shader = load_stage("msmain", "gpudriven_meshlet_mesh");
    auto frag_shader = load_stage("fsmain", "gpudriven_meshlet_frag");
    if (!task_shader.valid() || !mesh_shader.valid() || !frag_shader.valid()) {
        if (task_shader.valid()) task_shader.destroy();
        if (mesh_shader.valid()) mesh_shader.destroy();
        if (frag_shader.valid()) frag_shader.destroy();
        return make_unexpected("Failed to create meshlet shader modules");
    }
    meshlet_pipeline.shaders = {task_shader, mesh_shader, frag_shader};

    Array<GPUBindGroupLayoutEntry, 6> bgl_entries{};
    const auto                        stages = GPUShaderStage::TASK | GPUShaderStage::MESH | GPUShaderStage::FRAGMENT;
    bgl_entries[0].binding                   = GPUBindingIndex{0};
    bgl_entries[0].visibility                = stages;
    bgl_entries[0].buffer.type               = GPUBufferBindingType::UNIFORM;

    for (ushort i = 1; i <= 4; ++i) {
        bgl_entries[i].binding     = GPUBindingIndex{i};
        bgl_entries[i].visibility  = stages;
        bgl_entries[i].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;
    }

    bgl_entries[5].binding     = GPUBindingIndex{5};
    bgl_entries[5].visibility  = stages;
    bgl_entries[5].buffer.type = GPUBufferBindingType::UNIFORM;

    auto bgl_desc             = GPUBindGroupLayoutDescriptor{};
    bgl_desc.label            = "gpudriven_meshlet_bgl";
    bgl_desc.entries          = bgl_entries;
    meshlet_bind_group_layout = device.create_bind_group_layout(bgl_desc);
    if (!meshlet_bind_group_layout.valid()) return make_unexpected("Failed to create meshlet_bind_group_layout");

    Array<GPUBindGroupLayoutHandle, 1> bgls    = {meshlet_bind_group_layout.handle};
    auto                               pl_desc = GPUPipelineLayoutDescriptor{};
    pl_desc.label                              = "gpudriven_meshlet_pl";
    pl_desc.bind_group_layouts                 = bgls;
    meshlet_pipeline_layout                    = device.create_pipeline_layout(pl_desc);
    if (!meshlet_pipeline_layout.valid()) return make_unexpected("Failed to create meshlet_pipeline_layout");

    auto color_target         = GPUColorTargetState{};
    color_target.format       = GPUTextureFormat::RGBA16FLOAT;
    color_target.blend_enable = false;

    auto pdesc                              = GPUMeshPipelineDescriptor{};
    pdesc.label                             = "gpudriven_meshlet_pipeline";
    pdesc.layout                            = meshlet_pipeline_layout;
    pdesc.task.module                       = task_shader;
    pdesc.task.entry_point                  = "asmain";
    pdesc.mesh.module                       = mesh_shader;
    pdesc.mesh.entry_point                  = "msmain";
    pdesc.fragment.module                   = frag_shader;
    pdesc.fragment.entry_point              = "fsmain";
    pdesc.fragment.targets                  = color_target;
    pdesc.primitive.topology                = GPUPrimitiveTopology::TRIANGLE_LIST;
    pdesc.primitive.cull_mode               = GPUCullMode::BACK;
    pdesc.primitive.front_face              = GPUFrontFace::CCW;
    pdesc.depth_stencil.format              = cached_depth_format;
    pdesc.depth_stencil.depth_compare       = GPUCompareFunction::LESS_EQUAL;
    pdesc.depth_stencil.depth_write_enabled = true;
    pdesc.multisample.count                 = 1;

    meshlet_task_shader       = task_shader;
    meshlet_mesh_shader       = mesh_shader;
    meshlet_pipeline.pipeline = device.create_mesh_pipeline(pdesc);
    if (!meshlet_pipeline.valid()) return make_unexpected("Failed to create meshlet pipeline");
    return {};
}

GPURenderPipeline GPUDrivenRenderer::get_or_create_meshlet_pipeline(ShadingModelID shading_model_id)
{
    auto it = meshlet_variant_pipelines.find(shading_model_id);
    if (it != meshlet_variant_pipelines.end() && it->second.pipeline.valid()) {
        return it->second.pipeline;
    }

    if (!meshlet_task_shader.valid() || !meshlet_mesh_shader.valid() || !meshlet_pipeline_layout.valid()) {
        return {};
    }

    if (shading_model_id == 0) {
        return {};
    }

    auto model_info = ShadingModelRegistry::get_model(shading_model_id);
    if (!model_info || model_info->struct_name.empty()) {
        return {};
    }

    if (auto std_id = ShadingModelRegistry::resolve_id("lyra:Standard");
        std_id && shading_model_id == *std_id && meshlet_pipeline.pipeline.valid()) {
        return meshlet_pipeline.pipeline;
    }

    GPUShaderModule frag{};
    String          frag_entry = "fsmain";
    bool            owns_frag  = false;

    {
        const String module_name = MaterialShaderCompiler::slang_module_name(model_info->shader_module_path);
        const String source      = fmt::format(
            "import GPUDriven.Meshlet;\n"
            "import {};\n"
            "[shader(\"fragment\")]\n"
            "float4 fsmain(MeshVertexOutput input) : SV_Target0\n"
            "{{\n"
            "    return evaluate_meshlet_material<{}>(input);\n"
            "}}\n",
            module_name,
            model_info->struct_name);

        Hash128 hash;
        hash.mix_str(source);
        const String         name = "_lyra_meshlet_" + hash.hex();
        const String         path = name + ".slang";
        CompileDescriptor    desc{.module = name.c_str(), .path = path.c_str(), .source = source.c_str()};
        constexpr StringView entries[]       = {"fsmain"};
        auto                 compiled_module = compile_stages(device, compiler, descriptor, desc, entries);
        if (!compiled_module) {
            return meshlet_pipeline.pipeline;
        }

        auto code = compiled_module->find_blob("fsmain");
        if (!code) {
            return meshlet_pipeline.pipeline;
        }

        auto sdesc  = GPUShaderModuleDescriptor{};
        sdesc.label = "gpudriven_meshlet_variant_frag";
        sdesc.data  = code->data;
        sdesc.size  = code->size;
        frag        = device.create_shader_module(sdesc);
        if (!frag.valid()) {
            return meshlet_pipeline.pipeline;
        }
        owns_frag = true;
    }

    auto color_target         = GPUColorTargetState{};
    color_target.format       = GPUTextureFormat::RGBA16FLOAT;
    color_target.blend_enable = false;

    auto pdesc                              = GPUMeshPipelineDescriptor{};
    pdesc.label                             = "gpudriven_meshlet_variant_pipeline";
    pdesc.layout                            = meshlet_pipeline_layout;
    pdesc.task.module                       = meshlet_task_shader;
    pdesc.task.entry_point                  = "asmain";
    pdesc.mesh.module                       = meshlet_mesh_shader;
    pdesc.mesh.entry_point                  = "msmain";
    pdesc.fragment.module                   = frag;
    pdesc.fragment.entry_point              = frag_entry.c_str();
    pdesc.fragment.targets                  = color_target;
    pdesc.primitive.topology                = GPUPrimitiveTopology::TRIANGLE_LIST;
    pdesc.primitive.cull_mode               = GPUCullMode::BACK;
    pdesc.primitive.front_face              = GPUFrontFace::CCW;
    pdesc.depth_stencil.format              = cached_depth_format;
    pdesc.depth_stencil.depth_compare       = GPUCompareFunction::LESS_EQUAL;
    pdesc.depth_stencil.depth_write_enabled = true;
    pdesc.multisample.count                 = 1;

    RenderPipelineBundle bundle{};
    if (owns_frag) {
        bundle.shaders.push_back(frag);
    }
    bundle.pipeline = device.create_mesh_pipeline(pdesc);
    if (bundle.pipeline.valid()) {
        auto pipe                                   = bundle.pipeline;
        meshlet_variant_pipelines[shading_model_id] = std::move(bundle);
        return pipe;
    }

    bundle.destroy();
    return meshlet_pipeline.pipeline;
}

Result<void> GPUDrivenRenderer::init_visibility_pipelines()
{
    // 1. Visibility Buffer Rasterization Pipeline (writes RG32UINT: instance_id + 1, primitive_id)
    {
        auto desc                      = CompileDescriptor{};
        desc.path                      = "sys://Shaders/GPUDriven/VisibilityBuffer.slang";
        constexpr StringView entries[] = {"vsmain", "fsmain", "fsmain_alpha"};
        if (auto compiled = compile_stages(device, compiler, descriptor, desc, entries)) {
            auto load_stage = [&](CString entry, CString label) -> GPUShaderModule {
                auto code = compiled->find_blob(entry);
                if (!code) return {};
                auto sdesc  = GPUShaderModuleDescriptor{};
                sdesc.label = label;
                sdesc.data  = code->data;
                sdesc.size  = code->size;
                return device.create_shader_module(sdesc);
            };

            auto vs       = load_stage("vsmain", "gpudriven_vis_vs");
            auto fs       = load_stage("fsmain", "gpudriven_vis_fs");
            auto fs_alpha = load_stage("fsmain_alpha", "gpudriven_vis_fs_alpha");
            if (vs.valid() && fs.valid() && fs_alpha.valid()) {
                vis_buffer_pipeline.shaders       = {vs, fs};
                vis_buffer_alpha_pipeline.shaders = {fs_alpha};
                Array<GPUBindGroupLayoutEntry, 5> bgl_entries{};
                bgl_entries[0].binding     = GPUBindingIndex{0};
                bgl_entries[0].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

                bgl_entries[1].binding     = GPUBindingIndex{1};
                bgl_entries[1].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[1].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[2].binding     = GPUBindingIndex{2};
                bgl_entries[2].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[2].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[3].binding     = GPUBindingIndex{3};
                bgl_entries[3].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[3].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[4].binding     = GPUBindingIndex{4};
                bgl_entries[4].visibility  = GPUShaderStage::FRAGMENT;
                bgl_entries[4].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                auto bgl_desc    = GPUBindGroupLayoutDescriptor{};
                bgl_desc.label   = "gpudriven_vis_buffer_bgl";
                bgl_desc.entries = bgl_entries;
                vis_buffer_bgl   = device.create_bind_group_layout(bgl_desc);
                if (!vis_buffer_bgl.valid()) return make_unexpected("Failed to create vis_buffer_bgl");

                Array<GPUBindGroupLayoutHandle, 1> bgls    = {vis_buffer_bgl.handle};
                auto                               pl_desc = GPUPipelineLayoutDescriptor{};
                pl_desc.label                              = "gpudriven_vis_buffer_pl";
                pl_desc.bind_group_layouts                 = bgls;
                vis_buffer_pl                              = device.create_pipeline_layout(pl_desc);
                if (!vis_buffer_pl.valid()) return make_unexpected("Failed to create vis_buffer_pl");

                auto color_target         = GPUColorTargetState{};
                color_target.format       = GPUTextureFormat::RG32UINT;
                color_target.blend_enable = false;

                auto pdesc                              = GPURenderPipelineDescriptor{};
                pdesc.label                             = "gpudriven_vis_buffer_pipeline";
                pdesc.layout                            = vis_buffer_pl;
                pdesc.vertex.module                     = vs;
                pdesc.vertex.entry_point                = "vsmain";
                pdesc.fragment.module                   = fs;
                pdesc.fragment.entry_point              = "fsmain";
                pdesc.fragment.targets                  = color_target;
                pdesc.primitive.topology                = GPUPrimitiveTopology::TRIANGLE_LIST;
                pdesc.primitive.cull_mode               = GPUCullMode::BACK;
                pdesc.primitive.front_face              = GPUFrontFace::CCW;
                pdesc.primitive.strip_index_format      = GPUIndexFormat::UINT32;
                pdesc.depth_stencil.format              = cached_depth_format;
                pdesc.depth_stencil.depth_compare       = GPUCompareFunction::LESS_EQUAL;
                pdesc.depth_stencil.depth_write_enabled = true;
                pdesc.multisample.count                 = 1;

                vis_buffer_pipeline.pipeline = device.create_render_pipeline(pdesc);
                if (!vis_buffer_pipeline.valid()) return make_unexpected("Failed to create visibility buffer pipeline");

                // Double-sided opaque variant (shares vs/fs)
                pdesc.label                               = "gpudriven_vis_buffer_double_sided_pipeline";
                pdesc.primitive.cull_mode                 = GPUCullMode::NONE;
                vis_buffer_double_sided_pipeline.pipeline = device.create_render_pipeline(pdesc);

                if (!vis_buffer_double_sided_pipeline.valid()) return make_unexpected("Failed to create double-sided visibility pipeline");

                // Alpha-test variant (double-sided + alpha cutoff discard)
                pdesc.label                        = "gpudriven_vis_buffer_alpha_pipeline";
                pdesc.fragment.module              = fs_alpha;
                pdesc.fragment.entry_point         = "fsmain_alpha";
                vis_buffer_alpha_pipeline.pipeline = device.create_render_pipeline(pdesc);
                if (!vis_buffer_alpha_pipeline.valid()) return make_unexpected("Failed to create alpha-test visibility pipeline");
            } else {
                if (vs.valid()) vs.destroy();
                if (fs.valid()) fs.destroy();
                if (fs_alpha.valid()) fs_alpha.destroy();
                return make_unexpected("Failed to create visibility buffer shader modules");
            }
        } else {
            return make_unexpected(compiled.error());
        }
    }

    // 3. Compute Material Classification & Deterministic Tile Compaction (cs_classify_tiles + PrefixSum + cs_compact_tiles)
    if (!prefix_sum_pass.init({.device = device, .compiler = compiler, .shader_cache = descriptor.shader_cache, .file_loader = descriptor.file_loader})) {
        return make_unexpected("Failed to initialize visibility prefix sum");
    }
    {
        PipelineShaderDescriptor cls_desc{};
        cls_desc.module        = "sys://Shaders/GPUDriven/MaterialClassify.slang";
        cls_desc.compute_entry = "cs_classify_tiles";
        if (auto res = ComputePipelineBuilder(device, compiler, descriptor.file_loader)
                .with_shader(cls_desc)
                .with_shader_cache(descriptor.shader_cache)
                .with_label("gpudriven_mat_classify_pipeline")
                .build()) {
            mat_classify_pipeline = std::move(*res);
        } else {
            return make_unexpected(res.error());
        }

        PipelineShaderDescriptor cmp_desc{};
        cmp_desc.module        = "sys://Shaders/GPUDriven/MaterialClassify.slang";
        cmp_desc.compute_entry = "cs_compact_tiles";
        if (auto res = ComputePipelineBuilder(device, compiler, descriptor.file_loader)
                .with_shader(cmp_desc)
                .with_shader_cache(descriptor.shader_cache)
                .with_label("gpudriven_mat_compact_pipeline")
                .build()) {
            mat_compact_pipeline = std::move(*res);
        } else {
            return make_unexpected(res.error());
        }
    }

    // 4. Compute Visibility Shading Pipelines (per-ShadingModelID indirect tile shading)
    {
        if (descriptor.get_system_resources().valid()) {
            material_textures = descriptor.material_textures;
            if (!material_textures || !material_textures->valid()) {
                if (!fallback_material_textures.init(device, descriptor.get_system_resources(), MaterialTextureTable::FIRST_USER_SLOT + 1u)) {
                    return make_unexpected("Failed to initialize material texture table");
                }
                material_textures = &fallback_material_textures;
            }
            auto mat_tex_bgl = material_textures->get_layout();

            Array<GPUBindGroupLayoutEntry, 12> bgl_entries{};
            bgl_entries[0].binding     = GPUBindingIndex{0};
            bgl_entries[0].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

            bgl_entries[1].binding             = GPUBindingIndex{1};
            bgl_entries[1].type                = GPUResourceType::TEXTURE;
            bgl_entries[1].visibility          = GPUShaderStage::COMPUTE;
            bgl_entries[1].texture.sample_type = GPUTextureSampleType::UINT;

            bgl_entries[2].binding     = GPUBindingIndex{2};
            bgl_entries[2].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[2].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

            bgl_entries[3].binding     = GPUBindingIndex{3};
            bgl_entries[3].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[3].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

            bgl_entries[4].binding     = GPUBindingIndex{4};
            bgl_entries[4].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[4].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

            bgl_entries[5].binding     = GPUBindingIndex{5};
            bgl_entries[5].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[5].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

            bgl_entries[6].binding             = GPUBindingIndex{6};
            bgl_entries[6].type                = GPUResourceType::TEXTURE;
            bgl_entries[6].visibility          = GPUShaderStage::COMPUTE;
            bgl_entries[6].texture.sample_type = GPUTextureSampleType::UNFILTERABLE_FLOAT;

            bgl_entries[7].binding      = GPUBindingIndex{7};
            bgl_entries[7].type         = GPUResourceType::SAMPLER;
            bgl_entries[7].visibility   = GPUShaderStage::COMPUTE;
            bgl_entries[7].sampler.type = GPUSamplerBindingType::NON_FILTERING;

            bgl_entries[8].binding                = GPUBindingIndex{8};
            bgl_entries[8].type                   = GPUResourceType::STORAGE_TEXTURE;
            bgl_entries[8].visibility             = GPUShaderStage::COMPUTE;
            bgl_entries[8].storage_texture.access = GPUStorageTextureAccess::WRITE_ONLY;
            bgl_entries[8].storage_texture.format = GPUTextureFormat::RGBA16FLOAT;

            bgl_entries[9].binding     = GPUBindingIndex{9};
            bgl_entries[9].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[9].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

            bgl_entries[10].binding     = GPUBindingIndex{10};
            bgl_entries[10].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[10].buffer.type = GPUBufferBindingType::UNIFORM;

            bgl_entries[11].binding     = GPUBindingIndex{11};
            bgl_entries[11].visibility  = GPUShaderStage::COMPUTE;
            bgl_entries[11].buffer.type = GPUBufferBindingType::UNIFORM;

            auto bgl_desc      = GPUBindGroupLayoutDescriptor{};
            bgl_desc.label     = "gpudriven_vis_shading_cs_bgl";
            bgl_desc.entries   = bgl_entries;
            vis_shading_cs_bgl = device.create_bind_group_layout(bgl_desc);
            if (!vis_shading_cs_bgl.valid()) return make_unexpected("Failed to create vis_shading_cs_bgl");

            Array<GPUBindGroupLayoutEntry, 1> params_entries{};
            params_entries[0].binding     = GPUBindingIndex{0};
            params_entries[0].visibility  = GPUShaderStage::COMPUTE | GPUShaderStage::FRAGMENT;
            params_entries[0].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

            auto pbgl_desc         = GPUBindGroupLayoutDescriptor{};
            pbgl_desc.label        = "gpudriven_vis_shading_params_bgl";
            pbgl_desc.entries      = params_entries;
            vis_shading_params_bgl = device.create_bind_group_layout(pbgl_desc);
            if (!vis_shading_params_bgl.valid()) return make_unexpected("Failed to create vis_shading_params_bgl");

            Array<GPUBindGroupLayoutHandle, 3> bgls = {
                vis_shading_cs_bgl.handle,
                vis_shading_params_bgl.handle,
                mat_tex_bgl,
            };
            auto pl_desc               = GPUPipelineLayoutDescriptor{};
            pl_desc.label              = "gpudriven_vis_shading_cs_pl";
            pl_desc.bind_group_layouts = bgls;
            vis_shading_cs_pl          = device.create_pipeline_layout(pl_desc);
            if (!vis_shading_cs_pl.valid()) return make_unexpected("Failed to create vis_shading_cs_pl");

            // Prewarm specialized visibility compute pipelines for all registered shading models
            for (const auto& model : ShadingModelRegistry::all_models()) {
                if (!get_or_create_vis_shading_compute_pipeline(model.id).valid()) {
                    return make_unexpected("Failed to create visibility shading pipeline for " + model.shader_id);
                }
            }

            // 4b. Visibility -> G-Buffer Resolve Pipeline Layout (for Deferred GPU-Driven mode)
            {
                Array<GPUBindGroupLayoutEntry, 7> gb_entries{};
                gb_entries[0].type        = GPUResourceType::BUFFER;
                gb_entries[0].binding     = GPUBindingIndex{0};
                gb_entries[0].visibility  = GPUShaderStage::FRAGMENT;
                gb_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

                gb_entries[1].type                   = GPUResourceType::TEXTURE;
                gb_entries[1].binding                = GPUBindingIndex{1};
                gb_entries[1].visibility             = GPUShaderStage::FRAGMENT;
                gb_entries[1].texture.sample_type    = GPUTextureSampleType::UINT;
                gb_entries[1].texture.view_dimension = GPUTextureViewDimension::x2D;

                gb_entries[2].type        = GPUResourceType::BUFFER;
                gb_entries[2].binding     = GPUBindingIndex{2};
                gb_entries[2].visibility  = GPUShaderStage::FRAGMENT;
                gb_entries[2].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                gb_entries[3].type        = GPUResourceType::BUFFER;
                gb_entries[3].binding     = GPUBindingIndex{3};
                gb_entries[3].visibility  = GPUShaderStage::FRAGMENT;
                gb_entries[3].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                gb_entries[4].type        = GPUResourceType::BUFFER;
                gb_entries[4].binding     = GPUBindingIndex{4};
                gb_entries[4].visibility  = GPUShaderStage::FRAGMENT;
                gb_entries[4].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                gb_entries[5].type        = GPUResourceType::BUFFER;
                gb_entries[5].binding     = GPUBindingIndex{5};
                gb_entries[5].visibility  = GPUShaderStage::FRAGMENT;
                gb_entries[5].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                gb_entries[6].type        = GPUResourceType::BUFFER;
                gb_entries[6].binding     = GPUBindingIndex{6};
                gb_entries[6].visibility  = GPUShaderStage::FRAGMENT;
                gb_entries[6].buffer.type = GPUBufferBindingType::UNIFORM;

                auto gb_bgl_desc    = GPUBindGroupLayoutDescriptor{};
                gb_bgl_desc.label   = "gpudriven_vis_gbuffer_bgl";
                gb_bgl_desc.entries = gb_entries;
                vis_gbuffer_bgl     = device.create_bind_group_layout(gb_bgl_desc);
                if (!vis_gbuffer_bgl.valid()) return make_unexpected("Failed to create vis_gbuffer_bgl");

                Array<GPUBindGroupLayoutHandle, 3> gb_bgls = {
                    vis_gbuffer_bgl.handle,
                    vis_shading_params_bgl.handle,
                    mat_tex_bgl,
                };
                auto gb_pl_desc               = GPUPipelineLayoutDescriptor{};
                gb_pl_desc.label              = "gpudriven_vis_gbuffer_pl";
                gb_pl_desc.bind_group_layouts = gb_bgls;
                vis_gbuffer_pl                = device.create_pipeline_layout(gb_pl_desc);
                if (!vis_gbuffer_pl.valid()) return make_unexpected("Failed to create vis_gbuffer_pl");

                for (const auto& model : ShadingModelRegistry::all_models()) {
                    if (!get_or_create_vis_gbuffer_pipeline(model.id).valid()) {
                        return make_unexpected("Failed to create visibility G-buffer pipeline for " + model.shader_id);
                    }
                }
            }
        } else {
            return make_unexpected("Missing or invalid GPU-driven system resources");
        }
    }

    // 5. Post-Shading Translucent Forward Pipeline (for MaterialFlag::TRANSMISSIVE meshes)
    {
        auto desc                      = CompileDescriptor{};
        desc.path                      = "sys://Shaders/GPUDriven/VisibilityTranslucent.slang";
        constexpr StringView entries[] = {"vsmain", "fsmain"};
        if (auto compiled = compile_stages(device, compiler, descriptor, desc, entries)) {
            auto load_stage = [&](CString entry, CString label) -> GPUShaderModule {
                auto code = compiled->find_blob(entry);
                if (!code) return {};
                auto sdesc  = GPUShaderModuleDescriptor{};
                sdesc.label = label;
                sdesc.data  = code->data;
                sdesc.size  = code->size;
                return device.create_shader_module(sdesc);
            };

            auto vs = load_stage("vsmain", "gpudriven_vis_translucent_vs");
            auto fs = load_stage("fsmain", "gpudriven_vis_translucent_fs");
            if (vs.valid() && fs.valid()) {
                vis_translucent_pipeline.shaders = {vs, fs};
                Array<GPUBindGroupLayoutEntry, 8> bgl_entries{};
                bgl_entries[0].binding     = GPUBindingIndex{0};
                bgl_entries[0].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

                bgl_entries[1].binding     = GPUBindingIndex{1};
                bgl_entries[1].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[1].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[2].binding     = GPUBindingIndex{2};
                bgl_entries[2].visibility  = GPUShaderStage::FRAGMENT;
                bgl_entries[2].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[3].binding     = GPUBindingIndex{3};
                bgl_entries[3].visibility  = GPUShaderStage::VERTEX;
                bgl_entries[3].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[4].binding     = GPUBindingIndex{4};
                bgl_entries[4].visibility  = GPUShaderStage::VERTEX;
                bgl_entries[4].buffer.type = GPUBufferBindingType::READ_ONLY_STORAGE;

                bgl_entries[5].binding             = GPUBindingIndex{5};
                bgl_entries[5].type                = GPUResourceType::TEXTURE;
                bgl_entries[5].visibility          = GPUShaderStage::FRAGMENT;
                bgl_entries[5].texture.sample_type = GPUTextureSampleType::UNFILTERABLE_FLOAT;

                bgl_entries[6].binding      = GPUBindingIndex{6};
                bgl_entries[6].type         = GPUResourceType::SAMPLER;
                bgl_entries[6].visibility   = GPUShaderStage::FRAGMENT;
                bgl_entries[6].sampler.type = GPUSamplerBindingType::NON_FILTERING;

                bgl_entries[7].binding     = GPUBindingIndex{7};
                bgl_entries[7].visibility  = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
                bgl_entries[7].buffer.type = GPUBufferBindingType::UNIFORM;

                auto bgl_desc       = GPUBindGroupLayoutDescriptor{};
                bgl_desc.label      = "gpudriven_vis_translucent_bgl";
                bgl_desc.entries    = bgl_entries;
                vis_translucent_bgl = device.create_bind_group_layout(bgl_desc);
                if (!vis_translucent_bgl.valid()) return make_unexpected("Failed to create vis_translucent_bgl");

                Array<GPUBindGroupLayoutHandle, 3> bgls = {
                    vis_translucent_bgl.handle,
                    vis_shading_params_bgl.handle,
                    material_textures->get_layout(),
                };
                auto pl_desc               = GPUPipelineLayoutDescriptor{};
                pl_desc.label              = "gpudriven_vis_translucent_pl";
                pl_desc.bind_group_layouts = bgls;
                vis_translucent_pl         = device.create_pipeline_layout(pl_desc);
                if (!vis_translucent_pl.valid()) return make_unexpected("Failed to create vis_translucent_pl");

                auto color_target                   = GPUColorTargetState{};
                color_target.format                 = GPUTextureFormat::RGBA16FLOAT;
                color_target.blend_enable           = true;
                color_target.blend.color.operation  = GPUBlendOperation::ADD;
                color_target.blend.color.src_factor = GPUBlendFactor::SRC_ALPHA;
                color_target.blend.color.dst_factor = GPUBlendFactor::ONE_MINUS_SRC_ALPHA;
                color_target.blend.alpha.operation  = GPUBlendOperation::ADD;
                color_target.blend.alpha.src_factor = GPUBlendFactor::ONE;
                color_target.blend.alpha.dst_factor = GPUBlendFactor::ONE_MINUS_SRC_ALPHA;

                auto pdesc                              = GPURenderPipelineDescriptor{};
                pdesc.label                             = "gpudriven_vis_translucent_pipeline";
                pdesc.layout                            = vis_translucent_pl;
                pdesc.vertex.module                     = vs;
                pdesc.vertex.entry_point                = "vsmain";
                pdesc.fragment.module                   = fs;
                pdesc.fragment.entry_point              = "fsmain";
                pdesc.fragment.targets                  = color_target;
                pdesc.primitive.topology                = GPUPrimitiveTopology::TRIANGLE_LIST;
                pdesc.primitive.cull_mode               = GPUCullMode::NONE;
                pdesc.primitive.front_face              = GPUFrontFace::CCW;
                pdesc.primitive.strip_index_format      = GPUIndexFormat::UINT32;
                pdesc.depth_stencil.format              = cached_depth_format;
                pdesc.depth_stencil.depth_compare       = GPUCompareFunction::LESS_EQUAL;
                pdesc.depth_stencil.depth_write_enabled = false;
                pdesc.multisample.count                 = 1;

                vis_translucent_pipeline.pipeline = device.create_render_pipeline(pdesc);
                if (!vis_translucent_pipeline.valid()) return make_unexpected("Failed to create translucent visibility pipeline");
            } else {
                if (vs.valid()) vs.destroy();
                if (fs.valid()) fs.destroy();
                return make_unexpected("Failed to create translucent visibility shader modules");
            }
        } else {
            return make_unexpected(compiled.error());
        }
    }

    // 6. Compute Motion Vectors Pipeline
    {
        PipelineShaderDescriptor mv_desc{};
        mv_desc.module        = "sys://Shaders/GPUDriven/MotionVectors.slang";
        mv_desc.compute_entry = "csmain";
        if (auto res = ComputePipelineBuilder(device, compiler, descriptor.file_loader)
                .with_shader(mv_desc)
                .with_shader_cache(descriptor.shader_cache)
                .with_label("gpudriven_motion_vectors_pipeline")
                .build()) {
            motion_vectors_pipeline = std::move(*res);
        } else {
            return make_unexpected(res.error());
        }
    }
    return {};
}

GPUComputePipeline GPUDrivenRenderer::get_or_create_vis_shading_compute_pipeline(ShadingModelID shading_model_id)
{
    auto it = vis_shading_cs_pipelines.find(shading_model_id);
    if (it != vis_shading_cs_pipelines.end() && it->second.pipeline.valid()) {
        return it->second.pipeline;
    }

    auto fallback_pipeline = [&]() -> GPUComputePipeline {
        return {};
    };

    if (!vis_shading_cs_pl.valid()) {
        return {};
    }

    auto model_info = ShadingModelRegistry::get_model(shading_model_id);
    if (!model_info || model_info->struct_name.empty()) {
        return fallback_pipeline();
    }

    auto compiled_module = MaterialShaderCompiler::specialize_asset(
        compiler, descriptor.shader_cache, descriptor.file_loader,
        resolve_compile_target(CompileTarget::AUTO, device.backend()), MaterialPassKind::VIS_TILE, *model_info);
    if (!compiled_module) {
        return fallback_pipeline();
    }

    auto code = compiled_module->find_blob("csmain");
    if (!code) {
        return fallback_pipeline();
    }

    auto sdesc  = GPUShaderModuleDescriptor{};
    sdesc.label = "gpudriven_vis_cs_variant";
    sdesc.data  = code->data;
    sdesc.size  = code->size;
    auto cs     = device.create_shader_module(sdesc);
    if (!cs.valid()) {
        return fallback_pipeline();
    }

    auto cpdesc                = GPUComputePipelineDescriptor{};
    cpdesc.label               = "gpudriven_vis_cs_variant_pipeline";
    cpdesc.layout              = vis_shading_cs_pl;
    cpdesc.compute.module      = cs;
    cpdesc.compute.entry_point = "csmain";

    ComputePipelineBundle bundle{};
    bundle.shaders.push_back(cs);
    bundle.pipeline = device.create_compute_pipeline(cpdesc);
    if (bundle.pipeline.valid()) {
        auto pipe                                  = bundle.pipeline;
        vis_shading_cs_pipelines[shading_model_id] = std::move(bundle);
        return pipe;
    }

    bundle.destroy();
    return fallback_pipeline();
}

GPURenderPipeline GPUDrivenRenderer::get_or_create_vis_gbuffer_pipeline(ShadingModelID shading_model_id)
{
    auto it = vis_gbuffer_pipelines.find(shading_model_id);
    if (it != vis_gbuffer_pipelines.end() && it->second.pipeline.valid()) {
        return it->second.pipeline;
    }

    if (!vis_gbuffer_pl.valid()) {
        return {};
    }

    auto model_info = ShadingModelRegistry::get_model(shading_model_id);
    if (!model_info || model_info->struct_name.empty()) {
        return {};
    }

    auto compiled_module = MaterialShaderCompiler::specialize_asset(
        compiler, descriptor.shader_cache, descriptor.file_loader,
        resolve_compile_target(CompileTarget::AUTO, device.backend()), MaterialPassKind::VIS_GBUFFER, *model_info);
    if (!compiled_module) {
        return {};
    }

    auto load_stage = [&](CString entry, CString label) -> GPUShaderModule {
        auto code = compiled_module->find_blob(entry);
        if (!code) return {};
        auto sdesc  = GPUShaderModuleDescriptor{};
        sdesc.label = label;
        sdesc.data  = code->data;
        sdesc.size  = code->size;
        return device.create_shader_module(sdesc);
    };

    auto vs = load_stage("vsmain", "gpudriven_vis_gbuffer_vs");
    auto fs = load_stage("fsmain", "gpudriven_vis_gbuffer_fs");
    if (!vs.valid() || !fs.valid()) {
        if (vs.valid()) vs.destroy();
        if (fs.valid()) fs.destroy();
        return {};
    }

    Array<GPUColorTargetState, 4> targets{};
    targets[0].format       = GPUTextureFormat::RGBA16UNORM;
    targets[0].blend_enable = false;
    targets[1].format       = GPUTextureFormat::RGBA16SNORM;
    targets[1].blend_enable = false;
    targets[2].format       = GPUTextureFormat::RG11B10UFLOAT;
    targets[2].blend_enable = false;
    targets[3].format       = GPUTextureFormat::RG8UINT;
    targets[3].blend_enable = false;

    auto pdesc                 = GPURenderPipelineDescriptor{};
    pdesc.label                = "gpudriven_vis_gbuffer_pipeline";
    pdesc.layout               = vis_gbuffer_pl;
    pdesc.primitive.cull_mode  = GPUCullMode::NONE;
    pdesc.primitive.topology   = GPUPrimitiveTopology::TRIANGLE_LIST;
    pdesc.primitive.front_face = GPUFrontFace::CCW;
    pdesc.multisample.count    = 1;
    pdesc.vertex.module        = vs;
    pdesc.vertex.entry_point   = "vsmain";
    pdesc.fragment.module      = fs;
    pdesc.fragment.entry_point = "fsmain";
    pdesc.fragment.targets     = targets;

    RenderPipelineBundle bundle{};
    bundle.shaders.push_back(vs);
    bundle.shaders.push_back(fs);
    bundle.pipeline = device.create_render_pipeline(pdesc);
    if (bundle.pipeline.valid()) {
        auto pipe                               = bundle.pipeline;
        vis_gbuffer_pipelines[shading_model_id] = std::move(bundle);
        return pipe;
    }

    bundle.destroy();
    return {};
}

bool GPUDrivenRenderer::init(const RenderInitContext& ctx, const GPUDrivenRendererDesc& desc)
{
    if (initialized) {
        if (cached_color_format == desc.color_format && cached_depth_format == desc.depth_format) {
            return true;
        }
        shutdown();
    }

    device              = ctx.device;
    compiler            = ctx.compiler;
    cached_color_format = desc.color_format;
    cached_depth_format = desc.depth_format;

    if (!RHI::api() || !compiler.handle.valid()) {
        return false;
    }

    if (ctx.system_resources) {
        if (!descriptor.system_textures) descriptor.system_textures = const_cast<SystemTextures*>(ctx.system_resources->textures);
        if (!descriptor.system_samplers) descriptor.system_samplers = const_cast<SystemSamplers*>(ctx.system_resources->samplers);
        if (!descriptor.material_textures) descriptor.material_textures = const_cast<MaterialTextureTable*>(ctx.system_resources->material_textures);
    }
    if (!descriptor.shader_cache) descriptor.shader_cache = ctx.shader_cache;
    if (!descriptor.file_loader) descriptor.file_loader = ctx.file_loader;

    if (auto res = init_pipelines(); !res) {
        spdlog::error("GPUDrivenRenderer: {}", res.error());
        destroy_resources();
        return false;
    }

    SystemResources   sys_res  = descriptor.get_system_resources();
    RenderInitContext pass_ctx = ctx;
    if (!pass_ctx.system_resources && sys_res.valid()) {
        pass_ctx.system_resources = &sys_res;
    }

    geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();
    if (!forward_pass.init(pass_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = cached_depth_format, .cache = geometry_bind_group_cache}) ||
        !shadow_pass.init(pass_ctx, {.depth_format = cached_depth_format, .cache = geometry_bind_group_cache}) ||
        !light_culling_pass.init(pass_ctx) ||
        !hiz_pass.init(pass_ctx) ||
        !skybox_pass.init(pass_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = cached_depth_format}) ||
        !taa_pass.init(pass_ctx) ||
        !tonemap_pass.init(pass_ctx, {.output_format = cached_color_format}) ||
        !resources.init(pass_ctx, {.settings = settings})) {
        destroy_resources();
        return false;
    }

    if (auto res = features.init(pass_ctx); !res) {
        spdlog::error("GPUDrivenRenderer: failed to initialize render features: {}", res.error());
        destroy_resources();
        return false;
    }

    initialized = true;
    return true;
}

void GPUDrivenRenderer::shutdown()
{
    if (!initialized) {
        return;
    }

    device.wait();
    destroy_resources();
}

void GPUDrivenRenderer::destroy_resources()
{
    features.shutdown();
    resources.destroy();

    forward_pass.destroy();
    shadow_pass.destroy();
    light_culling_pass.destroy();
    if (geometry_bind_group_cache) {
        geometry_bind_group_cache->destroy();
        geometry_bind_group_cache.reset();
    }
    hiz_pass.destroy();
    skybox_pass.destroy();
    taa_pass.destroy();
    tonemap_pass.destroy();
    motion_vectors_pipeline.destroy();
    cull_instance_pipeline.destroy();
    cull_meshlet_pipeline.destroy();
    render_pipeline.destroy();
    for (auto& [_, variant] : meshlet_variant_pipelines) {
        variant.destroy();
    }
    meshlet_variant_pipelines.clear();
    meshlet_task_shader = {};
    meshlet_mesh_shader = {};
    meshlet_pipeline.destroy();
    if (meshlet_pipeline_layout.valid()) {
        meshlet_pipeline_layout.destroy();
        meshlet_pipeline_layout = {};
    }
    if (meshlet_bind_group_layout.valid()) {
        meshlet_bind_group_layout.destroy();
        meshlet_bind_group_layout = {};
    }
    vis_translucent_pipeline.destroy();
    if (vis_translucent_pl.valid()) {
        vis_translucent_pl.destroy();
        vis_translucent_pl = {};
    }
    if (vis_translucent_bgl.valid()) {
        vis_translucent_bgl.destroy();
        vis_translucent_bgl = {};
    }
    for (auto& [_, bundle] : vis_gbuffer_pipelines) {
        bundle.destroy();
    }
    vis_gbuffer_pipelines.clear();
    if (vis_gbuffer_pl.valid()) {
        vis_gbuffer_pl.destroy();
        vis_gbuffer_pl = {};
    }
    if (vis_gbuffer_bgl.valid()) {
        vis_gbuffer_bgl.destroy();
        vis_gbuffer_bgl = {};
    }
    for (auto& [_, bundle] : vis_shading_cs_pipelines) {
        bundle.destroy();
    }
    vis_shading_cs_pipelines.clear();
    if (vis_shading_cs_pl.valid()) {
        vis_shading_cs_pl.destroy();
        vis_shading_cs_pl = {};
    }
    if (vis_shading_params_bgl.valid()) {
        vis_shading_params_bgl.destroy();
        vis_shading_params_bgl = {};
    }
    fallback_material_textures.destroy();
    material_textures = nullptr;
    if (vis_shading_cs_bgl.valid()) {
        vis_shading_cs_bgl.destroy();
        vis_shading_cs_bgl = {};
    }
    prefix_sum_pass.destroy();
    mat_compact_pipeline.destroy();
    mat_classify_pipeline.destroy();
    vis_buffer_alpha_pipeline.destroy();
    vis_buffer_double_sided_pipeline.destroy();
    vis_buffer_pipeline.destroy();
    if (vis_buffer_pl.valid()) {
        vis_buffer_pl.destroy();
        vis_buffer_pl = {};
    }
    if (vis_buffer_bgl.valid()) {
        vis_buffer_bgl.destroy();
        vis_buffer_bgl = {};
    }
    mesh_shader_supported = false;

    initialized = false;
}

void GPUDrivenRenderer::resize(uint width, uint height)
{
    descriptor.initial_extent = {width, height};
    resources.reset_hiz_history();
    taa_pass.reset_history();
    features.resize(width, height);
}

bool GPUDrivenRenderer::configure(const TOML& config)
{
    settings.from_toml(config);
    if (auto res = features.configure(config); !res) {
        spdlog::error("GPUDrivenRenderer::configure failed: {}", res.error());
        return false;
    }
    return true;
}

TOML GPUDrivenRenderer::serialize() const
{
    TOML out = settings.to_toml();
    features.serialize(out);
    return out;
}

void GPUDrivenRenderer::draw_inspector()
{
    settings.draw_inspector();
    features.inspect();
    ui::section("GPU Culling Telemetry", LYRA_ICON_INFO, [&]() {
        ui::properties([&]() {
            ui::integer("Primitives Rendered", (int&)stats.primitives_count);
            ui::integer("Meshlets Rendered", (int&)telemetry.meshlets_rendered);
            ui::integer("Phase 1 Early Culled", (int&)telemetry.phase1_culled);
            ui::integer("Phase 2 Disoccluded", (int&)telemetry.phase2_revealed);
        });
    });
}

bool GPUDrivenRenderer::ensure_initialized(const RenderFrameContext& ctx)
{
    if (!initialized && RHI::api()) {
        auto dev  = RHI::get_current_device();
        auto comp = compiler;
        if (!comp.handle.valid() && ctx.services) {
            if (auto service = ctx.services->try_get<Compiler*>()) comp = *service;
        }
        if (comp.handle.valid()) {
            return init({.device = dev, .compiler = comp}, {.color_format = ctx.color_format, .depth_format = ctx.depth_format});
        }
    }
    return initialized;
}

GPUCameraData GPUDrivenRenderer::build_camera_data(const RenderFrameContext& ctx, GPUExtent2D extent) const
{
    GPUCameraData cam_data{};
    cam_data.view_proj = ctx.view.view_projection;
    std::memcpy(cam_data.frustum_planes, ctx.view.frustum_planes.data(), sizeof(cam_data.frustum_planes));
    cam_data.camera_pos_fov           = Vector4(ctx.view.camera_position, glm::radians(ctx.view.fov));
    cam_data.screen_size              = Vector2(static_cast<float>(extent.width), static_cast<float>(extent.height));
    cam_data.min_pixel_size           = 2.0f;
    cam_data.enable_frustum_culling   = settings.enable_frustum_culling ? 1 : 0;
    cam_data.enable_hiz_culling       = settings.enable_hiz_culling ? 1 : 0;
    cam_data.enable_cone_culling      = settings.enable_cone_culling ? 1 : 0;
    cam_data.enable_two_phase_culling = settings.enable_two_phase_cull ? 1 : 0;
    cam_data.reverse_z                = 0;
    cam_data.num_meshlets             = static_cast<uint>(ctx.scene.meshlets.size());
    cam_data.num_instances            = static_cast<uint>(ctx.scene.meshes.size());
    return cam_data;
}

void GPUDrivenRenderer::collect_scene_data(
    const RenderScene&                     scene,
    Vector<GPUDrivenInstanceData>&         out_instances,
    Vector<MaterialParams>&                out_materials,
    Vector<uint8_t>&                       out_material_params_bytes,
    Vector<GPUBufferHandle>&               out_geometry_buffers,
    Vector<ShadingModelID>&                out_shading_models,
    HashMap<ShadingModelID, uint>&         out_shading_buckets,
    Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p1,
    Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p2) const
{
    out_instances.reserve(scene.meshes.size());
    out_materials.reserve(scene.meshes.size());
    out_draw_cmds_p1.reserve(scene.meshes.size());
    out_draw_cmds_p2.reserve(scene.meshes.size());

    auto register_buffer = [&](GPUBufferHandle buf) -> uint {
        if (!buf.valid()) {
            return 0u;
        }
        for (uint idx = 0; idx < static_cast<uint>(out_geometry_buffers.size()); ++idx) {
            if (out_geometry_buffers[idx] == buf) {
                return idx;
            }
        }
        if (out_geometry_buffers.size() < 8) {
            out_geometry_buffers.push_back(buf);
            return static_cast<uint>(out_geometry_buffers.size() - 1);
        }
        return 0u;
    };

    auto register_shading_bucket = [&](ShadingModelID model_id) -> uint {
        if (auto it = out_shading_buckets.find(model_id); it != out_shading_buckets.end()) {
            return it->second;
        }
        uint bucket = static_cast<uint>(out_shading_models.size());
        out_shading_models.push_back(model_id);
        out_shading_buckets[model_id] = bucket;
        return bucket;
    };

    for (uint i = 0; i < static_cast<uint>(scene.meshes.size()); ++i) {
        const auto& mesh = scene.meshes[i];

        ShadingModelID model_id = mesh.shading_model_id;
        if (mesh.material_params.flags.contains(MaterialFlag::UNLIT)) {
            if (auto unlit = ShadingModelRegistry::resolve_id("lyra:Unlit")) {
                model_id = *unlit;
            }
        }

        const uint material_id = scene.scene_materials.valid() ? mesh.material_id : i;
        const uint params_off  = !mesh.packed_params.empty()
                                     ? MaterialShaderCompiler::append_packed_params(mesh.packed_params, out_material_params_bytes)
                                     : MaterialShaderCompiler::pack_material_params(model_id, mesh.material_params, out_material_params_bytes);
        if (!scene.scene_materials.valid()) {
            MaterialParams mat = mesh.material_params;
            if (mat.shading_model_id == 0) {
                mat.shading_model_id = static_cast<uint>(model_id);
            }
            mat.custom_params_offset = params_off;
            out_materials.push_back(mat);
        }

        GPUDrivenInstanceData inst{};
        inst.model                = mesh.transform;
        inst.prev_model           = mesh.prev_transform;
        inst.aabb_min_pad         = Vector4(mesh.world_bounds.min, 0.0f);
        inst.aabb_max_radius      = Vector4(mesh.world_bounds.max, glm::length(mesh.world_bounds.max - mesh.world_bounds.min) * 0.5f);
        inst.draw_command_index   = i;
        inst.instance_index       = i;
        inst.material_id          = material_id;
        inst.shading_model_bucket = register_shading_bucket(model_id);
        inst.vertex_buffer_idx    = register_buffer(mesh.geometry.vertex_slice.buffer);
        inst.index_buffer_idx     = register_buffer(mesh.geometry.index_slice.buffer);
        inst.vertex_byte_offset   = static_cast<uint>(mesh.geometry.vertex_slice.offset);
        inst.index_byte_offset    = static_cast<uint>(mesh.geometry.index_slice.offset);
        inst.first_index          = mesh.first_index;
        inst.index_stride         = (mesh.geometry.index_format == GPUIndexFormat::UINT16) ? 2u : 4u;
        inst.normal_byte_offset   = mesh.geometry.stream_offsets.has_normal() ? mesh.geometry.stream_offsets.normal : ~0u;
        inst.uv_byte_offset       = mesh.geometry.stream_offsets.has_texcoord0() ? mesh.geometry.stream_offsets.texcoord0 : ~0u;
        out_instances.push_back(inst);

        GPUDrawIndexedIndirectCommand cmd{};
        cmd.index_count    = mesh.index_count;
        cmd.instance_count = 0; // dynamically incremented by compute culling
        cmd.first_index    = 0; // VisibilityBuffer pulls index_slice + inst.first_index directly
        cmd.base_vertex    = 0;
        cmd.first_instance = 0;

        out_draw_cmds_p1.push_back(cmd);
        out_draw_cmds_p2.push_back(cmd);
    }
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::allocate_vis_buffer_target(
    FrameGraphBuilder& builder,
    GPUExtent2D        extent) const
{
    struct GPUDrivenVisAllocData
    {
        FrameGraphHandle<FrameGraphTexture> vis;
    };

    auto vis_alloc = builder.add_pass<GPUDrivenVisAllocData>(
        "GPUDrivenVisBufferAllocPass",
        [extent](GPUDrivenVisAllocData& data, FrameGraphPassBuilder& pass_builder) {
            auto desc   = GPUTextureDescriptor{};
            desc.label  = "gpudriven_vis_buffer";
            desc.size   = {extent.width, extent.height, 1};
            desc.format = GPUTextureFormat::RG32UINT;
            desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.vis    = pass_builder.create<FrameGraphTexture>(desc);
        },
        [](const GPUDrivenVisAllocData&, FrameGraphResources&, FrameGraphContext*) {
        });

    return vis_alloc.vis;
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::allocate_hdr_target(
    FrameGraphBuilder& builder,
    GPUExtent2D        extent) const
{
    struct GPUDrivenHDRAllocData
    {
        FrameGraphHandle<FrameGraphTexture> color;
    };

    auto hdr_alloc = builder.add_pass<GPUDrivenHDRAllocData>(
        "GPUDrivenHDRAllocPass",
        [extent](GPUDrivenHDRAllocData& data, FrameGraphPassBuilder& pass_builder) {
            auto hdr_desc   = GPUTextureDescriptor{};
            hdr_desc.label  = "gpudriven_hdr_color";
            hdr_desc.size   = {extent.width, extent.height, 1};
            hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
            hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::STORAGE_BINDING;
            data.color      = pass_builder.create<FrameGraphTexture>(hdr_desc);
        },
        [](const GPUDrivenHDRAllocData&, FrameGraphResources&, FrameGraphContext*) {
        });

    return hdr_alloc.color;
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::add_background_pass(
    FrameGraphBuilder&                  builder,
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    FrameGraphHandle<FrameGraphTexture> hdr_color)
{
    auto depth_target = ctx.depth_target;
    if (settings.background.mode == BackgroundMode::SOLID_COLOR || !skybox_pass.valid()) {
        const auto& cc         = settings.background.clear_color;
        auto        clear_data = ClearPass::add(
            builder,
            hdr_color,
            depth_target,
            extent,
            GPUColor{cc.x, cc.y, cc.z, cc.w},
            1.0f);
        return clear_data.color;
    }

    SkyPassParams sky_params{};
    sky_params.color_target  = hdr_color;
    sky_params.depth_target  = depth_target;
    sky_params.mode          = (settings.background.mode == BackgroundMode::CUBEMAP)
                                   ? SkyMode::CUBEMAP
                                   : SkyMode::ATMOSPHERE;
    sky_params.exposure      = settings.background.sky_exposure;
    sky_params.rotation      = settings.background.sky_rotation;
    sky_params.depth_load_op = depth_target.valid() ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
    sky_params.color_load_op = GPULoadOp::CLEAR;

    auto sky_data = skybox_pass.add(builder, ctx.view, ctx.scene, sky_params);
    return sky_data.color_output;
}

void GPUDrivenRenderer::add_cull_pass(
    FrameGraphBuilder&                           builder,
    CullingPhase                                 phase,
    const GPUCameraData&                         cam_data,
    const Vector<GPUDrivenInstanceData>&         instances,
    const Vector<MaterialParams>&                materials,
    const Vector<GPUDrawIndexedIndirectCommand>& draw_cmds_p1,
    const Vector<GPUDrawIndexedIndirectCommand>& draw_cmds_p2,
    FrameGraphHandle<FrameGraphTexture>          hiz_input)
{
    struct CullPassData
    {
        FrameGraphHandle<FrameGraphTexture> hiz_texture;
    };

    const char* pass_name = (phase == CullingPhase::EARLY)
                                ? "GPUDriven_Cull_Phase1"
                                : "GPUDriven_Cull_Phase2";

    builder.add_pass<CullPassData>(
        pass_name,
        [hiz_input](CullPassData& data, FrameGraphPassBuilder& pass_builder) {
            if (hiz_input.valid()) {
                data.hiz_texture = pass_builder.sample(hiz_input);
            }
            pass_builder.preserve();
        },
        [this, phase, cam_data, instances, materials, draw_cmds_p1, draw_cmds_p2](
            const CullPassData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || !cull_instance_pipeline.valid()) {
                return;
            }

            auto       cmd           = fctx->cmdlist;
            const uint num_instances = static_cast<uint>(instances.size());

            // Upload per-frame instance, material table, and indirect draw buffers once at the start of Phase 1
            if (phase == CullingPhase::EARLY && num_instances > 0) {
                resources.upload_buffer(
                    device, cmd, resources.instance_buffer,
                    instances.data(), instances.size() * sizeof(GPUDrivenInstanceData));
                if (!materials.empty()) {
                    resources.upload_buffer(
                        device, cmd, resources.material_buffer,
                        materials.data(), materials.size() * sizeof(MaterialParams));
                }
                resources.upload_buffer(
                    device, cmd, resources.indirect_draw_buffer_phase1,
                    draw_cmds_p1.data(), draw_cmds_p1.size() * sizeof(GPUDrawIndexedIndirectCommand));
                resources.upload_buffer(
                    device, cmd, resources.indirect_draw_buffer_phase2,
                    draw_cmds_p2.data(), draw_cmds_p2.size() * sizeof(GPUDrawIndexedIndirectCommand));
            }

            if (num_instances == 0 || cull_instance_pipeline.layout.bind_group_layouts.empty()) {
                return;
            }

            GPUCameraData phase_cam = cam_data;
            phase_cam.culling_phase = static_cast<uint>(phase);
            auto cam_slice          = fctx->create_uniform(phase_cam);

            GPUTextureViewHandle hiz_view = resources.active_hiz_view();
            if (data.hiz_texture.valid()) {
                if (auto hiz_tex = fg_resources.get<FrameGraphTexture>(data.hiz_texture)) {
                    hiz_view = hiz_tex->view;
                }
            }

            GPUBuffer& draw_buf        = (phase == CullingPhase::EARLY)
                                             ? resources.indirect_draw_buffer_phase1
                                             : resources.indirect_draw_buffer_phase2;
            GPUBuffer& mesh_cmd_buf    = (phase == CullingPhase::EARLY)
                                             ? resources.mesh_draw_commands_phase1
                                             : resources.mesh_draw_commands_phase2;
            GPUBuffer& vis_meshlet_buf = (phase == CullingPhase::EARLY)
                                             ? resources.visible_meshlets_phase1
                                             : resources.visible_meshlets_phase2;

            Array<GPUBindGroupEntry, 9> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = cam_slice;

            entries[1].type          = GPUResourceType::BUFFER;
            entries[1].binding       = 1;
            entries[1].buffer.buffer = resources.instance_buffer.handle;

            entries[2].type          = GPUResourceType::BUFFER;
            entries[2].binding       = 2;
            entries[2].buffer.buffer = draw_buf.handle;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = hiz_view;

            entries[4].type    = GPUResourceType::SAMPLER;
            entries[4].binding = 4;
            entries[4].sampler = resources.point_sampler;

            entries[5].type          = GPUResourceType::BUFFER;
            entries[5].binding       = 5;
            entries[5].buffer.buffer = resources.meshlet_desc_buffer.handle;

            entries[6].type          = GPUResourceType::BUFFER;
            entries[6].binding       = 6;
            entries[6].buffer.buffer = mesh_cmd_buf.handle;

            entries[7].type          = GPUResourceType::BUFFER;
            entries[7].binding       = 7;
            entries[7].buffer.buffer = resources.visibility_history_buffer.handle;

            entries[8].type          = GPUResourceType::BUFFER;
            entries[8].binding       = 8;
            entries[8].buffer.buffer = vis_meshlet_buf.handle;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = cull_instance_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto cull_bg    = fctx->allocate(bg_desc);

            cmd.set_pipeline(cull_instance_pipeline);
            cmd.set_bind_group(0, cull_bg);
            cmd.dispatch_workgroups((num_instances + 31) / 32, 1, 1);

            cmd.resource_barrier(state_transition(
                draw_buf.handle,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                indirect_argument_state()));
        });
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::add_vis_draw_pass(
    FrameGraphBuilder&                  builder,
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    CullingPhase                        phase,
    FrameGraphHandle<FrameGraphTexture> vis_buffer,
    FrameGraphHandle<FrameGraphTexture> depth_target,
    const Vector<GPUBufferHandle>&      geometry_buffers,
    uint                                num_draws)
{
    if (!vis_buffer_pipeline.valid() || num_draws == 0) {
        return vis_buffer;
    }

    struct VisDrawData
    {
        FrameGraphHandle<FrameGraphTexture> vis;
        FrameGraphHandle<FrameGraphTexture> depth;
    };

    auto pass_data = builder.add_pass<VisDrawData>(
        (phase == CullingPhase::EARLY) ? "GPUDriven_VisBuffer_Early" : "GPUDriven_VisBuffer_Late",
        [vis_buffer, depth_target](VisDrawData& data, FrameGraphPassBuilder& pass_builder) {
            data.vis = pass_builder.render(vis_buffer);
            if (depth_target.valid()) {
                data.depth = pass_builder.render(depth_target);
            }
        },
        [this, ctx, extent, phase, geometry_buffers, num_draws](
            const VisDrawData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || !vis_buffer_pipeline.valid()) {
                return;
            }

            auto vis_tex = fg_resources.get<FrameGraphTexture>(data.vis);
            if (!vis_tex) {
                return;
            }

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = vis_tex->view;
            color_attachment.load_op     = (phase == CullingPhase::EARLY) ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
            color_attachment.store_op    = GPUStoreOp::STORE;
            color_attachment.clear_value = {0.0, 0.0, 0.0, 0.0};

            auto depth_attachment = GPURenderPassDepthStencilAttachment{};
            bool has_depth        = false;
            if (data.depth.valid()) {
                if (auto depth_tex = fg_resources.get<FrameGraphTexture>(data.depth)) {
                    depth_attachment.view              = depth_tex->view;
                    depth_attachment.depth_clear_value = 1.0f;
                    depth_attachment.depth_load_op     = (phase == CullingPhase::EARLY) ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
                    depth_attachment.depth_store_op    = GPUStoreOp::STORE;
                    has_depth                          = true;
                }
            }

            auto pass_desc              = GPURenderPassDescriptor{};
            pass_desc.color_attachments = color_attachment;
            if (has_depth) {
                pass_desc.depth_stencil_attachment = depth_attachment;
            }

            GPUBuffer& draw_buf = (phase == CullingPhase::EARLY)
                                      ? resources.indirect_draw_buffer_phase1
                                      : resources.indirect_draw_buffer_phase2;

            GPUBufferHandle mat_buf_h = ctx.scene.scene_materials.valid()
                                            ? ctx.scene.scene_materials.buffer
                                            : resources.material_buffer.handle;
            GPUSize64       mat_off   = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.offset : 0;
            GPUSize64       mat_size  = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.size : 0;

            GPUVisCameraData base_cam = build_vis_camera_data(ctx, extent);

            auto cmd = fctx->cmdlist;
            cmd.begin_render_pass(pass_desc);
            cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            cmd.set_scissor_rect(0, 0, extent.width, extent.height);

            GPURenderPipelineHandle active_pipeline{};
            for (uint i = 0; i < num_draws && i < static_cast<uint>(ctx.scene.meshes.size()); ++i) {
                const auto& mesh = ctx.scene.meshes[i];
                if (!mesh.geometry.index_slice.buffer.valid() || mesh.index_count == 0) {
                    continue;
                }
                if (mesh.material_params.flags.contains(MaterialFlag::TRANSMISSIVE)) {
                    continue;
                }

                GPURenderPipelineHandle desired_pipeline = vis_buffer_pipeline.pipeline;
                if (mesh.material_params.flags.contains(MaterialFlag::ALPHA_TEST) && vis_buffer_alpha_pipeline.valid()) {
                    desired_pipeline = vis_buffer_alpha_pipeline.pipeline;
                } else if (mesh.material_params.flags.contains(MaterialFlag::DOUBLE_SIDED) && vis_buffer_double_sided_pipeline.valid()) {
                    desired_pipeline = vis_buffer_double_sided_pipeline.pipeline;
                }
                if (desired_pipeline != active_pipeline) {
                    cmd.set_pipeline(desired_pipeline);
                    active_pipeline = desired_pipeline;
                }

                GPUVisCameraData inst_cam     = base_cam;
                inst_cam.screen_size_params.w = uint_bits_as_float(i);
                auto cam_slice                = fctx->create_uniform(inst_cam);

                Array<GPUBindGroupEntry, 5> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = cam_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = resources.instance_buffer.handle;

                entries[2].type          = GPUResourceType::BUFFER;
                entries[2].binding       = 2;
                entries[2].buffer.buffer = mesh.geometry.vertex_slice.buffer.valid()
                                               ? mesh.geometry.vertex_slice.buffer
                                               : resources.dummy_storage_buffer.handle;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = mesh.geometry.index_slice.buffer.valid()
                                               ? mesh.geometry.index_slice.buffer
                                               : resources.dummy_storage_buffer.handle;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = mat_buf_h;
                entries[4].buffer.offset = mat_off;
                entries[4].buffer.size   = mat_size;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = vis_buffer_bgl;
                bg_desc.entries = entries;
                auto bg         = fctx->allocate(bg_desc);

                cmd.set_bind_group(0, bg);
                cmd.draw_indirect(draw_buf, static_cast<GPUSize64>(i) * sizeof(GPUDrawIndexedIndirectCommand), 1);
            }

            cmd.end_render_pass();
        });

    return pass_data.vis;
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::add_vis_shading_compute_pass(
    FrameGraphBuilder&                   builder,
    const RenderFrameContext&            ctx,
    GPUExtent2D                          extent,
    FrameGraphHandle<FrameGraphTexture>  vis_buffer,
    FrameGraphHandle<FrameGraphTexture>  hdr_color,
    FrameGraphHandle<FrameGraphTexture>  shadow_map,
    const Vector<GPUBufferHandle>&       geometry_buffers,
    const Vector<ShadingModelID>&        active_shading_models,
    const HashMap<ShadingModelID, uint>& shading_buckets,
    const Vector<uint8_t>&               material_params_bytes)
{
    if (!prefix_sum_pass.valid() || !mat_classify_pipeline.valid() || !mat_compact_pipeline.valid() || !vis_shading_cs_bgl.valid() || active_shading_models.empty()) {
        return hdr_color;
    }

    struct VisShadingComputeData
    {
        FrameGraphHandle<FrameGraphTexture> vis;
        FrameGraphHandle<FrameGraphTexture> color;
        FrameGraphHandle<FrameGraphTexture> shadow;
    };

    auto      shadows         = ctx.frame_data ? ctx.frame_data->try_get<ShadowTargets>() : nullptr;
    Matrix4x4 light_view_proj = shadows ? shadows->light_view_proj : shadow_pass.get_light_view_proj();

    auto pass_data = builder.add_pass<VisShadingComputeData>(
        "GPUDriven_VisShading_Compute",
        [vis_buffer, hdr_color, shadow_map](VisShadingComputeData& data, FrameGraphPassBuilder& pass_builder) {
            data.vis   = pass_builder.sample(vis_buffer);
            data.color = pass_builder.write(hdr_color);
            if (shadow_map.valid()) {
                data.shadow = pass_builder.sample(shadow_map);
            }
        },
        [this, ctx, extent, geometry_buffers, active_shading_models, shading_buckets, material_params_bytes, light_view_proj](
            const VisShadingComputeData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid()) {
                return;
            }
            auto vis_tex   = fg_resources.get<FrameGraphTexture>(data.vis);
            auto color_tex = fg_resources.get<FrameGraphTexture>(data.color);
            if (!vis_tex || !color_tex || !resources.vis_dispatch_args_buffer.valid() || !resources.vis_tile_coords_buffer.valid() || !resources.vis_tile_flags_buffer.valid() || !resources.vis_tile_offsets_buffer.valid()) {
                return;
            }

            const uint tiles_x              = std::max(1u, (extent.width + 7u) / 8u);
            const uint tiles_y              = std::max(1u, (extent.height + 7u) / 8u);
            const uint max_tiles_per_bucket = tiles_x * tiles_y;
            const uint num_buckets          = std::min(32u, std::max(1u, static_cast<uint>(active_shading_models.size())));
            const uint total_tile_slots     = num_buckets * max_tiles_per_bucket;

            // 1. Classify 8x8 tiles by shading model bucket into deterministic scanline-ordered tile lists via PrefixSum
            GPUMaterialClassifyParams classify_params{};
            classify_params.width                = extent.width;
            classify_params.height               = extent.height;
            classify_params.tiles_x              = tiles_x;
            classify_params.tiles_y              = tiles_y;
            classify_params.num_buckets          = num_buckets;
            classify_params.max_tiles_per_bucket = max_tiles_per_bucket;
            auto classify_slice                  = fctx->create_uniform(classify_params);

            Array<GPUBindGroupEntry, 7> classify_entries{};
            classify_entries[0].type    = GPUResourceType::BUFFER;
            classify_entries[0].binding = 0;
            classify_entries[0].buffer  = classify_slice;

            classify_entries[1].type    = GPUResourceType::TEXTURE;
            classify_entries[1].binding = 1;
            classify_entries[1].texture = vis_tex->view;

            classify_entries[2].type          = GPUResourceType::BUFFER;
            classify_entries[2].binding       = 2;
            classify_entries[2].buffer.buffer = resources.instance_buffer.handle;

            classify_entries[3].type          = GPUResourceType::BUFFER;
            classify_entries[3].binding       = 3;
            classify_entries[3].buffer.buffer = resources.vis_dispatch_args_buffer.handle;

            classify_entries[4].type          = GPUResourceType::BUFFER;
            classify_entries[4].binding       = 4;
            classify_entries[4].buffer.buffer = resources.vis_tile_coords_buffer.handle;

            classify_entries[5].type          = GPUResourceType::BUFFER;
            classify_entries[5].binding       = 5;
            classify_entries[5].buffer.buffer = resources.vis_tile_flags_buffer.handle;

            classify_entries[6].type          = GPUResourceType::BUFFER;
            classify_entries[6].binding       = 6;
            classify_entries[6].buffer.buffer = resources.vis_tile_offsets_buffer.handle;

            auto classify_bg_desc    = GPUBindGroupDescriptor{};
            classify_bg_desc.layout  = mat_classify_pipeline.layout.get_bind_group_layout(0);
            classify_bg_desc.entries = classify_entries;
            auto classify_bg         = fctx->allocate(classify_bg_desc);

            Array<GPUBindGroupEntry, 7> compact_entries{};
            compact_entries[0].type    = GPUResourceType::BUFFER;
            compact_entries[0].binding = 0;
            compact_entries[0].buffer  = classify_slice;

            compact_entries[1].type    = GPUResourceType::TEXTURE;
            compact_entries[1].binding = 1;
            compact_entries[1].texture = vis_tex->view;

            compact_entries[2].type          = GPUResourceType::BUFFER;
            compact_entries[2].binding       = 2;
            compact_entries[2].buffer.buffer = resources.instance_buffer.handle;

            compact_entries[3].type          = GPUResourceType::BUFFER;
            compact_entries[3].binding       = 3;
            compact_entries[3].buffer.buffer = resources.vis_dispatch_args_buffer.handle;

            compact_entries[4].type          = GPUResourceType::BUFFER;
            compact_entries[4].binding       = 4;
            compact_entries[4].buffer.buffer = resources.vis_tile_coords_buffer.handle;

            compact_entries[5].type          = GPUResourceType::BUFFER;
            compact_entries[5].binding       = 5;
            compact_entries[5].buffer.buffer = resources.vis_tile_flags_buffer.handle;

            compact_entries[6].type          = GPUResourceType::BUFFER;
            compact_entries[6].binding       = 6;
            compact_entries[6].buffer.buffer = resources.vis_tile_offsets_buffer.handle;

            auto compact_bg_desc    = GPUBindGroupDescriptor{};
            compact_bg_desc.layout  = mat_compact_pipeline.layout.get_bind_group_layout(0);
            compact_bg_desc.entries = compact_entries;
            auto compact_bg         = fctx->allocate(compact_bg_desc);

            auto cmd = fctx->cmdlist;
            cmd.set_pipeline(mat_classify_pipeline);
            cmd.set_bind_group(0, classify_bg);
            cmd.dispatch_workgroups(tiles_x, tiles_y, 1);

            cmd.resource_barrier(state_transition(
                resources.vis_tile_flags_buffer.handle,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            prefix_sum_pass.execute(
                cmd,
                *fctx->arena,
                resources.vis_tile_flags_buffer.handle,
                resources.vis_tile_offsets_buffer.handle,
                total_tile_slots);

            cmd.resource_barrier(state_transition(
                resources.vis_tile_offsets_buffer.handle,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            cmd.set_pipeline(mat_compact_pipeline);
            cmd.set_bind_group(0, compact_bg);
            cmd.dispatch_workgroups((total_tile_slots + 255u) / 256u, 1u, 1u);

            cmd.resource_barrier(state_transition(
                resources.vis_dispatch_args_buffer.handle,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                indirect_argument_state()));
            cmd.resource_barrier(state_transition(
                resources.vis_tile_coords_buffer.handle,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                shader_resource_buffer_state(GPUBarrierSync::COMPUTE)));

            // 2. Shade classified tiles per ShadingModelID via indirect compute dispatch
            GPUVisCameraData base_cam = build_vis_camera_data(ctx, extent);
            base_cam.light_view_proj  = light_view_proj;

            GPUTextureViewHandle shadow_view = resources.default_hiz_view.handle;
            if (data.shadow.valid()) {
                if (auto shadow_tex = fg_resources.get<FrameGraphTexture>(data.shadow)) {
                    shadow_view                  = shadow_tex->view;
                    base_cam.ambient_color_pad.w = 1.0f;
                }
            }

            GPUBufferHandle mat_buf_h = ctx.scene.scene_materials.valid()
                                            ? ctx.scene.scene_materials.buffer
                                            : resources.material_buffer.handle;
            GPUSize64       mat_off   = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.offset : 0;
            GPUSize64       mat_size  = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.size : 0;

            GPUBufferHandle vbuf_h = ctx.scene.scene_vbuffer.valid()
                                         ? ctx.scene.scene_vbuffer.buffer
                                         : ((!geometry_buffers.empty() && geometry_buffers[0].valid())
                                                   ? geometry_buffers[0]
                                                   : resources.dummy_storage_buffer.handle);
            GPUBufferHandle ibuf_h = ctx.scene.scene_ibuffer.valid()
                                         ? ctx.scene.scene_ibuffer.buffer
                                         : ((!geometry_buffers.empty() && geometry_buffers[0].valid())
                                                   ? geometry_buffers[0]
                                                   : resources.dummy_storage_buffer.handle);

            GPUBufferSlice frame_slice = resolve_frame_uniforms_slice(ctx, fctx);

            for (ShadingModelID model_id : active_shading_models) {
                GPUComputePipeline pipe = get_or_create_vis_shading_compute_pipeline(model_id);
                if (!pipe.valid()) {
                    continue;
                }

                uint bucket = 0;
                if (auto it = shading_buckets.find(model_id); it != shading_buckets.end()) {
                    bucket = it->second;
                }

                GPUVisCameraData shade_cam     = base_cam;
                shade_cam.screen_size_params.z = uint_bits_as_float(bucket);
                auto cam_slice                 = fctx->create_uniform(shade_cam);

                GPUTileShadeParams tile_params{};
                tile_params.bucket_offset = bucket * max_tiles_per_bucket;
                tile_params.width         = extent.width;
                tile_params.height        = extent.height;
                auto tile_slice           = fctx->create_uniform(tile_params);

                Array<GPUBindGroupEntry, 12> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = cam_slice;

                entries[1].type    = GPUResourceType::TEXTURE;
                entries[1].binding = 1;
                entries[1].texture = vis_tex->view;

                entries[2].type          = GPUResourceType::BUFFER;
                entries[2].binding       = 2;
                entries[2].buffer.buffer = resources.instance_buffer.handle;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = mat_buf_h;
                entries[3].buffer.offset = mat_off;
                entries[3].buffer.size   = mat_size;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = vbuf_h;

                entries[5].type          = GPUResourceType::BUFFER;
                entries[5].binding       = 5;
                entries[5].buffer.buffer = ibuf_h;

                entries[6].type    = GPUResourceType::TEXTURE;
                entries[6].binding = 6;
                entries[6].texture = shadow_view;

                entries[7].type    = GPUResourceType::SAMPLER;
                entries[7].binding = 7;
                entries[7].sampler = resources.point_sampler;

                entries[8].type    = GPUResourceType::STORAGE_TEXTURE;
                entries[8].binding = 8;
                entries[8].texture = color_tex->view;

                entries[9].type          = GPUResourceType::BUFFER;
                entries[9].binding       = 9;
                entries[9].buffer.buffer = resources.vis_tile_coords_buffer.handle;

                entries[10].type    = GPUResourceType::BUFFER;
                entries[10].binding = 10;
                entries[10].buffer  = tile_slice;

                entries[11].type    = GPUResourceType::BUFFER;
                entries[11].binding = 11;
                entries[11].buffer  = frame_slice;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = vis_shading_cs_bgl;
                bg_desc.entries = entries;
                auto bg         = fctx->allocate(bg_desc);

                Array<GPUBindGroupEntry, 1> params_entries{};
                params_entries[0].type    = GPUResourceType::BUFFER;
                params_entries[0].binding = 0;
                if (!material_params_bytes.empty()) {
                    params_entries[0].buffer = fctx->create_uniform(material_params_bytes.data(), material_params_bytes.size(), 16);
                } else {
                    params_entries[0].buffer.buffer = resources.dummy_storage_buffer.handle;
                }
                auto pbg_desc    = GPUBindGroupDescriptor{};
                pbg_desc.layout  = vis_shading_params_bgl;
                pbg_desc.entries = params_entries;
                auto params_bg   = fctx->allocate(pbg_desc);

                GPUResourceTable mat_tex_table = ctx.scene.material_textures_table.valid()
                                                     ? ctx.scene.material_textures_table
                                                     : material_textures->get_resource_table();

                cmd.set_pipeline(pipe);
                cmd.set_bind_group(0, bg);
                cmd.set_bind_group(1, params_bg);
                if (mat_tex_table.valid()) {
                    cmd.set_resource_table(2, mat_tex_table);
                }
                cmd.dispatch_workgroups_indirect(
                    resources.vis_dispatch_args_buffer,
                    static_cast<GPUSize64>(bucket) * sizeof(GPUDispatchIndirectCommand));
            }
        });

    return pass_data.color;
}

GBufferData GPUDrivenRenderer::add_vis_gbuffer_resolve_pass(
    FrameGraphBuilder&                   builder,
    const RenderFrameContext&            ctx,
    GPUExtent2D                          extent,
    FrameGraphHandle<FrameGraphTexture>  vis_buffer,
    FrameGraphHandle<FrameGraphTexture>  depth_target,
    const Vector<GPUBufferHandle>&       geometry_buffers,
    const Vector<ShadingModelID>&        active_shading_models,
    const HashMap<ShadingModelID, uint>& shading_buckets,
    const Vector<uint8_t>&               material_params_bytes)
{
    struct VisGBufferResolveData
    {
        FrameGraphHandle<FrameGraphTexture> vis;
        FrameGraphHandle<FrameGraphTexture> albedo_occlusion;
        FrameGraphHandle<FrameGraphTexture> normal_roughness_metallic;
        FrameGraphHandle<FrameGraphTexture> emissive;
        FrameGraphHandle<FrameGraphTexture> shading_model_clearcoat;
    };

    auto pass_data = builder.add_pass<VisGBufferResolveData>(
        "GPUDriven_VisGBuffer_Resolve",
        [vis_buffer, extent](VisGBufferResolveData& data, FrameGraphPassBuilder& pass_builder) {
            data.vis = pass_builder.sample(vis_buffer);

            auto make_gbuf_tex = [&](CString label, GPUTextureFormat fmt) {
                auto desc      = GPUTextureDescriptor{};
                desc.label     = label;
                desc.size      = {extent.width, extent.height, 1};
                desc.dimension = GPUTextureDimension::x2D;
                desc.format    = fmt;
                desc.usage     = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                return pass_builder.create<FrameGraphTexture>(desc);
            };

            data.albedo_occlusion          = make_gbuf_tex("gpudriven_gbuffer_albedo_occlusion", GPUTextureFormat::RGBA16UNORM);
            data.normal_roughness_metallic = make_gbuf_tex("gpudriven_gbuffer_normal_roughness_metallic", GPUTextureFormat::RGBA16SNORM);
            data.emissive                  = make_gbuf_tex("gpudriven_gbuffer_emissive", GPUTextureFormat::RG11B10UFLOAT);
            data.shading_model_clearcoat   = make_gbuf_tex("gpudriven_gbuffer_shading_model_clearcoat", GPUTextureFormat::RG8UINT);
        },
        [this, ctx, extent, geometry_buffers, active_shading_models, shading_buckets, material_params_bytes](
            const VisGBufferResolveData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid()) {
                return;
            }

            auto vis_tex      = fg_resources.get<FrameGraphTexture>(data.vis);
            auto albedo_tex   = fg_resources.get<FrameGraphTexture>(data.albedo_occlusion);
            auto normal_tex   = fg_resources.get<FrameGraphTexture>(data.normal_roughness_metallic);
            auto emissive_tex = fg_resources.get<FrameGraphTexture>(data.emissive);
            auto shading_tex  = fg_resources.get<FrameGraphTexture>(data.shading_model_clearcoat);
            if (!vis_tex || !albedo_tex || !normal_tex || !emissive_tex || !shading_tex) {
                return;
            }

            auto& cmd = fctx->cmdlist;

            auto make_attachments = [&](GPULoadOp load_op) {
                Array<GPURenderPassColorAttachment, 4> atts{};
                atts[0].view        = albedo_tex->view;
                atts[0].load_op     = load_op;
                atts[0].store_op    = GPUStoreOp::STORE;
                atts[0].clear_value = {0.0, 0.0, 0.0, 0.0};

                atts[1].view        = normal_tex->view;
                atts[1].load_op     = load_op;
                atts[1].store_op    = GPUStoreOp::STORE;
                atts[1].clear_value = {0.0, 0.0, 0.0, 0.0};

                atts[2].view        = emissive_tex->view;
                atts[2].load_op     = load_op;
                atts[2].store_op    = GPUStoreOp::STORE;
                atts[2].clear_value = {0.0, 0.0, 0.0, 0.0};

                atts[3].view        = shading_tex->view;
                atts[3].load_op     = load_op;
                atts[3].store_op    = GPUStoreOp::STORE;
                atts[3].clear_value = {0.0, 0.0, 0.0, 0.0};
                return atts;
            };

            if (active_shading_models.empty() || !vis_gbuffer_bgl.valid() || !vis_gbuffer_pl.valid()) {
                auto atts                   = make_attachments(GPULoadOp::CLEAR);
                auto pass_desc              = GPURenderPassDescriptor{};
                pass_desc.color_attachments = atts;
                cmd.begin_render_pass(pass_desc);
                cmd.end_render_pass();
                return;
            }

            GPUBufferHandle mat_buf_h = ctx.scene.scene_materials.valid()
                                            ? ctx.scene.scene_materials.buffer
                                            : resources.material_buffer.handle;
            GPUSize64       mat_off   = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.offset : 0;
            GPUSize64       mat_size  = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.size : 0;

            GPUBufferHandle vbuf_h = ctx.scene.scene_vbuffer.valid()
                                         ? ctx.scene.scene_vbuffer.buffer
                                         : ((!geometry_buffers.empty() && geometry_buffers[0].valid())
                                                   ? geometry_buffers[0]
                                                   : resources.dummy_storage_buffer.handle);
            GPUBufferHandle ibuf_h = ctx.scene.scene_ibuffer.valid()
                                         ? ctx.scene.scene_ibuffer.buffer
                                         : ((!geometry_buffers.empty() && geometry_buffers[0].valid())
                                                   ? geometry_buffers[0]
                                                   : resources.dummy_storage_buffer.handle);

            GPUBufferSlice mat_params_slice{};
            if (!material_params_bytes.empty()) {
                mat_params_slice = fctx->create_uniform(material_params_bytes.data(), material_params_bytes.size(), 16);
            }

            GPUVisCameraData base_cam = build_vis_camera_data(ctx, extent);

            bool first_pass = true;
            for (ShadingModelID model_id : active_shading_models) {
                GPURenderPipeline pipe = get_or_create_vis_gbuffer_pipeline(model_id);
                if (!pipe.valid()) {
                    continue;
                }

                uint bucket = 0;
                if (auto it = shading_buckets.find(model_id); it != shading_buckets.end()) {
                    bucket = it->second;
                }

                GPUVisCameraData resolve_cam     = base_cam;
                resolve_cam.screen_size_params.z = uint_bits_as_float(bucket);
                auto cam_slice                   = fctx->create_uniform(resolve_cam);
                auto frame_slice                 = resolve_frame_uniforms_slice(ctx, fctx);

                Array<GPUBindGroupEntry, 7> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = cam_slice;

                entries[1].type    = GPUResourceType::TEXTURE;
                entries[1].binding = 1;
                entries[1].texture = vis_tex->view;

                entries[2].type          = GPUResourceType::BUFFER;
                entries[2].binding       = 2;
                entries[2].buffer.buffer = resources.instance_buffer.handle;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = mat_buf_h;
                entries[3].buffer.offset = mat_off;
                entries[3].buffer.size   = mat_size;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = vbuf_h;

                entries[5].type          = GPUResourceType::BUFFER;
                entries[5].binding       = 5;
                entries[5].buffer.buffer = ibuf_h;

                entries[6].type    = GPUResourceType::BUFFER;
                entries[6].binding = 6;
                entries[6].buffer  = frame_slice;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = vis_gbuffer_bgl.handle;
                bg_desc.entries = entries;
                auto bg         = fctx->allocate(bg_desc);

                GPUBindGroupEntry param_entry{};
                param_entry.type    = GPUResourceType::BUFFER;
                param_entry.binding = 0;
                if (mat_params_slice.valid()) {
                    param_entry.buffer = mat_params_slice;
                } else {
                    param_entry.buffer.buffer = resources.dummy_storage_buffer.handle;
                }
                auto params_bg_desc    = GPUBindGroupDescriptor{};
                params_bg_desc.layout  = vis_shading_params_bgl.handle;
                params_bg_desc.entries = param_entry;
                auto params_bg         = fctx->allocate(params_bg_desc);

                GPUResourceTable mat_tex_table = ctx.scene.material_textures_table.valid()
                                                     ? ctx.scene.material_textures_table
                                                     : material_textures->get_resource_table();

                auto atts                   = make_attachments(first_pass ? GPULoadOp::CLEAR : GPULoadOp::LOAD);
                auto pass_desc              = GPURenderPassDescriptor{};
                pass_desc.color_attachments = atts;
                cmd.begin_render_pass(pass_desc);
                cmd.set_viewport(0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f);
                cmd.set_scissor_rect(0, 0, extent.width, extent.height);
                cmd.set_pipeline(pipe);
                cmd.set_bind_group(0, bg);
                cmd.set_bind_group(1, params_bg);
                if (mat_tex_table.valid()) {
                    cmd.set_resource_table(2, mat_tex_table);
                }
                cmd.draw(3, 1, 0, 0);
                cmd.end_render_pass();

                first_pass = false;
            }

            if (first_pass) {
                auto atts                   = make_attachments(GPULoadOp::CLEAR);
                auto pass_desc              = GPURenderPassDescriptor{};
                pass_desc.color_attachments = atts;
                cmd.begin_render_pass(pass_desc);
                cmd.end_render_pass();
            }
        });

    GBufferData gbuffer{};
    gbuffer.albedo_occlusion          = pass_data.albedo_occlusion;
    gbuffer.normal_roughness_metallic = pass_data.normal_roughness_metallic;
    gbuffer.emissive                  = pass_data.emissive;
    gbuffer.shading_model_clearcoat   = pass_data.shading_model_clearcoat;
    gbuffer.depth_stencil             = depth_target;
    return gbuffer;
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::add_translucent_forward_pass(
    FrameGraphBuilder&                  builder,
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    FrameGraphHandle<FrameGraphTexture> hdr_color,
    FrameGraphHandle<FrameGraphTexture> depth_target,
    FrameGraphHandle<FrameGraphTexture> shadow_map)
{
    if (!vis_translucent_pipeline.valid() || ctx.scene.meshes.empty()) {
        return hdr_color;
    }

    struct TranslucentItem
    {
        uint  mesh_idx;
        float dist_sq;
    };
    Vector<TranslucentItem> translucent_meshes;
    for (uint i = 0; i < static_cast<uint>(ctx.scene.meshes.size()); ++i) {
        const auto& mesh = ctx.scene.meshes[i];
        if (!mesh.geometry.index_slice.buffer.valid() || mesh.index_count == 0) continue;
        if (!mesh.material_params.flags.contains(MaterialFlag::TRANSMISSIVE)) continue;
        Vector3 center  = Vector3(mesh.transform[3]);
        Vector3 delta   = center - ctx.view.camera_position;
        float   dist_sq = glm::dot(delta, delta);
        translucent_meshes.push_back({i, dist_sq});
    }

    if (translucent_meshes.empty()) {
        return hdr_color;
    }

    std::sort(translucent_meshes.begin(), translucent_meshes.end(), [](const TranslucentItem& a, const TranslucentItem& b) {
        return a.dist_sq > b.dist_sq;
    });

    struct TranslucentData
    {
        FrameGraphHandle<FrameGraphTexture> color;
        FrameGraphHandle<FrameGraphTexture> depth;
        FrameGraphHandle<FrameGraphTexture> shadow;
    };

    auto      shadows         = ctx.frame_data ? ctx.frame_data->try_get<ShadowTargets>() : nullptr;
    Matrix4x4 light_view_proj = shadows ? shadows->light_view_proj : shadow_pass.get_light_view_proj();

    auto pass_data = builder.add_pass<TranslucentData>(
        "GPUDriven_Translucent_Forward",
        [hdr_color, depth_target, shadow_map](TranslucentData& data, FrameGraphPassBuilder& pass_builder) {
            data.color = pass_builder.render(hdr_color);
            if (depth_target.valid()) {
                data.depth = pass_builder.read(depth_target);
            }
            if (shadow_map.valid()) {
                data.shadow = pass_builder.read(shadow_map);
            }
        },
        [this, ctx, extent, translucent_meshes = std::move(translucent_meshes), light_view_proj](
            const TranslucentData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid()) return;

            auto color_tex = fg_resources.get<FrameGraphTexture>(data.color);
            if (!color_tex) return;

            auto color_attachment     = GPURenderPassColorAttachment{};
            color_attachment.view     = color_tex->view;
            color_attachment.load_op  = GPULoadOp::LOAD;
            color_attachment.store_op = GPUStoreOp::STORE;

            auto depth_attachment = GPURenderPassDepthStencilAttachment{};
            bool has_depth        = false;
            if (data.depth.valid()) {
                if (auto depth_tex = fg_resources.get<FrameGraphTexture>(data.depth)) {
                    depth_attachment.view              = depth_tex->view;
                    depth_attachment.depth_clear_value = 1.0f;
                    depth_attachment.depth_load_op     = GPULoadOp::LOAD;
                    depth_attachment.depth_store_op    = GPUStoreOp::STORE;
                    has_depth                          = true;
                }
            }

            auto pass_desc              = GPURenderPassDescriptor{};
            pass_desc.color_attachments = color_attachment;
            if (has_depth) {
                pass_desc.depth_stencil_attachment = depth_attachment;
            }

            GPUVisCameraData base_cam = build_vis_camera_data(ctx, extent);
            base_cam.light_view_proj  = light_view_proj;

            GPUTextureViewHandle shadow_view = resources.default_hiz_view.handle;
            if (data.shadow.valid()) {
                if (auto shadow_tex = fg_resources.get<FrameGraphTexture>(data.shadow)) {
                    shadow_view                  = shadow_tex->view;
                    base_cam.ambient_color_pad.w = 1.0f;
                }
            }

            GPUBufferHandle mat_buf_h = ctx.scene.scene_materials.valid()
                                            ? ctx.scene.scene_materials.buffer
                                            : resources.material_buffer.handle;
            GPUSize64       mat_off   = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.offset : 0;
            GPUSize64       mat_size  = ctx.scene.scene_materials.valid() ? ctx.scene.scene_materials.size : 0;

            auto cmd = fctx->cmdlist;
            cmd.begin_render_pass(pass_desc);
            cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            cmd.set_scissor_rect(0, 0, extent.width, extent.height);
            cmd.set_pipeline(vis_translucent_pipeline.pipeline);

            GPUBufferSlice frame_slice = resolve_frame_uniforms_slice(ctx, fctx);

            for (const auto& item : translucent_meshes) {
                const auto&      mesh         = ctx.scene.meshes[item.mesh_idx];
                GPUVisCameraData inst_cam     = base_cam;
                inst_cam.screen_size_params.w = uint_bits_as_float(item.mesh_idx);
                auto cam_slice                = fctx->create_uniform(inst_cam);

                Array<GPUBindGroupEntry, 8> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = cam_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = resources.instance_buffer.handle;

                entries[2].type          = GPUResourceType::BUFFER;
                entries[2].binding       = 2;
                entries[2].buffer.buffer = mat_buf_h;
                entries[2].buffer.offset = mat_off;
                entries[2].buffer.size   = mat_size;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = mesh.geometry.vertex_slice.buffer.valid()
                                               ? mesh.geometry.vertex_slice.buffer
                                               : resources.dummy_storage_buffer.handle;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = mesh.geometry.index_slice.buffer;

                entries[5].type    = GPUResourceType::TEXTURE;
                entries[5].binding = 5;
                entries[5].texture = shadow_view;

                entries[6].type    = GPUResourceType::SAMPLER;
                entries[6].binding = 6;
                entries[6].sampler = resources.point_sampler;

                entries[7].type    = GPUResourceType::BUFFER;
                entries[7].binding = 7;
                entries[7].buffer  = frame_slice;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = vis_translucent_bgl;
                bg_desc.entries = entries;
                auto bg         = fctx->allocate(bg_desc);

                GPUResourceTable mat_tex_table = ctx.scene.material_textures_table.valid()
                                                     ? ctx.scene.material_textures_table
                                                     : material_textures->get_resource_table();
                cmd.set_bind_group(0, bg);
                if (mat_tex_table.valid()) {
                    cmd.set_resource_table(2, mat_tex_table);
                }
                cmd.draw(mesh.index_count, 1, 0, 0);
            }

            cmd.end_render_pass();
        });

    return pass_data.color;
}

void GPUDrivenRenderer::add_meshlet_draw_pass(
    FrameGraphBuilder&                  builder,
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    FrameGraphHandle<FrameGraphTexture> hdr_color,
    FrameGraphHandle<FrameGraphTexture> depth_target)
{
    struct MeshletDrawData
    {
        FrameGraphHandle<FrameGraphTexture> color;
        FrameGraphHandle<FrameGraphTexture> depth;
    };

    builder.add_pass<MeshletDrawData>(
        "GPUDriven_Meshlet_Draw",
        [hdr_color, depth_target](MeshletDrawData& data, FrameGraphPassBuilder& pass_builder) {
            data.color = pass_builder.render(hdr_color);
            if (depth_target.valid()) {
                data.depth = pass_builder.render(depth_target);
            }
        },
        [this, ctx, extent](const MeshletDrawData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || !meshlet_pipeline.valid()) {
                return;
            }

            auto color_tex = fg_resources.get<FrameGraphTexture>(data.color);
            if (!color_tex) {
                return;
            }

            auto color_attachment     = GPURenderPassColorAttachment{};
            color_attachment.view     = color_tex->view;
            color_attachment.load_op  = GPULoadOp::LOAD;
            color_attachment.store_op = GPUStoreOp::STORE;

            auto depth_attachment = GPURenderPassDepthStencilAttachment{};
            bool has_depth        = false;
            if (data.depth.valid()) {
                if (auto depth_tex = fg_resources.get<FrameGraphTexture>(data.depth)) {
                    depth_attachment.view              = depth_tex->view;
                    depth_attachment.depth_clear_value = 1.0f;
                    depth_attachment.depth_load_op     = GPULoadOp::LOAD;
                    depth_attachment.depth_store_op    = GPUStoreOp::STORE;
                    has_depth                          = true;
                }
            }

            auto pass_desc              = GPURenderPassDescriptor{};
            pass_desc.color_attachments = color_attachment;
            if (has_depth) {
                pass_desc.depth_stencil_attachment = depth_attachment;
            }

            auto cmd = fctx->cmdlist;
            cmd.begin_render_pass(pass_desc);
            cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            cmd.set_scissor_rect(0, 0, extent.width, extent.height);

            const float    exposure_scale  = resolve_exposure_scale(ctx.view);
            ShadingModelID bound_model_id  = 0;
            Vector3        light_dir       = glm::normalize(Vector3(0.5f, 0.8f, 0.6f));
            Vector3        light_color     = Vector3(1.0f);
            float          light_intensity = 1.0f;
            if (!ctx.scene.directional_lights.empty()) {
                const auto& sun = ctx.scene.directional_lights[0];
                const float len = glm::length(sun.direction);
                if (len > 1e-5f) {
                    light_dir = -sun.direction / len;
                }
                light_color     = sun.color;
                light_intensity = std::max(sun.intensity * exposure_scale, 0.0f);
            }

            for (const auto& prim : ctx.scene.meshlets) {
                if (!prim.geometry.valid()) {
                    continue;
                }

                ShadingModelID model_id = prim.shading_model_id;
                if (prim.material_params.flags.contains(MaterialFlag::UNLIT)) {
                    if (auto unlit = ShadingModelRegistry::resolve_id("lyra:Unlit")) {
                        model_id = *unlit;
                    }
                }

                GPURenderPipeline prim_pipe = get_or_create_meshlet_pipeline(model_id);
                if (!prim_pipe.valid()) {
                    continue;
                }
                if (model_id != bound_model_id) {
                    cmd.set_pipeline(prim_pipe);
                    bound_model_id = model_id;
                }

                GPUBufferSlice frame_slice = resolve_frame_uniforms_slice(ctx, fctx);

                GPUMeshletCameraData cam{};
                cam.view_proj = ctx.view.view_projection * prim.transform;
                cam.model     = prim.transform;
                std::memcpy(cam.frustum_planes, ctx.view.frustum_planes.data(), sizeof(cam.frustum_planes));
                cam.camera_pos_fov      = Vector4(ctx.view.camera_position, glm::radians(ctx.view.fov));
                cam.screen_size         = Vector2(static_cast<float>(extent.width), static_cast<float>(extent.height));
                cam.min_pixel_size      = 2.0f;
                cam.enable_cone_culling = settings.enable_cone_culling ? 1u : 0u;
                cam.num_meshlets        = prim.geometry.meshlet_count;
                cam.material            = prim.material_params;
                cam.material.shading_model_id =
                    (prim.material_params.shading_model_id != 0)
                        ? prim.material_params.shading_model_id
                        : static_cast<uint>(prim.shading_model_id);
                cam.light_dir_intensity = Vector4(light_dir, light_intensity);
                cam.light_color_ambient = Vector4(light_color, ctx.scene.ambient_intensity);
                cam.ambient_color_pad   = Vector4(ctx.scene.ambient_color, 0.0f);
                auto cam_slice          = fctx->create_uniform(cam);

                Array<GPUBindGroupEntry, 6> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = cam_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = prim.geometry.meshlet_slice.buffer;
                entries[1].buffer.offset = prim.geometry.meshlet_slice.offset;
                entries[1].buffer.size   = prim.geometry.meshlet_slice.size;

                entries[2].type          = GPUResourceType::BUFFER;
                entries[2].binding       = 2;
                entries[2].buffer.buffer = prim.geometry.meshlet_vertex_slice.buffer;
                entries[2].buffer.offset = prim.geometry.meshlet_vertex_slice.offset;
                entries[2].buffer.size   = prim.geometry.meshlet_vertex_slice.size;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = prim.geometry.meshlet_triangle_slice.buffer;
                entries[3].buffer.offset = prim.geometry.meshlet_triangle_slice.offset;
                entries[3].buffer.size   = prim.geometry.meshlet_triangle_slice.size;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = prim.geometry.vertex_storage_slice.buffer;
                entries[4].buffer.offset = prim.geometry.vertex_storage_slice.offset;
                entries[4].buffer.size   = prim.geometry.vertex_storage_slice.size;

                entries[5].type    = GPUResourceType::BUFFER;
                entries[5].binding = 5;
                entries[5].buffer  = frame_slice;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = meshlet_bind_group_layout;
                bg_desc.entries = entries;
                auto bg         = fctx->allocate(bg_desc);

                cmd.set_bind_group(0, bg);
                uint task_groups = (prim.geometry.meshlet_count + 31u) / 32u;
                cmd.draw_mesh_tasks(task_groups, 1, 1);
            }

            cmd.end_render_pass();
        });
}

void GPUDrivenRenderer::add_hiz_history_copy_pass(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> hiz_texture,
    GPUExtent2D                         depth_extent)
{
    struct HiZCopyData
    {
        FrameGraphHandle<FrameGraphTexture> hiz_src;
    };

    builder.add_pass<HiZCopyData>(
        "GPUDriven_CopyHiZHistory",
        [hiz_texture](HiZCopyData& data, FrameGraphPassBuilder& pass_builder) {
            data.hiz_src = pass_builder.read(hiz_texture, FrameGraphReadOp::SAMPLE);
            pass_builder.preserve();
        },
        [this, depth_extent](const HiZCopyData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid()) {
                return;
            }

            auto src_tex = fg_resources.get<FrameGraphTexture>(data.hiz_src);
            if (!src_tex || !src_tex->texture.valid()) {
                return;
            }

            resources.ensure_hiz_history(device, depth_extent);
            if (!resources.hiz_history_texture.valid()) {
                return;
            }

            uint width  = std::max(1u, depth_extent.width / 2);
            uint height = std::max(1u, depth_extent.height / 2);
            uint mips   = static_cast<uint>(std::floor(std::log2(std::max(width, height)))) + 1;

            auto cmd = fctx->cmdlist;
            cmd.resource_barrier(state_transition(
                src_tex->texture,
                shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                copy_src_texture_state(),
                0,
                1,
                0,
                mips));
            cmd.resource_barrier(state_transition(
                resources.hiz_history_texture.handle,
                undefined_texture_state(),
                copy_dst_texture_state(),
                0,
                1,
                0,
                mips));

            for (uint mip = 0; mip < mips; ++mip) {
                uint mip_w = std::max(1u, width >> mip);
                uint mip_h = std::max(1u, height >> mip);

                GPUTexelCopyTextureInfo src_info{};
                src_info.texture   = src_tex->texture;
                src_info.mip_level = mip;
                src_info.aspect    = GPUTextureAspect::COLOR;

                GPUTexelCopyTextureInfo dst_info{};
                dst_info.texture   = resources.hiz_history_texture.handle;
                dst_info.mip_level = mip;
                dst_info.aspect    = GPUTextureAspect::COLOR;

                cmd.copy_texture_to_texture(src_info, dst_info, {mip_w, mip_h, 1});
            }

            cmd.resource_barrier(state_transition(
                src_tex->texture,
                copy_src_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                0,
                1,
                0,
                mips));
            cmd.resource_barrier(state_transition(
                resources.hiz_history_texture.handle,
                copy_dst_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                0,
                1,
                0,
                mips));
        });
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::add_motion_vectors_pass(
    FrameGraphBuilder&                  builder,
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    FrameGraphHandle<FrameGraphTexture> vis_buffer,
    FrameGraphHandle<FrameGraphTexture> depth_target,
    const Vector<GPUBufferHandle>&      geometry_buffers)
{
    struct MotionVectorPassData
    {
        FrameGraphHandle<FrameGraphTexture> vis;
        FrameGraphHandle<FrameGraphTexture> depth;
        FrameGraphHandle<FrameGraphTexture> motion_vectors;
    };

    auto pass_data = builder.add_pass<MotionVectorPassData>(
        "GPUDriven_MotionVectors",
        [extent, vis_buffer, depth_target](MotionVectorPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.vis   = pass_builder.sample(vis_buffer);
            data.depth = pass_builder.sample(depth_target);

            auto mv_desc        = GPUTextureDescriptor{};
            mv_desc.label       = "gpudriven_motion_vectors";
            mv_desc.size        = {extent.width, extent.height, 1};
            mv_desc.format      = GPUTextureFormat::RG16FLOAT;
            mv_desc.usage       = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            data.motion_vectors = pass_builder.create<FrameGraphTexture>(mv_desc);
        },
        [this, ctx, extent, geometry_buffers](
            const MotionVectorPassData& data, FrameGraphResources& fg_resources, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || !motion_vectors_pipeline.valid()) {
                return;
            }

            auto vis_tex   = fg_resources.get<FrameGraphTexture>(data.vis);
            auto depth_tex = fg_resources.get<FrameGraphTexture>(data.depth);
            auto mv_tex    = fg_resources.get<FrameGraphTexture>(data.motion_vectors);
            if (!vis_tex || !depth_tex || !mv_tex) {
                return;
            }

            GPUMotionVectorParams mv_params{};
            mv_params.unjittered_view_proj     = ctx.view.unjittered_view_projection;
            mv_params.unjittered_inv_view_proj = glm::inverse(ctx.view.unjittered_view_projection);
            mv_params.prev_view_proj           = ctx.view.prev_view_projection;
            mv_params.view_proj                = ctx.view.view_projection;
            mv_params.width                    = extent.width;
            mv_params.height                   = extent.height;
            auto params_slice                  = fctx->create_uniform(mv_params);

            GPUBufferHandle vbuf_h = ctx.scene.scene_vbuffer.valid()
                                         ? ctx.scene.scene_vbuffer.buffer
                                         : ((!geometry_buffers.empty() && geometry_buffers[0].valid())
                                                   ? geometry_buffers[0]
                                                   : resources.dummy_storage_buffer.handle);
            GPUBufferHandle ibuf_h = ctx.scene.scene_ibuffer.valid()
                                         ? ctx.scene.scene_ibuffer.buffer
                                         : ((!geometry_buffers.empty() && geometry_buffers[0].valid())
                                                   ? geometry_buffers[0]
                                                   : resources.dummy_storage_buffer.handle);

            Array<GPUBindGroupEntry, 7> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = params_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = vis_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = depth_tex->view;

            entries[3].type          = GPUResourceType::BUFFER;
            entries[3].binding       = 3;
            entries[3].buffer.buffer = resources.instance_buffer.handle;

            entries[4].type          = GPUResourceType::BUFFER;
            entries[4].binding       = 4;
            entries[4].buffer.buffer = vbuf_h;

            entries[5].type          = GPUResourceType::BUFFER;
            entries[5].binding       = 5;
            entries[5].buffer.buffer = ibuf_h;

            entries[6].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = mv_tex->view;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = motion_vectors_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = fctx->allocate(bg_desc);

            auto cmd = fctx->cmdlist;
            cmd.set_pipeline(motion_vectors_pipeline);
            cmd.set_bind_group(0, bg);
            cmd.dispatch_workgroups((extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1u);
        });

    return pass_data.motion_vectors;
}

void GPUDrivenRenderer::add_telemetry_readback_pass(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> hdr_color,
    uint                                num_draws)
{
    struct TelemetryReadbackData
    {
        FrameGraphHandle<FrameGraphTexture> hdr;
    };

    builder.add_pass<TelemetryReadbackData>(
        "GPUDriven_TelemetryReadback",
        [hdr_color](TelemetryReadbackData& data, FrameGraphPassBuilder& pass_builder) {
            data.hdr = pass_builder.read(hdr_color);
            pass_builder.preserve();
        },
        [this, num_draws](const TelemetryReadbackData&, FrameGraphResources&, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || num_draws == 0) {
                return;
            }
            resources.record_telemetry_copy(fctx->cmdlist, num_draws, settings.enable_two_phase_cull);
        });
}

void GPUDrivenRenderer::execute_opaque(const RenderFrameContext& ctx)
{
    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || (output_mode == GPUDrivenOutputMode::SHADED_HDR && !targets->color.valid())) {
        return;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    if (!ensure_initialized(ctx)) {
        return;
    }

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }
    telemetry.meshlets_rendered = static_cast<uint>(ctx.scene.meshlets.size());
    stats.primitives_count      = triangles;

    resources.read_telemetry(telemetry.phase1_culled, telemetry.phase2_revealed);
    resources.flush_retired_staging();
    GPUCameraData cam_data = build_camera_data(ctx, extent);

    const uint required_instances  = static_cast<uint>(ctx.scene.meshes.size());
    const uint required_meshlets   = static_cast<uint>(ctx.scene.meshlets.size());
    const uint required_mesh_tasks = std::max(1u, (required_meshlets + 31u) / 32u);
    resources.ensure_capacities(device, settings, required_instances, required_meshlets, required_mesh_tasks);

    Vector<GPUDrivenInstanceData>         instances;
    Vector<MaterialParams>                materials;
    Vector<uint8_t>                       material_params_bytes;
    Vector<GPUBufferHandle>               geometry_buffers;
    Vector<ShadingModelID>                active_shading_models;
    HashMap<ShadingModelID, uint>         shading_buckets;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p1;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p2;
    collect_scene_data(
        ctx.scene,
        instances,
        materials,
        material_params_bytes,
        geometry_buffers,
        active_shading_models,
        shading_buckets,
        draw_cmds_p1,
        draw_cmds_p2);

    auto& builder      = ctx.builder;
    auto  depth_target = targets->depth;
    auto  hdr_color    = targets->color;
    auto  shadows      = ctx.frame_data ? ctx.frame_data->try_get<ShadowTargets>() : nullptr;
    auto  shadow_map_h = shadows ? shadows->shadow_map_array : FrameGraphHandle<FrameGraphTexture>{};
    auto  vis_buffer   = allocate_vis_buffer_target(builder, extent);

    const uint num_draws = static_cast<uint>(instances.size());
    add_cull_pass(builder, CullingPhase::EARLY, cam_data, instances, materials, draw_cmds_p1, draw_cmds_p2, {});
    vis_buffer = add_vis_draw_pass(builder, ctx, extent, CullingPhase::EARLY, vis_buffer, depth_target, geometry_buffers, num_draws);

    if (depth_target.valid()) {
        auto hiz_data = hiz_pass.add(builder, depth_target, extent);
        if (settings.enable_two_phase_cull) {
            add_cull_pass(builder, CullingPhase::LATE, cam_data, instances, materials, draw_cmds_p1, draw_cmds_p2, hiz_data.hiz_texture);
            vis_buffer = add_vis_draw_pass(builder, ctx, extent, CullingPhase::LATE, vis_buffer, depth_target, geometry_buffers, num_draws);
        }
        add_hiz_history_copy_pass(builder, hiz_data.hiz_texture, extent);
    }

    if (output_mode == GPUDrivenOutputMode::GBUFFER) {
        auto gbuffer = add_vis_gbuffer_resolve_pass(
            builder,
            ctx,
            extent,
            vis_buffer,
            depth_target,
            geometry_buffers,
            active_shading_models,
            shading_buckets,
            material_params_bytes);
        ctx.publish<GBufferData>(gbuffer);

        if (num_draws > 0) {
            add_telemetry_readback_pass(builder, gbuffer.albedo_occlusion, num_draws);
        }

        if (motion_vectors_pipeline.valid() && depth_target.valid()) {
            auto motion_vectors = add_motion_vectors_pass(builder, ctx, extent, vis_buffer, depth_target, geometry_buffers);
            ctx.publish<MotionVectorTarget>(motion_vectors);
        }

        targets->depth = depth_target;
        return;
    }

    if (num_draws > 0) {
        const uint tiles_x     = std::max(1u, (extent.width + 7u) / 8u);
        const uint tiles_y     = std::max(1u, (extent.height + 7u) / 8u);
        const uint num_buckets = std::min(32u, std::max(1u, static_cast<uint>(active_shading_models.size())));
        resources.ensure_tile_capacity(device, tiles_x * tiles_y * num_buckets);
        hdr_color = add_vis_shading_compute_pass(builder, ctx, extent, vis_buffer, hdr_color, shadow_map_h, geometry_buffers, active_shading_models, shading_buckets, material_params_bytes);
        hdr_color = add_translucent_forward_pass(builder, ctx, extent, hdr_color, depth_target, shadow_map_h);
    }

    if (mesh_shader_supported && !ctx.scene.meshlets.empty() && meshlet_pipeline.valid()) {
        add_meshlet_draw_pass(builder, ctx, extent, hdr_color, depth_target);
    }

    if (num_draws > 0) {
        add_telemetry_readback_pass(builder, hdr_color, num_draws);
    }

    if (motion_vectors_pipeline.valid() && depth_target.valid()) {
        auto motion_vectors = add_motion_vectors_pass(builder, ctx, extent, vis_buffer, depth_target, geometry_buffers);
        ctx.publish<MotionVectorTarget>(motion_vectors);
    }

    targets->color = hdr_color;
    targets->depth = depth_target;
}

RenderFrameOutputs GPUDrivenRenderer::render(const RenderFrameContext& ctx)
{
    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    telemetry.meshlets_rendered = static_cast<uint>(ctx.scene.meshlets.size());
    stats.primitives_count      = triangles;

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (!ctx.color_target.valid() || extent.width == 0 || extent.height == 0) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    if (!ensure_initialized(ctx)) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    // 1. Read back previous frame's culling telemetry, flush retired staging buffers,
    //    pack camera uniforms, and grow GPU buffers if needed
    resources.read_telemetry(telemetry.phase1_culled, telemetry.phase2_revealed);
    resources.flush_retired_staging();
    GPUCameraData cam_data = build_camera_data(ctx, extent);

    const uint required_instances  = static_cast<uint>(ctx.scene.meshes.size());
    const uint required_meshlets   = static_cast<uint>(ctx.scene.meshlets.size());
    const uint required_mesh_tasks = std::max(1u, (required_meshlets + 31u) / 32u);
    resources.ensure_capacities(device, settings, required_instances, required_meshlets, required_mesh_tasks);

    // 2. Prepare scene instance, unified material table, and random-access geometry buffer table
    Vector<GPUDrivenInstanceData>         instances;
    Vector<MaterialParams>                materials;
    Vector<uint8_t>                       material_params_bytes;
    Vector<GPUBufferHandle>               geometry_buffers;
    Vector<ShadingModelID>                active_shading_models;
    HashMap<ShadingModelID, uint>         shading_buckets;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p1;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p2;
    collect_scene_data(
        ctx.scene,
        instances,
        materials,
        material_params_bytes,
        geometry_buffers,
        active_shading_models,
        shading_buckets,
        draw_cmds_p1,
        draw_cmds_p2);

    auto& builder      = ctx.builder;
    auto  depth_target = ctx.depth_target;

    // 3. Shadow map pass
    FrameGraphHandle<FrameGraphTexture> shadow_map_h{};
    if (!ctx.scene.directional_lights.empty() && shadow_pass.valid()) {
        CullResult shadow_vis{};
        const bool has_shadow_vis = (ctx.render_world && ctx.frame_arena);
        if (has_shadow_vis) {
            const float shadow_radius = ctx.view.far_plane > 0.0f ? ctx.view.far_plane : 100.0f;
            shadow_vis                = ctx.cull()
                                            .sphere(ctx.view.camera_position, shadow_radius)
                                            .primitives(CullPrimitiveType::MESH)
                                            .shadows_only()
                                            .execute(ctx.frame_arena);
        }
        auto s_data = shadow_pass.add(
            builder, ctx.view, ctx.scene, 1, 2048, 1024, shadow_vis.mesh_indices, has_shadow_vis);
        shadow_map_h = s_data.shadow_map_array;
    }

    // 4. Allocate transient HDR & Visibility Buffer targets & run Background Pass
    auto hdr_color  = allocate_hdr_target(builder, extent);
    hdr_color       = add_background_pass(builder, ctx, extent, hdr_color);
    auto vis_buffer = allocate_vis_buffer_target(builder, extent);

    // 5. Phase 1: Early GPU Culling & Indirect Visibility Buffer Rasterization
    const uint num_draws = static_cast<uint>(instances.size());
    add_cull_pass(builder, CullingPhase::EARLY, cam_data, instances, materials, draw_cmds_p1, draw_cmds_p2, {});
    vis_buffer = add_vis_draw_pass(builder, ctx, extent, CullingPhase::EARLY, vis_buffer, depth_target, geometry_buffers, num_draws);

    // 6. Hi-Z Pyramid Construction & Phase 2 Late Culling / Visibility Rasterization
    if (depth_target.valid()) {
        auto hiz_data = hiz_pass.add(builder, depth_target, extent);
        if (settings.enable_two_phase_cull) {
            add_cull_pass(builder, CullingPhase::LATE, cam_data, instances, materials, draw_cmds_p1, draw_cmds_p2, hiz_data.hiz_texture);
            vis_buffer = add_vis_draw_pass(builder, ctx, extent, CullingPhase::LATE, vis_buffer, depth_target, geometry_buffers, num_draws);
        }
        add_hiz_history_copy_pass(builder, hiz_data.hiz_texture, extent);
    }

    // 7. Deferred Visibility Buffer Shading (compute tile classification + indirect dispatch)
    if (num_draws > 0) {
        const uint tiles_x     = std::max(1u, (extent.width + 7u) / 8u);
        const uint tiles_y     = std::max(1u, (extent.height + 7u) / 8u);
        const uint num_buckets = std::min(32u, std::max(1u, static_cast<uint>(active_shading_models.size())));
        resources.ensure_tile_capacity(device, tiles_x * tiles_y * num_buckets);
        hdr_color = add_vis_shading_compute_pass(builder, ctx, extent, vis_buffer, hdr_color, shadow_map_h, geometry_buffers, active_shading_models, shading_buckets, material_params_bytes);
        hdr_color = add_translucent_forward_pass(builder, ctx, extent, hdr_color, depth_target, shadow_map_h);
    }

    // 7b. Meshlet Task+Mesh Shader Path (when device supports mesh shaders and scene provides meshlets)
    if (mesh_shader_supported && !ctx.scene.meshlets.empty() && meshlet_pipeline.valid()) {
        add_meshlet_draw_pass(builder, ctx, extent, hdr_color, depth_target);
    }

    // 7c. Copy Phase 1/2 indirect draw counts into CPU-readable telemetry buffers
    if (num_draws > 0) {
        add_telemetry_readback_pass(builder, hdr_color, num_draws);
    }

    // 7d. Prepare per-frame Services & RenderEvent context and invoke post-opaque / upscale / post-process events
    RenderFrameData    frame_data{};
    RenderFrameContext exec_ctx = features.prepare_context(ctx, frame_data);
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = hdr_color;
        targets->depth = depth_target;
    }

    if (!ctx.scene.gaussian_splats.empty()) {
        features.ensure_feature<GaussianSplatFeature>("GaussianSplatting");
    }

    exec_ctx.invoke<RenderEvent::OPAQUE_POST>();
    exec_ctx.invoke<RenderEvent::TRANSPARENT>();
    if (motion_vectors_pipeline.valid() && depth_target.valid()) {
        auto motion_vectors = add_motion_vectors_pass(builder, exec_ctx, extent, vis_buffer, depth_target, geometry_buffers);
        exec_ctx.publish<MotionVectorTarget>(motion_vectors);
    }
    exec_ctx.invoke<RenderEvent::UPSCALE>();
    exec_ctx.invoke<RenderEvent::POST_PROCESS>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        hdr_color = targets->color;
    }

    // 8. Tonemapping Pass (HDR -> display format)
    auto final_color = hdr_color;
    if (tonemap_pass.valid()) {
        FrameGraphHandle<FrameGraphTexture> exposure_h{};
        if (exec_ctx.frame_data) {
            if (auto exp = exec_ctx.frame_data->try_get<AutoExposureTarget>()) {
                exposure_h = exp->exposure_data;
            }
        }
        auto tm_data = tonemap_pass.add(
            builder,
            hdr_color,
            extent,
            exposure_h,
            settings.tonemapping,
            ctx.color_format,
            ctx.color_target);
        final_color = tm_data.ldr_output;
    }

    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = final_color;
    }
    exec_ctx.invoke<RenderEvent::OVERLAY>();
    exec_ctx.invoke<RenderEvent::FRAME_POST>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        final_color = targets->color;
    }

    return RenderFrameOutputs{
        .color = final_color,
        .depth = ctx.depth_target,
    };
}
