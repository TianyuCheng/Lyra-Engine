#include <Lyra/Scripting/ScriptRegistry.h>

using namespace lyra;

static Vector<ScriptRegistry::Factory>& registry_factories()
{
    static Vector<ScriptRegistry::Factory> factories;
    return factories;
}

static Vector<ScriptAPI>& registry_apis()
{
    static Vector<ScriptAPI> apis;
    return apis;
}

void ScriptRegistry::add(Factory factory)
{
    if (factory) {
        registry_factories().push_back(factory);
    }
}

void ScriptRegistry::add(const ScriptAPI& api)
{
    registry_apis().push_back(api);
}

const Vector<ScriptRegistry::Factory>& ScriptRegistry::get_factories()
{
    return registry_factories();
}

const Vector<ScriptAPI>& ScriptRegistry::get_apis()
{
    return registry_apis();
}
