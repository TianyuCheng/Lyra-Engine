#include <chrono>
#include <thread>
#include <fstream>

#include "helper.h"
#include <Lyra/Assets/AMSPreview.h>
#include <Lyra/Assets/AMSRegistry.h>
#include <Lyra/JobSystem/JobSystem.h>

using namespace lyra;

struct DummyAsset
{
    static constexpr CString     name = "DummyAsset";
    static constexpr AssetTypeID type = 9999;

    static AssetLoaderAPI loader();
    static AssetCookerAPI cooker();

    int value = 0;
};

static void* dummy_load(FileLoader* loader, FSPath path)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // simulate slow load
    auto asset   = new DummyAsset();
    auto content = loader->read<char>(path);
    if (content && !content->empty()) {
        asset->value = 100;
    } else {
        asset->value = 42;
    }
    return asset;
}

static void dummy_unload(void* data)
{
    delete static_cast<DummyAsset*>(data);
}

static uint dummy_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".dummy";
    }
    return 1;
}

static bool dummy_process(JSON& metadata, OSPath source_path, OSPath)
{
    metadata["path"]  = Path(source_path).string();
    metadata["value"] = 100;
    return true;
}

AssetLoaderAPI DummyAsset::loader()
{
    return {
        nullptr,
        dummy_load,
        dummy_unload,
        dummy_extensions};
}

AssetCookerAPI DummyAsset::cooker()
{
    return {
        nullptr,
        dummy_process,
        dummy_extensions};
}

