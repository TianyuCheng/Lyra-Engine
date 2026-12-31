#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/Utilities/Logger.h>

// local imports
#include "HierarchyView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorCommands.h"

#define LYRA_TREE_VIEW_WINDOW_NAME (LYRA_ICON_TREE " Hierarchy")

using namespace lyra;

struct NodeRenderContext
{
    World&                    world;
    SceneTree&                hierarchy;
    SceneTree::NodeIndex&     selected_node;
    AppContext&               context;
    const char*               filter;
    Entity&                   entity_to_delete;
    Entity&                   entity_to_duplicate;
    Entity&                   entity_to_rename;
    char*                     rename_buffer;
    usize                     rename_buffer_size;
    bool&                     open_rename_modal;
    bool&                     show_rename_modal;
    Entity&                   entity_to_delete_children;
    SceneManager*             scene_mgr;
    EditorTruth*              truth;
    HierarchyView::Selection& selection;
};

static String get_entity_display_name(const World& world, Entity entity)
{
    if (auto name_comp = world.registry.try_get<NodeName>(entity)) {
        return name_comp->name;
    }
    return "Entity";
}

static void record_created_entity(EditorTruth* truth, SceneManager* scene_mgr, const World& world, Entity entity, String label)
{
    if (entity == entt::null) {
        return;
    }
    if (truth) {
        truth->record_create_subtree(world, entity, std::move(label));
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }
}

static Entity duplicate_entity(World& world, Entity src, Entity new_parent, SceneManager* scene_mgr)
{
    String src_name = "Node";
    if (world.any_of<NodeName>(src)) {
        src_name = world.get_component<NodeName>(src).name;
    }

    SceneNode target_parent = (new_parent != entt::null) ? SceneNode(new_parent) : SceneNode{};
    if (target_parent.entity == entt::null) {
        if (auto p = world.registry.try_get<Parent>(src)) {
            target_parent = p->node;
        } else if (scene_mgr) {
            if (const auto active = scene_mgr->get_active()) {
                if (active->root.entity != entt::null && active->root.entity != src) {
                    target_parent = active->root;
                }
            }
        }
    }
    String new_name = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, src_name) : (src_name + " (Copy)");

    Entity clone = world.create(new_name);

    if (auto t = world.registry.try_get<TransformLocal>(src)) {
        world.registry.replace<TransformLocal>(clone, *t);
    }
    if (auto c = world.registry.try_get<Camera>(src)) {
        world.registry.emplace_or_replace<Camera>(clone, *c);
    }
    if (auto pl = world.registry.try_get<PointLight>(src)) {
        world.registry.emplace_or_replace<PointLight>(clone, *pl);
    }
    if (auto sl = world.registry.try_get<SpotLight>(src)) {
        world.registry.emplace_or_replace<SpotLight>(clone, *sl);
    }
    if (auto dl = world.registry.try_get<DirectionalLight>(src)) {
        world.registry.emplace_or_replace<DirectionalLight>(clone, *dl);
    }
    if (auto s = world.registry.try_get<Sun>(src)) {
        world.registry.emplace_or_replace<Sun>(clone, *s);
    }
    if (auto m = world.registry.try_get<Mesh>(src)) {
        world.registry.emplace_or_replace<Mesh>(clone, *m);
    }

    if (new_parent != entt::null) {
        world.add_child(SceneNode(new_parent), SceneNode(clone));
    } else {
        if (auto p = world.registry.try_get<Parent>(src)) {
            world.add_child(p->node, SceneNode(clone));
        } else if (scene_mgr) {
            if (const auto active = scene_mgr->get_active()) {
                if (active->root.entity != entt::null && active->root.entity != src) {
                    world.add_child(active->root, SceneNode(clone));
                }
            }
        }
    }

    if (auto children = world.registry.try_get<Children>(src)) {
        auto child_nodes = children->nodes;
        for (auto child_node : child_nodes) {
            duplicate_entity(world, child_node.entity, clone, scene_mgr);
        }
    }

    return clone;
}

