"""C++ coding-style and umbrella-header rules (#18, #22, #104, #112, #114, #115, #116, #133)."""

import re
from pathlib import Path
from typing import List, Optional

from .common import SUBSYSTEM_NAMES, Diagnostic, is_suppressed

RE_MASTER_UMBRELLA = re.compile(r'#include\s*[<"]Lyra/Lyra\.hpp[>"]')
RE_SUBSYSTEM_UMBRELLA = re.compile(r'#include\s*[<"]Lyra/([A-Za-z]+)\.hpp[>"]')
RE_ENUM_CLASS = re.compile(r"\benum\s+class\b")
RE_CLASS_DECL = re.compile(r"^(?:export\s+)?class\s+[A-Za-z_][A-Za-z0-9_]*\s*(?::|\{|$)")
RE_TRAILING_RETURN = re.compile(
    r"^(?:template\s*<[^>]*>\s*)?(?:inline\s+|static\s+|constexpr\s+|FORCE_INLINE\s+)*"
    r"auto\s+[A-Za-z_][A-Za-z0-9_:<>]*\s*\([^)]*\)\s*(?:const\s*)?(?:noexcept\s*)?(?:override\s*|final\s*)?->\s*"
)
RE_THROW_STMT = re.compile(r"\bthrow\s+")
RE_NODISCARD = re.compile(r'\[\[nodiscard(?:\s*\("[^"]*"\))?\]\]')
# The line-based linter cannot infer destructor behavior. Match known owners by value.
RE_RAII_OWNER = re.compile(
    r"^(?:const\s+)?(?:(?:lyra::)?(?:Own|Ref|Task)|"
    r"std::(?:unique_ptr|shared_ptr|lock_guard|unique_lock|shared_lock|scoped_lock|scope_exit))"
    r"\b(?:\s*<[^();{}]*>)?(?:\s+const)?(?=\s+[A-Za-z_]\w*\s*\(|\s*(?:$|[;{]|override\b|final\b))"
)
RE_INDENTED_NAMESPACE = re.compile(r"^[ \t]+namespace(?:\s+[A-Za-z_][A-Za-z0-9_:]*\s*(?:\{|$)|\s*\{|\s*$)")
RE_FOUNDATION_TYPE = re.compile(
    r"\b(?:std::(?:vector|unordered_map|unordered_set|string|string_view|unique_ptr|shared_ptr|filesystem|"
    r"optional|variant|deque|array|list|queue|stack|span|atomic|mutex)\b|"
    r"(?:uint16_t|uint32_t|uint64_t)\b)"
)
RE_CONST_SPAN = re.compile(r"\bSpan\s*<\s*const\b")
RE_AUTO_PTR = re.compile(r"\bauto\s*\*")
RE_HEADER_USING_NS = re.compile(r"^using\s+namespace\b")
RE_ANON_NAMESPACE = re.compile(r"^[ \t]*namespace\s*(?:\{|$)")
# Hysteresis band for header member return types:
#   len(ret) < HEADER_RETURN_TYPE_MIN  -> must use leading return type
#   len(ret) > HEADER_RETURN_TYPE_MAX  -> must use trailing 'auto ... ->'
#   between MIN and MAX (inclusive)    -> either style is allowed
HEADER_RETURN_TYPE_MIN = 6
HEADER_RETURN_TYPE_MAX = 8

RE_LEADING_QUALIFIERS = re.compile(
    r"^(?:\[\[[^\]]*\]\]\s*|template\s*<[^>]*>\s*|"
    r"(?:virtual|static|inline|constexpr|consteval|explicit|friend|extern|FORCE_INLINE)\s+)+"
)
RE_TRAILING_SPECIFIERS = re.compile(
    r"(?:\s*(?:=\s*(?:0|default|delete)|override|final|noexcept(?:\([^)]*\))?|const|&|&&))+\s*$"
)
RE_HEADER_LEADING_METHOD = re.compile(
    r"^(?P<ret>[A-Za-z_][\w:<>*&\s,]*?)\s+(?P<name>[A-Za-z_]\w*)\s*\([^;]*\)\s*"
    r"(?:const\s*)?(?:noexcept(?:\([^)]*\))?\s*)?(?:override\s*|final\s*)?(?:=\s*(?:0|default|delete)\s*)?;\s*$"
)
RE_HEADER_TRAILING_METHOD = re.compile(
    r"^auto\s+[A-Za-z_]\w*\s*\([^;]*\)\s*(?:const\s*)?(?:noexcept(?:\([^)]*\))?\s*)?"
    r"(?:override\s*|final\s*)?->\s*(?P<ret>[^;=]+?)(?:\s*(?:override|final|=\s*(?:0|default|delete)))?\s*;\s*$"
)
RE_NON_METHOD_LEAD = re.compile(
    r"^(?:return|using|typedef|struct|class|union|enum|namespace|static_assert|friend|if|else|for|while|switch|case|default)\b"
)


