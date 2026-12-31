#pragma once

#ifndef LYRA_EDITOR_COMMON_PLAY_SESSION_H
#define LYRA_EDITOR_COMMON_PLAY_SESSION_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Scene/SceneManager.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Utilities/Collections.h>

#include "Common/EditorTruth.h"

namespace lyra
{
    struct World;

    /**
     * @brief Single captured entity entry stored once in pre-order hierarchy traversal.
     *
     * Records exact parent, sibling order (via pre-order traversal of Children::nodes),
     * owning SceneInstanceID, and component state.
     */
    struct PlayEntityRecord
    {
        Entity                    original_entity    = entt::null;
        Entity                    original_parent    = entt::null;
        TruthID                   truth_id           = INVALID_TRUTH_ID;
        SceneInstanceID           owning_instance_id = INVALID_SCENE_INSTANCE;
        bool                      is_active_root     = false;
        bool                      persistent         = false;
        String                    name;
        Vector<ComponentSnapshot> components;
    };

    /**
     * @brief Complete authored world snapshot owned by PlaySession across Play/Pause/Stop.
     */
    struct PlayWorldSnapshot
    {
        bool                     active                  = false;
        bool                     was_dirty               = false;
        SceneInstanceID          active_instance_id      = INVALID_SCENE_INSTANCE;
        Entity                   active_root_entity      = entt::null;
        Vector<SceneInstance>    scene_instances         = {};
        Vector<PlayEntityRecord> entities                = {};
        Vector<TruthID>          selected_truth_ids      = {};
        TruthID                  preview_camera_truth_id = INVALID_TRUTH_ID;
    };

    /**
     * @brief Dedicated editor simulation lifecycle manager (B5, S6).
     *
     * Owns Play/Pause/Step/Stop transitions, single-pass authored world capture,
     * full SceneInstance reconciliation (added, retained, and removed additive scenes),
     * active-root component restoration, and cross-entity reference remapping.
     */
    struct PlaySession
    {
    public:
        using EntityRemapFn     = Function<Entity(Entity) const>;
        using ComponentRemapper = Function<void(World&, Entity, const EntityRemapFn&) const>;

        PlaySession() = default;
        ~PlaySession();

        void bind(Application& app);
        void update_pre(AppContext& context);
        void update_post(AppContext& context);

        bool start(AppContext& context, Entity preview_camera = entt::null);
        bool pause(AppContext& context);
        bool step_frame(AppContext& context, bool defer_to_post = false);
        bool stop(AppContext& context, Entity* out_preview_camera = nullptr);

        void invalidate_snapshot();
        bool has_snapshot() const { return snapshot.active; }
        bool is_playing(const AppContext& context) const;
        bool is_paused(const AppContext& context) const;

        usize retained_snapshot_bytes() const;
        auto  get_last_start_ms() const -> double { return last_start_ms; }
        auto  get_last_stop_ms() const -> double { return last_stop_ms; }
        auto  get_snapshot() const -> const PlayWorldSnapshot& { return snapshot; }

        /**
         * @brief Register an additional custom entity-reference remapper invoked during Stop restoration.
         */
        void register_entity_remapper(ComponentRemapper remapper);

        static auto capture(AppContext& context, Entity preview_camera = entt::null) -> PlayWorldSnapshot;
        static bool restore(
            AppContext&                      context,
            const PlayWorldSnapshot&         snap,
            Entity*                          out_preview_camera = nullptr,
            const Vector<ComponentRemapper>* extra_remappers    = nullptr);

    private:
        enum struct StepState : ubyte
        {
            NONE,
            REQUESTED,
            ARMED,
            EXECUTING,
        };

        PlayWorldSnapshot         snapshot         = {};
        StepState                 step_state       = StepState::NONE;
        double                    last_start_ms    = 0.0;
        double                    last_stop_ms     = 0.0;
        Vector<ComponentRemapper> custom_remappers = {};
        Ref<bool>                 alive_token      = make_ref<bool>(true);
    };
} // namespace lyra

#endif // LYRA_EDITOR_COMMON_PLAY_SESSION_H
