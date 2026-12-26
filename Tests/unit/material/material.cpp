#include <fstream>
#include "helper.h"
#include "../common/paths.h"
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/JobSystem/JobSystem.h>
#include <Lyra/Assets/Format/JsonAsset.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/TextAsset.h>
#include <Lyra/Assets/Format/TomlAsset.h>
#include <Lyra/Assets/Format/ModelAsset.h>
#include <Lyra/Assets/Format/SceneAsset.h>
#include <Lyra/Rendering/MaterialParams.h>
#include <Lyra/Rendering/RenderPrimitive.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

using namespace lyra;

struct ScopedJobSystem
{
    ScopedJobSystem() { JobScheduler::init(); }
    ~ScopedJobSystem() { JobScheduler::shutdown(); }
};

TEST_CASE("mat::material_usd_serialization")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_mat_usd_test";
    fs::create_directories(temp_dir);

    auto mat_path = temp_dir / "test.material";

    MaterialAsset original;
    original.base_color_factor  = Vector4(0.8f, 0.2f, 0.1f, 0.9f);
    original.metallic_factor    = 0.75f;
    original.roughness_factor   = 0.35f;
    original.emissive_factor    = Vector3(0.1f, 0.2f, 0.3f);
    original.occlusion_strength = 0.8f;
    original.normal_scale       = 1.2f;
    original.alpha_cutoff       = 0.6f;
    original.blend_mode         = MaterialBlendMode::MASK;
    original.cull_mode          = GPUCullMode::NONE;
    original.depth_write        = false;
    original.depth_test         = true;

    // save to .material USDA via AssetSaverAPI
    bool save_ok = MaterialAsset::saver().save(&original, mat_path.c_str());
    REQUIRE(save_ok);

    // load via FileLoader and MaterialAsset::loader()
    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    auto loader_api = MaterialAsset::loader();
    auto loaded     = static_cast<MaterialAsset*>(loader_api.load(&loader, "app://test.material"));

    REQUIRE_NE(loaded, nullptr);

    CHECK_EQ(loaded->base_color_factor.x, doctest::Approx(original.base_color_factor.x));
    CHECK_EQ(loaded->base_color_factor.y, doctest::Approx(original.base_color_factor.y));
    CHECK_EQ(loaded->base_color_factor.z, doctest::Approx(original.base_color_factor.z));
    CHECK_EQ(loaded->base_color_factor.w, doctest::Approx(original.base_color_factor.w));

    CHECK_EQ(loaded->metallic_factor, doctest::Approx(original.metallic_factor));
    CHECK_EQ(loaded->roughness_factor, doctest::Approx(original.roughness_factor));

    CHECK_EQ(loaded->emissive_factor.x, doctest::Approx(original.emissive_factor.x));
    CHECK_EQ(loaded->emissive_factor.y, doctest::Approx(original.emissive_factor.y));
    CHECK_EQ(loaded->emissive_factor.z, doctest::Approx(original.emissive_factor.z));

    CHECK_EQ(loaded->occlusion_strength, doctest::Approx(original.occlusion_strength));
    CHECK_EQ(loaded->normal_scale, doctest::Approx(original.normal_scale));
    CHECK_EQ(loaded->alpha_cutoff, doctest::Approx(original.alpha_cutoff));

    CHECK_EQ(loaded->blend_mode, original.blend_mode);
    CHECK_EQ(loaded->cull_mode, original.cull_mode);
    CHECK_EQ(loaded->depth_write, original.depth_write);
    CHECK_EQ(loaded->depth_test, original.depth_test);

    loader_api.unload(loaded);
}

TEST_CASE("model::model_usd_serialization")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_model_usd_test";
    fs::create_directories(temp_dir);

    auto model_path = temp_dir / "test.model";

    ModelAsset original;
    original.root = 0;

    ModelAsset::Node root_node;
    root_node.name      = "RootNode";
    root_node.transform = glm::translate(Matrix4x4(1.0f), Vector3(1.0f, 2.0f, 3.0f));
    root_node.children.push_back(1);

    ModelAsset::Node child_node;
    child_node.name      = "ChildNode";
    child_node.transform = glm::scale(Matrix4x4(1.0f), Vector3(2.0f, 2.0f, 2.0f));

    original.nodes.push_back(root_node);
    original.nodes.push_back(child_node);

    bool model_save_ok = ModelAsset::saver().save(&original, model_path.c_str());
    REQUIRE(model_save_ok);

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    auto loader_api = ModelAsset::loader();
    auto loaded     = static_cast<ModelAsset*>(loader_api.load(&loader, "app://test.model"));

    REQUIRE_NE(loaded, nullptr);
    REQUIRE_EQ(loaded->nodes.size(), 2);
    CHECK_EQ(loaded->nodes[0].name, "RootNode");
    CHECK_EQ(loaded->nodes[1].name, "ChildNode");
    CHECK_EQ(loaded->nodes[0].children.size(), 1);
    CHECK_EQ(loaded->nodes[0].children[0], 1);

    loader_api.unload(loaded);
}

TEST_CASE("scene::scene_usd_serialization")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_scene_usd_test";
    fs::create_directories(temp_dir);

    auto scene_path = temp_dir / "test.scene";

    SceneAsset original;
    original.root = 0;

    SceneAsset::Node root_node;
    root_node.name      = "SceneRoot";
    root_node.transform = Matrix4x4(1.0f);
    root_node.children.push_back(1);

    SceneAsset::Node entity_node;
    entity_node.name      = "Entity1";
    entity_node.transform = glm::translate(Matrix4x4(1.0f), Vector3(5.0f, 0.0f, 0.0f));

    original.nodes.push_back(root_node);
    original.nodes.push_back(entity_node);

    bool scene_save_ok = SceneAsset::saver().save(&original, scene_path.c_str());
    REQUIRE(scene_save_ok);

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    auto loader_api = SceneAsset::loader();
    auto loaded     = static_cast<SceneAsset*>(loader_api.load(&loader, "app://test.scene"));

    REQUIRE_NE(loaded, nullptr);
    REQUIRE_EQ(loaded->nodes.size(), 2);
    CHECK_EQ(loaded->nodes[0].name, "SceneRoot");
    CHECK_EQ(loaded->nodes[1].name, "Entity1");
    CHECK_EQ(loaded->nodes[0].children.size(), 1);
    CHECK_EQ(loaded->nodes[0].children[0], 1);

    loader_api.unload(loaded);
}

