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
        virtual auto bind(RenderFeatureSet& features) -> void = 0;

        /**
         * @brief Initialize GPU resources and pipelines for this feature.
         */
        virtual bool init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr)
        {
            return true;
        }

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
            RenderEventCallback callback;
            int                 priority    = 0;
            uint                order       = 0;
            const bool*         enabled     = nullptr;
            const bool*         initialized = nullptr;
        };

        RenderFeatureSet()  = default;
        ~RenderFeatureSet() = default;

        RenderFeatureSet(const RenderFeatureSet&)            = delete;
        RenderFeatureSet& operator=(const RenderFeatureSet&) = delete;

        RenderFeatureSet(RenderFeatureSet&&) noexcept            = default;
        RenderFeatureSet& operator=(RenderFeatureSet&&) noexcept = default;

        /**
         * @brief Initialize all registered features with the given device, compiler, and optional shader cache.
         */
        void init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache = nullptr, FileLoader* file_loader = nullptr, const SystemResources& sys_resources = {});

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
                existing->set_system_resources(system_resources);
                if (initialized && existing->enabled && !existing->initialized) {
                    existing->initialized = existing->init(device, compiler, shader_cache, file_loader);
                }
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
            add_hook(E, std::move(cb), priority, enabled, initialized);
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
                add_hook(E, std::move(cb), instance.priority(E), &instance.enabled, &instance.initialized);
            } else {
                add_hook(E, std::move(cb), 0, nullptr, nullptr);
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

    private:
        void add_hook(RenderEvent event, RenderEventCallback callback, int priority, const bool* enabled, const bool* initialized = nullptr);

        GPUDevice                                   device;
        Compiler                                    compiler;
        ShaderCache*                                shader_cache = nullptr;
        FileLoader*                                 file_loader  = nullptr;
        SystemResources                             system_resources{};
        MemoryArena                                 frame_cpu_arena{4096};
        Vector<Own<RenderFeature>>                  features;
        Array<Vector<RenderEventHook>, EVENT_COUNT> event_hooks;
        uint                                        next_hook_order = 0;
        bool                                        initialized     = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_FEATURE_H
