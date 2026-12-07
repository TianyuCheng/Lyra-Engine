"""Include ordering and transitive stdlib include rules (#146) with --fix support."""

import re
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

from .common import PROJECT_ROOT, Diagnostic, is_suppressed

RE_INCLUDE = re.compile(r'^\s*#include\s+([<"][^>"]+[>"])')
RE_IF_START = re.compile(r'^\s*#\s*(if|ifdef|ifndef)\b')
RE_IFNDEF = re.compile(r'^\s*#\s*ifndef\s+([A-Za-z_][A-Za-z0-9_]*)\s*$')
RE_DEFINE = re.compile(r'^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\b')
RE_IF_END = re.compile(r'^\s*#\s*endif\b')

def _detect_header_guard(lines: List[str]) -> Optional[int]:
    """Return 0-based line index of an outer #ifndef GUARD / #define GUARD if present."""
    for i, line in enumerate(lines[:10]):
        m = RE_IFNDEF.match(line)
        if m:
            macro = m.group(1)
            for j in range(i + 1, min(i + 4, len(lines))):
                dm = RE_DEFINE.match(lines[j])
                if dm and dm.group(1) == macro:
                    return i
            return None
        s = line.strip()
        if s and not s.startswith("//") and not s.startswith("/*") and not s.startswith("*") and s != "#pragma once":
            return None
    return None

def _iter_unguarded_lines(lines: List[str]):
    """Yield (1-based line_num, line, is_cond_boundary) outside #if/#ifdef blocks (ignoring outer header guard)."""
    guard_line = _detect_header_guard(lines)
    cond_depth = 0
    in_guard = False
    for idx, line in enumerate(lines, start=1):
        if guard_line is not None and (idx - 1) == guard_line:
            in_guard = True
            continue
        if RE_IF_START.match(line):
            cond_depth += 1
            yield idx, line, True
            continue
        if RE_IF_END.match(line):
            if cond_depth > 0:
                cond_depth -= 1
                yield idx, line, True
            elif in_guard:
                in_guard = False
            continue
        if cond_depth == 0:
            yield idx, line, False

def build_transitive_stdlib_map() -> Tuple[Dict[str, Path], Dict[str, Set[str]]]:
    """Map each project header (e.g. 'Lyra/Utilities/Path.h') to its unguarded transitive non-project includes."""
    proj_headers: Dict[str, Path] = {}
    for base in ("Engine/Include", "Scratch/generated/include"):
        bpath = PROJECT_ROOT / base
        if not bpath.is_dir():
            continue
        for p in bpath.rglob("*"):
            if p.is_file() and p.suffix in {".h", ".hpp", ".inl"}:
                rel = p.relative_to(bpath).as_posix()
                proj_headers.setdefault(rel, p)

    direct_incs: Dict[str, List[str]] = {}
    for rel, full in proj_headers.items():
        incs: List[str] = []
        lines = full.read_text(encoding="utf-8", errors="replace").splitlines()
        for _, line, is_boundary in _iter_unguarded_lines(lines):
            if is_boundary:
                continue
            m = RE_INCLUDE.match(line)
            if m:
                incs.append(m.group(1)[1:-1])
        direct_incs[rel] = incs

    memo: Dict[str, Set[str]] = {}

    def resolve(hdr: str, visiting: Optional[Set[str]] = None) -> Set[str]:
        if hdr in memo:
            return memo[hdr]
        if visiting is None:
            visiting = set()
        if hdr in visiting:
            return set()
        visiting.add(hdr)
        res: Set[str] = set()
        for inc in direct_incs.get(hdr, []):
            if inc in proj_headers:
                res |= resolve(inc, visiting)
            else:
                res.add(inc)
        visiting.remove(hdr)
        memo[hdr] = res
        return res

    for rel in proj_headers:
        resolve(rel)

    return proj_headers, memo


def build_umbrella_coverage_map() -> Dict[str, Set[str]]:
    """Map each subsystem name (e.g. 'Graphics') to headers re-exported by its generated .hpp umbrella."""
    coverage: Dict[str, Set[str]] = {}
    gen_dir = PROJECT_ROOT / "Scratch" / "generated" / "include" / "Lyra"
    if not gen_dir.is_dir():
        return coverage
    for p in gen_dir.glob("*.hpp"):
        if p.name == "Lyra.hpp":
            continue
        incs: Set[str] = set()
        for line in p.read_text(encoding="utf-8", errors="replace").splitlines():
            m = RE_INCLUDE.match(line)
            if m:
                incs.add(m.group(1)[1:-1])
        coverage[p.stem] = incs
    return coverage

def _include_sort_key(line: str) -> Tuple[int, str]:
    s = line.strip()
    return (len(s), s.lower())

