# Audio System

The **Audio Subsystem** (`Lyra/Audio/`) provides a swappable plugin interface for audio playback, hierarchical bus mixing, and 3D spatialization.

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

## 2. High-Level C++ Wrappers (`Lyra/Audio/AudioTypes.h`)

High-level code interacts with the subsystem through typed wrapper structs:
- **`Audio`**: Global coordinator (`Audio::init(AudioBackend::Miniaudio)`, `Audio::update(dt)`, `Audio::set_master_volume()`, `Audio::create_bus()`, `Audio::create_clip()`, `Audio::create_sound()`, `Audio::set_listener()`, `Audio::play_one_shot()`, `Audio::shutdown()`).
- **`AudioBus`**, **`AudioClip`**, **`Sound`**: Typed handle wrappers exposing volume/mute controls, playback transport, and 3D position/velocity/direction updates.

---

## 3. ECS Integration

- **Components (`Lyra/Components/Audio.h`)**: Attaches audio source and listener state to scene entities so spatial audio positions and velocities track `TransformWorld` updates.

---

## 4. Practical Example: Mixing Buses & 3D Spatial Playback

```cpp
#include <Lyra/Audio/AudioTypes.h>
#include <Lyra/Audio/AudioDescs.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/Utilities/Logger.h>

using namespace lyra;

void audio_example(FileLoader& vfs)
{
    if (auto res = Audio::init(AudioBackend::Miniaudio); !res) {
        spdlog::error("Audio init failed: {}", res.error());
        return;
    }

    // 1. Create a mixing bus for sound effects
    AudioBus sfx_bus = Audio::create_bus(AudioBusDescriptor{
        .name   = "SFX",
        .volume = 0.8f,
    });

    // 2. Load clip bytes from VFS
    auto wav_bytes = vfs.read<ubyte>("app://Audio/engine_hum.wav");
    if (!wav_bytes) {
        spdlog::error("Failed to read audio clip: {}", wav_bytes.error());
        sfx_bus.destroy();
        Audio::shutdown();
        return;
    }

    AudioClip clip = Audio::create_clip(AudioClipDescriptor{
        .data          = *wav_bytes,
        .source_format = "wav",
    });

    // 3. Configure the 3D listener (typically synced to the active camera)
    Audio::set_listener(0, AudioListenerDescriptor{
        .position = Vector3(0.0f, 1.7f, 0.0f),
        .forward  = Vector3(0.0f, 0.0f, -1.0f),
        .up       = Vector3(0.0f, 1.0f, 0.0f),
    });

    // 4. Spawn and play a looping 3D sound on the SFX bus
    Sound engine_sfx = Audio::create_sound(SoundDescriptor{
        .clip         = clip,
        .bus          = sfx_bus,
        .volume       = 0.9f,
        .looping      = true,
        .spatialized  = true,
        .min_distance = 1.0f,
        .max_distance = 30.0f,
        .position     = Vector3(4.0f, 1.0f, -6.0f),
    });
    engine_sfx.play();

    // Update spatializer each frame (e.g. in AppEvent::UPDATE)
    Audio::update(1.0f / 60.0f);

    engine_sfx.stop();
    engine_sfx.destroy();
    clip.destroy();
    sfx_bus.destroy();
    Audio::shutdown();
}
```
