#include <regex>
#include <Lyra/Graphics.hpp>

#include "SlangPreprocessor.h"

using namespace lyra;

static bool is_ident_start(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static bool is_ident_char(char c)
{
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static String trim_ws(StringView sv)
{
    usize b = 0;
    usize e = sv.size();
    while (b < e && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n'))
        ++b;
    while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n'))
        --e;
    return String(sv.substr(b, e - b));
}

static usize skip_ws_and_comments(const String& s, usize pos)
{
    const usize n = s.size();
    while (pos < n) {
        char c = s[pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos;
        } else if (c == '/' && pos + 1 < n && s[pos + 1] == '/') {
            pos += 2;
            while (pos < n && s[pos] != '\n')
                ++pos;
        } else if (c == '/' && pos + 1 < n && s[pos + 1] == '*') {
            pos += 2;
            while (pos + 1 < n && !(s[pos] == '*' && s[pos + 1] == '/'))
                ++pos;
            if (pos + 1 < n) pos += 2;
        } else {
            break;
        }
    }
    return pos;
}

static bool preceded_by_member_op(const String& s, usize tok_start)
{
    usize i = tok_start;
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '\r' || s[i - 1] == '\n'))
        --i;
    if (i == 0) return false;
    if (s[i - 1] == '.') return true;
    if (i >= 2 && s[i - 2] == '-' && s[i - 1] == '>') return true;
    return false;
}

static StringView map_host_intrinsic_call(StringView tok)
{
    if (tok == "GroupMemoryBarrierWithGroupSync" ||
        tok == "AllMemoryBarrierWithGroupSync" ||
        tok == "DeviceMemoryBarrierWithGroupSync" ||
        tok == "GroupMemoryBarrier" ||
        tok == "AllMemoryBarrier" ||
        tok == "DeviceMemoryBarrier") {
        return "__lyra_group_barrier";
    }
    if (tok == "InterlockedAdd") return "__lyra_interlocked_add";
    if (tok == "InterlockedOr") return "__lyra_interlocked_or";
    if (tok == "InterlockedAnd") return "__lyra_interlocked_and";
    if (tok == "InterlockedXor") return "__lyra_interlocked_xor";
    if (tok == "InterlockedMin") return "__lyra_interlocked_min";
    if (tok == "InterlockedMax") return "__lyra_interlocked_max";
    if (tok == "InterlockedExchange") return "__lyra_interlocked_exchange";
    if (tok == "InterlockedCompareExchange") return "__lyra_interlocked_cmpxchg";
    if (tok == "InterlockedCompareStore") return "__lyra_interlocked_cmpstore";
    return {};
}

static String lower_host_compute_features(const String& src)
{
    if (src.find("[shader(\"mesh\")]") != String::npos ||
        src.find("[shader(\"amplification\")]") != String::npos) {
        return src;
    }

    struct GroupsharedDecl
    {
        String type_str;
        String name;
        String dims_str;
        usize  start_pos = 0;
        usize  end_pos   = 0;
    };

    bool                    used_intrinsics = false;
    Vector<GroupsharedDecl> gs_decls;
    HashSet<String>         tex2d_names;

    // Pass 1: Token-safely rewrite barrier & Interlocked* calls and collect groupshared declarations
    String pass1;
    pass1.reserve(src.size() + 256);

    const usize n = src.size();
    usize       i = 0;
    while (i < n) {
        char c = src[i];
        // Line comment
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            usize start = i;
            i += 2;
            while (i < n && src[i] != '\n')
                ++i;
            pass1.append(src, start, i - start);
            continue;
        }
        // Block comment
        if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            usize start = i;
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/'))
                ++i;
            if (i + 1 < n) i += 2;
            pass1.append(src, start, i - start);
            continue;
        }
        // String literal
        if (c == '"') {
            usize start = i++;
            while (i < n && src[i] != '"') {
                if (src[i] == '\\' && i + 1 < n) ++i;
                ++i;
            }
            if (i < n) ++i;
            pass1.append(src, start, i - start);
            continue;
        }
        // Identifier
        if (is_ident_start(c)) {
            usize start = i++;
            while (i < n && is_ident_char(src[i]))
                ++i;
            StringView tok(src.data() + start, i - start);

            if (!preceded_by_member_op(src, start)) {
                // Check for groupshared declaration
                if (tok == "groupshared") {
                    usize semi = i;
                    while (semi < n && src[semi] != ';') {
                        if (src[semi] == '/' && semi + 1 < n && src[semi + 1] == '/') {
                            semi += 2;
                            while (semi < n && src[semi] != '\n')
                                ++semi;
                        } else if (src[semi] == '/' && semi + 1 < n && src[semi + 1] == '*') {
                            semi += 2;
                            while (semi + 1 < n && !(src[semi] == '*' && src[semi + 1] == '/'))
                                ++semi;
                            if (semi + 1 < n) semi += 2;
                        } else {
                            ++semi;
                        }
                    }

                    if (semi < n && src[semi] == ';') {
                        String body = trim_ws(StringView(src.data() + i, semi - i));
                        // Split trailing [dim0][dim1]... dimensions from the end
                        usize dim_pos = body.size();
                        while (dim_pos > 0) {
                            usize probe = dim_pos;
                            while (probe > 0 && (body[probe - 1] == ' ' || body[probe - 1] == '\t'))
                                --probe;
                            if (probe == 0 || body[probe - 1] != ']') break;
                            int   depth = 0;
                            usize j     = probe;
                            while (j > 0) {
                                --j;
                                if (body[j] == ']')
                                    ++depth;
                                else if (body[j] == '[') {
                                    --depth;
                                    if (depth == 0) break;
                                }
                            }
                            if (depth != 0) break;
                            dim_pos = j;
                        }

                        String before_dims = trim_ws(StringView(body.data(), dim_pos));
                        String dims_str    = trim_ws(StringView(body.data() + dim_pos, body.size() - dim_pos));

                        // Extract trailing identifier as variable name
                        usize name_end   = before_dims.size();
                        usize name_start = name_end;
                        while (name_start > 0 && is_ident_char(before_dims[name_start - 1]))
                            --name_start;

                        if (name_start < name_end && is_ident_start(before_dims[name_start])) {
                            String type_str = trim_ws(StringView(before_dims.data(), name_start));
                            String var_name = before_dims.substr(name_start, name_end - name_start);
                            if (!type_str.empty() && !var_name.empty()) {
                                GroupsharedDecl decl{};
                                decl.type_str  = std::move(type_str);
                                decl.name      = std::move(var_name);
                                decl.dims_str  = std::move(dims_str);
                                decl.start_pos = pass1.size();
                                decl.end_pos   = pass1.size();
                                gs_decls.push_back(std::move(decl));
                                used_intrinsics = true;
                                i               = semi + 1;
                                continue;
                            }
                        }
                    }
                }

                // Check for read-only Texture2D<...> declaration (Slang's C++ prelude omits Texture2D::operator[])
                if (tok == "Texture2D") {
                    usize cur = skip_ws_and_comments(src, i);
                    if (cur < n && src[cur] == '<') {
                        int depth = 1;
                        ++cur;
                        while (cur < n && depth > 0) {
                            if (src[cur] == '<')
                                ++depth;
                            else if (src[cur] == '>')
                                --depth;
                            ++cur;
                        }
                        cur = skip_ws_and_comments(src, cur);
                    }
                    if (cur < n && is_ident_start(src[cur])) {
                        usize name_start = cur++;
                        while (cur < n && is_ident_char(src[cur]))
                            ++cur;
                        usize after = skip_ws_and_comments(src, cur);
                        if (after >= n || (src[after] != '[' && src[after] != '(')) {
                            tex2d_names.emplace(src.data() + name_start, cur - name_start);
                        }
                    }
                }

                // Check for RayQuery<...> type declaration
                if (tok == "RayQuery") {
                    usize next_tok = skip_ws_and_comments(src, i);
                    if (next_tok < n && src[next_tok] == '<') {
                        pass1.append("__LyraRayQuery");
                        used_intrinsics = true;
                        continue;
                    }
                }

                // Check for barrier / Interlocked* function call
                StringView mapped = map_host_intrinsic_call(tok);
                if (!mapped.empty()) {
                    usize next_tok = skip_ws_and_comments(src, i);
                    if (next_tok < n && src[next_tok] == '(') {
                        pass1.append(mapped.data(), mapped.size());
                        used_intrinsics = true;
                        continue;
                    }
                }
            }

            pass1.append(src, start, i - start);
            continue;
        }

        pass1.push_back(c);
        ++i;
    }

    String out = std::move(pass1);

    // Pass 2: Emit struct __LyraLDS + __lyra_lds() at the position of the last groupshared decl,
    // rewrite groupshared references, and lower Texture2D[coord] -> Texture2D.Load(int3(coord, 0)).
    if (!gs_decls.empty() || !tex2d_names.empty()) {
        HashSet<String> gs_names;
        String          lds_block;
        usize           insert_pos = 0;
        if (!gs_decls.empty()) {
            lds_block = "\nstruct __LyraLDS\n{\n";
            for (const auto& d : gs_decls) {
                lds_block += "    " + d.type_str + " " + d.name + d.dims_str + ";\n";
                gs_names.insert(d.name);
            }
            lds_block += "};\n";
            lds_block += "Ptr<__LyraLDS> __lyra_lds() { return reinterpret<Ptr<__LyraLDS>>(__lyra_get_lds_raw()); }\n";
            insert_pos = gs_decls.back().end_pos;
        }

        String rewritten;
        rewritten.reserve(out.size() + lds_block.size() + 256);

        const usize m            = out.size();
        usize       p            = 0;
        bool        lds_inserted = lds_block.empty();
        while (p < m) {
            if (!lds_inserted && p >= insert_pos) {
                rewritten.append(lds_block);
                lds_inserted = true;
            }
            char c = out[p];
            if (c == '/' && p + 1 < m && out[p + 1] == '/') {
                usize start = p;
                p += 2;
                while (p < m && out[p] != '\n')
                    ++p;
                rewritten.append(out, start, p - start);
                continue;
            }
            if (c == '/' && p + 1 < m && out[p + 1] == '*') {
                usize start = p;
                p += 2;
                while (p + 1 < m && !(out[p] == '*' && out[p + 1] == '/'))
                    ++p;
                if (p + 1 < m) p += 2;
                rewritten.append(out, start, p - start);
                continue;
            }
            if (c == '"') {
                usize start = p++;
                while (p < m && out[p] != '"') {
                    if (out[p] == '\\' && p + 1 < m) ++p;
                    ++p;
                }
                if (p < m) ++p;
                rewritten.append(out, start, p - start);
                continue;
            }
            if (is_ident_start(c)) {
                usize start = p++;
                while (p < m && is_ident_char(out[p]))
                    ++p;
                String tok(out.data() + start, p - start);
                if (!preceded_by_member_op(out, start)) {
                    if (start >= insert_pos && !gs_names.empty() && gs_names.find(tok) != gs_names.end()) {
                        rewritten += "__lyra_lds().";
                        rewritten += tok;
                        continue;
                    }
                    if (!tex2d_names.empty() && tex2d_names.find(tok) != tex2d_names.end()) {
                        usize br = skip_ws_and_comments(out, p);
                        if (br < m && out[br] == '[') {
                            int   depth = 1;
                            usize cur   = br + 1;
                            while (cur < m && depth > 0) {
                                if (out[cur] == '[')
                                    ++depth;
                                else if (out[cur] == ']')
                                    --depth;
                                ++cur;
                            }
                            if (depth == 0) {
                                usize close_br = cur - 1;
                                rewritten += tok;
                                rewritten += ".Load(int3(";
                                rewritten.append(out, br + 1, close_br - (br + 1));
                                rewritten += ", 0))";
                                p = cur;
                                continue;
                            }
                        }
                    }
                }
                rewritten.append(out, start, p - start);
                continue;
            }
            rewritten.push_back(c);
            ++p;
        }
        if (!lds_inserted) {
            rewritten.append(lds_block);
        }
        out = std::move(rewritten);
    }

    if (used_intrinsics && out.find("import lyra;") == String::npos && out.find("module lyra;") == String::npos) {
        static const std::regex module_decl_re(R"(^\s*module\s+[A-Za-z0-9_.]+\s*;\s*\r?\n?)");
        std::smatch             mod_match;
        if (std::regex_search(out, mod_match, module_decl_re)) {
            usize insert_at = static_cast<usize>(mod_match.position() + mod_match.length());
            out.insert(insert_at, "\nimport lyra;\n");
        } else {
            out = "import lyra;\n" + out;
        }
    }

    return out;
}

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

