#include <fstream>

#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/FileSystem.hpp>
#include <Lyra/Utilities/Logger.h>

#include "HierarchyView.h"
#include "InspectorView.h"
#include "AssetBrowserView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorActions.h"

#define LYRA_INSPECTOR_WINDOW_NAME (LYRA_ICON_INSPECTOR " Inspector")

using namespace lyra;

struct ComponentSlotHookContext
{
    AppContext*    context = nullptr;
    InspectorView* view    = nullptr;
    Entity         entity  = entt::null;
    StringView     comp_name;
};

static String to_lower_copy(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static bool edit_component_reference_hook(void* user, CString label, GUID& id, UUID type_id, CString type_name)
{
    auto hook = static_cast<ComponentSlotHookContext*>(user);
    if (!hook || !hook->context || !hook->view) {
        return false;
    }

    String slot_key = "ent:" + std::to_string(static_cast<uint>(hook->entity)) + ":" +
                      String(hook->comp_name) + ":" + String(label ? label : "ref");
    return draw_asset_slot(*hook->context, hook->view->get_asset_picker(), slot_key, label, id, type_id, type_name);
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

static uint8_t compute_vec3_mixed_mask(const Vector3& ref, const Vector3& val)
{
    constexpr float k_eps = 1e-4f;
    uint8_t         mask  = 0;
    if (std::abs(ref.x - val.x) > k_eps) mask |= 1u << 0;
    if (std::abs(ref.y - val.y) > k_eps) mask |= 1u << 1;
    if (std::abs(ref.z - val.z) > k_eps) mask |= 1u << 2;
    return mask;
}

static uint8_t compute_axis_change_mask(const Vector3& before, const Vector3& after)
{
    constexpr float k_eps = 1e-5f;
    uint8_t         mask  = 0;
    if (std::abs(before.x - after.x) > k_eps) mask |= 1u << 0;
    if (std::abs(before.y - after.y) > k_eps) mask |= 1u << 1;
    if (std::abs(before.z - after.z) > k_eps) mask |= 1u << 2;
    return mask;
}

static bool is_standard_pbr_param(StringView key)
{
    return key == "base_color" || key == "emissive" || key == "metallic" ||
           key == "roughness" || key == "clear_coat" || key == "clear_coat_roughness" ||
           key == "occlusion" || key == "alpha_cutoff" || key == "normal_scale";
}

static bool is_standard_pbr_texture(StringView key)
{
    return key == "albedo_map" || key == "normal_map" || key == "metallic_roughness_map" ||
           key == "emissive_map" || key == "occlusion_map";
}

static bool read_text_file(const Path& file_path, String& out_text)
{
    std::ifstream f(file_path);
    if (!f.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out_text = ss.str();
    return true;
}

static bool write_text_file(const Path& file_path, StringView text)
{
    std::ofstream f(file_path, std::ios::trunc);
    if (!f.is_open()) {
        return false;
    }
    f << text;
    return f.good();
}

static bool draw_json_object_fields(JSON& obj, StringView key_prefix, bool read_only)
{
    if (!obj.is_object()) {
        return false;
    }

    Vector<String> keys;
    keys.reserve(obj.size());
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        keys.push_back(it.key());
    }
    std::sort(keys.begin(), keys.end());

    bool changed = false;
    for (const auto& key : keys) {
        if (key == "guid" || key == "type" || key == "dependencies" || key == "thumbnail" || key == "source_hash" || key == "cooked_path") {
            continue;
        }

        auto&  val        = obj[key];
        String field_name = key_prefix.empty() ? key : (String(key_prefix) + "." + key);

        if (val.is_boolean()) {
            bool b = val.get<bool>();
            ui::disabled(read_only, [&]() {
                ui::toggle(field_name.c_str(), b, [&](const bool& nv) {
                    val     = nv;
                    changed = true;
                });
            });
        } else if (val.is_number_integer()) {
            int i = val.get<int>();
            ui::disabled(read_only, [&]() {
                ui::integer(field_name.c_str(), i, [&]() {
                    val     = i;
                    changed = true;
                });
            });
        } else if (val.is_number_float()) {
            float f = val.get<float>();
            ui::disabled(read_only, [&]() {
                ui::number(field_name.c_str(), f, [&]() {
                    val     = f;
                    changed = true;
                });
            });
        } else if (val.is_string()) {
            String s = val.get<String>();
            char   buf[256];
            memset(buf, 0, sizeof(buf));
            strncpy_s(buf, sizeof(buf), s.c_str(), sizeof(buf) - 1);
            ui::disabled(read_only, [&]() {
                ui::text(field_name.c_str(), buf, sizeof(buf), [&]() {
                    if (s != buf) {
                        val     = String(buf);
                        changed = true;
                    }
                });
            });
        } else if (val.is_object()) {
            if (draw_json_object_fields(val, field_name, read_only)) {
                changed = true;
            }
        }
    }
    return changed;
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

// -----------------------------------------------------------------------------
// InspectorView Lifecycle
// -----------------------------------------------------------------------------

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

    auto selection = context.services.try_get<HierarchyView::Selection*>();
    auto browser   = context.services.try_get<AssetBrowserView*>();
    auto world     = context.services.try_get<World*>();

    if (!locked) {
        // synchronize focus between Hierarchy/Scene entity selection and AssetBrowserView file selection
        Entity cur_primary = selection ? selection->node.entity : entt::null;
        usize  cur_count   = selection ? selection->count() : 0;
        if (cur_primary != last_selected_entity || cur_count != last_selection_count) {
            last_selected_entity = cur_primary;
            last_selection_count = cur_count;
            if (cur_count > 0) {
                clear_inspected_asset();
            }
        }
        if (browser && browser->get_selection_version() != last_asset_selection_version) {
            last_asset_selection_version = browser->get_selection_version();
            if (auto sel_path = browser->get_selected_asset_path()) {
                (void)inspect_asset(context, *sel_path, browser->get_selected_asset_vpath());
            }
        }
        last_seen_entities = get_selected_entities(context);
    } else if (world && !locked_on_asset) {
        locked_entities.erase(
            std::remove_if(locked_entities.begin(), locked_entities.end(), [&](Entity e) {
                return e == entt::null || !world->registry.valid(e);
            }),
            locked_entities.end());
    }

    ui::workspace::dock_default(LYRA_INSPECTOR_WINDOW_NAME, ui::Area::Right);

    ui::panel(LYRA_INSPECTOR_WINDOW_NAME, p_open, [&]() {
        bool show_asset = locked ? (locked_on_asset && is_inspecting_asset()) : is_inspecting_asset();
        if (show_asset) {
            draw_asset_inspector(context);
        } else if (world) {
            Vector<Entity> targets = get_inspected_entities(context);
            if (targets.size() > 1) {
                draw_multi_inspector(context, *world, targets);
            } else {
                SceneNode target_node = targets.empty() ? SceneNode{} : SceneNode(targets[0]);
                draw_inspector(context, *world, target_node);
            }
        }
        render_asset_picker_modal(context, asset_picker);
    });
}

// -----------------------------------------------------------------------------
// Inspector Lock (Pin) Controls
// -----------------------------------------------------------------------------

void InspectorView::set_locked(AppContext& context, bool lock)
{
    if (lock) {
        locked = true;
        if (is_inspecting_asset()) {
            locked_on_asset = true;
            locked_entities.clear();
        } else {
            locked_on_asset = false;
            locked_entities = get_selected_entities(context);
        }
        return;
    }

    locked          = false;
    locked_on_asset = false;
    locked_entities.clear();

    if (auto browser = context.services.try_get<AssetBrowserView*>()) {
        last_asset_selection_version = browser->get_selection_version();
    }
    if (auto selection = context.services.try_get<HierarchyView::Selection*>()) {
        last_selected_entity = selection->node.entity;
        last_selection_count = selection->count();
        if (selection->count() > 0) {
            clear_inspected_asset();
        }
    }
}

void InspectorView::set_locked(bool lock)
{
    if (lock) {
        locked = true;
        if (is_inspecting_asset()) {
            locked_on_asset = true;
            locked_entities.clear();
        } else {
            locked_on_asset = false;
            locked_entities = last_seen_entities;
        }
        return;
    }

    locked          = false;
    locked_on_asset = false;
    locked_entities.clear();
}

Vector<Entity> InspectorView::get_inspected_entities(AppContext& context) const
{
    auto world = context.services.try_get<World*>();
    if (!world) {
        return {};
    }

    if (locked) {
        if (locked_on_asset) {
            return {};
        }
        Vector<Entity> valid;
        valid.reserve(locked_entities.size());
        for (Entity e : locked_entities) {
            if (e != entt::null && world->registry.valid(e)) {
                valid.push_back(e);
            }
        }
        return valid;
    }

    auto selection = context.services.try_get<HierarchyView::Selection*>();
    if (!selection) {
        return {};
    }

    Vector<Entity> out;
    if (!selection->entities.empty()) {
        out.reserve(selection->entities.size());
        for (Entity e : selection->entities) {
            if (e != entt::null && world->registry.valid(e)) {
                out.push_back(e);
            }
        }
    } else if (selection->node.entity != entt::null && world->registry.valid(selection->node.entity)) {
        out.push_back(selection->node.entity);
    }
    return out;
}

void InspectorView::draw_lock_button(AppContext& context)
{
    ui::toggle_button(locked ? "Locked" : "Lock", locked, ui::StatusRole::Warning, [&](bool val) {
        set_locked(context, val);
    });
    ui::tooltip(locked ? "Unlock Inspector to follow selection" : "Lock Inspector to current target");
}

// -----------------------------------------------------------------------------
// Component Authoring Actions
// -----------------------------------------------------------------------------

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

// -----------------------------------------------------------------------------
// Multi-Entity Batch Inspection & Editing
// -----------------------------------------------------------------------------

Vector<const ComponentDescriptor*> InspectorView::collect_common_components(
    const World&       world,
    const ScriptLayer& scripting,
    View<Entity>       targets) const
{
    Vector<const ComponentDescriptor*> common;
    if (targets.empty()) {
        return common;
    }

    for (const auto& comp : scripting.get_components()) {
        if (!comp.name || StringView(comp.name) == "TransformLocal" || !comp.has_component) {
            continue;
        }
        bool on_all = true;
        for (Entity e : targets) {
            if (e == entt::null || !world.registry.valid(e) || !comp.has_component(world, SceneNode(e))) {
                on_all = false;
                break;
            }
        }
        if (on_all) {
            common.push_back(&comp);
        }
    }
    return common;
}

bool InspectorView::batch_set_position(AppContext& context, View<Entity> targets, const Vector3& position, uint8_t axis_mask)
{
    auto world     = context.services.try_get<World*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world || targets.empty() || axis_mask == 0) {
        return false;
    }

    flush_pending_edit(context, *world);
    ScopedTransaction tx(truth, "Batch Position (" + std::to_string(targets.size()) + " Entities)");

    bool any_changed = false;
    for (Entity e : targets) {
        if (e == entt::null || !world->registry.valid(e) || !world->any_of<TransformLocal>(e)) {
            continue;
        }
        auto& xform = world->get_component<TransformLocal>(e);
        if (truth) {
            truth->begin_modify(*world, e, "Batch Position");
        }
        if (axis_mask & (1u << 0)) xform.position.x = position.x;
        if (axis_mask & (1u << 1)) xform.position.y = position.y;
        if (axis_mask & (1u << 2)) xform.position.z = position.z;
        xform.flags.set(TransformFlag::LOCAL_DIRTY);
        if (truth) {
            truth->end_modify(*world, e);
        }
        any_changed = true;
    }

    if (any_changed && scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return any_changed;
}

bool InspectorView::batch_set_rotation_euler(AppContext& context, View<Entity> targets, const Vector3& euler_deg, uint8_t axis_mask)
{
    auto world     = context.services.try_get<World*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world || targets.empty() || axis_mask == 0) {
        return false;
    }

    flush_pending_edit(context, *world);
    ScopedTransaction tx(truth, "Batch Rotation (" + std::to_string(targets.size()) + " Entities)");

    bool any_changed = false;
    for (Entity e : targets) {
        if (e == entt::null || !world->registry.valid(e) || !world->any_of<TransformLocal>(e)) {
            continue;
        }
        auto&   xform = world->get_component<TransformLocal>(e);
        Vector3 euler = glm::degrees(glm::eulerAngles(xform.rotation));
        if (truth) {
            truth->begin_modify(*world, e, "Batch Rotation");
        }
        if (axis_mask & (1u << 0)) euler.x = euler_deg.x;
        if (axis_mask & (1u << 1)) euler.y = euler_deg.y;
        if (axis_mask & (1u << 2)) euler.z = euler_deg.z;
        xform.rotation = Quaternion(glm::radians(euler));
        xform.flags.set(TransformFlag::LOCAL_DIRTY);
        if (truth) {
            truth->end_modify(*world, e);
        }
        any_changed = true;
    }

    if (any_changed && scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return any_changed;
}

bool InspectorView::batch_set_scale(AppContext& context, View<Entity> targets, const Vector3& scale, uint8_t axis_mask)
{
    auto world     = context.services.try_get<World*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world || targets.empty() || axis_mask == 0) {
        return false;
    }

    flush_pending_edit(context, *world);
    ScopedTransaction tx(truth, "Batch Scale (" + std::to_string(targets.size()) + " Entities)");

    bool any_changed = false;
    for (Entity e : targets) {
        if (e == entt::null || !world->registry.valid(e) || !world->any_of<TransformLocal>(e)) {
            continue;
        }
        auto& xform = world->get_component<TransformLocal>(e);
        if (truth) {
            truth->begin_modify(*world, e, "Batch Scale");
        }
        if (axis_mask & (1u << 0)) xform.scale.x = scale.x;
        if (axis_mask & (1u << 1)) xform.scale.y = scale.y;
        if (axis_mask & (1u << 2)) xform.scale.z = scale.z;
        xform.flags.set(TransformFlag::LOCAL_DIRTY);
        if (truth) {
            truth->end_modify(*world, e);
        }
        any_changed = true;
    }

    if (any_changed && scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return any_changed;
}

bool InspectorView::batch_add_component(AppContext& context, View<Entity> targets, StringView type_name)
{
    auto truth = context.services.try_get<EditorTruth*>();
    if (targets.empty()) {
        return false;
    }

    ScopedTransaction tx(truth, "Batch Add " + String(type_name));
    bool              any_added = false;
    for (Entity e : targets) {
        if (add_component(context, SceneNode(e), type_name)) {
            any_added = true;
        }
    }
    return any_added;
}

bool InspectorView::batch_remove_component(AppContext& context, View<Entity> targets, StringView type_name)
{
    auto truth = context.services.try_get<EditorTruth*>();
    if (targets.empty() || type_name == "TransformLocal") {
        return false;
    }

    ScopedTransaction tx(truth, "Batch Remove " + String(type_name));
    bool              any_removed = false;
    for (Entity e : targets) {
        if (remove_component(context, SceneNode(e), type_name)) {
            any_removed = true;
        }
    }
    return any_removed;
}

bool InspectorView::batch_reset_component(AppContext& context, View<Entity> targets, StringView type_name)
{
    auto truth = context.services.try_get<EditorTruth*>();
    if (targets.empty()) {
        return false;
    }

    ScopedTransaction tx(truth, "Batch Reset " + String(type_name));
    bool              any_reset = false;
    for (Entity e : targets) {
        if (reset_component(context, SceneNode(e), type_name)) {
            any_reset = true;
        }
    }
    return any_reset;
}

bool InspectorView::batch_set_component_disabled(AppContext& context, View<Entity> targets, StringView type_name, bool disabled)
{
    auto truth = context.services.try_get<EditorTruth*>();
    if (targets.empty() || type_name == "TransformLocal") {
        return false;
    }

    String            verb = disabled ? "Batch Disable " : "Batch Enable ";
    ScopedTransaction tx(truth, verb + String(type_name));
    bool              any_changed = false;
    for (Entity e : targets) {
        if (set_component_disabled(context, SceneNode(e), type_name, disabled)) {
            any_changed = true;
        }
    }
    return any_changed;
}

// -----------------------------------------------------------------------------
// Live Asset Inspector Mode
// -----------------------------------------------------------------------------

bool InspectorView::inspect_asset(AppContext& context, const Path& file_path, StringView vpath)
{
    std::error_code ec;
    if (file_path.empty() || !fs::exists(file_path, ec) || !fs::is_regular_file(file_path, ec)) {
        return false;
    }

    InspectedAssetState next{};
    next.file_path = file_path;
    next.vpath     = String(vpath);

    auto browser = context.services.try_get<AssetBrowserView*>();
    if (next.vpath.empty() && browser) {
        Path rel_app = fs::relative(file_path, browser->get_app_root(), ec);
        if (!ec && !rel_app.empty() && *rel_app.begin() != "..") {
            next.vpath = VFSPath(vfs::SchemeApp, rel_app.generic_string()).to_string();
        } else if (!browser->get_sys_root().empty()) {
            ec.clear();
            Path rel_sys = fs::relative(file_path, browser->get_sys_root(), ec);
            if (!ec && !rel_sys.empty() && *rel_sys.begin() != "..") {
                next.vpath = VFSPath(vfs::SchemeSys, rel_sys.generic_string()).to_string();
            }
        }
    }

    VFSPath parsed_vp = VFSPath::parse(next.vpath);
    next.read_only    = parsed_vp.is_valid() && parsed_vp.scheme == vfs::SchemeSys;

    auto ams = context.services.try_get<AssetServer*>();
    if (ams && !next.vpath.empty()) {
        next.guid = ams->get_guid(next.vpath.c_str());
    }

    String ext = to_lower_copy(file_path.extension().string());

    if (ext == ".mat" || ext == ".material") {
        next.kind    = InspectedAssetKind::MATERIAL;
        bool loaded  = false;
        auto floader = context.services.try_get<FileLoader*>();
        // read directly from the file first so open/revert always reflects current disk bytes synchronously
        if (floader && !next.vpath.empty()) {
            auto api = MaterialAsset::loader();
            if (api.load && api.unload) {
                if (void* raw = api.load(floader, next.vpath.c_str())) {
                    next.material = *static_cast<const MaterialAsset*>(raw);
                    api.unload(raw);
                    loaded = true;
                }
            }
        }
        if (!loaded && ams && !next.vpath.empty()) {
            if (auto res = ams->load_asset<MaterialAsset>(next.vpath.c_str()); res && res->valid()) {
                next.guid = res->guid;
                if (auto pinned = ams->get_asset(*res)) {
                    next.material = *pinned;
                    loaded        = true;
                }
            }
        }
        if (next.guid == 0 && !next.vpath.empty()) {
            next.guid = deterministic_guid(0, next.vpath);
        }
        // ensure RenderWorld has an entry ready for live parameter/texture updates
        if (auto rw = context.services.try_get<RenderWorld*>(); rw && next.guid != 0) {
            rw->register_material(next.guid, next.material);
        }
    } else if (ext == ".matshader") {
        next.kind = InspectedAssetKind::MATERIAL_SHADER;
        MaterialValidationOptions opts{};
        opts.fs_loader  = context.services.try_get<FileLoader*>();
        next.validation = MaterialShaderAsset::validate_file(file_path, opts, &next.matshader);
    } else if (ext == ".pipeline") {
        next.kind = InspectedAssetKind::PIPELINE;
        String text;
        if (read_text_file(file_path, text)) {
            next.pipeline = PipelineAsset::deserialize_toml(text);
        }
    } else if (ext == ".import") {
        next.kind        = InspectedAssetKind::IMPORT_META;
        next.import_path = file_path;
    } else {
        next.kind = InspectedAssetKind::GENERIC;
    }

    // load direct or sidecar .import metadata JSON if present
    if (next.kind == InspectedAssetKind::IMPORT_META) {
        next.import_path = file_path;
    } else {
        Path sidecar = Path(file_path.string() + ".import");
        if (fs::exists(sidecar, ec) && fs::is_regular_file(sidecar, ec)) {
            next.import_path = sidecar;
        }
    }

    if (!next.import_path.empty()) {
        try {
            std::ifstream f(next.import_path);
            if (f.is_open()) {
                next.import_json = JSON::parse(f);
                next.has_import  = next.import_json.is_object();
            }
        } catch (...) {
            next.has_import = false;
        }
    }

    inspected_asset = std::move(next);
    return true;
}

void InspectorView::clear_inspected_asset()
{
    inspected_asset = {};
}

bool InspectorView::set_inspected_material_param(AppContext& context, StringView key, const MaterialParamValue& value)
{
    if (inspected_asset.kind != InspectedAssetKind::MATERIAL) {
        return false;
    }

    auto& mat = inspected_asset.material;
    mat.set(key, value);

    // mirror into transitional PBR fields
    if (key == "base_color") {
        if (auto v = std::get_if<Vector4>(&value)) mat.base_color_factor = *v;
    } else if (key == "emissive") {
        if (auto v3 = std::get_if<Vector3>(&value)) {
            mat.emissive_factor = *v3;
        } else if (auto v4 = std::get_if<Vector4>(&value)) {
            mat.emissive_factor = Vector3(*v4);
        }
    } else if (key == "metallic") {
        if (auto v = std::get_if<float>(&value)) mat.metallic_factor = *v;
    } else if (key == "roughness") {
        if (auto v = std::get_if<float>(&value)) mat.roughness_factor = *v;
    } else if (key == "clear_coat") {
        if (auto v = std::get_if<float>(&value)) mat.clear_coat_factor = *v;
    } else if (key == "clear_coat_roughness") {
        if (auto v = std::get_if<float>(&value)) mat.clear_coat_roughness = *v;
    } else if (key == "occlusion") {
        if (auto v = std::get_if<float>(&value)) mat.occlusion_strength = *v;
    } else if (key == "alpha_cutoff") {
        if (auto v = std::get_if<float>(&value)) mat.alpha_cutoff = *v;
    } else if (key == "normal_scale") {
        if (auto v = std::get_if<float>(&value)) mat.normal_scale = *v;
    }

    inspected_asset.dirty = true;

    if (auto rw = context.services.try_get<RenderWorld*>(); rw && inspected_asset.guid != 0) {
        if (!rw->set_material_param(inspected_asset.guid, key, value)) {
            rw->register_material(inspected_asset.guid, mat);
            (void)rw->set_material_param(inspected_asset.guid, key, value);
        }
    }
    return true;
}

bool InspectorView::set_inspected_material_texture(AppContext& context, StringView key, TextureAssetHandle texture)
{
    if (inspected_asset.kind != InspectedAssetKind::MATERIAL) {
        return false;
    }

    auto& mat = inspected_asset.material;
    mat.set_texture(key, texture);

    if (key == "albedo_map") {
        mat.albedo_map = texture;
    } else if (key == "normal_map") {
        mat.normal_map = texture;
    } else if (key == "metallic_roughness_map") {
        mat.metallic_roughness_map = texture;
    } else if (key == "emissive_map") {
        mat.emissive_map = texture;
    } else if (key == "occlusion_map") {
        mat.occlusion_map = texture;
    }

    inspected_asset.dirty = true;

    if (auto rw = context.services.try_get<RenderWorld*>(); rw && inspected_asset.guid != 0) {
        rw->register_material(inspected_asset.guid, mat);
        (void)rw->set_material_texture(inspected_asset.guid, key, texture);
    }
    return true;
}

void InspectorView::sync_material_to_render_world(AppContext& context)
{
    if (inspected_asset.kind != InspectedAssetKind::MATERIAL || inspected_asset.guid == 0) {
        return;
    }
    if (auto rw = context.services.try_get<RenderWorld*>()) {
        rw->register_material(inspected_asset.guid, inspected_asset.material);
    }
}

bool InspectorView::save_import_metadata(AppContext& context, bool trigger_reimport)
{
    if (!inspected_asset.has_import || inspected_asset.import_path.empty() || inspected_asset.read_only) {
        return false;
    }

    if (!write_text_file(inspected_asset.import_path, inspected_asset.import_json.dump(2))) {
        inspected_asset.status_notice = "Failed to save .import metadata";
        return false;
    }

    inspected_asset.import_dirty = false;
    if (inspected_asset.kind == InspectedAssetKind::IMPORT_META) {
        inspected_asset.dirty = false;
    }
    inspected_asset.status_notice = "Saved .import metadata";

    if (trigger_reimport) {
        if (auto ams = context.services.try_get<AssetServer*>()) {
            Path source_path = inspected_asset.import_path;
            source_path.replace_extension(""); // strip .import
            if (fs::exists(source_path) && ams->has_cooker_for(source_path)) {
                auto [full_path, rel_path] = ams->resolve_asset_path(source_path);
                if (!rel_path.empty()) {
                    (void)ams->import_asset(rel_path, true);
                    inspected_asset.status_notice = "Saved & queued re-import";
                }
            }
        }
    }
    return true;
}

bool InspectorView::save_inspected_asset(AppContext& context)
{
    if (!is_inspecting_asset() || inspected_asset.read_only || inspected_asset.file_path.empty()) {
        return false;
    }

    auto   ams = context.services.try_get<AssetServer*>();
    String path_str(inspected_asset.file_path.string());

    switch (inspected_asset.kind) {
        case InspectedAssetKind::MATERIAL:
        {
            bool ok = false;
            if (ams) {
                auto res = ams->save_asset(inspected_asset.material, path_str.c_str());
                ok       = res.has_value();
            }
            if (!ok) {
                auto saver = MaterialAsset::saver();
                if (saver.save) {
                    ok = saver.save(&inspected_asset.material, path_str.c_str());
                }
            }
            if (!ok) {
                inspected_asset.status_notice = "Failed to save material";
                return false;
            }
            sync_material_to_render_world(context);
            if (ams && inspected_asset.guid != 0) {
                ams->reload_asset(inspected_asset.guid);
            }
            inspected_asset.dirty         = false;
            inspected_asset.status_notice = "Material saved";
            return true;
        }
        case InspectedAssetKind::MATERIAL_SHADER:
        {
            bool ok = false;
            if (ams) {
                auto res = ams->save_asset(inspected_asset.matshader, path_str.c_str());
                ok       = res.has_value();
            }
            if (!ok) {
                auto saver = MaterialShaderAsset::saver();
                if (saver.save) {
                    ok = saver.save(&inspected_asset.matshader, path_str.c_str());
                }
            }
            if (!ok) {
                inspected_asset.status_notice = "Failed to save .matshader";
                return false;
            }
            MaterialValidationOptions opts{};
            opts.fs_loader                = context.services.try_get<FileLoader*>();
            inspected_asset.validation    = MaterialShaderAsset::validate_file(inspected_asset.file_path, opts);
            inspected_asset.dirty         = false;
            inspected_asset.status_notice = "Material shader saved";
            return true;
        }
        case InspectedAssetKind::PIPELINE:
        {
            String toml_text = inspected_asset.pipeline.serialize_toml();
            if (!write_text_file(inspected_asset.file_path, toml_text)) {
                inspected_asset.status_notice = "Failed to save .pipeline";
                return false;
            }
            inspected_asset.dirty         = false;
            inspected_asset.status_notice = "Pipeline saved";
            return true;
        }
        case InspectedAssetKind::IMPORT_META:
            return save_import_metadata(context, false);
        case InspectedAssetKind::GENERIC:
            if (inspected_asset.has_import && inspected_asset.import_dirty) {
                return save_import_metadata(context, false);
            }
            return false;
        case InspectedAssetKind::NONE:
        default:
            return false;
    }
}

bool InspectorView::revert_inspected_asset(AppContext& context)
{
    if (!is_inspecting_asset() || inspected_asset.file_path.empty()) {
        return false;
    }
    Path   path  = inspected_asset.file_path;
    String vpath = inspected_asset.vpath;
    return inspect_asset(context, path, vpath);
}

const MaterialAsset* InspectorView::get_inspected_material() const
{
    return (inspected_asset.kind == InspectedAssetKind::MATERIAL) ? &inspected_asset.material : nullptr;
}

const MaterialShaderAsset* InspectorView::get_inspected_matshader() const
{
    return (inspected_asset.kind == InspectedAssetKind::MATERIAL_SHADER) ? &inspected_asset.matshader : nullptr;
}

const PipelineAsset* InspectorView::get_inspected_pipeline() const
{
    return (inspected_asset.kind == InspectedAssetKind::PIPELINE) ? &inspected_asset.pipeline : nullptr;
}

// -----------------------------------------------------------------------------
// Asset Inspector Rendering
// -----------------------------------------------------------------------------

void InspectorView::draw_asset_inspector(AppContext& context)
{
    String title = inspected_asset.file_path.filename().string();
    if (inspected_asset.dirty || inspected_asset.import_dirty) {
        title += " *";
    }

    ui::row([&]() {
        ui::label(LYRA_ICON_FILE);
        ui::label(title.c_str());
        ui::spacer();
        if (inspected_asset.read_only) {
            ui::badge("Read-Only", ui::StatusRole::Muted);
        }
        draw_lock_button(context);
        ui::button("Close", [&]() {
            if (locked) {
                set_locked(context, false);
            }
            clear_inspected_asset();
        },
            ui::ButtonRole::Ghost);
    });

    if (!inspected_asset.vpath.empty()) {
        ui::label(inspected_asset.vpath.c_str(), ui::StatusRole::Muted);
    }

    if (!inspected_asset.read_only && inspected_asset.kind != InspectedAssetKind::GENERIC) {
        ui::row([&]() {
            ui::disabled(!inspected_asset.dirty && !inspected_asset.import_dirty, [&]() {
                ui::button(LYRA_ICON_SAVE " Save", [&]() {
                    (void)save_inspected_asset(context);
                },
                    ui::ButtonRole::Primary);
                ui::button(LYRA_ICON_REFRESH " Revert", [&]() {
                    (void)revert_inspected_asset(context);
                });
            });
        });
    }

    if (!inspected_asset.status_notice.empty()) {
        ui::label(inspected_asset.status_notice.c_str(), ui::StatusRole::Info);
    }

    ui::separator();

    switch (inspected_asset.kind) {
        case InspectedAssetKind::MATERIAL:
            draw_material_inspector(context);
            break;
        case InspectedAssetKind::MATERIAL_SHADER:
            draw_matshader_inspector(context);
            break;
        case InspectedAssetKind::PIPELINE:
            draw_pipeline_inspector(context);
            break;
        case InspectedAssetKind::IMPORT_META:
            draw_import_metadata_section(context, true);
            break;
        case InspectedAssetKind::GENERIC:
            ui::label("Generic asset file", ui::StatusRole::Muted);
            break;
        case InspectedAssetKind::NONE:
        default:
            break;
    }

    if (inspected_asset.kind != InspectedAssetKind::IMPORT_META && inspected_asset.has_import) {
        draw_import_metadata_section(context, false);
    }
}

void InspectorView::draw_material_inspector(AppContext& context)
{
    auto& mat       = inspected_asset.material;
    bool  read_only = inspected_asset.read_only;

    ui::section("Shader", LYRA_ICON_SETTINGS, [&]() {
        ui::properties([&]() {
            char shader_buf[128];
            memset(shader_buf, 0, sizeof(shader_buf));
            strncpy_s(shader_buf, sizeof(shader_buf), mat.shader_id.c_str(), sizeof(shader_buf) - 1);
            ui::disabled(read_only, [&]() {
                ui::text("Shader ID", shader_buf, sizeof(shader_buf), [&]() {
                    if (mat.shader_id != shader_buf) {
                        mat.shader_id         = shader_buf;
                        inspected_asset.dirty = true;
                        sync_material_to_render_world(context);
                    }
                });
            });

            char custom_buf[256];
            memset(custom_buf, 0, sizeof(custom_buf));
            strncpy_s(custom_buf, sizeof(custom_buf), mat.custom_shader_path.c_str(), sizeof(custom_buf) - 1);
            ui::disabled(read_only, [&]() {
                ui::text("Custom Shader", custom_buf, sizeof(custom_buf), [&]() {
                    if (mat.custom_shader_path != custom_buf) {
                        mat.custom_shader_path = custom_buf;
                        inspected_asset.dirty  = true;
                        sync_material_to_render_world(context);
                    }
                });
            });
        });

        if (!read_only) {
            constexpr CString presets[] = {"lyra:Standard", "lyra:Unlit", "lyra:Clearcoat", "lyra:Subsurface", "lyra:Toon"};
            ui::row([&]() {
                for (CString preset : presets) {
                    bool active = (mat.shader_id == preset);
                    ui::button(preset + 5, [&, preset]() {
                        mat.shader_id         = preset;
                        inspected_asset.dirty = true;
                        sync_material_to_render_world(context);
                    },
                        active ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);
                }
            });
        }
    });

    ui::section("Surface Parameters", LYRA_ICON_SCENE, [&]() {
        ui::disabled(read_only, [&]() {
            ui::properties([&]() {
                ui::ColorConfig rgba_cfg;
                rgba_cfg.alpha = true;
                ui::color("Base Color", mat.base_color_factor, [&]() {
                    (void)set_inspected_material_param(context, "base_color", mat.base_color_factor);
                },
                    rgba_cfg);

                ui::ColorConfig hdr_cfg;
                hdr_cfg.hdr = true;
                ui::color("Emissive", mat.emissive_factor, [&]() {
                    (void)set_inspected_material_param(context, "emissive", mat.emissive_factor);
                },
                    hdr_cfg);

                ui::ScalarConfig unit_cfg{0.01f, 0.0f, 1.0f, 0.0f};
                ui::number("Metallic", mat.metallic_factor, [&]() {
                    (void)set_inspected_material_param(context, "metallic", mat.metallic_factor);
                },
                    unit_cfg);

                ui::number("Roughness", mat.roughness_factor, [&]() {
                    (void)set_inspected_material_param(context, "roughness", mat.roughness_factor);
                },
                    unit_cfg);

                ui::number("Clear Coat", mat.clear_coat_factor, [&]() {
                    (void)set_inspected_material_param(context, "clear_coat", mat.clear_coat_factor);
                },
                    unit_cfg);

                ui::number("Clear Coat Roughness", mat.clear_coat_roughness, [&]() {
                    (void)set_inspected_material_param(context, "clear_coat_roughness", mat.clear_coat_roughness);
                },
                    unit_cfg);

                ui::number("Occlusion", mat.occlusion_strength, [&]() {
                    (void)set_inspected_material_param(context, "occlusion", mat.occlusion_strength);
                },
                    unit_cfg);

                ui::ScalarConfig normal_cfg{0.02f, 0.0f, 4.0f, 1.0f};
                ui::number("Normal Scale", mat.normal_scale, [&]() {
                    (void)set_inspected_material_param(context, "normal_scale", mat.normal_scale);
                },
                    normal_cfg);

                ui::number("Alpha Cutoff", mat.alpha_cutoff, [&]() {
                    (void)set_inspected_material_param(context, "alpha_cutoff", mat.alpha_cutoff);
                },
                    unit_cfg);
            });
        });
    });

    ui::section("Textures", LYRA_ICON_FILE, [&]() {
        ui::disabled(read_only, [&]() {
            ui::properties([&]() {
                auto draw_tex_slot = [&](CString label, CString key, TextureAssetHandle& handle) {
                    GUID   guid     = handle.guid;
                    String slot_key = String("mat_tex:") + key;
                    if (draw_asset_slot(context, asset_picker, slot_key, label, guid, TextureAsset::type, "TextureAssetHandle")) {
                        handle = TextureAssetHandle(guid);
                        (void)set_inspected_material_texture(context, key, handle);
                    }
                };

                draw_tex_slot("Albedo Map", "albedo_map", mat.albedo_map);
                draw_tex_slot("Normal Map", "normal_map", mat.normal_map);
                draw_tex_slot("Metallic Roughness", "metallic_roughness_map", mat.metallic_roughness_map);
                draw_tex_slot("Emissive Map", "emissive_map", mat.emissive_map);
                draw_tex_slot("Occlusion Map", "occlusion_map", mat.occlusion_map);

                Vector<String> custom_tex_keys;
                for (const auto& [k, _] : mat.textures) {
                    if (!is_standard_pbr_texture(k)) {
                        custom_tex_keys.push_back(k);
                    }
                }
                std::sort(custom_tex_keys.begin(), custom_tex_keys.end());
                for (const auto& k : custom_tex_keys) {
                    GUID   guid     = mat.textures[k].guid;
                    String slot_key = "mat_custom_tex:" + k;
                    if (draw_asset_slot(context, asset_picker, slot_key, k.c_str(), guid, TextureAsset::type, "TextureAssetHandle")) {
                        (void)set_inspected_material_texture(context, k, TextureAssetHandle(guid));
                    }
                }
            });
        });
    });

    // dynamic custom shader parameters beyond standard PBR keys
    Vector<String> custom_param_keys;
    for (const auto& [k, _] : mat.params) {
        if (!is_standard_pbr_param(k)) {
            custom_param_keys.push_back(k);
        }
    }
    if (!custom_param_keys.empty()) {
        std::sort(custom_param_keys.begin(), custom_param_keys.end());
        ui::section("Custom Parameters", LYRA_ICON_SETTINGS, [&]() {
            ui::disabled(read_only, [&]() {
                ui::properties([&]() {
                    for (const auto& key : custom_param_keys) {
                        auto& val = mat.params[key];
                        std::visit([&](auto& v) {
                            using T = std::decay_t<decltype(v)>;
                            if constexpr (std::is_same_v<T, bool>) {
                                ui::toggle(key.c_str(), v, [&](const bool&) {
                                    (void)set_inspected_material_param(context, key, v);
                                });
                            } else if constexpr (std::is_same_v<T, int>) {
                                ui::integer(key.c_str(), v, [&]() {
                                    (void)set_inspected_material_param(context, key, v);
                                });
                            } else if constexpr (std::is_same_v<T, uint>) {
                                int iv = static_cast<int>(v);
                                ui::integer(key.c_str(), iv, [&]() {
                                    v = static_cast<uint>(std::max(0, iv));
                                    (void)set_inspected_material_param(context, key, v);
                                });
                            } else if constexpr (std::is_same_v<T, float>) {
                                ui::number(key.c_str(), v, [&]() {
                                    (void)set_inspected_material_param(context, key, v);
                                });
                            } else if constexpr (std::is_same_v<T, Vector2>) {
                                ui::vec2(key.c_str(), v, [&]() {
                                    (void)set_inspected_material_param(context, key, v);
                                });
                            } else if constexpr (std::is_same_v<T, Vector3>) {
                                ui::vec3(key.c_str(), v, [&]() {
                                    (void)set_inspected_material_param(context, key, v);
                                });
                            } else if constexpr (std::is_same_v<T, Vector4>) {
                                ui::ColorConfig cfg;
                                cfg.alpha = true;
                                ui::color(key.c_str(), v, [&]() {
                                    (void)set_inspected_material_param(context, key, v);
                                },
                                    cfg);
                            }
                        },
                            val);
                    }
                });
            });
        });
    }

    ui::section("Pipeline State", LYRA_ICON_SETTINGS, [&]() {
        ui::disabled(read_only, [&]() {
            ui::properties([&]() {
                ui::enumeration<MaterialBlendMode>("Blend Mode", mat.blend_mode, [&](const MaterialBlendMode&) {
                    inspected_asset.dirty = true;
                    sync_material_to_render_world(context);
                });
                ui::enumeration<GPUCullMode>("Cull Mode", mat.cull_mode, [&](const GPUCullMode&) {
                    inspected_asset.dirty = true;
                    sync_material_to_render_world(context);
                });
                ui::toggle("Depth Write", mat.depth_write, [&](const bool&) {
                    inspected_asset.dirty = true;
                    sync_material_to_render_world(context);
                });
                ui::toggle("Depth Test", mat.depth_test, [&](const bool&) {
                    inspected_asset.dirty = true;
                    sync_material_to_render_world(context);
                });
            });
        });
    });
}

void InspectorView::draw_matshader_inspector(AppContext& context)
{
    auto& shader    = inspected_asset.matshader;
    bool  read_only = inspected_asset.read_only;

    ui::section("Material Shader", LYRA_ICON_SETTINGS, [&]() {
        ui::disabled(read_only, [&]() {
            ui::properties([&]() {
                auto text_prop = [&](CString label, String& target) {
                    char buf[256];
                    memset(buf, 0, sizeof(buf));
                    strncpy_s(buf, sizeof(buf), target.c_str(), sizeof(buf) - 1);
                    ui::text(label, buf, sizeof(buf), [&]() {
                        if (target != buf) {
                            target                = buf;
                            inspected_asset.dirty = true;
                        }
                    });
                };

                text_prop("Shader ID", shader.shader_id);
                text_prop("Display Name", shader.shader_name);
                text_prop("Slang Module", shader.shader_module);
                text_prop("Shader Type", shader.shader_type);

                ui::enumeration<MaterialDomain>("Domain", shader.domain, [&](const MaterialDomain&) {
                    inspected_asset.dirty = true;
                });
                ui::enumeration<MaterialBlendMode>("Blend Mode", shader.blend_mode, [&](const MaterialBlendMode&) {
                    inspected_asset.dirty = true;
                });
                ui::enumeration<GPUCullMode>("Cull Mode", shader.cull_mode, [&](const GPUCullMode&) {
                    inspected_asset.dirty = true;
                });
                ui::toggle("Depth Write", shader.depth_write, [&](const bool&) {
                    inspected_asset.dirty = true;
                });
                ui::toggle("Depth Test", shader.depth_test, [&](const bool&) {
                    inspected_asset.dirty = true;
                });
            });
        });
    });

    ui::section("Validation", LYRA_ICON_INFO, [&]() {
        ui::row([&]() {
            if (inspected_asset.validation.ok()) {
                ui::badge("Valid", ui::StatusRole::Success);
            } else {
                ui::badge("Errors", ui::StatusRole::Error);
            }
            ui::spacer();
            ui::button(LYRA_ICON_REFRESH " Validate", [&]() {
                MaterialValidationOptions opts{};
                opts.fs_loader             = context.services.try_get<FileLoader*>();
                opts.compiler              = context.services.try_get<Compiler*>();
                inspected_asset.validation = MaterialShaderAsset::validate_file(inspected_asset.file_path, opts);
            });
        });

        for (const auto& diag : inspected_asset.validation.diagnostics) {
            auto role = (diag.severity == MaterialValidationSeverity::ERROR) ? ui::StatusRole::Error : ui::StatusRole::Warning;
            ui::label(diag.message.c_str(), role);
        }
    });
}

void InspectorView::draw_pipeline_inspector(AppContext&)
{
    auto& pipe      = inspected_asset.pipeline;
    bool  read_only = inspected_asset.read_only;

    ui::section("Pipeline Configuration", LYRA_ICON_SETTINGS, [&]() {
        ui::disabled(read_only, [&]() {
            ui::properties([&]() {
                ui::enumeration<PipelineType>("Type", pipe.pipeline_type, [&](const PipelineType&) {
                    inspected_asset.dirty = true;
                });

                auto text_prop = [&](CString label, String& target) {
                    char buf[256];
                    memset(buf, 0, sizeof(buf));
                    strncpy_s(buf, sizeof(buf), target.c_str(), sizeof(buf) - 1);
                    ui::text(label, buf, sizeof(buf), [&]() {
                        if (target != buf) {
                            target                = buf;
                            inspected_asset.dirty = true;
                        }
                    });
                };

                text_prop("Shader Module", pipe.shader.module);
                if (pipe.pipeline_type == PipelineType::RENDER) {
                    text_prop("Vertex Entry", pipe.shader.vertex_entry);
                    text_prop("Fragment Entry", pipe.shader.fragment_entry);
                } else {
                    text_prop("Compute Entry", pipe.shader.compute_entry);
                }
            });
        });
    });

    if (pipe.pipeline_type == PipelineType::RENDER) {
        ui::section("Raster & Depth State", LYRA_ICON_SETTINGS, [&]() {
            ui::disabled(read_only, [&]() {
                ui::properties([&]() {
                    ui::enumeration<GPUPrimitiveTopology>("Topology", pipe.primitive.topology, [&](const GPUPrimitiveTopology&) {
                        inspected_asset.dirty = true;
                    });
                    ui::enumeration<GPUFrontFace>("Front Face", pipe.primitive.front_face, [&](const GPUFrontFace&) {
                        inspected_asset.dirty = true;
                    });
                    ui::enumeration<GPUCullMode>("Cull Mode", pipe.primitive.cull_mode, [&](const GPUCullMode&) {
                        inspected_asset.dirty = true;
                    });

                    bool has_depth = pipe.depth_stencil.has_value();
                    ui::toggle("Depth Stencil", has_depth, [&](const bool& enabled) {
                        if (enabled && !pipe.depth_stencil.has_value()) {
                            pipe.depth_stencil = GPUDepthStencilState{};
                        } else if (!enabled) {
                            pipe.depth_stencil.reset();
                        }
                        inspected_asset.dirty = true;
                    });

                    if (pipe.depth_stencil.has_value()) {
                        ui::toggle("Depth Write", pipe.depth_stencil->depth_write_enabled, [&](const bool&) {
                            inspected_asset.dirty = true;
                        });
                        ui::enumeration<GPUCompareFunction>("Depth Compare", pipe.depth_stencil->depth_compare, [&](const GPUCompareFunction&) {
                            inspected_asset.dirty = true;
                        });
                    }
                });
            });
        });

        ui::section("Color Targets", LYRA_ICON_SCENE, [&]() {
            String summary = std::to_string(pipe.targets.size()) + " target(s)";
            ui::label(summary.c_str(), ui::StatusRole::Muted);
            for (usize i = 0; i < pipe.targets.size(); ++i) {
                String line = "Target " + std::to_string(i) + ": " + String(enum_to_string(pipe.targets[i].format));
                ui::label(line.c_str());
            }
        });
    }
}

void InspectorView::draw_import_metadata_section(AppContext& context, bool standalone)
{
    if (!inspected_asset.has_import || !inspected_asset.import_json.is_object()) {
        if (standalone) {
            ui::label("Unable to parse .import JSON metadata", ui::StatusRole::Error);
        }
        return;
    }

    auto& j         = inspected_asset.import_json;
    bool  read_only = inspected_asset.read_only;

    ui::section("Import Metadata", LYRA_ICON_IMPORT, [&]() {
        if (j.contains("guid")) {
            String guid_line = "GUID: " + j["guid"].dump();
            ui::label(guid_line.c_str(), ui::StatusRole::Muted);
        }
        if (j.contains("type") && j["type"].is_string()) {
            String type_line = "Type: " + j["type"].get<String>();
            ui::label(type_line.c_str(), ui::StatusRole::Muted);
        }
        if (j.contains("dependencies") && j["dependencies"].is_array()) {
            String dep_line = "Dependencies: " + std::to_string(j["dependencies"].size());
            ui::label(dep_line.c_str(), ui::StatusRole::Muted);
        }

        ui::properties([&]() {
            if (draw_json_object_fields(j, "", read_only)) {
                inspected_asset.import_dirty = true;
                if (standalone) {
                    inspected_asset.dirty = true;
                }
            }
        });

        if (!read_only) {
            ui::separator();
            ui::row([&]() {
                ui::button(LYRA_ICON_IMPORT " Save & Re-import", [&]() {
                    (void)save_import_metadata(context, true);
                },
                    ui::ButtonRole::Primary);
            });
        }
    });
}

// -----------------------------------------------------------------------------
// Entity Inspector Rendering
// -----------------------------------------------------------------------------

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

void InspectorView::draw_add_component_picker(AppContext& context, World& world, ScriptLayer& scripting, View<Entity> targets)
{
    if (targets.empty()) {
        return;
    }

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
                if (comp.has_component) {
                    bool all_have = true;
                    for (Entity e : targets) {
                        if (!comp.has_component(world, SceneNode(e))) {
                            all_have = false;
                            break;
                        }
                    }
                    if (all_have) {
                        continue;
                    }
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
                    if (targets.size() == 1) {
                        (void)add_component(context, SceneNode(targets[0]), comp.name);
                    } else {
                        (void)batch_add_component(context, targets, comp.name);
                    }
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

void InspectorView::draw_multi_inspector(AppContext& context, World& world, View<Entity> targets)
{
    flush_pending_edit(context, world);

    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();

    // multi-entity header with count badge & lock toggle
    ui::row([&]() {
        ui::label(LYRA_ICON_GROUP);
        String badge_text = std::to_string(targets.size()) + " Entities Selected";
        ui::badge(badge_text.c_str(), ui::StatusRole::Info);
        ui::spacer();
        draw_lock_button(context);
    });
    ui::separator();

    // batch transform section (when all targets have TransformLocal)
    bool all_have_transform = true;
    for (Entity e : targets) {
        if (!world.any_of<TransformLocal>(e)) {
            all_have_transform = false;
            break;
        }
    }

    if (all_have_transform) {
        const auto& ref_xform = world.get_component<TransformLocal>(targets[0]);
        Vector3     ref_pos   = ref_xform.position;
        Vector3     ref_rot   = glm::degrees(glm::eulerAngles(ref_xform.rotation));
        Vector3     ref_scale = ref_xform.scale;

        uint8_t pos_mixed   = 0;
        uint8_t rot_mixed   = 0;
        uint8_t scale_mixed = 0;
        for (usize i = 1; i < targets.size(); ++i) {
            const auto& x = world.get_component<TransformLocal>(targets[i]);
            pos_mixed |= compute_vec3_mixed_mask(ref_pos, x.position);
            rot_mixed |= compute_vec3_mixed_mask(ref_rot, glm::degrees(glm::eulerAngles(x.rotation)));
            scale_mixed |= compute_vec3_mixed_mask(ref_scale, x.scale);
        }

        auto xform_menu = [&]() {
            ui::menu_item(LYRA_ICON_REFRESH " Reset Transform (All)", [&]() {
                (void)batch_reset_component(context, targets, "TransformLocal");
            });
        };

        ui::section("Transform (Multi-Edit)", LYRA_ICON_TRANSFORM, xform_menu, [&]() {
            if (pos_mixed || rot_mixed || scale_mixed) {
                ui::row([&]() {
                    ui::badge("— Mixed Values", ui::StatusRole::Warning);
                    ui::label("Editing an axis applies to all selected entities", ui::StatusRole::Muted);
                });
            }

            Vector3 edit_pos   = ref_pos;
            Vector3 edit_rot   = ref_rot;
            Vector3 edit_scale = ref_scale;

            ui::properties([&]() {
                ui::vec3(pos_mixed ? "Position (—)" : "Position", edit_pos, [&]() {
                    uint8_t changed_axes = compute_axis_change_mask(ref_pos, edit_pos);
                    if (changed_axes == 0) changed_axes = 0x7;
                    (void)batch_set_position(context, targets, edit_pos, changed_axes);
                });

                ui::vec3(rot_mixed ? "Rotation (—)" : "Rotation", edit_rot, [&]() {
                    uint8_t changed_axes = compute_axis_change_mask(ref_rot, edit_rot);
                    if (changed_axes == 0) changed_axes = 0x7;
                    (void)batch_set_rotation_euler(context, targets, edit_rot, changed_axes);
                });

                ui::VectorConfig scale_config;
                scale_config.speed = 0.1f;
                scale_config.reset = 1.0f;
                ui::vec3(scale_mixed ? "Scale (—)" : "Scale", edit_scale, [&]() {
                    uint8_t changed_axes = compute_axis_change_mask(ref_scale, edit_scale);
                    if (changed_axes == 0) changed_axes = 0x7;
                    (void)batch_set_scale(context, targets, edit_scale, changed_axes);
                },
                    scale_config);
            });
        });
    }

    // common reflected components section
    if (auto scripting = context.services.try_get<ScriptLayer*>()) {
        auto   common = collect_common_components(world, *scripting, targets);
        String deferred_remove;
        String deferred_reset;

        for (auto comp : common) {
            if (!comp || (!comp->inspect_fields && !comp->inspect)) {
                continue;
            }

            bool any_disabled = false;
            bool all_disabled = true;
            if (comp->is_disabled) {
                for (Entity e : targets) {
                    bool d = comp->is_disabled(world, SceneNode(e));
                    any_disabled |= d;
                    all_disabled &= d;
                }
            } else {
                all_disabled = false;
            }
            bool mixed_disabled = any_disabled && !all_disabled;

            ComponentData pre_primary;
            if (truth && comp->snapshot) {
                pre_primary = comp->snapshot(world, SceneNode(targets[0]));
            }

            bool                     changed = false;
            ComponentSlotHookContext hook_ctx{
                .context   = &context,
                .view      = this,
                .entity    = targets[0],
                .comp_name = comp->name,
            };
            InspectHooks hooks{
                .user           = &hook_ctx,
                .edit_reference = &edit_component_reference_hook,
            };

            auto comp_menu = [&]() {
                if (comp->reset_component) {
                    ui::menu_item(LYRA_ICON_REFRESH " Reset to Defaults (All)", [&]() {
                        deferred_reset = comp->name;
                    });
                }
                if (comp->remove_component) {
                    ui::separator();
                    ui::menu_item(LYRA_ICON_DELETE " Remove Component (All)", [&]() {
                        deferred_remove = comp->name;
                    });
                }
            };

            String section_title = String(component_title(*comp)) + (mixed_disabled ? " (—)" : "");
            if (comp->inspect_fields) {
                if (comp->set_disabled) {
                    ui::section(
                        section_title.c_str(),
                        component_icon(*comp),
                        !all_disabled,
                        [&](const bool& enabled) {
                            (void)batch_set_component_disabled(context, targets, comp->name, !enabled);
                        },
                        comp_menu,
                        [&]() {
                            changed = comp->inspect_fields(world, SceneNode(targets[0]), &hooks);
                        });
                } else {
                    ui::section(
                        section_title.c_str(),
                        component_icon(*comp),
                        comp_menu,
                        [&]() {
                            changed = comp->inspect_fields(world, SceneNode(targets[0]), &hooks);
                        });
                }
            } else {
                changed = comp->inspect(world, SceneNode(targets[0]), &hooks);
            }

            if (changed && comp->snapshot && comp->restore) {
                ComponentData post_primary = comp->snapshot(world, SceneNode(targets[0]));
                if (truth) {
                    ScopedTransaction tx(truth, "Batch Edit " + String(component_title(*comp)));
                    truth->begin_modify_component(world, targets[0], comp->name, std::move(pre_primary), "Batch Edit");
                    truth->end_modify(world, targets[0]);
                    for (usize i = 1; i < targets.size(); ++i) {
                        truth->begin_modify(world, targets[i], "Batch Edit");
                        comp->restore(world, SceneNode(targets[i]), post_primary);
                        truth->end_modify(world, targets[i]);
                    }
                } else {
                    for (usize i = 1; i < targets.size(); ++i) {
                        comp->restore(world, SceneNode(targets[i]), post_primary);
                    }
                }
                if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            }
        }

        if (!deferred_reset.empty()) {
            (void)batch_reset_component(context, targets, deferred_reset);
        }
        if (!deferred_remove.empty()) {
            (void)batch_remove_component(context, targets, deferred_remove);
        }

        draw_add_component_picker(context, world, *scripting, targets);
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
        ui::row([&]() {
            ui::label(locked ? "Locked target is no longer valid" : "No entity selected", ui::StatusRole::Muted);
            ui::spacer();
            draw_lock_button(context);
        });
        ui::separator();
        ui::label("Select an entity in Hierarchy or an asset in Asset Browser.", ui::StatusRole::Muted);
        if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
            ui::button(LYRA_ICON_SUN " Open Environment Settings", [&]() {
                vis->show_environment = true;
            },
                ui::ButtonRole::Ghost);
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
            draw_lock_button(context);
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

            ComponentSlotHookContext hook_ctx{
                .context   = &context,
                .view      = this,
                .entity    = node.entity,
                .comp_name = comp.name,
            };
            InspectHooks hooks{
                .user           = &hook_ctx,
                .edit_reference = &edit_component_reference_hook,
            };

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
                            changed = comp.inspect_fields(world, node, &hooks);
                        });
                } else {
                    ui::section(
                        component_title(comp),
                        component_icon(comp),
                        comp_menu,
                        [&]() {
                            changed = comp.inspect_fields(world, node, &hooks);
                        });
                }
            } else {
                changed = comp.inspect(world, node, &hooks);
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
        Entity single_target[] = {node.entity};
        draw_add_component_picker(context, world, *scripting, single_target);

        // related systems
        draw_related_systems(*scripting, world, node);
    }
}
