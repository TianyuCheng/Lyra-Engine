"""Configuration, metadata, and environment helpers for Lyra TestKit."""

import os
import json
import threading
import functools
import subprocess

TIER_ORDER = (
    ("primitive", "Primitive"),
    ("subsystem", "Subsystem"),
    ("effects", "Effects"),
    ("gi", "GI"),
    ("forward", "Forward"),
    ("deferred", "Deferred"),
    ("gpudriven", "GPU-Driven"),
    ("pathtracer", "PathTracer"),
)

_TIER_MAP = {tier_id: idx for idx, (tier_id, _) in enumerate(TIER_ORDER)}
_TIER_LABELS = {tier_id: label for tier_id, label in TIER_ORDER}

_TIER_ALIASES = {
    "primitives": "primitive",
    "core": "primitive",
    "usecase": "subsystem",
    "use_case": "subsystem",
    "usecases": "subsystem",
    "subsystems": "subsystem",
    "effect": "effects",
    "postprocess": "effects",
    "postprocessing": "effects",
    "landscape": "effects",
    "terrain": "effects",
    "environment": "effects",
    "volumetrics": "effects",
    "global_illumination": "gi",
    "lighting": "gi",
    "forward_renderer": "forward",
    "deferred_renderer": "deferred",
    "gpudriven_renderer": "gpudriven",
    "gpu_driven": "gpudriven",
    "path_tracer": "pathtracer",
    "renderer": "forward",
    "renderers": "forward",
}

def format_tier_label(tier_name):
    """Return human-readable display label for a tier identifier."""
    return _TIER_LABELS.get(str(tier_name).lower(), str(tier_name).capitalize())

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
    ("path_tracer", "Path Tracing"),
    ("ocean", "Specialized Renderers"),
    ("volumetric_", "Specialized Renderers"),
    ("gaussian_splat", "Specialized Renderers"),
    ("voxel_gi", "Global Illumination"),
    ("surfel_gi", "Global Illumination"),
    ("ddgi", "Global Illumination"),
    ("ssgi", "Global Illumination"),
    ("skinning_", "Geometry & Skinning"),
    ("gpu_sort", "Compute Algorithms"),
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
    (tier_int, order, category/aspect, complexity, test_name).
    """
    tier_int, complexity, _, cfg_aspect = get_test_metadata(test_name, git_root)
    aspect_name = infer_test_aspect(test_name, cfg_aspect)
    data = load_test_config(test_name, git_root)
    order_val = data.get("order", 0)
    try:
        order_num = float(order_val)
    except (ValueError, TypeError):
        order_num = 0.0
    return (tier_int, order_num, aspect_name, complexity, test_name)

def load_test_config(test_name, git_root):
    """Load and cache Tests/rhi/<test_name>/config.json as a dict (empty dict if missing/invalid)."""
    key = (git_root, test_name)
    with _CONFIG_CACHE_LOCK:
        if key in _CONFIG_CACHE:
            return _CONFIG_CACHE[key]

    cfg_path = os.path.join(git_root, "Tests", "rhi", test_name, "config.json")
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
    Supports 8 tiers: primitive (0), subsystem (1), effects (2), gi (3),
    forward (4), deferred (5), gpudriven (6), pathtracer (7).
    """
    data = load_test_config(test_name, git_root)
    tier_int, tier_name = 0, "primitive"
    complexity = 0.0
    aspect_str = None

    tier_val = data.get("tier")
    if tier_val is not None:
        if isinstance(tier_val, int):
            idx = max(0, min(len(TIER_ORDER) - 1, tier_val))
            tier_int = idx
            tier_name = TIER_ORDER[idx][0]
        else:
            tier_str = str(tier_val).strip().lower()
            canonical = _TIER_ALIASES.get(tier_str, tier_str)
            if canonical in _TIER_MAP:
                tier_int = _TIER_MAP[canonical]
                tier_name = canonical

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

DEFAULT_PIXEL_TOLERANCE = 2
DEFAULT_MISMATCH_THRESHOLD = 1.0
DEFAULT_RMSE_THRESHOLD = 2.0

def is_test_long_for_backend(test_name, backend, git_root):
    """Return True if Tests/rhi/<test_name>/config.json marks this backend as a long test."""
    data = load_test_config(test_name, git_root)
    long_val = data.get("long")
    if long_val is True:
        return True
    if isinstance(long_val, list):
        return backend.lower() in [str(b).strip().lower() for b in long_val]
    if isinstance(long_val, str):
        return backend.lower() == long_val.strip().lower()
    return False

def get_test_long_info(test_name, git_root):
    """Return (is_long_any, long_desc) for display in the test card."""
    data = load_test_config(test_name, git_root)
    long_val = data.get("long")
    if long_val is True:
        return True, "all"
    if isinstance(long_val, list) and long_val:
        return True, ", ".join(str(b).strip() for b in long_val)
    if isinstance(long_val, str) and long_val:
        return True, long_val.strip()
    return False, None

def get_test_thresholds(
    test_name,
    git_root,
    default_pixel_tol=DEFAULT_PIXEL_TOLERANCE,
    default_mismatch_pct=DEFAULT_MISMATCH_THRESHOLD,
    default_rmse=DEFAULT_RMSE_THRESHOLD,
):
    """Return (pixel_tolerance, mismatch_threshold, rmse_threshold) with per-test overrides."""
    data = load_test_config(test_name, git_root)
    return (
        data.get("pixel_tolerance", default_pixel_tol),
        data.get("mismatch_threshold", default_mismatch_pct),
        data.get("rmse_threshold", default_rmse),
    )
