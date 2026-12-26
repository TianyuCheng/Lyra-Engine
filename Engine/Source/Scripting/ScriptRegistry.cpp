#include <Lyra/Utilities/Sync.h>
#include <Lyra/Scripting/ScriptRegistry.h>

using namespace lyra;

static Vector<ScriptRegistry::Factory>& registry_factories()
{
    static Vector<ScriptRegistry::Factory> factories;
    return factories;
}

static Vector<ScriptRegistry::Token>& registry_factory_tokens()
{
    static Vector<ScriptRegistry::Token> tokens;
    return tokens;
}

static Vector<ScriptAPI>& registry_apis()
{
    static Vector<ScriptAPI> apis;
    return apis;
}

static Vector<ScriptRegistry::Token>& registry_api_tokens()
{
    static Vector<ScriptRegistry::Token> tokens;
    return tokens;
}

static Vector<ScriptRegistry::Token>& scope_stack()
{
    thread_local Vector<ScriptRegistry::Token> stack;
    return stack;
}

ScriptRegistry::Token ScriptRegistry::next_token()
{
    static Atomic<Token> counter{1};
    return counter.fetch_add(1, memory_order_relaxed);
}

void ScriptRegistry::begin_scope(Token token)
{
    scope_stack().push_back(token);
}

void ScriptRegistry::end_scope()
{
    auto& stack = scope_stack();
    if (!stack.empty()) {
        stack.pop_back();
    }
}

ScriptRegistry::Token ScriptRegistry::current_token()
{
    const auto& stack = scope_stack();
    return stack.empty() ? GLOBAL_TOKEN : stack.back();
}

void ScriptRegistry::add(Factory factory)
{
    if (factory) {
        registry_factories().push_back(factory);
        registry_factory_tokens().push_back(current_token());
    }
}

void ScriptRegistry::add(const ScriptAPI& api)
{
    registry_apis().push_back(api);
    registry_api_tokens().push_back(current_token());
}

void ScriptRegistry::unregister(Token token)
{
    if (token == GLOBAL_TOKEN) return;

    auto& factories = registry_factories();
    auto& ftokens   = registry_factory_tokens();
    for (usize i = factories.size(); i > 0; --i) {
        if (ftokens[i - 1] == token) {
            factories.erase(factories.begin() + static_cast<std::ptrdiff_t>(i - 1));
            ftokens.erase(ftokens.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }

    auto& apis    = registry_apis();
    auto& atokens = registry_api_tokens();
    for (usize i = apis.size(); i > 0; --i) {
        if (atokens[i - 1] == token) {
            apis.erase(apis.begin() + static_cast<std::ptrdiff_t>(i - 1));
            atokens.erase(atokens.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }
}

const Vector<ScriptRegistry::Factory>& ScriptRegistry::get_factories()
{
    return registry_factories();
}

const Vector<ScriptAPI>& ScriptRegistry::get_apis()
{
    return registry_apis();
}
