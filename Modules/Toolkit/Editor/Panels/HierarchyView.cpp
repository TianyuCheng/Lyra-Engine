#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/Utilities/Logger.h>

// local imports
#include "HierarchyView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorActions.h"
#include "Common/EditorCommands.h"

#define LYRA_TREE_VIEW_WINDOW_NAME (LYRA_ICON_TREE " Hierarchy")

using namespace lyra;

struct ParsedSearchQuery
{
    Vector<String> name_tokens;
    Vector<String> type_tokens;

    bool empty() const { return name_tokens.empty() && type_tokens.empty(); }
};

struct DeferredReparent
{
    Vector<Entity>  entities;
    SceneNode       new_parent;
    Optional<usize> insert_index;
};

struct NodeRenderContext
{
    HierarchyView&                       view;
    World&                               world;
    SceneTree&                           hierarchy;
    SceneTree::NodeIndex&                selected_node;
    AppContext&                          context;
    const ParsedSearchQuery&             query;
    const HashSet<SceneTree::NodeIndex>* visible_search_nodes;
    const ScriptLayer*                   scripting;
    Entity&                              entity_to_delete;
    Entity&                              entity_to_duplicate;
    Entity&                              entity_to_delete_children;
    Optional<DeferredReparent>&          deferred_reparent;
    SceneManager*                        scene_mgr;
    EditorTruth*                         truth;
    HierarchyView::Selection&            selection;
    Vector<Entity>&                      visible_order;
    const Vector<Entity>&                prev_visible_order;
    const Vector<Entity>&                auto_expand_ancestors;
    Entity&                              pending_reveal_entity;
    int                                  expand_mode; // 0 = none, 1 = expand all, 2 = collapse all
};

