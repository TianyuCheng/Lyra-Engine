#pragma once

#ifndef LYRA_ENGINE_SCRIPTING_SCRIPT_TYPES_H
#define LYRA_ENGINE_SCRIPTING_SCRIPT_TYPES_H

#include <Lyra/Runtime/AppEnums.h>

#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/UUID.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/BitFlags.h>

namespace lyra
{
    struct World;
    struct SceneNode;
    struct ScriptContext;
    struct ComponentPersistenceAdapter;

    using ScriptID      = GUID;
    using ComponentID   = GUID;
    using ComponentData = Ref<const void>;

    template <class T>
    usize snapshot_bytes(const T& value)
    {
        if constexpr (requires { snapshot_heap_bytes(value); }) {
            return sizeof(T) + snapshot_heap_bytes(value);
        }
        return sizeof(T);
    }

    struct SnapshotMetrics
    {
        usize allocations = 0;
        usize bytes       = 0;
    };
    inline thread_local SnapshotMetrics snapshot_metrics;

    template <class T>
    ComponentData make_component_snapshot(const T& value)
    {
        auto copy = make_ref<T>(value);
        ++snapshot_metrics.allocations;
        snapshot_metrics.bytes += snapshot_bytes(*copy);
        return copy;
    }

    /**
     * @brief System execution flags.
     */
    enum struct ScriptFlag : uint
    {
        NONE          = 0x0,
        RUN_IN_EDITOR = 0x1, ///< Allow system to run while in edit mode
    };

    ENABLE_BIT_FLAGS(ScriptFlag);

    using ScriptFlags = BitFlags<ScriptFlag>;

    /**
     * @brief Query component dependencies declared by a system.
     */
    struct QueryDescriptor
    {
        const ComponentID* required       = nullptr; ///< components the query iterates
        const bool*        writes         = nullptr; ///< parallel to required; false for const T
        uint               required_count = 0;
        const ComponentID* excluded       = nullptr; ///< Without<T> terms
        uint               excluded_count = 0;
    };

    /**
     * @brief Field descriptor for POD system parameters and reflected properties.
     */
    struct ScriptFieldDescriptor
    {
        CString name     = nullptr;
        uint    offset   = 0;
        uint    size     = 0;
        uint    type_tag = 0;
    };

    /**
     * @brief Static metadata descriptor for an ECS script/system.
     */
    struct ScriptDescriptor
    {
        CString                name        = nullptr;          ///< ScriptID = hash(name), never table index
        CString                group       = nullptr;          ///< "Gameplay/Camera"; Systems panel tree path
        AppEvent               stage       = AppEvent::UPDATE; ///< Pipeline stage when system runs
        ScriptFlags            flags       = ScriptFlag::NONE; ///< e.g. RUN_IN_EDITOR
        uint                   state_size  = 0;                ///< engine allocates; script never owns storage
        uint                   state_align = 0;
        const QueryDescriptor* queries     = nullptr; ///< declared by the signature; generated
        uint                   query_count = 0;
    };

    /**
     * @brief Optional host-supplied hooks for inspecting non-primitive reflected component fields
     *        (e.g. typed asset references) without coupling UISystem to domain subsystems.
     */
    struct InspectHooks
    {
        void (*before_change)(void* user)                                                            = nullptr;
        void* user                                                                                   = nullptr;
        bool (*edit_reference)(void* user, CString label, GUID& id, UUID type_id, CString type_name) = nullptr;
        bool (*is_field_mixed)(void* user, uint field_index)                                         = nullptr;
        void (*on_field_changed)(void* user, uint field_index)                                       = nullptr;
    };

    enum struct FieldDrawer : uint
    {
        DEFAULT,
        COLOR,
        PICKER
    };

    struct ReflectedField
    {
        uint        index;
        CString     key;
        CString     type;
        CString     label;
        CString     mixed_label;
        FieldDrawer drawer;
        float       speed;
        float       min;
        float       max;
        float       reset;
        bool        visible;
    };

    /**
     * @brief Reflected component inspection metadata and authoring callbacks.
     */
    struct ComponentDescriptor
    {
        // metadata
        CString name         = nullptr;
        CString display_name = nullptr;
        CString category     = nullptr;
        CString icon         = nullptr;

        // Resolve by concrete type so later registrations are visible to inspectors.
        auto (*persistence)() -> const ComponentPersistenceAdapter* = nullptr;

        // presence & lifecycle authoring
        bool (*has_component)(const World& world, SceneNode node)           = nullptr;
        bool (*add_component)(World& world, SceneNode node)                 = nullptr;
        void (*remove_component)(World& world, SceneNode node)              = nullptr;
        bool (*reset_component)(World& world, SceneNode node)               = nullptr;
        bool (*clone_component)(World& world, SceneNode src, SceneNode dst) = nullptr;

        // enable / disable state (backed by Disabled<T>)
        bool (*is_disabled)(const World& world, SceneNode node)           = nullptr;
        void (*set_disabled)(World& world, SceneNode node, bool disabled) = nullptr;

        // snapshot & restore (undo / redo / clipboard)
        auto (*snapshot)(const World& world, SceneNode node) -> ComponentData = nullptr;
        void (*restore)(World& world, SceneNode node, ComponentData state)    = nullptr;

        // mutation notification, payload accounting & field-level reflection (multi-object editing / deltas)
        void (*notify_modified)(World& world, SceneNode node)               = nullptr;
        usize component_size                                                = 0;
        bool (*snapshots_equal)(const ComponentData&, const ComponentData&) = nullptr;
        usize (*measure_snapshot)(const ComponentData&)                     = nullptr;
        usize payload_bytes(const ComponentData& data) const
        {
            if (!data) return 0;
            return measure_snapshot ? measure_snapshot(data) : component_size;
        }
        void (*track_composition)(World&)                                                                      = nullptr;
        bool supports_before_change                                                                            = false;
        void (*remap_entities)(World& world, SceneNode node, SceneNode (*remap)(void*, SceneNode), void* user) = nullptr;
        uint field_count                                                                                       = 0;
        auto (*field_name)(uint field_index) -> CString                                                        = nullptr;
        bool (*fields_equal)(const World& world, SceneNode a, SceneNode b, uint field_index)                   = nullptr;
        bool (*copy_field)(World& world, SceneNode src, SceneNode dst, uint field_index)                       = nullptr;

        // inspection UI
        bool (*inspect)(World& world, SceneNode node, const InspectHooks* hooks)        = nullptr;
        bool (*inspect_fields)(World& world, SceneNode node, const InspectHooks* hooks) = nullptr;
    };

    /**
     * @brief Scripting API exported by a native or dynamic module.
     */
    struct ScriptAPI
    {
        CString (*get_api_name)()                                   = nullptr;
        uint (*get_scripts)(ScriptDescriptor* out)                  = nullptr; ///< two-call pattern, house style
        void (*run)(ScriptID id, ScriptContext& ctx)                = nullptr;
        uint (*get_params)(ScriptID id, ScriptFieldDescriptor* out) = nullptr; ///< POD field descriptors: per-system settings
        uint (*get_components)(ComponentDescriptor* out)            = nullptr; ///< reflected component descriptors
    };

    /**
     * @brief Computes a stable, deterministic ScriptID from a script name at compile-time or runtime.
     */
    constexpr ScriptID hash_script_name(StringView name)
    {
        std::size_t seed = 0;
        for (char c : name) {
            hash_combine(seed, c);
        }
        return (seed == 0) ? 1ull : static_cast<ScriptID>(seed);
    }

} // namespace lyra

#endif // LYRA_ENGINE_SCRIPTING_SCRIPT_TYPES_H
