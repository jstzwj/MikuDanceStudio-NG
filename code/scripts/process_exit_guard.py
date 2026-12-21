"""Process exit guard for MikuDanceStudioNG probes and automated tests.

Why this exists
---------------
A probe can close its window, return exit code 0, or print a success log while
the editor process (``MikuDanceStudioNG.exe``) is still alive.  Closing a
window is not the same as process exit.  Every script that launches the editor
or a test executable must, after closing it:

1. wait for the process (tree) to exit;
2. treat a timeout as a failure and terminate the process tree;
3. scan the real process table by executable name/path/command line to confirm
   there is no matching process left;
4. if a residual process is found, record it, terminate it and report failure.

This module is standard-library only and works on Windows (via PowerShell CIM
and ``taskkill``); on POSIX it falls back to ``ps``/``killpg``.  It can be used
both as a library and as a CLI guard around probe scripts::

    python code/scripts/process_exit_guard.py assert-clean --json report.json
    python code/scripts/process_exit_guard.py run --timeout 120 --json probe.json -- \
        out/dist/MikuDanceStudioNG.exe --ui=velvet --velvet-probe out/scratch/x/probe

``assert-clean`` exits 0 only when no matching process existed.  A residual
process is terminated (unless ``--no-kill``), recorded, and exit code 1 is
returned even after cleanup succeeded.  Exit code 2 means cleanup or scanning
itself failed.
"""

from __future__ import annotations

import argparse
import ctypes
import fnmatch
import json
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

# Processes that represent the editor or its probes.  Both the deployed name
# and the hyphenated variant are matched.
EDITOR_NAME_PATTERNS = ("MikuDanceStudioNG.exe", "MikuDanceStudio-NG*.exe")
CREATE_NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)


def _decode(data: bytes) -> str:
    for encoding in ("utf-8", "mbcs", "utf-8-sig"):
        try:
            return data.decode(encoding)
        except (UnicodeDecodeError, LookupError):
            continue
    return data.decode("utf-8", errors="replace")


def _ps_args(script: str, timeout: float = 60.0) -> tuple[int, str, str]:
    """Run a PowerShell snippet hidden and return (rc, stdout, stderr)."""
    prefix = (
        "$ErrorActionPreference='Stop';"
        "$OutputEncoding=[Text.UTF8Encoding]::new($false);"
        "[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
    )
    proc = subprocess.run(
        ["powershell", "-NoProfile", "-NonInteractive", "-Command", prefix + script],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
        creationflags=CREATE_NO_WINDOW,
    )
    return proc.returncode, _decode(proc.stdout), _decode(proc.stderr)


def _escape_ps(text: str) -> str:
    return str(text).replace("'", "''")


