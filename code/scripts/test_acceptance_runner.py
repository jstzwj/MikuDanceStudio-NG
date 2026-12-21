"""Self-tests for the automated acceptance runner and its helper modules."""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import acceptance_image  # noqa: E402
import process_exit_guard as guard  # noqa: E402
import run_auto_acceptance as runner  # noqa: E402


def write(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False), encoding="utf-8")


class ImageTests(unittest.TestCase):
    def test_rgba_roundtrip_and_identical_compare(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            image = bytes([10, 20, 30, 255, 40, 50, 60, 255] * 4)
            path = root / "a.png"
            path.write_bytes(acceptance_image.encode_png_rgba(4, 2, image))
            info = acceptance_image.read_png_info(path)
            self.assertEqual((info["width"], info["height"], info["color_type"]), (4, 2, 6))
            decoded = acceptance_image.decode_png(path)
            self.assertEqual(decoded["pixels"], bytearray(image))
            diff_path = root / "diff.png"
            result = acceptance_image.compare_png(path, path, diff_path)
            self.assertTrue(result["dimensions_match"])
            self.assertEqual(result["mae"], 0)
            self.assertEqual(result["changed_pixels"], 0)
            self.assertTrue(diff_path.exists())

    def test_compare_reports_changed_pixels_and_diff(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "a.png"
            b = root / "b.png"
            a.write_bytes(acceptance_image.encode_png_rgba(2, 2, bytes([0, 0, 0, 255] * 4)))
            b.write_bytes(
                acceptance_image.encode_png_rgba(
                    2, 2, bytes([0, 0, 0, 255] * 3 + [100, 0, 0, 255])
                )
            )
            diff = root / "diff.png"
            result = acceptance_image.compare_png(a, b, diff)
            self.assertEqual(result["changed_pixels"], 1)
            self.assertAlmostEqual(result["changed_ratio"], 0.25)
            self.assertEqual(result["max_error"], 100)
            self.assertGreater(result["mae"], 0)
            self.assertTrue(diff.exists())
            self.assertEqual(acceptance_image.read_png_info(diff)["width"], 2)

    def test_dimension_mismatch_is_explicit(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = root / "a.png"
            b = root / "b.png"
            a.write_bytes(acceptance_image.encode_png_rgba(1, 1, bytes([0, 0, 0, 255])))
            b.write_bytes(acceptance_image.encode_png_rgba(1, 2, bytes([0, 0, 0, 255] * 2)))
            result = acceptance_image.compare_png(a, b)
            self.assertFalse(result["dimensions_match"])
            self.assertIsNone(result["mae"])


class CTestParsingTests(unittest.TestCase):
    def test_classify_ui_and_unit(self):
        self.assertEqual(runner.classify_test("qt_menu", {"p4", "qt"}), "ui")
        self.assertEqual(runner.classify_test("velvet_ui_capture", {"velvet"}), "ui")
        self.assertEqual(runner.classify_test("editor_overlay", set()), "ui")
        self.assertEqual(runner.classify_test("rt_path_tracer", {"cpu", "rt"}), "unit")
        self.assertEqual(runner.classify_test("release_contract", set()), "unit")

    def test_parse_junit_separates_ui_unit_and_skipped(self):
        xml = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="tests" tests="4">
  <testcase name="qt_menu" status="run" time="2.5"/>
  <testcase name="velvet_ui_capture" status="run" time="1.0"><failure message="boom"/></testcase>
  <testcase name="rt_path_tracer" status="run" time="0.25"/>
  <testcase name="qt_native_input" status="notrun" time="0"/>
</testsuite>"""
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "junit.xml"
            path.write_text(xml, encoding="utf-8")
            labels = {
                "qt_menu": {"p4", "qt"},
                "velvet_ui_capture": {"velvet"},
                "rt_path_tracer": {"cpu", "rt"},
                "qt_native_input": {"hidden", "qt"},
            }
            parsed = runner.parse_junit(path, labels)
            self.assertEqual(parsed["total"], 4)
            self.assertEqual(parsed["passed"], 2)
            self.assertEqual(parsed["failed_count"], 1)
            self.assertEqual(parsed["skipped"], 1)
            self.assertEqual(parsed["failed"], ["velvet_ui_capture"])
            self.assertEqual(parsed["skipped_tests"], ["qt_native_input"])
            self.assertEqual(parsed["ui"]["total"], 3)
            self.assertEqual(parsed["ui"]["failed"], 1)
            self.assertEqual(parsed["unit"]["total"], 1)
            self.assertEqual(parsed["unit"]["passed"], 1)

    def test_ninja_missing_rules_detects_absent_rules_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            (build / "CMakeFiles").mkdir()
            (build / "build.ninja").write_text(
                "build a.obj: CXX_COMPILER__a_unscanned_Release a.cpp\n"
                "build all: phony a.obj\n"
                "rule INLINE_RULE\n  command = echo hi\n",
                encoding="utf-8",
            )
            missing = runner.ninja_missing_rules(build)
            self.assertEqual(missing, ["CXX_COMPILER__a_unscanned_Release"])

    def test_rt_parity_full_gate_is_reported_separately(self):
        xml = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="tests" tests="3">
  <testcase name="rt_parity_ab_gate" status="run" time="812.5"/>
  <testcase name="rt_parity_ab_quick" status="run" time="90.0"/>
  <testcase name="qt_menu" status="run" time="14.0"/>
</testsuite>"""
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "junit.xml"
            path.write_text(xml, encoding="utf-8")
            parsed = runner.parse_junit(path, {"rt_parity_ab_gate": {"gpu", "rt", "parity", "slow"}})
            gate = runner.summarize_rt_parity_gate(parsed)
            self.assertEqual(gate["id"], "rt_parity_full_gate")
            self.assertEqual(gate["status"], "passed")
            self.assertEqual(gate["duration_s"], 812.5)
            self.assertEqual(gate["labels"], ["gpu", "parity", "rt", "slow"])
            self.assertIn("--samples 32", gate["command"])

    def test_rt_parity_full_gate_missing_or_skipped_is_not_passed(self):
        xml = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="tests" tests="2">
  <testcase name="rt_parity_ab_gate" status="notrun" time="0"><skipped/></testcase>
  <testcase name="qt_menu" status="run" time="1.0"/>
</testsuite>"""
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "junit.xml"
            path.write_text(xml, encoding="utf-8")
            parsed = runner.parse_junit(path, {})
            skipped = runner.summarize_rt_parity_gate(parsed)
            self.assertEqual(skipped["status"], "skipped")
            self.assertIn("未验证", skipped["tail"])
            missing = runner.summarize_rt_parity_gate({"tests": [{"name": "qt_menu", "outcome": "passed"}]})
            self.assertEqual(missing["status"], "missing")
            self.assertIn("未运行", missing["tail"])

    def test_ninja_missing_rules_accepts_complete_rules_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            (build / "CMakeFiles").mkdir()
            (build / "build.ninja").write_text(
                "build a.obj: CXX_COMPILER__a_unscanned_Release a.cpp\n"
                "build all: phony a.obj\n"
                "rule INLINE_RULE\n  command = echo hi\n",
                encoding="utf-8",
            )
            (build / "CMakeFiles" / "rules.ninja").write_text(
                "rule CXX_COMPILER__a_unscanned_Release\n  command = cl $in\n",
                encoding="utf-8",
            )
            self.assertEqual(runner.ninja_missing_rules(build), [])


class UpdateDecisionTests(unittest.TestCase):
    def snapshot(self, *, dirty=False, fingerprint="local-1", head="head-1"):
        return {
            "head": head,
            "worktree_fingerprint": fingerprint,
            "has_local_changes": dirty,
        }

    def test_first_run_evaluates_clean_local(self):
        update, phases = runner.decide_phases(
            None, self.snapshot(), {"sha": "head-1"}, "env-1"
        )
        self.assertEqual(update["decision"], "run")
        self.assertEqual(phases, ["local"])
        self.assertEqual(update["reason"], "first_evaluation")

    def test_no_new_update_is_skipped(self):
        previous = {
            "worktree_fingerprint": "local-1",
            "toolchain_fingerprint": "env-1",
            "remote_sha": "head-1",
            "run_id": "previous",
        }
        update, phases = runner.decide_phases(
            previous, self.snapshot(), {"sha": "head-1"}, "env-1"
        )
        self.assertEqual(update["decision"], "skip_no_update")
        self.assertEqual(phases, [])

    def test_toolchain_change_triggers_run(self):
        previous = {
            "worktree_fingerprint": "local-1",
            "toolchain_fingerprint": "env-1",
            "remote_sha": "head-1",
        }
        update, phases = runner.decide_phases(
            previous, self.snapshot(), {"sha": "head-1"}, "env-2"
        )
        self.assertEqual(update["decision"], "run")
        self.assertEqual(phases, ["local"])

    def test_clean_ahead_remote_tests_latest_remote_commit(self):
        previous = {
            "worktree_fingerprint": "local-1",
            "toolchain_fingerprint": "env-1",
            "remote_sha": "head-1",
        }
        update, phases = runner.decide_phases(
            previous, self.snapshot(), {"sha": "remote-2"}, "env-1"
        )
        self.assertEqual(update["decision"], "run")
        self.assertEqual(phases, ["remote"])
        self.assertTrue(update["remote_changed"])

    def test_dirty_worktree_and_new_remote_tests_both_snapshots(self):
        previous = {
            "worktree_fingerprint": "local-1",
            "toolchain_fingerprint": "env-1",
            "remote_sha": "head-1",
        }
        update, phases = runner.decide_phases(
            previous,
            self.snapshot(dirty=True, fingerprint="local-2"),
            {"sha": "remote-2"},
            "env-1",
        )
        self.assertEqual(phases, ["local", "remote"])

    def test_dirty_worktree_only_change(self):
        previous = {
            "worktree_fingerprint": "local-1",
            "toolchain_fingerprint": "env-1",
            "remote_sha": "head-1",
        }
        update, phases = runner.decide_phases(
            previous,
            self.snapshot(dirty=True, fingerprint="local-2"),
            {"sha": "head-1"},
            "env-1",
        )
        self.assertEqual(phases, ["local"])

    def test_unreachable_remote_still_detects_local_changes(self):
        previous = {
            "worktree_fingerprint": "local-1",
            "toolchain_fingerprint": "env-1",
        }
        update, phases = runner.decide_phases(
            previous,
            self.snapshot(dirty=True, fingerprint="local-2"),
            {"sha": None, "error": "network"},
            "env-1",
        )
        self.assertEqual(phases, ["local"])
        self.assertFalse(update["remote_differs_from_head"])


class MirrorSyncTests(unittest.TestCase):
    def test_sync_copies_changes_refreshes_mtime_and_deletes_stale_files(self):
        import time

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "src"
            dest = root / "dst"
            (source / "code").mkdir(parents=True)
            (source / "out").mkdir()
            (source / "code" / "a.cpp").write_text("one", encoding="utf-8")
            (source / "code" / "drop.cpp").write_text("drop", encoding="utf-8")
            (source / "out" / "ignored.txt").write_text("ignored", encoding="utf-8")
            first = runner.sync_source_tree(source, dest, [".git", "out"])
            self.assertEqual(first["copied"], 2)
            self.assertFalse((dest / "out").exists())
            old_time = time.time() - 3600
            os.utime(dest / "code" / "a.cpp", (old_time, old_time))
            # Simulate another agent editing the source while an object built
            # from our older mirror is newer than the source's original mtime.
            (source / "code" / "a.cpp").write_text("two", encoding="utf-8")
            (source / "code" / "drop.cpp").unlink()
            (source / "code" / "new.cpp").write_text("new", encoding="utf-8")
            second = runner.sync_source_tree(source, dest, [".git", "out"])
            self.assertEqual(second["copied"], 2)
            self.assertEqual(second["deleted"], 1)
            self.assertEqual((dest / "code" / "a.cpp").read_text(encoding="utf-8"), "two")
            self.assertGreater((dest / "code" / "a.cpp").stat().st_mtime, old_time + 60)
            self.assertFalse((dest / "code" / "drop.cpp").exists())
            self.assertTrue((dest / "code" / "new.cpp").exists())


class CycleOutputTests(unittest.TestCase):
    def test_successful_evaluation_clears_failure_pointer(self):
        with tempfile.TemporaryDirectory() as tmp:
            evidence = Path(tmp)
            empty_ctest = {
                "total": 0,
                "passed": 0,
                "failed_count": 0,
                "skipped": 0,
                "duration_s": 0.0,
                "failed": [],
                "skipped_tests": [],
                "tests": [],
                "ui": {"total": 0, "passed": 0, "failed": 0, "skipped": 0, "duration_s": 0.0, "failed_names": []},
                "unit": {"total": 0, "passed": 0, "failed": 0, "skipped": 0, "duration_s": 0.0, "failed_names": []},
            }
            report = {
                "run_id": "ok",
                "trigger": "manual",
                "started_at": "2026-12-20T10:00:00+08:00",
                "ended_at": "2026-12-20T10:01:00+08:00",
                "duration_s": 60,
                "status": "passed",
                "update": {},
                "environment": {},
                "snapshot_start": {"head": "h", "branch": "main", "worktree_fingerprint": "f", "status_count": 0},
                "snapshot_end": {},
                "source_changed_during_run": False,
                "remote": {},
                "work_root": "W",
                "build_dir": "B",
                "silent": True,
                "phases": [
                    {
                        "phase": "local",
                        "visual": {"count": 0, "screenshots": [], "baseline": {"created": [], "unchanged": [], "changed": [], "missing": []}},
                    }
                ],
                "steps": [],
                "gates": [],
                "ctest": empty_ctest,
                "visual_changes": [],
                "bug_candidates": [],
                "bug_signature": "",
                "failed_count": 0,
                "blocked_count": 0,
                "warning_count": 0,
                "limitations": [],
            }
            report_dir = evidence / "runs" / "ok"
            report_dir.mkdir(parents=True)
            write(evidence / "latest_failure.json", {"run_id": "old"})
            runner.write_cycle_outputs(evidence, report, report_dir)
            self.assertFalse((evidence / "latest_failure.json").exists())


class ProcessExitGuardTests(unittest.TestCase):
    """Real-process tests: the guard must wait, kill, and re-scan."""

    def setUp(self):
        if os.name != "nt":
            self.skipTest("Windows process tests")
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.exe = root / "MDSGuardTest.exe"
        ping = shutil.which("ping.exe")
        if ping is None:
            self.skipTest("ping.exe not found")
        shutil.copyfile(ping, self.exe)
        self.name = "MDSGuardTest.exe"

    def tearDown(self):
        # Belt and braces: never leave a test process behind.
        guard.assert_clean(names=[self.name], kill=True, wait_timeout=2.0)
        self.tmp.cleanup()

    def test_run_clean_exit_passes_and_scans_empty(self):
        result = guard.run_and_assert_exit(
            [str(self.exe), "-n", "2", "127.0.0.1"],
            timeout=20,
            include_editor_names=False,
            extra_watch_names=[self.name],
        )
        self.assertTrue(result["passed"], result)
        self.assertEqual(result["exit_code"], 0)
        self.assertFalse(result["timed_out"])
        self.assertEqual(result["residue_before"], [])
        self.assertEqual(result["residue_after"], [])
        self.assertEqual(guard.list_processes(names=[self.name]), [])

    def test_run_timeout_kills_tree_and_fails(self):
        result = guard.run_and_assert_exit(
            [str(self.exe), "-n", "120", "127.0.0.1"],
            timeout=1,
            include_editor_names=False,
            extra_watch_names=[self.name],
        )
        self.assertFalse(result["passed"])
        self.assertTrue(result["timed_out"])
        self.assertIn("timeout", result["reasons"])
        self.assertEqual(result["residue_after"], [])
        self.assertEqual(guard.list_processes(names=[self.name]), [])

    def test_assert_clean_detects_and_kills_residue(self):
        proc = subprocess.Popen(
            [str(self.exe), "-n", "120", "127.0.0.1"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            creationflags=guard.CREATE_NO_WINDOW,
        )
        try:
            time.sleep(0.5)
            self.assertTrue(guard.pid_alive(proc.pid))
            result = guard.assert_clean(names=[self.name], kill=True, wait_timeout=2.0)
            self.assertFalse(result["passed"])
            self.assertEqual(result["status"], "residue_cleaned")
            self.assertGreaterEqual(len(result["residue_before"]), 1)
            self.assertEqual(result["residue_after"], [])
            self.assertIn(proc.pid, result["killed"])
            self.assertFalse(guard.pid_alive(proc.pid))
            second = guard.assert_clean(names=[self.name], kill=True)
            self.assertTrue(second["passed"])
            self.assertEqual(second["status"], "passed")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()

    def test_wait_for_exit_times_out_against_a_live_process(self):
        proc = subprocess.Popen(
            [str(self.exe), "-n", "60", "127.0.0.1"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            creationflags=guard.CREATE_NO_WINDOW,
        )
        try:
            self.assertFalse(guard.wait_for_exit([proc.pid], timeout=0.3, poll=0.1))
            guard.kill_tree(proc.pid)
            self.assertTrue(guard.wait_for_exit([proc.pid], timeout=5.0))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    unittest.main(verbosity=2)
