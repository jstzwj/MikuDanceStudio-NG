"""Run the Windows Velvet native probe with a hard timeout and residue cleanup.

The probe (`MikuDanceStudioNG.exe --ui=velvet --velvet-probe <base>`) opens a
real Velvet window, writes ``<base>.json`` / ``<base>.png``, closes the main
window and must exit on its own.  This wrapper adds what the probe itself
cannot guarantee when the event loop is stuck: a wall-clock timeout, a process
tree kill, and a post-run scan that fails loudly if any matching instance is
still alive.

Usage (from the repository root):

    python code/scripts/run_velvet_probe.py --exe out/dist/MikuDanceStudioNG.exe \
        --base out/scratch/<task>/probe --assets res/assets

Exit codes: 0 success; 1 probe failed/JSON missing/stuck file; 2 timeout (the
tree was killed); 3 residual process found (it was killed); 4 setup error.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def kill_tree(pid: int) -> None:
    """Kill ``pid`` and every child (Windows taskkill, POSIX process group)."""
    if os.name == "nt":
        subprocess.run(
            ["taskkill", "/PID", str(pid), "/T", "/F"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        return
    try:
        os.killpg(os.getpgid(pid), 9)
    except (ProcessLookupError, PermissionError):
        try:
            os.kill(pid, 9)
        except ProcessLookupError:
            pass


def scan_residue(image_name: str, needle: str) -> list[int]:
    """PIDs of processes named ``image_name`` whose command line contains ``needle``."""
    if os.name != "nt":
        return []
    filter_expr = f"Name='{image_name.replace(chr(39), chr(39) * 2)}'"
    script = (
        "$n = @(Get-CimInstance Win32_Process -Filter \""
        + filter_expr
        + "\" | Where-Object { $_.CommandLine -and $_.CommandLine.Contains('"
        + needle.replace("'", "''")
        + "') } | Select-Object -ExpandProperty ProcessId); "
        "if ($n.Count -eq 0) { Write-Output '[]' } else { Write-Output ('[' + ($n -join ',') + ']') }"
    )
    try:
        completed = subprocess.run(
            ["powershell", "-NoProfile", "-Command", script],
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )
        return [int(value) for value in json.loads(completed.stdout.strip() or "[]")]
    except (OSError, ValueError, subprocess.SubprocessError):
        return []


def monitor(
    argv: list[str],
    image_name: str,
    needle: str,
    timeout: float,
    env: dict[str, str] | None = None,
) -> dict:
    """Run ``argv``; kill its tree on timeout and report leftover processes."""
    started = time.monotonic()
    process = subprocess.Popen(
        argv,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env,
    )
    timed_out = False
    try:
        stdout, stderr = process.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        timed_out = True
        kill_tree(process.pid)
        try:
            stdout, stderr = process.communicate(timeout=15)
        except subprocess.TimeoutExpired:
            kill_tree(process.pid)
            process.kill()
            stdout, stderr = "", ""
    finally:
        if process.poll() is None:
            kill_tree(process.pid)
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
    residue = scan_residue(image_name, needle)
    for pid in residue:
        kill_tree(pid)
    return {
        "pid": process.pid,
        "returncode": process.returncode,
        "timed_out": timed_out,
        "elapsed": round(time.monotonic() - started, 2),
        "stdout": stdout,
        "stderr": stderr,
        "residue": residue,
    }


def run_probe(exe: Path, base: Path, assets: Path, timeout: float) -> dict:
    """Run the real probe; returns a summary and never leaves a live instance."""
    exe = exe.resolve()
    base = base.resolve()
    assets = assets.resolve()
    for suffix in (".json", ".png", ".stuck.txt"):
        Path(str(base) + suffix).unlink(missing_ok=True)
    if not exe.is_file():
        raise FileNotFoundError(f"probe executable not found: {exe}")
    env = os.environ.copy()
    env["PATH"] = str(exe.parent) + os.pathsep + env.get("PATH", "")
    argv = [
        str(exe),
        "--ui=velvet",
        "--velvet-probe",
        str(base),
        "--assets",
        str(assets),
    ]
    result = monitor(argv, exe.name, str(base), timeout, env)
    stuck = Path(str(base) + ".stuck.txt")
    report_path = Path(str(base) + ".json")
    result["json_path"] = str(report_path)
    result["stuck_path"] = str(stuck)
    result["stuck"] = stuck.exists()
    if stuck.exists():
        result["stuck_text"] = stuck.read_text(encoding="utf-8", errors="replace").strip()
    report = None
    if report_path.exists():
        try:
            report = json.loads(report_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            report = None
    result["report"] = report
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default="out/dist/MikuDanceStudioNG.exe")
    parser.add_argument("--base", default="out/scratch/velvet-probe/probe")
    parser.add_argument("--assets", default="res/assets")
    parser.add_argument("--timeout", type=float, default=60.0)
    args = parser.parse_args(argv)
    exe = Path(args.exe)
    base = Path(args.base)
    assets = Path(args.assets)
    if not exe.is_absolute():
        exe = ROOT / exe
    if not base.is_absolute():
        base = ROOT / base
    if not assets.is_absolute():
        assets = ROOT / assets
    base.parent.mkdir(parents=True, exist_ok=True)

    if os.name != "nt":
        print("run_velvet_probe: skipped (Windows-only probe)", file=sys.stderr)
        return 0
    try:
        result = run_probe(exe, base, assets, args.timeout)
    except OSError as error:
        print(f"run_velvet_probe: setup error: {error}", file=sys.stderr)
        return 4
    report = result.get("report") or {}
    summary = {key: value for key, value in result.items() if key not in ("stdout", "stderr", "report")}
    summary["report"] = {
        key: report.get(key)
        for key in (
            "processId",
            "mainHwnd",
            "devicePixelRatio",
            "foreground",
            "windowClientLogical",
            "zOrder",
        )
        if key in report
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    if result["timed_out"]:
        print(
            f"run_velvet_probe: TIMEOUT after {args.timeout}s: pid={result['pid']} was "
            "killed (process tree); the probe did not exit on its own",
            file=sys.stderr,
        )
        return 2
    if result["residue"]:
        print(
            "run_velvet_probe: residual processes after exit (killed): "
            + ",".join(str(pid) for pid in result["residue"]),
            file=sys.stderr,
        )
        return 3
    if result["stuck"]:
        print(
            f"run_velvet_probe: probe watchdog fired: {result.get('stuck_text', '')}",
            file=sys.stderr,
        )
        return 1
    if result["returncode"] != 0:
        print(
            f"run_velvet_probe: probe exited with {result['returncode']}\n"
            + (result["stderr"] or "")[-2000:],
            file=sys.stderr,
        )
        return 1
    if not result["report"]:
        print("run_velvet_probe: probe JSON missing or unreadable", file=sys.stderr)
        return 1
    report = result["report"]
    print(
        f"run_velvet_probe: OK exit=0 elapsed={result['elapsed']}s "
        f"pid={report.get('processId')} hwnd={report.get('mainHwnd')} "
        f"dpr={report.get('devicePixelRatio')} foreground={report.get('foreground')}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
