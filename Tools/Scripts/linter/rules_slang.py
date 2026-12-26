"""Unified Slang shader authoring rules (#36)."""

import re
from pathlib import Path
from typing import List

from .common import PROJECT_ROOT, Diagnostic, is_suppressed

RE_VK_ATTR = re.compile(r"\[\[vk::[^\]]+\]\]")
RE_REGISTER_ATTR = re.compile(r":\s*register\s*\(\s*[a-zA-Z]\d+(?:\s*,\s*space\d+)?\s*\)")


def check_slang_file(rel_path: Path) -> List[Diagnostic]:
    """Check a .slang file for forbidden backend-specific attributes (Rule #36)."""
    diags: List[Diagnostic] = []
    s_path = rel_path.as_posix()
    lines = (PROJECT_ROOT / rel_path).read_text(encoding="utf-8", errors="ignore").splitlines()

    for idx, line in enumerate(lines, start=1):
        stripped = line.strip()
        if not stripped or stripped.startswith("//") or stripped.startswith("/*") or stripped.startswith("*"):
            continue

        if RE_VK_ATTR.search(line):
            rule = "no-backend-shader-attr"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("error", rule, s_path, idx, "Avoid backend-specific [[vk::...]] attributes in .slang; use [[lyra::...]] (Rule #36)."))

        if RE_REGISTER_ATTR.search(line):
            rule = "no-backend-shader-register"
            if not is_suppressed(line, rule):
                diags.append(Diagnostic("error", rule, s_path, idx, "Avoid backend-specific register(...) bindings in .slang; use [[lyra::binding()]] (Rule #36)."))

    return diags
