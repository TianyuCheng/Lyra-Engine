#include <regex>
#include <fstream>

#include <Lyra/FileSystem.hpp>
#include <Lyra/Utilities/Hash.h>
#include <Lyra/Compiler/HostShaderFormat.h>
#include <Lyra/Compiler/MetalShaderFormat.h>

#include "SlangCompiler.h"
#include "SlangHostPrelude.h"

using namespace lyra;

static uint get_shader_entry_point_index(slang::ProgramLayout* layout, slang::EntryPointReflection* refl)
{
    for (uint i = 0; i < layout->getEntryPointCount(); i++)
        if (layout->getEntryPointByIndex(i) == refl)
            return i;

    assert(!"Failed to find shader entry point!");
    return ~0u;
}

static void append_metal_shader_metadata(slang::IComponentType* linked_program, uint entry_point_index, Vector<uint8_t>& cached)
{
    auto layout = linked_program ? linked_program->getLayout() : nullptr;
    auto ep     = layout ? layout->getEntryPointByIndex(entry_point_index) : nullptr;
    if (!ep || ep->getStage() != SLANG_STAGE_COMPUTE) {
        return;
    }

    SlangUInt tg[3] = {0, 0, 0};
    ep->getComputeThreadGroupSize(3, tg);
    if (tg[0] == 0 || tg[1] == 0 || tg[2] == 0) {
        return;
    }

    const usize         code_size = cached.size();
    MetalShaderMetadata meta{};
    meta.threadgroup_size[0] = static_cast<uint>(tg[0]);
    meta.threadgroup_size[1] = static_cast<uint>(tg[1]);
    meta.threadgroup_size[2] = static_cast<uint>(tg[2]);
    meta.code_size           = static_cast<uint>(code_size);
    meta.magic               = METAL_META_MAGIC;
    cached.resize(code_size + sizeof(MetalShaderMetadata));
    std::memcpy(cached.data() + code_size, &meta, sizeof(MetalShaderMetadata));
}

#pragma region CompilerWrapper
static int get_user_attribute_int(slang::VariableReflection* var, const char* name)
{
    if (!var) return -1;
    auto attr = var->findUserAttributeByName(get_global_session(), name);
    if (attr && attr->getArgumentCount() > 0) {
        int val = 0;
        if (attr->getArgumentValueInt(0, &val) == SLANG_OK) return val;
    }
    return -1;
}

static bool has_user_attribute(slang::VariableReflection* var, const char* name)
{
    return var && var->findUserAttributeByName(get_global_session(), name) != nullptr;
}

static bool extract_host_param_bindings(slang::ProgramLayout* layout, HostParamBinding* params, uint& out_param_count)
{
    if (!layout || !params) return true;

    uint param_idx = 0;
    for (uint i = 0; i < layout->getParameterCount(); ++i) {
        auto param_var_layout = layout->getParameterByIndex(i);
        if (!param_var_layout) continue;

        auto var = param_var_layout->getVariable();
        if (!var) continue;

        auto type_layout = param_var_layout->getTypeLayout();
        if (!type_layout) continue;

        if (type_layout->getKind() == slang::TypeReflection::Kind::ParameterBlock) {
            usize pb_offset = param_var_layout->getOffset(SLANG_PARAMETER_CATEGORY_UNIFORM);
            int   set       = get_user_attribute_int(var, "group");
            if (set < 0) set = get_user_attribute_int(var, "lyra_group");
            if (set < 0) set = get_user_attribute_int(var, "set");
            if (set < 0) set = get_user_attribute_int(var, "lyra_set");
            if (set < 0) set = static_cast<int>(param_var_layout->getOffset(SLANG_PARAMETER_CATEGORY_SUB_ELEMENT_REGISTER_SPACE));
            if (set < 0) set = 0;

            auto elem_var  = type_layout->getElementVarLayout();
            auto elem_type = elem_var ? elem_var->getTypeLayout() : nullptr;
            if (elem_type) {
                uint field_count = elem_type->getFieldCount();
                for (uint f = 0; f < field_count; ++f) {
                    auto field = elem_type->getFieldByIndex(f);
                    if (!field) continue;
                    if (param_idx >= HOST_SHADER_MAX_PARAMS) {
                        get_logger()->error("Host shader exceeds HOST_SHADER_MAX_PARAMS ({})", HOST_SHADER_MAX_PARAMS);
                        return false;
                    }
                    auto fvar = field->getVariable();

                    int binding = get_user_attribute_int(fvar, "binding");
                    if (binding < 0) binding = get_user_attribute_int(fvar, "lyra_binding");
                    if (binding < 0) {
                        binding = static_cast<int>(f);
                    }

                    usize f_offset = field->getOffset(SLANG_PARAMETER_CATEGORY_UNIFORM);
                    usize f_size   = field->getTypeLayout()->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
                    if (f_size == 0) f_size = sizeof(void*);

                    auto& p         = params[param_idx++];
                    p.block_offset  = static_cast<ushort>(pb_offset);
                    p.offset        = static_cast<ushort>(f_offset);
                    p.size          = static_cast<ushort>(f_size);
                    p.set           = static_cast<uint8_t>(set);
                    p.binding       = static_cast<uint8_t>(binding);
                    p.is_immediates = 0;
                }
            }
        } else {
            if (param_idx >= HOST_SHADER_MAX_PARAMS) {
                get_logger()->error("Host shader exceeds HOST_SHADER_MAX_PARAMS ({})", HOST_SHADER_MAX_PARAMS);
                return false;
            }
            bool is_imm = has_user_attribute(var, "immediates") || has_user_attribute(var, "lyra_immediates");
            int  set    = get_user_attribute_int(var, "group");
            if (set < 0) set = get_user_attribute_int(var, "lyra_group");
            if (set < 0) set = get_user_attribute_int(var, "set");
            if (set < 0) set = get_user_attribute_int(var, "lyra_set");
            if (set < 0) set = 0;

            int binding = get_user_attribute_int(var, "binding");
            if (binding < 0) binding = get_user_attribute_int(var, "lyra_binding");
            if (binding < 0) binding = 0;

            usize offset = param_var_layout->getOffset(SLANG_PARAMETER_CATEGORY_UNIFORM);
            usize size   = type_layout->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);

            auto& p         = params[param_idx++];
            p.block_offset  = 0xFFFF;
            p.offset        = static_cast<ushort>(offset);
            p.size          = static_cast<ushort>(size);
            p.set           = static_cast<uint8_t>(set);
            p.binding       = static_cast<uint8_t>(binding);
            p.is_immediates = is_imm ? 1 : 0;
        }
    }
    out_param_count = param_idx;
    return true;
}