TEST_CASE("ams::asset_saver_api")
{
    ScopedJobSystem job_system_scope;

    CHECK_NE(MaterialAsset::saver().save, nullptr);
    CHECK_NE(ModelAsset::saver().save, nullptr);
    CHECK_NE(SceneAsset::saver().save, nullptr);
    CHECK_NE(MeshAsset::saver().save, nullptr);

    auto temp_dir = fs::temp_directory_path() / "lyra_ams_saver_test";
    fs::create_directories(temp_dir);

    MaterialAsset mat;
    mat.roughness_factor = 0.42f;
    auto mat_file        = temp_dir / "saver_test.material";
    auto mat_saver       = MaterialAsset::saver();
    bool save_ok1        = mat_saver.save(&mat, mat_file.c_str());
    REQUIRE(save_ok1);
    REQUIRE(fs::exists(mat_file));

    auto caches_dir = temp_dir / "caches";
    fs::create_directories(caches_dir);

    auto registry_file = temp_dir / "Assets.toml";

    AMSDescriptor desc;
    desc.app.assets_path = temp_dir.c_str();
    desc.app.caches_path = caches_dir.c_str();
    desc.registry        = registry_file.c_str();
    AssetServer server(desc);
    server.register_asset<MaterialAsset>();
    server.register_asset<ModelAsset>();
    server.register_asset<SceneAsset>();
    server.register_asset<MeshAsset>();

    auto server_save_file = temp_dir / "server_saved.material";
    auto save_ok2         = server.save_asset(mat, server_save_file.c_str());
    REQUIRE(save_ok2.has_value());
    REQUIRE(fs::exists(server_save_file));
}

TEST_CASE("ams::text_based_assets_saver")
{
    ScopedJobSystem job_system_scope;

    CHECK_NE(TextAsset::saver().save, nullptr);
    CHECK_NE(TomlAsset::saver().save, nullptr);
    CHECK_NE(JsonAsset::saver().save, nullptr);

    auto temp_dir = fs::temp_directory_path() / "lyra_text_saver_test";
    fs::create_directories(temp_dir);

    // 1. TextAsset
    {
        TextAsset text_orig;
        text_orig.content = "Hello, Lyra Engine!";
        auto text_file    = temp_dir / "test.txt";
        bool save_ok      = TextAsset::saver().save(&text_orig, text_file.c_str());
        REQUIRE(save_ok);
        REQUIRE(fs::exists(text_file));

        FileLoader loader(FSLoader::NATIVE);
        (void)loader.mount("app://", temp_dir.c_str(), 0);
        auto loaded = static_cast<TextAsset*>(TextAsset::loader().load(&loader, "app://test.txt"));
        REQUIRE_NE(loaded, nullptr);
        CHECK_EQ(loaded->content, "Hello, Lyra Engine!");
        TextAsset::loader().unload(loaded);
    }

    // 2. JsonAsset
    {
        JsonAsset json_orig;
        json_orig.content = JSON::object({{"name", "Lyra"}, {"version", 1}});
        auto json_file    = temp_dir / "test.json";
        bool save_ok      = JsonAsset::saver().save(&json_orig, json_file.c_str());
        REQUIRE(save_ok);
        REQUIRE(fs::exists(json_file));

        FileLoader loader(FSLoader::NATIVE);
        (void)loader.mount("app://", temp_dir.c_str(), 0);
        auto loaded = static_cast<JsonAsset*>(JsonAsset::loader().load(&loader, "app://test.json"));
        REQUIRE_NE(loaded, nullptr);
        CHECK_EQ(loaded->content["name"].get<String>(), "Lyra");
        CHECK_EQ(loaded->content["version"].get<int>(), 1);
        JsonAsset::loader().unload(loaded);
    }

    // 3. TomlAsset
    {
        TomlAsset toml_orig;
        toml_orig.content.insert_or_assign("engine", "Lyra");
        toml_orig.content.insert_or_assign("stars", 42);
        auto toml_file = temp_dir / "test.toml";
        bool save_ok   = TomlAsset::saver().save(&toml_orig, toml_file.c_str());
        REQUIRE(save_ok);
        REQUIRE(fs::exists(toml_file));

        FileLoader loader(FSLoader::NATIVE);
        (void)loader.mount("app://", temp_dir.c_str(), 0);
        auto loaded = static_cast<TomlAsset*>(TomlAsset::loader().load(&loader, "app://test.toml"));
        REQUIRE_NE(loaded, nullptr);
        CHECK_EQ(loaded->content["engine"].value_exact<StringView>(), "Lyra");
        CHECK_EQ(loaded->content["stars"].value_exact<int64_t>(), 42);
        TomlAsset::loader().unload(loaded);
    }

    // 4. AssetServer save_asset integration
    {
        auto caches_dir = temp_dir / "caches";
        fs::create_directories(caches_dir);
        auto registry_file = temp_dir / "Assets.toml";

        AMSDescriptor desc;
        desc.app.assets_path = temp_dir.c_str();
        desc.app.caches_path = caches_dir.c_str();
        desc.registry        = registry_file.c_str();
        AssetServer server(desc);
        server.register_asset<TextAsset>();
        server.register_asset<JsonAsset>();
        server.register_asset<TomlAsset>();

        TextAsset text;
        text.content          = "Server saved text";
        auto server_text_file = temp_dir / "server_text.txt";
        auto ok               = server.save_asset(text, server_text_file.c_str());
        REQUIRE(ok.has_value());
        REQUIRE(fs::exists(server_text_file));
    }
}

