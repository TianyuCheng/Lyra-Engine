#include <regex>
#include <Lyra/Graphics.hpp>

#include "SlangPreprocessor.h"

using namespace lyra;

template <typename Callback>
static String regex_replace_callback(const String& input, const std::regex& re, Callback&& callback)
{
    String result;
    auto   words_begin = std::sregex_iterator(input.begin(), input.end(), re);
    auto   words_end   = std::sregex_iterator();

    usize last_pos = 0;
    for (auto it = words_begin; it != words_end; ++it) {
        const std::smatch& match = *it;
        result.append(input, last_pos, match.position() - last_pos);
        result.append(callback(match));
        last_pos = match.position() + match.length();
    }
    result.append(input, last_pos, input.length() - last_pos);
    return result;
}

char SlangPreprocessor::get_reg_type(const String& d)
{
    if (d.find("Sampler") != String::npos) return 's';
    if (d.find("RW") != String::npos) return 'u';
    if (d.find("ConstantBuffer") != String::npos || d.find("cbuffer") != String::npos) return 'b';
    return 't';
}

String SlangPreprocessor::process_host_target(const String& input, String& wrappers)
{
    String result = input;

    static const std::regex entry_re(R"re(\[shader\("(vertex|fragment)"\)\]\s*(?:public\s+)?([A-Za-z0-9_]+)\s+([A-Za-z0-9_]+)\s*\(([^)]*)\))re");
    static const std::regex param_type_re(R"(\s*(?:uniform\s+)?([A-Za-z0-9_]+))");

    auto words_begin = std::sregex_iterator(result.begin(), result.end(), entry_re);
    auto words_end   = std::sregex_iterator();

    bool has_fragment_stage = false;
    for (auto it = words_begin; it != words_end; ++it) {
        const std::smatch& m = *it;

        String stage     = m[1].str();
        String ret_type  = m[2].str();
        String func_name = m[3].str();
        String params    = m[4].str();

        if (stage == "fragment") {
            has_fragment_stage = true;
        }

        // parse input parameter type
        String in_type = "";

        std::smatch pm;
        if (std::regex_search(params, pm, param_type_re)) {
            in_type = pm[1].str();
        }

        bool is_void_ret = (ret_type == "void");
        bool is_void_in  = (in_type.empty() || in_type == "void");

        wrappers += "\n[shader(\"compute\")]\n[numthreads(1,1,1)]\nvoid " + func_name + "_Callable(";
        if (!is_void_in) {
            wrappers += "uniform " + in_type + "* in_v";
        }
        if (!is_void_ret) {
            if (!is_void_in) wrappers += ", ";
            wrappers += "uniform " + ret_type + "* out_v";
        }
        if (stage == "fragment") {
            if (!is_void_in || !is_void_ret) wrappers += ", ";
            wrappers += "uniform uint* is_discarded";
        }
        wrappers += ") {\n";
        if (stage == "fragment") {
            wrappers += "    uint __disc = 0;\n";
            if (!is_void_ret) {
                wrappers += "    *out_v = " + func_name + "(" + (is_void_in ? "" : "*in_v, ") + "__disc);\n";
            } else {
                wrappers += "    " + func_name + "(" + (is_void_in ? "" : "*in_v, ") + "__disc);\n";
            }
            wrappers += "    if (is_discarded) *is_discarded = __disc;\n";
        } else {
            if (!is_void_ret) {
                wrappers += "    *out_v = " + func_name + "(" + (is_void_in ? "" : "*in_v") + ");\n";
            } else {
                wrappers += "    " + func_name + "(" + (is_void_in ? "" : "*in_v") + ");\n";
            }
        }
        wrappers += "}\n";
    }

    if (has_fragment_stage) {
        // rewrite fragment entry signatures to accept out uint __lyra_discard_flag on the stack
        static const std::regex frag_entry_sig_re(R"re((\[shader\("fragment"\)\]\s*(?:public\s+)?[A-Za-z0-9_]+\s+[A-Za-z0-9_]+\s*\()([^)]*)(\)))re");
        result = regex_replace_callback(result, frag_entry_sig_re, [](const std::smatch& sm) -> String {
            String prefix    = sm[1].str();
            String params    = sm[2].str();
            String p_trimmed = params;
            p_trimmed.erase(0, p_trimmed.find_first_not_of(" \t\n\r"));
            p_trimmed.erase(p_trimmed.find_last_not_of(" \t\n\r") + 1);
            if (p_trimmed.empty() || p_trimmed == "void") {
                return prefix + "out uint __lyra_discard_flag" + sm[3].str();
            } else {
                return prefix + params + ", out uint __lyra_discard_flag" + sm[3].str();
            }
        });

        // initialize __lyra_discard_flag = 0 at start of fragment function body
        static const std::regex frag_body_start_re(R"re((\[shader\("fragment"\)\]\s*(?:public\s+)?[A-Za-z0-9_]+\s+[A-Za-z0-9_]+\s*\([^)]*\)[^{]*\{))re");
        result = regex_replace_callback(result, frag_body_start_re, [](const std::smatch& sm) -> String {
            return sm[1].str() + "\n    __lyra_discard_flag = 0;";
        });

        // replace discard; with setting discard flag and early return
        result = std::regex_replace(result, std::regex(R"(\bdiscard\s*;)"), "{ __lyra_discard_flag = 1; return {}; }");
    }

    // strip [shader("vertex")] and [shader("fragment")]
    result = std::regex_replace(result, std::regex(R"(\[shader\("vertex"\)\])"), "");
    result = std::regex_replace(result, std::regex(R"(\[shader\("fragment"\)\])"), "");

    // strip : SV_Target or : SV_TARGET
    result = std::regex_replace(result, std::regex(R"(:\s*SV_[Tt][Aa][Rr][Gg][Ee][Tt]\d?)"), "");

    // strip : SV_VertexID
    result = std::regex_replace(result, std::regex(R"(:\s*SV_[Vv][Ee][Rr][Tt][Ee][Xx][Ii][Dd])"), "");

    return result;
}