def _normalize_return_type(raw: str) -> str:
    """Collapse whitespace and strip leading declaration qualifiers for length checks."""
    s = re.sub(r"\s+", " ", raw.strip())
    s = RE_LEADING_QUALIFIERS.sub("", s).strip()
    return s


RE_STATIC_FN_DEF = re.compile(
    r"^(?:template\s*<[^>]*>\s*)?(?:(?:inline|FORCE_INLINE)\s+)*static\s+(?:(?:inline|FORCE_INLINE)\s+)*"
    r"(?!constexpr\b)[A-Za-z_][\w:<>*&\s]*\s+[A-Za-z_][\w]*\s*\([^;]*$"
)
RE_NON_STATIC_FN_DEF = re.compile(
    r"^(?:template\s*<[^>]*>\s*)?(?!static\b|namespace\b|struct\b|class\b|enum\b|using\b|if\b|else\b|for\b|while\b|switch\b|return\b|catch\b)"
    r"(?:[A-Za-z_][\w:<>*&\s]+\s+[A-Za-z_~][\w:<>~]*|([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)::~?[A-Za-z_]\w*)\s*\([^;]*$"
)

def check_style_rules(rel_path: Path, lines: List[str]) -> List[Diagnostic]:
    """Run line-level coding-style and umbrella-header checks on a single file."""
    diags: List[Diagnostic] = []
    s_path = rel_path.as_posix()

    is_header = rel_path.suffix in (".h", ".hpp")
    is_cpp = rel_path.suffix == ".cpp"
    in_module = s_path.startswith("Modules/")
    in_engine = s_path.startswith("Engine/")
    in_utilities = s_path.startswith("Engine/Include/Lyra/Utilities/")

    # Module header hygiene: require #pragma once in Modules/ headers
    if in_module and is_header and not any("#pragma once" in l for l in lines[:20]):
        diags.append(Diagnostic("warning", "module-pragma-once", s_path, 1, "Module header should include '#pragma once'."))

    brace_depth = 0
    seen_non_static_fn = False
    type_brace_depths: List[int] = []
    pending_type_decl = False
    fn_brace_depth: Optional[int] = None
    pending_fn_decl = False
    last_fn_end_line: Optional[int] = None
    in_raw_string = False
    raw_string_end = ""

    for idx, line in enumerate(lines, start=1):
        if in_raw_string:
            if raw_string_end in line:
                in_raw_string = False
                raw_string_end = ""
            continue
        rm = re.search(r'R"([^(\s\\]*)\(', line)
        if rm:
            end_tok = f'){rm.group(1)}"'
            if end_tok not in line[rm.end():]:
                in_raw_string = True
                raw_string_end = end_tok
                continue
        stripped = line.strip()
        if not stripped or stripped.startswith("//") or stripped.startswith("/*") or stripped.startswith("*"):
            continue

        # #133: Master umbrella <Lyra/Lyra.hpp> is strictly forbidden inside Modules/
        if in_module and RE_MASTER_UMBRELLA.search(line):
            rule = "no-master-umbrella-in-modules"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("error", rule, s_path, idx, "Master umbrella <Lyra/Lyra.hpp> is forbidden inside Modules/ (Rule #133)."))

        # #133: Umbrella headers must not be included in Engine/ .h/.hpp files (IWYU); allowed in Modules/
        if in_engine and is_header:
            m = RE_SUBSYSTEM_UMBRELLA.search(line)
            if m and m.group(1) in SUBSYSTEM_NAMES:
                rule = "no-umbrella-in-headers"
                if not is_suppressed(line, rule):
                    diags.append(Diagnostic("error", rule, s_path, idx, f"Do not include umbrella <Lyra/{m.group(1)}.hpp> in Engine/ header files; use granular headers or forward declarations (Rule #133)."))

        # #115: Prefer enum struct over enum class
        if RE_ENUM_CLASS.search(line):
            rule = "prefer-enum-struct"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Prefer 'enum struct' over 'enum class' (Rule #115)."))

        # #114: Prefer struct over class
        if RE_CLASS_DECL.match(stripped):
            rule = "prefer-struct"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Prefer 'struct' over 'class' with explicit access specifiers (Rule #114)."))

        in_header_type = (
            is_header
            and bool(type_brace_depths)
            and brace_depth == type_brace_depths[-1]
            and fn_brace_depth is None
            and not pending_fn_decl
        )
        code = stripped.split("//", 1)[0].rstrip()
        body_start = -1
        if in_header_type and code.endswith("}") and code.count("{") == code.count("}"):
            body_start = code.find("{", code.find(")"))

        # #116: Only single-line in-class header definitions follow #22.
        if body_start < 0 and RE_TRAILING_RETURN.match(RE_LEADING_QUALIFIERS.sub("", code)):
            if is_cpp:
                rule = "cpp-leading-return"
                if not is_suppressed(line, rule):
                    diags.append(Diagnostic("warning", rule, s_path, idx, "Use traditional leading return type in .cpp implementations instead of trailing 'auto ... ->' (Rule #116)."))
            elif is_header or rel_path.suffix == ".inl":
                if not code.endswith(";"):
                    has_body = "{" in code
                    if not has_body:
                        for nxt in lines[idx:idx + 3]:
                            ns = nxt.strip()
                            if not ns:
                                continue
                            has_body = ns.startswith("{")
                            break
                    if has_body:
                        rule = "inline-leading-return"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Use a leading return type for multiline or out-of-class implementations (Rule #116)."))

        # #112: Avoid throwing exceptions in Engine/
        if in_engine and RE_THROW_STMT.search(stripped):
            rule = "no-throw-in-engine"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Avoid 'throw' in Engine/; prefer lyra::Result<T> for recoverable errors (Rule #112)."))

        # #104: Discarding a temporary owner immediately releases its resource.
        if RE_NODISCARD.search(code):
            declaration = RE_NODISCARD.sub("", code).strip()
            declaration = re.sub(r"^(?:struct|class)\s+", "", declaration)
            result = RE_LEADING_QUALIFIERS.sub("", declaration)
            if result.startswith("auto ") and "->" in result:
                result = result.split("->", 1)[1].strip()
            rule = "nodiscard-non-raii"
            if not RE_RAII_OWNER.match(result) and not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Reserve [[nodiscard]] for RAII types or owners returned by value that release a resource on destruction (Rule #104)."))

        # #22: Treat a single-line member definition like its declaration.
        if in_header_type:
            code_no_comment = code[:body_start].rstrip() + ";" if body_start >= 0 else code
            if code_no_comment.endswith(";") and not RE_NON_METHOD_LEAD.match(code_no_comment) and "operator" not in code_no_comment and "(*" not in code_no_comment:
                stripped_qual = RE_LEADING_QUALIFIERS.sub("", code_no_comment).strip()
                mt = RE_HEADER_TRAILING_METHOD.match(stripped_qual)
                if mt:
                    norm_ret = _normalize_return_type(mt.group("ret"))
                    if 0 < len(norm_ret) < HEADER_RETURN_TYPE_MIN:
                        rule = "header-trailing-return-short"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic(
                                "warning", rule, s_path, idx,
                                f"Short return type '{norm_ret}' ({len(norm_ret)} < {HEADER_RETURN_TYPE_MIN} chars); prefer leading return type for header members."
                            ))
                else:
                    ml = RE_HEADER_LEADING_METHOD.match(stripped_qual)
                    if ml:
                        ret_raw = ml.group("ret")
                        # Skip constructors / lines where '=' precedes '(' (e.g. member init with lambda/call)
                        head = stripped_qual.split("(", 1)[0]
                        if "=" not in head and not re.search(r"\bauto\b", ret_raw):
                            norm_ret = _normalize_return_type(ret_raw)
                            if len(norm_ret) > HEADER_RETURN_TYPE_MAX:
                                rule = "header-leading-return-long"
                                if not is_suppressed(line, rule):
                                    diags.append(Diagnostic(
                                        "warning", rule, s_path, idx,
                                        f"Long return type '{norm_ret}' ({len(norm_ret)} > {HEADER_RETURN_TYPE_MAX} chars); prefer trailing 'auto ... ->' for header members."
                                    ))

        # #18: Zero-indentation namespaces in .cpp files (and avoid anonymous namespaces)
        if is_cpp and RE_ANON_NAMESPACE.match(line):
            rule = "cpp-no-anonymous-namespace"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("error", rule, s_path, idx, "Avoid anonymous namespaces in .cpp files; use static helpers at the top instead (Rule #18)."))
        elif is_cpp and RE_INDENTED_NAMESPACE.match(line):
            rule = "cpp-zero-indent-namespace"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Use zero-indentation for namespace blocks in .cpp files (Rule #18)."))

        # #24: Prefer centralized Lyra foundation types outside Utilities/
        if not in_utilities and RE_FOUNDATION_TYPE.search(stripped):
            rule = "prefer-lyra-foundation-types"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Prefer Lyra/Utilities/ aliases (Vector, HashMap, String, Optional, Own, Ref, Atomic, View, fs, ushort/uint/ulong) over raw std/uintN_t types (Rule #24)."))

        # #20: Prefer View<T> over Span<const T>
        if RE_CONST_SPAN.search(stripped):
            rule = "prefer-view-over-const-span"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Prefer View<T> over Span<const T> for read-only contiguous slices (Rule #20)."))

        # Prefer 'auto' over 'auto*'
        if RE_AUTO_PTR.search(stripped):
            rule = "prefer-auto-over-auto-ptr"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Prefer 'auto' over 'auto*' (pointer type is already deduced by 'auto')."))

        # Header hygiene: forbid top-level using namespace in Engine/ headers
        if in_engine and is_header and RE_HEADER_USING_NS.match(line):
            rule = "no-using-namespace-in-header"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Avoid top-level 'using namespace' in header files."))

        # Track struct/class/union scope for both header and .cpp checks
        if (is_cpp or is_header) and not stripped.startswith("#"):
            is_type_decl = bool(re.match(r"^(?:template\s*<[^>]*>\s*)?(?:struct|class|union)\b", stripped))
            if is_type_decl and not stripped.endswith(";"):
                pending_type_decl = True

        # #156: Place static helper functions at the top section of .cpp files
        if is_cpp and not stripped.startswith("#"):
            if not type_brace_depths and not pending_type_decl and fn_brace_depth is None and not pending_fn_decl and brace_depth <= 1:
                def _has_body_brace() -> bool:
                    if "{" in stripped:
                        return True
                    for nxt in lines[idx:idx + 3]:
                        ns = nxt.strip()
                        if not ns:
                            continue
                        return ns.startswith("{")
                    return False

                has_lambda_arg = bool(re.search(r"\[[&=,\s\w]*\]\s*(?:\([^)]*\))?\s*\{", stripped))
                is_defaulted_fn = (
                    not has_lambda_arg
                    and (RE_STATIC_FN_DEF.match(stripped) or RE_NON_STATIC_FN_DEF.match(stripped))
                    and bool(re.search(r"=\s*(?:default|delete)\s*;\s*$", stripped))
                )

                if is_defaulted_fn:
                    if last_fn_end_line is not None and not any(not l.strip() for l in lines[last_fn_end_line:idx - 1]):
                        rule = "cpp-blank-line-between-fns"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Separate function implementations in .cpp files with an empty line."))
                    last_fn_end_line = idx
                elif not has_lambda_arg and re.match(r"^(?:TEST_CASE|TEST_CASE_FIXTURE|SCENARIO)\s*\(", stripped) and _has_body_brace():
                    pending_fn_decl = True
                elif not has_lambda_arg and RE_STATIC_FN_DEF.match(stripped) and not stripped.endswith(";") and "=" not in stripped.split("(")[0] and _has_body_brace():
                    pending_fn_decl = True
                    if last_fn_end_line is not None and not any(not l.strip() for l in lines[last_fn_end_line:idx - 1]):
                        rule = "cpp-blank-line-between-fns"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Separate function implementations in .cpp files with an empty line."))
                    if "{" in line.split("//", 1)[0]:
                        rule = "cpp-multiline-fn-impl"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Format .cpp function implementations across multiple lines (Allman braces), not on a single line."))
                    if seen_non_static_fn:
                        rule = "cpp-static-helpers-top"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Place file-local static helper functions in the top section of .cpp files before non-static implementations (Rule #156)."))
                elif not has_lambda_arg and RE_NON_STATIC_FN_DEF.match(stripped) and not stripped.endswith(";") and _has_body_brace():
                    pending_fn_decl = True
                    seen_non_static_fn = True
                    if last_fn_end_line is not None and not any(not l.strip() for l in lines[last_fn_end_line:idx - 1]):
                        rule = "cpp-blank-line-between-fns"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Separate function implementations in .cpp files with an empty line."))
                    if "{" in line.split("//", 1)[0]:
                        rule = "cpp-multiline-fn-impl"
                        if not is_suppressed(line, rule):
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Format .cpp function implementations across multiple lines (Allman braces), not on a single line."))

        # Update brace depth (approximate, outside single-line comments)
        code_part = line.split("//", 1)[0]
        prev_depth = brace_depth
        brace_depth = max(0, brace_depth + code_part.count("{") - code_part.count("}"))
        if pending_type_decl and brace_depth > prev_depth:
            type_brace_depths.append(prev_depth + 1)
            pending_type_decl = False
        if pending_fn_decl:
            if brace_depth > prev_depth:
                fn_brace_depth = prev_depth + 1
                pending_fn_decl = False
            elif "{" in code_part and brace_depth == prev_depth:
                # Single-line function body opened and closed on the same line
                pending_fn_decl = False
                last_fn_end_line = idx
        if fn_brace_depth is not None and brace_depth < fn_brace_depth:
            fn_brace_depth = None
            last_fn_end_line = idx
        if brace_depth != prev_depth and fn_brace_depth is None and not pending_fn_decl and not type_brace_depths:
            # Entering/leaving namespace resets function spacing tracking
            if "namespace" in stripped:
                last_fn_end_line = None
        while type_brace_depths and brace_depth < type_brace_depths[-1]:
            type_brace_depths.pop()

    return diags