static String to_lower_copy(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static ParsedSearchQuery parse_search_query(StringView filter)
{
    ParsedSearchQuery parsed;
    String            lower = to_lower_copy(filter);
    usize             i     = 0;
    while (i < lower.size()) {
        while (i < lower.size() && std::isspace(static_cast<unsigned char>(lower[i]))) {
            ++i;
        }
        usize start = i;
        while (i < lower.size() && !std::isspace(static_cast<unsigned char>(lower[i]))) {
            ++i;
        }
        if (i <= start) {
            continue;
        }
        String token = lower.substr(start, i - start);
        if (token.size() > 2 && token[0] == 't' && token[1] == ':') {
            parsed.type_tokens.push_back(token.substr(2));
        } else {
            parsed.name_tokens.push_back(std::move(token));
        }
    }
    return parsed;
}

static String get_node_label(const World& world, Entity entity)
{
    if (world.any_of<NodeName>(entity)) {
        return world.get_component<NodeName>(entity).name;
    }
    return "Node " + std::to_string(static_cast<uint>(entity));
}

static bool entity_matches_type_token(
    const World&         world,
    Entity               entity,
    StringView           type_token,
    const ScriptLayer*   scripting,
    const HierarchyView* view)
{
    if (type_token == "light") {
        return world.any_of<DirectionalLight, PointLight, SpotLight, Sun, SkyLight>(entity);
    }
    if (type_token == "directionallight" || type_token == "dirlight") {
        return world.any_of<DirectionalLight>(entity);
    }
    if (type_token == "pointlight") {
        return world.any_of<PointLight>(entity);
    }
    if (type_token == "spotlight") {
        return world.any_of<SpotLight>(entity);
    }
    if (type_token == "skylight") {
        return world.any_of<SkyLight>(entity);
    }
    if (type_token == "sun") {
        return world.any_of<Sun>(entity);
    }
    if (type_token == "camera") {
        return world.any_of<Camera>(entity);
    }
    if (type_token == "mesh") {
        return world.any_of<Mesh, SkinnedMesh>(entity);
    }
    if (type_token == "skinnedmesh") {
        return world.any_of<SkinnedMesh>(entity);
    }
    if (type_token == "splat" || type_token == "gaussiansplat") {
        return world.any_of<GaussianSplatComponent>(entity);
    }
    if (type_token == "sdf" || type_token == "sdfvolume") {
        return world.any_of<SDFVolume>(entity);
    }
    if (type_token == "volume" || type_token == "volumemedium" || type_token == "fog") {
        return world.any_of<VolumeMedium>(entity);
    }
    if (type_token == "cloud" || type_token == "cloudscape") {
        return world.any_of<Cloudscape>(entity);
    }
    if (type_token == "water" || type_token == "ocean" || type_token == "oceansurface") {
        return world.any_of<OceanSurface>(entity);
    }
    if (type_token == "audio" || type_token == "audiosource") {
        return world.any_of<AudioSourceComponent, AudioListenerComponent>(entity);
    }
    if (type_token == "physics" || type_token == "rigidbody") {
        return world.any_of<RigidBodyComponent>(entity);
    }
    if (type_token == "collider") {
        return world.any_of<ColliderComponent>(entity);
    }
    if (type_token == "hidden" && view) {
        return view->is_entity_hidden(world, entity);
    }
    if (type_token == "locked" && view) {
        return view->is_entity_locked(world, entity);
    }

    if (scripting) {
        for (const auto& desc : scripting->get_components()) {
            if (!desc.has_component || !desc.has_component(world, SceneNode(entity))) {
                continue;
            }
            if (desc.name && to_lower_copy(desc.name).find(type_token) != String::npos) {
                return true;
            }
            if (desc.display_name && to_lower_copy(desc.display_name).find(type_token) != String::npos) {
                return true;
            }
        }
    }
    return false;
}

static bool entity_matches_parsed_query(
    const World&             world,
    Entity                   entity,
    const ParsedSearchQuery& query,
    const ScriptLayer*       scripting,
    const HierarchyView*     view)
{
    if (query.empty()) {
        return true;
    }

    if (!query.name_tokens.empty()) {
        String name_lower = to_lower_copy(get_node_label(world, entity));
        for (const auto& tok : query.name_tokens) {
            if (name_lower.find(tok) == String::npos) {
                return false;
            }
        }
    }

    for (const auto& ttok : query.type_tokens) {
        if (!entity_matches_type_token(world, entity, ttok, scripting, view)) {
            return false;
        }
    }
    return true;
}

static usize find_sibling_slot(const World& world, Entity parent, Entity child)
{
    auto children = world.registry.try_get<Children>(parent);
    if (!children) {
        return 0;
    }
    for (usize i = 0; i < children->nodes.size(); ++i) {
        if (children->nodes[i].entity == child) {
            return i;
        }
    }
    return children->nodes.size();
}

static bool subtree_matches_query(
    const World&             world,
    const SceneTree&         hierarchy,
    SceneTree::NodeIndex     node_idx,
    const ParsedSearchQuery& query,
    const ScriptLayer*       scripting,
    const HierarchyView*     view)
{
    if (query.empty()) {
        return true;
    }

    const auto& node = hierarchy.at(node_idx);
    if (entity_matches_parsed_query(world, node.entity, query, scripting, view)) {
        return true;
    }

    SceneTree::NodeIndex child_idx = node.first_child;
    while (child_idx != SceneTree::INVALID_NODE) {
        if (subtree_matches_query(world, hierarchy, child_idx, query, scripting, view)) {
            return true;
        }
        child_idx = hierarchy.at(child_idx).next_sibling;
    }
    return false;
}

static void collect_subtree_entities(const World& world, Entity root, Vector<Entity>& out)
{
    if (root == entt::null || !world.registry.valid(root)) {
        return;
    }
    out.push_back(root);
    if (auto children = world.registry.try_get<Children>(root)) {
        for (auto child : children->nodes) {
            collect_subtree_entities(world, child.entity, out);
        }
    }
}

static Vector<Entity> collect_ancestors(const World& world, Entity entity)
{
    Vector<Entity> out;
    if (entity == entt::null || !world.registry.valid(entity)) {
        return out;
    }
    Entity cursor = entity;
    while (auto p = world.registry.try_get<Parent>(cursor)) {
        Entity pe = p->node.entity;
        if (pe == entt::null || !world.registry.valid(pe) || pe == cursor) {
            break;
        }
        out.push_back(pe);
        cursor = pe;
    }
    return out;
}

static Vector<Entity> collect_drag_entities(AppContext& context, Entity dragged_entity)
{
    auto sel = context.services.try_get<HierarchyView::Selection*>();
    if (sel && sel->contains(dragged_entity) && sel->count() > 1) {
        return get_selected_entities(context);
    }
    if (is_editable_entity(context, dragged_entity)) {
        return {dragged_entity};
    }
    return {};
}

static void render_create_menu(AppContext& context, SceneNode target_parent, CString empty_label)
{
    ui::menu(LYRA_ICON_NODE " Create", [&]() {
        ui::menu_item(empty_label, [&]() {
            (void)create_empty_entity(context, target_parent);
        });
        ui::menu_item(LYRA_ICON_CAMERA " Camera", [&]() {
            (void)create_camera_entity(context, target_parent);
        });
        ui::menu(LYRA_ICON_LIGHT " Light", [&]() {
            ui::menu_item(LYRA_ICON_SUN " Sun", [&]() {
                (void)create_sun_entity(context, target_parent);
            });
            ui::menu_item(LYRA_ICON_DIRECTIONAL_LIGHT " Directional Light", [&]() {
                (void)create_directional_light_entity(context, target_parent);
            });
            ui::menu_item(LYRA_ICON_LIGHT " Point Light", [&]() {
                (void)create_point_light_entity(context, target_parent);
            });
            ui::menu_item(LYRA_ICON_LIGHT " Spot Light", [&]() {
                (void)create_spot_light_entity(context, target_parent);
            });
        });
        ui::menu(LYRA_ICON_MESH " 3D Object", [&]() {
            ui::menu_item(LYRA_ICON_MESH " Cube", [&]() {
                (void)create_primitive_entity(context, PrimitiveMeshKind::CUBE, target_parent);
            });
            ui::menu_item(LYRA_ICON_MESH " Sphere", [&]() {
                (void)create_primitive_entity(context, PrimitiveMeshKind::SPHERE, target_parent);
            });
            ui::menu_item(LYRA_ICON_MESH " Plane", [&]() {
                (void)create_primitive_entity(context, PrimitiveMeshKind::PLANE, target_parent);
            });
            ui::menu_item(LYRA_ICON_MESH " Cylinder", [&]() {
                (void)create_primitive_entity(context, PrimitiveMeshKind::CYLINDER, target_parent);
            });
            ui::menu_item(LYRA_ICON_MESH " Icosphere", [&]() {
                (void)create_primitive_entity(context, PrimitiveMeshKind::ICOSPHERE, target_parent);
            });
        });
    });
}

static void render_node(const NodeRenderContext& ctx, SceneTree::NodeIndex node_idx)
{
    auto&       world     = ctx.world;
    auto&       hierarchy = ctx.hierarchy;
    const auto& node      = hierarchy.at(node_idx);
    const auto  entity    = node.entity;

    bool is_leaf = (node.first_child == SceneTree::INVALID_NODE);

    // prune any branch whose node and descendants do not match the cached search visibility set (S2)
    if (!ctx.query.empty()) {
        if (ctx.visible_search_nodes) {
            if (!ctx.visible_search_nodes->contains(node_idx)) {
                return;
            }
        } else if (!subtree_matches_query(world, hierarchy, node_idx, ctx.query, ctx.scripting, &ctx.view)) {
            return;
        }
    }

    ctx.visible_order.push_back(entity);

    bool   is_hidden = ctx.view.is_entity_hidden(world, entity);
    bool   is_locked = ctx.view.is_entity_locked(world, entity);
    String label_str = get_node_label(world, entity);
    if (is_hidden && is_locked) {
        label_str += "  [H,L]";
    } else if (is_hidden) {
        label_str += "  [H]";
    } else if (is_locked) {
        label_str += "  [L]";
    }
    const char* label = label_str.c_str();

    // determine icon
    CString icon = "";
    if (world.any_of<Camera>(entity)) {
        icon = LYRA_ICON_CAMERA;
    } else if (world.any_of<Sun>(entity)) {
        icon = LYRA_ICON_SUN;
    } else if (world.any_of<DirectionalLight>(entity)) {
        icon = LYRA_ICON_DIRECTIONAL_LIGHT;
    } else if (world.any_of<PointLight, SpotLight>(entity)) {
        icon = LYRA_ICON_LIGHT;
    } else if (!is_leaf) {
        icon = LYRA_ICON_GROUP;
    } else {
        icon = LYRA_ICON_NODE;
    }

    bool is_selected = ctx.selection.contains(entity);
    auto on_select   = [&]() {
        if (ui::is_key_down(KeyButton::SHIFT) && ctx.selection.anchor != entt::null) {
            const auto& order = !ctx.prev_visible_order.empty() ? ctx.prev_visible_order : ctx.visible_order;
            ctx.selection.select_range(order, entity);
        } else if (ui::is_key_down(KeyButton::CTRL)) {
            ctx.selection.toggle(entity);
        } else {
            ctx.selection.select_only(entity);
        }
        ctx.selected_node = (ctx.selection.node.entity != entt::null)
                                ? hierarchy.find_node(ctx.selection.node.entity)
                                : SceneTree::INVALID_NODE;
    };

    auto on_item_context = [&]() {
        ui::item_context_menu([&]() {
            if (!ctx.selection.contains(entity)) {
                ctx.selection.select_only(entity);
                ctx.selected_node = node_idx;
            }
            bool multi = ctx.selection.count() > 1;

            render_create_menu(ctx.context, SceneNode(entity), LYRA_ICON_NODE " Empty Child");

            ui::separator();

            ui::menu_item(LYRA_ICON_DELETE " Cut", LYRA_EDITOR_MOD_LABEL "+X", [&]() {
                (void)cut_entity_action(ctx.context, multi ? entt::null : entity);
            });
            ui::menu_item(LYRA_ICON_NEW_FILE " Copy", LYRA_EDITOR_MOD_LABEL "+C", [&]() {
                (void)copy_entity_action(ctx.context, multi ? entt::null : entity);
            });
            auto clipboard = ctx.context.services.try_get<EditorClipboard*>();
            ui::menu_item(LYRA_ICON_NEW_FILE " Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                ctx.selection.select_only(entity);
                (void)paste_entity_action(ctx.context);
            },
                clipboard && clipboard->has_data());

            ui::separator();

            ui::menu_item(LYRA_ICON_NEW_FILE " Duplicate", LYRA_EDITOR_MOD_LABEL "+D", [&]() {
                ctx.entity_to_duplicate = multi ? entt::null : entity;
                if (multi) {
                    (void)duplicate_entity_action(ctx.context);
                }
            });

            ui::menu_item(LYRA_ICON_RENAME " Rename", "F2", [&]() {
                (void)request_rename_entity(ctx.context, entity);
            });

            ui::separator();

            bool explicitly_hidden = ctx.view.is_entity_explicitly_hidden(entity);
            bool explicitly_locked = ctx.view.is_entity_explicitly_locked(entity);
            ui::menu_item(explicitly_hidden ? "Show Entity" : "Hide Entity", [&]() {
                if (multi) {
                    for (Entity e : get_selected_entities(ctx.context)) {
                        ctx.view.set_entity_hidden(world, e, !explicitly_hidden);
                    }
                } else {
                    ctx.view.set_entity_hidden(world, entity, !explicitly_hidden);
                }
            });
            ui::menu_item(explicitly_locked ? "Unlock Picking" : "Lock Picking", [&]() {
                if (multi) {
                    for (Entity e : get_selected_entities(ctx.context)) {
                        ctx.view.set_entity_locked(e, !explicitly_locked);
                    }
                } else {
                    ctx.view.set_entity_locked(entity, !explicitly_locked);
                }
            });

            ui::separator();

            bool has_parent = world.any_of<Parent>(entity);
            if (has_parent) {
                ui::menu_item(LYRA_ICON_TREE " Unparent to Root", [&]() {
                    Vector<Entity> targets = multi ? get_selected_entities(ctx.context) : Vector<Entity>{entity};
                    ctx.deferred_reparent  = DeferredReparent{
                        .entities     = std::move(targets),
                        .new_parent   = resolve_active_root(ctx.context),
                        .insert_index = std::nullopt,
                    };
                });
            }

            bool has_children = world.any_of<Children>(entity) && !world.get_component<Children>(entity).nodes.empty();
            if (has_children) {
                ui::menu_item(LYRA_ICON_DELETE " Delete Children", [&]() {
                    ctx.entity_to_delete_children = entity;
                });
            }

            ui::separator();

            ui::menu_item(LYRA_ICON_DELETE " Delete", "Del", [&]() {
                if (multi) {
                    (void)delete_entity_action(ctx.context);
                } else {
                    ctx.entity_to_delete = entity;
                }
            });
        });
    };

    auto handle_drag_and_drop = [&]() {
        // drag source for entity reparenting & sibling reordering
        if (is_editable_entity(ctx.context, entity)) {
            Entity payload = entity;
            ui::drag_drop_source("LYRA_ENTITY_DRAG", &payload, sizeof(Entity), [&]() {
                if (ctx.selection.contains(entity) && ctx.selection.count() > 1) {
                    String preview = std::to_string(ctx.selection.count()) + " Entities";
                    ui::label(preview.c_str());
                } else {
                    ui::label(label);
                }
            });
        }

        // drop target for entity reparenting / sibling reordering
        ui::drag_drop_target("LYRA_ENTITY_DRAG", [&](const void* data, usize size) {
            if (size != sizeof(Entity)) {
                return;
            }
            Entity         dragged = *static_cast<const Entity*>(data);
            Vector<Entity> targets = collect_drag_entities(ctx.context, dragged);
            if (targets.empty()) {
                return;
            }

            Vector2 item_min = ui::get_item_rect_min();
            Vector2 item_max = ui::get_item_rect_max();
            float   height   = std::max(item_max.y - item_min.y, 1.0f);
            float   rel_y    = (ui::get_mouse_pos().y - item_min.y) / height;

            SceneNode parent_node{};
            if (auto p = world.registry.try_get<Parent>(entity)) {
                parent_node = p->node;
            } else {
                parent_node = resolve_active_root(ctx.context);
            }

            if (rel_y < 0.25f && parent_node.entity != entt::null) {
                // drop above: reorder before this sibling
                usize slot            = find_sibling_slot(world, parent_node.entity, entity);
                ctx.deferred_reparent = DeferredReparent{
                    .entities     = std::move(targets),
                    .new_parent   = parent_node,
                    .insert_index = slot,
                };
            } else if (rel_y > 0.75f && parent_node.entity != entt::null) {
                // drop below: reorder after this sibling
                usize slot            = find_sibling_slot(world, parent_node.entity, entity);
                ctx.deferred_reparent = DeferredReparent{
                    .entities     = std::move(targets),
                    .new_parent   = parent_node,
                    .insert_index = slot + 1,
                };
            } else {
                // drop on middle: reparent as child of this entity
                ctx.deferred_reparent = DeferredReparent{
                    .entities     = std::move(targets),
                    .new_parent   = SceneNode(entity),
                    .insert_index = std::nullopt,
                };
            }
        });

        // drop target for model assets
        ui::drag_drop_target("LYRA_ASSET_MODEL", [&](const void* data, usize) {
            auto path_cstr = static_cast<CString>(data);
            (void)spawn_model_asset(ctx.context, path_cstr, SceneNode(entity));
        });
    };

    ui::TreeItemDescriptor desc;
    desc.id          = static_cast<ulong>(entity) + 1;
    desc.label       = label;
    desc.icon        = icon;
    desc.is_selected = is_selected;

    bool should_auto_expand = std::find(ctx.auto_expand_ancestors.begin(), ctx.auto_expand_ancestors.end(), entity) != ctx.auto_expand_ancestors.end();
    if (is_leaf) {
        desc.flags |= ui::TreeNodeFlag::Leaf;
    } else if (ctx.expand_mode == 1 || should_auto_expand || !ctx.query.empty()) {
        desc.flags |= ui::TreeNodeFlag::ForceOpen;
    } else if (ctx.expand_mode == 2) {
        desc.flags |= ui::TreeNodeFlag::ForceClose;
    }

    auto on_header = [&]() {
        if (ctx.pending_reveal_entity == entity) {
            ui::scroll_to_here(0.5f);
            ctx.pending_reveal_entity = entt::null;
        }
        handle_drag_and_drop();
        on_item_context();
    };

    auto res = is_leaf ? ui::tree_node(desc) : ui::tree_node(desc, on_header, [&]() {
        SceneTree::NodeIndex child_idx = node.first_child;
        while (child_idx != SceneTree::INVALID_NODE) {
            render_node(ctx, child_idx);
            child_idx = hierarchy.at(child_idx).next_sibling;
        }
    });

    if (is_leaf) {
        on_header();
    }

    if (res.is_clicked) {
        on_select();
    }
    if (res.is_double_clicked) {
        (void)focus_camera_on_entity(ctx.context, entity);
    }
}

