"""Test discovery, filtering, execution, and crash/timeout handling."""

import os
import time
import shutil
import threading
import subprocess
import concurrent.futures
import xml.etree.ElementTree as ET

from .config import (
    find_git_root,
    get_test_metadata,
    get_test_sort_key,
    get_test_thresholds,
    is_test_expensive_for_backend,
)
from .image import check_perceptual_mismatch

def prepare_run(args):
    """Create and clean the runs output directory."""
    os.makedirs(args.directory, exist_ok=True)
    for filename in os.listdir(args.directory):
        file_path = os.path.join(args.directory, filename)
        try:
            if os.path.isfile(file_path) or os.path.islink(file_path):
                os.unlink(file_path)
            elif os.path.isdir(file_path):
                shutil.rmtree(file_path)
        except Exception as e:
            print(f"Failed to delete {file_path}. Reason: {e}")

def parse_tests(path):
    """Parse Catch2 XML test list into structured dicts."""
    tree = ET.parse(path)
    root = tree.getroot()
    tests = []
    for test in root.findall("TestCase"):
        name = test.get("name")
        if name is None:
            continue
        tests.append({
            "name": name,
            "filename": test.get("filename"),
            "components": name.split("::"),
            "skipped": test.get("skipped", "false").lower() == "true",
        })
    return tests

def list_tests(args):
    """Invoke the test executable with -ltc -r=xml and parse the resulting test list."""
    git_root = find_git_root()
    if not git_root:
        raise RuntimeError("Not within a git repository!")
    output = os.path.join(args.directory, "tests.xml")
    subprocess.check_call([args.executable, "-ltc", "-r=xml", f"-out={output}"], cwd=git_root)
    return parse_tests(output)

def filter_env_tests(tests):
    """Filter tests by LYRA_TESTKIT_FILTER environment variable if set."""
    filter_key = os.environ.get("LYRA_TESTKIT_FILTER")
    if filter_key:
        return [test for test in tests if filter_key in test["name"]]
    return tests

def filter_rhi_tests(tests, exclude=None):
    """Return RHI tests (rhi::<backend>::<test_name>) matching the name filters."""
    filtered = [
        test for test in tests
        if len(test["components"]) >= 3 and test["components"][0] == "rhi"
        and not (exclude and exclude.search(test["name"]))
    ]
    return filter_env_tests(filtered)

def bucketize_tests(tests):
    """Group test variants by test name (final component)."""
    buckets = {}
    for test in tests:
        name = test["components"][-1]
        buckets.setdefault(name, []).append(test)
    return buckets

def init_results_structure(buckets, git_root):
    """Build initial results dictionary for all test buckets."""
    results = {}
    for test_name, variants in buckets.items():
        results[test_name] = {
            "reference": os.path.join(git_root, "Tests", "rhi", test_name, "reference.png"),
            "_metrics": {},
            "_available_backends": [v["components"][1] for v in variants],
        }
    return results

def run_unit_tests(args):
    """Run non-RHI unit tests and return True if all passed."""
    git_root = find_git_root()
    if not git_root:
        raise RuntimeError("Not within a git repository!")

    exec_dir = os.path.dirname(args.executable)
    exec_ext = os.path.splitext(args.executable)[1]
    unit_exec = os.path.join(exec_dir, f"lyra-unit-tests{exec_ext}")

    proc_env = os.environ.copy()
    proc_env["LYRA_REPO_ROOT"] = git_root
    proc_env["LYRA_TESTKIT_RUNS_DIR"] = args.directory

    print(">>> Running Unit Tests...")
    start_time = time.perf_counter()
    timeout = getattr(args, "timeout", None)
    try:
        unit_filter = os.environ.get("LYRA_UNIT_FILTER")
        if os.path.exists(unit_exec):
            cmd = [unit_exec]
        else:
            cmd = [args.executable, "-tce=rhi*"]
        if unit_filter:
            cmd.append(f"-tc={unit_filter}")
        subprocess.check_call(cmd, cwd=git_root, env=proc_env, timeout=timeout)
        elapsed = time.perf_counter() - start_time
        print(f">>> Unit Tests PASSED in {elapsed:.2f}s.")
        return True
    except subprocess.TimeoutExpired:
        elapsed = time.perf_counter() - start_time
        print(f">>> Unit Tests TIMED OUT after {elapsed:.2f}s.")
        return False
    except subprocess.CalledProcessError as e:
        elapsed = time.perf_counter() - start_time
        print(f">>> Unit Tests FAILED with exit code {e.returncode} in {elapsed:.2f}s.")
        return False

