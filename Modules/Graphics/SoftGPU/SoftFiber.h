#pragma once

#ifndef LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTFIBER_H
#define LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTFIBER_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/HostShaderFormat.h>

#include "SoftShaderExecution.h"

namespace lyra::softgpu
{
    auto get_softgpu_runtime() -> const LyraSoftRuntime*;

    void execute_workgroup(
        SlangComputeThreadCallable thread_fn,
        const uint                 group_id[3],
        const uint                 tg_size[3],
        void*                      uniform_state,
        bool                       has_barrier);
} // namespace lyra::softgpu

#endif // LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTFIBER_H
