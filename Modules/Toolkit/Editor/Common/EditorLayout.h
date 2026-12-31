#pragma once

#ifndef LYRA_EDITOR_COMMON_EDITOR_LAYOUT_H
#define LYRA_EDITOR_COMMON_EDITOR_LAYOUT_H

#include <Lyra/Runtime/Application.h>
#include <Lyra/UISystem/Widgets/UIDock.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{
    /**
     * @brief Named editor workspace layout presets.
     */
    enum struct EditorLayoutPreset : ubyte
    {
        DEFAULT,
        LOOKDEV,
        PROFILING,
        WIDE_VIEWPORT,
    };

    /**
     * @brief Live telemetry snapshot rendered in the editor status bar.
     */
    struct EditorStatusSnapshot
    {
        String rhi_backend;
        String renderer_name;
        float  fps             = 0.0f;
        float  frame_time_ms   = 0.0f;
        usize  selection_count = 0;
        bool   scene_dirty     = false;
        String scene_name;
        bool   assets_watching = false;
        usize  error_count     = 0;
        usize  warning_count   = 0;
    };

    struct EditorLayoutDescriptor
    {
        ui::workspace::WorkspaceLayout layout = {};
        ui::workspace::DockSpaceFlags  flags  = ui::DockSpaceFlag::PassthruCentralNode;
    };

    /**
     * @brief Manages editor dockspace layout, named layout presets, collapsible sidebars,
     *        activity bar toggles, and live status bar telemetry.
     */
    struct EditorLayout
    {
    public:
        explicit EditorLayout(const EditorLayoutDescriptor& descriptor = {}, const Path& storage_path = {});

        // lifecycle
        void bind(Application& app);
        void update(AppContext& context);

        // layout presets
        void apply_preset(AppContext& context, EditorLayoutPreset preset);
        auto get_active_preset() const -> EditorLayoutPreset { return active_preset; }
        auto get_workspace_layout() const -> const ui::workspace::WorkspaceLayout& { return descriptor.layout; }

        static auto preset_layout(EditorLayoutPreset preset) -> ui::workspace::WorkspaceLayout;
        static auto preset_name(EditorLayoutPreset preset) -> CString;

        // collapsible sidebar controls
        void set_left_collapsed(AppContext& context, bool collapsed);
        void set_right_collapsed(AppContext& context, bool collapsed);
        void set_bottom_collapsed(AppContext& context, bool collapsed);
        void toggle_left_sidebar(AppContext& context);
        void toggle_right_sidebar(AppContext& context);
        void toggle_bottom_panel(AppContext& context);

        bool is_left_collapsed() const { return left_collapsed; }
        bool is_right_collapsed() const { return right_collapsed; }
        bool is_bottom_collapsed() const { return bottom_collapsed; }

        // status telemetry & console integration
        auto collect_status(AppContext& context) const -> EditorStatusSnapshot;
        void open_console_from_status(AppContext& context);

    private:
        void render_workspace_shell_bar(AppContext& context);
        void render_activity_controls(AppContext& context);
        void render_status_controls(AppContext& context);
        void sync_panel_visibility(AppContext& context) const;
        void load_state_from_disk();
        void save_state_to_disk() const;

        EditorLayoutDescriptor descriptor              = {};
        Path                   storage_path            = {};
        EditorLayoutPreset     active_preset           = EditorLayoutPreset::DEFAULT;
        bool                   left_collapsed          = false;
        bool                   right_collapsed         = false;
        bool                   bottom_collapsed        = false;
        bool                   pending_visibility_sync = false;
        float                  expanded_left_ratio     = 0.18f;
        float                  expanded_right_ratio    = 0.24f;
        float                  expanded_bottom_ratio   = 0.28f;
        float                  smoothed_dt             = 1.0f / 60.0f;
    };

} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_LAYOUT_H
