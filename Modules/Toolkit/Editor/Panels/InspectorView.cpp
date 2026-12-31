#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/Utilities/Logger.h>

#include "HierarchyView.h"
#include "InspectorView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorActions.h"

#define LYRA_INSPECTOR_WINDOW_NAME (LYRA_ICON_INSPECTOR " Inspector")

using namespace lyra;

static String to_lower_copy(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static const ComponentDescriptor* find_component_descriptor(const ScriptLayer* scripting, StringView type_name)
{
    if (!scripting) {
        return nullptr;
    }
    for (const auto& desc : scripting->get_components()) {
        if (desc.name && StringView(desc.name) == type_name) {
            return &desc;
        }
    }
    return nullptr;
}

static CString component_title(const ComponentDescriptor& desc)
{
    if (desc.display_name && desc.display_name[0] != '\0') {
        return desc.display_name;
    }
    return desc.name ? desc.name : "Component";
}

static CString component_icon(const ComponentDescriptor& desc)
{
    return (desc.icon && desc.icon[0] != '\0') ? desc.icon : LYRA_ICON_NODE;
}

static void draw_related_system_item(ScriptLayer& scripting, const RelatedSystem& item)
{
    const auto& sys        = *item.descriptor;
    ScriptID    id         = hash_script_name(sys.name);
    bool        is_enabled = scripting.is_script_enabled(id);

    ui::row([&]() {
        ui::checkbox(sys.name, is_enabled, [&](const bool& val) {
            scripting.set_script_enabled(id, val);
        });

        switch (sys.stage) {
            case AppEvent::UPDATE_PRE:
                ui::badge("PRE_UPDATE", ui::StatusRole::Info);
                break;
            case AppEvent::UPDATE:
                ui::badge("UPDATE", ui::StatusRole::Success);
                break;
            case AppEvent::UPDATE_POST:
                ui::badge("POST_UPDATE", ui::StatusRole::Warning);
                break;
            default:
                break;
        }
    });

    if (!item.access_summary.empty()) {
        ui::label(item.access_summary.c_str(), ui::StatusRole::Muted);
    }
}

static void draw_related_systems(ScriptLayer& scripting, World& world, SceneNode node)
{
    auto matched_systems = find_related_systems(scripting, world, node);

    ui::section("Related Systems", LYRA_ICON_SYSTEM, [&]() {
        if (matched_systems.empty()) {
            ui::label("No active systems for this entity", ui::StatusRole::Muted);
            return;
        }

        for (usize i = 0; i < matched_systems.size(); ++i) {
            if (i > 0) {
                ui::separator();
            }
            draw_related_system_item(scripting, matched_systems[i]);
        }
    });
}

InspectorView::InspectorView()
{
    // do nothing
}

void InspectorView::bind(Application& app)
{
    app.get_services().add<InspectorView*>(this);
    app.bind<AppEvent::UPDATE, &InspectorView::update>(*this);
}

void InspectorView::update(AppContext& context)
{
    auto  vis    = context.services.try_get<EditorPanelVisibility*>();
    bool* p_open = vis ? &vis->show_inspector : nullptr;
    if (p_open && !*p_open) {
        if (auto world = context.services.try_get<World*>()) {
            flush_pending_edit(context, *world);
        }
        return;
    }

    ui::workspace::dock_default(LYRA_INSPECTOR_WINDOW_NAME, ui::Area::Right);

    ui::panel(LYRA_INSPECTOR_WINDOW_NAME, p_open, [&]() {
        auto world     = context.services.try_get<World*>();
        auto selection = context.services.try_get<HierarchyView::Selection*>();
        if (world && selection) {
            draw_inspector(context, *world, selection->node);
        }
    });
}

bool InspectorView::add_component(AppContext& context, SceneNode node, StringView type_name)
{
    auto world     = context.services.try_get<World*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || !scripting || node.entity == entt::null || !world->registry.valid(node.entity)) {
        return false;
    }

    auto desc = find_component_descriptor(scripting, type_name);
    if (!desc || !desc->add_component || (desc->has_component && desc->has_component(*world, node))) {
        return false;
    }

    flush_pending_edit(context, *world);
    if (truth) {
        truth->begin_modify(*world, node.entity, "Add " + String(component_title(*desc)));
    }
    bool added = desc->add_component(*world, node);
    if (added) {
        if (truth) {
            truth->end_modify(*world, node.entity);
        } else if (scene_mgr) {
            scene_mgr->set_dirty(true);
        }
    } else if (truth) {
        truth->cancel_modify();
    }
    return added;
}

