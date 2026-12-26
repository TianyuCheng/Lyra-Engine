#!/usr/bin/env python3
"""
Static Analysis & Coding-Rule Linter for Lyra Engine.

Enforces Vikunja coding guidelines (#18, #39, #83, #133, #146) and header hygiene
(via headers.py --check), while excluding third-party / non-owned files.

Usage:
  python3 Tools/Scripts/lint.py              # Run header check + coding-rule lint
  python3 Tools/Scripts/lint.py --fix        # Auto-fix include order & redundant stdlib includes (#146)
  python3 Tools/Scripts/lint.py --strict     # Treat warnings as errors (non-zero exit)
  python3 Tools/Scripts/lint.py --format     # Also run clang-format --dry-run --Werror
  python3 Tools/Scripts/lint.py --tidy       # Also run clang-tidy if compile_commands.json exists
"""

import sys
import shutil
import argparse
import subprocess
from pathlib import Path
from typing import Dict, List, Optional, Set

from linter import (
    PROJECT_ROOT,
    SCRIPTS_DIR,
    Diagnostic,
    build_transitive_stdlib_map,
    build_umbrella_coverage_map,
    check_include_rules,
    check_slang_file,
    check_style_rules,
    collect_owned_files,
)


def lint_file(
    rel_path: Path,
    proj_headers: Optional[Dict[str, Path]] = None,
    trans_map: Optional[Dict[str, Set[str]]] = None,
    umbrella_map: Optional[Dict[str, Set[str]]] = None,
    fix: bool = False,
) -> List[Diagnostic]:
    """Run all static coding-rule checks on a single owned C/C++ file."""
    full_path = PROJECT_ROOT / rel_path
    raw_text = full_path.read_text(encoding="utf-8", errors="ignore")
    had_trailing_nl = raw_text.endswith("\n")
    lines = raw_text.splitlines()

    if proj_headers is None or trans_map is None:
        proj_headers, trans_map = build_transitive_stdlib_map()
    if umbrella_map is None:
        umbrella_map = build_umbrella_coverage_map()

    inc_diags, new_lines, changed = check_include_rules(
        rel_path, lines, proj_headers, trans_map, fix=fix, umbrella_map=umbrella_map
    )
    if fix and changed:
        new_text = "\n".join(new_lines) + ("\n" if had_trailing_nl else "")
        full_path.write_text(new_text, encoding="utf-8")
        lines = new_lines

    style_diags = check_style_rules(rel_path, lines)
    return inc_diags + style_diags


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
    parser.add_argument("--fix", action="store_true", help="Auto-fix Rule #146 include ordering and redundant stdlib includes")
    parser.add_argument("--strict", action="store_true", help="Treat coding-rule warnings as errors")
    parser.add_argument("--format", action="store_true", help="Also verify clang-format compliance")
    parser.add_argument("--tidy", action="store_true", help="Also run clang-tidy if compile_commands.json exists")
    args = parser.parse_args()

    exit_code = 0

    if run_headers_check() != 0:
        exit_code = 1

    print("\n>>> [2/2] Running Lyra coding-rule checks on owned Engine/, Modules/ & Tests/ files...")
    owned_files = collect_owned_files(["Engine", "Modules", "Tests"])
    slang_files = collect_owned_files(["Engine", "Modules", "Tests", "Samples"], extensions={".slang"})
    proj_headers, trans_map = build_transitive_stdlib_map()
    umbrella_map = build_umbrella_coverage_map()

    all_diags: List[Diagnostic] = []
    for f in owned_files:
        all_diags.extend(
            lint_file(
                f,
                proj_headers=proj_headers,
                trans_map=trans_map,
                umbrella_map=umbrella_map,
                fix=args.fix,
            )
        )
    for sf in slang_files:
        all_diags.extend(check_slang_file(sf))

    errors = [d for d in all_diags if d.severity == "error"]
    warnings = [d for d in all_diags if d.severity == "warning"]

    for d in errors + warnings:
        print(d.format())

    total_scanned = len(owned_files) + len(slang_files)
    print(f"\n>>> Lint summary ({total_scanned} files scanned): {len(errors)} error(s), {len(warnings)} warning(s).")

    if errors or (args.strict and warnings):
        exit_code = 1

    if args.format and run_format_check() != 0:
        exit_code = 1

    if args.tidy and run_clang_tidy(owned_files) != 0:
        exit_code = 1

    return exit_code


if __name__ == "__main__":
    sys.exit(main())
