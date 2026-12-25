"""CLI entrypoint for running Lyra Engine unit and RHI regression tests."""

import argparse
import os
import re
import sys
import threading
import time
import webbrowser

from testkit.config import find_git_root, get_test_metadata, get_test_sort_key
from testkit.image import HAS_NUMPY
from testkit.report import generate_html_report, generate_results_json, save_static_html_report
from testkit.runner import (
    bucketize_tests,
    filter_rhi_tests,
    init_results_structure,
    list_tests,
    prepare_run,
    run_rhi_tests,
    run_unit_tests,
)
from testkit.server import start_live_server


def parse_args(argv=None):
    parser = argparse.ArgumentParser(prog="lyra-rhi-tests", description="Helper script to run tests for Lyra-Engine")
    parser.add_argument("executable", help="path to the executable for rhi-tests / testkit")
    parser.add_argument("--directory", default=None, help="target directory for the generated test output and report")
    parser.add_argument("-j", "--jobs", type=int, default=None, help="number of parallel test worker processes (default: min(cpu_count, 8))")
    parser.add_argument("--timeout", type=int, default=300, help="per-batch / unit-test timeout in seconds, 0 to disable (default: 300)")
    parser.add_argument("--pixel-tolerance", type=int, default=2, help="per-channel threshold for imperceptible noise (default: 2)")
    parser.add_argument("--mismatch-threshold", type=float, default=1.0, help="max percentage of mismatched pixels allowed (default: 1.0%%)")
    parser.add_argument("--rmse-threshold", type=float, default=2.0, help="max allowed RMSE across RGB channels (default: 2.0)")

    mode_group = parser.add_mutually_exclusive_group()
    mode_group.add_argument("--interactive", action="store_true", default=None, help="open browser immediately and stream results live via local HTTP server")
    mode_group.add_argument("--non-interactive", "--headless", dest="non_interactive", action="store_true", default=False, help="run in non-interactive / headless mode without opening the browser")

    parser.add_argument("--serve", action="store_true", default=False, help="keep the live HTTP server running after tests finish until Ctrl+C")
    parser.add_argument(
        "--stage",
        choices=[
            "all", "primitive", "subsystem", "effects", "gi",
            "forward", "deferred", "gpudriven", "pathtracer", "usecase", "renderer",
        ],
        default="all",
        help="filter tests by stage tier (default: all)",
    )

    parser.add_argument("--exclude", metavar="REGEX", default=os.environ.get("LYRA_TESTKIT_EXCLUDE"),
                        help="exclude full RHI test names matching this regular expression")

    exp_group = parser.add_mutually_exclusive_group()
    exp_group.add_argument("--skip-expensive", "--skip-long", dest="skip_expensive", action="store_true", default=None, help="skip computationally expensive tests marked in their config.json")
    exp_group.add_argument("--no-skip-expensive", "--include-expensive", "--no-skip-long", "--include-long", dest="skip_expensive", action="store_false", default=None, help="do not skip expensive tests")

    args = parser.parse_args(argv)
    if args.exclude:
        try:
            args.exclude = re.compile(args.exclude)
        except re.error as exc:
            parser.error(f"invalid --exclude regex: {exc}")
    args.executable = os.path.abspath(args.executable)
    base_dir = args.directory if args.directory else os.path.dirname(args.executable)
    args.directory = os.path.join(os.path.abspath(base_dir), "runs")

    if args.skip_expensive is None:
        env_skip = os.environ.get("LYRA_TESTKIT_SKIP_EXPENSIVE") or os.environ.get("LYRA_TESTKIT_SKIP_LONG")
        if env_skip is not None:
            args.skip_expensive = env_skip.strip().lower() in ("1", "true", "yes", "on")
        else:
            args.skip_expensive = False

    print("TestKit executable:", args.executable)
    print("TestKit directory:", args.directory)
    print("TestKit skip expensive tests:", args.skip_expensive)
    print("TestKit NumPy acceleration:", HAS_NUMPY)
    return args


def _resolve_interactive(args):
    if args.non_interactive:
        return False
    if args.interactive is True:
        return True
    if os.environ.get("CI") or os.environ.get("LYRA_TESTKIT_NON_INTERACTIVE"):
        return False
    return True