static void extract_host_entry_stages(const String& source_text, HashMap<String, GPUShaderStage>& out_stages)
{
    out_stages.clear();
    if (source_text.empty()) return;

    static const std::regex entry_stage_re(
        R"re(\[shader\("(vertex|fragment|compute|mesh|amplification)"\)\]\s*(?:public\s+)?[A-Za-z0-9_<>]+\s+([A-Za-z0-9_]+)\s*\()re");
    auto begin = std::sregex_iterator(source_text.begin(), source_text.end(), entry_stage_re);
    auto end   = std::sregex_iterator();
    for (auto it = begin; it != end; ++it) {
        String st   = (*it)[1].str();
        String name = (*it)[2].str();
        if (st == "vertex") {
            out_stages[name] = GPUShaderStage::VERTEX;
        } else if (st == "fragment") {
            out_stages[name] = GPUShaderStage::FRAGMENT;
        } else if (st == "compute") {
            out_stages[name] = GPUShaderStage::COMPUTE;
        } else if (st == "mesh") {
            out_stages[name] = GPUShaderStage::MESH;
        } else if (st == "amplification") {
            out_stages[name] = GPUShaderStage::TASK;
        }
    }
}

static ushort find_depth_output_offset(slang::ProgramLayout* layout, CString entry, const String& source_text)
{
    if (!layout) return 0xFFFF;

    String depth_field_name;
    if (!source_text.empty()) {
        static const std::regex depth_field_re(R"re(([A-Za-z0-9_]+)\s*:\s*SV_[Dd][Ee][Pp][Tt][Hh])re");
        std::smatch             m;
        if (std::regex_search(source_text, m, depth_field_re)) {
            depth_field_name = m[1].str();
        }
    }

    for (uint i = 0; i < layout->getEntryPointCount(); ++i) {
        auto ep = layout->getEntryPointByIndex(i);
        if (!ep) continue;
        if (entry && std::strcmp(ep->getName(), entry) != 0) {
            String wrapper = String(entry) + "_Callable";
            if (std::strcmp(ep->getName(), wrapper.c_str()) != 0) continue;
        }

        // check result var layout
        auto check_struct = [&](slang::TypeLayoutReflection* t) -> ushort {
            if (!t) return 0xFFFF;
            if (t->getKind() == slang::TypeReflection::Kind::Pointer) {
                t = t->getElementTypeLayout();
            }
            if (t && t->getKind() == slang::TypeReflection::Kind::Scalar) {
                if (!depth_field_name.empty()) return 0;
            }
            auto iequals = [](const char* a, const char* b) {
#ifdef _WIN32
                return _stricmp(a, b) == 0;
#else
                return strcasecmp(a, b) == 0;
#endif
            };
            if (t && t->getKind() == slang::TypeReflection::Kind::Struct) {
                for (uint f = 0; f < t->getFieldCount(); ++f) {
                    auto field = t->getFieldByIndex(f);
                    if (!field) continue;
                    const char* sem = field->getSemanticName();
                    if (sem && (iequals(sem, "SV_Depth") || iequals(sem, "SV_DepthGreaterEqual") || iequals(sem, "SV_DepthLessEqual"))) {
                        return static_cast<ushort>(field->getOffset(SLANG_PARAMETER_CATEGORY_UNIFORM));
                    }
                    const char* fname = field->getName();
                    if (fname && !depth_field_name.empty() && iequals(fname, depth_field_name.c_str())) {
                        return static_cast<ushort>(field->getOffset(SLANG_PARAMETER_CATEGORY_UNIFORM));
                    }
                }
            }
            return 0xFFFF;
        };

        if (auto res_var = ep->getResultVarLayout()) {
            ushort off = check_struct(res_var->getTypeLayout());
            if (off != 0xFFFF) return off;
        }

        // check entry point parameters (such as out_v in wrapper)
        for (uint p = 0; p < ep->getParameterCount(); ++p) {
            auto param = ep->getParameterByIndex(p);
            if (!param) continue;
            ushort off = check_struct(param->getTypeLayout());
            if (off != 0xFFFF) return off;
        }
    }
    return 0xFFFF;
}