TEST_CASE("ams::model_import_and_reimport")
{
    ScopedJobSystem job_system_scope;

    auto temp_dir   = fs::temp_directory_path() / "lyra_model_reimport_test";
    auto assets_dir = temp_dir / "Assets";
    auto caches_dir = temp_dir / "Caches";
    fs::create_directories(assets_dir);
    fs::create_directories(caches_dir);
    auto registry_file = temp_dir / "Assets.toml";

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
    server.register_asset<ModelAsset, ModelAsset::stl>();
    server.register_asset<ModelAsset, ModelAsset::obj>();
    server.register_asset<ModelAsset, ModelAsset::gltf>();

    // 1. Create a simple OBJ file
    auto obj_file = assets_dir / "cube.obj";
    {
        std::ofstream f(obj_file);
        f << "v 0.0 0.0 0.0\n"
          << "v 1.0 0.0 0.0\n"
          << "v 1.0 1.0 0.0\n"
          << "v 0.0 1.0 0.0\n"
          << "f 1 2 3\n"
          << "f 1 3 4\n";
    }

    // first import
    auto fut1  = server.import_asset("app://cube.obj", false);
    auto guid1 = fut1.get();
    REQUIRE(guid1.has_value());
    CHECK_NE(*guid1, 0);

    // re-import (force = true)
    auto fut2  = server.import_asset("app://cube.obj", true);
    auto guid2 = fut2.get();
    REQUIRE(guid2.has_value());
    CHECK_NE(*guid2, 0);
    CHECK_EQ(*guid1, *guid2);

    // stl import test
    auto stl_file = assets_dir / "cube.stl";
    {
        std::ofstream f(stl_file);
        f << "solid cube\n"
          << "  facet normal 0.0 0.0 1.0\n"
          << "    outer loop\n"
          << "      vertex 0.0 0.0 0.0\n"
          << "      vertex 1.0 0.0 0.0\n"
          << "      vertex 1.0 1.0 0.0\n"
          << "    endloop\n"
          << "  endfacet\n"
          << "  facet normal 0.0 0.0 1.0\n"
          << "    outer loop\n"
          << "      vertex 0.0 0.0 0.0\n"
          << "      vertex 1.0 1.0 0.0\n"
          << "      vertex 0.0 1.0 0.0\n"
          << "    endloop\n"
          << "  endfacet\n"
          << "endsolid cube\n";
    }

    auto stl_fut1  = server.import_asset("app://cube.stl", false);
    auto stl_guid1 = stl_fut1.get();
    REQUIRE(stl_guid1.has_value());
    CHECK_NE(*stl_guid1, 0);

    auto stl_fut2  = server.import_asset("app://cube.stl", true);
    auto stl_guid2 = stl_fut2.get();
    REQUIRE(stl_guid2.has_value());
    CHECK_NE(*stl_guid2, 0);
    CHECK_EQ(*stl_guid1, *stl_guid2);

    auto thumb_file = caches_dir / "thumbnails" / (std::to_string(*stl_guid1) + ".thumb.png");
    CHECK(fs::exists(thumb_file));

    // test loading the cooked model asset using virtual path
    auto obj_handle = server.load_asset<ModelAsset>("app://cube.obj");
    REQUIRE(obj_handle.has_value());
    CHECK(obj_handle->valid());
    CHECK_EQ(obj_handle->guid, *guid1);

    JobScheduler::wait_idle();
    auto obj_asset = server.get_asset(*obj_handle);
    CHECK_NE(obj_asset, nullptr);
    if (obj_asset) {
        CHECK_FALSE(obj_asset->nodes.empty());
    }

    // test loading the cooked STL model asset using virtual path
    auto stl_handle = server.load_asset<ModelAsset>("app://cube.stl");
    REQUIRE(stl_handle.has_value());
    CHECK(stl_handle->valid());
    CHECK_EQ(stl_handle->guid, *stl_guid1);

    JobScheduler::wait_idle();
    auto stl_asset = server.get_asset(*stl_handle);
    CHECK_NE(stl_asset, nullptr);
    if (stl_asset) {
        CHECK_FALSE(stl_asset->nodes.empty());
    }

    // test resolve_load_path resolution directly
    auto resolved_path = server.resolve_load_path(ModelAsset::type, *stl_guid1);
    CHECK_FALSE(resolved_path.empty());
    CHECK(resolved_path.ends_with(".model"));

    fs::remove_all(temp_dir);
}

TEST_CASE("mat::material_params_layout")
{
    // struct size, alignment, and std140/std430 guarantees
    CHECK_EQ(sizeof(MaterialParams), 80);
    CHECK_EQ(alignof(MaterialParams), 16);

    CHECK_EQ(offsetof(MaterialParams, base_color), 0);
    CHECK_EQ(offsetof(MaterialParams, metallic), 16);
    CHECK_EQ(offsetof(MaterialParams, roughness), 20);
    CHECK_EQ(offsetof(MaterialParams, clear_coat), 24);
    CHECK_EQ(offsetof(MaterialParams, clear_coat_roughness), 28);
    CHECK_EQ(offsetof(MaterialParams, emissive), 32);
    CHECK_EQ(offsetof(MaterialParams, custom_data), 48);
    CHECK_EQ(offsetof(MaterialParams, shading_model_id), 64);
    CHECK_EQ(offsetof(MaterialParams, alpha_cutoff), 68);
    CHECK_EQ(offsetof(MaterialParams, flags), 72);
    CHECK_EQ(offsetof(MaterialParams, custom_params_offset), 76);

    // default field values
    MaterialParams mat;
    CHECK_EQ(mat.base_color, Vector4(1.0f));
    CHECK_EQ(mat.metallic, 0.0f);
    CHECK_EQ(mat.roughness, 0.5f);
    CHECK_EQ(mat.clear_coat, 0.0f);
    CHECK_EQ(mat.clear_coat_roughness, 0.04f);
    CHECK_EQ(mat.emissive, Vector4(0.0f));
    CHECK_EQ(mat.custom_data, Vector4(0.0f));
    CHECK_EQ(mat.shading_model_id, 0);
    CHECK_EQ(mat.alpha_cutoff, 0.5f);
    CHECK_EQ(mat.flags.value, 0);
    CHECK_EQ(mat.custom_params_offset, 0);

    // parameter modifications
    mat.base_color           = Vector4(0.2f, 0.4f, 0.6f, 1.0f);
    mat.roughness            = 0.3f;
    mat.metallic             = 0.8f;
    mat.clear_coat           = 0.7f;
    mat.clear_coat_roughness = 0.05f;
    mat.emissive             = Vector4(5.0f, 0.0f, 0.0f, 1.0f);
    mat.alpha_cutoff         = 0.25f;
    mat.custom_data          = Vector4(1.0f, 2.0f, 3.0f, 4.0f);
    mat.shading_model_id     = 1;
    mat.flags                = MaterialFlag::DOUBLE_SIDED | MaterialFlag::ALPHA_TEST;
    mat.custom_params_offset = 128;

    CHECK_EQ(mat.base_color, Vector4(0.2f, 0.4f, 0.6f, 1.0f));
    CHECK_EQ(mat.roughness, 0.3f);
    CHECK_EQ(mat.metallic, 0.8f);
    CHECK_EQ(mat.clear_coat, 0.7f);
    CHECK_EQ(mat.clear_coat_roughness, 0.05f);
    CHECK_EQ(mat.emissive, Vector4(5.0f, 0.0f, 0.0f, 1.0f));
    CHECK_EQ(mat.alpha_cutoff, 0.25f);
    CHECK_EQ(mat.custom_data, Vector4(1.0f, 2.0f, 3.0f, 4.0f));
    CHECK_EQ(mat.shading_model_id, 1);
    CHECK_EQ(mat.flags, MaterialFlag::DOUBLE_SIDED | MaterialFlag::ALPHA_TEST);
    CHECK(mat.flags.contains(MaterialFlag::DOUBLE_SIDED));
    CHECK(mat.flags.contains(MaterialFlag::ALPHA_TEST));
    CHECK_FALSE(mat.flags.contains(MaterialFlag::UNLIT));
    CHECK_EQ(mat.custom_params_offset, 128);
}

