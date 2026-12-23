#include <chrono>
#include <doctest/doctest.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Geometry.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/GeometryBufferPool.h>

using namespace lyra;

struct RHIUploadProbe
{
    RenderAPI* api                                                                                                = nullptr;
    void (*orig_wait_idle)()                                                                                      = nullptr;
    bool (*orig_submit)(GPUCommandEncoderHandle)                                                                  = nullptr;
    void (*orig_copy)(GPUCommandEncoderHandle, GPUBufferHandle, GPUSize64, GPUBufferHandle, GPUSize64, GPUSize64) = nullptr;

    static inline uint            wait_idle_calls = 0;
    static inline uint            submit_calls    = 0;
    static inline uint            copy_calls      = 0;
    static inline GPUSize64       copy_bytes      = 0;
    static inline RHIUploadProbe* active          = nullptr;

    static void hook_wait_idle()
    {
        ++wait_idle_calls;
        if (active && active->orig_wait_idle) active->orig_wait_idle();
    }

    static bool hook_submit(GPUCommandEncoderHandle cmd)
    {
        ++submit_calls;
        return (active && active->orig_submit) ? active->orig_submit(cmd) : true;
    }

    static void hook_copy(GPUCommandEncoderHandle cmd, GPUBufferHandle src, GPUSize64 src_off, GPUBufferHandle dst, GPUSize64 dst_off, GPUSize64 size)
    {
        ++copy_calls;
        copy_bytes += size;
        if (active && active->orig_copy) active->orig_copy(cmd, src, src_off, dst, dst_off, size);
    }

    RHIUploadProbe()
    {
        api             = RHI::api();
        wait_idle_calls = 0;
        submit_calls    = 0;
        copy_calls      = 0;
        copy_bytes      = 0;
        active          = this;
        if (api) {
            orig_wait_idle                 = api->wait_idle;
            orig_submit                    = api->submit_command_buffer;
            orig_copy                      = api->cmd_copy_buffer_to_buffer;
            api->wait_idle                 = &hook_wait_idle;
            api->submit_command_buffer     = &hook_submit;
            api->cmd_copy_buffer_to_buffer = &hook_copy;
        }
    }

    ~RHIUploadProbe()
    {
        if (api) {
            api->wait_idle                 = orig_wait_idle;
            api->submit_command_buffer     = orig_submit;
            api->cmd_copy_buffer_to_buffer = orig_copy;
        }
        active = nullptr;
    }
};

struct MapFailProbe
{
    RenderAPI* api                                               = nullptr;
    void (*orig_get_mapped)(GPUBufferHandle, MappedBufferRange&) = nullptr;
    bool (*orig_submit)(GPUCommandEncoderHandle)                 = nullptr;

    static inline bool          fail_next_map = false;
    static inline uint          submit_calls  = 0;
    static inline MapFailProbe* active        = nullptr;

    static void hook_get_mapped(GPUBufferHandle buf, MappedBufferRange& range)
    {
        if (fail_next_map) {
            fail_next_map = false;
            range.data    = nullptr;
            range.size    = 0;
            return;
        }
        if (active && active->orig_get_mapped) {
            active->orig_get_mapped(buf, range);
        }
    }

    static bool hook_submit(GPUCommandEncoderHandle cmd)
    {
        ++submit_calls;
        return (active && active->orig_submit) ? active->orig_submit(cmd) : true;
    }

    MapFailProbe()
    {
        api           = RHI::api();
        fail_next_map = true;
        submit_calls  = 0;
        active        = this;
        if (api) {
            orig_get_mapped            = api->get_mapped_range;
            orig_submit                = api->submit_command_buffer;
            api->get_mapped_range      = &hook_get_mapped;
            api->submit_command_buffer = &hook_submit;
        }
    }

    ~MapFailProbe()
    {
        if (api) {
            api->get_mapped_range      = orig_get_mapped;
            api->submit_command_buffer = orig_submit;
        }
        active = nullptr;
    }
};

