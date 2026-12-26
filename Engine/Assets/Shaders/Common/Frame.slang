module Frame;

/**
 * @brief Canonical per-frame timing and global state uniform buffer (48 bytes, 16-byte aligned).
 * @note Memory layout directly mirrors `FrameUniformsData` in `Lyra/Rendering/FrameUniforms.h`.
 *       Any layout modification must be kept strictly in sync across both C++ and Slang definitions.
 */
public struct FrameUniforms
{
    public float time;                // Total elapsed scaled time since application start (seconds)
    public float prev_time;           // Previous frame total elapsed time (seconds)
    public float delta_time;          // Elapsed scaled time since last frame (seconds)
    public float inv_delta_time;      // 1.0 / delta_time (0.0 when paused or dt == 0)

    public float sin_time;            // sin(time)
    public float cos_time;            // cos(time)
    public float time_scale;          // Active frame time scale
    public float interpolation_alpha; // Interpolation factor between fixed simulation steps

    public uint  frame_index;         // Monotonically increasing frame counter
    public uint  paused;              // 1 if paused, 0 otherwise
    public uint  pad0;
    public uint  pad1;
};