static void render_node(
    const NodeRenderContext& ctx,
    SceneTree::NodeIndex     node_idx)
{
    auto&       world     = ctx.world;
    auto&       hierarchy = ctx.hierarchy;
    const auto& node      = hierarchy.at(node_idx);
    const auto  entity    = node.entity;

    bool is_leaf = (node.first_child == SceneTree::INVALID_NODE);

    // determine node name
    String label_str;
    if (world.any_of<NodeName>(entity)) {
        label_str = world.get_component<NodeName>(entity).name;
    } else {
        label_str = "Node " + std::to_string(static_cast<uint>(entity));
    }
    const char* label = label_str.c_str();

    // filter logic
    bool matches = true;
    if (ctx.filter[0] != '\0') {
        String f(ctx.filter);
        std::transform(f.begin(), f.end(), f.begin(), ::tolower);
        String n = label_str;
        std::transform(n.begin(), n.end(), n.begin(), ::tolower);
        matches = (n.find(f) != String::npos);
    }

    if (!matches && is_leaf) return;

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
            ui::menu(LYRA_ICON_NODE " Create", [&]() {
                ui::menu_item(LYRA_ICON_NODE " Empty Child", [&]() {
                    String name  = ctx.scene_mgr ? ctx.scene_mgr->resolve_unique_name(SceneNode(entity), "ChildNode") : "ChildNode";
                    auto   child = world.create(name);
                    world.add_child(SceneNode(entity), child);
                    record_created_entity(ctx.truth, ctx.scene_mgr, world, child, "Create " + name);
                });
                ui::menu_item(LYRA_ICON_CAMERA " Camera", [&]() {
                    String name = ctx.scene_mgr ? ctx.scene_mgr->resolve_unique_name(SceneNode(entity), "Camera") : "Camera";
                    auto   cam  = world.create(name);
                    world.add_component<Camera>(cam);
                    world.add_child(SceneNode(entity), cam);
                    record_created_entity(ctx.truth, ctx.scene_mgr, world, cam, "Create " + name);
                });
                ui::menu(LYRA_ICON_LIGHT " Light", [&]() {
                    ui::menu_item(LYRA_ICON_SUN " Sun", [&]() {
                        String name = ctx.scene_mgr ? ctx.scene_mgr->resolve_unique_name(SceneNode(entity), "Sun") : "Sun";
                        auto   sun  = world.create(name);
                        world.add_component<DirectionalLight>(sun);
                        world.add_component<Sun>(sun);
                        world.add_child(SceneNode(entity), sun);
                        record_created_entity(ctx.truth, ctx.scene_mgr, world, sun, "Create " + name);
                    });
                    ui::menu_item(LYRA_ICON_DIRECTIONAL_LIGHT " Directional Light", [&]() {
                        String name  = ctx.scene_mgr ? ctx.scene_mgr->resolve_unique_name(SceneNode(entity), "DirectionalLight") : "DirectionalLight";
                        auto   light = world.create(name);
                        world.add_component<DirectionalLight>(light);
                        world.add_child(SceneNode(entity), light);
                        record_created_entity(ctx.truth, ctx.scene_mgr, world, light, "Create " + name);
                    });
                    ui::menu_item(LYRA_ICON_LIGHT " Point Light", [&]() {
                        String name  = ctx.scene_mgr ? ctx.scene_mgr->resolve_unique_name(SceneNode(entity), "PointLight") : "PointLight";
                        auto   light = world.create(name);
                        world.add_component<PointLight>(light);
                        world.add_child(SceneNode(entity), light);
                        record_created_entity(ctx.truth, ctx.scene_mgr, world, light, "Create " + name);
                    });
                    ui::menu_item(LYRA_ICON_LIGHT " Spot Light", [&]() {
                        String name  = ctx.scene_mgr ? ctx.scene_mgr->resolve_unique_name(SceneNode(entity), "SpotLight") : "SpotLight";
                        auto   light = world.create(name);
                        world.add_component<SpotLight>(light);
                        world.add_child(SceneNode(entity), light);
                        record_created_entity(ctx.truth, ctx.scene_mgr, world, light, "Create " + name);
                    });
                });
                ui::menu(LYRA_ICON_MESH " 3D Object", [&]() {
                    ui::menu_item(LYRA_ICON_MESH " Cube", [&]() {
                        if (ctx.scene_mgr) {
                            SpawnParams params;
                            params.parent   = SceneNode(entity);
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = ctx.scene_mgr->spawn_cube(params);
                            record_created_entity(ctx.truth, ctx.scene_mgr, world, node.entity, "Create Cube");
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Sphere", [&]() {
                        if (ctx.scene_mgr) {
                            SpawnParams params;
                            params.parent   = SceneNode(entity);
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = ctx.scene_mgr->spawn_sphere(params);
                            record_created_entity(ctx.truth, ctx.scene_mgr, world, node.entity, "Create Sphere");
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Plane", [&]() {
                        if (ctx.scene_mgr) {
                            SpawnParams params;
                            params.parent   = SceneNode(entity);
                            params.position = Vector3(0.0f, 0.0f, 0.0f);
                            auto node       = ctx.scene_mgr->spawn_plane(params);
                            record_created_entity(ctx.truth, ctx.scene_mgr, world, node.entity, "Create Plane");
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Cylinder", [&]() {
                        if (ctx.scene_mgr) {
                            SpawnParams params;
                            params.parent   = SceneNode(entity);
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = ctx.scene_mgr->spawn_cylinder(params);
                            record_created_entity(ctx.truth, ctx.scene_mgr, world, node.entity, "Create Cylinder");
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Icosphere", [&]() {
                        if (ctx.scene_mgr) {
                            SpawnParams params;
                            params.parent   = SceneNode(entity);
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = ctx.scene_mgr->spawn_icosphere(params);
                            record_created_entity(ctx.truth, ctx.scene_mgr, world, node.entity, "Create Icosphere");
                        }
                    });
                });
            });

            ui::separator();

            ui::menu_item(LYRA_ICON_NEW_FILE " Duplicate", LYRA_EDITOR_MOD_LABEL "+D", [&]() {
                ctx.entity_to_duplicate = entity;
            });

            ui::menu_item(LYRA_ICON_RENAME " Rename", "F2", [&]() {
                ctx.entity_to_rename = entity;
                if (world.any_of<NodeName>(entity)) {
                    auto& cur_name = world.get_component<NodeName>(entity).name;
                    std::strncpy(ctx.rename_buffer, cur_name.c_str(), ctx.rename_buffer_size - 1);
                    ctx.rename_buffer[ctx.rename_buffer_size - 1] = '\0';
                } else {
                    ctx.rename_buffer[0] = '\0';
                }
                ctx.open_rename_modal = true;
                ctx.show_rename_modal = true;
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
            CString path_cstr = static_cast<CString>(data);
            auto    ams       = ctx.context.services.try_get<AssetServer*>();
            if (ams && ctx.scene_mgr) {
                Path model_path(path_cstr);
                auto model_handle = ams->load_asset<ModelAsset>(path_cstr);
                if (!model_handle) {
                    model_handle = ams->load_asset<ModelAsset>(model_path.filename().generic_string().c_str());
                }
                if (!model_handle && ams->has_cooker_for(model_path)) {
                    auto [full_path, rel_path] = ams->resolve_asset_path(model_path);
                    auto fut                   = ams->import_asset(rel_path, false);
                    auto cooked_guid           = fut.get();
                    if (cooked_guid && *cooked_guid != 0) {
                        model_handle = ams->load_asset<ModelAsset>(*cooked_guid);
                    }
                }
                bool spawned = false;
                if (model_handle && model_handle->valid()) {
                    SpawnParams params;
                    params.parent = SceneNode(entity);
                    params.name   = model_path.stem().string();
                    auto node     = ctx.scene_mgr->spawn(*model_handle, params);
                    if (node.entity != entt::null) {
                        record_created_entity(ctx.truth, ctx.scene_mgr, world, node.entity, "Spawn " + params.name);
                        spawned = true;
                    }
                }
                if (!spawned) {
                    ui::dialog::alert("Spawn Failed", "Failed to load or spawn model asset:\n" + model_path.filename().string() + "\n\nSee console log for error details.", ui::StatusRole::Error);
                }
            }
        });
    };

    ui::TreeItemDescriptor desc;
    desc.id          = static_cast<ulong>(entity) + 1;
    desc.label       = label;
    desc.icon        = icon;
    desc.is_selected = is_selected;
    if (is_leaf) {
        desc.flags |= ui::TreeNodeFlag::Leaf;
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
    ui::workspace::dock_default(LYRA_TREE_VIEW_WINDOW_NAME, ui::Area::Left);

    auto scene_mgr = context.services.try_get<SceneManager>();
    auto truth     = context.services.try_get<EditorTruth*>();

    ui::panel(LYRA_TREE_VIEW_WINDOW_NAME, [&]() {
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
                if (auto world_ptr = context.services.try_get<World*>()) {
                    auto&     world = *world_ptr;
                    SceneNode target_parent{};
                    if (scene_mgr) {
                        if (const auto active = scene_mgr->get_active()) {
                            target_parent = active->root;
                        }
                    }
                    String name   = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "GameObject") : "GameObject";
                    auto   entity = world.create(name);
                    if (target_parent.entity != entt::null) {
                        world.add_child(target_parent, SceneNode(entity));
                    }
                    record_created_entity(truth, scene_mgr, world, entity, "Create " + name);
                }
            },
                "Add Entity");
        });
        ui::separator();

        ui::search_bar(search_filter, sizeof(search_filter));
        ui::separator();

        Entity entity_to_delete = entt::null;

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
                    if (selected_node >= hierarchy.size() || !world.registry.valid(hierarchy.at(selected_node).entity)) {
                        selected_node = SceneTree::INVALID_NODE;
                    }
                }

                NodeRenderContext render_ctx{
                    world,
                    hierarchy,
                    selected_node,
                    context,
                    search_filter,
                    entity_to_delete,
                    entity_to_duplicate,
                    entity_to_rename,
                    rename_buffer,
                    sizeof(rename_buffer),
                    open_rename_modal,
                    show_rename_modal,
                    entity_to_delete_children,
                    scene_mgr,
                    truth,
                    current_selection};

                const auto active                  = scene_mgr ? scene_mgr->get_active() : nullptr;
                bool       rendered_scene_children = false;

                if (active && active->root.entity != entt::null && search_filter[0] == '\0') {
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
                        CString path_cstr = static_cast<CString>(data);
                        auto    ams       = context.services.try_get<AssetServer*>();
                        if (ams && scene_mgr) {
                            Path model_path(path_cstr);
                            auto model_handle = ams->load_asset<ModelAsset>(path_cstr);
                            if (!model_handle) {
                                model_handle = ams->load_asset<ModelAsset>(model_path.filename().generic_string().c_str());
                            }
                            if (!model_handle && ams->has_cooker_for(model_path)) {
                                auto [full_path, rel_path] = ams->resolve_asset_path(model_path);
                                auto fut                   = ams->import_asset(rel_path, false);
                                auto cooked_guid           = fut.get();
                                if (cooked_guid && *cooked_guid != 0) {
                                    model_handle = ams->load_asset<ModelAsset>(*cooked_guid);
                                }
                            }
                            bool spawned = false;
                            if (model_handle && model_handle->valid()) {
                                SpawnParams params;
                                params.name = model_path.stem().string();
                                auto node   = scene_mgr->spawn(*model_handle, params);
                                if (node.entity != entt::null) {
                                    record_created_entity(truth, scene_mgr, world, node.entity, "Spawn " + params.name);
                                    spawned = true;
                                }
                            }
                            if (!spawned) {
                                ui::dialog::alert("Spawn Failed", "Failed to load or spawn model asset:\n" + model_path.filename().string() + "\n\nSee console log for error details.", ui::StatusRole::Error);
                            }
                        }
                    });
                }
            }
        }

        // background context menu
        ui::panel_context_menu([&]() {
            ui::menu(LYRA_ICON_NODE " Create", [&]() {
                auto get_active_root = [&]() -> SceneNode {
                    if (scene_mgr) {
                        if (const auto active = scene_mgr->get_active()) {
                            return active->root;
                        }
                    }
                    return SceneNode{};
                };
                ui::menu_item(LYRA_ICON_NODE " Empty Entity", [&]() {
                    if (auto world_ptr = context.services.try_get<World*>()) {
                        auto&     world  = *world_ptr;
                        SceneNode root   = get_active_root();
                        String    name   = scene_mgr ? scene_mgr->resolve_unique_name(root, "GameObject") : "GameObject";
                        auto      entity = world.create(name);
                        if (root.entity != entt::null) {
                            world.add_child(root, SceneNode(entity));
                        }
                        record_created_entity(truth, scene_mgr, world, entity, "Create " + name);
                    }
                });
                ui::menu_item(LYRA_ICON_CAMERA " Camera", [&]() {
                    if (auto world_ptr = context.services.try_get<World*>()) {
                        auto&     world = *world_ptr;
                        SceneNode root  = get_active_root();
                        String    name  = scene_mgr ? scene_mgr->resolve_unique_name(root, "Camera") : "Camera";
                        auto      cam   = world.create(name);
                        world.add_component<Camera>(cam);
                        if (root.entity != entt::null) {
                            world.add_child(root, SceneNode(cam));
                        }
                        record_created_entity(truth, scene_mgr, world, cam, "Create " + name);
                    }
                });
                ui::menu(LYRA_ICON_LIGHT " Light", [&]() {
                    ui::menu_item(LYRA_ICON_SUN " Sun", [&]() {
                        if (auto world_ptr = context.services.try_get<World*>()) {
                            auto&     world = *world_ptr;
                            SceneNode root  = get_active_root();
                            String    name  = scene_mgr ? scene_mgr->resolve_unique_name(root, "Sun") : "Sun";
                            auto      sun   = world.create(name);
                            world.add_component<DirectionalLight>(sun);
                            world.add_component<Sun>(sun);
                            if (root.entity != entt::null) {
                                world.add_child(root, SceneNode(sun));
                            }
                            record_created_entity(truth, scene_mgr, world, sun, "Create " + name);
                        }
                    });
                    ui::menu_item(LYRA_ICON_DIRECTIONAL_LIGHT " Directional Light", [&]() {
                        if (auto world_ptr = context.services.try_get<World*>()) {
                            auto&     world = *world_ptr;
                            SceneNode root  = get_active_root();
                            String    name  = scene_mgr ? scene_mgr->resolve_unique_name(root, "DirectionalLight") : "DirectionalLight";
                            auto      light = world.create(name);
                            world.add_component<DirectionalLight>(light);
                            if (root.entity != entt::null) {
                                world.add_child(root, SceneNode(light));
                            }
                            record_created_entity(truth, scene_mgr, world, light, "Create " + name);
                        }
                    });
                    ui::menu_item(LYRA_ICON_LIGHT " Point Light", [&]() {
                        if (auto world_ptr = context.services.try_get<World*>()) {
                            auto&     world = *world_ptr;
                            SceneNode root  = get_active_root();
                            String    name  = scene_mgr ? scene_mgr->resolve_unique_name(root, "PointLight") : "PointLight";
                            auto      light = world.create(name);
                            world.add_component<PointLight>(light);
                            if (root.entity != entt::null) {
                                world.add_child(root, SceneNode(light));
                            }
                            record_created_entity(truth, scene_mgr, world, light, "Create " + name);
                        }
                    });
                    ui::menu_item(LYRA_ICON_LIGHT " Spot Light", [&]() {
                        if (auto world_ptr = context.services.try_get<World*>()) {
                            auto&     world = *world_ptr;
                            SceneNode root  = get_active_root();
                            String    name  = scene_mgr ? scene_mgr->resolve_unique_name(root, "SpotLight") : "SpotLight";
                            auto      light = world.create(name);
                            world.add_component<SpotLight>(light);
                            if (root.entity != entt::null) {
                                world.add_child(root, SceneNode(light));
                            }
                            record_created_entity(truth, scene_mgr, world, light, "Create " + name);
                        }
                    });
                });
                ui::menu(LYRA_ICON_MESH " 3D Object", [&]() {
                    ui::menu_item(LYRA_ICON_MESH " Cube", [&]() {
                        if (scene_mgr) {
                            SpawnParams params;
                            params.parent   = get_active_root();
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = scene_mgr->spawn_cube(params);
                            if (auto world_ptr = context.services.try_get<World*>()) {
                                record_created_entity(truth, scene_mgr, *world_ptr, node.entity, "Create Cube");
                            }
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Sphere", [&]() {
                        if (scene_mgr) {
                            SpawnParams params;
                            params.parent   = get_active_root();
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = scene_mgr->spawn_sphere(params);
                            if (auto world_ptr = context.services.try_get<World*>()) {
                                record_created_entity(truth, scene_mgr, *world_ptr, node.entity, "Create Sphere");
                            }
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Plane", [&]() {
                        if (scene_mgr) {
                            SpawnParams params;
                            params.parent   = get_active_root();
                            params.position = Vector3(0.0f, 0.0f, 0.0f);
                            auto node       = scene_mgr->spawn_plane(params);
                            if (auto world_ptr = context.services.try_get<World*>()) {
                                record_created_entity(truth, scene_mgr, *world_ptr, node.entity, "Create Plane");
                            }
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Cylinder", [&]() {
                        if (scene_mgr) {
                            SpawnParams params;
                            params.parent   = get_active_root();
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = scene_mgr->spawn_cylinder(params);
                            if (auto world_ptr = context.services.try_get<World*>()) {
                                record_created_entity(truth, scene_mgr, *world_ptr, node.entity, "Create Cylinder");
                            }
                        }
                    });
                    ui::menu_item(LYRA_ICON_MESH " Icosphere", [&]() {
                        if (scene_mgr) {
                            SpawnParams params;
                            params.parent   = get_active_root();
                            params.position = Vector3(0.0f, 0.5f, 0.0f);
                            auto node       = scene_mgr->spawn_icosphere(params);
                            if (auto world_ptr = context.services.try_get<World*>()) {
                                record_created_entity(truth, scene_mgr, *world_ptr, node.entity, "Create Icosphere");
                            }
                        }
                    });
                });
            });

            ui::separator();

            ui::menu_item(LYRA_ICON_TREE " Deselect", [&]() {
                selected_node          = SceneTree::INVALID_NODE;
                current_selection.node = SceneNode{};
            });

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

        // keyboard shortcuts for selected entity
        if (!ui::is_text_input_active() && ui::is_panel_hovered()) {
            if (selected_node != SceneTree::INVALID_NODE) {
                if (auto world_ptr = context.services.try_get<World*>()) {
                    if (auto hierarchy_ptr = context.services.try_get<SceneTree*>()) {
                        Entity sel_entity = hierarchy_ptr->at(selected_node).entity;
                        if (sel_entity != entt::null && world_ptr->registry.valid(sel_entity)) {
                            if (ui::is_key_pressed(KeyButton::F2)) {
                                entity_to_rename = sel_entity;
                                if (world_ptr->any_of<NodeName>(sel_entity)) {
                                    auto& cur_name = world_ptr->get_component<NodeName>(sel_entity).name;
                                    std::strncpy(rename_buffer, cur_name.c_str(), sizeof(rename_buffer) - 1);
                                    rename_buffer[sizeof(rename_buffer) - 1] = '\0';
                                } else {
                                    rename_buffer[0] = '\0';
                                }
                                open_rename_modal = true;
                                show_rename_modal = true;
                            } else if (ui::is_key_down(KeyButton::CTRL) && ui::is_key_pressed(KeyButton::D)) {
                                entity_to_duplicate = sel_entity;
                            } else if (ui::is_key_pressed(KeyButton::DEL)) {
                                entity_to_delete = sel_entity;
                            }
                        }
                    }
                }
            }
        }

        // rename modal dialog
        if (open_rename_modal) {
            ui::open_modal(LYRA_ICON_RENAME " Rename Node");
            open_rename_modal = false;
        }

        if (show_rename_modal) {
            auto apply_rename = [&]() {
                if (entity_to_rename != entt::null && rename_buffer[0] != '\0') {
                    if (auto world_ptr = context.services.try_get<World*>()) {
                        auto&  world    = *world_ptr;
                        String old_name = get_entity_display_name(world, entity_to_rename);
                        if (old_name != rename_buffer) {
                            if (truth) {
                                truth->begin_modify(world, entity_to_rename, "Rename " + old_name);
                            }
                            world.set_name(SceneNode(entity_to_rename), rename_buffer);
                            if (truth) {
                                truth->end_modify(world, entity_to_rename);
                            } else if (scene_mgr) {
                                scene_mgr->set_dirty(true);
                            }
                        }
                    }
                }
                show_rename_modal = false;
                ui::close_modal();
            };

            ui::modal(LYRA_ICON_RENAME " Rename Node", &show_rename_modal, [&]() {
                ui::label("New name:");
                ui::text_field("##rename_node_field", rename_buffer, sizeof(rename_buffer), apply_rename);
                ui::separator();
                ui::row(ui::Alignment::End, [&]() {
                    ui::button("Cancel", [&]() {
                        show_rename_modal = false;
                        ui::close_modal();
                    });
                    ui::button("Rename", apply_rename, ui::ButtonRole::Primary);
                });
            });
        }

        // process deferred duplicate
        if (entity_to_duplicate != entt::null) {
            if (auto world_ptr = context.services.try_get<World*>()) {
                auto   new_entity = duplicate_entity(*world_ptr, entity_to_duplicate, entt::null, scene_mgr);
                String new_name   = get_entity_display_name(*world_ptr, new_entity);
                record_created_entity(truth, scene_mgr, *world_ptr, new_entity, "Duplicate " + new_name);
                selected_node          = SceneTree::INVALID_NODE;
                current_selection.node = SceneNode(new_entity);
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
            if (auto world_ptr = context.services.try_get<World*>()) {
                auto&  world = *world_ptr;
                String name  = get_entity_display_name(world, entity_to_delete);
                if (truth) {
                    truth->destroy_subtree_recorded(world, entity_to_delete, "Delete " + name);
                } else {
                    world.destroy_tree(SceneNode(entity_to_delete));
                    if (scene_mgr) scene_mgr->set_dirty(true);
                }
                selected_node          = SceneTree::INVALID_NODE;
                current_selection.node = SceneNode{};
            }
            entity_to_delete = entt::null;
        }
    });
}