def list_processes(
    names: tuple[str, ...] | list[str] = (),
    path_prefixes: tuple[str, ...] | list[str] = (),
    cmdline_contains: tuple[str, ...] | list[str] = (),
    exclude_pids: tuple[int, ...] | list[int] = (),
    name_patterns: tuple[str, ...] | list[str] | None = None,
) -> list[dict]:
    """Return live processes matching any of the given filters.

    ``names`` is an exact-file-name list; ``name_patterns`` supports wildcards.
    ``path_prefixes`` matches ExecutablePath prefix (case-insensitive);
    ``cmdline_contains`` is a case-insensitive substring check.  If every
    filter is empty, nothing is returned (never "all processes").
    """
    if name_patterns is not None:
        patterns = list(name_patterns)
    else:
        # Treat entries containing '*' or '?' as wildcard patterns.
        patterns = []
        for name in names:
            if "*" in name or "?" in name:
                patterns.append(name)
            else:
                patterns.append(name)
    exact_names = [p for p in patterns if "*" not in p and "?" not in p]
    wildcard_names = [p for p in patterns if "*" in p or "?" in p]
    prefixes = [p.replace("/", "\\").rstrip("\\") for p in path_prefixes if p]
    needles = [c.lower() for c in cmdline_contains if c]
    exclude = {int(p) for p in exclude_pids}
    if not (exact_names or wildcard_names or prefixes or needles):
        return []

    if os.name == "nt":
        clauses = []
        if exact_names:
            joined = ",".join(f"'{_escape_ps(n)}'" for n in exact_names)
            clauses.append(f"$_.Name -in @({joined})")
        for pattern in wildcard_names:
            clauses.append(f"$_.Name -like '{_escape_ps(pattern)}'")
        for prefix in prefixes:
            clauses.append(
                f"($_.ExecutablePath -and $_.ExecutablePath.StartsWith('{_escape_ps(prefix)}', 'OrdinalIgnoreCase'))"
            )
        for needle in needles:
            clauses.append(f"($_.CommandLine -and $_.CommandLine.ToLower().Contains('{_escape_ps(needle)}'))")
        where = " -or ".join(clauses)
        script = (
            "Get-CimInstance Win32_Process | Where-Object { "
            + where
            + " } | Select-Object ProcessId,ParentProcessId,Name,ExecutablePath,CommandLine,CreationDate"
            + " | ConvertTo-Json -Compress"
        )
        rc, out, err = _ps_args(script)
        if rc != 0:
            raise RuntimeError(f"process scan failed (rc={rc}): {err.strip()[:500]}")
        out = out.strip()
        if not out:
            return []
        parsed = json.loads(out)
        if isinstance(parsed, dict):
            parsed = [parsed]
        result = []
        for item in parsed:
            if not isinstance(item, dict):
                continue
            try:
                pid = int(item.get("ProcessId", 0))
            except (TypeError, ValueError):
                continue
            if pid <= 0 or pid in exclude:
                continue
            result.append(item)
        return result

    # POSIX fallback.
    proc = subprocess.run(
        ["ps", "-eo", "pid=,ppid=,comm=,args="],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=30,
    )
    result = []
    for line in _decode(proc.stdout).splitlines():
        parts = line.strip().split(None, 3)
        if len(parts) < 4:
            continue
        try:
            pid, ppid = int(parts[0]), int(parts[1])
        except ValueError:
            continue
        if pid in exclude or pid == os.getpid():
            continue
        comm, args = parts[2], parts[3]
        low = args.lower()
        if any(fnmatch.fnmatch(comm, p) for p in exact_names + wildcard_names):
            result.append({"ProcessId": pid, "ParentProcessId": ppid, "Name": comm, "ExecutablePath": "", "CommandLine": args})
            continue
        if any(low.startswith(p.lower()) for p in prefixes) or any(n in low for n in needles):
            result.append({"ProcessId": pid, "ParentProcessId": ppid, "Name": comm, "ExecutablePath": "", "CommandLine": args})
    return result


def pid_alive(pid: int) -> bool:
    if not pid or pid <= 0:
        return False
    if os.name == "nt":
        kernel32 = ctypes.windll.kernel32
        handle = kernel32.OpenProcess(0x1000, False, int(pid))
        if not handle:
            return False
        try:
            code = ctypes.c_ulong(0)
            if not kernel32.GetExitCodeProcess(handle, ctypes.byref(code)):
                return False
            return code.value == 259
        finally:
            kernel32.CloseHandle(handle)
    try:
        os.kill(int(pid), 0)
    except OSError:
        return False
    return True


def kill_tree(pid: int, timeout: float = 10.0) -> bool:
    """Forcefully terminate a process tree and wait until the PID is gone."""
    pid = int(pid)
    if pid <= 0 or pid == os.getpid():
        return False
    try:
        if os.name == "nt":
            subprocess.run(
                ["taskkill", "/PID", str(pid), "/T", "/F"],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=timeout,
                creationflags=CREATE_NO_WINDOW,
            )
        else:
            os.killpg(os.getpgid(pid), signal.SIGKILL)
    except (OSError, subprocess.SubprocessError):
        pass
    # Poll briefly: kill is asynchronous and taskkill can return before exit.
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        if not pid_alive(pid):
            return True
        time.sleep(0.1)
    return not pid_alive(pid)


def wait_for_exit(pids, timeout: float = 10.0, poll: float = 0.2) -> bool:
    """Wait until all PIDs exited; return False on timeout."""
    deadline = time.monotonic() + max(0.0, timeout)
    pending = [int(p) for p in pids if int(p) > 0]
    while pending:
        pending = [p for p in pending if pid_alive(p)]
        if not pending:
            return True
        if time.monotonic() >= deadline:
            return False
        time.sleep(poll)
    return True