void CompilerWrapper::init()
{
    createGlobalSession(get_global_session().writeRef());
    if (auto global = get_global_session()) {
        ComPtr<ISlangBlob> existing;
        global->getLanguagePrelude(SLANG_SOURCE_LANGUAGE_CPP, existing.writeRef());
        String prelude;
        if (existing && existing->getBufferPointer() && existing->getBufferSize() > 0) {
            prelude.assign(static_cast<const char*>(existing->getBufferPointer()), existing->getBufferSize());
            while (!prelude.empty() && prelude.back() == '\0') {
                prelude.pop_back();
            }
        }
        prelude += "\n";
        prelude += SLANG_HOST_CPP_PRELUDE;
        global->setLanguagePrelude(SLANG_SOURCE_LANGUAGE_CPP, prelude.c_str());
    }
}

CompilerWrapper::CompilerWrapper(const CompilerDescriptor& descriptor)
{
    this->target    = descriptor.target == CompileTarget::AUTO ? CompileTarget::SPIRV : descriptor.target;
    this->fs_loader = descriptor.fs_loader;

    Vector<slang::CompilerOptionEntry> options;

    static String immediates_key = "IMMEDIATES";
    static String immediates_val = "register(b0, space" + std::to_string(D3D12_ImmediateRegisterSpace) + ")";
    // metal has no register spaces; we intentionally use METAL_ImmediateBufferIndex for both the buffer
    // slot (b) and the space field so reflection can identify the immediates by matching both values.
    // create_immediates() mirrors this assumption when validating the reflected offset.space.
    static String immediates_msl = "register(b" + std::to_string(METAL_ImmediateBufferIndex) + ", space" + std::to_string(METAL_ImmediateBufferIndex) + ")";

    // special treatment for immediates
    {
        auto entry               = slang::CompilerOptionEntry{};
        entry.name               = slang::CompilerOptionName::MacroDefine;
        entry.value.kind         = slang::CompilerOptionValueKind::String;
        entry.value.stringValue0 = immediates_key.c_str();
        entry.value.stringValue1 = target == CompileTarget::MSL
                                       ? immediates_msl.c_str()
                                       : immediates_val.c_str();
        options.push_back(entry);
    }

    // include dirs
    for (auto& include : descriptor.includes) {
        auto entry               = slang::CompilerOptionEntry{};
        entry.name               = slang::CompilerOptionName::Include;
        entry.value.kind         = slang::CompilerOptionValueKind::String;
        entry.value.stringValue0 = include;
        options.push_back(entry);
    }

    // preprocessor macros
    for (auto& macro : descriptor.defines) {
        auto entry               = slang::CompilerOptionEntry{};
        entry.name               = slang::CompilerOptionName::MacroDefine;
        entry.value.kind         = slang::CompilerOptionValueKind::String;
        entry.value.stringValue0 = macro.key.c_str();
        entry.value.stringValue1 = macro.value.c_str();
        options.push_back(entry);
    }

    // emit option (SPIRV)
    if (target == CompileTarget::SPIRV) {
        auto emit            = slang::CompilerOptionEntry{};
        emit.name            = slang::CompilerOptionName::EmitSpirvDirectly;
        emit.value.kind      = slang::CompilerOptionValueKind::Int;
        emit.value.intValue0 = 1;
        options.push_back(emit);
    }

    // preserve entry name and force scalar buffer layout (SPIRV)
    if (target == CompileTarget::SPIRV) {
        auto emit            = slang::CompilerOptionEntry{};
        emit.name            = slang::CompilerOptionName::VulkanUseEntryPointName;
        emit.value.kind      = slang::CompilerOptionValueKind::Int;
        emit.value.intValue0 = 1;
        options.push_back(emit);

        auto scalar            = slang::CompilerOptionEntry{};
        scalar.name            = slang::CompilerOptionName::GLSLForceScalarLayout;
        scalar.value.kind      = slang::CompilerOptionValueKind::Int;
        scalar.value.intValue0 = 1;
        options.push_back(scalar);

        auto bindless_space            = slang::CompilerOptionEntry{};
        bindless_space.name            = slang::CompilerOptionName::BindlessSpaceIndex;
        bindless_space.value.kind      = slang::CompilerOptionValueKind::Int;
        bindless_space.value.intValue0 = 3;
        options.push_back(bindless_space);
    }

    // optimize host CPU kernels and strip debug info for faster runtime execution
    if (target == CompileTarget::HOST) {
        auto host_macro               = slang::CompilerOptionEntry{};
        host_macro.name               = slang::CompilerOptionName::MacroDefine;
        host_macro.value.kind         = slang::CompilerOptionValueKind::String;
        host_macro.value.stringValue0 = "LYRA_TARGET_HOST";
        host_macro.value.stringValue1 = "1";
        options.push_back(host_macro);

        auto opt            = slang::CompilerOptionEntry{};
        opt.name            = slang::CompilerOptionName::Optimization;
        opt.value.kind      = slang::CompilerOptionValueKind::Int;
        opt.value.intValue0 = SLANG_OPTIMIZATION_LEVEL_HIGH;
        options.push_back(opt);

        auto dbg            = slang::CompilerOptionEntry{};
        dbg.name            = slang::CompilerOptionName::DebugInformation;
        dbg.value.kind      = slang::CompilerOptionValueKind::Int;
        dbg.value.intValue0 = SLANG_DEBUG_INFO_LEVEL_NONE;
        options.push_back(dbg);
    }

    auto target_desc                        = slang::TargetDesc{};
    target_desc.format                      = select_target(descriptor);
    target_desc.profile                     = select_profile(descriptor);
    target_desc.forceGLSLScalarBufferLayout = (target == CompileTarget::SPIRV);

    Vector<CString> search_paths;
    Vector<String>  all_os_search_dirs;
    for (auto& inc : descriptor.includes) {
        if (inc && inc[0] != '\0') {
            search_paths.push_back(inc);
            search_path_strings.push_back(inc);
            all_os_search_dirs.push_back(inc);
        }
    }

    search_paths.push_back(".");
    all_os_search_dirs.push_back(".");

    file_system = ComPtr<ISlangFileSystemExt>(new SlangVFSFileSystem(fs_loader, all_os_search_dirs, target));

    auto session_desc                     = slang::SessionDesc{};
    session_desc.targets                  = &target_desc;
    session_desc.targetCount              = 1;
    session_desc.fileSystem               = file_system.get();
    session_desc.compilerOptionEntryCount = static_cast<uint>(options.size());
    session_desc.compilerOptionEntries    = options.data();
    session_desc.searchPaths              = search_paths.data();
    session_desc.searchPathCount          = static_cast<SlangInt>(search_paths.size());

    if (SLANG_FAILED(get_global_session()->createSession(session_desc, session.writeRef()))) {
        get_logger()->error("Failed to create Slang session!");
    }

    // some common stuff that might be used in other shaders
    init_builtin_module();
}

