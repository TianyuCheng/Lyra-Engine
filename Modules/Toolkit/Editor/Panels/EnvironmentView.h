#pragma once

#ifndef LYRA_EDITOR_PANELS_ENVIRONMENT_VIEW_H
#define LYRA_EDITOR_PANELS_ENVIRONMENT_VIEW_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Rendering/RendererTypes.h>

namespace lyra
{
    /**
     * @brief Unified World / Environment & Post-Process settings panel.
     *
     * Consolidates active renderer backend selection, TOML settings persistence
     * (per-scene sidecar or project Renderer.toml), scene sky/sun/fog/cloud entities,
     * and active renderer feature controls (atmosphere, GI, exposure, tonemapping, bloom, DoF, TAA).
     */
    struct EnvironmentView
    {
    public:
        explicit EnvironmentView(const Path& project_root = {});

        // lifecycle
        void bind(Application& app);
        void update(AppContext& context);

        // renderer backend & settings persistence
        Path resolve_settings_path(AppContext& context) const;
        bool save_settings(AppContext& context, const Path& override_path = {});
        bool load_settings(AppContext& context, const Path& override_path = {});
        bool switch_renderer_backend(AppContext& context, RendererBackend backend);

        // status queries
        auto get_last_status() const -> StringView { return last_status; }
        auto get_last_saved_path() const -> const Path& { return last_saved_path; }

    private:
        void draw_scene_lighting_section(AppContext& context);

        Path   project_root;
        Path   last_saved_path;
        String last_status;
    };

} // namespace lyra

#endif // LYRA_EDITOR_PANELS_ENVIRONMENT_VIEW_H
