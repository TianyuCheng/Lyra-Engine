#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_FEATURE_H
#define LYRA_ENGINE_RENDERING_RENDER_FEATURE_H

#include <Lyra/Utilities/Enums.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Memory.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderEvent.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    struct FileLoader;
    struct RenderFeatureSet;

    /**
     * @brief Base interface for pluggable rendering features.
     *
     * Features compose one or more low-level passes, own their settings/UI/TOML serialization,
     * and bind callbacks to RenderEvent hook points on a RenderFeatureSet.
     */
    struct RenderFeature
    {
        virtual ~RenderFeature() = default;

        /**
         * @brief Unique human-readable name used for UI, logging, and TOML [features.<name>] sections.
         */
        virtual auto get_name() const -> StringView = 0;

        /**
         * @brief Execution priority within a RenderEvent (lower runs first, registration order breaks ties).
         */
        virtual int priority(RenderEvent event) const { return 0; }

        /**
         * @brief Bind feature callbacks to RenderEvent hook points on a RenderFeatureSet.
         */
        virtual void bind(RenderFeatureSet& features) = 0;

        /**
         * @brief Initialize GPU resources and pipelines for this feature.
         */
        virtual bool init(const RenderInitContext& ctx) { return true; }

        /**
         * @brief Release all owned GPU resources.
         */
        virtual void shutdown() {}

        /**
         * @brief Handle viewport resize.
         */
        virtual void resize(uint width, uint height) {}

        /**
         * @brief Draw ImGui inspector controls for this feature.
         */
        virtual void inspect() {}

        /**
         * @brief Apply TOML configuration settings.
         */
        virtual bool configure(const TOML& config) { return true; }

        /**
         * @brief Serialize current settings to a TOML table.
         */
        virtual TOML serialize() const { return TOML{}; }

        /**
         * @brief Optional TOML metadata describing configuration keys, descriptions, and valid ranges/options.
         */
        virtual TOML describe() const { return TOML{}; }

        /**
         * @brief Hard feature dependencies that must be registered, capability-compatible, and enabled before this feature.
         */
        virtual auto required_features() const -> Vector<StringView> { return {}; }

        /**
         * @brief Soft feature dependencies; if registered and enabled, they execute before this feature.
         */
        virtual auto optional_features() const -> Vector<StringView> { return {}; }

        /**
         * @brief Logical frame_data resource tokens produced by this feature (e.g., "scene_color", "motion_vectors").
         */
        virtual auto produced_resources() const -> Vector<StringView> { return {}; }

        /**
         * @brief Logical frame_data resource tokens that must be produced by an enabled feature before this feature runs.
         */
        virtual auto required_resources() const -> Vector<StringView> { return {}; }

        /**
         * @brief Logical frame_data resource tokens optionally consumed if an enabled producer exists.
         */
        virtual auto optional_resources() const -> Vector<StringView> { return {}; }

        /**
         * @brief Renderer capability flags required by this feature.
         */
        virtual auto required_capabilities() const -> RendererCapabilityFlags { return RendererCapabilityFlag::NONE; }

        /**
         * @brief Primitive presentation support required by this feature.
         */
        virtual auto required_primitives() const -> PrimitiveSupports { return PrimitiveSupport::NONE; }

        void set_system_resources(const SystemResources& res) { system_resources = res; }

        bool enabled     = true;
        bool initialized = false; ///< Managed by RenderFeatureSet.

        SystemResources system_resources{};
    };

    /**
     * @brief Composable collection of RenderFeatures and RenderEvent hooks owned by a renderer.
     */
    struct RenderFeatureSet
    {
    public:
        static constexpr usize EVENT_COUNT = enum_count_v<RenderEvent>;

        struct RenderEventHook
        {
            RenderEventCallback  callback;
            int                  priority    = 0;
            uint                 order       = 0;
            const bool*          enabled     = nullptr;
            const bool*          initialized = nullptr;
            const RenderFeature* owner       = nullptr;
        };

        RenderFeatureSet()  = default;
        ~RenderFeatureSet() = default;

        RenderFeatureSet(const RenderFeatureSet&)            = delete;
        RenderFeatureSet& operator=(const RenderFeatureSet&) = delete;

        RenderFeatureSet(RenderFeatureSet&&)            = delete;
        RenderFeatureSet& operator=(RenderFeatureSet&&) = delete;

        /**
         * @brief Initialize all registered features with the given render init context.
         */
        void init(const RenderInitContext& ctx);

        /**
         * @brief Shut down and release all registered features and hooks.
         */
        void shutdown();

        /**
         * @brief Forward viewport resize to all registered features.
         */
        void resize(uint width, uint height);

        /**
         * @brief Register and own a RenderFeature, initializing it if already initialized,
         *        and binding its RenderEvent hooks.
         */
        auto register_feature(Own<RenderFeature> feature) -> RenderFeature*;

        /**
         * @brief Construct, register, and bind a RenderFeature of type T.
         */
        template <typename T, typename... Args>
        T* add_feature(Args&&... args)
        {
            auto owned = make_own<T>(std::forward<Args>(args)...);
            T*   ptr   = owned.get();
            register_feature(std::move(owned));
            return ptr;
        }

        /**
         * @brief Find a registered RenderFeature by name.
         */
        auto find_feature(StringView name) -> RenderFeature*;
        auto find_feature(StringView name) const -> const RenderFeature*;
        const Vector<Own<RenderFeature>>& get_features() const { return features; }

        /**
         * @brief Find an existing RenderFeature by name, or construct and register T if missing.
         */
        template <typename T>
        T* ensure_feature(StringView name)
        {
            if (auto existing = find_feature(name)) {
                auto typed = dynamic_cast<T*>(existing);
                assert(typed != nullptr && "RenderFeatureSet::ensure_feature<T>: feature type mismatch for given name");
                if (!typed) {
                    return nullptr;
                }
                try_init_feature(*existing);
                return typed;
            }
            return add_feature<T>();
        }

        /**
         * @brief Bind a feature/bundle that implements `bind(RenderFeatureSet&)`.
         */
        template <typename T>
        void bind(T& feature)
        {
            feature.bind(*this);
        }

        /**
         * @brief Bind a callback to a RenderEvent with an explicit priority and optional enable flag.
         */
        template <RenderEvent E>
        void bind(RenderEventCallback callback, int priority = 0, const bool* enabled = nullptr, const bool* initialized = nullptr)
        {
            add_hook(E, std::move(callback), priority, enabled, initialized);
        }

        /**
         * @brief Bind a static or free function to a RenderEvent.
         */
        template <RenderEvent E, auto F>
        void bind(int priority = 0, const bool* enabled = nullptr)
        {
            auto cb = RenderEventCallback::create<F>();
            add_hook(E, std::move(cb), priority, enabled);
        }

        /**
         * @brief Bind a member function of a class instance to a RenderEvent with explicit priority.
         */
        template <RenderEvent E, auto F, typename Class>
        void bind(Class& instance, int priority, const bool* enabled = nullptr, const bool* initialized = nullptr)
        {
            auto cb = RenderEventCallback::create<Class, F>(instance);
            if constexpr (std::is_base_of_v<RenderFeature, Class>) {
                add_hook(E, std::move(cb), priority, enabled, initialized, &instance);
            } else {
                add_hook(E, std::move(cb), priority, enabled, initialized, nullptr);
            }
        }

        /**
         * @brief Bind a member function of a class instance to a RenderEvent.
         *        If Class derives from RenderFeature, automatically uses instance.priority(E), &instance.enabled, and &instance.initialized.
         */
        template <RenderEvent E, auto F, typename Class>
        void bind(Class& instance)
        {
            auto cb = RenderEventCallback::create<Class, F>(instance);
            if constexpr (std::is_base_of_v<RenderFeature, Class>) {
                add_hook(E, std::move(cb), instance.priority(E), &instance.enabled, &instance.initialized, &instance);
            } else {
                add_hook(E, std::move(cb), 0, nullptr, nullptr, nullptr);
            }
        }

        /**
         * @brief Prepare a RenderFrameContext wired to this feature set's event dispatcher and per-frame Services.
         */
        auto prepare_context(const RenderFrameContext& ctx, Services& frame_data) -> RenderFrameContext;

        /**
         * @brief Invoke all enabled hooks bound to the given RenderEvent in priority order.
         */
        void invoke(RenderEvent event, const RenderFrameContext& ctx) const;

        template <RenderEvent E>
        void invoke(const RenderFrameContext& ctx) const
        {
            invoke(E, ctx);
        }

        /**
         * @brief Draw ImGui inspector controls for all registered features.
         */
        void inspect();

        /**
         * @brief Configure registered features from a TOML table ([features.<name>]).
         */
        auto configure(const TOML& config) -> Result<void>;

        /**
         * @brief Serialize registered features into a TOML table under [features.<name>].
         */
        void serialize(TOML& out) const;

        /**
         * @brief Collect optional describe() metadata from registered features into [features.<name>].
         */
        void describe(TOML& out) const;

        /**
         * @brief Validate feature dependencies, resource producer/consumer contracts, and capability
         *        requirements, then order RenderEvent hooks topologically (using priority and registration
         *        order as tie-breakers for independent features).
         */
        auto resolve(const RendererCapabilities* capabilities = nullptr) -> Result<void>;

        /**
         * @brief Check whether a registered feature is eligible to run under the given
         *        (or last resolved) renderer capabilities and current feature registrations,
         *        independent of its runtime enabled toggle.
         */
        auto is_feature_available(StringView name, const RendererCapabilities* capabilities = nullptr) const -> bool;

        /**
         * @brief Enable or disable a feature by name with dependency validation.
         *        When disabling, rejects if another enabled feature requires it unless cascade is true.
         *        When enabling, rejects if required features are missing/disabled unless cascade is true.
         */
        auto set_feature_enabled(StringView name, bool enabled, bool cascade = false) -> Result<void>;

        /**
         * @brief Release GPU resources for features that are currently disabled.
         */
        void trim_inactive();

        /**
         * @brief Return the last resolved active feature execution order (indices into get_features()).
         */
        const Vector<usize>& get_resolved_order() const { return resolved_order; }

    private:
        void add_hook(RenderEvent event, RenderEventCallback callback, int priority, const bool* enabled, const bool* initialized = nullptr, const RenderFeature* owner = nullptr);
        bool try_init_feature(RenderFeature& feature);
        auto find_feature_index(StringView name) const -> usize;
        auto enable_feature(usize target_idx, bool cascade) -> Result<void>;
        auto disable_feature(usize target_idx, bool cascade) -> Result<void>;
        auto find_direct_dependents(usize disabled_idx) const -> Vector<usize>;

        RenderInitContext                           init_ctx{};
        SystemResources                             system_resources{};
        MemoryArena                                 frame_cpu_arena{4096};
        Vector<Own<RenderFeature>>                  features;
        Vector<usize>                               resolved_order;
        RendererCapabilities                        last_capabilities{};
        bool                                        has_capabilities = false;
        Array<Vector<RenderEventHook>, EVENT_COUNT> event_hooks;
        uint                                        next_hook_order = 0;
        bool                                        initialized     = false;
        bool                                        resolved_valid  = true;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_FEATURE_H