SlangProfileID CompilerWrapper::select_profile(const CompilerDescriptor& descriptor) const
{
    switch (descriptor.target) {
        case CompileTarget::MSL:
            // metallib_2_4 is the minimal version supporting ray tracing on Metal
            return get_global_session()->findProfile("metallib_2_4");
        case CompileTarget::HOST:
            return SLANG_PROFILE_UNKNOWN;
        case CompileTarget::DXIL:
        case CompileTarget::SPIRV:
        default:
            // sm_6_6 is the minimal version supporting ray tracing
            return get_global_session()->findProfile("sm_6_6");
    }
}

SlangCompileTarget CompilerWrapper::select_target(const CompilerDescriptor& descriptor) const
{
    switch (descriptor.target) {
        case CompileTarget::MSL:
            return SLANG_METAL_LIB;
        case CompileTarget::DXIL:
            return SLANG_DXIL;
        case CompileTarget::HOST:
            return SLANG_SHADER_SHARED_LIBRARY;
        case CompileTarget::SPIRV:
        default:
            return SLANG_SPIRV;
    }
}

void CompilerWrapper::init_builtin_module()
{
    String module_source = SLANG_BUILTIN_MODULE_SOURCE;
    if (target == CompileTarget::HOST) {
        module_source += SLANG_HOST_INTRINSICS_SOURCE;
    }

    // create shader module
    ComPtr<slang::IBlob> diagnostics;
    builtin = session->loadModuleFromSourceString(
        "lyra",                  // module name
        "lyra.slang",            // module path
        module_source.c_str(),   // shader source code
        diagnostics.writeRef()); // optional diagnostic container
    diagnose_if_needed(diagnostics, builtin != nullptr ? SLANG_OK : SLANG_FAIL);
}

