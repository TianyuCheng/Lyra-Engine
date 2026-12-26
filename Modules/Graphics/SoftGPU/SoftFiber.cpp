#include <algorithm>

#include <Lyra/Utilities/Collections.h>

#include "SoftFiber.h"
#include "SoftRaytracing.h"

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#define MINICORO_IMPL
#define MCO_DEFAULT_STORAGE_SIZE 64
#include <minicoro.h>

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

using namespace lyra;
using namespace lyra::softgpu;

static constexpr usize kWorkgroupLdsBytes = 65536;
static constexpr usize kFiberStackBytes   = 32768;

struct FiberTask
{
    SlangComputeThreadCallable thread_fn     = nullptr;
    ComputeThreadVaryingInput  varying       = {};
    void*                      uniform_state = nullptr;
};

struct SoftFiberWorkerState
{
    alignas(64) ubyte lds[kWorkgroupLdsBytes]{};
    Vector<ubyte>     slab;
    Vector<FiberTask> tasks;
    usize             slot_stride   = 0;
    usize             slot_capacity = 0;

    void ensure_capacity(usize count, usize coro_size)
    {
        usize aligned_stride = (coro_size + 63u) & ~usize(63u);
        if (count > slot_capacity || aligned_stride > slot_stride) {
            slot_stride   = std::max(slot_stride, aligned_stride);
            slot_capacity = std::max(slot_capacity, count);
            slab.resize(slot_capacity * slot_stride + 64u);
            tasks.resize(slot_capacity);
        }
    }

    mco_coro* slot(usize index)
    {
        auto raw     = reinterpret_cast<std::uintptr_t>(slab.data());
        auto aligned = (raw + 63u) & ~std::uintptr_t(63u);
        return reinterpret_cast<mco_coro*>(aligned + index * slot_stride);
    }
};

static thread_local SoftFiberWorkerState tls_worker_state;

static void softgpu_group_barrier()
{
    mco_coro* co = mco_running();
    if (co) {
        mco_yield(co);
    }
}

static void* softgpu_get_lds()
{
    return tls_worker_state.lds;
}

static void fiber_entry(mco_coro* co)
{
    auto task = static_cast<FiberTask*>(mco_get_user_data(co));
    task->thread_fn(&task->varying, nullptr, task->uniform_state);
}

const LyraSoftRuntime* lyra::softgpu::get_softgpu_runtime()
{
    static const LyraSoftRuntime runtime{
        softgpu_group_barrier,
        softgpu_get_lds,
        softgpu_trace_ray_inline,
    };
    return &runtime;
}

void lyra::softgpu::execute_workgroup(
    SlangComputeThreadCallable thread_fn,
    const uint                 group_id[3],
    const uint                 tg_size[3],
    void*                      uniform_state,
    bool                       has_barrier)
{
    if (!thread_fn) return;

    const uint  tx    = tg_size[0] > 0 ? tg_size[0] : 1u;
    const uint  ty    = tg_size[1] > 0 ? tg_size[1] : 1u;
    const uint  tz    = tg_size[2] > 0 ? tg_size[2] : 1u;
    const usize total = static_cast<usize>(tx) * static_cast<usize>(ty) * static_cast<usize>(tz);

    if (!has_barrier || total <= 1u) {
        ComputeThreadVaryingInput varying{};
        varying.group_id = {group_id[0], group_id[1], group_id[2]};
        for (uint lz = 0; lz < tz; ++lz) {
            varying.group_thread_id.z = lz;
            for (uint ly = 0; ly < ty; ++ly) {
                varying.group_thread_id.y = ly;
                for (uint lx = 0; lx < tx; ++lx) {
                    varying.group_thread_id.x = lx;
                    thread_fn(&varying, nullptr, uniform_state);
                }
            }
        }
        return;
    }

    auto&    ws    = tls_worker_state;
    mco_desc proto = mco_desc_init(fiber_entry, kFiberStackBytes);
    ws.ensure_capacity(total, proto.coro_size);

    usize idx = 0;
    for (uint lz = 0; lz < tz; ++lz) {
        for (uint ly = 0; ly < ty; ++ly) {
            for (uint lx = 0; lx < tx; ++lx) {
                auto& task                   = ws.tasks[idx];
                task.thread_fn               = thread_fn;
                task.varying.group_id        = {group_id[0], group_id[1], group_id[2]};
                task.varying.group_thread_id = {lx, ly, lz};
                task.uniform_state           = uniform_state;

                mco_desc desc  = proto;
                desc.user_data = &task;
                mco_init(ws.slot(idx), &desc);
                ++idx;
            }
        }
    }

    usize alive = total;
    while (alive > 0) {
        alive = 0;
        for (usize i = 0; i < total; ++i) {
            auto co = ws.slot(i);
            if (mco_status(co) == MCO_SUSPENDED) {
                mco_resume(co);
                if (mco_status(co) != MCO_DEAD) {
                    ++alive;
                }
            }
        }
    }

    for (usize i = 0; i < total; ++i) {
        mco_uninit(ws.slot(i));
    }
}
