#include <Lyra/Utilities/Macros.h>
#include <Lyra/Rendering/FrameGraph.h>

using namespace lyra;

struct BarrierDependency
{
    bool layout    = false; //!< Texture layout transition required.
    bool memory    = false; //!< Memory availability/visibility required (cache flush/invalidate).
    bool execution = false; //!< Pipeline stage ordering required.

    bool none() const { return !layout && !memory && !execution; }
};

template <typename State>
struct TransitionTarget
{
    State state{};
    bool  is_write = false;
};

template <typename State>
static BarrierDependency evaluate_dependency(
    const State& src_state,
    bool         src_written,
    const State& dst_state,
    bool         dst_written)
{
    BarrierDependency dep{};

    if constexpr (requires { src_state.layout; }) {
        dep.layout = (src_state.layout != dst_state.layout);
    }

    // Memory dependency is needed when prior writes must be made visible
    // or when a texture layout transition occurs.
    dep.memory = src_written || dep.layout;

    // Execution dependency is needed for layout transitions, memory hazards,
    // write-after-read hazards, or transitions from a NO_ACCESS state
    // (including undefined and aliased-undefined resources).
    bool from_no_access = (src_state.access == GPUBarrierAccess::NO_ACCESS) && (src_state != dst_state);
    dep.execution       = dep.layout || dep.memory || dst_written || from_no_access;

    return dep;
}

template <typename Barrier>
static void emit_barrier(FrameGraphContext* context, FrameGraphBarrierBatch* barriers, const Barrier& barrier)
{
    if (barriers) {
        barriers->add_barrier(barrier);
    } else if (context && context->cmdlist.handle.valid()) {
        context->cmdlist.resource_barrier(barrier);
    }
}

static Optional<TransitionTarget<TextureTransitionState>> resolve_texture_read(GPUTextureFormat format, FrameGraphReadOp op)
{
    switch (op) {
        case FrameGraphReadOp::NOP:
            return {};
        case FrameGraphReadOp::READ:
            return TransitionTarget<TextureTransitionState>{
                is_depth_stencil_format(format)
                    ? depth_stencil_read_texture_state()
                    : unordered_access_texture_state(GPUBarrierSync::ALL),
                false,
            };
        case FrameGraphReadOp::SAMPLE:
            return TransitionTarget<TextureTransitionState>{
                shader_resource_texture_state(GPUBarrierSync::ALL),
                false,
            };
        case FrameGraphReadOp::PRESENT:
            return TransitionTarget<TextureTransitionState>{
                present_src_texture_state(),
                false,
            };
    }
    return {};
}

static Optional<TransitionTarget<TextureTransitionState>> resolve_texture_write(GPUTextureFormat format, FrameGraphWriteOp op)
{
    switch (op) {
        case FrameGraphWriteOp::NOP:
            return {};
        case FrameGraphWriteOp::WRITE:
            return TransitionTarget<TextureTransitionState>{
                unordered_access_texture_state(GPUBarrierSync::ALL),
                true,
            };
        case FrameGraphWriteOp::RENDER:
            return TransitionTarget<TextureTransitionState>{
                is_depth_stencil_format(format)
                    ? depth_stencil_attachment_texture_state()
                    : color_attachment_texture_state(),
                true,
            };
    }
    return {};
}

static Optional<TransitionTarget<BufferTransitionState>> resolve_buffer_read(FrameGraphReadOp op)
{
    switch (op) {
        case FrameGraphReadOp::NOP:
        case FrameGraphReadOp::PRESENT:
            return {};
        case FrameGraphReadOp::READ:
            return TransitionTarget<BufferTransitionState>{
                unordered_access_buffer_state(GPUBarrierSync::ALL),
                false,
            };
        case FrameGraphReadOp::SAMPLE:
            return TransitionTarget<BufferTransitionState>{
                shader_resource_buffer_state(GPUBarrierSync::ALL),
                false,
            };
    }
    return {};
}

static Optional<TransitionTarget<BufferTransitionState>> resolve_buffer_write(FrameGraphWriteOp op)
{
    switch (op) {
        case FrameGraphWriteOp::NOP:
            return {};
        case FrameGraphWriteOp::WRITE:
        case FrameGraphWriteOp::RENDER:
            return TransitionTarget<BufferTransitionState>{
                unordered_access_buffer_state(GPUBarrierSync::ALL),
                true,
            };
    }
    return {};
}

template <typename Resource, typename State, typename MakeBarrier>
static void apply_transition(
    Resource&                      resource,
    FrameGraphContext*             context,
    FrameGraphPass*                pass,
    const TransitionTarget<State>& target,
    FrameGraphBarrierBatch*        barriers,
    MakeBarrier&&                  make_barrier)
{
    const auto dst_queue = pass ? pass->get_queue() : resource.queue;
    const auto dep       = evaluate_dependency(resource.state, resource.written, target.state, target.is_write);

    if (dep.none()) {
        resource.queue = dst_queue;
        return;
    }

    State src_barrier_state = resource.state;
    State dst_barrier_state = target.state;

    // Cross-queue execution is already synchronized by FrameGraphSyncPoint fences.
    if (resource.queue != dst_queue) {
        src_barrier_state.sync = GPUBarrierSync::NONE;
    }

    // Pure execution dependencies do not require cache flush/invalidation.
    if (!dep.memory) {
        src_barrier_state.access = GPUBarrierAccess::NO_ACCESS;
        dst_barrier_state.access = GPUBarrierAccess::NO_ACCESS;
    }

    emit_barrier(context, barriers, make_barrier(src_barrier_state, dst_barrier_state));

    resource.state   = target.state;
    resource.written = target.is_write;
    resource.queue   = dst_queue;
}

void FrameGraphTexture::pre_read(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphReadOp op, FrameGraphBarrierBatch* barriers)
{
    auto target = resolve_texture_read(format, op);
    if (!target.has_value()) {
        return;
    }

    apply_transition(*this, context, pass, *target, barriers, [&](const TextureTransitionState& src, const TextureTransitionState& dst) {
        return state_transition(texture, src, dst, 0, layers, 0, levels);
    });
}

void FrameGraphTexture::pre_write(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphWriteOp op, FrameGraphBarrierBatch* barriers)
{
    auto target = resolve_texture_write(format, op);
    if (!target.has_value()) {
        return;
    }

    apply_transition(*this, context, pass, *target, barriers, [&](const TextureTransitionState& src, const TextureTransitionState& dst) {
        return state_transition(texture, src, dst, 0, layers, 0, levels);
    });
}

void FrameGraphBuffer::pre_read(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphReadOp op, FrameGraphBarrierBatch* barriers)
{
    auto target = resolve_buffer_read(op);
    if (!target.has_value()) {
        return;
    }

    apply_transition(*this, context, pass, *target, barriers, [&](const BufferTransitionState& src, const BufferTransitionState& dst) {
        return state_transition(buffer, src, dst, 0, size);
    });
}

void FrameGraphBuffer::pre_write(FrameGraphContext* context, FrameGraphPass* pass, FrameGraphWriteOp op, FrameGraphBarrierBatch* barriers)
{
    auto target = resolve_buffer_write(op);
    if (!target.has_value()) {
        return;
    }

    apply_transition(*this, context, pass, *target, barriers, [&](const BufferTransitionState& src, const BufferTransitionState& dst) {
        return state_transition(buffer, src, dst, 0, size);
    });
}