// -----------------------------------------------------------------------------
// HierarchyView::Selection
// -----------------------------------------------------------------------------

bool HierarchyView::Selection::empty() const
{
    return entities.empty() && node.entity == entt::null;
}

usize HierarchyView::Selection::count() const
{
    if (!entities.empty()) {
        return entities.size();
    }
    return (node.entity != entt::null) ? 1 : 0;
}

bool HierarchyView::Selection::contains(Entity entity) const
{
    if (entity == entt::null) {
        return false;
    }
    if (!entities.empty()) {
        return std::find(entities.begin(), entities.end(), entity) != entities.end();
    }
    return node.entity == entity;
}

void HierarchyView::Selection::clear()
{
    node = SceneNode{};
    entities.clear();
    anchor              = entt::null;
    last_synced_primary = entt::null;
}

void HierarchyView::Selection::select_only(Entity entity)
{
    entities.clear();
    if (entity != entt::null) {
        entities.push_back(entity);
        node   = SceneNode(entity);
        anchor = entity;
    } else {
        node   = SceneNode{};
        anchor = entt::null;
    }
    last_synced_primary = node.entity;
}

void HierarchyView::Selection::select_many(View<Entity> list)
{
    entities.clear();
    entities.reserve(list.size());
    for (Entity e : list) {
        if (e != entt::null && std::find(entities.begin(), entities.end(), e) == entities.end()) {
            entities.push_back(e);
        }
    }
    if (entities.empty()) {
        node   = SceneNode{};
        anchor = entt::null;
    } else {
        node   = SceneNode(entities.back());
        anchor = entities.front();
    }
    last_synced_primary = node.entity;
}

