#pragma once

#ifndef LYRA_ENGINE_RENDERING_FRAME_UNIFORMS_H
#define LYRA_ENGINE_RENDERING_FRAME_UNIFORMS_H

#include <cmath>
#include <algorithm>

#include <Lyra/Utilities/Time.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/FrameArena.h>

namespace lyra
{
    /**
     * @brief Canonical per-frame timing and global state uniform payload (48 bytes, 16-byte aligned).
     * @note Memory layout directly mirrors struct `FrameUniforms` in `sys://Shaders/Common/Frame.slang`.
     *       Any layout modification must be kept strictly in sync across both C++ and Slang definitions.
     */
    struct alignas(16) FrameUniformsData
    {
        float time                = 0.0f; ///< Total elapsed scaled time since application start (seconds).
        float prev_time           = 0.0f; ///< Previous frame total elapsed time (seconds).
        float delta_time          = 0.0f; ///< Elapsed scaled time since last frame (seconds).
        float inv_delta_time      = 0.0f; ///< Reciprocal delta time (0.0f when paused or dt <= 0).

        float sin_time            = 0.0f; ///< sin(time).
        float cos_time            = 1.0f; ///< cos(time).
        float time_scale          = 1.0f; ///< Active frame time scale.
        float interpolation_alpha = 0.0f; ///< Fixed-step simulation interpolation alpha.

        uint  frame_index         = 0u;   ///< Monotonically increasing frame counter.
        uint  paused              = 0u;   ///< 1 if simulation is paused, 0 otherwise.
        uint  pad0                = 0u;
        uint  pad1                = 0u;

        static FrameUniformsData from_time(const FrameTimeContext& t)
        {
            FrameUniformsData u{};
            u.time                = t.total_time;
            u.delta_time          = t.paused ? 0.0f : t.delta_time;
            u.prev_time           = std::max(u.time - u.delta_time, 0.0f);
            u.inv_delta_time      = (u.delta_time > 1e-6f) ? (1.0f / u.delta_time) : 0.0f;
            u.sin_time            = std::sin(u.time);
            u.cos_time            = std::cos(u.time);
            u.time_scale          = t.time_scale;
            u.interpolation_alpha = t.interpolation_alpha;
            u.frame_index         = static_cast<uint>(t.frame_index);
            u.paused              = t.paused ? 1u : 0u;
            return u;
        }
    };

    static_assert(sizeof(FrameUniformsData) == 48, "FrameUniformsData must be 48 bytes matching Common/Frame.slang");
    static_assert(alignof(FrameUniformsData) == 16, "FrameUniformsData must be 16-byte aligned");

    /**
     * @brief Manages per-frame global uniform staging for a frame, shared across all render passes.
     *        Sibling to ViewUniforms and SceneLighting.
     */
    struct FrameUniforms
    {
        GPUBufferSlice    slice{};
        FrameUniformsData data{};

        /// Stages per-frame uniforms from a FrameTimeContext into the frame arena.
        void init(const FrameTimeContext& time, FrameArena& arena, GPUDevice device = {})
        {
            init(FrameUniformsData::from_time(time), arena, device);
        }

        /// Stages raw FrameUniformsData into the frame arena.
        void init(const FrameUniformsData& uniforms, FrameArena& arena, GPUDevice device = {})
        {
            data  = uniforms;
            slice = arena.create_uniform(data, 256, device);
        }

        void reset()
        {
            slice = {};
            data  = {};
        }

        bool valid() const
        {
            return slice.valid();
        }
    };
} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FRAME_UNIFORMS_H
