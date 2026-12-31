#pragma once

#ifndef LYRA_EDITOR_COMMON_EDITOR_ACTIONS_H
#define LYRA_EDITOR_COMMON_EDITOR_ACTIONS_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Scripting/ScriptTypes.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Collections.h>

#include "EditorTruth.h"

namespace lyra
{
    struct World;
    struct AppContext;
    struct ScriptLayer;
    struct SceneManager;

    enum struct PrimitiveMeshKind : uint
    {
        CUBE,
        SPHERE,
        PLANE,
        CYLINDER,
        ICOSPHERE,
    };

    /**
     * @brief Visibility flags for top-level dockable editor panels (bound to Window menu toggles and panel p_open).
     */
    struct EditorPanelVisibility
    {
        bool show_scene       = true;
        bool show_hierarchy   = true;
        bool show_inspector   = true;
        bool show_environment = true;
        bool show_assets      = true;
        bool show_console     = true;

        void show_all()
        {
            show_scene       = true;
            show_hierarchy   = true;
            show_inspector   = true;
            show_environment = true;
            show_assets      = true;
            show_console     = true;
        }
    };

    /**
     * @brief Persisted MRU list of recently opened or saved project scenes.
     */
    struct EditorRecentScenes
    {
    public:
        static constexpr usize MAX_RECENT = 10;

        explicit EditorRecentScenes(const Path& storage_path = {});
        ~EditorRecentScenes();

        EditorRecentScenes(const EditorRecentScenes&)            = delete;
        EditorRecentScenes& operator=(const EditorRecentScenes&) = delete;

        void bind(AppContext& context);
        void add(const Path& scene_path);
        void remove(const Path& scene_path);
        void clear();

        bool empty() const { return recent.empty(); }
        auto entries() const -> const Vector<String>& { return recent; }

    private:
        void load_from_disk();
        void save_to_disk() const;

        Path           storage_path;
        Vector<String> recent;
        Ref<bool>      alive_token     = make_ref<bool>(true);
        SceneManager*  bound_scene_mgr = nullptr;
    };

    /**
     * @brief Recursive snapshot node used by editor entity Cut/Copy/Paste actions.
     */
    struct EntityClipboardNode
    {
        TruthID                     truth_id = INVALID_TRUTH_ID;
        String                      name;
        Vector<ComponentSnapshot>   components;
        Vector<EntityClipboardNode> children;
    };

    /**
     * @brief Snapshot of an additive SceneInstance root captured across Play/Stop.
     */
    struct AdditiveSceneSnapshot
    {
        SceneInstanceID     instance_id           = INVALID_SCENE_INSTANCE;
        bool                parented_to_active    = false;
        EntityClipboardNode root_subtree          = {};
    };

    /**
     * @brief Full scene snapshot captured on Play entry and restored on Stop.
     */
    struct ScenePlaySnapshot
    {
        bool                          active                  = false;
        bool                          was_dirty               = false;
        Vector<EntityClipboardNode>   root_children           = {};
        Vector<AdditiveSceneSnapshot> additive_scenes         = {};
        Vector<EntityClipboardNode>   orphan_roots            = {};
        Vector<TruthID>               selected_truth_ids      = {};
        TruthID                       preview_camera_truth_id = INVALID_TRUTH_ID;
    };

    /**
     * @brief Editor-local entity clipboard storing deep snapshots of copied or cut entity subtrees.
     */
    struct EditorClipboard
    {
    public:
        void set(Vector<EntityClipboardNode> nodes, Vector<Entity> sources = {})
        {
            roots           = std::move(nodes);
            source_entities = std::move(sources);
        }

        void clear()
        {
            roots.clear();
            source_entities.clear();
        }

        bool has_data() const { return !roots.empty(); }
        auto get_roots() const -> const Vector<EntityClipboardNode>& { return roots; }
        auto get_source_entities() const -> const Vector<Entity>& { return source_entities; }

    private:
        Vector<EntityClipboardNode> roots;
        Vector<Entity>              source_entities;
    };

    // --- selection & parent resolution helpers ---

    SceneNode      resolve_active_root(AppContext& context);
    SceneNode      resolve_target_parent(AppContext& context, SceneNode explicit_parent = {});
    Entity         get_selected_entity(AppContext& context);
    Vector<Entity> get_selected_entities(AppContext& context);
    Vector<Entity> filter_top_level_entities(const World& world, View<Entity> entities);
    bool           is_editable_entity(AppContext& context, Entity entity);
    void           select_entity(AppContext& context, Entity entity);
    void           select_entities(AppContext& context, View<Entity> entities);
    void           select_all_entities(AppContext& context);
    void           clear_selection(AppContext& context);

    // --- shared entity creation & model spawning helpers ---

    Entity create_empty_entity(AppContext& context, SceneNode parent = {});
    Entity create_camera_entity(AppContext& context, SceneNode parent = {});
    Entity create_directional_light_entity(AppContext& context, SceneNode parent = {});
    Entity create_sun_entity(AppContext& context, SceneNode parent = {});
    Entity create_point_light_entity(AppContext& context, SceneNode parent = {});
    Entity create_spot_light_entity(AppContext& context, SceneNode parent = {});
    Entity create_primitive_entity(AppContext& context, PrimitiveMeshKind kind, SceneNode parent = {});
    Entity spawn_model_asset(AppContext& context, StringView asset_path, SceneNode parent = {});

    // --- shared entity edit actions (multi-selection aware) ---

    Entity duplicate_entity_action(AppContext& context, Entity entity = entt::null);
    bool   delete_entity_action(AppContext& context, Entity entity = entt::null);
    bool   copy_entity_action(AppContext& context, Entity entity = entt::null);
    bool   cut_entity_action(AppContext& context, Entity entity = entt::null);
    Entity paste_entity_action(AppContext& context);

    // --- hierarchy reparenting, reordering & camera focus ---

    bool is_ancestor_of(const World& world, Entity potential_ancestor, Entity node);
    bool can_reparent_entity(AppContext& context, Entity entity, SceneNode new_parent);
    bool reparent_entities_action(AppContext& context, View<Entity> entities, SceneNode new_parent, Optional<usize> insert_index = std::nullopt);
    bool focus_camera_on_entity(AppContext& context, Entity entity);
    bool focus_camera_on_selection(AppContext& context);
    bool align_camera_to_view(AppContext& context);
    bool align_view_to_selected(AppContext& context);

    // --- play-mode scene snapshot helpers ---

    ScenePlaySnapshot capture_play_snapshot(AppContext& context, Entity preview_camera = entt::null);
    bool              restore_play_snapshot(AppContext& context, const ScenePlaySnapshot& snapshot, Entity* out_preview_camera = nullptr);

    // --- shared scene open / reload helpers ---

    bool open_scene_with_confirm(AppContext& context, const Path& vpath);
    bool reload_active_scene(AppContext& context);
    void ensure_simulation_stopped(AppContext& context);

} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_ACTIONS_H