void HierarchyView::Selection::add(Entity entity)
{
    if (entity == entt::null) {
        return;
    }
    if (std::find(entities.begin(), entities.end(), entity) == entities.end()) {
        entities.push_back(entity);
    }
    node = SceneNode(entity);
    if (anchor == entt::null) {
        anchor = entity;
    }
    last_synced_primary = node.entity;
}

void HierarchyView::Selection::remove(Entity entity)
{
    if (entity == entt::null) {
        return;
    }
    entities.erase(std::remove(entities.begin(), entities.end(), entity), entities.end());
    if (entities.empty()) {
        node   = SceneNode{};
        anchor = entt::null;
    } else if (node.entity == entity) {
        node = SceneNode(entities.back());
    }
    if (anchor == entity) {
        anchor = entities.empty() ? entt::null : entities.back();
    }
    last_synced_primary = node.entity;
}

void HierarchyView::Selection::toggle(Entity entity)
{
    if (entity == entt::null) {
        return;
    }
    if (contains(entity)) {
        remove(entity);
    } else {
        add(entity);
    }
}

void HierarchyView::Selection::select_range(View<Entity> visible_order, Entity target)
{
    if (target == entt::null) {
        return;
    }
    if (anchor == entt::null || visible_order.empty()) {
        select_only(target);
        return;
    }

    auto it_a = std::find(visible_order.begin(), visible_order.end(), anchor);
    auto it_b = std::find(visible_order.begin(), visible_order.end(), target);
    if (it_a == visible_order.end() || it_b == visible_order.end()) {
        select_only(target);
        return;
    }

    if (it_a > it_b) {
        std::swap(it_a, it_b);
    }

    Entity saved_anchor = anchor;
    entities.clear();
    for (auto it = it_a; it <= it_b; ++it) {
        if (*it != entt::null) {
            entities.push_back(*it);
        }
    }
    node                = SceneNode(target);
    anchor              = saved_anchor;
    last_synced_primary = node.entity;
}

