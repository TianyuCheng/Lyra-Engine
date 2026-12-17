# Audio System

The **Audio Subsystem** (`Lyra/Audio/`) provides a swappable plugin interface for audio playback, bus mixing, and 3D spatialization.

---

## 1. Plugin Interface (`AudioAPI`)

`AudioAPI` (`Lyra/Audio/AudioAPI.h`) defines the subsystem contract implemented by backend modules under `Modules/Audio/`:

- **`Modules/Audio/Miniaudio`**: Cross-platform audio backend powered by miniaudio.
- **`Modules/Audio/Mock`**: Headless mock backend for CI and non-audio test environments.

### Core Capabilities
- **Device Lifecycle**: `create_device()`, `delete_device()`, `update(delta_time)`, and master volume (`set_master_volume()`, `get_master_volume()`).
- **Clip Management**: `create_clip()`, `delete_clip()`, `get_clip_duration()`.
- **Bus Mixing Hierarchy**: `create_bus()`, `delete_bus()`, per-bus volume (`set_bus_volume()`, `get_bus_volume()`), and muting (`set_bus_muted()`, `is_bus_muted()`).
- **Sound Instances & Playback**: `create_sound()`, `delete_sound()`, transport controls (`play()`, `pause()`, `stop()`, `seek()`, `get_cursor()`, `get_play_state()` returning `AudioPlayState`), and properties (`set_volume()`, `set_pitch()`, `set_looping()`).

---

## 2. ECS Integration

- **Components (`Lyra/Components/Audio.h`)**: Attaches audio source and listener state to scene entities so spatial audio positions and velocities track `TransformWorld` updates.