TEST_CASE("mat::matshader_usda_roundtrip")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_matshader_roundtrip_test";
    fs::create_directories(temp_dir);

    auto matshader_path = temp_dir / "Toon.matshader";

    MaterialShaderAsset original;
    original.shader_id     = "game:Toon";
    original.shader_name   = "Toon";
    original.shader_module = "app://Shaders/Toon.slang";
    original.shader_type   = "ToonMaterial";
    original.domain        = MaterialDomain::SURFACE;
    original.blend_mode    = MaterialBlendMode::MASK;
    original.cull_mode     = GPUCullMode::NONE;
    original.depth_write   = true;
    original.depth_test    = true;

    REQUIRE(MaterialShaderAsset::saver().save(&original, matshader_path.c_str()));
    REQUIRE(fs::exists(matshader_path));

    // Create dummy slang file so VFS resolution succeeds
    fs::create_directories(temp_dir / "Shaders");
    {
        std::ofstream f(temp_dir / "Shaders" / "Toon.slang");
        f << "module Toon;\n";
    }

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    auto loader_api = MaterialShaderAsset::loader();
    auto loaded     = static_cast<MaterialShaderAsset*>(loader_api.load(&loader, "app://Toon.matshader"));
    REQUIRE_NE(loaded, nullptr);

    CHECK_EQ(loaded->shader_id, "game:Toon");
    CHECK_EQ(loaded->shader_name, "Toon");
    CHECK_EQ(loaded->shader_module, "app://Shaders/Toon.slang");
    CHECK_EQ(loaded->shader_type, "ToonMaterial");
    CHECK_EQ(loaded->domain, MaterialDomain::SURFACE);
    CHECK_EQ(loaded->blend_mode, MaterialBlendMode::MASK);
    CHECK_EQ(loaded->cull_mode, GPUCullMode::NONE);
    CHECK_EQ(loaded->depth_write, true);
    CHECK_EQ(loaded->depth_test, true);

    loader_api.unload(loaded);
    fs::remove_all(temp_dir);
}

TEST_CASE("mat::matshader_validation_schema_and_errors")
{
    auto has_code = [](const MaterialValidationResult& res, CString code) {
        for (const auto& d : res.diagnostics) {
            if (d.code == code) return true;
        }
        return false;
    };

    // 1. Missing MaterialShader prim
    {
        auto res = MaterialShaderAsset::validate_source("#usda 1.0\ndef Xform \"Wrong\" {}\n", "wrong.matshader");
        CHECK_FALSE(res.ok());
        CHECK(has_code(res, "MSH003"));
    }

    // 2. Missing required fields + bad info:id + non-VFS module + bad enum + unknown attr + blend/depthWrite warning
    {
        CString bad_src = R"(#usda 1.0
def MaterialShader "Broken"
{
    uniform token  info:id           = "not_namespaced"
    uniform string lyra:shaderModule = "relative/path.slang"
    uniform string lyra:shaderType   = "123Invalid"
    uniform string lyra:domain       = "bogus_domain"
    uniform string lyra:blendMode    = "blend"
    uniform bool   lyra:depthWrite   = true
    uniform string lyra:typoAttr     = "oops"
}
)";
        auto    res     = MaterialShaderAsset::validate_source(bad_src, "broken.matshader");
        CHECK_FALSE(res.ok());
        CHECK(has_code(res, "MSH016"));
        CHECK(has_code(res, "MSH019"));
        CHECK(has_code(res, "MSH022"));
        CHECK(has_code(res, "MSH008"));
        CHECK(has_code(res, "MSH090"));
        CHECK(has_code(res, "MSH091"));
    }

    // 3. Duplicate info:id check
    {
        CString                   valid_src = R"(#usda 1.0
def MaterialShader "Dup"
{
    uniform token  info:id           = "lyra:Standard"
    uniform string lyra:shaderModule = "sys://Shaders/Shading/Standard.slang"
    uniform string lyra:shaderType   = "StandardMaterial"
}
)";
        HashSet<String>           existing  = {"lyra:Standard"};
        MaterialValidationOptions opts{};
        opts.existing_ids = &existing;

        auto res = MaterialShaderAsset::validate_source(valid_src, "dup.matshader", opts);
        CHECK_FALSE(res.ok());
        CHECK(has_code(res, "MSH017"));
    }
}

