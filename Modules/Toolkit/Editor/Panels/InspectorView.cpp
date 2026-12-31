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

template <typename T, typename F>
static void draw_component(CString label, CString icon, World& world, SceneNode node, F func)
{
    if (world.any_of<T>(node)) {
        auto& component = world.get_component<T>(node);
        ui::section(label, icon, [&]() {
            ui::properties([&]() {
                func(component);
            });
        });
    }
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
    // bind layout manager events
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

    // components
    Optional<TransformLocal> pre_xform;
    if (truth && world.any_of<TransformLocal>(node)) {
        bool already_tracking = pending_edit.active && pending_edit.entity == node.entity && pending_edit.component_name == "TransformLocal";
        if (!already_tracking) {
            pre_xform = world.get_component<TransformLocal>(node);
        }
    }

    bool xform_changed = false;
    draw_component<TransformLocal>("Transform", LYRA_ICON_TRANSFORM, world, node, [&](TransformLocal& transform) {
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

    // reflected components
    if (auto scripting = context.services.try_get<ScriptLayer*>()) {
        for (const auto& comp : scripting->get_components()) {
            if (StringView(comp.name) == "TransformLocal") {
                continue; // transform is drawn directly above with dirty flag handling
            }
            if (comp.has_component && comp.has_component(world, node) && comp.inspect) {
                bool          already_tracking = pending_edit.active && pending_edit.entity == node.entity && pending_edit.component_name == comp.name;
                ComponentData pre_comp;
                if (truth && comp.snapshot && !already_tracking) {
                    pre_comp = comp.snapshot(world, node);
                }

                bool changed = comp.inspect(world, node);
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
        }

        // related systems
        draw_related_systems(*scripting, world, node);
    }
}
