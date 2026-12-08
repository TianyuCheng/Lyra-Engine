#pragma once

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/String.h>

namespace lyra::model
{
    namespace fs = fs;

    inline Logger get_logger()
    {
        static Logger logger = create_logger("Model", LogLevel::trace);
        return logger;
    }

    struct CacheDirs
    {
        Path models;
        Path meshes;
        Path textures;
        Path materials;
        Path skeletons;
        Path animations;
    };

    inline CacheDirs ensure_cache_dirs(OSPath caches_root)
    {
        Path      root(caches_root);
        CacheDirs dirs = {
            .models     = root / "models",
            .meshes     = root / "meshes",
            .textures   = root / "textures",
            .materials  = root / "materials",
            .skeletons  = root / "skeletons",
            .animations = root / "animations",
        };
        fs::create_directories(dirs.models);
        fs::create_directories(dirs.meshes);
        fs::create_directories(dirs.textures);
        fs::create_directories(dirs.materials);
        fs::create_directories(dirs.skeletons);
        fs::create_directories(dirs.animations);
        return dirs;
    }
} // namespace lyra::model