TEST_CASE("mat::matshader_slang_contract_pbr_npr_and_cooker")
{
    // Locate Engine/Assets directory relative to repo root
    Path engine_assets = test::assets_dir();
    REQUIRE(fs::exists(engine_assets / "Shading" / "Standard.matshader"));
    ShadingModelRegistry::register_directory(engine_assets / "Shading");

    auto temp_dir   = fs::temp_directory_path() / "lyra_matshader_slang_test";
    auto app_dir    = temp_dir / "App";
    auto caches_dir = temp_dir / "Caches";
    fs::create_directories(app_dir / "Shaders");
    fs::create_directories(caches_dir);

    // Author a custom NPR Toon + Displacement shader (proving zero PBR lock-in)
    {
        std::ofstream f(app_dir / "Shaders" / "ToonTest.slang");
        f << R"(module ToonTest;
import lyra;
import Common.MaterialShader;

public struct ToonParams
{
    public float4 lit_color;
    public float4 shadow_color;
    [[lyra::range(0.0, 1.0)]] public float ramp_threshold;
    [[lyra::range(0.0, 1.0)]] public float ramp_smooth;
    public float wobble_amp;
    public float pad0;
};

public struct ToonSurface : IMaterialSurface
{
    public float3 lit_color;
    public float3 shadow_color;
    public float3 normal;
    public float  opacity;

    public float3 get_world_normal() { return normal; }
    public float  get_opacity()      { return opacity; }
    public float  get_alpha_cutoff() { return 0.5; }
    public float3 get_emissive()     { return float3(0.0); }
    public float3 get_albedo_hint()  { return lit_color; }
};

public struct ToonMaterial : IMaterialShader
{
    public typedef ToonParams  Params;
    public typedef ToonSurface Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, ToonParams params)
    {
        v.position += v.normal * (sin(ctx.time + v.position.y) * params.wobble_amp);
    }

    public static ToonSurface evaluate_surface(SurfaceInput input, ToonParams params)
    {
        ToonSurface s;
        s.lit_color    = params.lit_color.rgb;
        s.shadow_color = params.shadow_color.rgb;
        s.normal       = normalize(input.normal);
        s.opacity      = params.lit_color.a;
        return s;
    }

    public static float3 evaluate_direct(ToonSurface surf, ToonParams params, float3 V, LightSample light)
    {
        float ndotl = dot(surf.normal, light.direction) * light.shadow;
        float band  = smoothstep(params.ramp_threshold - params.ramp_smooth,
                                 params.ramp_threshold + params.ramp_smooth, ndotl);
        return lerp(surf.shadow_color, surf.lit_color, band) * light.radiance;
    }

    public static float3 evaluate_indirect(ToonSurface surf, ToonParams params, float3 V, IBLContext ibl)
    {
        return surf.shadow_color * 0.25;
    }

    public static BSDFSample sample_bsdf(ToonSurface surf, ToonParams params, float3 V, inout uint rng_state)
    {
        BSDFSample s;
        s.direction = surf.normal;
        s.weight    = surf.lit_color;
        s.pdf       = 1.0;
        s.is_delta  = false;
        return s;
    }
};

public struct NotAMaterial
{
    public float x;
};
)";
    }

    auto toon_matshader_path = app_dir / "ToonTest.matshader";
    {
        std::ofstream f(toon_matshader_path);
        f << R"(#usda 1.0
(
    defaultPrim = "ToonTest"
)
def MaterialShader "ToonTest"
{
    uniform token  info:id           = "game:ToonTest"
    uniform string lyra:shaderModule = "app://Shaders/ToonTest.slang"
    uniform string lyra:shaderType   = "ToonMaterial"
    uniform string lyra:domain       = "surface"
    uniform string lyra:blendMode    = "opaque"
    uniform string lyra:cullMode     = "back"
}
)";
    }

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("sys://", engine_assets.c_str(), 0);
    (void)loader.mount("app://", app_dir.c_str(), 0);

    String  sys_shaders = (engine_assets / "Shaders").generic_string();
    String  app_shaders = (app_dir / "Shaders").generic_string();
    CString includes[]  = {sys_shaders.c_str(), app_shaders.c_str()};

    CompilerDescriptor cdesc{};
    cdesc.target    = CompileTarget::SPIRV;
    cdesc.includes  = includes;
    cdesc.fs_loader = &loader;
    auto compiler   = Compiler::init(cdesc);
    REQUIRE(compiler->handle.valid());

    MaterialValidationOptions opts{};
    opts.fs_loader = &loader;
    opts.compiler  = compiler.get();

    // 1. Validate all 4 built-in .matshader assets against Slang IMaterialShader
    for (CString builtin_name : {"Standard.matshader", "Clearcoat.matshader", "Subsurface.matshader", "Unlit.matshader"}) {
        MaterialShaderAsset parsed{};
        auto                res = MaterialShaderAsset::validate_file(engine_assets / "Shading" / builtin_name, opts, &parsed);
        CHECK(res.ok());
        CHECK_GT(parsed.params_size, 0u);
        CHECK_FALSE(parsed.params.empty());
    }

    // 2. Validate custom NPR Toon + Displacement shader & check reflected Params + [[lyra::range]]
    {
        MaterialShaderAsset parsed{};
        auto                res = MaterialShaderAsset::validate_file(toon_matshader_path, opts, &parsed);
        REQUIRE(res.ok());
        CHECK_EQ(parsed.shader_id, "game:ToonTest");
        CHECK_EQ(parsed.params_size, 48u);
        CHECK_EQ(parsed.params.size(), 6u);

        bool found_threshold = false;
        for (const auto& f : parsed.params) {
            if (f.name == "ramp_threshold") {
                found_threshold = true;
                CHECK_EQ(f.type, ShaderParamType::FLOAT);
                CHECK(f.has_range);
                CHECK_EQ(f.range_min, doctest::Approx(0.0f));
                CHECK_EQ(f.range_max, doctest::Approx(1.0f));
            }
        }
        CHECK(found_threshold);

        // Register in ShadingModelRegistry and verify info:id -> ID -> slot lookup
        auto info = ShadingModelRegistry::register_matshader(AssetID{0x9001ull}, parsed);
        CHECK_EQ(info.shader_id, "game:ToonTest");
        auto resolved = ShadingModelRegistry::resolve_id("game:ToonTest");
        REQUIRE(resolved.has_value());
        CHECK_EQ(*resolved, AssetID{0x9001ull});
        CHECK_EQ(ShadingModelRegistry::get_slot(*resolved), info.slot);
    }

    // 3. Reject struct that does NOT conform to IMaterialShader
    {
        CString bad_contract = R"(#usda 1.0
def MaterialShader "Bad"
{
    uniform token  info:id           = "game:Bad"
    uniform string lyra:shaderModule = "app://Shaders/ToonTest.slang"
    uniform string lyra:shaderType   = "NotAMaterial"
}
)";
        auto    res          = MaterialShaderAsset::validate_source(bad_contract, "bad.matshader", opts);
        CHECK_FALSE(res.ok());
        bool found_msh102 = false;
        for (const auto& d : res.diagnostics) {
            if (d.code == "MSH102") found_msh102 = true;
        }
        CHECK(found_msh102);
    }

    // 4. Cook ToonTest.matshader via AssetCookerAPI into caches_root/shading/<guid>.matshader
    {
        MaterialShaderCookerDescriptor cooker_desc{};
        cooker_desc.compiler  = *compiler;
        cooker_desc.fs_loader = &loader;

        AssetConfigContext ctx{};
        ctx.desc_data = &cooker_desc;
        ctx.desc_size = sizeof(cooker_desc);
        ctx.desc_type = MaterialShaderCookerDescriptor::type;

        auto cooker = MaterialShaderAsset::cooker();
        cooker.configure(ctx);

        JSON meta    = JSON::object();
        meta["guid"] = static_cast<AssetID>(0x9001ull);

        REQUIRE(cooker.process(meta, toon_matshader_path.c_str(), caches_dir.c_str()));
        CHECK_EQ(meta["path"].get<String>(), "shading/36865.matshader");
        CHECK_EQ(meta["shader_id"].get<String>(), "game:ToonTest");
        CHECK_EQ(meta["params_size"].get<uint>(), 48u);
        CHECK(meta["params"].is_array());
        CHECK_EQ(meta["params"].size(), 6u);
        CHECK(fs::exists(caches_dir / "shading" / "36865.matshader"));

        // 5. Specialize all 5 render passes for Standard, Clearcoat, Toon, and custom NPR ToonMaterial
        auto clearcoat_id = ShadingModelRegistry::resolve_id("lyra:Clearcoat");
        REQUIRE(clearcoat_id.has_value());
        auto clearcoat_info = ShadingModelRegistry::get_model(*clearcoat_id);
        REQUIRE(clearcoat_info.has_value());

        auto builtin_toon_id = ShadingModelRegistry::resolve_id("lyra:Toon");
        REQUIRE(builtin_toon_id.has_value());
        auto builtin_toon_info = ShadingModelRegistry::get_model(*builtin_toon_id);
        REQUIRE(builtin_toon_info.has_value());

        auto toon_info = ShadingModelRegistry::get_model(AssetID{0x9001ull});
        REQUIRE(toon_info.has_value());

        MaterialShaderAsset builtin_toon_shader{};
        auto                builtin_toon_res = MaterialShaderAsset::validate_file(
            engine_assets / "Shading" / "Toon.matshader", opts, &builtin_toon_shader);
        CHECK(builtin_toon_res.ok());
        CHECK_EQ(builtin_toon_shader.shader_id, "lyra:Toon");
        CHECK_EQ(builtin_toon_shader.shader_type, "ToonMaterial");

        auto standard_id = ShadingModelRegistry::resolve_id("lyra:Standard");
        REQUIRE(standard_id.has_value());
        auto standard_info = ShadingModelRegistry::get_model(*standard_id);
        REQUIRE(standard_info.has_value());
        for (const auto& model_info : {*standard_info, *clearcoat_info, *builtin_toon_info, *toon_info}) {
            for (MaterialPassKind pass : {
                     MaterialPassKind::FORWARD,
                     MaterialPassKind::VIS_TILE,
                     MaterialPassKind::DEFERRED_TILE,
                     MaterialPassKind::PATHTRACER,
                     MaterialPassKind::SHADOW}) {
                auto mod_res = MaterialShaderCompiler::specialize_pass(*compiler, pass, model_info);
                REQUIRE(mod_res.has_value());
                if (pass == MaterialPassKind::FORWARD) {
                    auto vs = (*mod_res)->get_shader_blob("vsmain");
                    auto fs = (*mod_res)->get_shader_blob("fsmain");
                    CHECK(vs.has_value());
                    CHECK(fs.has_value());
                } else if (pass == MaterialPassKind::SHADOW) {
                    auto vs = (*mod_res)->get_shader_blob("vsmain");
                    CHECK(vs.has_value());
                } else {
                    auto cs = (*mod_res)->get_shader_blob("csmain");
                    CHECK(cs.has_value());
                }
            }
        }

        // 6. Verify reflected GPU parameter packing for custom NPR ToonMaterial
        MaterialShaderAsset toon_shader{};
        REQUIRE(MaterialShaderAsset::validate_file(toon_matshader_path, opts, &toon_shader).ok());

        MaterialAsset toon_inst{};
        toon_inst.shader_id = "game:ToonTest";
        toon_inst.set("lit_color", Vector4(1.0f, 0.9f, 0.8f, 1.0f));
        toon_inst.set("shadow_color", Vector4(0.2f, 0.1f, 0.3f, 1.0f));
        toon_inst.set("ramp_threshold", 0.42f);
        toon_inst.set("wobble_amp", 0.15f);

        auto packed = MaterialShaderCompiler::pack_params(toon_inst, toon_shader);
        CHECK_EQ(packed.size(), 48u);
        for (const auto& f : toon_shader.params) {
            if (f.name == "ramp_threshold") {
                float v = 0.0f;
                std::memcpy(&v, packed.data() + f.offset, sizeof(float));
                CHECK_EQ(v, doctest::Approx(0.42f));
            } else if (f.name == "wobble_amp") {
                float v = 0.0f;
                std::memcpy(&v, packed.data() + f.offset, sizeof(float));
                CHECK_EQ(v, doctest::Approx(0.15f));
            }
        }
    }

    fs::remove_all(temp_dir);
}

