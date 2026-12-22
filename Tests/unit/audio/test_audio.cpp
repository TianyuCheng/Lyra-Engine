#include <doctest/doctest.h>
#include <Lyra/Audio/AudioAPI.h>
#include <Lyra/Audio/AudioDescs.h>
#include <Lyra/Audio/AudioEnums.h>
#include <Lyra/Audio/AudioTypes.h>

using namespace lyra;

TEST_CASE("Audio Subsystem - Mock Backend Lifecycle and Playback")
{
    // 1. Subsystem initialization
    auto init_ok = Audio::init(AudioBackend::Mock);
    CHECK(init_ok.has_value());
    CHECK(Audio::api() != nullptr);
    CHECK(Audio::get_active_backend() == AudioBackend::Mock);

    // 2. Master volume control
    Audio::set_master_volume(0.75f);
    CHECK(Audio::get_master_volume() == doctest::Approx(0.75f));

    // 3. Audio Bus creation and properties
    AudioBusDescriptor bus_desc{};
    bus_desc.name   = "SFX_Bus";
    bus_desc.volume = 0.8f;
    bus_desc.muted  = false;
    auto sfx_bus    = Audio::create_bus(bus_desc);
    CHECK(sfx_bus.valid());
    CHECK(sfx_bus.get_volume() == doctest::Approx(0.8f));
    CHECK(!sfx_bus.is_muted());

    sfx_bus.set_muted(true);
    CHECK(sfx_bus.is_muted());

    // 4. Clip creation
    AudioClipDescriptor clip_desc{};
    clip_desc.source_format = "wav";
    auto clip               = Audio::create_clip(clip_desc);
    CHECK(clip.valid());
    CHECK(clip.get_duration() == doctest::Approx(5.0f));

    // 5. Sound creation and playback state
    SoundDescriptor sound_desc{};
    sound_desc.clip        = clip.handle;
    sound_desc.bus         = sfx_bus.handle;
    sound_desc.volume      = 1.0f;
    sound_desc.pitch       = 1.0f;
    sound_desc.looping     = false;
    sound_desc.spatialized = true;
    sound_desc.position    = Vector3(10.0f, 0.0f, 5.0f);

    auto sound = Audio::create_sound(sound_desc);
    CHECK(sound.valid());
    CHECK(sound.get_state() == AudioPlayState::Stopped);
    CHECK(sound.get_cursor() == doctest::Approx(0.0f));

    sound.play();
    CHECK(sound.get_state() == AudioPlayState::Playing);

    // 6. Update simulation tick
    Audio::update(1.5f);
    CHECK(sound.get_cursor() == doctest::Approx(1.5f));
    CHECK(sound.get_state() == AudioPlayState::Playing);

    sound.pause();
    CHECK(sound.get_state() == AudioPlayState::Paused);

    Audio::update(1.0f);
    CHECK(sound.get_cursor() == doctest::Approx(1.5f)); // paused cursor does not advance

    sound.seek(3.0f);
    CHECK(sound.get_cursor() == doctest::Approx(3.0f));

    sound.stop();
    CHECK(sound.get_state() == AudioPlayState::Stopped);
    CHECK(sound.get_cursor() == doctest::Approx(0.0f));

    // 7. 3D Listener state
    AudioListenerDescriptor listener{};
    listener.position = Vector3(0.0f, 1.7f, 0.0f);
    listener.forward  = Vector3(0.0f, 0.0f, -1.0f);
    listener.up       = Vector3(0.0f, 1.0f, 0.0f);
    listener.gain     = 1.0f;
    Audio::set_listener(0, listener);

    // 8. One-shot playback convenience
    Audio::play_one_shot(clip.handle, Vector3(5.0f, 0.0f, 0.0f), 0.9f);

    // 9. Resource cleanup and shutdown
    sound.destroy();
    CHECK(!sound.valid());

    clip.destroy();
    CHECK(!clip.valid());

    sfx_bus.destroy();
    CHECK(!sfx_bus.valid());

    Audio::shutdown();
    CHECK(Audio::api() == nullptr);
}

