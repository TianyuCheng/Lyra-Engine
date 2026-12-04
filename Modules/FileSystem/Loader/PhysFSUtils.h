#pragma once

#include <Lyra/Utilities.hpp>
#include <Lyra/FileSystem.hpp>

#include <physfs.h>

using namespace lyra;

namespace lyra::loader::physfs
{

    // custom deleter for PHYSFS_File
    struct PhysFSFileDeleter
    {
        void operator()(PHYSFS_File* f) const
        {
            if (f) PHYSFS_close(f);
        }
    };

    struct PhysMountPoint
    {
        VFSPath vprefix;
        Path    root;
        uint    priority = 0;
        uint    mount_id = 0;
    };

    struct PhysFSLoader
    {
        Vector<PhysMountPoint*> mounts;
        Mutex                   mounts_mutex;
    };

    using PhysFSFilePtr = Own<PHYSFS_File, PhysFSFileDeleter>;

} // namespace lyra::loader::physfs
