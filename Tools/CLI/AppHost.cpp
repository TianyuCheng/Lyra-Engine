#include "AppHost.h"
#include <absl/cleanup/cleanup.h>
#include <Lyra/Scripting/ScriptRegistry.h>

using namespace lyra;

int lyra::run_configured_app(const AppAPI& api, AppLaunch launch)
{
    Project project(launch.config, launch.manifest_path, launch.manifest);
    project.load_plugins();

    auto app = project.create_application();
    project.bind_layers(*app);

    AppHandle handle;

    absl::Cleanup release = [&] {
        app->shutdown();
        if (handle.valid()) api.delete_app(handle);
    };

    if (!api.create_app(handle, project, *app, launch) || !handle.valid()) {
        spdlog::error("Failed to create {}", api.get_name());
        return EXIT_FAILURE;
    }

    app->run();
    return EXIT_SUCCESS;
}

int lyra::run_app_plugin(const Path& library, const Path& root, int argc, const char* argv[])
{
    AppPlugin plugin;
    auto      token = ScriptRegistry::next_token();

    absl::Cleanup unregister = [token] {
        ScriptRegistry::unregister(token);
    };
    try {
        {
            ScriptRegistry::Scope scope(token);
            if (!plugin.load(library.string())) return EXIT_FAILURE;
        }

        const auto& api = *plugin.get_api();
        if (!api.get_name || !api.configure || !api.create_app || !api.delete_app) {
            spdlog::error("Invalid application plugin '{}'", library.string());
            return EXIT_FAILURE;
        }

        AppLaunch launch;
        launch.config.root  = root;
        launch.config.argv0 = argv[0];

        int code = EXIT_FAILURE;
        if (!api.configure(launch, argc, argv, code))
            return code;

        return run_configured_app(api, std::move(launch));
    } catch (const std::exception& error) {
        spdlog::error("Failed to launch '{}': {}", library.string(), error.what());
        return EXIT_FAILURE;
    }
}