TEST_CASE("ams::asset_server")
{
    struct ScopedJobSystem
    {
        ScopedJobSystem() { JobScheduler::init(); }
        ~ScopedJobSystem() { JobScheduler::shutdown(); }
    } job_system_scope;

    // setup temporary directory for tests
    auto temp_dir = fs::temp_directory_path() / "lyra_ams_test";
    fs::create_directories(temp_dir);

    auto registry      = temp_dir / "Assets.toml";
    auto asset_path    = temp_dir / "test.dummy";
    auto metadata_path = temp_dir / "test.dummy.import";

    // create dummy asset and metadata
    {
        std::ofstream f(asset_path);
        f << "dummy data";
        f.close();
    }
    {
        JSON metadata;
        metadata["guid"]  = 123456789;
        metadata["value"] = 100;
        std::ofstream f(metadata_path);
        f << metadata.dump();
        f.close();
    }

    // initialize fileloader
    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.string().c_str(), 0);

    // initialize assetserver
    AMSDescriptor desc   = {};
    desc.registry        = registry.c_str();
    desc.loader          = &loader;
    desc.app.assets_path = temp_dir.c_str();

    AssetServer ams(desc);
    ams.register_asset<DummyAsset>();

    SUBCASE("Import Asset")
    {
        auto source_dir = temp_dir / "Source";
        auto caches_dir = temp_dir / "Caches";
        fs::create_directories(source_dir);
        fs::create_directories(caches_dir);

        // reconfigure ams for importing
        AMSDescriptor import_desc   = desc;
        import_desc.app.assets_path = source_dir.c_str();
        import_desc.app.caches_path = caches_dir.c_str();

        AssetServer import_ams(import_desc);
        import_ams.register_asset<DummyAsset>();
        import_ams.register_asset<DummyAsset, DummyAsset>(); // register as cooker too

        auto raw_path = source_dir / "new_test.dummy";
        {
            std::ofstream f(raw_path);
            f << "raw dummy content";
            f.close();
        }

        // ensure metadata does not exist from previous run
        Path expected_metadata = source_dir / "new_test.dummy.import";
        if (fs::exists(expected_metadata)) fs::remove(expected_metadata);

        auto future = import_ams.import_asset("app://new_test.dummy");
        auto guid   = future.get();
        REQUIRE(guid.has_value());
        CHECK_NE(*guid, 0);

        // metadata should be created next to the source asset
        expected_metadata = source_dir / "new_test.dummy.import";

        // wait for async import to finish
        int timeout = 100; // 1 second
        while (!fs::exists(expected_metadata) && timeout-- > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        REQUIRE(fs::exists(expected_metadata));

        // verify metadata content
        std::ifstream f(expected_metadata);
        JSON          metadata = JSON::parse(f);
        CHECK_EQ(metadata["guid"].get<lyra::GUID>(), guid);
        CHECK_EQ(parse_uuid(metadata["type"].get<String>()), DummyAsset::type);
        f.close();
    }

    SUBCASE("Delete Asset")
    {
        auto source_dir = temp_dir / "SourceDelete";
        fs::create_directories(source_dir);

        AMSDescriptor delete_desc   = desc;
        delete_desc.app.assets_path = source_dir.c_str();

        AssetServer del_ams(delete_desc);
        del_ams.register_asset<DummyAsset>();

        auto asset_file  = source_dir / "del_test.dummy";
        auto import_file = source_dir / "del_test.dummy.import";

        {
            std::ofstream df(asset_file);
            df << "to be deleted";
        }
        {
            JSON metadata;
            metadata["guid"] = 987654321;
            metadata["type"] = to_string(DummyAsset::type);
            std::ofstream df(import_file);
            df << metadata.dump();
        }

        REQUIRE(fs::exists(asset_file));
        REQUIRE(fs::exists(import_file));

        auto deleted = del_ams.delete_asset("app://del_test.dummy");
        CHECK(deleted.has_value());
        CHECK(!fs::exists(asset_file));
        CHECK(!fs::exists(import_file));
    }

    SUBCASE("Move Asset")
    {
        auto source_dir = temp_dir / "SourceMove";
        fs::create_directories(source_dir);

        AMSDescriptor move_desc   = desc;
        move_desc.app.assets_path = source_dir.c_str();

        AssetServer move_ams(move_desc);
        move_ams.register_asset<DummyAsset>();

        auto asset_file  = source_dir / "orig.dummy";
        auto import_file = source_dir / "orig.dummy.import";

        {
            std::ofstream mf(asset_file);
            mf << "move test content";
        }
        {
            JSON metadata;
            metadata["guid"] = 555666777;
            metadata["type"] = to_string(DummyAsset::type);
            std::ofstream mf(import_file);
            mf << metadata.dump();
        }

        REQUIRE(fs::exists(asset_file));
        REQUIRE(fs::exists(import_file));

        // test rename in same folder
        auto moved = move_ams.move_asset("app://orig.dummy", "app://renamed.dummy");
        CHECK(moved.has_value());
        CHECK(!fs::exists(asset_file));
        CHECK(!fs::exists(import_file));

        auto moved_asset  = source_dir / "renamed.dummy";
        auto moved_import = source_dir / "renamed.dummy.import";
        CHECK(fs::exists(moved_asset));
        CHECK(fs::exists(moved_import));
        CHECK_EQ(move_ams.get_guid("app://renamed.dummy"), 555666777);

        // test moving into a subfolder
        auto sub_dir = source_dir / "Sub";
        fs::create_directories(sub_dir);

        auto moved_sub = move_ams.move_asset("app://renamed.dummy", "app://Sub");
        CHECK(moved_sub.has_value());
        CHECK(!fs::exists(moved_asset));
        CHECK(!fs::exists(moved_import));

        auto sub_asset  = sub_dir / "renamed.dummy";
        auto sub_import = sub_dir / "renamed.dummy.import";
        CHECK(fs::exists(sub_asset));
        CHECK(fs::exists(sub_import));
    }

    SUBCASE("Basic Asynchronous Loading")
    {
        auto handle = ams.load_asset<DummyAsset>("app://test.dummy");
        REQUIRE(handle.has_value());
        CHECK(handle->valid());

        // should be loading (data is null)
        auto asset = ams.get_asset(*handle);
        // it might be loaded already if the thread is fast, but usually it's null here
        // because we added a sleep in dummy_load.

        // wait for it to load
        int timeout = 100; // 1 second
        while (ams.get_asset(*handle) == nullptr && timeout-- > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        asset = ams.get_asset(*handle);
        REQUIRE_NE(asset, nullptr);
        CHECK_EQ(asset->value, 100);
    }

    SUBCASE("Reference Counting")
    {
        auto handle1 = ams.load_asset<DummyAsset>("app://test.dummy");
        auto handle2 = ams.load_asset<DummyAsset>("app://test.dummy");
        REQUIRE(handle1.has_value());
        REQUIRE(handle2.has_value());

        CHECK_EQ(handle1->guid, handle2->guid);

        // wait for load
        while (ams.get_asset(*handle1) == nullptr) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        ams.unload_asset(*handle1);
        CHECK_NE(ams.get_asset(*handle2), nullptr); // still in memory

        ams.unload_asset(*handle2);
        // still in memory until purge
        CHECK_NE(ams.get_asset(*handle2), nullptr);

        ams.purge();
        // should be gone
        CHECK_EQ(ams.get_asset(*handle1), nullptr);
    }

    SUBCASE("Concurrent Loading")
    {
        constexpr int                   num_threads = 10;
        Vector<std::thread>             threads;
        Vector<AssetHandle<DummyAsset>> handles(num_threads);

        for (int i = 0; i < num_threads; ++i) {
            threads.emplace_back([&ams, &handles, i]() {
                auto h = ams.load_asset<DummyAsset>("app://test.dummy");
                if (h) handles[i] = *h;
            });
        }

        for (auto& t : threads) {
            t.join();
        }

        for (int i = 0; i < num_threads; ++i) {
            CHECK(handles[i].valid());
            CHECK_EQ(handles[i].guid, handles[0].guid);
        }

        // wait for load
        while (ams.get_asset(handles[0]) == nullptr) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        for (int i = 0; i < num_threads; ++i) {
            ams.unload_asset(handles[i]);
        }

        ams.purge();
        CHECK_EQ(ams.get_asset(handles[0]), nullptr);
    }

    // cleanup
    fs::remove_all(temp_dir);
}

TEST_CASE("ams::registry_dependencies")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_registry_test";
    fs::create_directories(temp_dir);

    AssetID         parent_guid = 1;
    AssetID         dep1_guid   = 2;
    AssetID         dep2_guid   = 3;
    Vector<AssetID> deps        = {dep1_guid, dep2_guid};

    SUBCASE("Binary Serialization")
    {
        AssetRegistry reg;
        reg.update(parent_guid, "parent", 100, deps);
        reg.update(dep1_guid, "dep1", 100);
        reg.update(dep2_guid, "dep2", 100);

        auto bin_path = temp_dir / "reg_test.bin";
        CHECK(reg.save(bin_path.c_str()).has_value());

        AssetRegistry reg2;
        CHECK(reg2.load(bin_path.c_str()).has_value());

        auto loaded_deps = reg2.get_dependencies(parent_guid);
        CHECK_EQ(loaded_deps.size(), 2);
        CHECK_EQ(loaded_deps[0], dep1_guid);
        CHECK_EQ(loaded_deps[1], dep2_guid);
    }

    SUBCASE("TOML Serialization")
    {
        AssetRegistry reg;
        reg.update(parent_guid, "parent", 100, deps);

        auto toml_path = temp_dir / "reg_test.toml";
        CHECK(reg.save(toml_path.c_str()).has_value());

        AssetRegistry reg2;
        CHECK(reg2.load(toml_path.c_str()).has_value());

        auto loaded_deps = reg2.get_dependencies(parent_guid);
        CHECK_EQ(loaded_deps.size(), 2);
        CHECK_EQ(loaded_deps[0], dep1_guid);
        CHECK_EQ(loaded_deps[1], dep2_guid);
    }

    fs::remove_all(temp_dir);
}

