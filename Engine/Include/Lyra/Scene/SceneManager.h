#pragma once

#ifndef LYRA_ENGINE_SCENE_SCENE_MANAGER_H
#define LYRA_ENGINE_SCENE_SCENE_MANAGER_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Assets/Format/ModelAsset.h>
#include <Lyra/Assets/Format/SceneAsset.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Function.h>

namespace lyra
{
    struct World;
    struct SceneTree;
    struct AssetServer;
    /**
     * @brief scene loading modes.
     */
    enum struct LoadMode : uint
    {
        SINGLE,   ///< clears current world entities (except DontDestroyOnLoad) and sets new scene as active.
        ADDITIVE, ///< loads and spawns scene alongside existing entities without clearing.
    };

    /**
     * @brief parameters for spawning scene or model hierarchies.
     */
    struct SpawnParams
    {
        SceneNode  parent   = {};                          ///< optional parent entity.
        Vector3    position = Vector3(0.0f);               ///< local offset applied to root.
        Quaternion rotation = glm::identity<Quaternion>(); ///< local rotation applied to root.
        Vector3    scale    = Vector3(1.0f);               ///< local scale applied to root.
        String     name     = "";                          ///< optional name for spawned root entity.
    };

    /**
     * @brief Standard scene templates for initial scene authoring.
     */
    enum struct SceneTemplate
    {
        EMPTY,      ///< Completely empty root node.
        DEFAULT_3D, ///< Root node + Main Camera (with FlyCamera) + Sun.
        DEFAULT = DEFAULT_3D,
    };

    /**
     * @brief runtime representation of a loaded scene instance.
     */
    struct SceneInstance
    {
        SceneInstanceID  id     = INVALID_SCENE_INSTANCE;
        SceneAssetHandle handle = {};
        String           name   = "";
        Path             path   = {};
        SceneNode        root;
        bool             is_active = false;
    };

    /**
     * @brief manages scene lifecycle, spawning, and hierarchy serialization.
     */
    struct SceneManager
    {
    public:
        using LoadedCallback   = Function<void(SceneInstanceID)>;
        using UnloadedCallback = Function<void(SceneInstanceID)>;

        explicit SceneManager(World& world, SceneTree& hierarchy, AssetServer& ams);
        virtual ~SceneManager();

        SceneManager(const SceneManager&)            = delete;
        SceneManager& operator=(const SceneManager&) = delete;
        SceneManager(SceneManager&&) noexcept;
        SceneManager& operator=(SceneManager&&) noexcept;

        // --- object / prefab spawning ---

        /**
         * @brief spawn a ModelAsset prefab into the world (returns root SceneNode).
         */
        auto spawn(ModelAssetHandle model, const SpawnParams& params = {}) -> SceneNode;

        /**
         * @brief spawn standard procedural mesh primitives.
         */
        auto spawn_cube(const SpawnParams& params = {}) -> SceneNode;
        auto spawn_sphere(const SpawnParams& params = {}) -> SceneNode;
        auto spawn_plane(const SpawnParams& params = {}) -> SceneNode;
        auto spawn_cylinder(const SpawnParams& params = {}) -> SceneNode;
        auto spawn_icosphere(const SpawnParams& params = {}) -> SceneNode;
        auto spawn_primitive(AssetID procedural_guid, const String& default_name, const SpawnParams& params = {}) -> SceneNode;

        // --- scene / level lifecycle ---

        /**
         * @brief create a new scene from a template.
         */
        auto create(const String& name = "Untitled", SceneTemplate templ = SceneTemplate::DEFAULT) -> SceneInstanceID;

        /**
         * @brief load and activate a scene (SINGLE or ADDITIVE).
         */
        auto load(SceneAssetHandle handle, LoadMode mode = LoadMode::SINGLE) -> Result<SceneInstanceID>;
        auto load(SceneAssetHandle handle, const SpawnParams& params, LoadMode mode = LoadMode::SINGLE) -> Result<SceneInstanceID>;
        auto load(const Path& path, LoadMode mode = LoadMode::SINGLE) -> Result<SceneInstanceID>;

        /**
         * @brief unload/clear the current scene
         */
        auto unload(SceneInstanceID instance_id) -> Result<void>;
        void clear();

        // --- serialization & persistence ---

        auto serialize() const -> SceneAsset;
        auto find_unpersisted_components() const -> Vector<String>;
        auto save(const Path& path) -> Result<void>;
        auto save_active() -> Result<void>;

        // --- queries & updates ---

        auto get_active() const -> const SceneInstance*;
        auto get_active_name() const -> String;
        Path get_active_path() const;
        auto get_instance(SceneInstanceID id) const -> const SceneInstance*;
        auto get_instances() const -> Vector<SceneInstance>;
        bool rebind_instance_root(SceneInstanceID id, SceneNode new_root);
        void restore_instance_record(const SceneInstance& record);
        auto resolve_unique_name(SceneNode parent, const String& base_name) const -> String;

        bool is_dirty() const;
        void set_dirty(bool is_dirty = true);

        void on_loaded(LoadedCallback cb);
        void on_unloaded(UnloadedCallback cb);

        void update();

    private:
        struct Impl;
        Own<Impl> impl;
    };

} // namespace lyra

#endif // LYRA_ENGINE_SCENE_SCENE_MANAGER_H