void HierarchyView::Selection::sync_with_world(const World& world)
{
    // support callers that assign selection.node directly
    if (node.entity != last_synced_primary) {
        if (node.entity == entt::null) {
            clear();
            return;
        }
        select_only(node.entity);
    }

    // prune destroyed entities
    entities.erase(
        std::remove_if(entities.begin(), entities.end(), [&](Entity e) {
            return e == entt::null || !world.registry.valid(e);
        }),
        entities.end());

    if (node.entity != entt::null && !world.registry.valid(node.entity)) {
        node = entities.empty() ? SceneNode{} : SceneNode(entities.back());
    }
    if (entities.empty() && node.entity != entt::null) {
        entities.push_back(node.entity);
    }
    if (anchor != entt::null && !world.registry.valid(anchor)) {
        anchor = entities.empty() ? entt::null : entities.front();
    }
    last_synced_primary = node.entity;
}

// -----------------------------------------------------------------------------
// HierarchyView
// -----------------------------------------------------------------------------

bool HierarchyView::subtree_matches_filter(
    const World&         world,
    const SceneTree&     hierarchy,
    SceneTree::NodeIndex node_idx,
    StringView           filter,
    const ScriptLayer*   scripting)
{
    ParsedSearchQuery query = parse_search_query(filter);
    return subtree_matches_query(world, hierarchy, node_idx, query, scripting, nullptr);
}

void HierarchyView::set_search_filter(StringView filter)
{
    usize n = std::min(filter.size(), sizeof(search_filter) - 1);
    if (n > 0) {
        std::memcpy(search_filter, filter.data(), n);
    }
    search_filter[n] = '\0';
}

bool HierarchyView::entity_matches_filter(const World& world, Entity entity, StringView filter, const ScriptLayer* scripting) const
{
    ParsedSearchQuery query = parse_search_query(filter);
    return entity_matches_parsed_query(world, entity, query, scripting, this);
}

void HierarchyView::refresh_search_cache(World& world, const SceneTree& hierarchy, StringView filter_text, const ScriptLayer* scripting)
{
    if (filter_text.empty()) {
        search_cache.query_text.clear();
        search_cache.visible_nodes.clear();
        search_cache.tree_revision    = hierarchy.get_revision();
        search_cache.state_revision   = filter_state_revision;
        search_cache.last_visit_count = 0;
        return;
    }

    if (scripting && tracked_descriptors != scripting->get_components().size()) {
        for (const auto& desc : scripting->get_components()) {
            if (desc.track_composition) desc.track_composition(world);
        }
        tracked_descriptors = scripting->get_components().size();
        ++filter_state_revision;
    }
    const auto composition = world.registry.ctx().get<World::CompositionRevision>().value;
    const auto tree_rev    = hierarchy.get_revision();
    if (search_cache.query_text == filter_text &&
        search_cache.composition_revision == composition &&
        search_cache.tree_revision == tree_rev &&
        search_cache.state_revision == filter_state_revision) {
        search_cache.last_visit_count = 0;
        return;
    }

    search_cache.composition_revision = composition;
    search_cache.query_text           = String(filter_text);
    search_cache.tree_revision        = tree_rev;
    search_cache.state_revision       = filter_state_revision;
    search_cache.visible_nodes.clear();
    search_cache.last_visit_count = 0;

    ParsedSearchQuery parsed = parse_search_query(filter_text);
    if (parsed.empty()) {
        return;
    }

    // Single post-order DFS over the hierarchy: O(N) total instead of O(N^2) per-ancestor re-traversal (S2).
    auto dfs = [&](auto& self, SceneTree::NodeIndex node_idx) -> bool {
        ++search_cache.last_visit_count;
        ++search_cache.total_visit_count;

        const auto& node         = hierarchy.at(node_idx);
        bool        self_matches = entity_matches_parsed_query(world, node.entity, parsed, scripting, this);
        bool        any_child    = false;
        for (SceneTree::NodeIndex c = node.first_child; c != SceneTree::INVALID_NODE; c = hierarchy.at(c).next_sibling) {
            if (self(self, c)) {
                any_child = true;
            }
        }
        if (self_matches || any_child) {
            search_cache.visible_nodes.insert(node_idx);
            return true;
        }
        return false;
    };

    for (SceneTree::NodeIndex root_idx : hierarchy) {
        (void)dfs(dfs, root_idx);
    }
}

HierarchyView::HierarchyView()
{
    // do nothing
}

HierarchyView::~HierarchyView()
{
    unbind_world_observers();
}

void HierarchyView::bind_world_observers(World& world)
{
    if (bound_world == &world && !bound_world_token.expired()) {
        return;
    }

    unbind_world_observers();
    bound_world         = &world;
    bound_world_token   = world.lifetime_token;
    tracked_descriptors = 0;
    ++filter_state_revision;
    // Built-in filters also work when the scripting layer is absent.
    world.track_composition<Camera, DirectionalLight, PointLight, SpotLight, Sun, SkyLight,
        Mesh, SkinnedMesh, GaussianSplatComponent, SDFVolume, VolumeMedium,
        Cloudscape, OceanSurface, AudioSourceComponent, AudioListenerComponent,
        RigidBodyComponent, ColliderComponent>();

    world_connections.push_back(world.registry.on_construct<Parent>().connect<&HierarchyView::on_hierarchy_parent_changed>(this));
    world_connections.push_back(world.registry.on_update<Parent>().connect<&HierarchyView::on_hierarchy_parent_changed>(this));
    world_connections.push_back(world.registry.on_destroy<Parent>().connect<&HierarchyView::on_hierarchy_parent_destroyed>(this));
    world_connections.push_back(world.registry.on_destroy<TransformLocal>().connect<&HierarchyView::on_entity_destroyed>(this));
    world_connections.push_back(world.registry.on_construct<NodeName>().connect<&HierarchyView::on_node_name_changed>(this));
    world_connections.push_back(world.registry.on_update<NodeName>().connect<&HierarchyView::on_node_name_changed>(this));
}

