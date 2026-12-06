#!/usr/bin/env python3
"""
Static Analysis & Coding-Rule Linter for Lyra Engine.

Enforces Vikunja coding guidelines (#18, #39, #83, #133) and header hygiene
(via headers.py --check), while excluding third-party / non-owned files.

Usage:
  python3 Tools/Scripts/lint.py              # Run header check + coding-rule lint
  python3 Tools/Scripts/lint.py --strict     # Treat warnings as errors (non-zero exit)
  python3 Tools/Scripts/lint.py --format     # Also run clang-format --dry-run --Werror
  python3 Tools/Scripts/lint.py --tidy       # Also run clang-tidy if compile_commands.json exists
"""

import sys
import re
import shutil
import argparse
import subprocess
from pathlib import Path
from dataclasses import dataclass
from typing import List, Set

PROJECT_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = Path(__file__).resolve().parent

# Directories and files not owned by Lyra Engine
EXCLUDE_DIRS: Set[str] = {
    "ThirdParty",
    "Vendors",
    "external",
    "_deps",
    "Scratch",
    "build",
    ".git",
}
EXCLUDE_FILES: Set[str] = {
    "miniaudio.h",
}

SUBSYSTEM_NAMES: Set[str] = {
    "Utilities",
    "JobSystem",
    "FileSystem",
    "Assets",
    "Geometry",
    "Windowing",
    "Graphics",
    "Compiler",
    "Physics",
    "Audio",
    "Components",
    "Scene",
    "Scripting",
    "Rendering",
    "UISystem",
    "InputSystem",
    "Runtime",
    "Lyra",
}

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


@dataclass
class Diagnostic:
    severity: str  # "error" or "warning"
    rule: str
    path: str
    line: int
    message: str

    def format(self) -> str:
        return f"  [{self.severity.upper()}] {self.path}:{self.line} ({self.rule}): {self.message}"


def is_owned_path(rel_path: Path) -> bool:
    """Return True if the path belongs to Lyra Engine (not vendored/third-party/build)."""
    if any(part in EXCLUDE_DIRS or part.startswith("cmake-build-") for part in rel_path.parts):
        return False
    if rel_path.name in EXCLUDE_FILES:
        return False
    return True


def collect_owned_files(roots: List[str]) -> List[Path]:
    """Collect owned C/C++ files under the given repo-relative root directories."""
    extensions = {".h", ".hpp", ".c", ".cpp", ".inl"}
    try:
        cmd = ["git", "ls-files", "--"] + [f"{r}/*" for r in roots]
        res = subprocess.check_output(cmd, cwd=PROJECT_ROOT, text=True)
        candidates = [Path(f) for f in res.splitlines() if f.strip()]
    except Exception:
        candidates = []
        for r in roots:
            root_dir = PROJECT_ROOT / r
            if root_dir.exists():
                candidates.extend(p.relative_to(PROJECT_ROOT) for p in root_dir.rglob("*"))

    return sorted(
        p for p in candidates
        if p.suffix in extensions and (PROJECT_ROOT / p).exists() and is_owned_path(p)
    )


def is_suppressed(line: str, rule: str) -> bool:
    """Check for inline // NOLINT or // NOLINT(rule) suppression."""
    if "NOLINT" not in line:
        return False
    m = re.search(r"NOLINT\(([^)]+)\)", line)
    if not m:
        return True
    return rule in [r.strip() for r in m.group(1).split(",")]


def lint_file(rel_path: Path) -> List[Diagnostic]:
    """Run static coding-rule checks on a single owned C/C++ file."""
    diags: List[Diagnostic] = []
    full_path = PROJECT_ROOT / rel_path
    s_path = rel_path.as_posix()
    lines = full_path.read_text(encoding="utf-8", errors="ignore").splitlines()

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
                # Flag inline implementations (body '{' on same line or next non-empty line), not declarations ending in ';'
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

        # #104 / #131: Avoid [[nodiscard]] on trivial getters
        if "[[nodiscard]]" in line and RE_TRIVIAL_NODISCARD.search(stripped):
            rule = "nodiscard-trivial-getter"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("warning", rule, s_path, idx, "Reserve [[nodiscard]] for side-effecting methods, RAII handles, or Result<T>; avoid on trivial getters (Rules #104, #131)."))

    return diags


def run_headers_check() -> int:
    print(">>> [1/2] Running header hygiene check (headers.py --check)...")
    proc = subprocess.run([sys.executable, str(SCRIPTS_DIR / "headers.py"), "--check"], cwd=PROJECT_ROOT)
    return proc.returncode


def run_format_check() -> int:
    print(">>> Running clang-format check (build.py format --check)...")
    proc = subprocess.run([sys.executable, str(SCRIPTS_DIR / "build.py"), "format", "--check"], cwd=PROJECT_ROOT)
    return proc.returncode


def run_clang_tidy(files: List[Path]) -> int:
    clang_tidy = shutil.which("clang-tidy")
    if not clang_tidy:
        print(">>> Warning: 'clang-tidy' not found in PATH; skipping.")
        return 0

    compile_dbs = list((PROJECT_ROOT / "Scratch").glob("*/compile_commands.json"))
    if not compile_dbs:
        print(">>> Warning: No compile_commands.json found under Scratch/; run 'just config' first. Skipping clang-tidy.")
        return 0

    build_dir = compile_dbs[0].parent
    print(f">>> Running clang-tidy using {build_dir / 'compile_commands.json'}...")
    engine_files = [str(PROJECT_ROOT / f) for f in files if f.suffix == ".cpp"]
    if not engine_files:
        return 0

    proc = subprocess.run([clang_tidy, "-p", str(build_dir), "--quiet"] + engine_files[:50], cwd=PROJECT_ROOT)
    return proc.returncode


def main() -> int:
    parser = argparse.ArgumentParser(description="Lyra Engine Static Analysis & Coding-Rule Linter")
    parser.add_argument("--strict", action="store_true", help="Treat coding-rule warnings as errors")
    parser.add_argument("--format", action="store_true", help="Also verify clang-format compliance")
    parser.add_argument("--tidy", action="store_true", help="Also run clang-tidy if compile_commands.json exists")
    args = parser.parse_args()

    exit_code = 0

    if run_headers_check() != 0:
        exit_code = 1

    print("\n>>> [2/2] Running Lyra coding-rule checks on owned Engine/ & Modules/ files...")
    owned_files = collect_owned_files(["Engine", "Modules"])
    all_diags: List[Diagnostic] = []
    for f in owned_files:
        all_diags.extend(lint_file(f))

    errors = [d for d in all_diags if d.severity == "error"]
    warnings = [d for d in all_diags if d.severity == "warning"]

    for d in errors + warnings:
        print(d.format())

    print(f"\n>>> Lint summary ({len(owned_files)} files scanned): {len(errors)} error(s), {len(warnings)} warning(s).")

    if errors or (args.strict and warnings):
        exit_code = 1

    if args.format and run_format_check() != 0:
        exit_code = 1

    if args.tidy and run_clang_tidy(owned_files) != 0:
        exit_code = 1

    return exit_code


if __name__ == "__main__":
    sys.exit(main())