def assert_clean(
    *,
    names: tuple[str, ...] | list[str] = (),
    path_prefixes: tuple[str, ...] | list[str] = (),
    cmdline_contains: tuple[str, ...] | list[str] = (),
    exclude_pids: tuple[int, ...] | list[int] = (),
    kill: bool = True,
    wait_timeout: float = 5.0,
    report_path: str | Path | None = None,
) -> dict:
    """Scan for residual matching processes, kill them and report failure.

    Returns a dict with ``passed`` (no residual existed at scan time),
    ``residue_before``, ``killed``, ``residue_after``, ``scan_errors`` and
    ``status`` ("passed" | "residue_cleaned" | "residue_remains" | "scan_error").
    """
    result: dict = {
        "checked_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "filters": {
            "names": list(names),
            "path_prefixes": list(path_prefixes),
            "cmdline_contains": list(cmdline_contains),
            "exclude_pids": list(exclude_pids),
        },
        "residue_before": [],
        "killed": [],
        "residue_after": [],
        "passed": True,
        "status": "passed",
        "scan_errors": [],
    }
    try:
        before = list_processes(
            names=names,
            path_prefixes=path_prefixes,
            cmdline_contains=cmdline_contains,
            exclude_pids=exclude_pids,
        )
    except Exception as exc:  # noqa: BLE001 - report any scan failure honestly
        result["passed"] = False
        result["status"] = "scan_error"
        result["scan_errors"].append(f"{type(exc).__name__}: {exc}")
        _write_report(result_path=report_path, value=result)
        return result
    result["residue_before"] = before
    if not before:
        _write_report(result_path=report_path, value=result)
        return result
    result["passed"] = False
    if kill:
        for item in before:
            pid = int(item.get("ProcessId", 0))
            if pid and kill_tree(pid):
                result["killed"].append(pid)
        if before:
            time.sleep(min(max(wait_timeout, 0.0), 2.0))
    try:
        result["residue_after"] = list_processes(
            names=names,
            path_prefixes=path_prefixes,
            cmdline_contains=cmdline_contains,
            exclude_pids=exclude_pids,
        )
    except Exception as exc:  # noqa: BLE001
        result["scan_errors"].append(f"{type(exc).__name__}: {exc}")
        result["status"] = "scan_error"
        _write_report(result_path=report_path, value=result)
        return result
    if result["residue_after"]:
        result["status"] = "residue_remains"
    else:
        result["status"] = "residue_cleaned"
    _write_report(result_path=report_path, value=result)
    return result


