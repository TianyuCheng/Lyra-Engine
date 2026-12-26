"""Regression tests for testkit.runner failure handling (C5)."""

import os
import re
import stat
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))
import runtest
from testkit.runner import filter_rhi_tests, run_rhi_tests


def _make_exec(directory, name, body):
    path = os.path.join(directory, name)
    with open(path, "w", encoding="utf-8") as f:
        f.write("#!/usr/bin/env python3\n" + body)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
    return path


def _make_args(runs_dir, executable, include_long=False):
    return types.SimpleNamespace(
        directory=runs_dir,
        executable=executable,
        jobs=1,
        timeout=10,
        include_long=include_long,
    )


class RunnerRegressionTests(unittest.TestCase):
    def test_cli_defaults_and_flags(self):
        with patch.dict(os.environ, {}, clear=True):
            args = runtest.parse_args(["/tmp/lyra-rhi-tests"])
            self.assertFalse(args.headless)
            self.assertFalse(args.include_long)

            args = runtest.parse_args(["/tmp/lyra-rhi-tests", "--headless", "--include-long"])
            self.assertTrue(args.headless)
            self.assertTrue(args.include_long)

        with patch.dict(os.environ, {"LYRA_TESTKIT_INCLUDE_LONG": "1", "LYRA_TESTKIT_HEADLESS": "1", "LYRA_TESTKIT_PATTERN": "softgpu"}, clear=True):
            args = runtest.parse_args(["/tmp/lyra-rhi-tests"])
            self.assertTrue(args.include_long)
            self.assertFalse(runtest._resolve_interactive(args))
            self.assertIsNotNone(args.pattern)
            self.assertEqual(args.pattern.pattern, "softgpu")

            args = runtest.parse_args(["/tmp/lyra-rhi-tests", "--pattern", "d3d12|vulkan"])
            self.assertEqual(args.pattern.pattern, "d3d12|vulkan")
    @patch.dict(os.environ, {"LYRA_TESTKIT_FILTER": "metal"})
    def test_exclude_regex_combines_with_name_filter(self):
        names = ["rhi::metal::path_tracer", "rhi::metal::ray_tracing", "rhi::metal::forward", "rhi::vulkan::forward"]
        tests = [{"name": name, "components": name.split("::")} for name in names]
        self.assertEqual(filter_rhi_tests(tests), tests[:3])
        self.assertEqual(filter_rhi_tests(tests, re.compile("path_tracer|ray_tracing$")), [tests[2]])

    def test_pattern_regex_filters_backends_and_combines_with_exclude(self):
        names = [
            "rhi::softgpu::pipeline_basic",
            "rhi::softgpu::path_tracer",
            "rhi::d3d12::pipeline_basic",
            "rhi::vulkan::pipeline_basic",
            "rhi::metal::pipeline_basic",
        ]
        tests = [{"name": name, "components": name.split("::")} for name in names]
        with patch.dict(os.environ, {}, clear=True):
            self.assertEqual(
                filter_rhi_tests(tests, pattern=re.compile("softgpu")),
                tests[:2],
            )
            self.assertEqual(
                filter_rhi_tests(tests, pattern=re.compile("d3d12|vulkan")),
                tests[2:4],
            )
            self.assertEqual(
                filter_rhi_tests(tests, exclude=re.compile("path_tracer"), pattern=re.compile("softgpu")),
                [tests[0]],
            )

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