CString CompilerWrapper::cache_tag()
{
    static constexpr uint kPreprocessVersion = 1u;
    static String         tag                = []() {
        Hash128 hasher;
        hasher.mix_u32(kPreprocessVersion);
        hasher.mix_u32(HOST_SHADER_VERSION);
        hasher.mix_u32(static_cast<uint>(sizeof(void*)));
#if defined(_WIN32)
        hasher.mix_str("windows");
#elif defined(__APPLE__)
        hasher.mix_str("macos");
#elif defined(__linux__)
        hasher.mix_str("linux");
#else
        hasher.mix_str("unknown");
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
        hasher.mix_str("arm64");
#elif defined(__x86_64__) || defined(_M_X64)
        hasher.mix_str("x64");
#else
        hasher.mix_str("other");
#endif
        if (auto global = get_global_session()) {
            if (CString build_tag = global->getBuildTagString()) {
                hasher.mix_str(build_tag);
            }
        }
        hasher.mix_str(SLANG_BUILTIN_MODULE_SOURCE);
        hasher.mix_str(SLANG_HOST_INTRINSICS_SOURCE);
        hasher.mix_str(SLANG_HOST_CPP_PRELUDE);
        return String("Slang-") + hasher.hex();
    }();
    return tag.c_str();
}

bool CompilerWrapper::compile(const CompileDescriptor& desc, CompileResultInternal& result)
{
    // compile result shares the session
    result.session     = session;
    result.target      = target;
    result.module_name = desc.module ? desc.module : (desc.path ? desc.path : "");

    String def_str;
    if (!desc.defines.empty()) {
        for (const auto& def : desc.defines) {
            def_str += def.key;
            def_str += "=";
            def_str += def.value;
            def_str += ";";
        }
    }

    auto check_cache = [&](const String& key) -> bool {
        if (key.empty()) return false;
        auto it = module_cache.find(key + "#" + def_str);
        if (it != module_cache.end() && it->second.module != nullptr) {
            result.module            = it->second.module;
            result.source_text       = it->second.source_text;
            result.host_flags        = it->second.host_flags;
            result.host_entry_stages = it->second.host_entry_stages;
            return true;
        }
        return false;
    };

    // Different shader directories can contain modules with the same name.
    if (desc.path && desc.path[0]) {
        if (check_cache(String("path:") + desc.path)) return true;
    } else if (desc.module) {
        if (check_cache(desc.module)) return true;
    }

    String source_text;
    if (desc.source && std::strlen(desc.source) > 0) {
        source_text = desc.source;
    } else if (desc.path && std::strlen(desc.path) > 0) {
        if (fs_loader && VFSPath::has_protocol(desc.path)) {
            auto data = fs_loader->read<char>(desc.path);
            if (data && !data->empty()) {
                source_text = String(data->data(), data->size());
            }
        } else {
            fs::path p(desc.path);
            if (fs::exists(p)) {
                std::ifstream file(p, std::ios::binary);
                if (file.is_open()) {
                    std::stringstream buffer;
                    buffer << file.rdbuf();
                    source_text = buffer.str();
                }
            } else {
                for (const auto& sp : search_path_strings) {
                    if (fs_loader && VFSPath::has_protocol(sp)) {
                        String vpath = sp;
                        if (!vpath.empty() && vpath.back() != '/' && vpath.back() != '\\') {
                            vpath += '/';
                        }
                        vpath += desc.path;
                        if (fs_loader->exists(vpath.c_str())) {
                            auto data = fs_loader->read<char>(vpath.c_str());
                            if (data && !data->empty()) {
                                source_text = String(data->data(), data->size());
                                break;
                            }
                        }
                    } else if (!VFSPath::has_protocol(sp)) {
                        auto candidate = fs::path(sp) / p;
                        if (fs::exists(candidate)) {
                            std::ifstream file(candidate, std::ios::binary);
                            if (file.is_open()) {
                                std::stringstream buffer;
                                buffer << file.rdbuf();
                                source_text = buffer.str();
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    if (!desc.defines.empty()) {
        String defines_prefix;
        for (const auto& def : desc.defines) {
            defines_prefix += "#define " + def.key + " " + def.value + "\n";
        }
        source_text = defines_prefix + source_text;
    }

    // create shader module
    ComPtr<slang::IBlob> diagnostics;
    result.host_flags = 0;
    result.host_entry_stages.clear();
    if (!source_text.empty()) {
        result.source_text      = source_text;
        String processed_source = preprocess_lyra_shader_source(source_text, target);
        if (target == CompileTarget::HOST) {
            extract_host_entry_stages(source_text, result.host_entry_stages);
            if (processed_source.find("__lyra_group_barrier(") != String::npos) {
                result.host_flags |= HOST_SHADER_FLAG_HAS_BARRIER;
            }
            if (processed_source.find("struct __LyraLDS") != String::npos) {
                result.host_flags |= HOST_SHADER_FLAG_HAS_LDS;
            }
        }
        result.module = session->loadModuleFromSourceString(
            desc.module,                         // module name
            desc.path ? desc.path : desc.module, // module path
            processed_source.c_str(),            // shader source code
            diagnostics.writeRef());             // optional diagnostic container
    } else {
        result.module = session->loadModule(
            desc.module,
            diagnostics.writeRef());
    }
    diagnose_if_needed(diagnostics, result.module != nullptr ? SLANG_OK : SLANG_FAIL);

    if (result.module != nullptr) {
        CachedModule cached{result.module, result.source_text, result.host_flags, result.host_entry_stages};
        if (desc.path && desc.path[0]) {
            module_cache[String("path:") + desc.path + "#" + def_str] = cached;
        }
        if (desc.module) {
            module_cache[String(desc.module) + "#" + def_str] = cached;
        }
        if (const char* name = result.module->getName()) {
            module_cache[String(name) + "#" + def_str] = cached;
        }
    }

    return result.module != nullptr;
}

bool CompilerWrapper::reflect(ShaderEntryPoints entries, ReflectResultInternal& result)
{
    // make sure single module is added exactly once
    HashSet<slang::IComponentType*> modules;
    for (auto& entry : entries) {
        if (!entry.module.valid()) {
            get_logger()->error("Invalid shader module handle passed to reflect!");
            return false;
        }
        auto module = reinterpret_cast<CompileResultInternal*>(entry.module.pointer);
        if (!module || !module->module) {
            get_logger()->error("Invalid internal module pointer passed to reflect!");
            return false;
        }
        modules.insert(module->module);
    }

    // find all required shader entry points
    Vector<slang::IComponentType*>     component_types(modules.begin(), modules.end());
    Vector<ComPtr<slang::IEntryPoint>> entry_points;
    for (auto& entry : entries) {
        auto module = reinterpret_cast<CompileResultInternal*>(entry.module.pointer);
        auto entryp = module->get_entry_point(entry.entry);
        if (!entryp) {
            return false;
        }
        entry_points.push_back(entryp);
        component_types.push_back(entryp);
    }

    // create a composed program for reflection
    ComPtr<slang::IComponentType> composed_program;
    {
        ComPtr<slang::IBlob> diagnostics;
        SlangResult          res = session->createCompositeComponentType(
            component_types.data(),
            component_types.size(),
            composed_program.writeRef(),
            diagnostics.writeRef());
        diagnose_if_needed(diagnostics, res);
        SLANG_RETURN_FALSE_ON_FAIL(res);
    }

    // link the program
    ComPtr<slang::IComponentType> linked_program;
    {
        ComPtr<slang::IBlob> diagnostics;
        auto                 res = composed_program->link(
            linked_program.writeRef(),
            diagnostics.writeRef());
        diagnose_if_needed(diagnostics, res);
        SLANG_RETURN_FALSE_ON_FAIL(res);
    }

    // associate stages with ICompileRequests*
    struct ReflectedLinkedEntry
    {
        CompileResultInternal* module;
        CString                entry;
        uint                   index;
    };
    Vector<ReflectedLinkedEntry> reflected_entries;
    reflected_entries.reserve(entries.size());

    auto layout = linked_program->getLayout();
    for (auto& entry : entries) {
        auto refl = layout->findEntryPointByName(entry.entry);
        if (!refl) {
            String wrapper = String(entry.entry) + "_Callable";
            refl           = layout->findEntryPointByName(wrapper.c_str());
        }
        if (!refl) {
            get_logger()->error("Failed to find entry point for reflection: {}", entry.entry);
            return false;
        }

        uint index = get_shader_entry_point_index(layout, refl);
        auto stage = to_stage(refl->getStage());
        if (target == CompileTarget::HOST && stage == GPUShaderStage::COMPUTE) {
            auto mod_ptr = reinterpret_cast<CompileResultInternal*>(entry.module.pointer);
            if (mod_ptr) {
                if (auto st_it = mod_ptr->host_entry_stages.find(entry.entry); st_it != mod_ptr->host_entry_stages.end()) {
                    stage = st_it->second;
                }
            }
        }

        slang::IMetadata*    metadata;
        ComPtr<slang::IBlob> diagnostics;

        auto res = linked_program->getEntryPointMetadata(index, 0, &metadata, diagnostics.writeRef());
        diagnose_if_needed(diagnostics, res);
        SLANG_RETURN_FALSE_ON_FAIL(res);

        result.metadata.push_back(EntryMetadata{stage, metadata});
        reflected_entries.push_back(ReflectedLinkedEntry{
            reinterpret_cast<CompileResultInternal*>(entry.module.pointer),
            entry.entry,
            index,
        });
    }

    result.target = target;
    result.init(layout);
    if (!result.has_error) {
        for (const auto& reflected : reflected_entries) {
            reflected.module->linked_programs[reflected.entry] = CompileResultInternal::LinkedEntry{
                linked_program,
                reflected.index,
            };
        }
    }
    return !result.has_error;
}
#pragma endregion CompilerWrapper

#pragma region CompileResultInternal
ComPtr<slang::IEntryPoint> CompileResultInternal::get_entry_point(CString entry) const
{
    // query entry point
    ComPtr<slang::IEntryPoint> entry_point;
    module->findEntryPointByName(entry, entry_point.writeRef());

    if (!entry_point) {
        String wrapper = String(entry) + "_Callable";
        module->findEntryPointByName(wrapper.c_str(), entry_point.writeRef());
    }

    if (!entry_point) {
        get_logger()->error("Failed to get entry point: {}", entry);
        return nullptr;
    }
    return entry_point;
}

ComPtr<slang::IComponentType> CompileResultInternal::get_linked_program(CString entry) const
{
    auto composed_program = get_composed_program(entry);
    if (composed_program == nullptr)
        return nullptr;

    // link
    ComPtr<slang::IComponentType> linked_program;
    ComPtr<slang::IBlob>          diagnostics;

    SlangResult result = composed_program->link(
        linked_program.writeRef(),
        diagnostics.writeRef());
    diagnose_if_needed(diagnostics, result);

    if (SLANG_FAILED(result)) {
        get_logger()->error("Failed to link program: {}", entry);
        return nullptr;
    }
    return linked_program;
}

ComPtr<slang::IComponentType> CompileResultInternal::get_composed_program(CString entry) const
{
    auto entry_point = get_entry_point(entry);
    if (entry_point == nullptr)
        return nullptr;

    // compose modules + entry points
    std::array<slang::IComponentType*, 2> component_types = {module, entry_point};
    ComPtr<slang::IComponentType>         composed_program;
    ComPtr<slang::IBlob>                  diagnostics;

    SlangResult result = session->createCompositeComponentType(
        component_types.data(),
        component_types.size(),
        composed_program.writeRef(),
        diagnostics.writeRef());
    diagnose_if_needed(diagnostics, result);

    if (SLANG_FAILED(result)) {
        get_logger()->error("Failed to compose program: {}", entry);
        return nullptr;
    }
    return composed_program;
}

static bool append_host_shader_metadata(
    slang::IComponentType*                 linked_program,
    uint                                   entry_point_index,
    CString                                entry,
    const String&                          module_name,
    const String&                          source_text,
    ushort                                 host_flags,
    const HashMap<String, GPUShaderStage>& host_entry_stages,
    Vector<uint8_t>&                       cached)
{
    const usize code_size = cached.size();
    if (code_size == 0) {
        return false;
    }

    auto    layout      = linked_program ? linked_program->getLayout() : nullptr;
    auto    ep_refl     = layout ? layout->getEntryPointByIndex(entry_point_index) : nullptr;
    CString symbol_name = (ep_refl && ep_refl->getName() && ep_refl->getName()[0] != '\0') ? ep_refl->getName() : entry;

    // Validate host vertex shader output size against ShadedVertexOutput (float4 position + HOST_SHADER_MAX_VARYING_FLOATS)
    if (ep_refl) {
        auto st_it = host_entry_stages.find(entry ? entry : "");
        if (st_it != host_entry_stages.end() && st_it->second == GPUShaderStage::VERTEX) {
            constexpr usize kMaxVsOutputBytes = sizeof(float) * (4u + HOST_SHADER_MAX_VARYING_FLOATS);
            for (uint p = 0; p < ep_refl->getParameterCount(); ++p) {
                auto param = ep_refl->getParameterByIndex(p);
                if (!param || !param->getName() || std::strcmp(param->getName(), "out_v") != 0) continue;
                auto tl = param->getTypeLayout();
                if (tl && tl->getKind() == slang::TypeReflection::Kind::Pointer) {
                    auto elem = tl->getElementTypeLayout();
                    if (elem) {
                        usize out_size = elem->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
                        if (out_size > kMaxVsOutputBytes) {
                            get_logger()->error(
                                "Host vertex shader '{}' output struct size ({} bytes) exceeds ShadedVertexOutput limit ({} bytes)",
                                entry, out_size, kMaxVsOutputBytes);
                            return false;
                        }
                    }
                }
            }
        }
    }

    // Validate host groupshared __LyraLDS size against HOST_SHADER_MAX_LDS_BYTES
    if ((host_flags & HOST_SHADER_FLAG_HAS_LDS) != 0 && layout) {
        if (auto lds_type = layout->findTypeByName("__LyraLDS")) {
            if (auto lds_layout = layout->getTypeLayout(lds_type)) {
                usize lds_size = lds_layout->getSize(SLANG_PARAMETER_CATEGORY_UNIFORM);
                if (lds_size > HOST_SHADER_MAX_LDS_BYTES) {
                    get_logger()->error(
                        "Host compute shader '{}' groupshared LDS size ({} bytes) exceeds limit ({} bytes)",
                        entry, lds_size, HOST_SHADER_MAX_LDS_BYTES);
                    return false;
                }
            }
        }
    }

    Hash128 lib_hash;
    lib_hash.mix_bytes(cached.data(), code_size);

    HostShaderMetadata meta{};
    meta.param_count  = 0;
    meta.depth_offset = find_depth_output_offset(layout, entry, source_text);
    meta.flags        = host_flags;
    if (ep_refl && ep_refl->getStage() == SLANG_STAGE_COMPUTE) {
        SlangUInt tg[3] = {1, 1, 1};
        ep_refl->getComputeThreadGroupSize(3, tg);
        meta.threadgroup_size[0] = tg[0] > 0 ? static_cast<uint>(tg[0]) : 1u;
        meta.threadgroup_size[1] = tg[1] > 0 ? static_cast<uint>(tg[1]) : 1u;
        meta.threadgroup_size[2] = tg[2] > 0 ? static_cast<uint>(tg[2]) : 1u;
    }
    meta.lib_hash_hi = lib_hash.h1;
    meta.lib_hash_lo = lib_hash.h2;
    meta.code_size   = static_cast<uint>(code_size);
    meta.version     = HOST_SHADER_VERSION;
    meta.magic       = HOST_SHADER_MAGIC;
    std::memset(meta.params, 0, sizeof(meta.params));
    std::memset(meta.name, 0, sizeof(meta.name));
    std::memset(meta.symbol, 0, sizeof(meta.symbol));
    std::strncpy(meta.name, module_name.c_str(), sizeof(meta.name) - 1);
    std::strncpy(meta.symbol, symbol_name, sizeof(meta.symbol) - 1);

    if (!extract_host_param_bindings(layout, meta.params, meta.param_count)) {
        return false;
    }

    cached.resize(code_size + sizeof(HostShaderMetadata));
    std::memcpy(cached.data() + code_size, &meta, sizeof(HostShaderMetadata));
    return true;
}

static bool append_target_shader_metadata(
    CompileTarget                          target,
    slang::IComponentType*                 linked_program,
    uint                                   entry_point_index,
    CString                                entry,
    const String&                          module_name,
    const String&                          source_text,
    ushort                                 host_flags,
    const HashMap<String, GPUShaderStage>& host_entry_stages,
    Vector<uint8_t>&                       cached)
{
    switch (target) {
        case CompileTarget::MSL:
            append_metal_shader_metadata(linked_program, entry_point_index, cached);
            return true;
        case CompileTarget::HOST:
            return append_host_shader_metadata(linked_program, entry_point_index, entry, module_name, source_text, host_flags, host_entry_stages, cached);
        case CompileTarget::SPIRV:
        case CompileTarget::DXIL:
        case CompileTarget::AUTO:
            return true;
    }
    return true;
}

bool CompileResultInternal::get_shader_blob(CString entry, ShaderBlob& blob)
{
    if (!entry) {
        return false;
    }

    if (auto it = compiled_blobs.find(entry); it != compiled_blobs.end() && !it->second.empty()) {
        blob.size = static_cast<uint>(it->second.size());
        blob.data = it->second.data();
        return true;
    }

    ComPtr<slang::IComponentType> linked_program;

    uint entry_point_index = 0;
    bool reused_linked     = false;

    if (auto it = linked_programs.find(entry); it != linked_programs.end() && it->second.program != nullptr) {
        linked_program    = it->second.program;
        entry_point_index = it->second.entry_point_index;
        reused_linked     = true;
    } else {
        linked_program = get_linked_program(entry);
    }

    if (linked_program == nullptr)
        return false;

    // kernel binary
    ComPtr<slang::IBlob> code_blob;
    ComPtr<slang::IBlob> diagnostics;

    SlangResult result = linked_program->getEntryPointCode(
        static_cast<SlangInt>(entry_point_index),
        0,
        code_blob.writeRef(),
        diagnostics.writeRef());
    diagnose_if_needed(diagnostics, result);
    if (SLANG_FAILED(result) || !code_blob || code_blob->getBufferSize() == 0) {
        get_logger()->error("getEntryPointCode for '{}' returned result: 0x{:08x}", entry, (uint)result);
        return false;
    }

    // copy into engine-owned storage so callers get a stable non-owning view;
    // memory is freed when this CompileResultInternal is destroyed (delete_module).
    auto& cached = compiled_blobs[entry];
    cached.resize(code_blob->getBufferSize());
    std::memcpy(cached.data(), code_blob->getBufferPointer(), cached.size());

    if (!append_target_shader_metadata(target, linked_program.get(), entry_point_index, entry, module_name, source_text, host_flags, host_entry_stages, cached)) {
        compiled_blobs.erase(entry);
        return false;
    }

    if (reused_linked) {
        linked_programs.erase(entry);
    }

    blob.size = static_cast<uint>(cached.size());
    blob.data = cached.data();
    return true;
}
#pragma endregion CompileResultInternal