def _make_skip_metrics(skip_reason, duration=0.0):
    return {
        "passed": True,
        "skipped": True,
        "skip_reason": skip_reason,
        "error": None,
        "duration": duration,
        "rmse": 0.0,
        "mismatch_pct": 0.0,
        "diff_pixels": 0,
        "total_pixels": 0,
        "max_diff": 0,
        "diff_image": None,
    }

def _make_fail_metrics(error_msg, duration=0.0):
    return {
        "passed": False,
        "skipped": False,
        "error": error_msg,
        "duration": duration,
        "rmse": 0.0,
        "mismatch_pct": 100.0,
        "diff_pixels": 0,
        "total_pixels": 0,
        "max_diff": 0,
        "diff_image": None,
    }

def run_rhi_tests(args, buckets, on_progress=None, results=None, results_lock=None):
    """Execute RHI test variants across stages and backends, updating results in-place."""
    git_root = find_git_root()
    if not git_root:
        raise RuntimeError("Not within a git repository!")

    if results is None:
        results = init_results_structure(buckets, git_root)
    if results_lock is None:
        results_lock = threading.Lock()

    all_passed = True
    timeout_sec = getattr(args, "timeout", None)

    # Partition tasks by stage tier and pre-filter skipped tests
    staged_tasks = {}
    pre_skipped_tasks = []
    for test_name, variants in buckets.items():
        directory = os.path.join(args.directory, test_name)
        os.makedirs(directory, exist_ok=True)
        ref_image = results[test_name]["reference"]
        tier_int, complexity, tier_name, _ = get_test_metadata(test_name, git_root)
        if tier_int not in staged_tasks:
            staged_tasks[tier_int] = (tier_name, [])
        for variant in variants:
            backend = variant["components"][1]
            item = (test_name, variant, directory, ref_image, complexity)
            if variant.get("skipped"):
                pre_skipped_tasks.append((item, "Skipped by Catch2 test configuration"))
            elif getattr(args, "skip_expensive", False) and is_test_expensive_for_backend(test_name, backend, git_root):
                pre_skipped_tasks.append((item, "Skipped (configured as expensive test)"))
            else:
                staged_tasks[tier_int][1].append(item)

    max_workers = args.jobs if (args.jobs is not None and args.jobs > 0) else max(1, min(os.cpu_count() or 4, 8))

    def record_result(test_name, backend, full_name, test_result_path, metrics, proc_success=True, proc_output=""):
        nonlocal all_passed
        duration = metrics.get("duration", 0.0)
        with results_lock:
            results[test_name][backend] = test_result_path
            results[test_name]["_metrics"][backend] = metrics
            if metrics.get("diff_image"):
                results[test_name][f"{backend}_diff"] = metrics["diff_image"]

            dur_str = f" [{duration:.2f}s]" if duration > 0.0 else ""
            print(f"::{full_name}")
            if not proc_success:
                all_passed = False
                print(f"  -> [FAIL] Execution failed: {full_name}{dur_str}")
                if proc_output.strip():
                    print(f"     Output: {proc_output.strip()[:500]}")
            elif metrics.get("skipped"):
                print(f"  -> [SKIP] {backend} ({metrics.get('skip_reason', 'Feature not supported')}){dur_str}")
            elif metrics["passed"]:
                print(
                    f"  -> [PASS] {backend}{dur_str} "
                    f"(RMSE: {metrics['rmse']:.2f}, Diff: {metrics['mismatch_pct']:.2f}%, MaxDiff: {metrics['max_diff']})"
                )
            else:
                all_passed = False
                print(f"  -> [FAIL] {backend}{dur_str}: {metrics['error']}")

            if on_progress:
                on_progress(test_name, backend, metrics, test_result_path, results[test_name].get(f"{backend}_diff"))

    def handle_test_finished(item, proc_success, proc_output, duration=0.0):
        test_name, variant, directory, ref_image, _ = item
        full_name = variant["name"]
        backend = variant["components"][1]

        test_result = os.path.join(directory, f"{backend}.png")
        diff_result = os.path.join(directory, f"{backend}_diff.png")
        skip_file = os.path.join(directory, f"{backend}.skip")

        if proc_success and os.path.exists(skip_file):
            skip_reason = "Feature not supported"
            try:
                with open(skip_file, "r", encoding="utf-8") as sf:
                    line = sf.readline().strip()
                    if line:
                        skip_reason = line
            except Exception:
                pass
            metrics = _make_skip_metrics(skip_reason, duration=duration)
            record_result(test_name, backend, full_name, None, metrics, proc_success=True)
        elif proc_success and os.path.exists(test_result):
            cur_pixel_tol, cur_mismatch_thresh, cur_rmse_thresh = get_test_thresholds(
                test_name,
                git_root,
                args.pixel_tolerance,
                args.mismatch_threshold,
                args.rmse_threshold,
            )
            metrics = check_perceptual_mismatch(
                ref_image,
                test_result,
                diff_output_path=diff_result,
                pixel_tolerance=cur_pixel_tol,
                max_mismatch_pct=cur_mismatch_thresh,
                rmse_threshold=cur_rmse_thresh,
            )
            metrics["duration"] = duration
            metrics["skipped"] = False
            record_result(test_name, backend, full_name, test_result, metrics, proc_success=True)
        else:
            err_detail = proc_output.strip().splitlines()[-1] if (not proc_success and proc_output.strip()) else "Execution failed"
            if proc_success and not os.path.exists(test_result):
                err_detail = "Output image not generated"
            metrics = _make_fail_metrics(err_detail, duration=duration)
            record_result(
                test_name,
                backend,
                full_name,
                test_result if os.path.exists(test_result) else None,
                metrics,
                proc_success=False,
                proc_output=proc_output,
            )

    def run_backend_chunk(backend, chunk):
        remaining_tasks = list(chunk)
        proc_env = os.environ.copy()
        proc_env["LYRA_REPO_ROOT"] = git_root
        proc_env["LYRA_TESTKIT_RUNS_DIR"] = args.directory

        # Prevent CPU thread oversubscription during multi-process batch test runs
        if backend == "softgpu" and "LYRA_SOFTGPU_THREADS" not in proc_env and max_workers > 1:
            soft_threads = max(1, (os.cpu_count() or 4) // max_workers)
            proc_env["LYRA_SOFTGPU_THREADS"] = str(soft_threads)

        while remaining_tasks:
            current_batch = remaining_tasks
            remaining_tasks = []

            task_map = {item[1]["name"]: item for item in current_batch}
            filter_str = ",".join(task_map.keys())
            cmd = [args.executable, f"-tc={filter_str}"]

            try:
                proc = subprocess.Popen(
                    cmd,
                    cwd=git_root,
                    env=proc_env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    encoding="utf-8",
                    bufsize=1,
                )
            except Exception as e:
                for item in current_batch:
                    handle_test_finished(item, False, str(e), 0.0)
                break

            timed_out = threading.Event()
            timer = None
            if timeout_sec and timeout_sec > 0:
                def _on_timeout():
                    timed_out.set()
                    try:
                        proc.kill()
                    except Exception:
                        pass

                timer = threading.Timer(timeout_sec, _on_timeout)
                timer.daemon = True
                timer.start()

            current_test_name = None
            last_completed_item = None
            current_test_output = []
            current_test_start = None
            executed_in_chunk = set()
            pre_start_output = []
            stream_error = None

            try:
                for raw_line in iter(proc.stdout.readline, ""):
                    line = raw_line.rstrip("\r\n")
                    if line.startswith(">>> TEST_START: "):
                        current_test_name = line[len(">>> TEST_START: "):].strip()
                        current_test_output = []
                        current_test_start = time.perf_counter()
                    elif line.startswith(">>> TEST_END: "):
                        status_str = line[len(">>> TEST_END: "):].strip()
                        test_success = status_str == "PASS"
                        duration = (time.perf_counter() - current_test_start) if current_test_start is not None else 0.0
                        if current_test_name in task_map:
                            item = task_map[current_test_name]
                            last_completed_item = (item, duration)
                            handle_test_finished(item, test_success, "\n".join(current_test_output), duration)
                            executed_in_chunk.add(current_test_name)
                        current_test_name = None
                        current_test_output = []
                        current_test_start = None
                    else:
                        if current_test_name is not None:
                            current_test_output.append(line)
                        else:
                            pre_start_output.append(line)
            except Exception as e:
                stream_error = str(e)
            finally:
                if timer is not None:
                    timer.cancel()
                try:
                    proc.stdout.close()
                except Exception:
                    pass
                ret_code = proc.wait()

            if stream_error is not None:
                err_msg = f"Failed reading child process output: {stream_error}"
                if current_test_name and current_test_name in task_map:
                    item = task_map[current_test_name]
                    duration = (time.perf_counter() - current_test_start) if current_test_start is not None else 0.0
                    handle_test_finished(item, False, err_msg, duration)
                    executed_in_chunk.add(current_test_name)
                elif last_completed_item is not None:
                    item, duration = last_completed_item
                    handle_test_finished(item, False, err_msg, duration)
                unexecuted = [item for item in current_batch if item[1]["name"] not in executed_in_chunk]
                for item in unexecuted:
                    handle_test_finished(item, False, err_msg, 0.0)
                break

            if current_test_name and current_test_name in task_map:
                item = task_map[current_test_name]
                if timed_out.is_set():
                    crash_output = f"Timed out after {timeout_sec}s"
                else:
                    crash_output = f"Process terminated unexpectedly with code {ret_code}"
                if current_test_output:
                    crash_output += ":\n" + "\n".join(current_test_output[-10:])
                duration = (time.perf_counter() - current_test_start) if current_test_start is not None else 0.0
                handle_test_finished(item, False, crash_output, duration)
                executed_in_chunk.add(current_test_name)
            elif ret_code != 0 and executed_in_chunk:
                # Child exited abnormally even after emitting its last TEST_END marker.
                reason = f"Process exited abnormally with code {ret_code} after completing test"
                if timed_out.is_set():
                    reason = f"Process timed out after {timeout_sec}s after completing test"
                if last_completed_item is not None:
                    item, duration = last_completed_item
                    handle_test_finished(item, False, reason, duration)
                else:
                    all_passed = False
                    print(f"  -> [FAIL] {reason}")

            unexecuted = [item for item in current_batch if item[1]["name"] not in executed_in_chunk]
            if unexecuted:
                if not executed_in_chunk:
                    # Guarantee forward progress: nothing in this batch even reached TEST_START.
                    if timed_out.is_set():
                        reason = f"Batch timed out after {timeout_sec}s before starting tests"
                    elif ret_code != 0:
                        tail = "\n".join(pre_start_output[-10:])
                        reason = f"Process crashed before starting tests (code {ret_code})" + (f":\n{tail}" if tail else "")
                    else:
                        reason = "Test was not executed by test binary (filter mismatch or internal skip)"

                    # Mark first item failed and only retry remaining if it crashed; if exit code was 0, fail all.
                    if ret_code != 0 and not timed_out.is_set() and len(unexecuted) > 1:
                        handle_test_finished(unexecuted[0], False, reason, 0.0)
                        remaining_tasks = unexecuted[1:]
                    else:
                        for item in unexecuted:
                            handle_test_finished(item, False, reason, 0.0)
                        remaining_tasks = []
                else:
                    remaining_tasks = unexecuted

    # Report pre-skipped tests immediately
    if pre_skipped_tasks:
        print(f"\n>>> Skipping {len(pre_skipped_tasks)} test variant(s)...")
        for item, skip_reason in pre_skipped_tasks:
            test_name, variant, _, _, _ = item
            full_name = variant["name"]
            backend = variant["components"][1]
            metrics = _make_skip_metrics(skip_reason)
            record_result(test_name, backend, full_name, None, metrics, proc_success=True)

    sorted_tiers = [k for k in sorted(staged_tasks.keys()) if len(staged_tasks[k][1]) > 0]
    total_stages = len(sorted_tiers)
    total_tasks_count = sum(len(staged_tasks[k][1]) for k in sorted_tiers)
    print(f">>> Running {total_tasks_count} test variants across {total_stages} stage(s) with {max_workers} parallel workers...")

    for idx, tier_int in enumerate(sorted_tiers, 1):
        tier_name, stage_tasks = staged_tasks[tier_int]
        stage_title = tier_name.capitalize() if tier_name else f"Tier {tier_int}"
        print(f"\n>>> [Stage {idx}/{total_stages}: {stage_title}] Running {len(stage_tasks)} test variants...")

        chunk_size = 2 if tier_int > 0 else 4
        backend_groups = {}
        for item in stage_tasks:
            backend = item[1]["components"][1]
            backend_groups.setdefault(backend, []).append(item)

        backend_chunks = {backend: [] for backend in backend_groups}
        for backend, b_tasks in backend_groups.items():
            b_tasks.sort(key=lambda it: (get_test_sort_key(it[0], git_root), it[1]["name"]))
            for i in range(0, len(b_tasks), chunk_size):
                backend_chunks[backend].append((backend, b_tasks[i : i + chunk_size]))

        batches = []
        max_chunks = max((len(c) for c in backend_chunks.values()), default=0)
        for i in range(max_chunks):
            for backend in ["softgpu", "metal", "d3d12", "vulkan"]:
                if backend in backend_chunks and i < len(backend_chunks[backend]):
                    batches.append(backend_chunks[backend][i])

        with concurrent.futures.ThreadPoolExecutor(max_workers=max_workers) as executor:
            futures = {
                executor.submit(run_backend_chunk, backend, chunk): chunk
                for backend, chunk in batches
            }
            for fut in concurrent.futures.as_completed(futures):
                chunk = futures[fut]
                try:
                    fut.result()
                except Exception as e:
                    err_msg = f"Worker failed with unexpected exception: {e}"
                    for item in chunk:
                        test_name, variant = item[0], item[1]
                        backend = variant["components"][1]
                        with results_lock:
                            already_recorded = backend in results.get(test_name, {}).get("_metrics", {})
                        if not already_recorded:
                            handle_test_finished(item, False, err_msg, 0.0)
                    all_passed = False

    # Reconcile all scheduled variants against terminal results
    for tier_int in sorted_tiers:
        _, stage_tasks = staged_tasks[tier_int]
        for item in stage_tasks:
            test_name, variant = item[0], item[1]
            backend = variant["components"][1]
            with results_lock:
                has_terminal = backend in results.get(test_name, {}).get("_metrics", {})
            if not has_terminal:
                handle_test_finished(item, False, "No terminal result recorded for scheduled variant", 0.0)

    return results, all_passed
