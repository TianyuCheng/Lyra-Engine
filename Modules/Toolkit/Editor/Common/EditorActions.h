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
        bool show_scene     = true;
        bool show_hierarchy = true;
        bool show_inspector = true;
        bool show_assets    = true;
        bool show_console   = true;

        void show_all()
        {
            show_scene     = true;
            show_hierarchy = true;
            show_inspector = true;
            show_assets    = true;
            show_console   = true;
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
     * @brief Recursive snapshot node used by editor entity Cut/Copy/Paste and Duplicate actions.
     */
    struct EntityClipboardNode
    {
        String                      name;
        Vector<ComponentSnapshot>   components;
        Vector<EntityClipboardNode> children;
    };

    /**
     * @brief Editor-local entity clipboard storing a deep snapshot of a copied or cut entity subtree.
     */
    struct EditorClipboard
    {
    public:
        void set(EntityClipboardNode node, Entity source = entt::null)
        {
            root          = std::move(node);
            source_entity = source;
        }

        void clear()
        {
            root.reset();
            source_entity = entt::null;
        }

        bool has_data() const { return root.has_value(); }
        auto get_root() const -> const Optional<EntityClipboardNode>& { return root; }
        auto get_source_entity() const -> Entity { return source_entity; }

    private:
        Optional<EntityClipboardNode> root;
        Entity                        source_entity = entt::null;
    };

    // --- selection & parent resolution helpers ---

    SceneNode resolve_active_root(AppContext& context);
    SceneNode resolve_target_parent(AppContext& context, SceneNode explicit_parent = {});
    Entity    get_selected_entity(AppContext& context);
    bool      is_editable_entity(AppContext& context, Entity entity);
    void      select_entity(AppContext& context, Entity entity);
    void      clear_selection(AppContext& context);

    // --- shared entity creation & model spawning helpers ---

    Entity create_empty_entity(AppContext& context, SceneNode parent = {});
    Entity create_camera_entity(AppContext& context, SceneNode parent = {});
    Entity create_directional_light_entity(AppContext& context, SceneNode parent = {});
    Entity create_sun_entity(AppContext& context, SceneNode parent = {});
    Entity create_point_light_entity(AppContext& context, SceneNode parent = {});
    Entity create_spot_light_entity(AppContext& context, SceneNode parent = {});
    Entity create_primitive_entity(AppContext& context, PrimitiveMeshKind kind, SceneNode parent = {});
    Entity spawn_model_asset(AppContext& context, StringView asset_path, SceneNode parent = {});

    // --- shared entity edit actions ---

    Entity duplicate_entity_action(AppContext& context, Entity entity = entt::null);
    bool   delete_entity_action(AppContext& context, Entity entity = entt::null);
    bool   copy_entity_action(AppContext& context, Entity entity = entt::null);
    bool   cut_entity_action(AppContext& context, Entity entity = entt::null);
    Entity paste_entity_action(AppContext& context);

    // --- shared scene open / reload helpers ---

    bool open_scene_with_confirm(AppContext& context, const Path& vpath);
    bool reload_active_scene(AppContext& context);

} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_ACTIONS_H
