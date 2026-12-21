"""Shared types, constants, and file-discovery helpers for Lyra Engine linter."""

import re
import subprocess
from pathlib import Path
from dataclasses import dataclass
from typing import List, Optional, Set

PROJECT_ROOT = Path(__file__).resolve().parents[3]
SCRIPTS_DIR = Path(__file__).resolve().parent.parent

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
    if rel_path.name in EXCLUDE_FILES or rel_path.name.endswith((".gen.h", ".gen.cpp")):
        return False
    return True

def collect_owned_files(roots: List[str], extensions: Optional[Set[str]] = None) -> List[Path]:
    """Collect owned files under the given repo-relative root directories."""
    if extensions is None:
        extensions = {".h", ".hpp", ".c", ".cpp", ".inl"}
    try:
        cmd = ["git", "ls-files", "--cached", "--others", "--exclude-standard", "--"] + [f"{r}/*" for r in roots]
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