TEST_CASE("mat::material_custom_shader_and_legacy_usd_preview_compat")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_mat_custom_compat_test";
    fs::create_directories(temp_dir);

    FileLoader loader(FSLoader::NATIVE);
    (void)loader.mount("app://", temp_dir.c_str(), 0);
    auto loader_api = MaterialAsset::loader();

    // 1. Custom shader_id + generic params round-trip
    {
        auto mat_path = temp_dir / "toon.material";

        MaterialAsset orig;
        orig.shader_id = "game:ToonTest";
        orig.set("ramp_threshold", 0.35f);
        orig.set("wobble_amp", 0.08f);
        orig.set("rim_color", Vector3(1.0f, 0.8f, 0.2f));
        orig.set_texture("ramp_tex", TextureAssetHandle(55555ull));

        REQUIRE(MaterialAsset::saver().save(&orig, mat_path.c_str()));

        auto loaded = static_cast<MaterialAsset*>(loader_api.load(&loader, "app://toon.material"));
        REQUIRE_NE(loaded, nullptr);
        CHECK_EQ(loaded->shader_id, "game:ToonTest");
        CHECK_EQ(loaded->get<float>("ramp_threshold"), doctest::Approx(0.35f));
        CHECK_EQ(loaded->get<float>("wobble_amp"), doctest::Approx(0.08f));
        CHECK_EQ(loaded->get<Vector3>("rim_color").x, doctest::Approx(1.0f));
        CHECK_EQ(loaded->get<Vector3>("rim_color").y, doctest::Approx(0.8f));
        CHECK_EQ(loaded->get<Vector3>("rim_color").z, doctest::Approx(0.2f));
        CHECK_EQ(loaded->get_texture("ramp_tex").guid, 55555ull);
        loader_api.unload(loaded);
    }

    // 2. Legacy UsdPreviewSurface aliases to "lyra:Standard"
    {
        auto legacy_path = temp_dir / "legacy.material";
        {
            std::ofstream f(legacy_path);
            f << R"(#usda 1.0
def Material "Legacy"
{
    def Shader "Preview"
    {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor = (0.5, 0.6, 0.7)
        float inputs:roughness = 0.25
    }
}
)";
        }

        auto loaded = static_cast<MaterialAsset*>(loader_api.load(&loader, "app://legacy.material"));
        REQUIRE_NE(loaded, nullptr);
        CHECK_EQ(loaded->shader_id, "lyra:Standard");
        CHECK_EQ(loaded->base_color_factor.x, doctest::Approx(0.5f));
        CHECK_EQ(loaded->roughness_factor, doctest::Approx(0.25f));
        CHECK_EQ(loaded->get<float>("roughness"), doctest::Approx(0.25f));
        loader_api.unload(loaded);
    }

    fs::remove_all(temp_dir);
}

