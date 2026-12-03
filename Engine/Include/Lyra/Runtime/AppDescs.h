#pragma once

#ifndef LYRA_ENGINE_RUNTIME_APP_DESCS_H
#define LYRA_ENGINE_RUNTIME_APP_DESCS_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Windowing/WSIDescs.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Compiler/SLCDescs.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/FileSystem/VFSEnums.h>
#include <Lyra/JobSystem/JobScheduler.h>

namespace lyra
{
    struct Application;
    struct FileLoader;

    using AppWindowDescriptor = WindowDescriptor;
    using AppJobDescriptor    = JobSystemDescriptor;

    /**
     * @brief Graphics configuration for the application.
     */
    struct AppGraphicsDescriptor
    {
        RHIBackend backend        = RHIBackend::VULKAN; ///< The rendering backend (e.g., Vulkan, D3D12).
        StringView custom_backend = {};                 ///< The custom backend name if backend is CUSTOM.
        RHIFlags   flags;                               ///< RHI initialization flags.
        uint       frames = 3;                          ///< Number of frames in flight.
    };

    /**
     * @brief Shader compiler configuration for the application.
     */
    struct AppCompilerDescriptor
    {
        CompileTarget   target;              ///< The shader compilation target (e.g., SPIR-V, DXIL).
        CompileFlags    flags;               ///< Compiler flags.
        FileLoader*     fs_loader = nullptr; ///< Virtual filesystem loader for include/import resolution.
        Vector<CString> includes  = {};      ///< Additional shader include search paths.
    };

    /**
     * @brief Virtual filesystem mount configuration.
     */
    struct AppMountPoint
    {
        String scheme;
        Path   physical;
        uint   priority = 0;
    };

    /**
     * @brief File system configuration for the application.
     */
    struct AppFileSystemDescriptor
    {
        FSLoader              backend = FSLoader::NATIVE;
        Vector<AppMountPoint> mounts  = {};
    };

    /**
     * @brief Main application descriptor used for initialization.
     */
    struct AppDescriptor
    {
        friend struct Application;

    public:
        /**
         * @brief Set the window title.
         */
        AppDescriptor& with_title(CString title);
        /**
         * @brief Enable or disable fullscreen mode.
         */
        AppDescriptor& with_fullscreen(bool enable = true);
        /**
         * @brief Set the window to be maximized on startup.
         */
        AppDescriptor& with_window_maximized();
        /**
         * @brief Set the initial window size.
         */
        AppDescriptor& with_window_extent(uint width, uint height);
        /**
         * @brief Set the preferred graphics backend.
         */
        AppDescriptor& with_graphics_backend(RHIBackend backend);
        /**
         * @brief Set a custom graphics backend by name.
         */
        AppDescriptor& with_graphics_backend(StringView custom_backend);
        /**
         * @brief Enable graphics debugging and validation layers.
         */
        AppDescriptor& with_graphics_validation(bool debug = true, bool validation = true);
        /**
         * @brief Set the number of frames in flight.
         */
        AppDescriptor& with_frames_in_flight(uint frames_in_flight);
        /**
         * @brief Set the worker concurrency for the job system (0 = auto-detect).
         */
        AppDescriptor& with_workers(uint workers);
        /**
         * @brief Set the preferred filesystem backend.
         */
        AppDescriptor& with_filesystem_backend(FSLoader backend);
        /**
         * @brief Add a virtual filesystem mount point.
         */
        AppDescriptor& with_mount(CString scheme, const Path& physical, uint priority = 0);
        /**
         * @brief Set the virtual file loader for the shader compiler.
         */
        AppDescriptor& with_file_loader(FileLoader* loader);
        /**
         * @brief Set additional shader include search paths.
         */
        AppDescriptor& with_shader_includes(const Vector<CString>& includes);

    private:
        AppWindowDescriptor     wsi;
        AppGraphicsDescriptor   rhi;
        AppCompilerDescriptor   slc;
        JobSystemDescriptor     jobs;
        AppFileSystemDescriptor vfs;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RUNTIME_APP_DESCS_H