bool InspectorView::remove_component(AppContext& context, SceneNode node, StringView type_name)
{
    if (type_name == "TransformLocal") {
        return false;
    }

    auto world     = context.services.try_get<World*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || !scripting || node.entity == entt::null || !world->registry.valid(node.entity)) {
        return false;
    }

    auto desc = find_component_descriptor(scripting, type_name);
    if (!desc || !desc->remove_component || !desc->has_component || !desc->has_component(*world, node)) {
        return false;
    }

    flush_pending_edit(context, *world);
    if (truth) {
        truth->begin_modify(*world, node.entity, "Remove " + String(component_title(*desc)));
    }
    desc->remove_component(*world, node);
    if (truth) {
        truth->end_modify(*world, node.entity);
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return true;
}

bool InspectorView::reset_component(AppContext& context, SceneNode node, StringView type_name)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || node.entity == entt::null || !world->registry.valid(node.entity)) {
        return false;
    }

    if (type_name == "TransformLocal") {
        if (!world->any_of<TransformLocal>(node)) {
            return false;
        }
        flush_pending_edit(context, *world);
        if (truth) {
            truth->begin_modify(*world, node.entity, "Reset Transform");
        }
        TransformLocal reset_xform{};
        reset_xform.flags.set(TransformFlag::LOCAL_DIRTY);
        world->add_component<TransformLocal>(node, reset_xform);
        if (truth) {
            truth->end_modify(*world, node.entity);
        } else if (scene_mgr) {
            scene_mgr->set_dirty(true);
        }
        return true;
    }

    auto scripting = context.services.try_get<ScriptLayer*>();
    auto desc      = find_component_descriptor(scripting, type_name);
    if (!desc || !desc->reset_component || !desc->has_component || !desc->has_component(*world, node)) {
        return false;
    }

    flush_pending_edit(context, *world);
    if (truth) {
        truth->begin_modify(*world, node.entity, "Reset " + String(component_title(*desc)));
    }
    bool did_reset = desc->reset_component(*world, node);
    if (did_reset) {
        if (truth) {
            truth->end_modify(*world, node.entity);
        } else if (scene_mgr) {
            scene_mgr->set_dirty(true);
        }
    } else if (truth) {
        truth->cancel_modify();
    }
    return did_reset;
}

bool InspectorView::set_component_disabled(AppContext& context, SceneNode node, StringView type_name, bool disabled)
{
    if (type_name == "TransformLocal") {
        return false;
    }

    auto world     = context.services.try_get<World*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || !scripting || node.entity == entt::null || !world->registry.valid(node.entity)) {
        return false;
    }

    auto desc = find_component_descriptor(scripting, type_name);
    if (!desc || !desc->set_disabled || !desc->has_component || !desc->has_component(*world, node)) {
        return false;
    }

    bool current = desc->is_disabled ? desc->is_disabled(*world, node) : false;
    if (current == disabled) {
        return false;
    }

    flush_pending_edit(context, *world);
    if (truth) {
        String action = disabled ? "Disable " : "Enable ";
        truth->begin_modify(*world, node.entity, action + String(component_title(*desc)));
    }
    desc->set_disabled(*world, node, disabled);
    if (truth) {
        truth->end_modify(*world, node.entity);
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return true;
}

bool InspectorView::copy_component(AppContext& context, SceneNode node, StringView type_name)
{
    auto world = context.services.try_get<World*>();
    if (!world || node.entity == entt::null || !world->registry.valid(node.entity)) {
        return false;
    }

    if (type_name == "TransformLocal") {
        if (!world->any_of<TransformLocal>(node)) {
            return false;
        }
        component_clipboard.type_name = "TransformLocal";
        component_clipboard.data      = make_ref<TransformLocal>(world->get_component<TransformLocal>(node));
        component_clipboard.disabled  = false;
        return true;
    }

    auto scripting = context.services.try_get<ScriptLayer*>();
    auto desc      = find_component_descriptor(scripting, type_name);
    if (!desc || !desc->has_component || !desc->snapshot || !desc->has_component(*world, node)) {
        return false;
    }

    auto snap = desc->snapshot(*world, node);
    if (!snap) {
        return false;
    }

    component_clipboard.type_name = desc->name;
    component_clipboard.data      = std::move(snap);
    component_clipboard.disabled  = desc->is_disabled ? desc->is_disabled(*world, node) : false;
    return true;
}

