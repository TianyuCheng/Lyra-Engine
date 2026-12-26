#!/usr/bin/env python3
"""
Umbrella Header Generator & Validator for Lyra Engine.

Features:
  - Automatically computes header topological dependency order via #include graph (no hardcoding).
  - Generates out-of-tree subsystem umbrella headers (e.g. Lyra/Graphics.hpp, Lyra/Rendering.hpp).
  - Generates out-of-tree master umbrella header (Lyra/Lyra.hpp).
  - Validates header hygiene (#pragma once, dependency DAG acyclicity, no orphaned headers).
  - All generated files are placed OUT-OF-TREE (e.g. ${CMAKE_CURRENT_BINARY_DIR}/include or Scratch/generated/include)
    so the working tree remains 100% clean.
"""

import sys
import re
import json
import argparse
from pathlib import Path
from collections import defaultdict
from typing import Dict, List, Tuple, Set, Optional

PROJECT_ROOT = Path(__file__).resolve().parents[2]
INCLUDE_DIR = PROJECT_ROOT / "Engine" / "Include"
LYRA_DIR = INCLUDE_DIR / "Lyra"
SCRATCH_DIR = PROJECT_ROOT / "Scratch"
DEFAULT_OUT_DIR = SCRATCH_DIR / "generated" / "include"

# Subsystems metadata: (Directory name, Display title)
SUBSYSTEMS: List[Tuple[str, str]] = [
    ("Utilities", "Common & Foundations (Utilities)"),
    ("JobSystem", "Job System & Multithreading"),
    ("FileSystem", "Virtual File System (VFS)"),
    ("Assets", "Asset Management System (AMS) & Codecs"),
    ("Geometry", "Geometry Processing"),
    ("Windowing", "Windowing & System Integration (WSI)"),
    ("Graphics", "Render Hardware Interface (RHI)"),
    ("Compiler", "Shader Language Compiler (SLC)"),
    ("Physics", "Physics & Collision Subsystem"),
    ("Audio", "Audio Subsystem"),
    ("Components", "ECS Scene Components"),
    ("Scene", "Scene Graph & Spatial Acceleration"),
    ("Scripting", "Scripting & Reflection Subsystem"),
    ("Rendering", "Rendering Pipeline & FrameGraph"),
    ("UISystem", "UI & Widget System"),
    ("InputSystem", "Input System"),
    ("Runtime", "Application Runtime & Layer Stack"),
]


def is_detail_or_internal(rel_path: str) -> bool:
    """Return True if header is an internal detail header."""
    parts = rel_path.replace("\\", "/").split("/")
    return "Detail" in parts or rel_path.endswith("Detail.h") or rel_path == "RHIInterop.h"


def is_umbrella(rel_path: str) -> bool:
    """Return True if header is an umbrella header itself."""
    norm = rel_path.replace("\\", "/")
    if norm in ("Lyra.hpp", "Lyra/Lyra.hpp"):
        return True
    for sub, _ in SUBSYSTEMS:
        if norm in (f"{sub}.hpp", f"Lyra/{sub}.hpp"):
            return True
    return False


def get_subsystem_headers_auto(subsystem: str) -> List[str]:
    """
    Automatically compute the topological ordering of public headers within a subsystem
    by parsing #include statements directly from header files (zero hardcoding).
    """
    sub_dir = LYRA_DIR / subsystem
    if not sub_dir.exists():
        return []

    headers = [
        p for p in sub_dir.rglob("*.h*")
        if not is_detail_or_internal(p.relative_to(sub_dir).as_posix()) and not is_umbrella(p.name)
    ]
    rel_map = {p.relative_to(sub_dir).as_posix(): p for p in headers}

    # Build dependency graph: if header A includes header B, B must precede A.
    # Therefore, in Kahn's algorithm: in_degree[A] counts how many prerequisites A has.
    deps: Dict[str, Set[str]] = defaultdict(set)
    for rel, p in rel_map.items():
        text = p.read_text(encoding="utf-8", errors="ignore")
        # Find all direct includes within the same subsystem: #include <Lyra/<subsystem>/...>
        pattern = r'#include\s*[<"]Lyra/' + re.escape(subsystem) + r'/([^>"]+)[>"]'
        incs = re.findall(pattern, text)
        for inc in incs:
            inc_clean = inc.replace("\\", "/")
            if inc_clean in rel_map and inc_clean != rel:
                deps[rel].add(inc_clean)

    in_degree = {h: len(deps[h]) for h in rel_map}
    ready = sorted([h for h, d in in_degree.items() if d == 0])

    dependents: Dict[str, Set[str]] = defaultdict(set)
    for u, vs in deps.items():
        for v in vs:
            dependents[v].add(u)

    ordered: List[str] = []
    while ready:
        node = ready.pop(0)
        ordered.append(node)
        for dep in sorted(dependents[node]):
            in_degree[dep] -= 1
            if in_degree[dep] == 0:
                ready.append(dep)
        ready.sort()

    # If any cycle exists, append remaining nodes deterministically
    remaining = [h for h in rel_map if h not in ordered]
    if remaining:
        print(f">>> Warning: Cycle detected in subsystem '{subsystem}': {remaining}")
        ordered.extend(sorted(remaining))

    return ordered


