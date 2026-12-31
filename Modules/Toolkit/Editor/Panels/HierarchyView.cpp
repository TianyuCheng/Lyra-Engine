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

struct NodeRenderContext
{
    World&                    world;
    SceneTree&                hierarchy;
    SceneTree::NodeIndex&     selected_node;
    AppContext&               context;
    StringView                filter_lower;
    Entity&                   entity_to_delete;
    Entity&                   entity_to_duplicate;
    Entity&                   entity_to_delete_children;
    SceneManager*             scene_mgr;
    EditorTruth*              truth;
    HierarchyView::Selection& selection;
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

static String get_entity_display_name(const World& world, Entity entity)
{
    if (auto name_comp = world.registry.try_get<NodeName>(entity)) {
        return name_comp->name;
    }
    return "Entity";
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

    bool is_selected = (ctx.selected_node == node_idx);
    auto on_select   = [&]() {
        ctx.selected_node  = node_idx;
        ctx.selection.node = SceneNode(entity);
    };

    auto on_item_context = [&]() {
        ui::item_context_menu([&]() {
            render_create_menu(ctx.context, SceneNode(entity), LYRA_ICON_NODE " Empty Child");

            ui::separator();

            ui::menu_item(LYRA_ICON_DELETE " Cut", LYRA_EDITOR_MOD_LABEL "+X", [&]() {
                (void)cut_entity_action(ctx.context, entity);
            });
            ui::menu_item(LYRA_ICON_NEW_FILE " Copy", LYRA_EDITOR_MOD_LABEL "+C", [&]() {
                (void)copy_entity_action(ctx.context, entity);
            });
            auto clipboard = ctx.context.services.try_get<EditorClipboard*>();
            ui::menu_item(LYRA_ICON_NEW_FILE " Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                select_entity(ctx.context, entity);
                (void)paste_entity_action(ctx.context);
            },
                clipboard && clipboard->has_data());

            ui::separator();

            ui::menu_item(LYRA_ICON_NEW_FILE " Duplicate", LYRA_EDITOR_MOD_LABEL "+D", [&]() {
                ctx.entity_to_duplicate = entity;
            });

            ui::menu_item(LYRA_ICON_RENAME " Rename", "F2", [&]() {
                (void)request_rename_entity(ctx.context, entity);
            });

            ui::separator();

            bool has_parent = world.any_of<Parent>(entity);
            if (has_parent) {
                ui::menu_item(LYRA_ICON_TREE " Unparent to Root", [&]() {
                    if (ctx.truth) {
                        ctx.truth->begin_modify(world, entity, "Unparent " + get_entity_display_name(world, entity));
                    }
                    if (auto old_p = world.registry.try_get<Parent>(entity)) {
                        world.del_child(old_p->node, SceneNode(entity));
                    }
                    if (ctx.scene_mgr) {
                        if (const auto active = ctx.scene_mgr->get_active()) {
                            if (active->root.entity != entt::null && active->root.entity != entity) {
                                world.add_child(active->root, SceneNode(entity));
                            }
                        }
                    }
                    if (ctx.truth) {
                        ctx.truth->end_modify(world, entity);
                    } else if (ctx.scene_mgr) {
                        ctx.scene_mgr->set_dirty(true);
                    }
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
                ctx.entity_to_delete = entity;
            });
        });
    };

    auto handle_drop = [&]() {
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
    if (is_leaf) {
        desc.flags |= ui::TreeNodeFlag::Leaf;
    } else if (!ctx.filter_lower.empty()) {
        desc.flags |= ui::TreeNodeFlag::ForceOpen;
    }

    auto on_header = [&]() {
        handle_drop();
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
}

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
    app.get_services().add<HierarchyView::Selection*>(&current_selection);
    // bind layout manager events
    app.bind<AppEvent::UPDATE, &HierarchyView::update>(*this);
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
        // scene header bar with active scene name and dirty status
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
            ui::icon_button(LYRA_ICON_NEW_FILE, [&]() {
                (void)create_empty_entity(context, resolve_active_root(context));
            },
                "Add Entity");
        });
        ui::separator();

        ui::search_bar(search_filter, sizeof(search_filter));
        ui::separator();

        String filter_lower        = to_lower_copy(search_filter);
        Entity entity_to_delete    = entt::null;
        Entity entity_to_duplicate = entt::null;

        if (auto world_ptr = context.services.try_get<World*>()) {
            if (auto hierarchy_ptr = context.services.try_get<SceneTree*>()) {
                auto& world     = *world_ptr;
                auto& hierarchy = *hierarchy_ptr;

                // validate and sync selected_node with current_selection
                if (current_selection.node.entity != entt::null) {
                    if (world.registry.valid(current_selection.node.entity)) {
                        selected_node = hierarchy.find_node(current_selection.node.entity);
                    } else {
                        selected_node          = SceneTree::INVALID_NODE;
                        current_selection.node = SceneNode{};
                    }
                } else if (selected_node != SceneTree::INVALID_NODE) {
                    selected_node = SceneTree::INVALID_NODE;
                }

                NodeRenderContext render_ctx{
                    world,
                    hierarchy,
                    selected_node,
                    context,
                    filter_lower,
                    entity_to_delete,
                    entity_to_duplicate,
                    entity_to_delete_children,
                    scene_mgr,
                    truth,
                    current_selection};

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

            auto clipboard = context.services.try_get<EditorClipboard*>();
            ui::menu_item(LYRA_ICON_NEW_FILE " Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                clear_selection(context);
                (void)paste_entity_action(context);
            },
                clipboard && clipboard->has_data());

            ui::menu_item(LYRA_ICON_TREE " Deselect", "Esc", [&]() {
                selected_node = SceneTree::INVALID_NODE;
                clear_selection(context);
            },
                current_selection.node.entity != entt::null);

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
                        selected_node          = SceneTree::INVALID_NODE;
                        current_selection.node = SceneNode{};
                    }
                }
            });
        });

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
