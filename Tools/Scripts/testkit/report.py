"""HTML and JSON report generation for Lyra TestKit."""

import os
import copy
import html
import json
import base64
import platform
import datetime

from .config import (
    TIER_ORDER,
    check_vulkan_info,
    find_git_root,
    format_tier_label,
    get_test_expensive_info,
    get_test_metadata,
    infer_test_aspect,
)

def _snapshot_results(results, results_lock=None):
    if results_lock is not None:
        with results_lock:
            return copy.deepcopy(results)
    return copy.deepcopy(results)

def _get_backend_sequence():
    sequence = ["reference", "softgpu"]
    os_name = platform.system()
    if os_name == "Windows":
        sequence.append("d3d12")
    if os_name == "Darwin":
        sequence.append("metal")
    if check_vulkan_info():
        sequence.append("vulkan")
    return sequence

def _compute_counts(results):
    total_checks = 0
    completed_checks = 0
    passed_checks = 0
    skipped_checks = 0
    failed_checks = 0

    for _, buckets in results.items():
        avail = buckets.get("_available_backends")
        metrics_dict = buckets.get("_metrics", {})
        total_checks += len(avail) if avail is not None else len(metrics_dict)
        for _, m in metrics_dict.items():
            completed_checks += 1
            if m.get("skipped", False):
                skipped_checks += 1
            elif m.get("passed", False):
                passed_checks += 1
            else:
                failed_checks += 1

    return total_checks, completed_checks, passed_checks, skipped_checks, failed_checks

