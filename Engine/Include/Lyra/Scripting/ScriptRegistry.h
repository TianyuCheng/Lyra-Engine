#pragma once

#ifndef LYRA_ENGINE_SCRIPTING_SCRIPT_REGISTRY_H
#define LYRA_ENGINE_SCRIPTING_SCRIPT_REGISTRY_H

#include <Lyra/Scripting/ScriptTypes.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief central registry holding statically registered ScriptAPI factory functions.
     * script modules automatically register with this registry at startup via lyra-bindgen.
     */
    struct ScriptRegistry
    {
        using Factory = ScriptAPI (*)();
        using Token   = ulong;

        static constexpr Token GLOBAL_TOKEN = 0;

        /**
         * @brief RAII helper that scopes all registrations on the current thread to a plugin token.
         */
        struct Scope
        {
            explicit Scope(Token token)
            {
                ScriptRegistry::begin_scope(token);
            }

            ~Scope()
            {
                ScriptRegistry::end_scope();
            }

            Scope(const Scope&)            = delete;
            Scope& operator=(const Scope&) = delete;
        };

        /**
         * @brief allocate a unique non-zero registration token for a dynamic plugin.
         */
        static Token next_token();

        /**
         * @brief push a plugin scope token on the current thread.
         */
        static void begin_scope(Token token);

        /**
         * @brief pop the active plugin scope token on the current thread.
         */
        static void end_scope();

        /**
         * @brief return the currently active scope token (GLOBAL_TOKEN if none).
         */
        static Token current_token();

        /**
         * @brief register a ScriptAPI factory function under the active scope token.
         */
        static void add(Factory factory);

        /**
         * @brief register a static ScriptAPI instance directly under the active scope token.
         */
        static void add(const ScriptAPI& api);

        /**
         * @brief remove all factories and ScriptAPI instances registered under the given token.
         */
        static void unregister(Token token);

        /**
         * @brief retrieve all registered ScriptAPI factory functions.
         */
        static auto get_factories() -> const Vector<Factory>&;

        /**
         * @brief retrieve all registered ScriptAPI static instances.
         */
        static auto get_apis() -> const Vector<ScriptAPI>&;
    };

    namespace detail
    {
        /**
         * @brief RAII helper invoked by generated static initializers to register a ScriptAPI factory.
         */
        struct ScriptAutoRegistrar
        {
            explicit ScriptAutoRegistrar(ScriptRegistry::Factory factory)
            {
                ScriptRegistry::add(factory);
            }

            explicit ScriptAutoRegistrar(const ScriptAPI& api)
            {
                ScriptRegistry::add(api);
            }
        };
    } // namespace detail

} // namespace lyra

#endif // LYRA_ENGINE_SCRIPTING_SCRIPT_REGISTRY_H