TEST_CASE("ams::asset_dependencies")
{
    struct ScopedJobSystem
    {
        ScopedJobSystem() { JobScheduler::init(); }
        ~ScopedJobSystem() { JobScheduler::shutdown(); }
    } job_system_scope;

    auto temp_dir = fs::temp_directory_path() / "lyra_ams_dep_test";
    fs::create_directories(temp_dir);

    auto registry = temp_dir / "Assets.bin";

    // setup parent and child metadata
    {
        JSON child_meta;
        child_meta["guid"] = 2001;
        child_meta["type"] = to_string(DummyAsset::type);
        std::ofstream f(temp_dir / "child.dummy.import");
        f << child_meta.dump();
    }
    {
        JSON parent_meta;
        parent_meta["guid"]         = 1001;
        parent_meta["type"]         = to_string(DummyAsset::type);
        parent_meta["dependencies"] = {2001};
        std::ofstream f(temp_dir / "parent.dummy.import");
        f << parent_meta.dump();
    }
    // create actual dummy files
    {
        std::ofstream f(temp_dir / "parent.dummy");
        f << "p";
        std::ofstream f2(temp_dir / "child.dummy");
        f2 << "c";
    }

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.string().c_str(), 0);

    AMSDescriptor desc   = {};
    desc.registry        = registry.c_str();
    desc.loader          = &loader;
    desc.app.assets_path = temp_dir.c_str();

    AssetServer ams(desc);
    ams.register_asset<DummyAsset>();

    SUBCASE("Recursive Loading")
    {
        auto parent_handle = ams.load_asset<DummyAsset>("app://parent.dummy");
        REQUIRE(parent_handle.has_value());
        CHECK(parent_handle->valid());

        // child should also be loading automatically
        AssetHandle<DummyAsset> child_handle{2001};

        // wait for both to load
        int timeout = 100;
        while ((ams.get_asset(*parent_handle) == nullptr || ams.get_asset(child_handle) == nullptr) && timeout-- > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        REQUIRE_NE(ams.get_asset(*parent_handle), nullptr);
        REQUIRE_NE(ams.get_asset(child_handle), nullptr);
    }

    SUBCASE("Recursive Unloading")
    {
        auto parent_handle = ams.load_asset<DummyAsset>("app://parent.dummy");
        REQUIRE(parent_handle.has_value());
        AssetHandle<DummyAsset> child_handle{2001};

        // wait for load
        while (ams.get_asset(*parent_handle) == nullptr || ams.get_asset(child_handle) == nullptr) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        // unload parent
        ams.unload_asset(*parent_handle);

        // purge
        ams.purge();

        // both should be gone if child refcnt dropped to 0
        CHECK_EQ(ams.get_asset(*parent_handle), nullptr);
        CHECK_EQ(ams.get_asset(child_handle), nullptr);
    }

    fs::remove_all(temp_dir);
}

TEST_CASE("vfs::path_protocol")
{
    SUBCASE("Valid Scheme Parsing")
    {
        auto p1 = VFSPath::parse("sys://shaders/pbr.hlsl");
        CHECK(p1.is_valid());
        CHECK(p1.is_sys());
        CHECK_FALSE(p1.is_app());
        CHECK_EQ(p1.scheme, "sys");
        CHECK_EQ(p1.path, "shaders/pbr.hlsl");
        CHECK_EQ(p1.to_string(), "sys://shaders/pbr.hlsl");

        auto p2 = VFSPath::parse("app://textures/wood.png");
        CHECK(p2.is_valid());
        CHECK(p2.is_app());
        CHECK_FALSE(p2.is_sys());
        CHECK_EQ(p2.scheme, "app");
        CHECK_EQ(p2.path, "textures/wood.png");
        CHECK_EQ(p2.to_string(), "app://textures/wood.png");

        auto p3 = VFSPath::parse("sys://");
        CHECK(p3.is_valid());
        CHECK(p3.is_sys());
        CHECK_EQ(p3.path, "");
        CHECK_EQ(p3.to_string(), "sys://");
    }

    SUBCASE("Subpath Normalization")
    {
        auto p = VFSPath::parse("app://textures/nested/../wood.png");
        CHECK(p.is_valid());
        CHECK_EQ(p.path, "textures/wood.png");

        auto p2 = VFSPath::parse("app://textures\\foo\\bar.png");
        CHECK(p2.is_valid());
        CHECK_EQ(p2.path, "textures/foo/bar.png");
    }

    SUBCASE("Scheme Strictly Required - Bare Paths Invalid")
    {
        auto p1 = VFSPath::parse("textures/wood.png");
        CHECK_FALSE(p1.is_valid());
        CHECK_EQ(p1.scheme, "");

        auto p2 = VFSPath::parse("/textures/wood.png");
        CHECK_FALSE(p2.is_valid());

        auto p3 = VFSPath::parse("");
        CHECK_FALSE(p3.is_valid());

        CHECK(VFSPath::has_protocol("sys://foo"));
        CHECK(VFSPath::has_protocol("app://bar"));
        CHECK_FALSE(VFSPath::has_protocol("textures/wood.png"));
        CHECK_FALSE(VFSPath::has_protocol("/foo/bar"));
    }
}

