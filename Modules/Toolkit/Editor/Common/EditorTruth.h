#pragma once

#ifndef LYRA_EDITOR_COMMON_EDITOR_TRUTH_H
#define LYRA_EDITOR_COMMON_EDITOR_TRUTH_H

#include <Lyra/Scene/World.h>
#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Scripting/ScriptTypes.h>

#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct SceneTree;
    struct AppContext;
    struct ScriptLayer;
    struct SceneManager;

    using TruthID                            = GUID;
    constexpr TruthID INVALID_TRUTH_ID       = 0;
    constexpr usize   DEFAULT_MAX_UNDO_STEPS = 128;
    constexpr usize   DEFAULT_MAX_UNDO_BYTES = 64u * 1024u * 1024u;

    /**
     * @brief Immutable type-erased copy of a single reflected component.
     */
    struct ComponentSnapshot
    {
        String        type_name;
        ComponentData data;
        bool          disabled      = false;
        usize         payload_bytes = 0;
    };

    /**
     * @brief Immutable snapshot of an entity's identity, hierarchy placement, name, and components.
     */
    struct EntitySnapshot
    {
        TruthID                   id            = INVALID_TRUTH_ID;
        TruthID                   parent        = INVALID_TRUTH_ID;
        usize                     sibling_index = 0;
        String                    name;
        Vector<ComponentSnapshot> components;
    };

    /**
     * @brief Lightweight single-component delta payload for ordinary property edits (S3).
     */
    struct ComponentDelta
    {
        TruthID           entity_id = INVALID_TRUTH_ID;
        String            component_name;
        bool              had_before = false;
        bool              has_after  = false;
        ComponentSnapshot before;
        ComponentSnapshot after;
    };

    /**
     * @brief Atomic entity-level truth mutation kind.
     */
    enum struct TruthOpKind : ubyte
    {
        CREATE_ENTITY,
        DESTROY_ENTITY,
        MODIFY_ENTITY,
        MODIFY_COMPONENT,
    };

    /**
     * @brief Single reversible entity or component operation.
     */
    struct TruthOp
    {
        TruthOpKind    kind = TruthOpKind::MODIFY_ENTITY;
        EntitySnapshot before;
        EntitySnapshot after;
        ComponentDelta delta;
    };

    /**
     * @brief Named atomic undo/redo transaction consisting of one or more entity operations.
     */
    struct TruthTransaction
    {
        String          label;
        Vector<TruthOp> ops;
        usize           retained_bytes = 0;
    };

    /**
     * @brief Truth-over-EnTT editor history database providing stable TruthIDs, immutable snapshots,
     *        transactional Undo/Redo, and SceneManager dirty-state synchronization.
     */
    struct EditorTruth
    {
    public:
        explicit EditorTruth(usize max_history = DEFAULT_MAX_UNDO_STEPS);
        ~EditorTruth();

        EditorTruth(const EditorTruth&)            = delete;
        EditorTruth& operator=(const EditorTruth&) = delete;

        /**
         * @brief Bind editor services (SceneManager, ScriptLayer) and scene lifecycle hooks.
         */
        void bind(AppContext& context);

        /**
         * @brief Reset identity maps and undo/redo history (e.g. when a new scene is loaded or created).
         */
        void reset();

        /**
         * @brief Mark the current history cursor as matching the saved scene on disk.
         */
        void mark_saved();

        /**
         * @brief Invalidate the saved history checkpoint (e.g. after a partial save that omitted unpersisted components).
         */
        void invalidate_saved_state();

        // --- Identity mapping ---

        TruthID id_of(Entity entity);
        TruthID find_id(Entity entity) const;
        Entity  entity_of(TruthID id) const;
        void    rebind_entity(TruthID id, Entity entity);

        // --- Snapshot capture ---

        auto capture_entity(const World& world, Entity entity, const ScriptLayer* scripting = nullptr, Optional<usize> sibling = {}) -> EntitySnapshot;

        // --- Recording helpers ---

        /**
         * @brief Record a newly created/spawned entity subtree as an undoable transaction.
         */
        void record_create_subtree(const World& world, Entity root, String label, const ScriptLayer* scripting = nullptr);

        /**
         * @brief Capture an entity subtree, unlink and destroy it in World, and commit as an undoable transaction.
         */
        void destroy_subtree_recorded(World& world, Entity root, String label, const ScriptLayer* scripting = nullptr);

        /**
         * @brief Capture all child subtrees of parent, destroy them, and commit as a single undoable transaction.
         */
        void destroy_children_recorded(World& world, Entity parent, String label, const ScriptLayer* scripting = nullptr);

        /**
         * @brief Begin a coalesced modification on an entity (e.g. gizmo drag or inspector slider drag).
         */
        void begin_modify(const World& world, Entity entity, String label, const ScriptLayer* scripting = nullptr);

        /**
         * @brief Begin a coalesced modification using a pre-captured snapshot of a specific component.
         */
        void begin_modify_component(
            const World&       world,
            Entity             entity,
            StringView         component_name,
            ComponentData      before_component,
            String             label,
            const ScriptLayer* scripting = nullptr);

        /**
         * @brief Finalize the active modification by capturing the entity's post-edit snapshot and committing.
         * @return true if a non-noop transaction was committed, false if suppressed or invalid.
         */
        bool end_modify(const World& world, Entity entity, const ScriptLayer* scripting = nullptr);

        /**
         * @brief Return true when a component delta represents no observable change.
         */
        static bool is_component_delta_noop(const ComponentDelta& delta, const ComponentDescriptor* desc);

        /**
         * @brief Discard an active uncommitted modification without recording a transaction.
         */
        void cancel_modify();

        bool has_pending_modify() const { return pending_modify.has_value(); }

        /**
         * @brief Commit a pre-built transaction directly.
         */
        void commit(TruthTransaction transaction);

        /**
         * @brief Begin an explicit transaction scope that groups all nested commits under one label.
         */
        void begin_transaction(String label);

        /**
         * @brief End the current transaction scope; commits the grouped ops when the outermost scope closes.
         */
        void end_transaction();

        bool is_in_transaction() const { return transaction_depth > 0; }

        // --- Undo / Redo execution ---

        bool undo(World& world, SceneTree* hierarchy = nullptr, const ScriptLayer* scripting = nullptr);
        bool redo(World& world, SceneTree* hierarchy = nullptr, const ScriptLayer* scripting = nullptr);

        bool undo(AppContext& context);
        bool redo(AppContext& context);

        // --- Inspection / Queries ---

        bool can_undo() const { return cursor > 0; }
        bool can_redo() const { return cursor < history.size(); }
        bool is_edit_mode() const;

        auto undo_label() const -> StringView;
        auto redo_label() const -> StringView;

        usize undo_count() const { return cursor; }
        usize redo_count() const { return history.size() - cursor; }
        usize history_size() const { return history.size(); }

        bool is_at_saved_state() const { return saved_cursor.has_value() && *saved_cursor == cursor; }

        void  set_max_history(usize limit);
        void  set_max_history_bytes(usize byte_budget);
        usize max_history_bytes() const { return max_bytes; }
        usize retained_memory_bytes() const { return total_retained_bytes; }

        // --- Instrumentation metrics (M5, S3) ---

        ulong capture_entity_count() const { return metric_entity_captures; }
        ulong copied_payload_bytes() const { return metric_copied_bytes; }
        void  reset_metrics()
        {
            metric_entity_captures = 0;
            metric_copied_bytes    = 0;
        }

        static usize estimate_transaction_bytes(const TruthTransaction& tx);

    private:
        struct PendingModify
        {
            bool           is_component_delta = false;
            String         label;
            EntitySnapshot before;
            ComponentDelta delta;
        };

        auto resolve_scripting(const ScriptLayer* override_layer) const -> const ScriptLayer*;
        auto find_descriptor(StringView type_name, const ScriptLayer* scripting) const -> const ComponentDescriptor*;
        auto capture_single_component(const World& world, Entity entity, StringView type_name, const ScriptLayer* scripting, bool& out_present) -> ComponentSnapshot;
        void apply_component_delta(World& world, const ComponentDelta& delta, bool apply_after, const ScriptLayer* scripting);
        void enforce_history_limits();
        void recompute_retained_bytes();
        void sync_dirty_flag() const;

        struct PendingAttachment
        {
            Entity  entity        = entt::null;
            TruthID parent_id     = INVALID_TRUTH_ID;
            usize   sibling_index = 0;
        };

        void collect_create_ops(const World& world, Entity entity, const ScriptLayer* scripting, Vector<TruthOp>& ops, Optional<usize> sibling = {});
        void collect_destroy_ops(const World& world, Entity entity, const ScriptLayer* scripting, Vector<TruthOp>& ops, Optional<usize> sibling = {});

        Entity recreate_entity(World& world, const EntitySnapshot& snap, const ScriptLayer* scripting, Vector<PendingAttachment>* deferred_attachments = nullptr);
        void   destroy_entity_by_id(World& world, TruthID id);
        void   apply_entity_snapshot(World& world, const EntitySnapshot& snap, const ScriptLayer* scripting, Vector<PendingAttachment>* deferred_attachments = nullptr);
        void   apply_pending_attachments(World& world, Vector<PendingAttachment>& pending);

    private:
        usize                      max_history            = DEFAULT_MAX_UNDO_STEPS;
        usize                      max_bytes              = DEFAULT_MAX_UNDO_BYTES;
        usize                      total_retained_bytes   = 0;
        ulong                      metric_entity_captures = 0;
        ulong                      metric_copied_bytes    = 0;
        TruthID                    next_id                = 1;
        HashMap<TruthID, Entity>   truth_to_entity;
        HashMap<Entity, TruthID>   entity_to_truth;
        Vector<TruthTransaction>   history;
        usize                      cursor       = 0;
        Optional<usize>            saved_cursor = 0;
        Optional<PendingModify>    pending_modify;
        usize                      transaction_depth = 0;
        Optional<TruthTransaction> active_transaction;
        Ref<bool>                  alive_token = make_ref<bool>(true);

        SceneManager* bound_scene_mgr = nullptr;
        ScriptLayer*  bound_scripting = nullptr;
    };

    /**
     * @brief RAII guard that groups all EditorTruth operations within its lifetime into one undo step.
     */
    struct ScopedTransaction
    {
    public:
        explicit ScopedTransaction(EditorTruth& truth, String label)
            : truth(&truth)
        {
            this->truth->begin_transaction(std::move(label));
        }

        explicit ScopedTransaction(EditorTruth* truth, String label)
            : truth(truth)
        {
            if (this->truth) {
                this->truth->begin_transaction(std::move(label));
            }
        }

        ~ScopedTransaction()
        {
            if (truth) {
                truth->end_transaction();
            }
        }

        ScopedTransaction(const ScopedTransaction&)            = delete;
        ScopedTransaction& operator=(const ScopedTransaction&) = delete;

    private:
        EditorTruth* truth = nullptr;
    };

} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_TRUTH_H