TEST_CASE("mat::bindless_texture_handle_reflection_and_packing")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_mat_bindless_tex_test";
    fs::create_directories(temp_dir / "Shaders");

    // Custom NPR shader declaring multiple extra TextureHandle fields in Params
    {
        std::ofstream f(temp_dir / "Shaders" / "TexturedToon.slang");
        f << R"(module TexturedToon;

import Common.MaterialShader;

public struct TexturedToonParams
{
    public float4        base_color;
    public TextureHandle ramp_lut_tex;
    public TextureHandle detail_mask_tex;
};

public struct TexturedToonSurface : IMaterialSurface
{
    public float4 color;
    public float3 normal;
    public float3 get_world_normal() { return normal; }
    public float  get_opacity()      { return color.a; }
    public float  get_alpha_cutoff() { return 0.0; }
    public float3 get_emissive()     { return float3(0.0); }
    public float3 get_albedo_hint()  { return color.rgb; }
};

public struct TexturedToonMaterial : IMaterialShader
{
    public typedef TexturedToonParams  Params;
    public typedef TexturedToonSurface Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, TexturedToonParams params) {}

    public static TexturedToonSurface evaluate_surface(SurfaceInput input, TexturedToonParams params)
    {
        float4 ramp   = sample_material_tex2d(params.ramp_lut_tex, input, float4(1.0));
        float4 detail = sample_material_tex2d(params.detail_mask_tex, input.uv * 4.0, input, float4(1.0));
        TexturedToonSurface s;
        s.color  = params.base_color * ramp * detail;
        s.normal = normalize(input.normal);
        return s;
    }

    public static float3 evaluate_direct(TexturedToonSurface surf, TexturedToonParams params, float3 V, LightSample light)
    {
        float ndl = saturate(dot(surf.normal, light.direction));
        return surf.color.rgb * step(0.5, ndl) * light.radiance * light.shadow;
    }

    public static float3 evaluate_indirect(TexturedToonSurface surf, TexturedToonParams params, float3 V, IBLContext ibl)
    {
        return surf.color.rgb * 0.1;
    }

    public static BSDFSample sample_bsdf(TexturedToonSurface surf, TexturedToonParams params, float3 V, inout uint rng_state)
    {
        BSDFSample b;
        b.direction = surf.normal;
        b.weight    = surf.color.rgb;
        b.pdf       = 1.0;
        b.is_delta  = false;
        return b;
    }
};
)";
    }

    FileLoader loader(FSLoader::NATIVE);
    Path       engine_assets = Path(LYRA_SOURCE_DIR) / "Engine" / "Assets";
    (void)loader.mount("sys://", engine_assets.c_str(), 0);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    String  sys_shaders = (engine_assets / "Shaders").generic_string();
    String  app_shaders = (temp_dir / "Shaders").generic_string();
    CString includes[]  = {sys_shaders.c_str(), app_shaders.c_str()};

    CompilerDescriptor cdesc{};
    cdesc.target    = CompileTarget::SPIRV;
    cdesc.includes  = includes;
    cdesc.fs_loader = &loader;
    auto compiler   = Compiler::init(cdesc);
    REQUIRE(compiler->handle.valid());

    MaterialValidationOptions opts{};
    opts.fs_loader = &loader;
    opts.compiler  = compiler.get();

    // 1. Validate & reflect built-in Standard.matshader texture slots
    {
        MaterialShaderAsset parsed{};
        auto                res = MaterialShaderAsset::validate_file(engine_assets / "Shading" / "Standard.matshader", opts, &parsed);
        REQUIRE(res.ok());

        bool found_base_tex = false;
        bool found_mr_tex   = false;
        for (const auto& p : parsed.params) {
            if (p.name == "base_color_tex") {
                found_base_tex = true;
                CHECK_EQ(p.type, ShaderParamType::TEXTURE_2D);
                CHECK_EQ(p.size, sizeof(MaterialTextureHandle));
            } else if (p.name == "metallic_roughness_tex") {
                found_mr_tex = true;
                CHECK_EQ(p.type, ShaderParamType::TEXTURE_2D);
                CHECK_EQ(p.size, sizeof(MaterialTextureHandle));
            }
        }
        CHECK(found_base_tex);
        CHECK(found_mr_tex);
    }

    // 2. Validate, reflect, pack, and specialize custom multi-texture shader across all 4 passes
    {
        const String matshader_src = R"(#usda 1.0
def MaterialShader "TexturedToon"
{
    uniform token info:id = "game:TexturedToon"
    uniform string lyra:shaderModule = "app://Shaders/TexturedToon.slang"
    uniform string lyra:shaderType = "TexturedToonMaterial"
}
)";

        MaterialShaderAsset shader_asset{};
        auto                res = MaterialShaderAsset::validate_source(matshader_src, "TexturedToon.matshader", opts, &shader_asset);
        REQUIRE(res.ok());

        bool found_ramp   = false;
        bool found_detail = false;
        for (const auto& p : shader_asset.params) {
            if (p.name == "ramp_lut_tex") {
                found_ramp = true;
                CHECK_EQ(p.type, ShaderParamType::TEXTURE_2D);
                CHECK_EQ(p.size, sizeof(MaterialTextureHandle));
            } else if (p.name == "detail_mask_tex") {
                found_detail = true;
                CHECK_EQ(p.type, ShaderParamType::TEXTURE_2D);
                CHECK_EQ(p.size, sizeof(MaterialTextureHandle));
            }
        }
        CHECK(found_ramp);
        CHECK(found_detail);

        MaterialAsset mat{};
        mat.shader_id = "game:TexturedToon";
        mat.set("base_color", Vector4(0.8f, 0.4f, 0.2f, 1.0f));
        auto packed = MaterialShaderCompiler::pack_params(mat, shader_asset);
        REQUIRE_GE(packed.size(), shader_asset.params_size);

        for (const auto& p : shader_asset.params) {
            if (p.name == "ramp_lut_tex" || p.name == "detail_mask_tex") {
                MaterialTextureHandle h{};
                std::memcpy(&h, packed.data() + p.offset, sizeof(MaterialTextureHandle));
                CHECK_EQ(h.index, MaterialTextureTable::INVALID_TEXTURE_INDEX);
                CHECK_EQ(h.sampler, 0u);
            }
        }

        // Specialize across all 4 renderer passes
        auto info = ShadingModelRegistry::register_matshader(AssetID{0x9002ull}, shader_asset);
        CHECK(MaterialShaderCompiler::specialize_pass(*compiler, MaterialPassKind::FORWARD, info).has_value());
        CHECK(MaterialShaderCompiler::specialize_pass(*compiler, MaterialPassKind::VIS_TILE, info).has_value());
        CHECK(MaterialShaderCompiler::specialize_pass(*compiler, MaterialPassKind::DEFERRED_TILE, info).has_value());
        CHECK(MaterialShaderCompiler::specialize_pass(*compiler, MaterialPassKind::PATHTRACER, info).has_value());
    }

    fs::remove_all(temp_dir);
}

