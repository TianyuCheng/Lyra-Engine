#pragma once

#include <cxxopts.hpp>
#include <Lyra/Runtime/AppAPI.h>
#include <Lyra/UISystem/Renderer/GUIAPI.h>

namespace lyra
{
    inline bool configure_project(AppLaunch& launch, const cxxopts::Options& options, const cxxopts::ParseResult& args, int& exit_code)
    {
        if (args.count("help")) {
            spdlog::info("{}", options.help());
            exit_code = EXIT_SUCCESS;
            return false;
        }
        exit_code  = EXIT_FAILURE;
        auto& root = launch.config.root;
        if (args.count("project")) root = fs::absolute(args["project"].as<Path>());
        launch.manifest_path = Project::find_manifest(root);
        if (launch.manifest_path.empty()) {
            spdlog::error("Missing Project.toml in '{}'. Pass -p <project_dir>.", root.string());
            return false;
        }
        auto manifest = Project::read_manifest(launch.manifest_path);
        if (!manifest) {
            spdlog::error("{}", manifest.error());
            return false;
        }
        launch.manifest = std::move(*manifest);
        return true;
    }

    inline GUIDescriptor app_ui_descriptor(Application& app)
    {
        GUIDescriptor desc{};
        desc.window   = *app.get_services().get<Window*>();
        desc.surface  = *app.get_services().get<GPUSurface*>();
        desc.compiler = *app.get_services().get<Compiler*>();
        return desc;
    }
} // namespace lyra