bool InspectorView::paste_component(AppContext& context, SceneNode node, StringView type_name)
{
    if (!has_copied_component(type_name)) {
        return false;
    }

    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || node.entity == entt::null || !world->registry.valid(node.entity)) {
        return false;
    }

    if (type_name == "TransformLocal") {
        if (!world->any_of<TransformLocal>(node)) {
            return false;
        }
        flush_pending_edit(context, *world);
        if (truth) {
            truth->begin_modify(*world, node.entity, "Paste Transform");
        }
        TransformLocal pasted = *static_cast<const TransformLocal*>(component_clipboard.data.get());
        pasted.flags.set(TransformFlag::LOCAL_DIRTY);
        world->add_component<TransformLocal>(node, pasted);
        if (truth) {
            truth->end_modify(*world, node.entity);
        } else if (scene_mgr) {
            scene_mgr->set_dirty(true);
        }
        return true;
    }

    auto scripting = context.services.try_get<ScriptLayer*>();
    auto desc      = find_component_descriptor(scripting, type_name);
    if (!desc || !desc->restore || !desc->has_component || !desc->has_component(*world, node)) {
        return false;
    }

    flush_pending_edit(context, *world);
    if (truth) {
        truth->begin_modify(*world, node.entity, "Paste " + String(component_title(*desc)));
    }
    desc->restore(*world, node, component_clipboard.data);
    if (desc->set_disabled) {
        desc->set_disabled(*world, node, component_clipboard.disabled);
    }
    if (truth) {
        truth->end_modify(*world, node.entity);
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return true;
}

bool InspectorView::has_copied_component(StringView type_name) const
{
    return component_clipboard.data != nullptr && component_clipboard.type_name == type_name;
}

void InspectorView::flush_pending_edit(AppContext& context, World& world)
{
    if (!pending_edit.active) {
        return;
    }

    if (auto truth = context.services.try_get<EditorTruth*>()) {
        if (pending_edit.entity != entt::null && world.registry.valid(pending_edit.entity)) {
            truth->end_modify(world, pending_edit.entity);
        } else {
            truth->cancel_modify();
        }
    }

    pending_edit.active = false;
    pending_edit.entity = entt::null;
    pending_edit.component_name.clear();
}

void InspectorView::draw_add_component_picker(AppContext& context, World& world, ScriptLayer& scripting, SceneNode node)
{
    ui::separator();
    ui::row(ui::Alignment::Center, [&]() {
        ui::button(LYRA_ICON_NEW_FILE " Add Component", [&]() {
            component_search[0]      = '\0';
            open_add_component_modal = true;
            show_add_component_modal = true;
        },
            ui::ButtonRole::Primary);
    });

    if (open_add_component_modal) {
        ui::open_modal(LYRA_ICON_NEW_FILE " Add Component");
        open_add_component_modal = false;
    }

    if (show_add_component_modal) {
        ui::modal(LYRA_ICON_NEW_FILE " Add Component", &show_add_component_modal, [&]() {
            ui::search_bar(component_search, sizeof(component_search), 260.0f, "Search components...");
            ui::separator();

            String filter_lower = to_lower_copy(component_search);
            usize  shown        = 0;

            for (const auto& comp : scripting.get_components()) {
                if (!comp.name || !comp.add_component || StringView(comp.name) == "TransformLocal") {
                    continue;
                }
                if (comp.has_component && comp.has_component(world, node)) {
                    continue;
                }

                String title_str = component_title(comp);
                String cat_str   = (comp.category && comp.category[0] != '\0') ? String(comp.category) : String();

                if (!filter_lower.empty()) {
                    String haystack = to_lower_copy(title_str) + " " + to_lower_copy(comp.name) + " " + to_lower_copy(cat_str);
                    if (haystack.find(filter_lower) == String::npos) {
                        continue;
                    }
                }

                String item_label = String(component_icon(comp)) + " " + title_str;
                if (!cat_str.empty()) {
                    item_label += " (" + cat_str + ")";
                }

                ui::button(item_label.c_str(), [&]() {
                    (void)add_component(context, node, comp.name);
                    show_add_component_modal = false;
                    ui::close_modal();
                });
                ++shown;
            }

            if (shown == 0) {
                ui::label("No available components", ui::StatusRole::Muted);
            }

            ui::separator();
            ui::row(ui::Alignment::End, [&]() {
                ui::button("Cancel", [&]() {
                    show_add_component_modal = false;
                    ui::close_modal();
                });
            });
        });
    }
}

