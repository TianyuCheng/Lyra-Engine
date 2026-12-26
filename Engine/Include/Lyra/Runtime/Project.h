#pragma once

#ifndef LYRA_ENGINE_RUNTIME_PROJECT_H
#define LYRA_ENGINE_RUNTIME_PROJECT_H

#include <Lyra/Rendering/RendererTypes.h>

#include <Lyra/Runtime/AppDescs.h>
#include <Lyra/Runtime/AppEnums.h>
#include <Lyra/Runtime/AssetLayer.h>
#include <Lyra/Runtime/InputLayer.h>
#include <Lyra/Runtime/SceneLayer.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Runtime/RenderLayer.h>
#include <Lyra/Runtime/ScriptLayer.h>
#include <Lyra/Runtime/TimingLayer.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Returns the default graphics backend for the current platform.
     */
    RHIBackend default_rhi_backend();

    /**
     * @brief Parses a graphics backend name (vulkan, d3d12, metal).
     *        Falls back to RHIBackend::VULKAN and logs a warning on unknown input.
     */
    RHIBackend parse_rhi_backend(StringView name);

    /**
     * @brief Parses a renderer backend name (forward, deferred, pathtracer, gpudriven).
     *        Falls back to RendererBackend::FORWARD and logs a warning on unknown input.
     */
    RendererBackend parse_renderer_backend(StringView name);

    /**
     * @brief Parsed contents of an optional Project.toml manifest at the project root.
     */
    struct ProjectManifest
    {
        String                    name;
        Path                      startup_scene;
        Optional<uint>            window_width;
        Optional<uint>            window_height;
        Optional<bool>            maximized;
        Optional<bool>            fullscreen;
        Optional<RHIBackend>      rhi_backend;
        Optional<RendererBackend> renderer_backend;
        Vector<Path>              plugins; ///< Optional explicit plugin paths (relative to project root or absolute).
    };

    /**
     * @brief Configuration used to initialize and run a Lyra project host (Editor or Player).
     */
    struct ProjectConfig
    {
        Path            root;                                ///< Project root directory.
        String          title               = "Lyra Engine"; ///< Window title.
        uint            window_width        = 1920;          ///< Initial window width.
        uint            window_height       = 1080;          ///< Initial window height.
        bool            maximized           = false;         ///< Start window maximized.
        bool            fullscreen          = false;         ///< Start window fullscreen.
        bool            graphics_debug      = true;          ///< Enable graphics debug layer.
        bool            graphics_validation = true;          ///< Enable graphics validation layer.
        bool            watch_assets        = false;         ///< Watch project Assets/ for live reimport.
        bool            create_missing_dirs = false;         ///< Create missing project/engine asset & cache directories.
        RHIBackend      rhi_backend         = default_rhi_backend();
        RendererBackend renderer_backend    = RendererBackend::FORWARD;
        WindowBackend   window_backend      = WindowBackend::GLFW;
        SimulationState simulation_state    = SimulationState::PLAY;
        const char*     argv0               = nullptr; ///< Executable argv[0] fallback for engine asset resolution.

        /// @brief Apply manifest window and rendering settings before CLI overrides.
        void apply_manifest(const ProjectManifest& manifest);
    };

    /**
     * @brief Central project runtime host shared by lyra-editor and lyra-player.
     *
     * Owns resolved engine/project paths, dynamically loaded project script plugins,
     * and the standard core engine layer stack (Asset, Timing, Input, Render, Scene, Script).
     *
     * Declare Project before Application so Application and ScriptLayer are destroyed
     * before project plugin shared libraries are unloaded.
     */
    struct Project
    {
    public:
        explicit Project(const ProjectConfig& config);
        virtual ~Project();

        /// @brief Construct from a manifest already parsed during app configuration.
        Project(const ProjectConfig& config, const Path& path, ProjectManifest manifest);
        Project(const Project&)            = delete;
        Project& operator=(const Project&) = delete;
        Project(Project&&)                 = delete;
        Project& operator=(Project&&)      = delete;

        /**
         * @brief Resolves engine assets directory relative to git root or the running executable.
         */
        static Path resolve_engine_assets_dir(const char* argv0 = nullptr);

        /**
         * @brief Registers all built-in asset types and cookers on the given AssetServer.
         */
        static void register_default_assets(AssetServer& ams);

        /**
         * @brief Finds the project manifest under root (prefers Project.toml, falls back to project.toml).
         */
        static Path find_manifest(const Path& root);

        /**
         * @brief Reads and parses a Project.toml / project.toml manifest file.
         */
        static auto read_manifest(const Path& path) -> Result<ProjectManifest>;

        /**
         * @brief Loads <project_root>/Project.toml or project.toml if present (or the given path).
         *        Returns false if the file does not exist or failed to parse.
         */
        bool load_manifest(const Path& path = {});

        /**
         * @brief Updates the runtime ProjectConfig (e.g. after applying CLI overrides over Project.toml).
         */
        void set_config(const ProjectConfig& updated) { config = updated; }

        /**
         * @brief Populates an AppDescriptor with window, graphics, and VFS mounts (sys://, app://).
         */
        void configure_app(AppDescriptor& desc) const;

        /**
         * @brief Creates an Application configured for this project.
         */
        auto create_application() const -> Own<Application>;

        /**
         * @brief Scans Build/ and Binaries/ under the project root and loads project script plugins.
         */
        void load_plugins();

        /**
         * @brief Creates and binds the standard core engine layers onto the Application.
         *
         * Binding order: AssetLayer -> TimingLayer -> InputLayer -> RenderLayer -> SceneLayer -> ScriptLayer.
         */
        void bind_layers(Application& app);

        /**
         * @brief Unloads all loaded project plugin libraries.
         */
        void unload_plugins();

        // Resolved configuration and paths
        auto get_config() const -> const ProjectConfig& { return config; }
        auto get_manifest() const -> const ProjectManifest& { return manifest; }
        bool has_manifest() const { return manifest_loaded; }
        auto get_manifest_path() const -> const Path& { return manifest_path; }
        auto get_root() const -> const Path& { return config.root; }
        auto get_assets_root() const -> const Path& { return assets_root; }
        auto get_caches_root() const -> const Path& { return caches_root; }
        auto get_registry_path() const -> const Path& { return registry_path; }
        auto get_engine_assets_root() const -> const Path& { return engine_assets_root; }
        auto get_engine_caches_root() const -> const Path& { return engine_caches_root; }

        // Standard layers (valid after bind_layers)
        auto get_asset_layer() -> AssetLayer* { return asset_layer.get(); }
        auto get_timing_layer() -> TimingLayer* { return timing_layer.get(); }
        auto get_input_layer() -> InputLayer* { return input_layer.get(); }
        auto get_render_layer() -> RenderLayer* { return render_layer.get(); }
        auto get_scene_layer() -> SceneLayer* { return scene_layer.get(); }
        auto get_script_layer() -> ScriptLayer* { return script_layer.get(); }

    private:
        ProjectConfig   config;
        ProjectManifest manifest;
        bool            manifest_loaded = false;

        Path manifest_path;
        Path assets_root;
        Path caches_root;
        Path registry_path;
        Path engine_assets_root;
        Path engine_caches_root;
        Path packed_app_archive; ///< Optional app.zip / app.pak detected in release bundle.
        Path packed_sys_archive; ///< Optional sys.zip / sys.pak detected in release bundle.

        struct LoadedPlugin
        {
            LYRA_PLUGIN handle       = nullptr;
            ulong       script_token = 0;
        };

        Vector<LoadedPlugin> plugin_handles;

        Own<AssetLayer>  asset_layer;
        Own<TimingLayer> timing_layer;
        Own<InputLayer>  input_layer;
        Own<RenderLayer> render_layer;
        Own<SceneLayer>  scene_layer;
        Own<ScriptLayer> script_layer;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RUNTIME_PROJECT_H