def _write_report(result_path=None, value=None) -> None:
    if not result_path:
        return
    path = Path(result_path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(path.suffix + ".tmp")
    temp.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")
    os.replace(temp, path)


def run_and_assert_exit(
    command: list[str],
    *,
    timeout: float = 120.0,
    wait_timeout: float = 10.0,
    cwd: str | Path | None = None,
    env: dict | None = None,
    stdout_path: str | Path | None = None,
    report_path: str | Path | None = None,
    extra_watch_names: tuple[str, ...] | list[str] = (),
    extra_watch_path_prefixes: tuple[str, ...] | list[str] = (),
    include_editor_names: bool = True,
    require_exit_code: int | None = 0,
) -> dict:
    """Run a probe/command, enforce exit within timeout, then scan for residue.

    Coverage rules:
    * The launched process tree must exit within ``timeout``.  On timeout it is
      killed and the run fails.
    * Even if the launched process exited cleanly, any still-alive child,
      watched executable, or ``MikuDanceStudioNG.exe --velvet-probe`` instance
      is a failure.  The guard records and kills it and re-scans to confirm
      cleanup.  Pass ``extra_watch_path_prefixes`` (e.g. the deployment
      directory of the editor) to also catch editor instances launched by a
      wrapper script without the probe flag.
    * ``extra_watch_names`` / ``extra_watch_path_prefixes`` let a test script
      include its own test executables.
    * The returned dict is also written to ``report_path`` when given.
    """
    started = time.time()
    command = [str(c) for c in command]
    out_handle = None
    if stdout_path:
        p = Path(stdout_path)
        p.parent.mkdir(parents=True, exist_ok=True)
        out_handle = open(p, "wb")
    popen_kwargs = dict(
        cwd=str(cwd) if cwd else None,
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=out_handle if out_handle else subprocess.PIPE,
        stderr=subprocess.STDOUT if out_handle else subprocess.PIPE,
        creationflags=CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    process = subprocess.Popen(command, **popen_kwargs)
    result: dict = {
        "command": command,
        "pid": process.pid,
        "timeout_s": timeout,
        "started_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "timed_out": False,
        "exit_code": None,
        "duration_s": 0.0,
        "stdout_tail": "",
        "stdout_path": str(stdout_path) if stdout_path else None,
        "residue_before": [],
        "killed": [],
        "residue_after": [],
        "passed": False,
        "status": "failed",
    }
    captured: bytes = b""
    try:
        if out_handle is not None:
            try:
                process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                result["timed_out"] = True
        else:
            try:
                captured, _ = process.communicate(timeout=timeout)
            except subprocess.TimeoutExpired:
                result["timed_out"] = True
        if result["timed_out"]:
            kill_tree(process.pid)
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                pass
            if out_handle is None:
                try:
                    more, _ = process.communicate(timeout=5)
                    captured += more or b""
                except Exception:  # noqa: BLE001
                    pass
        else:
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                result["timed_out"] = True
                kill_tree(process.pid)
        result["exit_code"] = process.returncode
    finally:
        if out_handle is not None:
            out_handle.close()
        if captured:
            text = _decode(captured)
            result["stdout_tail"] = text[-4000:]
    result["duration_s"] = round(time.time() - started, 2)

    # The launched process itself must be gone (after a graceful exit or kill).
    launched_exited = wait_for_exit([process.pid], timeout=wait_timeout if not result["timed_out"] else 5.0)
    if not launched_exited:
        kill_tree(process.pid)
    launched_still_alive = pid_alive(process.pid)

    # Scan the process table for watched test executables and for probe
    # instances (MikuDanceStudioNG.exe --velvet-probe).  Non-probe editor
    # instances that belong to someone else are not touched.
    def _residue_scan() -> list[dict]:
        items: list[dict] = []
        if extra_watch_names or extra_watch_path_prefixes:
            items.extend(
                list_processes(
                    names=list(extra_watch_names),
                    path_prefixes=list(extra_watch_path_prefixes),
                    exclude_pids=[os.getpid()],
                )
            )
        if include_editor_names:
            for item in list_processes(names=list(EDITOR_NAME_PATTERNS)):
                if "--velvet-probe" in str(item.get("CommandLine") or "").lower():
                    items.append(item)
        merged: dict[int, dict] = {}
        for item in items:
            try:
                pid = int(item.get("ProcessId", 0))
            except (TypeError, ValueError):
                continue
            if pid > 0 and pid != os.getpid():
                merged.setdefault(pid, item)
        return list(merged.values())

    scan_errors: list[str] = []
    before: list[dict] = []
    after: list[dict] = []
    killed: list[int] = []
    try:
        before = _residue_scan()
        result["residue_before"] = before
        if before:
            for item in before:
                pid = int(item.get("ProcessId", 0))
                if pid > 0 and pid != os.getpid():
                    kill_tree(pid)
                    killed.append(pid)
            result["killed"] = killed
            if killed:
                wait_for_exit(killed, timeout=wait_timeout)
            after = _residue_scan()
            result["residue_after"] = after
    except Exception as exc:  # noqa: BLE001
        scan_errors.append(f"{type(exc).__name__}: {exc}")
    result["scan_errors"] = scan_errors
    residue = {
        "residue_before": before,
        "residue_after": after,
        "scan_errors": scan_errors,
    }

    ok = True
    reasons = []
    if result["timed_out"]:
        ok = False
        reasons.append("timeout")
    if require_exit_code is not None and process.returncode != require_exit_code:
        ok = False
        reasons.append(f"exit_code={process.returncode}")
    if launched_still_alive:
        ok = False
        reasons.append("launched_process_alive")
    if residue["residue_before"]:
        ok = False
        reasons.append("residual_processes")
    if residue.get("scan_errors"):
        ok = False
        reasons.append("process_scan_error")
    if residue["residue_after"]:
        ok = False
        reasons.append("residual_processes_remain")
    result["passed"] = ok
    result["reasons"] = reasons
    result["status"] = "passed" if ok else "failed"
    _write_report(result_path=report_path, value=result)
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    def add_filter_args(p):
        p.add_argument("--name", action="append", default=[], help="exact executable name")
        p.add_argument("--name-pattern", action="append", default=[], help="wildcard executable name")
        p.add_argument("--path-prefix", action="append", default=[])
        p.add_argument("--cmdline-contains", action="append", default=[])
        p.add_argument("--exclude-pid", action="append", type=int, default=[])
        p.add_argument("--json", default=None)

    scan_p = sub.add_parser("scan")
    add_filter_args(scan_p)

    clean_p = sub.add_parser("assert-clean")
    add_filter_args(clean_p)
    clean_p.add_argument("--no-kill", action="store_true")
    clean_p.add_argument("--wait-timeout", type=float, default=5.0)
    clean_p.set_defaults(default_editor_names=True)

    run_p = sub.add_parser("run")
    run_p.add_argument("--timeout", type=float, default=120.0)
    run_p.add_argument("--wait-timeout", type=float, default=10.0)
    run_p.add_argument("--cwd", default=None)
    run_p.add_argument("--stdout", default=None)
    run_p.add_argument("--json", default=None)
    run_p.add_argument("--name-pattern", action="append", default=[])
    run_p.add_argument("--path-prefix", action="append", default=[])
    run_p.add_argument(
        "--no-editor-watch",
        action="store_true",
        help="do not scan for MikuDanceStudioNG.exe probes (use only --name-pattern/--path-prefix)",
    )
    run_p.add_argument("--expect-exit-code", type=int, default=0)
    run_p.add_argument("rest", nargs=argparse.REMAINDER)

    args = parser.parse_args(argv)
    if args.command == "scan":
        names = list(args.name) + list(args.name_pattern)
        result = list_processes(
            names=names,
            path_prefixes=args.path_prefix,
            cmdline_contains=args.cmdline_contains,
            exclude_pids=args.exclude_pid,
        )
        text = json.dumps(result, ensure_ascii=False, indent=2)
        if args.json:
            _write_report(args.json, result)
        print(text)
        return 0
    if args.command == "assert-clean":
        names = list(args.name) + list(args.name_pattern)
        if getattr(args, "default_editor_names", False) and not names and not args.path_prefix and not args.cmdline_contains:
            names = list(EDITOR_NAME_PATTERNS)
        result = assert_clean(
            names=names,
            path_prefixes=args.path_prefix,
            cmdline_contains=args.cmdline_contains,
            exclude_pids=args.exclude_pid,
            kill=not args.no_kill,
            wait_timeout=args.wait_timeout,
            report_path=args.json,
        )
        print(json.dumps(result, ensure_ascii=False, indent=2))
        if result.get("scan_errors") or result["status"] == "residue_remains":
            return 2
        return 0 if result["passed"] else 1
    if args.command == "run":
        rest = list(args.rest)
        while rest and rest[0] == "--":
            rest = rest[1:]
        if not rest:
            parser.error("run requires a command after --")
        result = run_and_assert_exit(
            rest,
            timeout=args.timeout,
            wait_timeout=args.wait_timeout,
            cwd=args.cwd,
            stdout_path=args.stdout,
            report_path=args.json,
            extra_watch_names=list(args.name_pattern),
            extra_watch_path_prefixes=args.path_prefix,
            include_editor_names=not args.no_editor_watch,
            require_exit_code=args.expect_exit_code,
        )
        print(json.dumps({k: v for k, v in result.items() if k != "stdout_tail"}, ensure_ascii=False, indent=2))
        if result["passed"]:
            return 0
        return 1 if not result.get("residue_after") else 2
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
