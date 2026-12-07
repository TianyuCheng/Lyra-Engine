"""C++ coding-style and umbrella-header rules (#18, #22, #104, #112, #114, #115, #116, #133)."""

import re
from pathlib import Path
from typing import List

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

def check_style_rules(rel_path: Path, lines: List[str]) -> List[Diagnostic]:
    """Run line-level coding-style and umbrella-header checks on a single file."""
    diags: List[Diagnostic] = []
    s_path = rel_path.as_posix()

    is_header = rel_path.suffix in (".h", ".hpp")
    is_cpp = rel_path.suffix == ".cpp"
    in_module = s_path.startswith("Modules/")
    in_engine = s_path.startswith("Engine/")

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

    return diags
