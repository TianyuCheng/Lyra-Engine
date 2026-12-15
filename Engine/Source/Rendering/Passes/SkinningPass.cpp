#include <Lyra/Utilities/Logger.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>

using namespace lyra;

struct DualQuatGPU
{
    Vector4 real;
    Vector4 dual;
};

struct SkinningPushParams
{
    uint vertex_count;
    uint src_pos_offset;
    uint src_norm_offset;
    uint src_tangent_offset;
    uint src_joints0_offset;
    uint src_weights0_offset;
    uint src_joints1_offset;
    uint src_weights1_offset;
    uint dst_pos_offset;
    uint dst_norm_offset;
    uint dst_tangent_offset;
    uint tangent_components;
    uint bone_count;
    uint pad[3];
};

static_assert(sizeof(DualQuatGPU) == 32, "DualQuatGPU must be 32 bytes");
static_assert(sizeof(SkinningPushParams) == 64, "SkinningPushParams must be 64 bytes");

static DualQuatGPU matrix_to_dual_quat(const Matrix4x4& m)
{
    Quaternion q = glm::normalize(glm::quat_cast(Matrix3x3(m)));
    Vector3    t = Vector3(m[3]);

    DualQuatGPU dq;
    dq.real = Vector4(q.x, q.y, q.z, q.w);
    dq.dual = Vector4(
        0.5f * (t.x * q.w + t.y * q.z - t.z * q.y),
        0.5f * (-t.x * q.z + t.y * q.w + t.z * q.x),
        0.5f * (t.x * q.y - t.y * q.x + t.z * q.w),
        -0.5f * (t.x * q.x + t.y * q.y + t.z * q.z));
    return dq;
}

static GPUBuffer create_deformed_vertex_buffer(GPUDevice& device, GPUSize64 size)
{
    auto desc  = GPUBufferDescriptor{};
    desc.label = "skinned_deformed_vb";
    desc.size  = size;
    desc.usage = GPUBufferUsage::VERTEX | GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST | GPUBufferUsage::COPY_SRC;
    if (device.features.acceleration_structure) {
        desc.usage |= GPUBufferUsage::BLAS_INPUT;
    }
    return device.create_buffer(desc);
}

bool SkinningPass::init(GPUDevice dev, Compiler compiler, ResourceRetire* in_retire, ShaderCache* shader_cache, FileLoader* file_loader)
{
    if (is_initialized()) return true;

    device = dev;
    retire = in_retire;

    PipelineShaderDescriptor lbs_desc{};
    lbs_desc.module        = "sys://Shaders/Skinning/SkinningPass.slang";
    lbs_desc.compute_entry = "csmain_lbs";

    auto lbs_res = ComputePipelineBuilder(device, compiler, file_loader)
                       .with_shader(lbs_desc)
                       .with_shader_cache(shader_cache)
                       .with_label("compute_skinning_lbs_pipeline")
                       .build();
    if (!lbs_res) {
        spdlog::error("{}", lbs_res.error());
        return false;
    }
    pipeline_lbs = std::move(*lbs_res);
    if (!pipeline_lbs.valid()) {
        return false;
    }

    PipelineShaderDescriptor dqs_desc{};
    dqs_desc.module        = "sys://Shaders/Skinning/SkinningPass.slang";
    dqs_desc.compute_entry = "csmain_dqs";

    auto dqs_res = ComputePipelineBuilder(device, compiler, file_loader)
                       .with_shader(dqs_desc)
                       .with_shader_cache(shader_cache)
                       .with_label("compute_skinning_dqs_pipeline")
                       .build();
    if (!dqs_res) {
        spdlog::error("{}", dqs_res.error());
        return false;
    }
    pipeline_dqs = std::move(*dqs_res);
    if (!pipeline_dqs.valid()) {
        pipeline_lbs.destroy();
        return false;
    }

    return true;
}

void SkinningPass::destroy()
{
    if (!device.valid()) return;

    device.wait();
    for (auto& [id, entry] : entries) {
        if (entry.vertex_buffer.valid()) entry.vertex_buffer.destroy();
    }
    entries.clear();
    pipeline_lbs.destroy();
    pipeline_dqs.destroy();
    device = {};
}

IndexedGeometry SkinningPass::acquire_deformed_geometry(uint entity_id, const IndexedGeometry& src, bool& out_needs_static_copy)
{
    out_needs_static_copy = false;
    IndexedGeometry dst   = src;

    if (!is_initialized() || !src.vertex_slice.valid()) {
        return dst;
    }

    auto& entry = entries[entity_id];
    if (!entry.vertex_buffer.valid() || entry.vertex_size < src.vertex_slice.size) {
        if (entry.vertex_buffer.valid()) {
            if (retire) {
                retire->retire(entry.vertex_buffer);
            } else {
                entry.vertex_buffer.destroy();
            }
        }
        entry.vertex_size     = src.vertex_slice.size;
        entry.vertex_buffer   = create_deformed_vertex_buffer(device, entry.vertex_size);
        out_needs_static_copy = true;
    }

    dst.vertex_slice.buffer  = entry.vertex_buffer.handle;
    dst.vertex_slice.offset  = 0;
    dst.vertex_slice.size    = src.vertex_slice.size;
    dst.vertex_slice.slab_id = 0;

    if (src.stream_offsets.has_position()) {
        dst.position_slice.buffer  = entry.vertex_buffer.handle;
        dst.position_slice.offset  = src.stream_offsets.position;
        dst.position_slice.size    = src.position_slice.size;
        dst.position_slice.slab_id = 0;
    }

    return dst;
}

