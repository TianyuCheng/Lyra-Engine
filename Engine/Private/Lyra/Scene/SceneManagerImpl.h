#pragma once

#ifndef LYRA_PRIVATE_SCENE_SCENE_MANAGER_IMPL_H
#define LYRA_PRIVATE_SCENE_SCENE_MANAGER_IMPL_H

#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Utilities/Collections.h>

#include <Lyra/Scene/World.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Scene/SceneManager.h>

namespace lyra
{
    struct SceneManager::Impl
    {
        Impl(World& in_world, SceneTree& in_hierarchy, AssetServer& in_ams)
            : world(in_world), hierarchy(in_hierarchy), ams(in_ams)
        {
        }

        auto spawn(ModelAssetHandle model, const SpawnParams& params) -> SceneNode;
        auto spawn_cube(const SpawnParams& params) -> SceneNode;
        auto spawn_sphere(const SpawnParams& params) -> SceneNode;
        auto spawn_plane(const SpawnParams& params) -> SceneNode;
        auto spawn_cylinder(const SpawnParams& params) -> SceneNode;
        auto spawn_icosphere(const SpawnParams& params) -> SceneNode;
        auto spawn_primitive(AssetID procedural_guid, const String& default_name, const SpawnParams& params) -> SceneNode;
        auto create(const String& name, SceneTemplate templ) -> SceneInstanceID;
        auto load(SceneAssetHandle handle, LoadMode mode) -> Result<SceneInstanceID>;
        auto load(SceneAssetHandle handle, const SpawnParams& params, LoadMode mode) -> Result<SceneInstanceID>;
        auto load(const Path& path, LoadMode mode) -> Result<SceneInstanceID>;
        auto unload(SceneInstanceID instance_id) -> Result<void>;
        void clear();
        auto serialize() const -> SceneAsset;
        auto find_unpersisted_components() const -> Vector<String>;
        auto save(const Path& path) -> Result<void>;
        auto save_active() -> Result<void>;
        auto get_active() const -> const SceneInstance*;
        auto get_active_name() const -> String;
        Path get_active_path() const;
        auto get_instance(SceneInstanceID id) const -> const SceneInstance*;
        auto get_instances() const -> Vector<SceneInstance>;
        bool rebind_instance_root(SceneInstanceID id, SceneNode new_root);
        void restore_instance_record(const SceneInstance& record);
        auto resolve_unique_name(SceneNode parent, const String& base_name) const -> String;
        void update();

        auto spawn_model_internal(const ModelAsset& model, const SpawnParams& params) -> SceneNode;
        auto spawn_scene_internal(const SceneAsset& scene, const SpawnParams& params) -> SceneNode;

        World&                                  world;
        SceneTree&                              hierarchy;
        AssetServer&                            ams;
        SceneInstanceID                         next_instance_id   = 1;
        SceneInstanceID                         active_instance_id = INVALID_SCENE_INSTANCE;
        HashMap<SceneInstanceID, SceneInstance> instances;
        Vector<LoadedCallback>                  loaded_callbacks;
        Vector<UnloadedCallback>                unloaded_callbacks;
        bool                                    dirty = false;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_SCENE_SCENE_MANAGER_IMPL_H
