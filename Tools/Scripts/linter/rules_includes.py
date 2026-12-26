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

INCLUDE_SUBSYSTEM_GROUP_MIN = 3


def _include_sort_key(line: str) -> Tuple[int, str]:
    s = line.strip()
    return (len(s), s.lower())


def _lyra_subsystem_of(inner: str) -> Optional[str]:
    """Return subsystem name for 'Lyra/<Subsystem>/...', or None otherwise."""
    if not inner.startswith("Lyra/"):
        return None
    rest = inner[5:]
    if "/" not in rest:
        return None
    return rest.split("/", 1)[0]


def _group_lyra_includes_option_b(entries: List[str]) -> List[List[str]]:
    """Group 'Lyra/<Sub>/...' includes using Option B (subsystems with >= MIN get own block)."""
    by_sub: Dict[str, List[str]] = {}
    for line in entries:
        m = RE_INCLUDE.match(line)
        inner = m.group(1)[1:-1] if m else ""
        sub = _lyra_subsystem_of(inner)
        if sub is None:
            continue
        by_sub.setdefault(sub, []).append(line)

    misc: List[str] = []
    groups: List[Tuple[str, List[str]]] = []
    for sub in sorted(by_sub.keys()):
        items = sorted(by_sub[sub], key=_include_sort_key)
        if len(items) >= INCLUDE_SUBSYSTEM_GROUP_MIN:
            groups.append((sub, items))
        else:
            misc.extend(items)

    result: List[List[str]] = []
    if misc:
        result.append(sorted(misc, key=_include_sort_key))
    for _, items in groups:
        result.append(items)
    return result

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

    # #146.2: Check / fix include ordering (Option B subsystem grouping + length sort)
    order_rule = "include-order"
    group_rule = "include-subsystem-group"

    # Build contiguous Lyra/<Subsystem>/... sections separated only by blank lines
    def _is_lyra_sub_block(blk: List[Tuple[int, str, str, str]]) -> bool:
        kept_in = [
            replaced_lines.get(idx, raw_line)
            for idx, raw_line, _, _ in blk
            if idx not in remove_lines
        ]
        if not kept_in:
            return False
        for l in kept_in:
            m = RE_INCLUDE.match(l)
            if not m or _lyra_subsystem_of(m.group(1)[1:-1]) is None:
                return False
        return True

    def _only_blank_between(end_idx: int, start_idx: int) -> bool:
        return all(not lines[i - 1].strip() for i in range(end_idx + 1, start_idx))

    sections: List[List[List[Tuple[int, str, str, str]]]] = []
    for blk in blocks:
        if (
            sections
            and _is_lyra_sub_block(blk)
            and _is_lyra_sub_block(sections[-1][-1])
            and _only_blank_between(sections[-1][-1][-1][0], blk[0][0])
        ):
            sections[-1].append(blk)
        else:
            sections.append([blk])

    span_replacements: List[Tuple[int, int, List[str]]] = []
    handled_blocks: Set[int] = set()

    for sec in sections:
        if not _is_lyra_sub_block(sec[0]):
            continue
        sec_kept_blocks: List[List[str]] = []
        sec_raw_lines: List[str] = []
        for blk in sec:
            kb = [
                replaced_lines.get(idx, raw_line)
                for idx, raw_line, _, _ in blk
                if idx not in remove_lines
            ]
            if len(kb) != len(blk):
                changed = True
            if kb:
                sec_kept_blocks.append(kb)
                sec_raw_lines.extend(raw for _, raw, _, _ in blk)

        flat_kept = [l for kb in sec_kept_blocks for l in kb]
        if len(flat_kept) < 2:
            continue

        expected_blocks = _group_lyra_includes_option_b(flat_kept)
        if sec_kept_blocks != expected_blocks:
            suppressed = any(is_suppressed(raw, group_rule) or is_suppressed(raw, order_rule) for raw in sec_raw_lines)
            if not suppressed:
                if fix:
                    start_line = sec[0][0][0]
                    end_line = sec[-1][-1][0]
                    rendered: List[str] = []
                    for gi, grp in enumerate(expected_blocks):
                        if gi > 0:
                            rendered.append("")
                        rendered.extend(grp)
                    span_replacements.append((start_line, end_line, rendered))
                    for blk in sec:
                        handled_blocks.add(blk[0][0])
                    changed = True
                else:
                    # Only emit group warning if multiple blocks/subsystems need regrouping;
                    # otherwise let include-order handle a single-block length mismatch.
                    if len(expected_blocks) > 1 or len(sec_kept_blocks) > 1:
                        diags.append(Diagnostic(
                            "warning", group_rule, s_path, sec[0][0][0],
                            f"Group Lyra/<Subsystem> includes with >= {INCLUDE_SUBSYSTEM_GROUP_MIN} headers into their own blank-line-separated block, sorted by length (Option B)."
                        ))
                        for blk in sec:
                            handled_blocks.add(blk[0][0])

    for blk in blocks:
        if blk[0][0] in handled_blocks:
            continue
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

    if fix and span_replacements:
        for start_line, end_line, rendered in sorted(span_replacements, key=lambda x: x[0], reverse=True):
            new_lines[start_line - 1:end_line] = rendered
            remove_lines = {ln for ln in remove_lines if not (start_line <= ln <= end_line)}
        changed = True

    if fix and remove_lines:
        new_lines = [line for i, line in enumerate(new_lines, start=1) if i not in remove_lines]
        changed = True

    return diags, new_lines, changed