static String replace_discard_statements(const String& src, StringView replacement)
{
    String out;
    out.reserve(src.size() + 64);

    const usize n = src.size();
    usize       i = 0;
    while (i < n) {
        char c = src[i];
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            usize start = i;
            i += 2;
            while (i < n && src[i] != '\n')
                ++i;
            out.append(src, start, i - start);
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            usize start = i;
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/'))
                ++i;
            if (i + 1 < n) i += 2;
            out.append(src, start, i - start);
            continue;
        }
        if (c == '"') {
            usize start = i++;
            while (i < n && src[i] != '"') {
                if (src[i] == '\\' && i + 1 < n) ++i;
                ++i;
            }
            if (i < n) ++i;
            out.append(src, start, i - start);
            continue;
        }
        if (is_ident_start(c)) {
            usize start = i++;
            while (i < n && is_ident_char(src[i]))
                ++i;
            StringView tok(src.data() + start, i - start);
            if (tok == "discard" && !preceded_by_member_op(src, start)) {
                usize semi = skip_ws_and_comments(src, i);
                if (semi < n && src[semi] == ';') {
                    out.append(replacement.data(), replacement.size());
                    i = semi + 1;
                    continue;
                }
            }
            out.append(src, start, i - start);
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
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

        // parse input parameter type(s)
        String in_type           = "";
        bool   vs_dual_sys_ids   = false;
        bool   vs_instance_first = false;

        if (stage == "vertex" && params.find(',') != String::npos) {
            usize  comma = params.find(',');
            String p0    = params.substr(0, comma);
            String p1    = params.substr(comma + 1);
            bool   p0_vi = (p0.find("SV_VertexID") != String::npos || p0.find("SV_VERTEXID") != String::npos);
            bool   p0_ii = (p0.find("SV_InstanceID") != String::npos || p0.find("SV_INSTANCEID") != String::npos);
            bool   p1_vi = (p1.find("SV_VertexID") != String::npos || p1.find("SV_VERTEXID") != String::npos);
            bool   p1_ii = (p1.find("SV_InstanceID") != String::npos || p1.find("SV_INSTANCEID") != String::npos);
            if ((p0_vi && p1_ii) || (p0_ii && p1_vi)) {
                in_type           = "uint2";
                vs_dual_sys_ids   = true;
                vs_instance_first = p0_ii;
            }
        }

        if (in_type.empty()) {
            std::smatch pm;
            if (std::regex_search(params, pm, param_type_re)) {
                in_type = pm[1].str();
            }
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
            wrappers += "    __lyra_clear_discard();\n";
            if (!is_void_ret) {
                wrappers += "    *out_v = " + func_name + "(" + (is_void_in ? "" : "*in_v, ") + "__disc);\n";
            } else {
                wrappers += "    " + func_name + "(" + (is_void_in ? "" : "*in_v, ") + "__disc);\n";
            }
            wrappers += "    if (is_discarded) *is_discarded = (__disc != 0u || __lyra_take_discard() != 0u) ? 1u : 0u;\n";
        } else {
            String call_args = is_void_in ? "" : (vs_dual_sys_ids ? (vs_instance_first ? "(*in_v).y, (*in_v).x" : "(*in_v).x, (*in_v).y") : "*in_v");
            if (!is_void_ret) {
                wrappers += "    *out_v = " + func_name + "(" + call_args + ");\n";
            } else {
                wrappers += "    " + func_name + "(" + call_args + ");\n";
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

        // replace discard; with setting discard flag and early return (token-safe, skipping comments/strings)
        result = replace_discard_statements(result, "{ __lyra_discard_flag = 1; return {}; }");
    } else if (result.find("discard") != String::npos &&
               result.find("[shader(\"mesh\")]") == String::npos &&
               result.find("[shader(\"amplification\")]") == String::npos) {
        // imported helper modules may call discard; inside functions invoked by fragment shaders
        result = replace_discard_statements(result, "{ __lyra_mark_discard(); return {}; }");
    }

    if (has_fragment_stage && result.find("import lyra;") == String::npos && result.find("module lyra;") == String::npos) {
        result = "import lyra;\n" + result;
    }

    // strip [shader("vertex")] and [shader("fragment")]
    result = std::regex_replace(result, std::regex(R"(\[shader\("vertex"\)\])"), "");
    result = std::regex_replace(result, std::regex(R"(\[shader\("fragment"\)\])"), "");

    // strip : SV_Target or : SV_TARGET
    result = std::regex_replace(result, std::regex(R"(:\s*SV_[Tt][Aa][Rr][Gg][Ee][Tt]\d?)"), "");

    // strip : SV_VertexID and : SV_InstanceID
    result = std::regex_replace(result, std::regex(R"(:\s*SV_[Vv][Ee][Rr][Tt][Ee][Xx][Ii][Dd])"), "");
    result = std::regex_replace(result, std::regex(R"(:\s*SV_[Ii][Nn][Ss][Tt][Aa][Nn][Cc][Ee][Ii][Dd])"), "");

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
        result = lower_host_compute_features(result);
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