TEST_CASE("mat::time_dependent_material_shader_and_fallback_packing")
{
    auto temp_dir = fs::temp_directory_path() / "lyra_time_mat_test";
    fs::remove_all(temp_dir);
    fs::create_directories(temp_dir / "Shaders");

    {
        std::ofstream ofs(temp_dir / "Shaders" / "TimePulse.slang");
        ofs << R"(module TimePulse;

import lyra;
import Common.MaterialShader;

public struct TimePulseParams
{
    public float4 base_color;
    public float  roughness;
    public float  metallic;
    public float  pulse_speed;
    public float  wave_amp;
};

public struct TimePulseMaterial : IMaterialShader
{
    public typedef TimePulseParams Params;
    public typedef PBRSurface      Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, TimePulseParams params)
    {
        float phase  = ctx.time * params.pulse_speed + v.uv.x * 6.2831853;
        float delta  = (ctx.time - ctx.prev_time) + ctx.delta_time * 0.0;
        v.position.y += sin(phase + delta) * params.wave_amp;
    }

    public static PBRSurface evaluate_surface(SurfaceInput input, TimePulseParams params)
    {
        float wave = 0.5 + 0.5 * sin(input.time * params.pulse_speed + input.prev_time * 0.0 + input.delta_time * 0.0);

        PBRSurface surf;
        surf.base_color           = float4(params.base_color.rgb * wave, params.base_color.a);
        surf.normal               = normalize(input.normal);
        surf.emissive             = params.base_color.rgb * wave;
        surf.metallic             = params.metallic;
        surf.roughness            = max(params.roughness, 0.04);
        surf.occlusion            = 1.0;
        surf.alpha_cutoff         = 0.5;
        surf.clear_coat           = 0.0;
        surf.clear_coat_roughness = 0.04;
        return surf;
    }

    public static float3 evaluate_direct(PBRSurface surf, TimePulseParams params, float3 V, LightSample light)
    {
        return evaluate_pbr_direct(surf, V, light);
    }

    public static float3 evaluate_indirect(PBRSurface surf, TimePulseParams params, float3 V, IBLContext ibl)
    {
        return evaluate_pbr_indirect(surf, V, ibl);
    }

    public static BSDFSample sample_bsdf(PBRSurface surf, TimePulseParams params, float3 V, inout uint rng_state)
    {
        return sample_pbr_bsdf(surf, V, rng_state);
    }
};
)";
    }

    FileLoader loader(FSLoader::NATIVE);
    Path       engine_assets = Path(LYRA_SOURCE_DIR) / "Engine" / "Assets";
    (void)loader.mount("sys://", engine_assets.c_str(), 0);
    (void)loader.mount("app://", temp_dir.c_str(), 0);

    String  sys_shaders = (engine_assets / "Shaders").generic_string();
    String  app_shaders = (temp_dir / "Shaders").generic_string();
    CString includes[]  = {sys_shaders.c_str(), app_shaders.c_str()};

    CompilerDescriptor cdesc{};
    cdesc.target    = CompileTarget::SPIRV;
    cdesc.includes  = includes;
    cdesc.fs_loader = &loader;
    auto compiler   = Compiler::init(cdesc);
    REQUIRE(compiler->handle.valid());

    MaterialValidationOptions opts{};
    opts.fs_loader = &loader;
    opts.compiler  = compiler.get();

    const String matshader_src = R"(#usda 1.0
def MaterialShader "TimePulse"
{
    uniform token info:id = "game:TimePulse"
    uniform string lyra:shaderModule = "app://Shaders/TimePulse.slang"
    uniform string lyra:shaderType = "TimePulseMaterial"
}
)";

    MaterialShaderAsset shader_asset{};
    auto                res = MaterialShaderAsset::validate_source(matshader_src, "TimePulse.matshader", opts, &shader_asset);
    REQUIRE(res.ok());

    // 1. Specialize across all 6 MaterialPassKind targets with time/prev_time/delta_time usage
    auto info = ShadingModelRegistry::register_matshader(AssetID{0x9003ull}, shader_asset);
    for (MaterialPassKind pass : {
             MaterialPassKind::FORWARD,
             MaterialPassKind::VIS_TILE,
             MaterialPassKind::VIS_GBUFFER,
             MaterialPassKind::DEFERRED_TILE,
             MaterialPassKind::PATHTRACER,
             MaterialPassKind::SHADOW}) {
        CAPTURE(pass);
        auto mod_res = MaterialShaderCompiler::specialize_pass(*compiler, pass, info);
        CHECK(mod_res.has_value());
    }

    // 2. Verify pack_params packs custom overrides AND falls back to transitional PBR fields when unset
    MaterialAsset mat{};
    mat.shader_id         = "game:TimePulse";
    mat.base_color_factor = Vector4(0.25f, 0.50f, 0.75f, 1.0f);
    mat.roughness_factor  = 0.30f;
    mat.metallic_factor   = 0.80f;
    mat.set("pulse_speed", 3.5f);
    mat.set("wave_amp", 0.12f);
    mat.set("roughness", 0.15f); // explicit override must beat roughness_factor

    auto packed = MaterialShaderCompiler::pack_params(mat, shader_asset);
    REQUIRE_GE(packed.size(), shader_asset.params_size);

    for (const auto& f : shader_asset.params) {
        if (f.name == "base_color") {
            Vector4 v{};
            std::memcpy(&v, packed.data() + f.offset, sizeof(Vector4));
            CHECK_EQ(v.x, doctest::Approx(0.25f));
            CHECK_EQ(v.y, doctest::Approx(0.50f));
            CHECK_EQ(v.z, doctest::Approx(0.75f));
            CHECK_EQ(v.w, doctest::Approx(1.0f));
        } else if (f.name == "roughness") {
            float v = 0.0f;
            std::memcpy(&v, packed.data() + f.offset, sizeof(float));
            CHECK_EQ(v, doctest::Approx(0.15f));
        } else if (f.name == "metallic") {
            float v = 0.0f;
            std::memcpy(&v, packed.data() + f.offset, sizeof(float));
            CHECK_EQ(v, doctest::Approx(0.80f));
        } else if (f.name == "pulse_speed") {
            float v = 0.0f;
            std::memcpy(&v, packed.data() + f.offset, sizeof(float));
            CHECK_EQ(v, doctest::Approx(3.5f));
        } else if (f.name == "wave_amp") {
            float v = 0.0f;
            std::memcpy(&v, packed.data() + f.offset, sizeof(float));
            CHECK_EQ(v, doctest::Approx(0.12f));
        }
    }

    fs::remove_all(temp_dir);
}
