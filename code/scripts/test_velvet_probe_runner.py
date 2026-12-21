"""Tests for run_velvet_probe.py: stdout capture, timeout tree kill, residue scan."""

from __future__ import annotations

import importlib.util
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "run_velvet_probe", ROOT / "code" / "scripts" / "run_velvet_probe.py"
)
RUNNER = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(RUNNER)


class RunnerTests(unittest.TestCase):
    def test_monitor_captures_output(self):
        result = RUNNER.monitor(
            [sys.executable, "-c", "print('hello-probe')"],
            Path(sys.executable).name,
            "no-such-needle",
            timeout=15,
        )
        self.assertFalse(result["timed_out"])
        self.assertEqual(result["returncode"], 0)
        self.assertIn("hello-probe", result["stdout"])
        self.assertEqual(result["residue"], [])

    def test_monitor_timeout_kills_process_tree(self):
        token = f"velvet-probe-timeout-{time.time_ns()}"
        code = f"import time; time.sleep(60)  # {token}"
        started = time.monotonic()
        result = RUNNER.monitor(
            [sys.executable, "-c", code], Path(sys.executable).name, token, timeout=1.0
        )
        self.assertTrue(result["timed_out"])
        self.assertIsNotNone(result["returncode"])
        self.assertLess(time.monotonic() - started, 20)
        # The killed process must not survive as a residue.
        self.assertEqual(RUNNER.scan_residue(Path(sys.executable).name, token), [])

    @unittest.skipUnless(sys.platform.startswith("win"), "residue scan uses WMI")
    def test_residue_scan_finds_and_cleanup_removes(self):
        token = f"velvet-probe-residue-{time.time_ns()}"
        code = f"import time; time.sleep(60)  # {token}"
        process = __import__("subprocess").Popen([sys.executable, "-c", code])
        try:
            found: list[int] = []
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                found = RUNNER.scan_residue(Path(sys.executable).name, token)
                if found:
                    break
                time.sleep(0.2)
            self.assertIn(process.pid, found)
            for pid in found:
                RUNNER.kill_tree(pid)
            process.wait(timeout=15)
            self.assertEqual(RUNNER.scan_residue(Path(sys.executable).name, token), [])
        finally:
            if process.poll() is None:
                RUNNER.kill_tree(process.pid)
                process.wait(timeout=15)

    def test_missing_exe_is_a_setup_error(self):
        with self.assertRaises(FileNotFoundError):
            RUNNER.run_probe(
                ROOT / "out" / "scratch" / "no-such-exe" / "missing.exe",
                ROOT / "out" / "scratch" / "no-such-exe" / "probe",
                ROOT / "res" / "assets",
                timeout=5,
            )


if __name__ == "__main__":
    unittest.main()