TEST_CASE("rendering::geometry_types" * doctest::description("Geometry types, bitflags, and slices"))
{
    SUBCASE("GeometryForms bitflags")
    {
        GeometryForms flags = GeometryForm::INDEXED;
        CHECK(flags.contains(GeometryForm::INDEXED));
        CHECK(!flags.contains(GeometryForm::MESHLET));
        CHECK(!flags.contains(GeometryForm::RAY_TRACING));

        flags.set(GeometryForm::MESHLET);
        CHECK(flags.contains(GeometryForm::INDEXED));
        CHECK(flags.contains(GeometryForm::MESHLET));

        auto combined = GeometryForm::INDEXED | GeometryForm::RAY_TRACING;
        CHECK(combined.contains(GeometryForm::INDEXED));
        CHECK(combined.contains(GeometryForm::RAY_TRACING));
        CHECK(!combined.contains(GeometryForm::MESHLET));
    }

    SUBCASE("BufferSlice validity")
    {
        BufferSlice empty_slice;
        CHECK(!empty_slice.valid());

        BufferSlice slice;
        slice.offset = 64;
        slice.size   = 128;
        // buffer handle is invalid initially, so slice.valid() should be false
        CHECK(!slice.valid());
    }
}

TEST_CASE("rendering::geometry_buffer_pool" * doctest::description("Megabuffer slab sub-allocation and free list"))
{
    ResourceRetire retire;
    retire.init(3);

    const GPUSize64    slab_size = 1024; // 1 KB test slab
    GeometryBufferPool pool(retire, slab_size);

    SUBCASE("sub-allocation alignment and sizes")
    {
        auto slice1 = pool.allocate(128, 16);
        CHECK(slice1.size == 128);
        CHECK(slice1.offset % 16 == 0);
        CHECK(pool.get_used_bytes() == 128);

        auto slice2 = pool.allocate(64, 64);
        CHECK(slice2.size == 64);
        CHECK(slice2.offset % 64 == 0);
        CHECK(slice2.offset >= slice1.offset + slice1.size);
        CHECK(pool.get_used_bytes() == 128 + 64);

        // free and re-allocate
        pool.free(slice1);
        CHECK(pool.get_used_bytes() == 64);

        auto slice3 = pool.allocate(128, 16);
        CHECK(slice3.size == 128);
        CHECK(pool.get_used_bytes() == 128 + 64);

        pool.free(slice2);
        pool.free(slice3);
        CHECK(pool.get_used_bytes() == 0);
    }

    SUBCASE("dedicated oversized allocation")
    {
        // larger than slab_size
        auto large_slice = pool.allocate(2048, 16);
        CHECK(large_slice.size == 2048);
        CHECK(pool.get_used_bytes() == 2048);
        CHECK(pool.get_total_allocated() >= 2048);

        pool.free(large_slice);
        CHECK(pool.get_used_bytes() == 0);
    }

    SUBCASE("clear resets everything")
    {
        pool.allocate(256, 16);
        pool.allocate(512, 16);
        CHECK(pool.get_used_bytes() == 768);

        pool.clear();
        CHECK(pool.get_used_bytes() == 0);
        CHECK(pool.get_total_allocated() == 0);
        CHECK(pool.get_slab_count() == 0);
    }
}

