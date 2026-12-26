#pragma once

#ifndef LYRA_MODULE_COMPILER_SLANG_COMPILER_H
#define LYRA_MODULE_COMPILER_SLANG_COMPILER_H

#include "SlangCommon.h"
#include "SlangFileSystem.h"
#include "SlangReflection.h"
#include <Lyra/Compiler/SLCDescs.h>

using namespace lyra;

struct CompileResultInternal
{
    struct LinkedEntry
    {
        ComPtr<slang::IComponentType> program;

        uint entry_point_index = 0;
    };

    ComPtr<slang::ISession>         session;
    ComPtr<slang::IModule>          module;
    CompileTarget                   target     = CompileTarget::SPIRV;
    ushort                          host_flags = 0;
    String                          module_name;
    String                          source_text;
    HashMap<String, GPUShaderStage> host_entry_stages;

    // cached compiled binaries — keyed by entry point name.
    // blob.data pointers returned to callers are stable views into this storage;
    // they are freed automatically when this struct is destroyed (delete_module).
    HashMap<String, Vector<uint8_t>> compiled_blobs;

    // linked programs populated during reflect() and reused by get_shader_blob()
    // so Slang does not re-run target codegen for the same entry point.
    HashMap<String, LinkedEntry> linked_programs;

    auto get_entry_point(CString entry) const -> ComPtr<slang::IEntryPoint>;
    auto get_linked_program(CString entry) const -> ComPtr<slang::IComponentType>;
    auto get_composed_program(CString entry) const -> ComPtr<slang::IComponentType>;

    bool get_shader_blob(CString entry, ShaderBlob& blob);
};

struct CompilerWrapper
{
    ComPtr<slang::ISession>     session;
    ComPtr<slang::IModule>      builtin;
    Vector<String>              search_path_strings;
    FileLoader*                 fs_loader = nullptr;
    ComPtr<ISlangFileSystemExt> file_system;
    CompileTarget               target;

    struct CachedModule
    {
        ComPtr<slang::IModule>          module;
        String                          source_text;
        ushort                          host_flags = 0;
        HashMap<String, GPUShaderStage> host_entry_stages;
    };

    HashMap<String, CachedModule> module_cache;

    static void init();
    static auto cache_tag() -> CString;

    explicit CompilerWrapper(const CompilerDescriptor& descriptor);

    auto select_profile(const CompilerDescriptor& descriptor) const -> SlangProfileID;
    auto select_target(const CompilerDescriptor& descriptor) const -> SlangCompileTarget;

    void init_builtin_module();

    bool compile(const CompileDescriptor& desc, CompileResultInternal& result);
    bool reflect(ShaderEntryPoints entries, ReflectResultInternal& result);
};

#endif // LYRA_MODULE_COMPILER_SLANG_COMPILER_H
