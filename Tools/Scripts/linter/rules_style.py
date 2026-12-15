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
RE_TRIVIAL_NODISCARD = re.compile(
    r"\[\[nodiscard\]\]\s*(?:inline\s+|constexpr\s+|FORCE_INLINE\s+)*"
    r"(?:auto|bool|size_t|uint32_t|int|const\s+[\w:&*<>]+)\s+"
    r"(?:valid|empty|size|length|data|is_\w+|has_\w+|get_\w+)\s*\("
)
RE_INDENTED_NAMESPACE = re.compile(r"^[ \t]+namespace(?:\s+[A-Za-z_][A-Za-z0-9_:]*\s*(?:\{|$)|\s*\{|\s*$)")
RE_FOUNDATION_TYPE = re.compile(
    r"\b(?:std::(?:vector|unordered_map|string|string_view|unique_ptr|shared_ptr|filesystem)\b|"
    r"(?:uint16_t|uint32_t|uint64_t)\b)"
)
RE_CONST_SPAN = re.compile(r"\bSpan\s*<\s*const\b")
RE_AUTO_PTR = re.compile(r"\bauto\s*\*")
RE_HEADER_USING_NS = re.compile(r"^using\s+namespace\b")
RE_ANON_NAMESPACE = re.compile(r"^[ \t]*namespace\s*(?:\{|$)")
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

    for idx, line in enumerate(lines, start=1):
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

        # #116 / #22: Use leading return types in .cpp files and inline function implementations
        if RE_TRAILING_RETURN.match(stripped):
            if is_cpp:
                rule = "cpp-leading-return"
                if not is_suppressed(line, rule):
                    diags.append(Diagnostic("warning", rule, s_path, idx, "Use traditional leading return type in .cpp implementations instead of trailing 'auto ... ->' (Rule #116)."))
            elif is_header or rel_path.suffix == ".inl":
                if not stripped.endswith(";"):
                    has_body = "{" in stripped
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
                            diags.append(Diagnostic("warning", rule, s_path, idx, "Avoid trailing 'auto ... ->' on inline function implementations; use leading return type (Rules #22, #116)."))

        # #112: Avoid throwing exceptions in Engine/
        if in_engine and RE_THROW_STMT.search(stripped):
            rule = "no-throw-in-engine"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Avoid 'throw' in Engine/; prefer lyra::Result<T> for recoverable errors (Rule #112)."))

        # #104: Avoid [[nodiscard]] on trivial getters
        if "[[nodiscard]]" in line and RE_TRIVIAL_NODISCARD.search(stripped):
            rule = "nodiscard-trivial-getter"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Reserve [[nodiscard]] for side-effecting methods, RAII handles, or Result<T>; avoid on trivial getters (Rule #104)."))

        # #18: Zero-indentation namespaces in .cpp files (and avoid anonymous namespaces)
        if is_cpp and RE_ANON_NAMESPACE.match(line):
            rule = "cpp-no-anonymous-namespace"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Avoid anonymous namespaces in .cpp files; use static helpers at the top instead (Rule #18)."))
        elif is_cpp and RE_INDENTED_NAMESPACE.match(line):
            rule = "cpp-zero-indent-namespace"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Use zero-indentation for namespace blocks in .cpp files (Rule #18)."))

        # #24: Prefer centralized Lyra foundation types outside Utilities/
        if not in_utilities and RE_FOUNDATION_TYPE.search(stripped):
            rule = "prefer-lyra-foundation-types"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Prefer Lyra/Utilities/ aliases (Vector, HashMap, String, Own, Ref, fs, ushort/uint/ulong) over raw std/uintN_t types (Rule #24)."))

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

        # #156: Place static helper functions at the top section of .cpp files
        if is_cpp and not stripped.startswith("#"):
            is_type_decl = bool(re.match(r"^(?:template\s*<[^>]*>\s*)?(?:struct|class|union)\b", stripped))
            if is_type_decl and not stripped.endswith(";"):
                pending_type_decl = True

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