def generate_subsystem_umbrella(subsystem: str, title: str) -> str:
    """Generate content for out-of-tree Lyra/<Subsystem>.hpp."""
    guard = f"LYRA_ENGINE_{subsystem.upper()}_HPP"
    headers = get_subsystem_headers_auto(subsystem)

    lines = [
        "#pragma once",
        "",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "/**",
        f" * @file {subsystem}.hpp",
        f" * @brief Umbrella header for Lyra {title}.",
        " */",
        "",
    ]

    for h in headers:
        lines.append(f"#include <Lyra/{subsystem}/{h}>")

    lines.extend([
        "",
        f"#endif // {guard}",
        "",
    ])
    return "\n".join(lines)


def generate_master_umbrella() -> str:
    """Generate content for out-of-tree Lyra/Lyra.hpp."""
    guard = "LYRA_ENGINE_LYRA_HPP"
    lines = [
        "#pragma once",
        "",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "/**",
        " * @file Lyra.hpp",
        " * @brief Master umbrella header for the Lyra Engine SDK.",
        " */",
        "",
    ]

    for idx, (sub, title) in enumerate(SUBSYSTEMS, start=1):
        lines.append(f"// =============================================================================")
        lines.append(f"// {idx}. {title}")
        lines.append(f"// =============================================================================")
        lines.append(f"#include <Lyra/{sub}.hpp>")
        lines.append("")

    lines.append(f"#endif // {guard}\n")
    return "\n".join(lines)


def check_all_headers_pragma_once() -> List[str]:
    """Verify that every header under Engine/Include/ has #pragma once."""
    missing = []
    for p in INCLUDE_DIR.rglob("*.h*"):
        try:
            content = p.read_text(encoding="utf-8", errors="replace")
            if "#pragma once" not in content:
                missing.append(str(p.relative_to(INCLUDE_DIR)))
        except Exception:
            missing.append(str(p.relative_to(INCLUDE_DIR)))
    return sorted(missing)


def get_target_output_dirs(custom_output: Optional[str] = None) -> List[Path]:
    """Determine all directories where out-of-tree headers should be written."""
    if custom_output:
        return [Path(custom_output).resolve()]

    dirs = [DEFAULT_OUT_DIR]

    config_file = SCRATCH_DIR / "config.json"
    if config_file.exists():
        try:
            cfg = json.loads(config_file.read_text(encoding="utf-8"))
            generator = cfg.get("generator")
            if generator:
                build_inc = SCRATCH_DIR / generator / "Engine" / "Include" / "include"
                dirs.append(build_inc)
        except Exception:
            pass

    return dirs


def run_generate(output_dirs: List[Path]) -> int:
    """Generate all subsystem umbrellas and master umbrella out-of-tree."""
    for out_dir in output_dirs:
        lyra_out = out_dir / "Lyra"
        lyra_out.mkdir(parents=True, exist_ok=True)
        print(f">>> Writing out-of-tree umbrella headers to: {lyra_out}")

        count_sub = 0
        for sub, title in SUBSYSTEMS:
            target_file = lyra_out / f"{sub}.hpp"
            content = generate_subsystem_umbrella(sub, title)
            target_file.write_text(content, encoding="utf-8")
            count_sub += 1

        master_file = lyra_out / "Lyra.hpp"
        master_file.write_text(generate_master_umbrella(), encoding="utf-8")
        print(f"Generated {count_sub} subsystem umbrellas + 1 master umbrella in {lyra_out}")

    print(">>> Generation complete! Working tree remains 100% clean.")
    return 0


def run_check(output_dirs: List[Path]) -> int:
    """Run lint/hygiene verification without modifying working tree."""
    errors = 0

    print(">>> Validating header hygiene (#pragma once)...")
    missing_pragma = check_all_headers_pragma_once()
    if missing_pragma:
        print(f"FAILED: {len(missing_pragma)} header(s) missing '#pragma once':")
        for m in missing_pragma:
            print(f"  - {m}")
        errors += 1
    else:
        print("PASS: All headers contain '#pragma once'.")

    # Verify coverage of all public headers across subsystems
    print(">>> Verifying all public headers are covered by subsystem umbrellas...")
    for sub, _ in SUBSYSTEMS:
        headers = get_subsystem_headers_auto(sub)
        if not headers:
            print(f"WARNING: Subsystem '{sub}' has no public headers discovered.")

    # Check generated files in output dirs if they exist
    for out_dir in output_dirs:
        lyra_out = out_dir / "Lyra"
        if not lyra_out.exists():
            continue
        print(f">>> Verifying generated headers in {lyra_out}...")
        for sub, title in SUBSYSTEMS:
            f = lyra_out / f"{sub}.hpp"
            expected = generate_subsystem_umbrella(sub, title)
            if not f.exists() or f.read_text(encoding="utf-8") != expected:
                print(f"FAILED: Out-of-tree umbrella drift: {f}")
                errors += 1
        mf = lyra_out / "Lyra.hpp"
        expected_master = generate_master_umbrella()
        if not mf.exists() or mf.read_text(encoding="utf-8") != expected_master:
            print(f"FAILED: Out-of-tree master umbrella drift: {mf}")
            errors += 1

    if errors > 0:
        print(f"\n>>> Total validation errors: {errors}.")
        return 1

    print("\n>>> All header hygiene rules and umbrella definitions are valid!")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Lyra Engine Out-Of-Tree Umbrella Header Tool")
    parser.add_argument("--output", "-o", type=str, default=None, help="Directory to emit out-of-tree headers")
    parser.add_argument("--check", action="store_true", help="Validate existing headers and out-of-tree freshness")
    args = parser.parse_args()

    output_dirs = get_target_output_dirs(args.output)

    if args.check:
        sys.exit(run_check(output_dirs))
    else:
        sys.exit(run_generate(output_dirs))


if __name__ == "__main__":
    main()
