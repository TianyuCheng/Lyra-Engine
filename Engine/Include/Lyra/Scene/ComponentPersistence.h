#pragma once

#ifndef LYRA_ENGINE_SCENE_COMPONENT_PERSISTENCE_H
#define LYRA_ENGINE_SCENE_COMPONENT_PERSISTENCE_H

#include <Lyra/Scene/World.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Scripting/Disabled.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Assets/Format/SceneAsset.h>

namespace lyra
{
    /**
     * @brief Explicit persistence policy for ECS component types during scene Save/Load.
     */
    enum struct PersistencePolicy : uint8_t
    {
        PERSISTED = 0, ///< Component state and optional Disabled<T> flag are serialized into SceneAsset.
        TRANSIENT = 1, ///< Runtime/structural component intentionally omitted without save warnings.
    };

    /**
     * @brief Authoritative metadata & serialization adapter for a single component type (D3).
     *
     * Drives SceneManager serialization, deserialization, Disabled<T> persistence,
     * and unpersisted-component save validation from one single source of truth.
     */
    struct ComponentPersistenceAdapter
    {
        CString           name               = nullptr;
        entt::id_type     type_hash          = 0;
        entt::id_type     disabled_type_hash = 0;
        PersistencePolicy policy             = PersistencePolicy::PERSISTED;

        void (*serialize)(const World& world, Entity entity, SceneAsset::Node& dst)   = nullptr;
        void (*deserialize)(World& world, Entity entity, const SceneAsset::Node& src) = nullptr;
        bool (*is_disabled)(const World& world, Entity entity)                        = nullptr;
        void (*set_disabled)(World& world, Entity entity, bool disabled)              = nullptr;
    };

    /**
     * @brief Central registry mapping component types to scene persistence capabilities (D3).
     */
    struct ComponentPersistenceRegistry
    {
    public:
        static auto instance() -> ComponentPersistenceRegistry&;

        void register_adapter(ComponentPersistenceAdapter adapter);
        void register_transient(CString name, entt::id_type type_hash);

        template <typename T>
        void register_transient(CString name)
        {
            register_transient(name, entt::type_id<T>().hash());
        }

        auto get_adapters() const -> const Vector<ComponentPersistenceAdapter>& { return adapters; }
        auto find(entt::id_type hash) const -> const ComponentPersistenceAdapter*;
        bool is_type_handled(entt::id_type type_hash) const;
        bool is_name_persisted(StringView name) const;

        void serialize_entity(const World& world, Entity entity, SceneAsset::Node& dst) const;
        void deserialize_entity(World& world, Entity entity, const SceneAsset::Node& src) const;
        auto find_unpersisted_components(const World& world) const -> Vector<String>;

    private:
        ComponentPersistenceRegistry();
        void register_builtins();

        Vector<ComponentPersistenceAdapter> adapters;
        HashSet<entt::id_type>              handled_hashes;
        HashMap<String, usize>              name_to_index;
    };
} // namespace lyra

#endif // LYRA_ENGINE_SCENE_COMPONENT_PERSISTENCE_H