void HierarchyView::unbind_world_observers()
{
    if (bound_world && !bound_world_token.expired()) {
        for (auto& conn : world_connections) {
            conn.release();
        }
    }
    world_connections.clear();
    bound_world = nullptr;
    bound_world_token.reset();
}

void HierarchyView::on_hierarchy_parent_changed(Registry&, Entity entity)
{
    ++filter_state_revision;
    if (!bound_world || !bound_render_world || hidden_entities.empty()) {
        return;
    }
    if (entity != entt::null && bound_world->registry.valid(entity)) {
        reconcile_subtree_visibility(*bound_world, entity, false);
    }
}

void HierarchyView::on_hierarchy_parent_destroyed(Registry&, Entity entity)
{
    ++filter_state_revision;
    if (!bound_world || !bound_render_world || hidden_entities.empty()) {
        return;
    }
    // EnTT invokes on_destroy<Parent> while Parent is still attached; compute detached visibility explicitly (M3).
    if (entity != entt::null && bound_world->registry.valid(entity)) {
        reconcile_subtree_visibility(*bound_world, entity, true);
    }
}

void HierarchyView::on_entity_destroyed(Registry&, Entity entity)
{
    ++filter_state_revision;
    hidden_entities.erase(entity);
    locked_entities.erase(entity);
    if (bound_render_world) {
        bound_render_world->set_editor_entity_hidden(entity, false);
    }
}

void HierarchyView::on_node_name_changed(Registry&, Entity)
{
    ++filter_state_revision;
}

void HierarchyView::bind(Application& app)
{
    app.get_services().add<HierarchyView*>(this);
    app.get_services().add<HierarchyView::Selection*>(&current_selection);
    bound_render_world = app.get_services().try_get<RenderWorld*>();
    if (auto world = app.get_services().try_get<World*>()) {
        bind_world_observers(*world);
    }
    app.bind<AppEvent::UPDATE, &HierarchyView::update>(*this);
}

void HierarchyView::expand_all()
{
    expand_request = ExpandRequest::EXPAND_ALL;
}

void HierarchyView::collapse_all()
{
    expand_request = ExpandRequest::COLLAPSE_ALL;
}

void HierarchyView::reveal_entity(Entity entity)
{
    pending_reveal_entity = entity;
}

void HierarchyView::reconcile_subtree_visibility_recursive(World& world, Entity entity, bool ancestor_hidden)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    const bool effective_hidden = ancestor_hidden || hidden_entities.contains(entity);
    bound_render_world->set_editor_entity_hidden(entity, effective_hidden);

    if (auto children = world.registry.try_get<Children>(entity)) {
        for (auto child : children->nodes) {
            reconcile_subtree_visibility_recursive(world, child.entity, effective_hidden);
        }
    }
}

void HierarchyView::reconcile_subtree_visibility(World& world, Entity root, bool root_detached)
{
    if (!bound_render_world || root == entt::null || !world.registry.valid(root)) {
        return;
    }

    bool ancestor_hidden = false;
    if (!root_detached) {
        if (auto parent = world.registry.try_get<Parent>(root)) {
            if (parent->node.entity != entt::null && parent->node.entity != root) {
                ancestor_hidden = is_entity_hidden(world, parent->node.entity);
            }
        }
    }
    reconcile_subtree_visibility_recursive(world, root, ancestor_hidden);
}

void HierarchyView::prune_invalid_states(const World& world)
{
    Vector<Entity> stale_hidden;
    for (Entity e : hidden_entities) {
        if (e == entt::null || !world.registry.valid(e)) {
            stale_hidden.push_back(e);
        }
    }
    for (Entity e : stale_hidden) {
        hidden_entities.erase(e);
        if (bound_render_world) {
            bound_render_world->set_editor_entity_hidden(e, false);
        }
    }

    Vector<Entity> stale_locked;
    for (Entity e : locked_entities) {
        if (e == entt::null || !world.registry.valid(e)) {
            stale_locked.push_back(e);
        }
    }
    for (Entity e : stale_locked) {
        locked_entities.erase(e);
    }
}

void HierarchyView::set_entity_hidden(World& world, Entity entity, bool hidden)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }
    if (hidden) {
        hidden_entities.insert(entity);
    } else {
        hidden_entities.erase(entity);
    }
    ++filter_state_revision;
    reconcile_subtree_visibility(world, entity, false);
}

bool HierarchyView::is_entity_explicitly_hidden(Entity entity) const
{
    return entity != entt::null && hidden_entities.find(entity) != hidden_entities.end();
}

bool HierarchyView::is_entity_hidden(const World& world, Entity entity) const
{
    if (hidden_entities.empty() || entity == entt::null || !world.registry.valid(entity)) {
        return false;
    }
    Entity cursor = entity;
    while (cursor != entt::null && world.registry.valid(cursor)) {
        if (hidden_entities.find(cursor) != hidden_entities.end()) {
            return true;
        }
        auto parent = world.registry.try_get<Parent>(cursor);
        if (!parent || parent->node.entity == cursor) {
            break;
        }
        cursor = parent->node.entity;
    }
    return false;
}

void HierarchyView::toggle_entity_hidden(World& world, Entity entity)
{
    set_entity_hidden(world, entity, !is_entity_explicitly_hidden(entity));
}

void HierarchyView::unhide_all(World& world)
{
    Vector<Entity> to_restore(hidden_entities.begin(), hidden_entities.end());
    hidden_entities.clear();
    ++filter_state_revision;
    if (bound_render_world) {
        bound_render_world->clear_editor_hidden_entities();
    }
    for (Entity e : to_restore) {
        if (e != entt::null && world.registry.valid(e)) {
            reconcile_subtree_visibility(world, e, false);
        }
    }
}

void HierarchyView::set_entity_locked(Entity entity, bool locked)
{
    if (entity == entt::null) {
        return;
    }
    if (locked) {
        locked_entities.insert(entity);
    } else {
        locked_entities.erase(entity);
    }
    ++filter_state_revision;
}