TEST_CASE("Audio Subsystem - Miniaudio Backend Lifecycle")
{
    auto init_ok = Audio::init(AudioBackend::Miniaudio);
    if (!init_ok) {
        MESSAGE("Miniaudio backend init skipped (no audio device available)");
        return;
    }

    CHECK(Audio::api() != nullptr);
    CHECK(Audio::get_active_backend() == AudioBackend::Miniaudio);

    Audio::set_master_volume(0.6f);
    CHECK(Audio::get_master_volume() == doctest::Approx(0.6f));

    AudioBusDescriptor bus_desc{};
    bus_desc.name   = "MusicBus";
    bus_desc.volume = 0.5f;
    bus_desc.muted  = false;
    auto music_bus  = Audio::create_bus(bus_desc);
    CHECK(music_bus.valid());
    CHECK(music_bus.get_volume() == doctest::Approx(0.5f));
    CHECK(!music_bus.is_muted());

    music_bus.set_muted(true);
    CHECK(music_bus.is_muted());

    AudioListenerDescriptor listener{};
    listener.position = Vector3(0.0f, 1.0f, 0.0f);
    listener.forward  = Vector3(0.0f, 0.0f, -1.0f);
    listener.up       = Vector3(0.0f, 1.0f, 0.0f);
    listener.gain     = 1.0f;
    Audio::set_listener(0, listener);

    Audio::update(0.016f);

    music_bus.destroy();
    CHECK(!music_bus.valid());

    Audio::shutdown();
    CHECK(Audio::api() == nullptr);
}

static Vector<uint8_t> make_test_wav(uint32_t sample_rate = 44100, uint32_t num_samples = 4410)
{
    const uint16_t channels        = 1;
    const uint16_t bits_per_sample = 16;
    const uint32_t data_size       = num_samples * channels * (bits_per_sample / 8);
    const uint32_t byte_rate       = sample_rate * channels * (bits_per_sample / 8);
    const uint16_t block_align     = channels * (bits_per_sample / 8);
    const uint32_t riff_size       = 36 + data_size;

    Vector<uint8_t> wav;
    wav.reserve(44 + data_size);
    auto append_bytes = [&](const void* src, usize n) {
        auto p = reinterpret_cast<const uint8_t*>(src);
        wav.insert(wav.end(), p, p + n);
    };
    auto append_u32 = [&](uint32_t v) { append_bytes(&v, 4); };
    auto append_u16 = [&](uint16_t v) { append_bytes(&v, 2); };

    append_bytes("RIFF", 4);
    append_u32(riff_size);
    append_bytes("WAVE", 4);
    append_bytes("fmt ", 4);
    append_u32(16);
    append_u16(1); // PCM
    append_u16(channels);
    append_u32(sample_rate);
    append_u32(byte_rate);
    append_u16(block_align);
    append_u16(bits_per_sample);
    append_bytes("data", 4);
    append_u32(data_size);
    wav.resize(44 + data_size, 0);
    return wav;
}

TEST_CASE("Audio Subsystem - Miniaudio clip deletion keeps active sound PCM alive")
{
    auto init_ok = Audio::init(AudioBackend::Miniaudio);
    if (!init_ok) {
        MESSAGE("Miniaudio backend init skipped (no audio device available)");
        return;
    }

    auto                wav = make_test_wav();
    AudioClipDescriptor clip_desc{};
    clip_desc.source_format    = "wav";
    clip_desc.stream_from_disk = false;
    clip_desc.data             = View<uint8_t>(wav.data(), wav.size());

    auto clip = Audio::create_clip(clip_desc);
    REQUIRE(clip.valid());

    SoundDescriptor sound_desc{};
    sound_desc.clip    = clip.handle;
    sound_desc.looping = true;
    auto sound         = Audio::create_sound(sound_desc);
    REQUIRE(sound.valid());

    sound.play();
    // Release clip handle while the looping sound is still playing.
    clip.destroy();
    CHECK(!clip.valid());

    for (int i = 0; i < 5; ++i) {
        Audio::update(0.016f);
    }

    sound.stop();
    sound.destroy();
    Audio::shutdown();
}