TEST_CASE("vfs::domain_isolation")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_vfs_isolation_test";
    auto sys_dir  = temp_dir / "Engine";
    auto app_dir  = temp_dir / "Project";
    fs::create_directories(sys_dir);
    fs::create_directories(app_dir);

    // create distinct files in sys and app
    {
        std::ofstream f(sys_dir / "engine_shader.hlsl");
        f << "cbuffer Test {}";
    }
    {
        std::ofstream f(app_dir / "game_model.gltf");
        f << "{\"asset\":{}}";
    }

    {
        std::ofstream f(app_dir / "empty.txt");
    }

    FileLoader loader(FSLoader::NATIVE);

    // mounting without scheme should fail
    CHECK_FALSE(loader.mount("/bare", sys_dir.c_str(), 0).has_value());

    // mount domains
    CHECK(loader.mount("sys://", sys_dir.c_str(), 0).has_value());
    CHECK(loader.mount("app://", app_dir.c_str(), 0).has_value());

    // 1. Files are visible in their respective domains
    CHECK(loader.exists("sys://engine_shader.hlsl"));
    CHECK(loader.exists("app://game_model.gltf"));

    // 2. Read with Result<Vector<T>> - differentiated empty vs non-existent
    auto shader_content = loader.read<char>("sys://engine_shader.hlsl");
    CHECK(shader_content.has_value());
    CHECK_FALSE(shader_content->empty());

    auto empty_content = loader.read<char>("app://empty.txt");
    CHECK(empty_content.has_value());
    CHECK(empty_content->empty());

    auto missing_content = loader.read<char>("sys://missing.txt");
    CHECK_FALSE(missing_content.has_value());

    // 3. Open, seek, read with Result
    auto file_res = loader.open("sys://engine_shader.hlsl");
    CHECK(file_res.has_value());
    if (file_res) {
        CHECK(loader.seek(*file_res, 0).has_value());
        char buf[8]     = {};
        auto read_bytes = loader.read(*file_res, buf, sizeof(buf));
        CHECK(read_bytes.has_value());
        CHECK(*read_bytes == sizeof(buf));
        loader.close(*file_res);
    }

    auto bad_open = loader.open("sys://non_existent_file.hlsl");
    CHECK_FALSE(bad_open.has_value());

    // 4. Cross-domain queries are rejected / not found (app:// does not fall back to sys:// and vice-versa)
    CHECK_FALSE(loader.exists("sys://game_model.gltf"));
    CHECK_FALSE(loader.exists("app://engine_shader.hlsl"));

    // 5. Bare relative paths without scheme are rejected
    CHECK_FALSE(loader.exists("engine_shader.hlsl"));
    CHECK_FALSE(loader.exists("game_model.gltf"));
    CHECK_FALSE(loader.exists("/game_model.gltf"));

    fs::remove_all(temp_dir);
}

TEST_CASE("ams::batched_preview_api")
{
    struct ScopedJobSystem
    {
        ScopedJobSystem() { JobScheduler::init(); }
        ~ScopedJobSystem() { JobScheduler::shutdown(); }
    } job_system_scope;

    auto temp_dir   = fs::temp_directory_path() / "lyra_preview_batch_test";
    auto caches_dir = temp_dir / "Caches";
    fs::create_directories(caches_dir);

    PreviewDescriptor config_desc{};
    config_desc.caches_root = caches_dir.c_str();
    config_desc.width       = 64;
    config_desc.height      = 64;
    config_desc.enable_ssaa = true;

    AssetConfigContext ctx{
        .server    = nullptr,
        .desc_data = &config_desc,
        .desc_size = sizeof(PreviewDescriptor),
        .desc_type = PreviewDescriptor::type};
    preview_api().configure(ctx);

    // 1. Synchronous render_scene test
    Vector<Vector3> positions = {
        Vector3(-0.5f, -0.5f, 0.0f),
        Vector3(0.5f, -0.5f, 0.0f),
        Vector3(0.0f, 0.5f, 0.0f)};
    Vector<Vector3> normals = {
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, 1.0f)};
    Vector<uint> indices      = {0, 1, 2};
    auto         single_scene = PreviewScene::make_mesh(positions, normals, {}, indices);

    auto rendered = preview_api().render_scene(single_scene);
    CHECK_EQ(rendered.width, 64);
    CHECK_EQ(rendered.height, 64);
    CHECK_EQ(rendered.pixels.size(), 64 * 64 * 4);

    // 2. Batched asynchronous generate_thumbnail test
    constexpr usize      BATCH_COUNT = 8;
    Vector<Future<Path>> futures;
    Vector<JSON>         metadatas(BATCH_COUNT);

    for (usize i = 0; i < BATCH_COUNT; ++i) {
        metadatas[i]["guid"] = 1000 + i;
        auto mesh_scene      = PreviewScene::make_mesh(positions, normals, {}, indices);
        auto fut             = preview_api().generate_thumbnail(mesh_scene, metadatas[i]);
        CHECK(metadatas[i].contains("thumbnail"));
        CHECK_FALSE(metadatas[i]["thumbnail"].get<String>().empty());
        futures.push_back(std::move(fut));
    }

    // Flush batch to disk
    if (preview_api().flush) {
        preview_api().flush();
    }

    for (usize i = 0; i < BATCH_COUNT; ++i) {
        Path rel_path = futures[i].get();
        CHECK_FALSE(rel_path.empty());
        Path abs_path = caches_dir / rel_path;
        CHECK(fs::exists(abs_path));
    }

    // 3. Flat 2D texture preview test
    PreviewTexture dummy_tex;
    dummy_tex.width    = 32;
    dummy_tex.height   = 32;
    dummy_tex.channels = 4;
    dummy_tex.pixels.resize(32 * 32 * 4, 180);
    auto flat_scene = PreviewScene::make_textured_quad(std::move(dummy_tex));

    JSON flat_meta;
    flat_meta["guid"] = 9999;
    auto flat_fut     = preview_api().generate_thumbnail(flat_scene, flat_meta);
    Path flat_rel     = flat_fut.get();
    CHECK_FALSE(flat_rel.empty());
    CHECK(fs::exists(caches_dir / flat_rel));

    // 4. Test real GLB model preview if ABeautifulGame.glb exists
    Path sample_glb = "C:/Users/tcheng/Downloads/ABeautifulGame.glb";
    if (fs::exists(sample_glb)) {
        if (!RHI::api()) {
            RHIDescriptor rdesc{};
            rdesc.backend = RHIBackend::VULKAN;
            auto real_rhi = RHI::init(rdesc);
            if (real_rhi) {
                auto adapter = real_rhi->request_adapter();
                adapter.request_device({});
            }
        }

        auto assets_dir    = temp_dir / "GLB_Assets";
        auto registry_file = temp_dir / "GLB_Assets.toml";
        fs::create_directories(assets_dir);
        fs::copy_file(sample_glb, assets_dir / "ABeautifulGame.glb", fs::copy_options::overwrite_existing);

        FileLoader loader(FSLoader::NATIVE);
        (void)loader.mount("app://", caches_dir.c_str(), 1);
        (void)loader.mount("app://", assets_dir.c_str(), 0);

        AMSDescriptor desc;
        desc.app.assets_path = assets_dir.c_str();
        desc.app.caches_path = caches_dir.c_str();
        desc.loader          = &loader;
        desc.registry        = registry_file.c_str();

        AssetServer server(desc);
        server.register_asset<MeshAsset>();
        server.register_asset<MaterialAsset>();
        server.register_asset<ModelAsset>();
        server.register_asset<ModelAsset, ModelAsset::gltf>();

        auto glb_fut  = server.import_asset("app://ABeautifulGame.glb", true);
        auto glb_guid = glb_fut.get();
        REQUIRE(glb_guid.has_value());
        CHECK_NE(*glb_guid, 0);

        server.flush();

        Path expected_metadata = assets_dir / "ABeautifulGame.glb.import";
        CHECK(fs::exists(expected_metadata));
        if (fs::exists(expected_metadata)) {
            std::ifstream f(expected_metadata);
            JSON          meta = JSON::parse(f);
            CHECK(meta.contains("thumbnail"));
            Path thumb_rel = meta["thumbnail"].get<String>();
            CHECK_FALSE(thumb_rel.empty());
            Path thumb_abs = caches_dir / thumb_rel;
            CHECK(fs::exists(thumb_abs));

            // Copy out thumbnail for inspection
            auto out_thumb = fs::temp_directory_path() / "ABeautifulGame_thumb.png";
            fs::copy_file(thumb_abs, out_thumb, fs::copy_options::overwrite_existing);
        }
    }

    fs::remove_all(temp_dir);
}

