"""Configuration, metadata, and environment helpers for Lyra TestKit."""

import os
import json
import threading
import functools
import subprocess

_ASPECT_PREFIX_RULES = (
    ("pipeline_", "Pipeline & Geometry"),
    ("raster_", "Rasterizer & State"),
    ("depth_", "Depth & Stencil"),
    ("texture_", "Textures & Samplers"),
    ("binding_", "Textures & Samplers"),
    ("render_target_", "Render Targets"),
    ("compute_", "Compute Pipeline"),
    ("ray_tracing", "Ray Tracing"),
    ("frame_graph", "Frame Graph"),
    ("resource_table", "Resource Table"),
    ("postprocess_", "Post-Processing"),
    ("shading_", "Materials & Environment"),
    ("atmosphere", "Materials & Environment"),
    ("forward_renderer", "Scene Renderers"),
    ("deferred_renderer", "Scene Renderers"),
    ("gpudriven_renderer", "Scene Renderers"),
    ("path_tracer", "Scene Renderers"),
    ("ocean", "Specialized Renderers"),
    ("volumetric_", "Specialized Renderers"),
    ("ui_", "UI System"),
)

_CONFIG_CACHE_LOCK = threading.Lock()
_CONFIG_CACHE = {}

def find_git_root(start_path=None):
    """Locate the repository root by walking upward for a .git entry."""
    candidates = [start_path or os.getcwd(), os.path.dirname(os.path.abspath(__file__))]
    for base in candidates:
        current_path = os.path.abspath(base)
        while True:
            if os.path.exists(os.path.join(current_path, ".git")):
                return current_path
            parent_path = os.path.dirname(current_path)
            if parent_path == current_path:
                break
            current_path = parent_path
    return None

@functools.lru_cache(maxsize=1)
def check_vulkan_info():
    """Return True if vulkaninfo --summary succeeds (cached for process lifetime)."""
    try:
        subprocess.check_output(
            ["vulkaninfo", "--summary"],
            stderr=subprocess.STDOUT,
            timeout=10,
        )
        return True
    except Exception:
        return False

def infer_test_aspect(test_name, cfg_aspect=None):
    """Return aspect/category from config.json or infer from test name prefix."""
    if cfg_aspect:
        return cfg_aspect
    for prefix, aspect in _ASPECT_PREFIX_RULES:
        if test_name.startswith(prefix):
            return aspect
    return "Rendering"

def get_test_sort_key(test_name, git_root):
    """
    Natural sort key derived from Tests/<test_name>/config.json:
    (tier_int, order, complexity, test_name).
    """
    tier_int, complexity, _, _ = get_test_metadata(test_name, git_root)
    data = load_test_config(test_name, git_root)
    order_val = data.get("order", 0)
    try:
        order_num = float(order_val)
    except (ValueError, TypeError):
        order_num = 0.0
    return (tier_int, order_num, complexity, test_name)

def load_test_config(test_name, git_root):
    """Load and cache Tests/<test_name>/config.json as a dict (empty dict if missing/invalid)."""
    key = (git_root, test_name)
    with _CONFIG_CACHE_LOCK:
        if key in _CONFIG_CACHE:
            return _CONFIG_CACHE[key]

    cfg_path = os.path.join(git_root, "Tests", test_name, "config.json")
    data = {}
    if os.path.exists(cfg_path):
        try:
            with open(cfg_path, "r", encoding="utf-8") as f:
                loaded = json.load(f)
                if isinstance(loaded, dict):
                    data = loaded
        except Exception:
            pass

    with _CONFIG_CACHE_LOCK:
        _CONFIG_CACHE.setdefault(key, data)
        return _CONFIG_CACHE[key]

def get_test_metadata(test_name, git_root):
    """
    Return (tier_int, complexity_float, tier_name, aspect_str) for a test.
    tier 0 -> "primitive" (default), tier 1 -> "usecase", tier 2 -> "renderer".
    """
    data = load_test_config(test_name, git_root)
    tier_int, tier_name = 0, "primitive"
    complexity = 0.0
    aspect_str = None

    tier_val = data.get("tier")
    if tier_val is not None:
        if isinstance(tier_val, int):
            tier_int = tier_val
            if tier_int >= 2:
                tier_name = "renderer"
            elif tier_int > 0:
                tier_name = "usecase"
            else:
                tier_name = "primitive"
        else:
            tier_str = str(tier_val).strip().lower()
            if tier_str in ("renderer", "renderers"):
                tier_int, tier_name = 2, "renderer"
            elif tier_str in ("usecase", "use_case", "usecases"):
                tier_int, tier_name = 1, "usecase"
            elif tier_str in ("primitive", "primitives", "core"):
                tier_int, tier_name = 0, "primitive"

    comp_val = data.get("complexity")
    if comp_val is not None:
        try:
            complexity = max(0.0, min(1.0, float(comp_val)))
        except (ValueError, TypeError):
            pass

    if isinstance(data.get("category"), str):
        aspect_str = data["category"]
    elif isinstance(data.get("aspect"), str):
        aspect_str = data["aspect"]

    return tier_int, complexity, tier_name, aspect_str

def is_test_expensive_for_backend(test_name, backend, git_root):
    """Return True if Tests/<test_name>/config.json marks this backend as expensive."""
    data = load_test_config(test_name, git_root)
    exp_val = data.get("expensive") if "expensive" in data else data.get("long")
    if exp_val is True:
        return True
    if isinstance(exp_val, list):
        return backend.lower() in [str(b).strip().lower() for b in exp_val]
    if isinstance(exp_val, str):
        return backend.lower() == exp_val.strip().lower()
    return False

def get_test_expensive_info(test_name, git_root):
    """Return (is_expensive_any, expensive_desc) for display in the test card."""
    data = load_test_config(test_name, git_root)
    exp_val = data.get("expensive") if "expensive" in data else data.get("long")
    if exp_val is True:
        return True, "all"
    if isinstance(exp_val, list) and exp_val:
        return True, ", ".join(str(b).strip() for b in exp_val)
    if isinstance(exp_val, str) and exp_val:
        return True, exp_val.strip()
    return False, None

def get_test_thresholds(test_name, git_root, default_pixel_tol, default_mismatch_pct, default_rmse):
    """Return (pixel_tolerance, mismatch_threshold, rmse_threshold) with per-test overrides."""
    data = load_test_config(test_name, git_root)
    return (
        data.get("pixel_tolerance", default_pixel_tol),
        data.get("mismatch_threshold", default_mismatch_pct),
        data.get("rmse_threshold", default_rmse),
    )
