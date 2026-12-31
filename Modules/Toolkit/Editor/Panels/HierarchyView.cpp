#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/Utilities/Logger.h>

// local imports
#include "HierarchyView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorActions.h"
#include "Common/EditorCommands.h"

#define LYRA_TREE_VIEW_WINDOW_NAME (LYRA_ICON_TREE " Hierarchy")

using namespace lyra;

struct DeferredReparent
{
    Vector<Entity>  entities;
    SceneNode       new_parent;
    Optional<usize> insert_index;
};

struct NodeRenderContext
{
    World&                      world;
    SceneTree&                  hierarchy;
    SceneTree::NodeIndex&       selected_node;
    AppContext&                 context;
    StringView                  filter_lower;
    Entity&                     entity_to_delete;
    Entity&                     entity_to_duplicate;
    Entity&                     entity_to_delete_children;
    Optional<DeferredReparent>& deferred_reparent;
    SceneManager*               scene_mgr;
    EditorTruth*                truth;
    HierarchyView::Selection&   selection;
    Vector<Entity>&             visible_order;
    const Vector<Entity>&       prev_visible_order;
    const Vector<Entity>&       auto_expand_ancestors;
    Entity&                     pending_reveal_entity;
    int                         expand_mode; // 0 = none, 1 = expand all, 2 = collapse all
};

static String to_lower_copy(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static String get_node_label(const World& world, Entity entity)
{
    if (world.any_of<NodeName>(entity)) {
        return world.get_component<NodeName>(entity).name;
    }
    return "Node " + std::to_string(static_cast<uint>(entity));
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

static bool subtree_matches_lower(const World& world, const SceneTree& hierarchy, SceneTree::NodeIndex node_idx, StringView filter_lower)
{
    if (filter_lower.empty()) {
        return true;
    }

    const auto& node = hierarchy.at(node_idx);
    String      name = to_lower_copy(get_node_label(world, node.entity));
    if (name.find(filter_lower) != String::npos) {
        return true;
    }

    SceneTree::NodeIndex child_idx = node.first_child;
    while (child_idx != SceneTree::INVALID_NODE) {
        if (subtree_matches_lower(world, hierarchy, child_idx, filter_lower)) {
            return true;
        }
        child_idx = hierarchy.at(child_idx).next_sibling;
    }
    return false;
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

    // prune any branch whose node and descendants do not match the search filter
    if (!ctx.filter_lower.empty() && !subtree_matches_lower(world, hierarchy, node_idx, ctx.filter_lower)) {
        return;
    }

    ctx.visible_order.push_back(entity);

    String      label_str = get_node_label(world, entity);
    const char* label     = label_str.c_str();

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
    } else if (ctx.expand_mode == 1 || should_auto_expand || !ctx.filter_lower.empty()) {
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

bool HierarchyView::subtree_matches_filter(const World& world, const SceneTree& hierarchy, SceneTree::NodeIndex node_idx, StringView filter)
{
    String filter_lower = to_lower_copy(filter);
    return subtree_matches_lower(world, hierarchy, node_idx, filter_lower);
}

HierarchyView::HierarchyView()
{
    // do nothing
}

void HierarchyView::bind(Application& app)
{
    app.get_services().add<HierarchyView*>(this);
    app.get_services().add<HierarchyView::Selection*>(&current_selection);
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

void HierarchyView::update(AppContext& context)
{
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

        ui::search_bar(search_filter, sizeof(search_filter));
        ui::separator();

        String                     filter_lower        = to_lower_copy(search_filter);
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

                NodeRenderContext render_ctx{
                    world,
                    hierarchy,
                    selected_node,
                    context,
                    filter_lower,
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