TEST_CASE("ams::asset_registry_update")
{
    constexpr AssetID     guid = 424242;
    constexpr AssetTypeID type = DummyAsset::type;

    SUBCASE("Rename Asset")
    {
        AssetRegistry reg;
        reg.update(guid, "app://textures/old_name.png", type);
        CHECK_EQ(reg.get_guid("app://textures/old_name.png"), guid);

        reg.update(guid, "app://textures/new_name.png", type);
        CHECK_EQ(reg.get_guid("app://textures/old_name.png"), 0);
        CHECK_EQ(reg.get_guid("app://textures/new_name.png"), guid);
        CHECK_EQ(reg.get_path(guid), "app://textures/new_name.png");
    }

    SUBCASE("Move Asset")
    {
        AssetRegistry reg;
        reg.update(guid, "app://dir_a/asset.dummy", type, {}, "app://Caches/asset.cooked");
        CHECK_EQ(reg.get_guid("app://dir_a/asset.dummy"), guid);

        reg.update(guid, "app://dir_b/sub/asset.dummy", type);
        CHECK_EQ(reg.get_guid("app://dir_a/asset.dummy"), 0);
        CHECK_EQ(reg.get_guid("app://dir_b/sub/asset.dummy"), guid);
        CHECK_EQ(reg.get_path(guid), "app://dir_b/sub/asset.dummy");
        // Preserved cooked path remains valid when cooked_path is omitted
        CHECK_EQ(reg.get_cooked_path(guid), "app://Caches/asset.cooked");
        CHECK_EQ(reg.get_guid("app://Caches/asset.cooked"), guid);
    }

    SUBCASE("Delete using old path")
    {
        AssetRegistry reg;
        reg.update(guid, "app://old/asset.dummy", type);
        reg.update(guid, "app://new/asset.dummy", type);

        reg.remove(StringView("app://old/asset.dummy"));
        CHECK_EQ(reg.get_guid("app://new/asset.dummy"), guid);
        CHECK_EQ(reg.get_path(guid), "app://new/asset.dummy");
    }

    SUBCASE("Reimport Asset")
    {
        AssetRegistry reg;
        reg.update(guid, "app://models/hero.glb", type, {10}, "app://Caches/hero_v1.cooked");
        CHECK_EQ(reg.get_guid("app://models/hero.glb"), guid);

        reg.update(guid, "app://models/hero.glb", type, {10, 20}, "app://Caches/hero_v1.cooked");
        CHECK_EQ(reg.get_guid("app://models/hero.glb"), guid);
        CHECK_EQ(reg.get_path(guid), "app://models/hero.glb");
        CHECK_EQ(reg.get_dependencies(guid).size(), 2);
    }

    SUBCASE("Change cooked path")
    {
        AssetRegistry reg;
        reg.update(guid, "app://textures/albedo.png", type, {}, "app://Caches/old_albedo.dds");
        CHECK_EQ(reg.get_guid("app://Caches/old_albedo.dds"), guid);
        CHECK_EQ(reg.get_cooked_path(guid), "app://Caches/old_albedo.dds");

        reg.update(guid, "app://textures/albedo.png", type, {}, "app://Caches/new_albedo.dds");
        CHECK_EQ(reg.get_guid("app://Caches/old_albedo.dds"), 0);
        CHECK_EQ(reg.get_guid("app://Caches/new_albedo.dds"), guid);
        CHECK_EQ(reg.get_cooked_path(guid), "app://Caches/new_albedo.dds");
        CHECK_EQ(reg.get_guid("app://textures/albedo.png"), guid);
    }
}