String SlangPreprocessor::process_attributes(const String& input, CompileTarget target)
{
    String result = input;

    // 1. immediates: [[lyra::immediates]] or [lyra::immediates]
    static const std::regex imm_regex(R"((\[\[?\s*(?:lyra::)?immediates\s*\]?\])\s*([^;]+);)");
    result = regex_replace_callback(result, imm_regex, [&](const std::smatch& m) -> String {
        String attr = m[1].str();
        String decl = m[2].str();

        if (target == CompileTarget::SPIRV) {
            String prefix = "";
            if (decl.find("vk::push_constant") == String::npos && attr.find("vk::push_constant") == String::npos) {
                prefix = "[[vk::push_constant]] ";
            }
            String suffix = "";
            if (decl.find("register") == String::npos && decl.find("IMMEDIATES") == String::npos) {
                suffix = " : register(b0, space" + std::to_string(D3D12_ImmediateRegisterSpace) + ")";
            }
            return prefix + attr + " " + decl + suffix + ";";
        } else if (target == CompileTarget::DXIL) {
            if (decl.find("register") == String::npos && decl.find("IMMEDIATES") == String::npos) {
                return attr + " " + decl + " : register(b0, space" + std::to_string(D3D12_ImmediateRegisterSpace) + ");";
            }
        } else if (target == CompileTarget::MSL) {
            if (decl.find("register") == String::npos && decl.find("IMMEDIATES") == String::npos) {
                const String idx = std::to_string(METAL_ImmediateBufferIndex);
                return "[[vk::binding(" + idx + ", " + idx + ")]] " + attr + " " + decl + " : register(b" + idx + ", space" + idx + ");";
            }
        } else if (target == CompileTarget::HOST) {
            return "[[lyra::immediates]] " + decl + ";";
        }
        return m[0].str();
    });

    // 2. two-argument binding: [[lyra::binding(binding, set)]]
    static const std::regex binding_set_regex(R"((\[\[?\s*(?:lyra::)?binding\s*\(\s*(\d+)\s*,\s*(\d+)\s*\)\s*\]?\])\s*([^;]+);)");
    result = regex_replace_callback(result, binding_set_regex, [&](const std::smatch& m) -> String {
        String attr = m[1].str();
        String b    = m[2].str();
        String s    = m[3].str();
        String decl = m[4].str();

        char reg            = get_reg_type(decl);
        bool is_param_block = (decl.find("ParameterBlock") != String::npos);
        if (target == CompileTarget::SPIRV) {
            if (decl.find("vk::binding") == String::npos) {
                return "[[vk::binding(" + b + ", " + s + ")]] [[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
            }
        } else if (target == CompileTarget::DXIL) {
            if (decl.find("register") == String::npos) {
                if (is_param_block) {
                    return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + " : register(space" + s + ");";
                }
                return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + " : register(" + reg + b + ", space" + s + ");";
            }
        } else if (target == CompileTarget::MSL) {
            return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
        } else if (target == CompileTarget::HOST) {
            return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
        }
        return m[0].str();
    });

    // 2.1 combined group and binding: [[lyra::group(set)]] [[lyra::binding(binding)]]
    static const std::regex group_binding_regex(R"((\[\[?\s*(?:lyra::)?(?:group|set)\s*\(\s*(\d+)\s*\)\s*\]?\])\s*(\[\[?\s*(?:lyra::)?binding\s*\(\s*(\d+)\s*\)\s*\]?\])\s*([^;]+);)");
    result = regex_replace_callback(result, group_binding_regex, [&](const std::smatch& m) -> String {
        String s    = m[2].str();
        String b    = m[4].str();
        String decl = m[5].str();

        char reg            = get_reg_type(decl);
        bool is_param_block = (decl.find("ParameterBlock") != String::npos);
        if (target == CompileTarget::SPIRV) {
            if (decl.find("vk::binding") == String::npos) {
                return "[[vk::binding(" + b + ", " + s + ")]] [[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
            }
        } else if (target == CompileTarget::DXIL) {
            if (decl.find("register") == String::npos) {
                if (is_param_block) {
                    return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + " : register(space" + s + ");";
                }
                return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + " : register(" + reg + b + ", space" + s + ");";
            }
        } else if (target == CompileTarget::MSL) {
            return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
        } else if (target == CompileTarget::HOST) {
            return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
        }
        return m[0].str();
    });

    // 2.2 combined binding and group: [[lyra::binding(binding)]] [[lyra::group(set)]]
    static const std::regex binding_group_regex(R"((\[\[?\s*(?:lyra::)?binding\s*\(\s*(\d+)\s*\)\s*\]?\])\s*(\[\[?\s*(?:lyra::)?(?:group|set)\s*\(\s*(\d+)\s*\)\s*\]?\])\s*([^;]+);)");
    result = regex_replace_callback(result, binding_group_regex, [&](const std::smatch& m) -> String {
        String b    = m[2].str();
        String s    = m[4].str();
        String decl = m[5].str();

        char reg            = get_reg_type(decl);
        bool is_param_block = (decl.find("ParameterBlock") != String::npos);
        if (target == CompileTarget::SPIRV) {
            if (decl.find("vk::binding") == String::npos) {
                return "[[vk::binding(" + b + ", " + s + ")]] [[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
            }
        } else if (target == CompileTarget::DXIL) {
            if (decl.find("register") == String::npos) {
                if (is_param_block) {
                    return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + " : register(space" + s + ");";
                }
                return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + " : register(" + reg + b + ", space" + s + ");";
            }
        } else if (target == CompileTarget::MSL) {
            return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
        } else if (target == CompileTarget::HOST) {
            return "[[lyra::group(" + s + ")]] [[lyra::binding(" + b + ")]] " + decl + ";";
        }
        return m[0].str();
    });

    // 3. group / set: [[lyra::group(N)]] or [[lyra::set(N)]]
    static const std::regex group_regex(R"((\[\[?\s*(?:lyra::)?(?:group|set)\s*\(\s*(\d+)\s*\)\s*\]?\])\s*([^;]+);)");
    result = regex_replace_callback(result, group_regex, [&](const std::smatch& m) -> String {
        String attr = m[1].str();
        String num  = m[2].str();
        String decl = m[3].str();

        char reg            = get_reg_type(decl);
        bool is_param_block = (decl.find("ParameterBlock") != String::npos);

        if (target == CompileTarget::SPIRV) {
            if (decl.find("vk::binding") == String::npos) {
                return "[[vk::binding(0, " + num + ")]] " + attr + " " + decl + ";";
            }
        } else if (target == CompileTarget::DXIL) {
            if (decl.find("register") == String::npos) {
                if (is_param_block) {
                    return attr + " " + decl + " : register(space" + num + ");";
                }
                return attr + " " + decl + " : register(" + reg + "0, space" + num + ");";
            }
        } else if (target == CompileTarget::MSL) {
            if (decl.find("register") == String::npos) {
                if (is_param_block) {
                    return attr + " " + decl + " : register(space" + num + ");";
                }
                return attr + " " + decl + ";";
            }
        } else if (target == CompileTarget::HOST) {
            return attr + " " + decl + ";";
        }
        return m[0].str();
    });

    // 4. single-argument binding: [[lyra::binding(N)]]
    static const std::regex binding_regex(R"((\[\[?\s*(?:lyra::)?binding\s*\(\s*(\d+)\s*\)\s*\]?\])\s*([^;]+);)");
    result = regex_replace_callback(result, binding_regex, [&](const std::smatch& m) -> String {
        String attr = m[1].str();
        String num  = m[2].str();
        String decl = m[3].str();

        char reg = get_reg_type(decl);
        if (target == CompileTarget::SPIRV) {
            if (decl.find("vk::binding") == String::npos) {
                return "[[vk::binding(" + num + ")]] " + attr + " " + decl + ";";
            }
        } else if (target == CompileTarget::DXIL) {
            if (decl.find("register") == String::npos) {
                return attr + " " + decl + " : register(" + reg + num + ");";
            }
        } else if (target == CompileTarget::MSL) {
            return attr + " " + decl + ";";
        } else if (target == CompileTarget::HOST) {
            return attr + " " + decl + ";";
        }
        return m[0].str();
    });

    return result;
}