bool HierarchyView::is_entity_explicitly_locked(Entity entity) const
{
    return entity != entt::null && locked_entities.find(entity) != locked_entities.end();
}

bool HierarchyView::is_entity_locked(const World& world, Entity entity) const
{
    if (locked_entities.empty() || entity == entt::null || !world.registry.valid(entity)) {
        return false;
    }
    Entity cursor = entity;
    while (cursor != entt::null && world.registry.valid(cursor)) {
        if (locked_entities.find(cursor) != locked_entities.end()) {
            return true;
        }
        auto parent = world.registry.try_get<Parent>(cursor);
        if (!parent || parent->node.entity == cursor) {
            break;
        }
        cursor = parent->node.entity;
    }
    return false;
}

void HierarchyView::toggle_entity_locked(Entity entity)
{
    set_entity_locked(entity, !is_entity_explicitly_locked(entity));
}

void HierarchyView::unlock_all()
{
    locked_entities.clear();
    ++filter_state_revision;
}

void HierarchyView::update(AppContext& context)
{
    if (!bound_render_world) {
        bound_render_world = context.services.try_get<RenderWorld*>();
    }
    if (auto world = context.services.try_get<World*>()) {
        bind_world_observers(*world);
    }

    auto  vis    = context.services.try_get<EditorPanelVisibility*>();
    bool* p_open = vis ? &vis->show_hierarchy : nullptr;
    if (p_open && !*p_open) {
        return;
    }

    ui::workspace::dock_default(LYRA_TREE_VIEW_WINDOW_NAME, ui::Area::Left);

    auto scene_mgr = context.services.try_get<SceneManager>();
    auto truth     = context.services.try_get<EditorTruth*>();

    ui::panel(LYRA_TREE_VIEW_WINDOW_NAME, p_open, [&]() {
        // scene header bar with active scene name, dirty status, and expand/collapse/add buttons
        ui::row([&]() {
            String title = (scene_mgr && !scene_mgr->get_active_name().empty())
                               ? scene_mgr->get_active_name()
                               : "Untitled";
            if (scene_mgr && scene_mgr->is_dirty()) {
                title += " *";
            }
            ui::label(LYRA_ICON_SCENE);
            ui::label(title.c_str());
            ui::spacer();
            ui::icon_button(LYRA_ICON_TREE, [&]() {
                expand_all();
            },
                "Expand All");
            ui::icon_button(LYRA_ICON_CARET, [&]() {
                collapse_all();
            },
                "Collapse All");
            ui::icon_button(LYRA_ICON_NEW_FILE, [&]() {
                (void)create_empty_entity(context, resolve_active_root(context));
            },
                "Add Entity");
        });
        ui::separator();

        ui::search_bar(search_filter, sizeof(search_filter), 0.0f, "Search (or t:Light, t:Camera, t:Mesh)...");

        auto world_for_bar = context.services.try_get<World*>();
        if (world_for_bar && (!current_selection.empty() || !hidden_entities.empty() || !locked_entities.empty())) {
            ui::row([&]() {
                Entity primary = current_selection.node.entity;
                if (primary != entt::null && world_for_bar->registry.valid(primary)) {
                    bool is_h = is_entity_explicitly_hidden(primary);
                    bool is_l = is_entity_explicitly_locked(primary);
                    ui::toggle_button("Hide", is_h, ui::StatusRole::Warning, [&](bool val) {
                        for (Entity e : get_selected_entities(context)) {
                            set_entity_hidden(*world_for_bar, e, val);
                        }
                    });
                    ui::toggle_button("Lock", is_l, ui::StatusRole::Info, [&](bool val) {
                        for (Entity e : get_selected_entities(context)) {
                            set_entity_locked(e, val);
                        }
                    });
                }
                if (!hidden_entities.empty() || !locked_entities.empty()) {
                    ui::spacer();
                    if (!hidden_entities.empty()) {
                        String show_lbl = "Show All (" + std::to_string(hidden_entities.size()) + ")";
                        ui::button(show_lbl.c_str(), [&]() {
                            unhide_all(*world_for_bar);
                        },
                            ui::ButtonRole::Ghost);
                    }
                    if (!locked_entities.empty()) {
                        String unlock_lbl = "Unlock (" + std::to_string(locked_entities.size()) + ")";
                        ui::button(unlock_lbl.c_str(), [&]() {
                            unlock_all();
                        },
                            ui::ButtonRole::Ghost);
                    }
                }
            });
        }
        ui::separator();

        ParsedSearchQuery          parsed_query        = parse_search_query(search_filter);
        auto                       scripting           = context.services.try_get<ScriptLayer*>();
        Entity                     entity_to_delete    = entt::null;
        Entity                     entity_to_duplicate = entt::null;
        Optional<DeferredReparent> deferred_reparent;

        int expand_mode = 0;
        if (expand_request == ExpandRequest::EXPAND_ALL) {
            expand_mode = 1;
        } else if (expand_request == ExpandRequest::COLLAPSE_ALL) {
            expand_mode = 2;
        }
        expand_request = ExpandRequest::NONE;

        if (auto world_ptr = context.services.try_get<World*>()) {
            if (auto hierarchy_ptr = context.services.try_get<SceneTree*>()) {
                auto& world     = *world_ptr;
                auto& hierarchy = *hierarchy_ptr;

                prune_invalid_states(world);
                current_selection.sync_with_world(world);
                selected_node = (current_selection.node.entity != entt::null)
                                    ? hierarchy.find_node(current_selection.node.entity)
                                    : SceneTree::INVALID_NODE;

                Vector<Entity> auto_expand_ancestors;
                if (pending_reveal_entity != entt::null) {
                    if (world.registry.valid(pending_reveal_entity)) {
                        auto_expand_ancestors = collect_ancestors(world, pending_reveal_entity);
                    } else {
                        pending_reveal_entity = entt::null;
                    }
                }

                Vector<Entity> prev_visible_order = std::move(visible_order);
                visible_order.clear();

                refresh_search_cache(world, hierarchy, search_filter, scripting);

                NodeRenderContext render_ctx{
                    *this,
                    world,
                    hierarchy,
                    selected_node,
                    context,
                    parsed_query,
                    parsed_query.empty() ? nullptr : &search_cache.visible_nodes,
                    scripting,
                    entity_to_delete,
                    entity_to_duplicate,
                    entity_to_delete_children,
                    deferred_reparent,
                    scene_mgr,
                    truth,
                    current_selection,
                    visible_order,
                    prev_visible_order,
                    auto_expand_ancestors,
                    pending_reveal_entity,
                    expand_mode};

                const auto active                  = scene_mgr ? scene_mgr->get_active() : nullptr;
                bool       rendered_scene_children = false;

                if (active && active->root.entity != entt::null) {
                    auto root_tree_idx = hierarchy.find_node(active->root.entity);
                    if (root_tree_idx != SceneTree::INVALID_NODE) {
                        SceneTree::NodeIndex child_idx = hierarchy.at(root_tree_idx).first_child;
                        while (child_idx != SceneTree::INVALID_NODE) {
                            render_node(render_ctx, child_idx);
                            child_idx = hierarchy.at(child_idx).next_sibling;
                        }
                        rendered_scene_children = true;
                    }
                }

                if (!rendered_scene_children) {
                    for (auto root_idx : hierarchy) {
                        render_node(render_ctx, root_idx);
                    }
                }

                Vector2 avail = ui::get_available_space();
                if (avail.x > 10.0f && avail.y > 10.0f) {
                    ui::invisible_button("##hierarchy_empty_space", avail);

                    // drop entities on empty space to unparent to scene root
                    ui::drag_drop_target("LYRA_ENTITY_DRAG", [&](const void* data, usize size) {
                        if (size != sizeof(Entity)) {
                            return;
                        }
                        Entity         dragged = *static_cast<const Entity*>(data);
                        Vector<Entity> targets = collect_drag_entities(context, dragged);
                        if (!targets.empty()) {
                            deferred_reparent = DeferredReparent{
                                .entities     = std::move(targets),
                                .new_parent   = resolve_active_root(context),
                                .insert_index = std::nullopt,
                            };
                        }
                    });

                    ui::drag_drop_target("LYRA_ASSET_MODEL", [&](const void* data, usize) {
                        auto path_cstr = static_cast<CString>(data);
                        (void)spawn_model_asset(context, path_cstr, resolve_active_root(context));
                    });
                }
            }
        }

        // background context menu
        ui::panel_context_menu([&]() {
            render_create_menu(context, resolve_active_root(context), LYRA_ICON_NODE " Empty Entity");

            ui::separator();

            ui::menu_item(LYRA_ICON_TREE " Expand All", [&]() {
                expand_all();
            });
            ui::menu_item(LYRA_ICON_CARET " Collapse All", [&]() {
                collapse_all();
            });
            if (!hidden_entities.empty()) {
                ui::menu_item("Show All Hidden", [&]() {
                    if (auto w = context.services.try_get<World*>()) {
                        unhide_all(*w);
                    }
                });
            }
            if (!locked_entities.empty()) {
                ui::menu_item("Unlock All", [&]() {
                    unlock_all();
                });
            }

            ui::separator();

            auto clipboard = context.services.try_get<EditorClipboard*>();
            ui::menu_item(LYRA_ICON_NEW_FILE " Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                clear_selection(context);
                (void)paste_entity_action(context);
            },
                clipboard && clipboard->has_data());

            ui::menu_item(LYRA_ICON_TREE " Select All", LYRA_EDITOR_MOD_LABEL "+A", [&]() {
                select_all_entities(context);
            });

            ui::menu_item(LYRA_ICON_TREE " Deselect", "Esc", [&]() {
                selected_node = SceneTree::INVALID_NODE;
                clear_selection(context);
            },
                !current_selection.empty());

            ui::separator();

            ui::menu_item(LYRA_ICON_DELETE " Clear Scene", [&]() {
                if (ui::dialog::confirm("Clear Scene", "Are you sure you want to delete all entities in the active scene?")) {
                    if (auto world_ptr = context.services.try_get<World*>()) {
                        auto& world = *world_ptr;
                        if (scene_mgr) {
                            if (const auto active = scene_mgr->get_active()) {
                                if (active->root.entity != entt::null) {
                                    if (truth) {
                                        truth->destroy_children_recorded(world, active->root.entity, "Clear Scene");
                                    } else if (auto children = world.registry.try_get<Children>(active->root.entity)) {
                                        auto nodes = children->nodes;
                                        for (auto child : nodes) {
                                            world.destroy_tree(child);
                                        }
                                        world.registry.remove<Children>(active->root.entity);
                                        scene_mgr->set_dirty(true);
                                    }
                                }
                            }
                        }
                        selected_node = SceneTree::INVALID_NODE;
                        current_selection.clear();
                    }
                }
            });
        });

        // process deferred reparent / sibling reorder
        if (deferred_reparent.has_value()) {
            (void)reparent_entities_action(
                context,
                deferred_reparent->entities,
                deferred_reparent->new_parent,
                deferred_reparent->insert_index);
            deferred_reparent.reset();
        }

        // process deferred duplicate
        if (entity_to_duplicate != entt::null) {
            if (duplicate_entity_action(context, entity_to_duplicate) != entt::null) {
                selected_node = SceneTree::INVALID_NODE;
            }
            entity_to_duplicate = entt::null;
        }

        // process deferred delete children
        if (entity_to_delete_children != entt::null) {
            if (auto world_ptr = context.services.try_get<World*>()) {
                auto& world = *world_ptr;
                if (truth) {
                    truth->destroy_children_recorded(world, entity_to_delete_children, "Delete Children");
                } else {
                    if (auto children = world.registry.try_get<Children>(entity_to_delete_children)) {
                        auto nodes = children->nodes;
                        for (auto child : nodes) {
                            world.destroy_tree(child);
                        }
                        world.registry.remove<Children>(entity_to_delete_children);
                    }
                    if (scene_mgr) scene_mgr->set_dirty(true);
                }
            }
            entity_to_delete_children = entt::null;
        }

        // process deferred deletion
        if (entity_to_delete != entt::null) {
            if (delete_entity_action(context, entity_to_delete)) {
                selected_node = SceneTree::INVALID_NODE;
            }
            entity_to_delete = entt::null;
        }
    });
}
