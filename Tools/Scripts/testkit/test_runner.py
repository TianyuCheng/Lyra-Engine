"""Regression tests for testkit.runner failure handling (C5)."""

import os
import stat
import sys
import tempfile
import types
import unittest

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
from testkit.runner import run_rhi_tests


def _make_exec(directory, name, body):
    path = os.path.join(directory, name)
    with open(path, "w", encoding="utf-8") as f:
        f.write("#!/usr/bin/env python3\n" + body)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
    return path


def _make_args(runs_dir, executable):
    return types.SimpleNamespace(
        directory=runs_dir,
        executable=executable,
        jobs=1,
        timeout=10,
        skip_expensive=False,
        pixel_tolerance=1,
        mismatch_threshold=0.1,
        rmse_threshold=1.0,
    )


class RunnerRegressionTests(unittest.TestCase):
    def _single_bucket(self):
        return {
            "dummy": [
                {"name": "dummy::metal", "components": ["dummy", "metal"], "skipped": False}
            ]
        }

    def test_abnormal_exit_after_test_end_fails(self):
        with tempfile.TemporaryDirectory() as d:
            exe = _make_exec(
                d,
                "exit7.py",
                (
                    "import os, sys\n"
                    "out_dir = os.path.join(os.environ['LYRA_TESTKIT_RUNS_DIR'], 'dummy')\n"
                    "os.makedirs(out_dir, exist_ok=True)\n"
                    "with open(os.path.join(out_dir, 'metal.skip'), 'w') as f:\n"
                    "    f.write('unsupported\\n')\n"
                    "print('>>> TEST_START: dummy::metal', flush=True)\n"
                    "print('>>> TEST_END: PASS', flush=True)\n"
                    "sys.exit(7)\n"
                ),
            )
            results, all_passed = run_rhi_tests(_make_args(os.path.join(d, "runs"), exe), self._single_bucket())
            self.assertFalse(all_passed)
            self.assertFalse(results["dummy"]["_metrics"]["metal"]["passed"])

    def test_invalid_utf8_stream_fails(self):
        with tempfile.TemporaryDirectory() as d:
            exe = _make_exec(
                d,
                "bad_utf8.py",
                (
                    "import sys\n"
                    "sys.stdout.buffer.write(b'>>> TEST_START: dummy::metal\\n\\xff\\n>>> TEST_END: PASS\\n')\n"
                    "sys.stdout.buffer.flush()\n"
                ),
            )
            results, all_passed = run_rhi_tests(_make_args(os.path.join(d, "runs"), exe), self._single_bucket())
            self.assertFalse(all_passed)
            self.assertFalse(results["dummy"]["_metrics"]["metal"]["passed"])

    def test_zero_match_filter_fails(self):
        with tempfile.TemporaryDirectory() as d:
            exe = _make_exec(d, "noop.py", "import sys\nsys.exit(0)\n")
            results, all_passed = run_rhi_tests(_make_args(os.path.join(d, "runs"), exe), self._single_bucket())
            self.assertFalse(all_passed)
            self.assertFalse(results["dummy"]["_metrics"]["metal"]["passed"])

    def test_valid_skip_stays_explicit(self):
        with tempfile.TemporaryDirectory() as d:
            exe = _make_exec(
                d,
                "skip.py",
                (
                    "import os, sys\n"
                    "out_dir = os.path.join(os.environ['LYRA_TESTKIT_RUNS_DIR'], 'dummy')\n"
                    "os.makedirs(out_dir, exist_ok=True)\n"
                    "with open(os.path.join(out_dir, 'metal.skip'), 'w') as f:\n"
                    "    f.write('not supported on backend\\n')\n"
                    "print('>>> TEST_START: dummy::metal', flush=True)\n"
                    "print('>>> TEST_END: PASS', flush=True)\n"
                    "sys.exit(0)\n"
                ),
            )
            results, all_passed = run_rhi_tests(_make_args(os.path.join(d, "runs"), exe), self._single_bucket())
            self.assertTrue(all_passed)
            self.assertTrue(results["dummy"]["_metrics"]["metal"]["skipped"])


if __name__ == "__main__":
    unittest.main()