def generate_results_json(args, results, unit_passed=True, finished=True, results_lock=None):
    """Generate a structured, machine-readable results.json for CI/CD pipelines."""
    snap = _snapshot_results(results, results_lock)
    total_checks, _, passed_checks, skipped_checks, failed_checks = _compute_counts(snap)

    test_data = {}
    for test_name, buckets in snap.items():
        test_data[test_name] = {}
        metrics_map = buckets.get("_metrics", {})
        for backend, m in metrics_map.items():
            img_path = buckets.get(backend)
            diff_path = buckets.get(f"{backend}_diff")
            test_data[test_name][backend] = {
                "passed": bool(m.get("passed", False)),
                "skipped": bool(m.get("skipped", False)),
                "skip_reason": m.get("skip_reason"),
                "error": m.get("error"),
                "duration": round(m.get("duration", 0.0), 3),
                "rmse": m.get("rmse", 0.0),
                "mismatch_pct": m.get("mismatch_pct", 0.0),
                "diff_pixels": m.get("diff_pixels", 0),
                "total_pixels": m.get("total_pixels", 0),
                "max_diff": m.get("max_diff", 0),
                "image": os.path.relpath(img_path, args.directory) if img_path and os.path.exists(img_path) else None,
                "diff": os.path.relpath(diff_path, args.directory) if diff_path and os.path.exists(diff_path) else None,
            }

    overall_passed = (failed_checks == 0) and unit_passed
    summary = {
        "timestamp": datetime.datetime.now().isoformat(),
        "platform": platform.system(),
        "machine": platform.machine(),
        "finished": finished,
        "overall_passed": overall_passed,
        "unit_tests_passed": unit_passed,
        "total_checks": total_checks,
        "passed_checks": passed_checks,
        "skipped_checks": skipped_checks,
        "failed_checks": failed_checks,
        "tests": test_data,
    }

    path = os.path.join(args.directory, "results.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2)
    return path, summary

def _js_attr_arg(value):
    """Encode a Python value safely for use inside an HTML onclick='fn(...)' attribute."""
    return html.escape(json.dumps(value), quote=True)

def _static_rel_uri(target_path, base_dir):
    return os.path.relpath(os.path.abspath(target_path), os.path.abspath(base_dir)).replace(os.sep, "/")

_HTML_CSS = """
        :root {
            --bg: #282c34;
            --surface: #21252b;
            --surface-low: #181a1f;
            --surface-high: #2c313a;
            --text: #abb2bf;
            --text-muted: #5c6370;
            --accent: #61afef;
            --accent-glow: rgba(97, 175, 239, 0.3);
            --border: #3e4451;
            --success: #98c379;
            --warning: #e5c07b;
            --error: #e06c75;
            --font-main: 'Inter', -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif;
            --font-code: 'Roboto Mono', ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
        }
        * { box-sizing: border-box; }
        body {
            background-color: var(--bg);
            color: var(--text);
            font-family: var(--font-main);
            margin: 0;
            padding: 0;
            line-height: 1.6;
        }
        .container {
            max-width: 98%;
            margin: 0 auto;
            padding: 0 3rem 2rem 3rem;
        }
        header {
            position: sticky;
            top: 0;
            z-index: 1000;
            background-color: var(--bg);
            display: flex;
            flex-direction: column;
            gap: 1.25rem;
            border-bottom: 2px solid var(--border);
            padding-top: 1.5rem;
            padding-bottom: 1.25rem;
            margin-bottom: 1.5rem;
        }
        .header-top {
            display: flex;
            justify-content: space-between;
            align-items: flex-end;
            gap: 1.5rem;
        }
        .brand {
            display: flex;
            flex-direction: column;
        }
        h1 {
            margin: 0;
            font-size: 2rem;
            font-weight: 700;
            letter-spacing: -0.05rem;
            color: var(--accent);
            text-transform: uppercase;
        }
        .subtitle {
            color: var(--text-muted);
            font-size: 0.9rem;
            margin-top: 0.2rem;
        }
        .header-right {
            display: flex;
            align-items: flex-end;
            gap: 2rem;
            flex-wrap: wrap;
            justify-content: flex-end;
        }
        .summary {
            display: flex;
            gap: 2rem;
            flex-wrap: wrap;
        }
        .stat {
            display: flex;
            flex-direction: column;
            align-items: flex-end;
        }
        .stat-label { font-size: 0.7rem; text-transform: uppercase; color: var(--text-muted); font-weight: 600; }
        .stat-value { font-family: var(--font-code); font-size: 1.1rem; color: var(--text); }
        .stat-badge {
            font-weight: 700;
            font-size: 1.1rem;
            font-family: var(--font-code);
            transition: color 0.3s;
        }
        .stat-running {
            color: var(--accent);
            animation: pulse 1.2s infinite ease-in-out;
        }
        .stat-passed { color: var(--success); }
        .stat-failed { color: var(--error); }

        .toolbar {
            display: flex;
            justify-content: space-between;
            align-items: center;
            margin-bottom: 0;
            gap: 1rem;
            flex-wrap: wrap;
        }
        .filter-group {
            display: flex;
            align-items: center;
            gap: 0.65rem;
        }
        .filter-btn {
            display: inline-flex;
            align-items: center;
            gap: 0.45rem;
            padding: 0.45rem 0.9rem;
            background-color: var(--surface);
            color: var(--text);
            border: 1px solid var(--border);
            border-radius: 6px;
            font-family: var(--font-code);
            font-size: 0.8rem;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s;
        }
        .filter-btn:hover {
            border-color: var(--accent);
            color: var(--accent);
        }
        .filter-btn.active {
            background-color: rgba(224, 108, 117, 0.18);
            border-color: var(--error);
            color: var(--error);
        }
        .filter-count {
            display: inline-block;
            padding: 0.05rem 0.4rem;
            border-radius: 999px;
            background: var(--surface-low);
            border: 1px solid var(--border);
            font-size: 0.72rem;
        }
        .filter-btn.active .filter-count {
            border-color: rgba(224, 108, 117, 0.5);
        }
        .tier-filter-group {
            display: flex;
            align-items: center;
            gap: 0.45rem;
            flex-wrap: wrap;
        }
        .tier-filter-btn {
            display: inline-flex;
            align-items: center;
            gap: 0.4rem;
            padding: 0.4rem 0.8rem;
            background-color: var(--surface);
            color: var(--text-muted);
            border: 1px solid var(--border);
            border-radius: 999px;
            font-family: var(--font-code);
            font-size: 0.76rem;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s;
        }
        .tier-filter-btn:hover {
            border-color: var(--accent);
            color: var(--text);
        }
        .tier-filter-btn.active {
            background-color: rgba(97, 175, 239, 0.16);
            border-color: var(--accent);
            color: var(--accent);
        }
        .tier-filter-btn[data-tier="subsystem"].active {
            background-color: rgba(86, 182, 194, 0.16);
            border-color: #56b6c2;
            color: #56b6c2;
        }
        .tier-filter-btn[data-tier="effects"].active {
            background-color: rgba(229, 192, 123, 0.16);
            border-color: var(--warning);
            color: var(--warning);
        }
        .tier-filter-btn[data-tier="gi"].active {
            background-color: rgba(152, 195, 121, 0.16);
            border-color: #98c379;
            color: #98c379;
        }
        .tier-filter-btn[data-tier="forward"].active,
        .tier-filter-btn[data-tier="deferred"].active,
        .tier-filter-btn[data-tier="gpudriven"].active,
        .tier-filter-btn[data-tier="pathtracer"].active {
            background-color: rgba(198, 120, 221, 0.16);
            border-color: #c678dd;
            color: #c678dd;
        }
        .tier-filter-btn.active .filter-count {
            border-color: currentColor;
            color: inherit;
        }
        tr.group-header-row td {
            background-color: var(--surface-low);
            padding: 0.6rem 0.9rem;
            border-bottom: 1px solid var(--border);
            border-top: 1px solid var(--border);
        }
        tr.group-header-row:hover td {
            background-color: var(--surface-low);
        }
        .group-header-cell {
            display: flex;
            align-items: center;
            gap: 0.65rem;
            font-family: var(--font-code);
        }
        .group-title {
            font-size: 0.82rem;
            font-weight: 700;
            color: var(--text);
            letter-spacing: 0.02em;
        }
        .group-tier-badge {
            display: inline-block;
            padding: 0.12rem 0.5rem;
            border-radius: 999px;
            font-size: 0.68rem;
            font-weight: 700;
            text-transform: uppercase;
            border: 1px solid var(--border);
        }
        .group-tier-badge.primitive {
            color: var(--accent);
            background: rgba(97, 175, 239, 0.12);
            border-color: rgba(97, 175, 239, 0.35);
        }
        .group-tier-badge.subsystem {
            color: #56b6c2;
            background: rgba(86, 182, 194, 0.12);
            border-color: rgba(86, 182, 194, 0.35);
        }
        .group-tier-badge.effects {
            color: var(--warning);
            background: rgba(229, 192, 123, 0.12);
            border-color: rgba(229, 192, 123, 0.35);
        }
        .group-tier-badge.gi {
            color: #98c379;
            background: rgba(152, 195, 121, 0.12);
            border-color: rgba(152, 195, 121, 0.35);
        }
        .group-tier-badge.forward,
        .group-tier-badge.deferred,
        .group-tier-badge.gpudriven,
        .group-tier-badge.pathtracer {
            color: #c678dd;
            background: rgba(198, 120, 221, 0.12);
            border-color: rgba(198, 120, 221, 0.35);
        }
        .group-count {
            font-size: 0.72rem;
            color: var(--text-muted);
        }
        .search-input {
            background: var(--surface);
            color: var(--text);
            border: 1px solid var(--border);
            border-radius: 6px;
            padding: 0.45rem 0.75rem;
            font-family: var(--font-code);
            font-size: 0.8rem;
            min-width: 220px;
            outline: none;
        }
        .search-input:focus {
            border-color: var(--accent);
        }
        .no-matches-banner {
            display: none;
            padding: 2rem;
            text-align: center;
            background: var(--surface);
            border: 1px solid var(--border);
            border-radius: 12px;
            color: var(--text-muted);
            font-family: var(--font-code);
            margin-top: 1rem;
        }

        @keyframes pulse {
            0%, 100% { opacity: 0.6; }
            50% { opacity: 1; }
        }

        table {
            width: 100%;
            border-collapse: separate;
            border-spacing: 0;
            background: var(--surface);
            border-radius: 12px;
            overflow: hidden;
            border: 1px solid var(--border);
            table-layout: fixed;
        }
        th {
            background-color: var(--surface-low);
            color: var(--text-muted);
            text-transform: uppercase;
            font-size: 0.75rem;
            font-weight: 700;
            padding: 1rem 0.75rem;
            text-align: left;
            border-bottom: 1px solid var(--border);
        }
        th.col-target { width: 260px; }
        th.col-backend { text-align: center; }
        td {
            padding: 0.85rem 0.75rem;
            border-bottom: 1px solid var(--border);
            vertical-align: top;
        }
        tr:last-child td { border-bottom: none; }
        tr:hover td { background-color: var(--surface-high); }

        .test-info { width: 260px; vertical-align: top; }
        .test-card {
            display: flex;
            flex-direction: column;
            gap: 0.45rem;
            padding: 0.1rem 0;
        }
        .test-name {
            font-family: var(--font-code);
            font-weight: 700;
            font-size: 0.95rem;
            display: block;
            color: var(--accent);
            word-break: break-word;
            line-height: 1.35;
        }
        .test-tag {
            display: inline-block;
            align-self: flex-start;
            padding: 0.15rem 0.5rem;
            background: var(--surface-low);
            border: 1px solid var(--border);
            border-radius: 4px;
            font-size: 0.72rem;
            color: var(--text-muted);
            font-weight: 500;
        }
        .test-row {
            display: flex;
            justify-content: space-between;
            align-items: center;
            font-size: 0.74rem;
            font-family: var(--font-code);
            border-bottom: 1px dashed rgba(255, 255, 255, 0.08);
            padding-bottom: 0.2rem;
        }
        .test-row-label { color: var(--text-muted); }
        .test-row-val { color: var(--text); font-weight: 600; }
        .test-row-val.primitive { color: var(--accent); }
        .test-row-val.subsystem { color: #56b6c2; }
        .test-row-val.effects { color: var(--warning); }
        .test-row-val.gi { color: #98c379; }
        .test-row-val.forward,
        .test-row-val.deferred,
        .test-row-val.gpudriven,
        .test-row-val.pathtracer { color: #c678dd; }
        .test-docs-row { margin-top: 0.35rem; }

        .docs-btn {
            display: inline-flex;
            align-items: center;
            justify-content: center;
            width: 100%;
            padding: 0.4rem 0.8rem;
            background-color: var(--surface-high);
            color: var(--accent);
            border: 1px solid var(--border);
            border-radius: 6px;
            text-decoration: none;
            font-size: 0.75rem;
            font-weight: 600;
            transition: all 0.2s;
            cursor: pointer;
        }
        .docs-btn:hover {
            background-color: var(--accent);
            color: var(--bg);
            border-color: var(--accent);
            box-shadow: 0 0 15px var(--accent-glow);
        }
        .docs-btn.disabled {
            opacity: 0.3;
            pointer-events: none;
            filter: grayscale(1);
        }

        .img-cell {
            display: flex;
            flex-direction: column;
            align-items: center;
            width: 100%;
        }
        .img-wrap {
            width: 100%;
            aspect-ratio: 16 / 9;
            display: flex;
            align-items: center;
            justify-content: center;
            background: #101216;
            border: 1px solid var(--border);
            border-radius: 8px;
            overflow: hidden;
            position: relative;
        }
        .empty-thumb {
            background: rgba(0, 0, 0, 0.25);
            border: 1px dashed var(--border);
        }
        .test-img {
            width: 100%;
            height: 100%;
            object-fit: contain;
            background: #000;
            transition: transform 0.25s cubic-bezier(0.4, 0, 0.2, 1), box-shadow 0.25s;
            cursor: pointer;
            display: block;
        }
        .test-img:hover {
            transform: scale(1.03);
            box-shadow: 0 8px 24px rgba(0, 0, 0, 0.6);
        }

        .meta-wrap {
            width: 100%;
            display: flex;
            flex-direction: column;
            align-items: center;
            gap: 0.35rem;
            margin-top: 0.5rem;
            min-height: 52px;
            justify-content: flex-start;
        }

        .badge {
            display: inline-block;
            padding: 0.25rem 0.55rem;
            font-size: 0.7rem;
            font-family: var(--font-code);
            font-weight: 600;
            border-radius: 4px;
            text-align: center;
            max-width: 100%;
            word-break: break-word;
            line-height: 1.3;
        }
        .badge-ref {
            background-color: rgba(97, 175, 239, 0.15);
            color: var(--accent);
            border: 1px solid rgba(97, 175, 239, 0.4);
        }
        .badge-pass {
            background-color: rgba(152, 195, 121, 0.15);
            color: var(--success);
            border: 1px solid rgba(152, 195, 121, 0.4);
        }
        .badge-fail {
            background-color: rgba(224, 108, 117, 0.15);
            color: var(--error);
            border: 1px solid rgba(224, 108, 117, 0.4);
        }
        .badge-skip {
            background-color: rgba(229, 192, 123, 0.15);
            color: var(--warning);
            border: 1px solid rgba(229, 192, 123, 0.4);
        }
        .badge-pending {
            background-color: rgba(92, 99, 112, 0.15);
            color: var(--text-muted);
            border: 1px dashed var(--border);
            animation: pulse 1.5s infinite ease-in-out;
        }

        .skip-reason {
            font-size: 0.7rem;
            color: var(--text-muted);
            font-family: var(--font-code);
            text-align: center;
            max-width: 100%;
            word-break: break-word;
            line-height: 1.3;
        }

        .diff-btn {
            display: inline-flex;
            align-items: center;
            padding: 0.22rem 0.55rem;
            font-size: 0.7rem;
            font-family: var(--font-code);
            background: var(--surface-low);
            color: var(--text-muted);
            border: 1px solid var(--border);
            border-radius: 4px;
            cursor: pointer;
            transition: all 0.2s;
        }
        .diff-btn:hover {
            background: var(--accent);
            color: var(--bg);
            border-color: var(--accent);
        }

        .empty-state {
            color: var(--text-muted);
            font-style: italic;
            font-size: 0.8rem;
        }

        .lightbox {
            display: none;
            position: fixed;
            z-index: 10000;
            left: 0;
            top: 0;
            width: 100%;
            height: 100%;
            background-color: rgba(0, 0, 0, 0.6);
            backdrop-filter: blur(8px);
            justify-content: center;
            align-items: center;
            cursor: zoom-out;
        }
        .lightbox-content {
            max-width: 95vw;
            max-height: 90vh;
            object-fit: contain;
            border-radius: 4px;
            background-color: #000;
            box-shadow: 0 0 50px rgba(0,0,0,0.5);
            animation: zoom-in 0.2s ease-out;
        }
        @keyframes zoom-in {
            from { transform: scale(0.9); opacity: 0; }
            to { transform: scale(1); opacity: 1; }
        }
        .lightbox-title {
            position: absolute;
            bottom: 2rem;
            background: rgba(0,0,0,0.8);
            padding: 0.5rem 1.5rem;
            border-radius: 2rem;
            font-family: var(--font-code);
            color: var(--accent);
            border: 1px solid var(--border);
        }

        .docs-content {
            background-color: var(--surface);
            width: 60%;
            max-width: 900px;
            max-height: 80vh;
            border-radius: 12px;
            border: 1px solid var(--border);
            display: flex;
            flex-direction: column;
            box-shadow: 0 20px 50px rgba(0,0,0,0.5);
            animation: zoom-in 0.2s ease-out;
            cursor: default;
        }
        .docs-header {
            padding: 1rem 1.5rem;
            border-bottom: 1px solid var(--border);
            display: flex;
            justify-content: space-between;
            align-items: center;
            background-color: var(--surface-low);
        }
        #docsTitle {
            font-family: var(--font-code);
            font-weight: 700;
            color: var(--accent);
            font-size: 1.1rem;
        }
        .close-docs {
            font-size: 1.5rem;
            cursor: pointer;
            color: var(--text-muted);
            transition: color 0.2s;
        }
        .close-docs:hover { color: var(--error); }
        .docs-body { padding: 1.5rem; overflow-y: auto; }
        #docsText {
            margin: 0;
            white-space: pre-wrap;
            font-family: var(--font-main);
            font-size: 0.95rem;
            color: var(--text);
            line-height: 1.7;
        }

        ::-webkit-scrollbar { width: 10px; height: 10px; }
        ::-webkit-scrollbar-track { background: var(--bg); }
        ::-webkit-scrollbar-thumb { background: var(--border); border-radius: 5px; }
        ::-webkit-scrollbar-thumb:hover { background: var(--text-muted); }
"""

_HTML_JS = """
        const lightbox = document.getElementById('myLightbox');
        const lightboxImg = document.getElementById('lightboxImage');
        const lightboxTitle = document.getElementById('lightboxTitle');

        const docsModal = document.getElementById('docsModal');
        const docsText = document.getElementById('docsText');
        const docsTitle = document.getElementById('docsTitle');

        const failToggleBtn = document.getElementById('toggleFailuresOnly');
        const failCountBadge = document.getElementById('failCountBadge');
        const tierFilterBtns = document.querySelectorAll('.tier-filter-btn');
        const searchInput = document.getElementById('testSearchInput');
        const noMatchesBanner = document.getElementById('noMatchesBanner');

        let failuresOnly = false;
        let activeTier = 'all';
        let searchQuery = '';

        function escapeHtml(str) {
            return String(str)
                .replace(/&/g, '&amp;')
                .replace(/</g, '&lt;')
                .replace(/>/g, '&gt;')
                .replace(/"/g, '&quot;')
                .replace(/'/g, '&#39;');
        }

        function decodeUtf8Base64(b64) {
            const bin = atob(b64);
            const bytes = new Uint8Array(bin.length);
            for (let i = 0; i < bin.length; i++) {
                bytes[i] = bin.charCodeAt(i);
            }
            return new TextDecoder('utf-8').decode(bytes);
        }

        function openLightbox(src, title) {
            lightbox.style.display = 'flex';
            lightboxImg.src = src;
            lightboxTitle.textContent = title;
            document.body.style.overflow = 'hidden';
        }

        function closeLightbox() {
            lightbox.style.display = 'none';
            document.body.style.overflow = 'auto';
        }

        function openDocs(encodedContent, title) {
            docsModal.style.display = 'flex';
            docsText.textContent = decodeUtf8Base64(encodedContent);
            docsTitle.textContent = 'Documentation: ' + title;
            document.body.style.overflow = 'hidden';
        }

        function closeDocs() {
            docsModal.style.display = 'none';
            document.body.style.overflow = 'auto';
        }

        function applyRowFilters() {
            const rows = document.querySelectorAll('tbody tr.test-row-item');
            const groupRows = document.querySelectorAll('tbody tr.group-header-row');
            let failingRowCount = 0;
            let visibleCount = 0;
            const tierCounts = { all: 0 };
            tierFilterBtns.forEach(btn => {
                const t = btn.dataset.tier || 'all';
                if (t !== 'all') tierCounts[t] = 0;
            });
            const groupVisibleCounts = new Map();

            rows.forEach(row => {
                const hasFailure = row.querySelector('.badge-fail') !== null;
                row.dataset.hasFailure = hasFailure ? 'true' : 'false';
                if (hasFailure) failingRowCount++;

                const name = (row.dataset.testName || '').toLowerCase();
                const cat = (row.dataset.category || '').toLowerCase();
                const tier = (row.dataset.tier || 'primitive').toLowerCase();
                const matchesSearch = !searchQuery || name.includes(searchQuery) || cat.includes(searchQuery);
                const matchesFailure = !failuresOnly || hasFailure;

                if (matchesSearch && matchesFailure) {
                    tierCounts.all++;
                    if (tierCounts[tier] !== undefined) tierCounts[tier]++;
                }

                const matchesTier = activeTier === 'all' || tier === activeTier;
                const show = matchesSearch && matchesFailure && matchesTier;
                row.style.display = show ? '' : 'none';
                if (show) {
                    visibleCount++;
                    const gKey = tier + '::' + cat;
                    groupVisibleCounts.set(gKey, (groupVisibleCounts.get(gKey) || 0) + 1);
                }
            });

            groupRows.forEach(gRow => {
                const gKey = (gRow.dataset.tier || '').toLowerCase() + '::' + (gRow.dataset.category || '').toLowerCase();
                const cnt = groupVisibleCounts.get(gKey) || 0;
                gRow.style.display = cnt > 0 ? '' : 'none';
                const cntEl = gRow.querySelector('.group-count');
                if (cntEl) cntEl.textContent = cnt + (cnt === 1 ? ' test' : ' tests');
            });

            tierFilterBtns.forEach(btn => {
                const t = btn.dataset.tier || 'all';
                const cntBadge = btn.querySelector('.filter-count');
                if (cntBadge && tierCounts[t] !== undefined) {
                    cntBadge.textContent = tierCounts[t];
                }
            });

            if (failCountBadge) {
                failCountBadge.textContent = failingRowCount;
            }
            if (noMatchesBanner) {
                if (rows.length > 0 && visibleCount === 0) {
                    noMatchesBanner.style.display = 'block';
                    noMatchesBanner.textContent = failuresOnly
                        ? 'No failing tests match the current filter.'
                        : 'No tests match the current filter.';
                } else {
                    noMatchesBanner.style.display = 'none';
                }
            }
        }

        tierFilterBtns.forEach(btn => {
            btn.addEventListener('click', () => {
                activeTier = btn.dataset.tier || 'all';
                tierFilterBtns.forEach(b => {
                    const isActive = b === btn;
                    b.classList.toggle('active', isActive);
                    b.setAttribute('aria-pressed', isActive ? 'true' : 'false');
                });
                applyRowFilters();
            });
        });

        if (failToggleBtn) {
            failToggleBtn.addEventListener('click', () => {
                failuresOnly = !failuresOnly;
                failToggleBtn.classList.toggle('active', failuresOnly);
                failToggleBtn.setAttribute('aria-pressed', failuresOnly ? 'true' : 'false');
                applyRowFilters();
            });
        }

        if (searchInput) {
            searchInput.addEventListener('input', (e) => {
                searchQuery = (e.target.value || '').trim().toLowerCase();
                applyRowFilters();
            });
        }

        document.addEventListener('keydown', function(event) {
            if (event.key === 'Escape') {
                closeLightbox();
                closeDocs();
            }
        });

        applyRowFilters();

        if (window.EventSource && location.protocol.startsWith('http')) {
            const evtSource = new EventSource('/events');
            evtSource.onmessage = function(e) {
                try {
                    const msg = JSON.parse(e.data);
                    handleLiveMessage(msg);
                } catch (err) {
                    // Ignore keepalive comments or non-JSON payloads
                }
            };
        }

        function handleLiveMessage(msg) {
            if (!msg) return;

            const progressElem = document.getElementById('stat-progress');
            if (progressElem && msg.completed_count !== undefined) {
                progressElem.textContent = `${msg.completed_count}/${msg.total_count} (${msg.passed_count} Pass, ${msg.skipped_count || 0} Skip, ${msg.failed_count} Fail)`;
            }

            const statusElem = document.getElementById('stat-status');

            if (msg.type === 'progress') {
                const cellId = `cell-${msg.test_name}-${msg.backend}`;
                const cell = document.getElementById(cellId);
                if (cell) {
                    const container = cell.querySelector('.img-cell') || cell;
                    const durText = (msg.duration !== undefined && msg.duration > 0) ? ` &bull; ${msg.duration.toFixed(2)}s` : '';

                    if (msg.skipped) {
                        const reason = escapeHtml(msg.skip_reason || 'Feature not supported');
                        container.innerHTML = `
                            <div class="img-wrap empty-thumb">
                                <span class="badge badge-skip">SKIPPED${durText}</span>
                            </div>
                            <div class="meta-wrap">
                                <span class="skip-reason" title="${reason}">${reason}</span>
                            </div>
                        `;
                    } else if (msg.image_url) {
                        let badgeHtml = '';
                        if (msg.passed) {
                            badgeHtml = `<span class="badge badge-pass">PASS &bull; RMSE ${msg.rmse.toFixed(2)} &bull; ${msg.mismatch_pct.toFixed(2)}%${durText}</span>`;
                        } else {
                            const err = escapeHtml(msg.error || `RMSE ${msg.rmse.toFixed(2)}`);
                            badgeHtml = `<span class="badge badge-fail" title="${err}">FAIL &bull; ${err}${durText}</span>`;
                        }

                        const diffBtnHtml = msg.diff_url ? '<button class="diff-btn">View Diff</button>' : '';
                        container.innerHTML = `
                            <div class="img-wrap">
                                <img src="${escapeHtml(msg.image_url)}" class="test-img"/>
                            </div>
                            <div class="meta-wrap">
                                ${badgeHtml}
                                ${diffBtnHtml}
                            </div>
                        `;
                        const imgEl = container.querySelector('.test-img');
                        if (imgEl) {
                            imgEl.addEventListener('click', () => openLightbox(msg.image_url, `${msg.test_name} [${msg.backend.toUpperCase()}]`));
                        }
                        if (msg.diff_url) {
                            const preload = new Image();
                            preload.src = msg.diff_url;
                            const diffBtn = container.querySelector('.diff-btn');
                            if (diffBtn) {
                                diffBtn.addEventListener('click', () => openLightbox(msg.diff_url, `${msg.test_name} [${msg.backend.toUpperCase()} DIFF]`));
                            }
                        }
                    } else if (!msg.passed) {
                        const err = escapeHtml(msg.error || 'Execution failed');
                        container.innerHTML = `
                            <div class="img-wrap empty-thumb">
                                <span class="badge badge-fail" title="${err}">FAIL${durText}</span>
                            </div>
                            <div class="meta-wrap">
                                <span class="badge badge-fail" title="${err}">${err}</span>
                            </div>
                        `;
                    }
                }
                applyRowFilters();
            } else if (msg.type === 'unit_tests') {
                if (!msg.passed && statusElem) {
                    statusElem.textContent = 'UNIT FAILED';
                    statusElem.className = 'stat-badge stat-failed';
                }
            } else if (msg.type === 'finished') {
                document.querySelectorAll('.badge-pending').forEach(el => {
                    const wrap = el.closest('.img-wrap') || el;
                    wrap.innerHTML = '<span class="empty-state">Not Available</span>';
                });
                if (statusElem) {
                    if (msg.overall_passed) {
                        statusElem.textContent = 'ALL PASSED';
                        statusElem.className = 'stat-badge stat-passed';
                    } else {
                        statusElem.textContent = 'FAILED';
                        statusElem.className = 'stat-badge stat-failed';
                    }
                }
                applyRowFilters();
            }
        }
"""

def generate_html_report(args, results, unit_success=True, finished=True, for_web_server=False, results_lock=None):
    """Render the standalone or live HTML test report."""
    snap = _snapshot_results(results, results_lock)
    sequence = _get_backend_sequence()
    os_name = platform.system()
    total_test_groups = len(snap)
    timestamp = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")

    total_checks, completed_checks, passed_checks, skipped_checks, failed_checks = _compute_counts(snap)

    if not finished:
        overall_status_text = "RUNNING..."
        overall_status_class = "stat-running"
    elif failed_checks == 0 and unit_success:
        overall_status_text = "ALL PASSED"
        overall_status_class = "stat-passed"
    else:
        overall_status_text = "FAILED"
        overall_status_class = "stat-failed"

    html_content = []
    html_content.append(f'''<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>Lyra TestKit Report</title>
    <style>{_HTML_CSS}
    </style>
</head>
<body>
<div class="container">
    <header>
        <div class="header-top">
            <div class="brand">
                <h1>Lyra TestKit</h1>
                <div class="subtitle">Rendering Hardware Interface Regression Report</div>
            </div>
            <div class="header-right">
                <div class="summary">
                    <div class="stat">
                        <span class="stat-label">System</span>
                        <span class="stat-value">{html.escape(os_name)} {html.escape(platform.machine())}</span>
                    </div>
                    <div class="stat">
                        <span class="stat-label">Tests</span>
                        <span class="stat-value">{total_test_groups}</span>
                    </div>
                    <div class="stat">
                        <span class="stat-label">Visual Checks</span>
                        <span class="stat-value" id="stat-progress">{completed_checks}/{total_checks} ({passed_checks} Pass, {skipped_checks} Skip, {failed_checks} Fail)</span>
                    </div>
                    <div class="stat">
                        <span class="stat-label">Status</span>
                        <span class="stat-badge {overall_status_class}" id="stat-status">{overall_status_text}</span>
                    </div>
                    <div class="stat">
                        <span class="stat-label">Timestamp</span>
                        <span class="stat-value">{timestamp}</span>
                    </div>
                </div>
            </div>
        </div>
        <div class="toolbar">
            <div class="filter-group">
                <div class="tier-filter-group" role="group" aria-label="Filter by tier">
                    <button type="button" class="tier-filter-btn active" data-tier="all" aria-pressed="true">
                        <span>All</span>
                        <span class="filter-count">0</span>
                    </button>
''')
    for tier_id, tier_label in TIER_ORDER:
        html_content.append(f'''                    <button type="button" class="tier-filter-btn" data-tier="{html.escape(tier_id, quote=True)}" aria-pressed="false">
                        <span>{html.escape(tier_label)}</span>
                        <span class="filter-count">0</span>
                    </button>
''')
    html_content.append('''                </div>
                <button type="button" class="filter-btn" id="toggleFailuresOnly" aria-pressed="false">
                    <span>Failures Only</span>
                    <span class="filter-count" id="failCountBadge">0</span>
                </button>
            </div>
            <input type="search" class="search-input" id="testSearchInput" placeholder="Filter tests by name or category..." aria-label="Filter tests by name or category">
        </div>
    </header>
''')

    html_content.append("<table><thead><tr>")
    html_content.append('<th class="col-target">Target Test</th>')
    for key in sequence:
        html_content.append(f'<th class="col-backend">{html.escape(key)}</th>')
    html_content.append("</tr></thead><tbody>")

    git_root = find_git_root()
    total_cols = 1 + len(sequence)
    current_group = None
    for test_name, buckets in snap.items():
        tier_int, complexity, tier_name, cfg_aspect = get_test_metadata(test_name, git_root)
        aspect_name = infer_test_aspect(test_name, cfg_aspect)
        is_expensive, expensive_backends = get_test_expensive_info(test_name, git_root)
        readme_path = os.path.join(git_root, "Tests", test_name, "README.md")
        has_readme = os.path.exists(readme_path)
        readme_content = ""
        if has_readme:
            with open(readme_path, "r", encoding="utf-8") as f:
                readme_content = f.read()

        encoded_docs = base64.b64encode(readme_content.encode("utf-8")).decode("ascii")
        esc_test_name = html.escape(test_name, quote=True)
        esc_aspect = html.escape(aspect_name)
        esc_tier = html.escape(tier_name, quote=True)
        esc_tier_label = html.escape(format_tier_label(tier_name))

        group_key = (tier_name, aspect_name)
        if group_key != current_group:
            current_group = group_key
            html_content.append(f'''
        <tr class="group-header-row" data-tier="{esc_tier}" data-category="{html.escape(aspect_name, quote=True)}">
            <td colspan="{total_cols}">
                <div class="group-header-cell">
                    <span class="group-tier-badge {esc_tier}">{esc_tier_label}</span>
                    <span class="group-title">{esc_aspect}</span>
                    <span class="group-count"></span>
                </div>
            </td>
        </tr>''')

        expensive_row_html = f'''
                    <div class="test-row">
                        <span class="test-row-label">Expensive</span>
                        <span class="test-row-val">{html.escape(expensive_backends)}</span>
                    </div>''' if is_expensive else ""

        html_content.append(f'<tr class="test-row-item" data-test-name="{esc_test_name}" data-tier="{esc_tier}" data-category="{html.escape(aspect_name, quote=True)}">')
        html_content.append(f'''
            <td class="test-info">
                <div class="test-card">
                    <span class="test-name">{esc_test_name}</span>
                    <span class="test-tag">{esc_aspect}</span>
                    <div class="test-row">
                        <span class="test-row-label">Tier</span>
                        <span class="test-row-val {esc_tier}">{esc_tier_label}</span>
                    </div>
                    <div class="test-row">
                        <span class="test-row-label">Complexity</span>
                        <span class="test-row-val">{complexity:.2f}</span>
                    </div>{expensive_row_html}
                    <div class="test-docs-row">
                        <button class="docs-btn {"" if has_readme else "disabled"}"
                                onclick="openDocs({_js_attr_arg(encoded_docs)}, {_js_attr_arg(test_name)})"
                                {"disabled" if not has_readme else ""}>
                            <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="width:14px;height:14px;margin-right:6px;"><path d="M4 19.5A2.5 2.5 0 0 1 6.5 17H20"></path><path d="M6.5 2H20v20H6.5A2.5 2.5 0 0 1 4 19.5v-15A2.5 2.5 0 0 1 6.5 2z"></path></svg>
                            View Docs
                        </button>
                    </div>
                </div>
            </td>''')

        metrics_map = buckets.get("_metrics", {})
        available_backends = buckets.get("_available_backends")

        for key in sequence:
            esc_key = html.escape(key, quote=True)
            cell_id = f"cell-{esc_test_name}-{esc_key}"
            html_content.append(f'<td id="{cell_id}"><div class="img-cell" id="container-{esc_test_name}-{esc_key}">')

            if key == "reference":
                if "reference" in buckets and os.path.exists(buckets["reference"]):
                    ref_uri = f"/Tests/rhi/{test_name}/reference.png" if for_web_server else _static_rel_uri(buckets["reference"], args.directory)
                    html_content.append(f'''
                        <div class="img-wrap">
                            <img src="{html.escape(ref_uri, quote=True)}" class="test-img" onclick="openLightbox(this.src, {_js_attr_arg(f'{test_name} [REFERENCE]')})"/>
                        </div>
                        <div class="meta-wrap">
                            <span class="badge badge-ref">REFERENCE</span>
                        </div>
                    ''')
                else:
                    html_content.append('''
                        <div class="img-wrap empty-thumb">
                            <span class="empty-state">No Reference</span>
                        </div>
                        <div class="meta-wrap"></div>
                    ''')
            elif key in metrics_map and metrics_map[key].get("skipped"):
                m = metrics_map[key]
                reason = html.escape(m.get("skip_reason") or "Feature not supported", quote=True)
                dur_val = m.get("duration", 0.0)
                dur_text = f" &bull; {dur_val:.2f}s" if dur_val > 0.0 else ""
                html_content.append(f'''
                    <div class="img-wrap empty-thumb">
                        <span class="badge badge-skip">SKIPPED{dur_text}</span>
                    </div>
                    <div class="meta-wrap">
                        <span class="skip-reason" title="{reason}">{reason}</span>
                    </div>
                ''')
            elif key in buckets and buckets[key] and os.path.exists(buckets[key]):
                image = buckets[key]
                image_uri = f"/runs/{test_name}/{key}.png" if for_web_server else _static_rel_uri(image, args.directory)

                badge_html = ""
                diff_btn_html = ""
                if key in metrics_map:
                    m = metrics_map[key]
                    dur_val = m.get("duration", 0.0)
                    dur_text = f" &bull; {dur_val:.2f}s" if dur_val > 0.0 else ""
                    if m.get("passed", False):
                        badge_html = f'<span class="badge badge-pass">PASS &bull; RMSE {m["rmse"]:.2f} &bull; {m["mismatch_pct"]:.2f}%{dur_text}</span>'
                    else:
                        err = html.escape(m.get("error") or f'RMSE {m["rmse"]:.2f}', quote=True)
                        badge_html = f'<span class="badge badge-fail" title="{err}">FAIL &bull; {err}{dur_text}</span>'

                    diff_img = buckets.get(f"{key}_diff")
                    if diff_img and os.path.exists(diff_img):
                        diff_uri = f"/runs/{test_name}/{key}_diff.png" if for_web_server else _static_rel_uri(diff_img, args.directory)
                        diff_btn_html = (
                            f'<button class="diff-btn" '
                            f'onclick="openLightbox({_js_attr_arg(diff_uri)}, {_js_attr_arg(f"{test_name} [{key.upper()} DIFF]")})">'
                            f'View Diff</button>'
                        )

                html_content.append(f'''
                    <div class="img-wrap">
                        <img src="{html.escape(image_uri, quote=True)}" class="test-img" onclick="openLightbox(this.src, {_js_attr_arg(f'{test_name} [{key.upper()}]')})"/>
                    </div>
                    <div class="meta-wrap">
                        {badge_html}
                        {diff_btn_html}
                    </div>
                ''')
            elif key in metrics_map and not metrics_map[key].get("passed", False):
                m = metrics_map[key]
                err = html.escape(m.get("error") or "Execution failed", quote=True)
                dur_val = m.get("duration", 0.0)
                dur_text = f" &bull; {dur_val:.2f}s" if dur_val > 0.0 else ""
                html_content.append(f'''
                    <div class="img-wrap empty-thumb">
                        <span class="badge badge-fail" title="{err}">FAIL{dur_text}</span>
                    </div>
                    <div class="meta-wrap">
                        <span class="badge badge-fail" title="{err}">{err}</span>
                    </div>
                ''')
            else:
                if finished or (available_backends is not None and key not in available_backends):
                    html_content.append('''
                        <div class="img-wrap empty-thumb">
                            <span class="empty-state">Not Available</span>
                        </div>
                        <div class="meta-wrap"></div>
                    ''')
                else:
                    html_content.append('''
                        <div class="img-wrap empty-thumb">
                            <span class="badge badge-pending">PENDING</span>
                        </div>
                        <div class="meta-wrap"></div>
                    ''')
            html_content.append("</div></td>")

        html_content.append("</tr>")

    html_content.append("</tbody></table>")
    html_content.append('<div id="noMatchesBanner" class="no-matches-banner"></div>')
    html_content.append(f'''
        <!-- Image Lightbox -->
        <div id="myLightbox" class="lightbox" onclick="closeLightbox()">
            <div id="lightboxTitle" class="lightbox-title"></div>
            <img class="lightbox-content" id="lightboxImage">
        </div>

        <!-- Docs Modal -->
        <div id="docsModal" class="lightbox" onclick="closeDocs()">
            <div class="docs-content" onclick="event.stopPropagation()">
                <div class="docs-header">
                    <span id="docsTitle"></span>
                    <span class="close-docs" onclick="closeDocs()">&times;</span>
                </div>
                <div class="docs-body">
                    <pre id="docsText"></pre>
                </div>
            </div>
        </div>
    </div>

    <script>{_HTML_JS}
    </script>
</body>
</html>
''')

    return "\n".join(html_content)

def save_static_html_report(args, results, unit_success=True, finished=True, results_lock=None):
    """Save the final standalone static HTML report to disk."""
    report_html = generate_html_report(
        args,
        results,
        unit_success=unit_success,
        finished=finished,
        for_web_server=False,
        results_lock=results_lock,
    )
    path = os.path.join(args.directory, "report.html")
    with open(path, "w", encoding="utf-8") as f:
        f.write(report_html)
    return path