def check_include_rules(
    rel_path: Path,
    lines: List[str],
    proj_headers: Dict[str, Path],
    trans_map: Dict[str, Set[str]],
    fix: bool = False,
    umbrella_map: Optional[Dict[str, Set[str]]] = None,
) -> Tuple[List[Diagnostic], List[str], bool]:
    """Check (and optionally auto-fix) Rule #146 include ordering, transitive stdlib includes, and #133.1 umbrellas."""
    diags: List[Diagnostic] = []
    s_path = rel_path.as_posix()

    blocks: List[List[Tuple[int, str, str, str]]] = []
    cur: List[Tuple[int, str, str, str]] = []
    unguarded_incs: List[Tuple[int, str, str, str]] = []

    for idx, line, is_boundary in _iter_unguarded_lines(lines):
        if is_boundary:
            if cur:
                blocks.append(cur)
                cur = []
            continue
        m = RE_INCLUDE.match(line)
        if m:
            inc = m.group(1)
            inner = inc[1:-1]
            entry = (idx, line, inc, inner)
            cur.append(entry)
            unguarded_incs.append(entry)
        else:
            if cur:
                blocks.append(cur)
                cur = []
    if cur:
        blocks.append(cur)

    new_lines = list(lines)
    changed = False
    remove_lines: Set[int] = set()
    replaced_lines: Dict[int, str] = {}

    # #133.1: Prefer subsystem umbrella <Lyra/Sub.hpp> over covered granular includes in Modules/ .cpp
    if s_path.startswith("Modules/") and rel_path.suffix == ".cpp" and umbrella_map:
        existing_umbrellas: Set[str] = {
            inner
            for _, _, _, inner in unguarded_incs
            if inner.startswith("Lyra/") and inner.endswith(".hpp") and "/" not in inner[5:]
        }
        umb_rule = "prefer-subsystem-umbrella"
        for idx, raw_line, inc, inner in unguarded_incs:
            if inner.startswith("Lyra/") and "/" in inner[5:] and not inner.startswith("Lyra/Utilities/"):
                sub = inner.split("/")[1]
                if inner in umbrella_map.get(sub, set()) and not is_suppressed(raw_line, umb_rule):
                    umb = f"Lyra/{sub}.hpp"
                    if fix:
                        if umb not in existing_umbrellas:
                            existing_umbrellas.add(umb)
                            rep = f"#include <{umb}>"
                            new_lines[idx - 1] = rep
                            replaced_lines[idx] = rep
                        else:
                            remove_lines.add(idx)
                        changed = True
                    else:
                        diags.append(Diagnostic("warning", umb_rule, s_path, idx, f"Prefer subsystem umbrella <{umb}> over granular {inc} in Modules/ .cpp (Rule #133)."))

    # #146.3: Detect redundant direct C++ stdlib includes (skip Utilities/ foundation headers)
    if not s_path.startswith("Engine/Include/Lyra/Utilities/"):
        proj_in_file = [inner for _, _, _, inner in unguarded_incs if inner in proj_headers]
        trans_from_proj: Set[str] = set()
        for ph in proj_in_file:
            trans_from_proj |= trans_map.get(ph, set())

        rule = "redundant-stdlib-include"
        for idx, raw_line, inc, inner in unguarded_incs:
            if inc.startswith("<") and inner not in proj_headers and inner in trans_from_proj:
                if not is_suppressed(raw_line, rule):
                    providers = [ph for ph in proj_in_file if inner in trans_map.get(ph, set())]
                    prov_str = ", ".join(providers[:2])
                    if fix:
                        remove_lines.add(idx)
                    else:
                        diags.append(Diagnostic("warning", rule, s_path, idx, f"Redundant stdlib include {inc}; already provided transitively by {prov_str} (Rule #146)."))

    # #146.2: Check / fix include ordering within each contiguous unguarded block
    order_rule = "include-order"

    for blk in blocks:
        kept = [
            (idx, replaced_lines.get(idx, raw_line))
            for idx, raw_line, _, _ in blk
            if idx not in remove_lines
        ]
        if len(kept) != len(blk):
            changed = True

        if len(kept) > 1:
            sorted_kept = sorted(kept, key=lambda item: _include_sort_key(item[1]))
            if [item[1] for item in kept] != [item[1] for item in sorted_kept]:
                suppressed = any(is_suppressed(raw_line, order_rule) for _, raw_line in kept)
                if not suppressed:
                    if fix:
                        # Write sorted lines into the kept slots, and mark removed slots for deletion
                        for (slot_idx, _), (_, sorted_line) in zip(kept, sorted_kept):
                            new_lines[slot_idx - 1] = sorted_line
                        changed = True
                    else:
                        for i in range(len(kept) - 1):
                            idx1, l1 = kept[i]
                            _, l2 = kept[i + 1]
                            if _include_sort_key(l1) > _include_sort_key(l2):
                                diags.append(Diagnostic("warning", order_rule, s_path, idx1, f"Includes not ordered by length/alphabetically: '{l1.strip()}' before '{l2.strip()}' (Rule #146)."))
                                break

    if fix and remove_lines:
        new_lines = [line for i, line in enumerate(new_lines, start=1) if i not in remove_lines]
        changed = True

    return diags, new_lines, changed
