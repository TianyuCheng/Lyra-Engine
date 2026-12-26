#pragma once

#ifndef LYRA_ENGINE_RUNTIME_APP_API_H
#define LYRA_ENGINE_RUNTIME_APP_API_H

#include <Lyra/Runtime/Project.h>
#include <Lyra/Utilities/Handle.h>
#include <Lyra/Utilities/Plugin.h>

namespace lyra
{
    struct AppInstance;
    using AppHandle = TypedPointerHandle<AppInstance>;

    /// @brief Launch settings shared by the host and an application plugin.
    struct AppLaunch
    {
        ProjectConfig   config;
        Path            manifest_path;
        ProjectManifest manifest;
        Path            startup_scene;
    };

    /// @brief Entry points for a single application instance.
    struct AppAPI
    {
        CString (*get_name)();

        /// @brief Return false with an exit code for help or invalid arguments.
        bool (*configure)(AppLaunch& launch, int argc, const char* argv[], int& exit_code);

        /// @brief Publish the handle before binding callbacks, including on partial failure.
        bool (*create_app)(AppHandle& out, Project& project, Application& app, const AppLaunch& launch);

        /// @brief Release a published instance after application shutdown.
        void (*delete_app)(AppHandle handle);
    };

    using AppPlugin = Plugin<AppAPI>;
} // namespace lyra

#endif // LYRA_ENGINE_RUNTIME_APP_API_H