void InspectorView::draw_inspector(AppContext& context, World& world, SceneNode node)
{
    if (pending_edit.active) {
        bool target_changed = (pending_edit.entity != node.entity) || !world.registry.valid(pending_edit.entity);
        if (target_changed || !ui::is_any_item_active()) {
            flush_pending_edit(context, world);
        }
    }

    if (node.entity == entt::null || !world.registry.valid(node.entity)) {
        ui::label("No node selected", ui::StatusRole::Muted);
        ui::separator();
        if (auto rm = context.services.try_get<RendererManager*>()) {
            ui::section("Renderer", LYRA_ICON_SETTINGS, [&]() {
                ui::properties([&]() {
                    RendererBackend current_backend = rm->get_active_backend().value_or(RendererBackend::FORWARD);
                    RendererBackend backend         = current_backend;
                    ui::enumeration("Backend", backend);
                    if (backend != current_backend) {
                        (void)rm->switch_renderer(context, backend);
                    }
                });
                ui::row([&]() {
                    ui::button("Save Config", [&]() {
                        (void)rm->save_config_file(Path("Renderer.toml"));
                    });
                    ui::button("Load Config", [&]() {
                        (void)rm->load_config_file(Path("Renderer.toml"));
                    });
                });
            });
            rm->inspect();
        }
        return;
    }

    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();

    // header section
    {
        char   buffer[256];
        String old_name;
        memset(buffer, 0, sizeof(buffer));
        if (world.any_of<NodeName>(node)) {
            old_name = world.get_component<NodeName>(node).name;
            strncpy_s(buffer, sizeof(buffer), old_name.c_str(), sizeof(buffer) - 1);
        } else {
            snprintf(buffer, sizeof(buffer), "Node %u", static_cast<uint>(node.entity));
            old_name = buffer;
        }

        ui::row([&]() {
            ui::label(LYRA_ICON_SCENE);
            ui::text_field("name", buffer, sizeof(buffer), [&]() {
                if (old_name != buffer) {
                    if (truth) {
                        flush_pending_edit(context, world);
                        truth->begin_modify(world, node.entity, "Rename " + old_name);
                    }
                    world.set_name(node, buffer);
                    if (truth) {
                        truth->end_modify(world, node.entity);
                    } else if (scene_mgr) {
                        scene_mgr->set_dirty(true);
                    }
                }
            });
        });
    }

    // transform component (always present, non-removable, non-disableable)
    if (world.any_of<TransformLocal>(node)) {
        Optional<TransformLocal> pre_xform;
        if (truth) {
            bool already_tracking = pending_edit.active && pending_edit.entity == node.entity && pending_edit.component_name == "TransformLocal";
            if (!already_tracking) {
                pre_xform = world.get_component<TransformLocal>(node);
            }
        }

        bool xform_changed = false;
        auto xform_menu    = [&]() {
            ui::menu_item(LYRA_ICON_REFRESH " Reset Transform", [&]() {
                (void)reset_component(context, node, "TransformLocal");
            });
            ui::separator();
            ui::menu_item(LYRA_ICON_NEW_FILE " Copy Component Values", [&]() {
                (void)copy_component(context, node, "TransformLocal");
            });
            ui::menu_item(LYRA_ICON_NEW_FILE " Paste Component Values", [&]() {
                (void)paste_component(context, node, "TransformLocal");
            },
                has_copied_component("TransformLocal"));
        };

        ui::section("Transform", LYRA_ICON_TRANSFORM, xform_menu, [&]() {
            auto& transform = world.get_component<TransformLocal>(node);
            ui::properties([&]() {
                ui::vec3("Position", transform.position, [&]() {
                    transform.flags.set(TransformFlag::LOCAL_DIRTY);
                    xform_changed = true;
                });

                Vector3 euler = glm::degrees(glm::eulerAngles(transform.rotation));
                ui::vec3("Rotation", euler, [&]() {
                    transform.rotation = Quaternion(glm::radians(euler));
                    transform.flags.set(TransformFlag::LOCAL_DIRTY);
                    xform_changed = true;
                });

                ui::VectorConfig scale_config;
                scale_config.speed = 0.1f;
                scale_config.min   = 0.0f;
                scale_config.max   = 0.0f;
                scale_config.reset = 1.0f;
                ui::vec3("Scale", transform.scale, [&]() {
                    transform.flags.set(TransformFlag::LOCAL_DIRTY);
                    xform_changed = true;
                },
                    scale_config);
            });
        });

        if (xform_changed) {
            if (truth) {
                bool already_tracking = pending_edit.active && pending_edit.entity == node.entity && pending_edit.component_name == "TransformLocal";
                if (!already_tracking && pre_xform.has_value()) {
                    flush_pending_edit(context, world);
                    truth->begin_modify_component(world, node.entity, "TransformLocal", make_ref<TransformLocal>(*pre_xform), "Edit Transform");
                    if (ui::is_any_item_active()) {
                        pending_edit = PendingEdit{true, node.entity, "TransformLocal"};
                    } else {
                        truth->end_modify(world, node.entity);
                    }
                }
                if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            } else if (scene_mgr) {
                scene_mgr->set_dirty(true);
            }
        }
    }

    // reflected components
    if (auto scripting = context.services.try_get<ScriptLayer*>()) {
        String deferred_remove;
        String deferred_reset;
        String deferred_paste;

        for (const auto& comp : scripting->get_components()) {
            if (!comp.name || StringView(comp.name) == "TransformLocal") {
                continue; // transform is drawn directly above with dirty flag handling
            }
            if (!comp.has_component || !comp.has_component(world, node)) {
                continue;
            }
            if (!comp.inspect_fields && !comp.inspect) {
                continue;
            }

            bool          already_tracking = pending_edit.active && pending_edit.entity == node.entity && pending_edit.component_name == comp.name;
            ComponentData pre_comp;
            if (truth && comp.snapshot && !already_tracking) {
                pre_comp = comp.snapshot(world, node);
            }

            bool is_disabled = comp.is_disabled ? comp.is_disabled(world, node) : false;
            bool changed     = false;

            auto comp_menu = [&]() {
                if (comp.reset_component) {
                    ui::menu_item(LYRA_ICON_REFRESH " Reset to Defaults", [&]() {
                        deferred_reset = comp.name;
                    });
                    ui::separator();
                }
                if (comp.snapshot) {
                    ui::menu_item(LYRA_ICON_NEW_FILE " Copy Component Values", [&]() {
                        (void)copy_component(context, node, comp.name);
                    });
                }
                if (comp.restore) {
                    ui::menu_item(LYRA_ICON_NEW_FILE " Paste Component Values", [&]() {
                        deferred_paste = comp.name;
                    },
                        has_copied_component(comp.name));
                }
                if (comp.remove_component) {
                    ui::separator();
                    ui::menu_item(LYRA_ICON_DELETE " Remove Component", [&]() {
                        deferred_remove = comp.name;
                    });
                }
            };

            if (comp.inspect_fields) {
                if (comp.set_disabled) {
                    ui::section(
                        component_title(comp),
                        component_icon(comp),
                        !is_disabled,
                        [&](const bool& enabled) {
                            (void)set_component_disabled(context, node, comp.name, !enabled);
                        },
                        comp_menu,
                        [&]() {
                            changed = comp.inspect_fields(world, node);
                        });
                } else {
                    ui::section(
                        component_title(comp),
                        component_icon(comp),
                        comp_menu,
                        [&]() {
                            changed = comp.inspect_fields(world, node);
                        });
                }
            } else {
                changed = comp.inspect(world, node);
            }

            if (changed) {
                if (truth) {
                    if (!already_tracking) {
                        flush_pending_edit(context, world);
                        truth->begin_modify_component(world, node.entity, comp.name, std::move(pre_comp), "Edit " + String(comp.name));
                        if (ui::is_any_item_active()) {
                            pending_edit = PendingEdit{true, node.entity, comp.name};
                        } else {
                            truth->end_modify(world, node.entity);
                        }
                    }
                    if (scene_mgr) {
                        scene_mgr->set_dirty(true);
                    }
                } else if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            }
        }

        if (!deferred_reset.empty()) {
            (void)reset_component(context, node, deferred_reset);
        }
        if (!deferred_paste.empty()) {
            (void)paste_component(context, node, deferred_paste);
        }
        if (!deferred_remove.empty()) {
            (void)remove_component(context, node, deferred_remove);
        }

        // searchable 'Add Component' picker button
        draw_add_component_picker(context, world, *scripting, node);

        // related systems
        draw_related_systems(*scripting, world, node);
    }
}