static String lower_host_sample_grad(const String& src)
{
    static constexpr StringView needle = ".SampleGrad(";
    String                      out;
    out.reserve(src.size());

    usize pos = 0;
    while (pos < src.size()) {
        usize hit = src.find(needle, pos);
        if (hit == String::npos) {
            out.append(src, pos, String::npos);
            break;
        }

        out.append(src, pos, hit - pos);
        usize         arg_start = hit + needle.size();
        int           depth     = 1;
        usize         i         = arg_start;
        Vector<usize> commas;
        while (i < src.size() && depth > 0) {
            char c = src[i];
            if (c == '(') {
                ++depth;
            } else if (c == ')') {
                --depth;
                if (depth == 0) break;
            } else if (c == ',' && depth == 1) {
                commas.push_back(i);
            }
            ++i;
        }

        if (depth == 0 && commas.size() >= 3) {
            out += ".SampleLevel(";
            out.append(src, arg_start, commas[1] - arg_start);
            out += ", 0.0)";
            pos = i + 1;
        } else {
            out.append(src, hit, needle.size());
            pos = arg_start;
        }
    }
    return out;
}

String SlangPreprocessor::process(const String& input, CompileTarget target)
{
    String result = input;

    if (target == CompileTarget::HOST) {
        String wrappers;
        result = process_host_target(result, wrappers);
        result += wrappers;
        result = lower_host_sample_grad(result);
        // Slang's upstream C++ target prelude omits ddx/ddy in compute-wrapped fragment shaders
        result = "#define ddx(x) ((x) - (x))\n#define ddy(x) ((x) - (x))\n" + result;
    }

    // workaround for Slang upstream bug #12165:
    // vector fwidth capability annotation is missing for Metal target
    if (target == CompileTarget::MSL) {
        result = "#define fwidth(x) (abs(ddx(x)) + abs(ddy(x)))\n" + result;
    }

    return process_attributes(result, target);
}