void SkinningPass::execute(GPUCommandBuffer& cmd, View<SkinningJob> jobs, FrameArena& arena)
{
    if (!is_initialized() || jobs.empty()) {
        return;
    }

    for (const auto& job : jobs) {
        if (job.bone_matrices.empty() || job.source_geometry.vertex_count == 0) continue;

        auto it = entries.find(job.entity_id);
        if (it == entries.end() || !it->second.vertex_buffer.valid()) continue;

        if (job.needs_static_copy && job.source_geometry.vertex_slice.buffer.valid()) {
            GPUBuffer src_buf;
            src_buf.handle = job.source_geometry.vertex_slice.buffer;
            cmd.copy_buffer_to_buffer(
                src_buf,
                job.source_geometry.vertex_slice.offset,
                it->second.vertex_buffer,
                0,
                job.source_geometry.vertex_slice.size);
            cmd.resource_barrier(state_transition(
                it->second.vertex_buffer.handle,
                copy_dst_buffer_state(),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
        }
    }

    for (const auto& job : jobs) {
        if (job.bone_matrices.empty() || job.source_geometry.vertex_count == 0) continue;
        if (!job.source_geometry.stream_offsets.has_skinning()) continue;

        auto it = entries.find(job.entity_id);
        if (it == entries.end() || !it->second.vertex_buffer.valid()) continue;

        const bool                   use_dqs  = (job.mode == SkinningMode::DQS);
        const ComputePipelineBundle& pipeline = use_dqs ? pipeline_dqs : pipeline_lbs;
        if (!pipeline.valid() || pipeline.layout.bind_group_layouts.empty()) continue;

        GPUBufferSlice bone_slice{};
        if (use_dqs) {
            Vector<DualQuatGPU> dqs;
            dqs.reserve(job.bone_matrices.size());
            for (const auto& m : job.bone_matrices) {
                dqs.push_back(matrix_to_dual_quat(m));
            }
            bone_slice = arena.create_uniform(dqs.data(), dqs.size() * sizeof(DualQuatGPU), 256, device);
        } else {
            bone_slice = arena.create_uniform(job.bone_matrices.data(), job.bone_matrices.size() * sizeof(Matrix4x4), 256, device);
        }
        if (!bone_slice.valid()) continue;

        const auto& src_off = job.source_geometry.stream_offsets;
        const auto& dst_off = job.deformed_geometry.stream_offsets;

        Array<GPUBindGroupEntry, 3> bg_entries{};
        bg_entries[0].type          = GPUResourceType::BUFFER;
        bg_entries[0].binding       = 0;
        bg_entries[0].buffer.buffer = job.source_geometry.vertex_slice.buffer;
        bg_entries[0].buffer.offset = job.source_geometry.vertex_slice.offset;
        bg_entries[0].buffer.size   = job.source_geometry.vertex_slice.size;

        bg_entries[1].type    = GPUResourceType::BUFFER;
        bg_entries[1].binding = 1;
        bg_entries[1].buffer  = bone_slice;

        bg_entries[2].type          = GPUResourceType::BUFFER;
        bg_entries[2].binding       = 2;
        bg_entries[2].buffer.buffer = it->second.vertex_buffer.handle;
        bg_entries[2].buffer.offset = 0;
        bg_entries[2].buffer.size   = it->second.vertex_size;

        GPUBindGroupDescriptor bg_desc{};
        bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
        bg_desc.entries = bg_entries;
        GPUBindGroup bg = arena.allocate(bg_desc, device);

        SkinningPushParams push{};
        push.vertex_count        = job.source_geometry.vertex_count;
        push.src_pos_offset      = src_off.position;
        push.src_norm_offset     = src_off.normal;
        push.src_tangent_offset  = src_off.tangent;
        push.src_joints0_offset  = src_off.joints0;
        push.src_weights0_offset = src_off.weights0;
        push.src_joints1_offset  = src_off.joints1;
        push.src_weights1_offset = src_off.weights1;
        push.dst_pos_offset      = dst_off.position;
        push.dst_norm_offset     = dst_off.normal;
        push.dst_tangent_offset  = dst_off.tangent;
        push.tangent_components  = job.tangent_components;
        push.bone_count          = static_cast<uint>(job.bone_matrices.size());

        cmd.set_pipeline(pipeline);
        cmd.set_bind_group(0, bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups((job.source_geometry.vertex_count + 63u) / 64u, 1, 1);

        cmd.resource_barrier(state_transition(
            it->second.vertex_buffer.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            vertex_buffer_state(GPUBarrierSync::ALL_SHADING)));
    }
}

void SkinningPass::prune_unused(const HashSet<uint>& active_entities)
{
    for (auto it = entries.begin(); it != entries.end();) {
        if (!active_entities.contains(it->first)) {
            if (it->second.vertex_buffer.valid()) {
                if (retire) {
                    retire->retire(it->second.vertex_buffer);
                } else {
                    it->second.vertex_buffer.destroy();
                }
            }
            entries.erase(it++);
        } else {
            ++it;
        }
    }
}