TEST_CASE("ams::asset_registry_binary")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_ams_registry_bin_test";
    fs::create_directories(temp_dir);
    auto bin_path = temp_dir / "Assets.bin";

    SUBCASE("Long paths (>255 bytes) round-trip")
    {
        const String path_255  = "app://" + String(249, 'a');
        const String path_256  = "app://" + String(250, 'b');
        const String path_512  = "app://" + String(506, 'c');
        const String cook_313  = "app://Caches/" + String(300, 'd');
        const String path_1024 = "app://" + String(1018, 'e');

        REQUIRE_EQ(path_255.size(), 255);
        REQUIRE_EQ(path_256.size(), 256);
        REQUIRE_EQ(path_512.size(), 512);
        REQUIRE_EQ(cook_313.size(), 313);
        REQUIRE_EQ(path_1024.size(), 1024);

        AssetRegistry saved;
        saved.update(101, path_255, DummyAsset::type);
        saved.update(102, path_256, DummyAsset::type, {101});
        saved.update(103, path_512, DummyAsset::type, {101, 102}, cook_313);
        saved.update(104, path_1024, DummyAsset::type);

        auto save_res = saved.save(bin_path.c_str());
        REQUIRE(save_res.has_value());

        AssetRegistry loaded;
        auto          load_res = loaded.load(bin_path.c_str());
        REQUIRE(load_res.has_value());

        CHECK_EQ(loaded.get_path(101), path_255);
        CHECK_EQ(loaded.get_guid(path_255), 101);

        CHECK_EQ(loaded.get_path(102), path_256);
        CHECK_EQ(loaded.get_guid(path_256), 102);
        CHECK_EQ(loaded.get_dependencies(102).size(), 1);
        CHECK_EQ(loaded.get_dependencies(102)[0], 101);

        CHECK_EQ(loaded.get_path(103), path_512);
        CHECK_EQ(loaded.get_cooked_path(103), cook_313);
        CHECK_EQ(loaded.get_guid(path_512), 103);
        CHECK_EQ(loaded.get_guid(cook_313), 103);

        CHECK_EQ(loaded.get_path(104), path_1024);
        CHECK_EQ(loaded.get_guid(path_1024), 104);
    }

    SUBCASE("Rejects mismatched registry version")
    {
        AssetRegistry saved;
        saved.update(201, "app://textures/test.png", DummyAsset::type);
        REQUIRE(saved.save(bin_path.c_str()).has_value());

        auto overwrite_version = [&](uint version_value) {
            std::fstream f(bin_path, std::ios::binary | std::ios::in | std::ios::out);
            REQUIRE(f.good());
            f.seekp(4, std::ios::beg); // immediately after 4-byte "LYRA" magic
            f.write(reinterpret_cast<const char*>(&version_value), sizeof(uint));
            f.close();
        };

        overwrite_version(0);
        AssetRegistry loaded_old;
        CHECK_FALSE(loaded_old.load(bin_path.c_str()).has_value());

        overwrite_version(99);
        AssetRegistry loaded_future;
        CHECK_FALSE(loaded_future.load(bin_path.c_str()).has_value());
    }

    fs::remove_all(temp_dir);
}

struct VersionedAsset
{
    static constexpr AssetTypeID type = 9998;
    static constexpr CString     name = "VersionedAsset";

    int value = 0;

    static Atomic<int> next_value;
    static Atomic<int> unload_count;

    static AssetLoaderAPI loader()
    {
        return AssetLoaderAPI{
            .configure = nullptr,
            .load      = [](FileLoader*, FSPath) -> void* {
                auto a   = new VersionedAsset();
                a->value = next_value.fetch_add(1) + 1;
                return a;
            },
            .unload = [](void* data) {
                unload_count.fetch_add(1);
                delete reinterpret_cast<VersionedAsset*>(data);
            },
            .get_supported_extensions = [](CString* exts) -> uint {
                if (exts) exts[0] = ".ver";
                return 1;
            }};
    }

    static AssetCookerAPI cooker()
    {
        return AssetCookerAPI{
            .configure = nullptr,
            .process   = [](JSON& metadata, OSPath, OSPath) -> bool {
                metadata["cooked"] = true;
                return true;
            },
            .get_supported_extensions = [](CString* exts) -> uint {
                if (exts) exts[0] = ".ver";
                return 1;
            }};
    }
};

Atomic<int> VersionedAsset::next_value{0};
Atomic<int> VersionedAsset::unload_count{0};