TEST_CASE("rendering::geometry_cache" * doctest::description("GeometryCache residency, two-tier LRU, and budgeting"))
{
    ResourceRetire retire;
    retire.init(3);

    GeometryCache cache(retire, 4096);

    // create mock mesh asset
    MeshAsset mock_asset;
    mock_asset.min_bounds = Vector3(-1.0f);
    mock_asset.max_bounds = Vector3(1.0f);

    MeshLOD         lod0;
    IndexedTopology indexed;
    indexed.index_format = GPUIndexFormat::UINT32;
    indexed.index_data.resize(36 * sizeof(uint)); // 36 indices
    lod0.topology = std::move(indexed);

    MeshAttribute pos_attr;
    pos_attr.semantics     = MeshSemantics::POSITION;
    pos_attr.format        = GPUVertexFormat::FLOAT32x3;
    pos_attr.element_count = 24;
    pos_attr.data.resize(24 * 3 * sizeof(float));
    lod0.attributes.push_back(std::move(pos_attr));

    MeshSurface surface;
    surface.slice.index_count  = 36;
    surface.slice.vertex_count = 24;
    surface.meshlet_count      = 4; // 4 meshlets
    lod0.surfaces.push_back(surface);

    mock_asset.lods.push_back(std::move(lod0));

    MeshAssetHandle handle1{random_guid()};
    MeshAssetHandle handle2{random_guid()};

    SUBCASE("acquire and reference counting")
    {
        auto entry1 = cache.acquire(handle1, mock_asset, GeometryForm::INDEXED);
        REQUIRE(entry1 != nullptr);
        CHECK(entry1->ref_count == 1);
        CHECK(cache.active_count() == 1);
        CHECK(cache.standby_count() == 0);
        CHECK(cache.total_references() == 1);
        CHECK(cache.contains(handle1));

        // acquire again -> increments ref count
        auto entry2 = cache.acquire(handle1, mock_asset, GeometryForm::INDEXED);
        CHECK(entry2 == entry1);
        CHECK(entry1->ref_count == 2);
        CHECK(cache.total_references() == 2);

        // release once
        cache.release(handle1);
        CHECK(entry1->ref_count == 1);
        CHECK(cache.active_count() == 1);
        CHECK(cache.standby_count() == 0);

        // release again -> drops to 0, moves to standby cache
        cache.release(handle1);
        CHECK(cache.active_count() == 0);
        CHECK(cache.standby_count() == 1);
        CHECK(cache.contains(handle1)); // still resident in standby!

        // re-acquire -> hits standby cache, restored without re-allocation!
        auto entry_restored = cache.acquire(handle1, mock_asset, GeometryForm::INDEXED);
        REQUIRE(entry_restored != nullptr);
        CHECK(entry_restored->ref_count == 1);
        CHECK(cache.active_count() == 1);
        CHECK(cache.standby_count() == 0);

        cache.release(handle1);
    }

    SUBCASE("on-demand presentation acquisition")
    {
        auto entry = cache.acquire(handle1, mock_asset, GeometryForm::INDEXED);
        REQUIRE(entry != nullptr);
        CHECK(entry->lods[0].indexed.has_value());
        CHECK(!entry->lods[0].meshlet.has_value());

        // verify structured attribute stream offsets (unrepresented attributes omitted without dummy data)
        const auto& geom = *entry->lods[0].indexed;
        CHECK(geom.stream_offsets.has_position());
        CHECK(geom.stream_offsets.position == 0);
        CHECK(!geom.stream_offsets.has_normal());
        CHECK(geom.stream_offsets.normal == VertexStreamOffsets::OMITTED);
        CHECK(!geom.stream_offsets.has_texcoord0());
        CHECK(geom.stream_offsets.texcoord0 == VertexStreamOffsets::OMITTED);
        CHECK(geom.stream_offsets.bone_influences() == 0);
        CHECK(!geom.stream_offsets.has_skinning());
        CHECK(!geom.stream_offsets.has_extended_skinning());
        CHECK(geom.position_slice.valid());
        CHECK(geom.position_slice.size == 24 * 3 * sizeof(float));
        CHECK(geom.vertex_slice.size == 24 * 3 * sizeof(float)); // only 288 bytes allocated, not 768 bytes!

        // acquire meshlet presentation on demand
        bool meshlet_ok = cache.acquire_meshlet(handle1, mock_asset);
        CHECK(meshlet_ok);
        CHECK(entry->lods[0].meshlet.has_value());
        CHECK(entry->lods[0].meshlet->meshlet_count == 4);

        // acquire ray tracing presentation on demand
        bool rt_ok = cache.acquire_ray_tracing(handle1, mock_asset);
        CHECK_EQ(rt_ok, RHI::get_current_device().features.acceleration_structure);
        CHECK_EQ(entry->loaded_forms.contains(GeometryForm::RAY_TRACING), rt_ok);
        CHECK_EQ(entry->lods[0].ray_tracing.has_value(), rt_ok);

        cache.release(handle1);
    }

    SUBCASE("standby TTL frame eviction")
    {
        cache.set_standby_ttl_frames(10);

        cache.acquire(handle1, mock_asset);
        cache.release(handle1);
        CHECK(cache.standby_count() == 1);

        // tick at frame 5 (within 10 frame TTL)
        cache.tick(5);
        CHECK(cache.standby_count() == 1);

        // tick at frame 15 (exceeds 10 frame TTL)
        cache.tick(15);
        CHECK(cache.standby_count() == 0);
    }

    SUBCASE("VRAM budget eviction")
    {
        // set tiny VRAM budget
        cache.set_vram_budget(1);
        cache.set_standby_ttl_frames(1000); // disable TTL eviction for this test

        cache.acquire(handle1, mock_asset);
        cache.release(handle1);
        CHECK(cache.standby_count() == 1);

        // tick under budget pressure should evict standby mesh
        cache.tick(1);
        CHECK(cache.standby_count() == 0);
    }

    SUBCASE("batched upload of 100 uncached meshes")
    {
        RHIUploadProbe probe;
        cache.reset_upload_stats();

        constexpr usize         mesh_count = 100;
        Vector<MeshAssetHandle> handles;
        handles.reserve(mesh_count);
        for (usize i = 0; i < mesh_count; ++i) {
            handles.push_back(MeshAssetHandle{random_guid()});
        }

        const auto t0 = std::chrono::steady_clock::now();
        cache.begin_upload_batch();
        for (usize i = 0; i < mesh_count; ++i) {
            auto entry = cache.acquire(handles[i], mock_asset, GeometryForm::INDEXED);
            REQUIRE(entry != nullptr);
            CHECK(cache.has_pending_uploads());
        }
        const bool batch_ok = cache.end_upload_batch();
        const auto t1       = std::chrono::steady_clock::now();

        const double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const auto&  stats      = cache.get_upload_stats();

        CHECK(batch_ok);
        CHECK(!cache.has_pending_uploads());
        CHECK(RHIUploadProbe::wait_idle_calls == 0);
        CHECK(stats.device_waits == 0);

        if (RHI::api()) {
            const GPUSize64 expected_per_mesh = (24 * 3 * sizeof(float)) + (36 * sizeof(uint));
            const GPUSize64 expected_bytes    = expected_per_mesh * mesh_count;
            CHECK(RHIUploadProbe::submit_calls == 1);
            CHECK(RHIUploadProbe::copy_calls == mesh_count * 2);
            CHECK(RHIUploadProbe::copy_bytes == expected_bytes);
            CHECK(stats.submissions == 1);
            CHECK(stats.staging_allocs == 1);
            CHECK(stats.retired_buffers == 1);
            CHECK(stats.uploaded_bytes == expected_bytes);
            CHECK(stats.forms_published == mesh_count);
            CHECK(!retire.empty()); // staging is deferred until completion ticks
        }

        for (usize i = 0; i < mesh_count; ++i) {
            const auto entry = cache.get(handles[i]);
            REQUIRE(entry != nullptr);
            CHECK(entry->loaded_forms.contains(GeometryForm::INDEXED));
            CHECK(entry->lods[0].indexed.has_value());
        }

        MESSAGE("100 uncached meshes batch: waits=", RHIUploadProbe::wait_idle_calls,
            " submits=", RHIUploadProbe::submit_calls,
            " staging_allocs=", stats.staging_allocs,
            " bytes=", RHIUploadProbe::copy_bytes,
            " elapsed_ms=", elapsed_ms);

        // retire staging after frames_in_flight ticks
        for (uint f = 0; f < 3; ++f) {
            retire.tick();
        }
        CHECK(retire.get_queue<GPUBuffer>().empty());
    }

    SUBCASE("failed staging map rolls back and requires retry")
    {
        if (RHI::api()) {
            MapFailProbe probe;
            cache.reset_upload_stats();

            // First attempt: injected mapping failure must not submit a copy or publish the form.
            cache.begin_upload_batch();
            auto entry = cache.acquire(handle1, mock_asset, GeometryForm::INDEXED);
            REQUIRE(entry != nullptr);
            const bool first_ok = cache.end_upload_batch();

            CHECK(!first_ok);
            CHECK(MapFailProbe::submit_calls == 0);
            CHECK(cache.get_upload_stats().failed_maps == 1);
            CHECK(cache.get_upload_stats().forms_failed == 1);
            CHECK(!entry->loaded_forms.contains(GeometryForm::INDEXED));
            CHECK(!entry->lods[0].indexed.has_value());
            CHECK(cache.get_vram_used() == 0);

            // Second attempt (retry): mapping succeeds and publishes the form.
            cache.begin_upload_batch();
            auto retried = cache.acquire(handle1, mock_asset, GeometryForm::INDEXED);
            REQUIRE(retried == entry);
            const bool retry_ok = cache.end_upload_batch();

            CHECK(retry_ok);
            CHECK(MapFailProbe::submit_calls == 1);
            CHECK(retried->loaded_forms.contains(GeometryForm::INDEXED));
            CHECK(retried->lods[0].indexed.has_value());
            CHECK(cache.get_vram_used() > 0);
            CHECK(cache.get_upload_stats().device_waits == 0);

            cache.release(handle1);
        }
    }
}
