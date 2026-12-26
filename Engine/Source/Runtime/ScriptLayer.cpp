#include <Lyra/Scene/World.h>
#include <Lyra/Runtime/ScriptLayer.h>
#include <Lyra/Scripting/ScriptContext.h>
#include <Lyra/Scripting/ScriptRegistry.h>

using namespace lyra;

ScriptLayer::ScriptLayer() : scratch_arena(64 * 1024)
{
    // do nothing
}

void ScriptLayer::bind(Application& app)
{
    // auto-register all statically registered script apis
    register_all_static();

    app.get_services().add<ScriptLayer*>(this);
    app.bind<AppEvent::UPDATE_PRE, &ScriptLayer::run_pre>(*this);
    app.bind<AppEvent::UPDATE, &ScriptLayer::run_main>(*this);
    app.bind<AppEvent::UPDATE_POST, &ScriptLayer::run_post>(*this);
}

void ScriptLayer::register_all_static()
{
    for (const auto& factory : ScriptRegistry::get_factories()) {
        if (factory) {
            register_api(factory());
        }
    }
    for (const auto& api : ScriptRegistry::get_apis()) {
        register_api(api);
    }
}

void ScriptLayer::run_pre(AppContext& context)
{
    dispatch_stage(AppEvent::UPDATE_PRE, context);
}

void ScriptLayer::run_main(AppContext& context)
{
    dispatch_stage(AppEvent::UPDATE, context);
}

void ScriptLayer::run_post(AppContext& context)
{
    dispatch_stage(AppEvent::UPDATE_POST, context);
    // reset scratch arena at end of frame
    scratch_arena.reset();
}

void ScriptLayer::register_api(const ScriptAPI& api)
{
    if (api.get_api_name) {
        CString name = api.get_api_name();
        if (name) {
            for (const auto& existing : apis) {
                if (existing.get_api_name && StringView(existing.get_api_name()) == StringView(name)) {
                    return;
                }
            }
        }
    }

    apis.push_back(api);

    if (api.get_scripts) {
        uint count = api.get_scripts(nullptr);
        if (count > 0) {
            Vector<ScriptDescriptor> descs(count);
            api.get_scripts(descs.data());

            for (const auto& desc : descs) {
                scripts.push_back(desc);
                ScriptID id = hash_script_name(desc.name);

                if (script_enabled.find(id) == script_enabled.end()) {
                    script_enabled[id] = true;
                }

                if (desc.state_size > 0 && script_states.find(id) == script_states.end()) {
                    script_states[id].resize(desc.state_size, 0);
                }
            }
        }
    }

    if (api.get_components) {
        uint comp_count = api.get_components(nullptr);
        if (comp_count > 0) {
            Vector<ComponentDescriptor> comp_descs(comp_count);
            api.get_components(comp_descs.data());
            for (const auto& desc : comp_descs) {
                register_component(desc);
            }
        }
    }
}

void ScriptLayer::register_component(const ComponentDescriptor& desc)
{
    for (auto& existing : components) {
        if (StringView(existing.name) == StringView(desc.name)) {
            existing = desc;
            return;
        }
    }
    components.push_back(desc);
}

void ScriptLayer::unregister_all()
{
    apis.clear();
    scripts.clear();
    components.clear();
    script_enabled.clear();
    group_enabled.clear();
    script_states.clear();
    command_queue.clear();
    scratch_arena.reset();
}

void ScriptLayer::reset()
{
    for (auto& [id, state] : script_states) {
        std::fill(state.begin(), state.end(), uint8_t{0});
    }
    command_queue.clear();
    scratch_arena.reset();
}

void ScriptLayer::set_simulation_state(SimulationState state)
{
    simulation_state = state;
}

SimulationState ScriptLayer::get_simulation_state() const
{
    return simulation_state;
}

void ScriptLayer::set_script_enabled(ScriptID id, bool enabled)
{
    script_enabled[id] = enabled;
}

bool ScriptLayer::is_script_enabled(ScriptID id) const
{
    auto it = script_enabled.find(id);
    if (it == script_enabled.end()) {
        return true;
    }
    return it->second;
}

void ScriptLayer::set_group_enabled(StringView group, bool enabled)
{
    group_enabled[String(group)] = enabled;
}

bool ScriptLayer::is_group_enabled(StringView group) const
{
    auto it = group_enabled.find(String(group));
    if (it == group_enabled.end()) {
        return true;
    }
    return it->second;
}

const Vector<ScriptDescriptor>& ScriptLayer::get_scripts() const
{
    return scripts;
}

const Vector<ComponentDescriptor>& ScriptLayer::get_components() const
{
    return components;
}

const Vector<ScriptAPI>& ScriptLayer::get_apis() const
{
    return apis;
}

ScriptCommandQueue& ScriptLayer::get_command_queue()
{
    return command_queue;
}

MemoryArena& ScriptLayer::get_scratch_arena()
{
    return scratch_arena;
}

uint8_t* ScriptLayer::get_script_state(ScriptID id)
{
    auto it = script_states.find(id);
    if (it == script_states.end() || it->second.empty()) return nullptr;
    return it->second.data();
}

void ScriptLayer::dispatch_stage(AppEvent stage, AppContext& context)
{
    if (simulation_state == SimulationState::PAUSED) return;

    auto world = context.try_service<World>();
    if (!world) return;

    ScriptContext ctx(context, *this);
    for (const auto& desc : scripts) {
        if (desc.stage != stage) continue;

        ScriptID id = hash_script_name(desc.name);
        if (!is_script_enabled(id)) continue;
        if (desc.group && !is_group_enabled(desc.group)) continue;
        if (simulation_state == SimulationState::EDIT && !desc.flags.contains(ScriptFlag::RUN_IN_EDITOR)) continue;

        for (const auto& api : apis) {
            if (!api.run) continue;
            api.run(id, ctx);
        }
    }

    // flush deferred structural mutations after stage execution
    command_queue.flush(*world);
}