TEST_CASE("ams::pinned_reload_and_concurrent_registry")
{
    struct ScopedJobSystem
    {
        ScopedJobSystem() { JobScheduler::init(); }
        ~ScopedJobSystem() { JobScheduler::shutdown(); }
    } job_system_scope;

    auto temp_dir = fs::temp_directory_path() / "lyra_ams_pinned_reload_test";
    fs::remove_all(temp_dir);
    fs::create_directories(temp_dir);
    auto registry_path = temp_dir / "Assets.toml";

    VersionedAsset::next_value.store(0);
    VersionedAsset::unload_count.store(0);

    auto write_asset_file = [&](const String& name, AssetID guid) {
        std::ofstream f(temp_dir / name);
        f << "data";
        JSON meta;
        meta["guid"]    = guid;
        meta["version"] = "1";
        meta["type"]    = to_string(VersionedAsset::type);
        meta["time"]    = 1;
        std::ofstream mf(temp_dir / (name + ".import"));
        mf << meta.dump();
    };

    write_asset_file("mat.ver", 5001);
    write_asset_file("move_a.ver", 5002);
    write_asset_file("import_b.ver", 5003);

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.string().c_str(), 0);

    AMSDescriptor desc   = {};
    desc.registry        = registry_path.c_str();
    desc.loader          = &loader;
    desc.app.assets_path = temp_dir.c_str();
    desc.app.caches_path = temp_dir.c_str();

    AssetServer ams(desc);
    ams.register_asset<VersionedAsset>();

    SUBCASE("Pinned read stays valid across reload and purge")
    {
        auto handle = ams.load_asset<VersionedAsset>("app://mat.ver");
        REQUIRE(handle.has_value());

        Ref<const VersionedAsset> old_pin;
        int                       timeout = 200;
        while (!old_pin && timeout-- > 0) {
            old_pin = ams.get_asset(*handle);
            if (!old_pin) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE(old_pin != nullptr);
        const int old_value = old_pin->value;

        std::atomic<bool> reload_notified{false};
        ams.set_on_asset_reloaded([&](AssetID guid, AssetTypeID) {
            if (guid == handle->guid) reload_notified.store(true);
        });

        ams.reload_asset(handle->guid);

        timeout = 200;
        while (!reload_notified.load() && timeout-- > 0) {
            ams.poll_events();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(reload_notified.load());

        // Advance retirement twice so any unpinned old version would have been unloaded
        ams.purge();
        ams.purge();

        // Pinned reader must still see the intact old version and it must not be unloaded yet
        CHECK_EQ(old_pin->value, old_value);
        CHECK_EQ(VersionedAsset::unload_count.load(), 0);

        auto new_pin = ams.get_asset(*handle);
        REQUIRE(new_pin != nullptr);
        CHECK_NE(new_pin->value, old_value);

        // Dropping the old pin should now unload the old version
        old_pin.reset();
        CHECK_EQ(VersionedAsset::unload_count.load(), 1);
    }

    SUBCASE("Concurrent import, rename, read, and flush produce consistent registry")
    {
        std::atomic<bool> stop{false};

        std::thread importer([&]() {
            auto fut = ams.import_asset("app://import_b.ver", true);
            (void)fut.get();
        });

        std::thread mover([&]() {
            auto res = ams.move_asset("app://move_a.ver", "app://move_a_renamed.ver");
            CHECK(res.has_value());
        });

        std::thread flusher([&]() {
            for (int i = 0; i < 20; ++i) {
                ams.flush();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });

        std::thread reader([&]() {
            while (!stop.load()) {
                (void)ams.get_path(5001);
                (void)ams.get_path(5002);
                (void)ams.get_path(5003);
                (void)ams.get_guid("app://mat.ver");
            }
        });

        importer.join();
        mover.join();
        flusher.join();
        stop.store(true);
        reader.join();

        ams.poll_events();
        ams.flush();

        AssetRegistry saved;
        REQUIRE(saved.load(registry_path.c_str()).has_value());
        CHECK_EQ(saved.get_path(5002), "app://move_a_renamed.ver");
        CHECK_EQ(saved.get_guid("app://move_a_renamed.ver"), 5002);
        CHECK_EQ(saved.get_path(5003), "app://import_b.ver");
    }

    fs::remove_all(temp_dir);
}

struct BlockingCookAsset
{
    static constexpr AssetTypeID type = 9997;
    static constexpr CString     name = "BlockingCookAsset";

    static Atomic<bool> first_entered;
    static Atomic<bool> release_first;
    static Atomic<int>  cook_count;

    static AssetLoaderAPI loader()
    {
        return AssetLoaderAPI{
            .configure = nullptr,
            .load      = [](FileLoader*, FSPath) -> void* {
                return new BlockingCookAsset();
            },
            .unload = [](void* data) {
                delete reinterpret_cast<BlockingCookAsset*>(data);
            },
            .get_supported_extensions = [](CString* exts) -> uint {
                if (exts) exts[0] = ".blk";
                return 1;
            }};
    }

    static AssetCookerAPI cooker()
    {
        return AssetCookerAPI{
            .configure = nullptr,
            .process   = [](JSON& metadata, OSPath, OSPath) -> bool {
                int idx = cook_count.fetch_add(1, std::memory_order_acq_rel);
                if (idx == 0) {
                    first_entered.store(true, std::memory_order_release);
                    while (!release_first.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                }
                metadata["cooked"] = true;
                return true;
            },
            .get_supported_extensions = [](CString* exts) -> uint {
                if (exts) exts[0] = ".blk";
                return 1;
            }};
    }
};

Atomic<bool> BlockingCookAsset::first_entered{false};
Atomic<bool> BlockingCookAsset::release_first{false};
Atomic<int>  BlockingCookAsset::cook_count{0};

TEST_CASE("ams::shutdown_with_blocked_worker_queued_import_and_watcher_event")
{
    JobScheduler::init({.max_workers = 1});

    auto temp_dir = fs::temp_directory_path() / "lyra_ams_shutdown_test";
    fs::remove_all(temp_dir);
    fs::create_directories(temp_dir);
    auto registry_path = temp_dir / "Assets.toml";

    auto write_source = [&](const String& name) {
        std::ofstream f(temp_dir / name);
        f << "blk";
    };
    write_source("first.blk");
    write_source("second.blk");

    BlockingCookAsset::first_entered.store(false);
    BlockingCookAsset::release_first.store(false);
    BlockingCookAsset::cook_count.store(0);

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.string().c_str(), 0);

    AMSDescriptor desc   = {};
    desc.registry        = registry_path.c_str();
    desc.loader          = &loader;
    desc.app.assets_path = temp_dir.c_str();
    desc.app.caches_path = temp_dir.c_str();
    desc.watch           = true;

    AssetServer ams(desc);
    ams.register_asset<BlockingCookAsset>();

    // First import blocks the single worker.
    auto fut1 = ams.import_asset("app://first.blk", true);
    while (!BlockingCookAsset::first_entered.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    // Second import sits queued in the injection queue.
    auto fut2 = ams.import_asset("app://second.blk", true);

    // Produce a pending watcher event without polling it on the main thread.
    write_source("watched.blk");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        BlockingCookAsset::release_first.store(true, std::memory_order_release);
    });

    auto start = std::chrono::steady_clock::now();
    ams.shutdown();
    JobScheduler::shutdown();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    releaser.join();

    CHECK_LT(elapsed_ms, 5000);
    CHECK(fut1.get().has_value());
    CHECK(fut2.get().has_value());
    CHECK_EQ(BlockingCookAsset::cook_count.load(), 2);

    // Calls after shutdown are rejected immediately.
    auto after_shutdown = ams.import_asset("app://watched.blk", true);
    CHECK_FALSE(after_shutdown.get().has_value());

    // wait_idle() after shutdown must return immediately.
    JobScheduler::wait_idle();

    // Clean scheduler restart.
    JobScheduler::init({.max_workers = 2});
    Atomic<int> restarted_count{0};
    JobScheduler::schedule([&] {
        restarted_count.fetch_add(1, std::memory_order_relaxed);
    });
    JobScheduler::wait_idle();
    CHECK_EQ(restarted_count.load(), 1);
    JobScheduler::shutdown();

    fs::remove_all(temp_dir);
}

struct FlakyAsset
{
    static constexpr CString     name  = "FlakyAsset";
    static constexpr AssetTypeID type  = 0x99887766u;
    int                          value = 0;

    static inline Atomic<bool> should_fail{true};
    static inline Atomic<int>  load_attempts{0};

    static void* load(FileLoader*, FSPath)
    {
        load_attempts.fetch_add(1, std::memory_order_relaxed);
        if (should_fail.load(std::memory_order_acquire)) {
            return nullptr;
        }
        auto asset   = new FlakyAsset();
        asset->value = 777;
        return asset;
    }
    static void unload(void* data) { delete static_cast<FlakyAsset*>(data); }
    static uint extensions(CString* exts)
    {
        if (exts) exts[0] = ".flaky";
        return 1;
    }
    static AssetLoaderAPI loader() { return {nullptr, load, unload, extensions}; }
};

TEST_CASE("ams::failed_load_purge_and_retry")
{

    auto temp_dir = fs::temp_directory_path() / "lyra_ams_flaky_retry_test";
    fs::remove_all(temp_dir);
    fs::create_directories(temp_dir);

    auto asset_file = temp_dir / "item.flaky";
    {
        std::ofstream f(asset_file);
        f << "flaky";
    }

    if (!JobScheduler::is_initialized()) {
        JobScheduler::init({.max_workers = 2});
    }

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    auto          reg_file = temp_dir / "Assets.toml";
    AMSDescriptor desc{};
    desc.registry        = reg_file.c_str();
    desc.loader          = &loader;
    desc.app.assets_path = temp_dir.c_str();

    AssetServer ams(desc);
    ams.register_asset<FlakyAsset>();

    constexpr AssetID guid = 0x12340099ull;
    ams.register_asset_entry(guid, "app://item.flaky", FlakyAsset::type);

    FlakyAsset::should_fail.store(true, std::memory_order_release);
    FlakyAsset::load_attempts.store(0, std::memory_order_relaxed);

    // 1. Initial load fails cleanly.
    auto h1 = ams.load_asset<FlakyAsset>(guid);
    REQUIRE(h1.has_value());
    JobScheduler::wait_idle();
    CHECK_EQ(ams.get_asset(*h1), nullptr);
    CHECK_EQ(FlakyAsset::load_attempts.load(), 1);

    // 2. Unload + purge removes the failed record (previously stuck forever).
    ams.unload_asset(*h1);
    ams.purge();

    // 3. Re-request after fixing failure condition retries and succeeds.
    FlakyAsset::should_fail.store(false, std::memory_order_release);
    auto h2 = ams.load_asset<FlakyAsset>(guid);
    REQUIRE(h2.has_value());
    JobScheduler::wait_idle();
    auto loaded = ams.get_asset(*h2);
    REQUIRE_NE(loaded, nullptr);
    CHECK_EQ(loaded->value, 777);
    CHECK_EQ(FlakyAsset::load_attempts.load(), 2);

    // 4. Also verify retry without purge when record is already in Failed state.
    ams.unload_asset(*h2);
    ams.purge();
    FlakyAsset::should_fail.store(true, std::memory_order_release);
    auto h3 = ams.load_asset<FlakyAsset>(guid);
    REQUIRE(h3.has_value());
    JobScheduler::wait_idle();
    CHECK_EQ(ams.get_asset(*h3), nullptr);

    FlakyAsset::should_fail.store(false, std::memory_order_release);
    auto h4 = ams.load_asset<FlakyAsset>(guid);
    REQUIRE(h4.has_value());
    JobScheduler::wait_idle();
    auto retried = ams.get_asset(*h4);
    REQUIRE_NE(retried, nullptr);
    CHECK_EQ(retried->value, 777);

    ams.unload_asset(*h3);
    ams.unload_asset(*h4);
    ams.purge();
    JobScheduler::shutdown();
    fs::remove_all(temp_dir);
}