def main():
    args = parse_args()
    git_root = find_git_root()
    if not git_root:
        print("Error: Not within a git repository!", file=sys.stderr)
        sys.exit(2)

    is_interactive = _resolve_interactive(args)

    prepare_run(args)
    tests = filter_rhi_tests(list_tests(args), args.exclude)
    if args.stage != "all":
        stage_groups = {
            "usecase": {"subsystem", "effects", "gi"},
            "renderer": {"forward", "deferred", "gpudriven", "pathtracer"},
        }
        allowed_tiers = stage_groups.get(args.stage, {args.stage})
        tests = [t for t in tests if get_test_metadata(t["components"][-1], git_root)[2] in allowed_tiers]

    raw_buckets = bucketize_tests(tests) if tests else {}
    sorted_names = sorted(
        raw_buckets.keys(),
        key=lambda name: get_test_sort_key(name, git_root),
    )
    buckets = {name: raw_buckets[name] for name in sorted_names}

    results = init_results_structure(buckets, git_root)
    results_lock = threading.Lock()
    state_lock = threading.Lock()
    live_state = {
        "finished": False,
        "unit_passed": True,
        "completed_count": 0,
        "total_count": len(tests),
        "passed_count": 0,
        "skipped_count": 0,
        "failed_count": 0,
    }

    unit_passed = run_unit_tests(args)
    with state_lock:
        live_state["unit_passed"] = unit_passed

    server = None
    broadcaster = None
    server_port = None

    if is_interactive:
        def html_provider():
            with state_lock:
                unit_ok = live_state["unit_passed"]
                is_done = live_state["finished"]
            return generate_html_report(
                args,
                results,
                unit_success=unit_ok,
                finished=is_done,
                for_web_server=True,
                results_lock=results_lock,
            )

        server, server_port, broadcaster = start_live_server(
            runs_dir=args.directory,
            git_root=git_root,
            html_provider=html_provider,
        )
        url = f"http://127.0.0.1:{server_port}/"
        print(f">>> Interactive mode enabled: live report available at {url}")
        try:
            webbrowser.open(url)
        except Exception as e:
            print(f"Note: Could not automatically open browser: {e}")

    rhi_passed = True
    if buckets:
        def on_progress(test_name, backend, metrics, image_path, diff_path):
            with state_lock:
                live_state["completed_count"] += 1
                if metrics.get("skipped", False):
                    live_state["skipped_count"] += 1
                elif metrics.get("passed", False):
                    live_state["passed_count"] += 1
                else:
                    live_state["failed_count"] += 1
                counts = dict(live_state)

            if broadcaster:
                img_url = f"/runs/{test_name}/{backend}.png" if image_path and os.path.exists(image_path) else None
                diff_url = f"/runs/{test_name}/{backend}_diff.png" if diff_path and os.path.exists(diff_path) else None
                broadcaster.broadcast({
                    "type": "progress",
                    "test_name": test_name,
                    "backend": backend,
                    "passed": metrics.get("passed", False),
                    "skipped": metrics.get("skipped", False),
                    "skip_reason": metrics.get("skip_reason"),
                    "duration": metrics.get("duration", 0.0),
                    "rmse": metrics.get("rmse", 0.0),
                    "mismatch_pct": metrics.get("mismatch_pct", 0.0),
                    "max_diff": metrics.get("max_diff", 0),
                    "error": metrics.get("error"),
                    "image_url": img_url,
                    "diff_url": diff_url,
                    "completed_count": counts["completed_count"],
                    "total_count": counts["total_count"],
                    "passed_count": counts["passed_count"],
                    "skipped_count": counts["skipped_count"],
                    "failed_count": counts["failed_count"],
                })

        _, rhi_passed = run_rhi_tests(
            args,
            buckets,
            on_progress=on_progress,
            results=results,
            results_lock=results_lock,
        )

    with state_lock:
        live_state["finished"] = True
        final_counts = dict(live_state)

    overall_passed = unit_passed and rhi_passed

    # Write final manifest and static HTML before broadcasting 'finished' so live
    # clients can immediately reconcile from /runs/results.json.
    manifest_path, _ = generate_results_json(
        args, results, unit_passed=unit_passed, finished=True, results_lock=results_lock
    )
    report_path = save_static_html_report(
        args, results, unit_success=unit_passed, finished=True, results_lock=results_lock
    )

    if broadcaster:
        broadcaster.broadcast({
            "type": "finished",
            "overall_passed": overall_passed,
            "completed_count": final_counts["completed_count"],
            "total_count": final_counts["total_count"],
            "passed_count": final_counts["passed_count"],
            "skipped_count": final_counts["skipped_count"],
            "failed_count": final_counts["failed_count"],
        })

    print("=" * 60)
    print(f"Lyra TestKit Result: {'SUCCESS' if overall_passed else 'FAILURE'}")
    print(f"  Unit Tests: {'PASSED' if unit_passed else 'FAILED'}")
    print(f"  RHI Tests:  {'PASSED' if rhi_passed else 'FAILED'}")
    print(f"  Report:     {report_path}")
    print(f"  Manifest:   {manifest_path}")
    if is_interactive and server_port:
        print(f"  Live URL:   http://127.0.0.1:{server_port}/")
    print("=" * 60)

    if is_interactive and args.serve and server is not None:
        print(f"\n>>> Live server running at http://127.0.0.1:{server_port}/. Press Ctrl+C to stop.")
        try:
            while True:
                time.sleep(1)
        except KeyboardInterrupt:
            print("\n>>> Server stopped.")

    if server is not None:
        if not args.serve:
            time.sleep(3)
        if broadcaster:
            broadcaster.close_all()
        server.shutdown()
        server.server_close()

    if not overall_passed:
        sys.exit(1)


if __name__ == "__main__":
    main()
