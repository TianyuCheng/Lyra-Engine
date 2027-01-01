#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>

#include "Common/ComponentEditSession.h"

using namespace lyra;

bool ComponentEditSession::is_tracking_single(Entity entity, StringView comp_name) const
{
    return single.active && single.entity == entity && single.component_name == comp_name;
}

bool ComponentEditSession::is_tracking_multi(View<Entity> targets, StringView comp_name) const
{
    if (!multi.active || multi.component_name != comp_name || multi.targets.size() != targets.size()) {
        return false;
    }
    for (usize i = 0; i < targets.size(); ++i) {
        if (multi.targets[i] != targets[i]) {
            return false;
        }
    }
    return true;
}

void ComponentEditSession::begin_single(
    AppContext&   context,
    World&        world,
    Entity        entity,
    StringView    comp_name,
    ComponentData before_comp,
    String        label,
    bool          keep_open)
{
    auto truth     = context.services.try_get<EditorTruth*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();

    if (truth) {
        if (!is_tracking_single(entity, comp_name)) {
            flush(context, world);
            truth->begin_modify_component(world, entity, comp_name, std::move(before_comp), std::move(label));
            if (keep_open) {
                single = PendingSingle{true, entity, String(comp_name)};
            } else if (truth->end_modify(world, entity) && scene_mgr) {
                scene_mgr->set_dirty(true);
            }
        }
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }
}

void ComponentEditSession::begin_multi(
    AppContext&                context,
    World&                     world,
    View<Entity>               targets,
    const ComponentDescriptor& comp,
    ComponentData              pre_primary,
    String                     label,
    bool                       keep_open)
{
    auto truth = context.services.try_get<EditorTruth*>();
    if (!truth || targets.empty() || !comp.name) {
        return;
    }
    if (is_tracking_multi(targets, comp.name)) {
        return;
    }

    flush(context, world);
    multi.active         = true;
    multi.label          = std::move(label);
    multi.component_name = comp.name;
    multi.targets.assign(targets.begin(), targets.end());
    multi.before_components.clear();
    multi.before_components.reserve(targets.size());

    for (usize i = 0; i < targets.size(); ++i) {
        ComponentData data       = (i == 0 && pre_primary) ? std::move(pre_primary)
                                                           : (comp.snapshot ? comp.snapshot(world, SceneNode(targets[i])) : nullptr);
        const usize   comp_bytes = comp.payload_bytes(data);
        bool          disabled   = comp.is_disabled ? comp.is_disabled(world, SceneNode(targets[i])) : false;
        multi.before_components.push_back(ComponentSnapshot{
            .type_name     = String(comp.name),
            .data          = std::move(data),
            .disabled      = disabled,
            .payload_bytes = comp_bytes,
        });
    }

    if (!keep_open) {
        flush(context, world);
    }
}

void ComponentEditSession::begin_transforms(AppContext& context, World& world, View<Entity> targets, String label)
{
    if (is_tracking_multi(targets, "TransformLocal")) return;
    ComponentDescriptor transform{
        .name        = "TransformLocal",
        .is_disabled = [](const World& w, SceneNode node) -> bool {
            return w.registry.valid(node.entity) && w.any_of<Disabled<TransformLocal>>(node);
        },
        .snapshot = [](const World& w, SceneNode node) -> ComponentData {
            if (!w.registry.valid(node.entity) || !w.any_of<TransformLocal>(node)) return nullptr;
            return make_component_snapshot(w.get_component<TransformLocal>(node));
        },
        .component_size = sizeof(TransformLocal),
    };
    begin_multi(context, world, targets, transform, nullptr, std::move(label), true);
}

void ComponentEditSession::flush(AppContext& context, World& world)
{
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (single.active) {
        if (auto truth = context.services.try_get<EditorTruth*>()) {
            if (single.entity != entt::null && world.registry.valid(single.entity)) {
                if (truth->end_modify(world, single.entity) && scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            } else {
                truth->cancel_modify();
            }
        }
        single = {};
    }

    if (multi.active) {
        if (auto truth = context.services.try_get<EditorTruth*>()) {
            auto                       scripting = context.services.try_get<ScriptLayer*>();
            const ComponentDescriptor* desc      = nullptr;
            if (scripting) {
                for (const auto& c : scripting->get_components()) {
                    if (c.name && StringView(c.name) == multi.component_name) {
                        desc = &c;
                        break;
                    }
                }
            }

            TruthTransaction tx;
            tx.label          = multi.label;
            const usize count = std::min(multi.targets.size(), multi.before_components.size());
            tx.ops.reserve(count);
            for (usize i = 0; i < count; ++i) {
                Entity e = multi.targets[i];
                if (e != entt::null && world.registry.valid(e) && multi.before_components[i].data) {
                    ComponentSnapshot after_snap{};
                    after_snap.type_name = multi.component_name;
                    if (multi.component_name == "TransformLocal" && world.any_of<TransformLocal>(e)) {
                        after_snap.data          = make_component_snapshot(world.get_component<TransformLocal>(e));
                        after_snap.disabled      = world.any_of<Disabled<TransformLocal>>(e);
                        after_snap.payload_bytes = sizeof(TransformLocal);
                    } else if (desc && desc->snapshot && desc->has_component && desc->has_component(world, SceneNode(e))) {
                        after_snap.data          = desc->snapshot(world, SceneNode(e));
                        after_snap.disabled      = desc->is_disabled ? desc->is_disabled(world, SceneNode(e)) : false;
                        after_snap.payload_bytes = desc->payload_bytes(after_snap.data);
                    }
                    ComponentDelta delta{
                        .entity_id      = truth->id_of(e),
                        .component_name = multi.component_name,
                        .had_before     = static_cast<bool>(multi.before_components[i].data),
                        .has_after      = static_cast<bool>(after_snap.data),
                        .before         = std::move(multi.before_components[i]),
                        .after          = std::move(after_snap),
                    };
                    if (EditorTruth::is_component_delta_noop(delta, desc)) {
                        continue;
                    }
                    tx.ops.push_back(TruthOp{
                        .kind  = TruthOpKind::MODIFY_COMPONENT,
                        .delta = std::move(delta),
                    });
                }
            }
            if (!tx.ops.empty()) {
                truth->commit(std::move(tx));
                if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            }
        }
        multi = {};
    }
}

Vector<bool> ComponentEditSession::compute_mixed_fields(
    const World&               world,
    const ComponentDescriptor& comp,
    View<Entity>               targets)
{
    Vector<bool> mixed(comp.field_count, false);
    if (!comp.fields_equal || comp.field_count == 0 || targets.size() < 2) {
        return mixed;
    }
    for (uint f = 0; f < comp.field_count; ++f) {
        for (usize i = 1; i < targets.size(); ++i) {
            if (!comp.fields_equal(world, SceneNode(targets[0]), SceneNode(targets[i]), f)) {
                mixed[f] = true;
                break;
            }
        }
    }
    return mixed;
}
