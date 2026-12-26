#pragma once

#ifndef LYRA_ENGINE_UTILITIES_TIME_H
#define LYRA_ENGINE_UTILITIES_TIME_H

#include <Lyra/Utilities/Stdint.h>

namespace lyra
{
    /**
     * @brief Unified per-frame timing context shared across runtime, simulation, and rendering.
     */
    struct FrameTimeContext
    {
        float delta_time          = 0.0f;  ///< Elapsed scaled time since the last frame (seconds).
        float total_time          = 0.0f;  ///< Total elapsed scaled time since application start (seconds).
        float time_scale          = 1.0f;  ///< Scale factor for delta time.
        float interpolation_alpha = 0.0f;  ///< Interpolation factor between fixed simulation steps.
        ulong frame_index         = 0;     ///< Monotonically increasing frame counter.
        bool  paused              = false; ///< If true, delta_time will be zero.
    };

} // namespace lyra

#endif // LYRA_ENGINE_UTILITIES_TIME_H
