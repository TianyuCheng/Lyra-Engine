#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_VIEW_REGISTRY_H
#define LYRA_ENGINE_RENDERING_RENDER_VIEW_REGISTRY_H

#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Persistent per-view CPU temporal history across frames.
     */
    struct RenderViewHistory
    {
        bool        has_prev_view                   = false;
        uint        frame_index                     = 0;
        Matrix4x4   prev_unjittered_view_projection = Matrix4x4(1.0f);
        GPUExtent2D last_extent                     = {0, 0};
    };

    /**
     * @brief Per-view extraction and rendering settings.
     */
    struct RenderViewSettings
    {
        bool        taa_jitter_enabled = false;
        GPUExtent2D default_extent     = {1280, 720};
    };

    /**
     * @brief Complete state for a registered render view (extracted snapshot + history + settings).
     */
    struct RenderViewState
    {
        RenderViewID       id       = {};
        RenderView         view     = {};
        RenderViewHistory  history  = {};
        RenderViewSettings settings = {};
    };

    /**
     * @brief Registry managing persistent RenderViewState instances keyed by RenderViewID.
     */
    struct RenderViewRegistry
    {
    public:
        RenderViewRegistry()  = default;
        ~RenderViewRegistry() = default;

        /**
         * @brief Register a new render view and return its unique RenderViewID.
         */
        RenderViewID create_view(const RenderViewSettings& settings = {})
        {
            const RenderViewID id{next_id++};
            RenderViewState    state{};
            state.id                 = id;
            state.settings           = settings;
            state.view.view_id       = id;
            state.view.render_extent = settings.default_extent;
            states.emplace(id.value, std::move(state));
            return id;
        }

        /**
         * @brief Unregister and remove a render view by ID.
         */
        bool destroy_view(RenderViewID id)
        {
            return states.erase(id.value) > 0;
        }

        /**
         * @brief Check whether a RenderViewID is currently registered.
         */
        bool contains(RenderViewID id) const
        {
            return id.valid() && states.find(id.value) != states.end();
        }

        /**
         * @brief Look up mutable RenderViewState by ID, or nullptr if not found.
         */
        RenderViewState* get_state(RenderViewID id)
        {
            if (!id.valid()) {
                return nullptr;
            }
            auto it = states.find(id.value);
            return it != states.end() ? &it->second : nullptr;
        }

        /**
         * @brief Look up immutable RenderViewState by ID, or nullptr if not found.
         */
        const RenderViewState* get_state(RenderViewID id) const
        {
            if (!id.valid()) {
                return nullptr;
            }
            auto it = states.find(id.value);
            return it != states.end() ? &it->second : nullptr;
        }

        /**
         * @brief Look up mutable extracted RenderView by ID, or nullptr if not found.
         */
        RenderView* get_view(RenderViewID id)
        {
            auto state = get_state(id);
            return state ? &state->view : nullptr;
        }

        /**
         * @brief Look up immutable extracted RenderView by ID, or nullptr if not found.
         */
        const RenderView* get_view(RenderViewID id) const
        {
            auto state = get_state(id);
            return state ? &state->view : nullptr;
        }

        /**
         * @brief Reset temporal history for a specific view.
         */
        void reset_temporal_history(RenderViewID id)
        {
            if (auto state = get_state(id)) {
                state->history.has_prev_view                   = false;
                state->history.frame_index                     = 0;
                state->history.prev_unjittered_view_projection = Matrix4x4(1.0f);
                state->history.last_extent                     = {0, 0};
            }
        }

        /**
         * @brief Reset temporal history for all registered views.
         */
        void reset_all_temporal_history()
        {
            for (auto& [key, state] : states) {
                state.history.has_prev_view                   = false;
                state.history.frame_index                     = 0;
                state.history.prev_unjittered_view_projection = Matrix4x4(1.0f);
                state.history.last_extent                     = {0, 0};
            }
        }

        void  clear() { states.clear(); }
        usize size() const { return states.size(); }

        auto get_states() -> HashMap<ulong, RenderViewState>& { return states; }
        auto get_states() const -> const HashMap<ulong, RenderViewState>& { return states; }

    private:
        ulong next_id = 1;

        HashMap<ulong, RenderViewState> states;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_VIEW_REGISTRY_H
