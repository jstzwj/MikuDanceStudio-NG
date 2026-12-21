"""Repeatable, isolated acceptance runner for MikuDanceStudio NG.

Design goals:
* never share out/build or write into the working tree except the documented
  evidence directory (out/evidence/auto-acceptance);
* run silently (no visible windows, no foreground activation, no input);
* skip the expensive build/test work when neither the local worktree, the
  remote branch, the acceptance baseline nor the toolchain changed;
* record reproducible evidence, separate UI/functional tests from the rest of
  the full CTest suite, and keep a trend/history.

The script uses only the Python standard library.  Builds happen in a private
directory outside the repository (default: a sibling directory named
MDS-AutoAcceptance; override with --work-root or MDS_ACCEPTANCE_WORK_ROOT),
populated from a source mirror synchronised from the local worktree or from the
latest remote commit.

Environment overrides: MDS_QT_DIR, MDS_CMAKE, MDS_CTEST and MDS_VCVARS64.
"""

from __future__ import annotations

import argparse
import ctypes
import datetime as dt
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from acceptance_image import compare_png, read_png_info  # noqa: E402
import process_exit_guard as guard  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
EVIDENCE = ROOT / "out" / "evidence" / "auto-acceptance"
DEFAULT_WORK_ROOT = Path(
    os.environ.get("MDS_ACCEPTANCE_WORK_ROOT") or (ROOT.parent / "MDS-AutoAcceptance")
)
# Asia/Shanghai has no DST; a fixed UTC+8 offset avoids depending on the
# optional tzdata package or a system tz database on Windows.
LOCAL_TZ = dt.timezone(dt.timedelta(hours=8), name="Asia/Shanghai")
QT_DIR = Path(os.environ.get("MDS_QT_DIR") or (ROOT / "out" / "qt" / "6.8.3" / "msvc2022_64"))
VISUAL_BASELINE_PREFIXES = ("velvet-ui/", "editor-chrome/")
UI_NAME_PREFIXES = (
    "qt_",
    "velvet_",
    "p4_",
    "editor_overlay",
    "editor_view",
    "editor_composite_render",
    "composite_visual_compare",
    "editor_scene_gate",
)


def now_local() -> dt.datetime:
    return dt.datetime.now(LOCAL_TZ)


def iso(value: dt.datetime) -> str:
    return value.isoformat(timespec="seconds")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def read_json(path: Path, default=None):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return default


def write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(path.suffix + ".tmp")
    temp.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")
    os.replace(temp, path)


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
        os.kill(pid, 0)
    except OSError:
        return False
    return True


def decode_console(data: bytes) -> str:
    for encoding in ("utf-8", "mbcs"):
        try:
            return data.decode(encoding)
        except UnicodeDecodeError:
            continue
    return data.decode("utf-8", errors="replace")


def _find_vs_installation() -> Path | None:
    """Find the newest Visual Studio installation with the C++ toolchain."""
    vswhere = None
    program_files = os.environ.get("ProgramFiles(x86)") or os.environ.get("ProgramFiles")
    if program_files:
        candidate = Path(program_files) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
        if candidate.is_file():
            vswhere = candidate
    if vswhere is None:
        found = shutil.which("vswhere")
        if found:
            vswhere = Path(found)
    if vswhere is None:
        return None
    try:
        proc = subprocess.run(
            [
                str(vswhere),
                "-latest",
                "-products",
                "*",
                "-requires",
                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                "-property",
                "installationPath",
            ],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=30,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    for line in decode_console(proc.stdout).splitlines():
        line = line.strip()
        if line:
            install = Path(line)
            if install.is_dir():
                return install
    return None


VS_INSTALLATION = _find_vs_installation()


def _find_vcvars64() -> Path | None:
    override = os.environ.get("MDS_VCVARS64")
    if override:
        return Path(override)
    if VS_INSTALLATION is not None:
        candidate = VS_INSTALLATION / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
        if candidate.is_file():
            return candidate
    return None


def _find_cmake() -> Path:
    override = os.environ.get("MDS_CMAKE")
    if override:
        return Path(override)
    if VS_INSTALLATION is not None:
        candidate = (
            VS_INSTALLATION
            / "Common7"
            / "IDE"
            / "CommonExtensions"
            / "Microsoft"
            / "CMake"
            / "CMake"
            / "bin"
            / "cmake.exe"
        )
        if candidate.is_file():
            return candidate
    found = shutil.which("cmake")
    return Path(found) if found else Path("cmake")


VCVARS = _find_vcvars64()
CMAKE = _find_cmake()
CTEST = Path(
    os.environ.get("MDS_CTEST") or CMAKE.with_name("ctest.exe" if os.name == "nt" else "ctest")
)


def list_acceptance_processes(build_dir: Path, work_root: Path) -> list[dict]:
    """List editor/test processes relevant to an exit check.

    Covers every MikuDanceStudioNG.exe process (including windows started by
    another role or a probe) plus any process whose executable lives in our
    isolated build/runtime directories.
    """
    build_dir = Path(build_dir)
    work_root = Path(work_root)
    script = (
        "$ErrorActionPreference='SilentlyContinue';"
        "Get-CimInstance Win32_Process | Where-Object {"
        " $_.Name -eq 'MikuDanceStudioNG.exe' -or $_.Name -like 'MikuDanceStudio-NG*' } |"
        " Select-Object ProcessId,Name,ExecutablePath,CommandLine,CreationDate | ConvertTo-Json -Compress"
    )
    found: list[dict] = []
    try:
        result = run_command(
            ["powershell", "-NoProfile", "-NonInteractive", "-Command", script],
            env=os.environ.copy(),
            timeout=60,
        )
        raw = result["text"].strip()
        if raw:
            parsed = json.loads(raw)
            if isinstance(parsed, dict):
                parsed = [parsed]
            found.extend(item for item in parsed if isinstance(item, dict))
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    # Test executables left running from this isolated build tree.
    script2 = (
        "$ErrorActionPreference='SilentlyContinue';"
        "Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -and "
        f"($_.ExecutablePath.StartsWith('{str(build_dir).replace(chr(92), chr(92) + chr(92))}', 'OrdinalIgnoreCase') -or "
        f"$_.ExecutablePath.StartsWith('{str(work_root / 'dist').replace(chr(92), chr(92) + chr(92))}', 'OrdinalIgnoreCase')) }} |"
        " Where-Object { $_.Name -ne 'powershell.exe' -and $_.Name -ne 'python.exe' -and $_.Name -ne 'cmd.exe' -and $_.Name -ne 'conhost.exe' } |"
        " Select-Object ProcessId,Name,ExecutablePath,CommandLine,CreationDate | ConvertTo-Json -Compress"
    )
    try:
        result2 = run_command(
            ["powershell", "-NoProfile", "-NonInteractive", "-Command", script2],
            env=os.environ.copy(),
            timeout=60,
        )
        raw2 = result2["text"].strip()
        if raw2:
            parsed2 = json.loads(raw2)
            if isinstance(parsed2, dict):
                parsed2 = [parsed2]
            seen = {int(item.get("ProcessId", 0)) for item in found}
            for item in parsed2:
                if isinstance(item, dict) and int(item.get("ProcessId", 0)) not in seen:
                    found.append(item)
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return found


def check_process_exit(
    evidence: Path, run_id: str, build_dir: Path, work_root: Path, log_dir: Path
) -> dict:
    """Mandatory post-run process exit check.

    Scans the real process table for every MikuDanceStudioNG.exe (including
    ``--velvet-probe`` instances, even those started outside this run) and for
    any process whose executable lives under this run's isolated work root.
    Probe instances and our own processes are residue: they are killed, waited
    on, and re-scanned; any residue marks the acceptance cycle as failed.  A
    non-probe editor instance that belongs to another role is recorded but not
    touched, so we do not interrupt active work.
    """
    build_dir = Path(build_dir)
    work_root = Path(work_root)
    log = log_dir / "process-exit-check.json"
    work_prefix = str(work_root).lower().rstrip("\\/")
    build_prefix = str(build_dir).lower().rstrip("\\/")
    result: dict = {
        "checked": True,
        "checked_at": iso(now_local()),
        "run_id": run_id,
        "leftover_count": 0,
        "leftover": [],
        "residue_after": [],
        "residue_after_count": 0,
        "observed_other_count": 0,
        "observed_other": [],
        "cleaned_pids": [],
        "scan_errors": [],
        "status": "failed",
        "log": str(log),
    }
    try:
        editor = guard.list_processes(names=list(guard.EDITOR_NAME_PATTERNS))
        own_tree = guard.list_processes(path_prefixes=[str(work_root)])
    except Exception as exc:  # scan must never silently pass
        result["scan_errors"].append(f"{type(exc).__name__}: {exc}")
        result["checked"] = False
        write_json(log, result)
        return result
    merged: dict[int, dict] = {}
    for item in list(editor) + list(own_tree):
        try:
            pid = int(item.get("ProcessId", 0))
        except (TypeError, ValueError):
            continue
        if pid > 0 and pid != os.getpid():
            merged.setdefault(pid, item)
    residue: list[dict] = []
    observed: list[dict] = []
    for pid, item in merged.items():
        exe = str(item.get("ExecutablePath") or "").lower()
        cmdline = str(item.get("CommandLine") or "").lower()
        is_probe = "--velvet-probe" in cmdline or "--velvet-probe" in exe
        is_own = (
            exe.startswith(work_prefix)
            or work_prefix in cmdline
            or exe.startswith(build_prefix)
        )
        if is_probe or is_own:
            residue.append(item)
        else:
            observed.append(item)
    result["leftover"] = residue
    result["leftover_count"] = len(residue)
    result["observed_other"] = observed
    result["observed_other_count"] = len(observed)
    # Terminate and wait; kill is asynchronous, so poll until the PIDs are gone.
    killed: list[int] = []
    for item in residue:
        pid = int(item.get("ProcessId", 0))
        if pid > 0 and pid != os.getpid():
            guard.kill_tree(pid)
            killed.append(pid)
    if killed:
        guard.wait_for_exit(killed, timeout=10.0)
    result["cleaned_pids"] = killed
    # Re-scan after cleanup: the report must prove the residue is gone.
    try:
        after_editor = guard.list_processes(names=list(guard.EDITOR_NAME_PATTERNS))
        after_own = guard.list_processes(path_prefixes=[str(work_root)])
    except Exception as exc:  # noqa: BLE001
        result["scan_errors"].append(f"post-clean scan: {type(exc).__name__}: {exc}")
        write_json(log, result)
        return result
    after_merged: dict[int, dict] = {}
    for item in list(after_editor) + list(after_own):
        try:
            pid = int(item.get("ProcessId", 0))
        except (TypeError, ValueError):
            continue
        if pid <= 0 or pid == os.getpid():
            continue
        exe = str(item.get("ExecutablePath") or "").lower()
        cmdline = str(item.get("CommandLine") or "").lower()
        if "--velvet-probe" in cmdline or "--velvet-probe" in exe or exe.startswith(work_prefix) or work_prefix in cmdline or exe.startswith(build_prefix):
            after_merged.setdefault(pid, item)
    result["residue_after"] = list(after_merged.values())
    result["residue_after_count"] = len(after_merged)
    alive_killed = [pid for pid in killed if guard.pid_alive(pid)]
    if alive_killed:
        result["scan_errors"].append(f"cleanup did not terminate PID(s): {alive_killed}")
    if not residue and not after_merged and not result["scan_errors"]:
        result["status"] = "passed"
    elif residue and not after_merged and not result["scan_errors"]:
        result["status"] = "failed"  # residue existed; cleanup succeeded
    else:
        result["status"] = "failed"
    write_json(log, result)
    return result


def has_console() -> bool:
    """Whether this process is attached to a Windows console.

    CMake 3.31.6-msvc6 (the VS-bundled build) silently omits
    CMakeFiles/rules.ninja when it cannot inherit an existing console
    (CREATE_NO_WINDOW, a newly created console and a detached parent all
    reproduce it); a child that inherits an existing console writes the file
    normally.  The gap only shows up when the rule set changes (a new test
    target) as an "unknown build rule" error at build time.  Evidence:
    out/evidence/auto-acceptance/findings/20261220-cmake-console-probe.md.
    """
    if os.name != "nt":
        return True
    try:
        import ctypes

        return bool(ctypes.windll.kernel32.GetConsoleWindow())
    except Exception:
        return False


def hidden_startupinfo():
    """Hide any window a console child could create without dropping the console."""
    if os.name != "nt":
        return None
    info = subprocess.STARTUPINFO()
    info.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    info.wShowWindow = subprocess.SW_HIDE
    return info


def ninja_missing_rules(build_dir: Path) -> list[str]:
    """Rules referenced by build.ninja but absent from CMakeFiles/rules.ninja."""
    build_file = Path(build_dir) / "build.ninja"
    rules_file = Path(build_dir) / "CMakeFiles" / "rules.ninja"
    defined: set[str] = set()
    inline: set[str] = set()
    if rules_file.exists():
        for line in rules_file.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("rule "):
                defined.add(line[5:].strip())
    referenced: set[str] = set()
    if build_file.exists():
        for line in build_file.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("rule "):
                inline.add(line[5:].strip())
            elif line.startswith("build ") and ": " in line:
                rhs = line.split(": ", 1)[1].strip()
                if rhs:
                    referenced.add(rhs.split(" ", 1)[0])
    return sorted(
        rule for rule in referenced if rule not in defined and rule not in inline and rule != "phony"
    )


def run_command(
    command: list[str],
    *,
    cwd: Path | None = None,
    env: dict | None = None,
    log_path: Path | None = None,
    timeout: float | None = None,
    binary: bool = False,
    inherit_console: bool = False,
) -> dict:
    """Run a command, save its complete combined log, and support timeout cleanup."""
    started = time.monotonic()
    timed_out = False
    if log_path is not None:
        log_path.parent.mkdir(parents=True, exist_ok=True)
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    startupinfo = None
    if os.name == "nt" and inherit_console and has_console():
        # Keep the inherited (hidden) console so CMake writes rules.ninja; a
        # new console or CREATE_NO_WINDOW makes CMake drop that file.
        creationflags = 0
        startupinfo = hidden_startupinfo()
    proc = subprocess.Popen(
        command,
        cwd=str(cwd) if cwd else None,
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        creationflags=creationflags,
        startupinfo=startupinfo,
    )
    try:
        output, _ = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        timed_out = True
        if os.name == "nt":
            subprocess.run(
                ["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
        else:
            proc.kill()
        try:
            output, _ = proc.communicate(timeout=15)
        except subprocess.TimeoutExpired:
            output = b""
    if log_path is not None:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        mode = "ab" if log_path.exists() else "wb"
        with log_path.open(mode) as handle:
            if mode == "ab":
                handle.write(b"\n")
            handle.write(output)
    return {
        "command": " ".join(str(part) for part in command),
        "returncode": proc.returncode,
        "timed_out": timed_out,
        "duration_s": round(time.monotonic() - started, 2),
        "output_bytes": output,
        "text": decode_console(output),
    }


def git(args: list[str], *, bytes_output: bool = False, timeout: float = 120):
    proc = subprocess.run(
        ["git", "-C", str(ROOT), *args],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    if bytes_output:
        return proc.returncode, proc.stdout, proc.stderr
    return proc.returncode, decode_console(proc.stdout), decode_console(proc.stderr)


def load_msvc_env() -> dict:
    # Environment variable names on Windows are case-insensitive, but the
    # Python dict is not.  vcvars sets "Path" while os.environ has "PATH";
    # passing both to CreateProcess lets the old Path win and silently drops
    # the Qt bin directory, producing 0xc0000135 (DLL not found).  Keep a
    # single upper-case key per variable.
    base = {key.upper(): value for key, value in os.environ.items()}
    vcvars = VCVARS if VCVARS is not None and VCVARS.is_file() else None
    if vcvars is not None:
        # A temporary batch file avoids cmd.exe's notoriously fragile /s
        # quote-stripping when Python builds the command line itself.
        batch_path = None
        try:
            with tempfile.NamedTemporaryFile(
                "w", suffix=".bat", delete=False, encoding="ascii", newline="\r\n"
            ) as handle:
                batch_path = handle.name
                handle.write("@echo off\n")
                handle.write(f'call "{vcvars}" >nul\n')
                handle.write("set\n")
            proc = subprocess.run(
                ["cmd.exe", "/d", "/c", batch_path],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                timeout=120,
                creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
            )
        finally:
            if batch_path:
                try:
                    os.unlink(batch_path)
                except OSError:
                    pass
        for line in decode_console(proc.stdout).splitlines():
            if "=" not in line or line.startswith("="):
                continue
            key, value = line.split("=", 1)
            if key:
                base[key.upper()] = value
    additions = [
        str(QT_DIR / "bin"),
        str(ROOT / "out" / "dist"),
    ]
    base["PATH"] = ";".join(additions + [base.get("PATH", "")])
    base["QT_QPA_PLATFORM"] = "offscreen"
    base["QT_PLUGIN_PATH"] = str(QT_DIR / "plugins")
    base["PYTHONIOENCODING"] = "utf-8"
    return base


def toolchain_fingerprint(env: dict) -> dict:
    details = {
        "qt_dir": str(QT_DIR),
        "vctools": env.get("VCToolsVersion", ""),
        "windows_sdk": env.get("WindowsSDKVersion", ""),
        "cmake": str(CMAKE),
        "vcvars": str(VCVARS) if VCVARS is not None else "",
        "qt_core": sha256_file(QT_DIR / "bin" / "Qt6Core.dll") if (QT_DIR / "bin" / "Qt6Core.dll").exists() else "",
    }
    cmake_version = run_command([str(CMAKE), "--version"], env=env, timeout=60)
    details["cmake_version"] = cmake_version["text"].splitlines()[0].strip() if cmake_version["text"] else ""
    dxc = ROOT / "out" / "dxc-dist" / "dxc.exe"
    details["dxc"] = f"{dxc.stat().st_size}:{dxc.stat().st_mtime_ns}" if dxc.exists() else ""
    fingerprint = sha256_bytes(json.dumps(details, sort_keys=True).encode("utf-8"))
    details["fingerprint"] = fingerprint
    return details


def snapshot_worktree() -> dict:
    rc_head, head, _ = git(["rev-parse", "HEAD"])
    rc_branch, branch, _ = git(["rev-parse", "--abbrev-ref", "HEAD"])
    rc_status, status_text, _ = git(["status", "--porcelain=v1", "-uall"])
    rc_tracked, tracked_status, _ = git(["status", "--porcelain=v1"])
    rc_diff, diff_bytes, _ = git(["diff", "HEAD", "--binary"], bytes_output=True)
    rc_others, others, _ = git(["ls-files", "--others", "--exclude-standard", "-z"])
    status_lines = [line for line in status_text.splitlines() if line]
    untracked = []
    digest = hashlib.sha256()
    for rel in others.split("\0"):
        if not rel:
            continue
        path = ROOT / rel
        if not path.is_file():
            continue
        try:
            stat = path.stat()
            file_hash = sha256_file(path)
        except OSError:
            continue
        untracked.append({"path": rel, "size": stat.st_size, "sha256": file_hash})
        digest.update(f"{rel}\0{stat.st_size}\0{file_hash}\n".encode("utf-8"))
    untracked.sort(key=lambda item: item["path"])
    worktree_parts = {
        "head": head.strip(),
        "branch": branch.strip(),
        "diff_head": sha256_bytes(diff_bytes),
        "status": sha256_bytes(tracked_status.encode("utf-8", errors="replace")),
        "untracked": digest.hexdigest(),
    }
    fingerprint = sha256_bytes(json.dumps(worktree_parts, sort_keys=True).encode("utf-8"))
    return {
        "head": head.strip(),
        "branch": branch.strip(),
        "status_lines": status_lines[:400],
        "status_count": len(status_lines),
        "has_local_changes": bool(status_lines),
        "worktree_fingerprint": fingerprint,
        "worktree_parts": worktree_parts,
        "untracked": untracked,
        "diff_bytes_sha256": sha256_bytes(diff_bytes),
    }


def remote_state(branch: str) -> dict:
    info = {"remote": "origin", "branch": branch, "sha": None, "error": None, "url": None}
    rc, remotes, _ = git(["remote"])
    names = [line.strip() for line in remotes.splitlines() if line.strip()]
    if "origin" not in names:
        info["error"] = "no origin remote"
        return info
    rc, url, _ = git(["remote", "get-url", "origin"])
    if rc == 0:
        info["url"] = url.strip()
    rc, out, err = git(["ls-remote", "--heads", "origin", f"refs/heads/{branch}"], timeout=45)
    if rc != 0:
        info["error"] = (err or out or f"git ls-remote exit {rc}").strip()[:600]
        return info
    remote_sha = None
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] == f"refs/heads/{branch}":
            remote_sha = parts[0]
            break
    if not remote_sha:
        info["error"] = f"origin has no refs/heads/{branch}"
        return info
    info["sha"] = remote_sha
    return info


def decide_phases(
    previous: dict | None,
    snapshot: dict,
    remote: dict,
    toolchain_fingerprint_value: str,
    *,
    force: bool = False,
) -> tuple[dict, list[str]]:
    """Decide whether this cycle needs work and which source snapshots to test.

    The decision covers the local worktree (HEAD, tracked edits, untracked
    files, acceptance baseline/design docs), the remote branch tip and the
    toolchain fingerprint recorded by the previous evaluated run.
    """
    previous = previous or {}
    local_changed = (
        force
        or not previous
        or previous.get("worktree_fingerprint") != snapshot["worktree_fingerprint"]
        or previous.get("toolchain_fingerprint") != toolchain_fingerprint_value
    )
    remote_differs = bool(remote.get("sha")) and remote["sha"] != snapshot["head"]
    remote_changed = bool(remote.get("sha")) and (
        force
        or not previous
        or previous.get("remote_sha") != remote.get("sha")
        or previous.get("toolchain_fingerprint") != toolchain_fingerprint_value
    )
    phases: list[str] = []
    if snapshot["has_local_changes"]:
        if local_changed:
            phases.append("local")
        if remote_differs and remote_changed:
            phases.append("remote")
    else:
        if remote_differs:
            if remote_changed:
                phases.append("remote")
            elif local_changed:
                phases.append("local")
        elif local_changed:
            phases.append("local")
    update_info = {
        "local_changed": local_changed,
        "remote_changed": remote_changed,
        "remote_differs_from_head": remote_differs,
        "tested_phases": phases,
        "previous_run": previous.get("run_id"),
        "previous_evaluated_at": previous.get("evaluated_at"),
        "decision": "run" if phases else "skip_no_update",
        "reason": (
            "first_evaluation"
            if not previous
            else (
                "local_or_toolchain_changed"
                if local_changed
                else (
                    "remote_changed"
                    if remote_changed
                    else "no_new_update"
                )
            )
        ),
    }
    return update_info, phases


def robocopy_mirror(source: Path, destination: Path, excludes: list[str]) -> dict:
    destination.mkdir(parents=True, exist_ok=True)
    command = [
        "robocopy",
        str(source),
        str(destination),
        "/MIR",
        "/XD",
        *excludes,
        "/XF",
        "*.tmp",
        "/NFL",
        "/NDL",
        "/NJH",
        "/NJS",
        "/NP",
        "/R:1",
        "/W:1",
    ]
    started = time.monotonic()
    proc = subprocess.run(
        command,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=600,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    return {
        "command": " ".join(command),
        "returncode": proc.returncode,
        "ok": proc.returncode < 8,
        "duration_s": round(time.monotonic() - started, 2),
    }


def sync_source_tree(source: Path, destination: Path, exclude_top: list[str]) -> dict:
    """Synchronise a source mirror by content and refresh copied mtimes.

    Timestamps alone are not safe here: another agent can edit a file after
    our first mirror copy, while the object built in between stays newer than
    the source file's original mtime.  Comparing content and giving every
    copied file a fresh mtime guarantees Ninja rebuilds it.
    """
    started = time.monotonic()
    excluded = set(exclude_top)
    destination.mkdir(parents=True, exist_ok=True)
    source_files: dict[str, Path] = {}
    source_dirs: set[str] = {""}
    for dirpath, dirnames, filenames in os.walk(source):
        current = Path(dirpath)
        rel_dir = current.relative_to(source)
        if rel_dir == Path("."):
            dirnames[:] = [name for name in dirnames if name not in excluded]
        rel_dir_text = rel_dir.as_posix()
        for name in dirnames:
            source_dirs.add((rel_dir / name).as_posix())
        for filename in filenames:
            if filename.endswith(".tmp"):
                continue
            path = current / filename
            rel = path.relative_to(source)
            if rel.parts and rel.parts[0] in excluded:
                continue
            source_files[rel.as_posix()] = path
    deleted = 0
    for dirpath, dirnames, filenames in os.walk(destination, topdown=False):
        current = Path(dirpath)
        rel_dir = current.relative_to(destination)
        for filename in filenames:
            rel = (rel_dir / filename).as_posix()
            if rel not in source_files:
                try:
                    (current / filename).unlink()
                    deleted += 1
                except OSError:
                    pass
        if rel_dir != Path(".") and rel_dir.as_posix() not in source_dirs:
            try:
                current.rmdir()
            except OSError:
                pass
    copied = 0
    unchanged = 0
    for rel, src in source_files.items():
        dst = destination / rel
        needs_copy = True
        try:
            if dst.exists() and dst.stat().st_size == src.stat().st_size:
                if sha256_file(dst) == sha256_file(src):
                    needs_copy = False
        except OSError:
            needs_copy = True
        if needs_copy:
            try:
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src, dst)
                # Fresh mtime forces Ninja to rebuild objects compiled from an
                # earlier mirror snapshot, even if the source edit predates
                # those objects.
                os.utime(dst, None)
                copied += 1
            except OSError:
                pass
        else:
            unchanged += 1
    return {
        "command": "content-hash mirror sync",
        "returncode": 0,
        "ok": True,
        "duration_s": round(time.monotonic() - started, 2),
        "copied": copied,
        "deleted": deleted,
        "unchanged": unchanged,
    }


def prepare_remote_source(work_root: Path, remote_url: str, remote_sha: str, mirror: Path) -> dict:
    bare = work_root / "remote.git"
    if not (bare / "HEAD").exists():
        bare.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            ["git", "init", "--bare", str(bare)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
        )
    fetch = subprocess.run(
        ["git", f"--git-dir={bare}", "fetch", "--depth", "1", remote_url, remote_sha],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=300,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    if fetch.returncode != 0:
        return {"ok": False, "error": decode_console(fetch.stdout)[-800:]}
    stage = work_root / "remote-stage"
    if stage.exists():
        shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True, exist_ok=True)
    archive = work_root / "remote-source.tar"
    make = subprocess.run(
        ["git", f"--git-dir={bare}", "archive", f"--format=tar", f"--output={archive}", remote_sha],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=300,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    if make.returncode != 0:
        return {"ok": False, "error": decode_console(make.stdout)[-800:]}
    extract = subprocess.run(
        ["tar", "-xf", str(archive), "-C", str(stage)],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=300,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    if extract.returncode != 0:
        return {"ok": False, "error": decode_console(extract.stdout)[-800:]}
    sync = sync_source_tree(stage, mirror, [".git", "out"])
    return {"ok": sync["ok"], "sync": sync}


def classify_test(name: str, labels: set[str]) -> str:
    if any(label in labels for label in ("frontend_qt", "velvet", "p4")):
        return "ui"
    if name.startswith(UI_NAME_PREFIXES):
        return "ui"
    return "unit"


def parse_junit(path: Path, labels_by_test: dict[str, set[str]]) -> dict:
    result = {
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
    if not path.exists():
        return result
    root = ET.parse(path).getroot()
    for case in root.iter("testcase"):
        name = case.attrib.get("name", "")
        duration = float(case.attrib.get("time", "0") or 0)
        status = case.attrib.get("status", "run")
        failure = case.find("failure")
        error = case.find("error")
        skipped = case.find("skipped")
        if skipped is not None or status in ("notrun", "skipped", "disabled"):
            outcome = "skipped"
        elif failure is not None or error is not None or status in ("fail", "failed"):
            outcome = "failed"
        else:
            outcome = "passed"
        labels = labels_by_test.get(name, set())
        category = classify_test(name, labels)
        result["tests"].append(
            {
                "name": name,
                "outcome": outcome,
                "duration_s": round(duration, 3),
                "category": category,
                "labels": sorted(labels),
                "message": (failure.attrib.get("message", "") if failure is not None else "")[:400],
            }
        )
    result["total"] = len(result["tests"])
    result["duration_s"] = round(sum(t["duration_s"] for t in result["tests"]), 2)
    for test in result["tests"]:
        outcome = test["outcome"]
        bucket = result[test["category"]]
        bucket["total"] += 1
        bucket["duration_s"] = round(bucket["duration_s"] + test["duration_s"], 2)
        if outcome == "passed":
            result["passed"] += 1
            bucket["passed"] += 1
        elif outcome == "failed":
            result["failed_count"] += 1
            result["failed"].append(test["name"])
            bucket["failed"] += 1
            bucket["failed_names"].append(test["name"])
        else:
            result["skipped"] += 1
            result["skipped_tests"].append(test["name"])
            bucket["skipped"] += 1
    result["failed"].sort()
    result["skipped_tests"].sort()
    return result


RT_PARITY_GATE_TEST = "rt_parity_ab_gate"


def summarize_rt_parity_gate(ctest: dict) -> dict:
    """Surface the full RT parity gate that runs inside the full CTest run.

    CTest test ``rt_parity_ab_gate`` is ``rt_parity_ab --gate --samples 32``
    over every probe (TIMEOUT 1800, labels gpu/rt/parity/slow).  Keeping its
    own report entry makes a pass explicit and stops the gate from silently
    disappearing when it is missing, skipped or filtered out of the run.
    """
    entry = {
        "id": "rt_parity_full_gate",
        "label": "rt_parity_ab 全量门禁（--gate --samples 32）",
        "required": True,
        "status": "missing",
        "outcome": None,
        "duration_s": 0.0,
        "command": "ctest -R ^rt_parity_ab_gate$  (rt_parity_ab --gate --samples 32)",
        "labels": [],
        "tail": "",
    }
    test = next(
        (item for item in ctest.get("tests", []) if item.get("name") == RT_PARITY_GATE_TEST),
        None,
    )
    if test is None:
        entry["tail"] = (
            "CTest 结果中没有 rt_parity_ab_gate：全量 parity 门禁未运行"
            "（后端不可用/构建未包含/被过滤），不能记为通过"
        )
        return entry
    entry["status"] = test.get("outcome", "missing")
    entry["outcome"] = test.get("outcome")
    entry["duration_s"] = test.get("duration_s", 0.0)
    entry["labels"] = list(test.get("labels", []))
    entry["tail"] = test.get("message", "")
    if entry["status"] == "skipped":
        entry["tail"] = "全量 parity 门禁被跳过（主机无可用方案三后端），按未验证记录"
    return entry


def gate_commands(phase: str) -> list[dict]:
    python = sys.executable
    gates = [
        {
            "id": "out_layout",
            "label": "out/ 产物布局检查",
            "command": [python, "code/scripts/check_out_layout.py", "--strict"],
            "cwd": ROOT,
            "required": True,
        },
        {
            "id": "docs_index",
            "label": "文档索引一致性",
            "command": [python, "code/scripts/gen_docs_index.py", "--check"],
            "cwd": "mirror",
            "required": True,
        },
        {
            "id": "build_paths",
            "label": "CMake 字面路径检查",
            "command": [python, "code/scripts/check_build_paths.py", "--root", "."],
            "cwd": "mirror",
            "required": True,
        },
        {
            "id": "rhi_boundary",
            "label": "RHI 原生后端边界检查",
            "command": [python, "code/scripts/check_rhi_boundary.py", "--check", "--strict"],
            "cwd": "mirror",
            "required": True,
        },
        {
            "id": "rhi_docs",
            "label": "RHI 公开头与 wiki 同步",
            "command": [
                python,
                "docs/wiki/tools/gen_rhi_docs.py",
                "--check",
                "--strict",
                "--require-annotations",
            ],
            "cwd": "mirror",
            "required": True,
            "skip": "rhi_docs",
        },
    ]
    if phase == "local":
        formatter = (
            ROOT
            / "out"
            / "tools"
            / "clang-format-21.1.8"
            / "clang_format"
            / "data"
            / "bin"
            / "clang-format.exe"
        )
        format_command = [python, "code/scripts/format_sources.py", "--check", "--changed", "HEAD"]
        if formatter.exists():
            format_command += ["--clang-format", str(formatter)]
        gates.extend(
            [
                {
                    "id": "format_changed",
                    "label": "改动源码格式检查",
                    "command": format_command,
                    "cwd": ROOT,
                    "required": True,
                    "skip_reason": None if formatter.exists() else "clang-format 21.1.8 工具不可用",
                },
                {
                    "id": "md_links",
                    "label": "Markdown 链接检查（提示）",
                    "command": [python, "code/scripts/check_md_links.py", "--root", "."],
                    "cwd": ROOT,
                    "required": False,
                },
            ]
        )
    return gates


def collect_screenshots(build_dir: Path, phase_start: float, run_dir: Path, phase: str, baseline_dir: Path) -> dict:
    out_dir = run_dir / "ui-screenshots" / phase
    out_dir.mkdir(parents=True, exist_ok=True)
    copied = []
    candidates = []
    for path in build_dir.rglob("*.png"):
        if "CMakeFiles" in path.parts:
            continue
        try:
            if path.stat().st_mtime >= phase_start - 5:
                candidates.append(path)
        except OSError:
            pass
    for path in sorted(candidates):
        rel = path.relative_to(build_dir).as_posix()
        target = out_dir / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
        info = read_png_info(target)
        copied.append(
            {
                "relative": rel,
                "path": str(target),
                "width": info["width"],
                "height": info["height"],
                "sha256": sha256_file(target),
                "size": target.stat().st_size,
            }
        )
    result = {
        "count": len(copied),
        "screenshots": copied,
        "baseline": {"created": [], "unchanged": [], "changed": [], "missing": []},
    }
    baseline_dir.mkdir(parents=True, exist_ok=True)
    for shot in copied:
        rel = shot["relative"]
        if not rel.startswith(VISUAL_BASELINE_PREFIXES):
            continue
        baseline = baseline_dir / rel
        if not baseline.exists():
            baseline.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(shot["path"], baseline)
            result["baseline"]["created"].append(rel)
            continue
        ref_hash = sha256_file(baseline)
        if ref_hash == shot["sha256"]:
            result["baseline"]["unchanged"].append(rel)
            continue
        diff_path = run_dir / "visual-diffs" / phase / (rel + ".diff.png")
        metrics = compare_png(baseline, shot["path"], diff_path)
        entry = {
            "relative": rel,
            "baseline": str(baseline),
            "current": shot["path"],
            "diff": str(diff_path),
            "reference_sha256": ref_hash,
            "current_sha256": shot["sha256"],
            **{key: value for key, value in metrics.items() if key not in ("reference", "current")},
        }
        result["baseline"]["changed"].append(entry)
    return result


def aggregated_phase_report(phase: str, source_meta: dict, steps: list, gates: list, ctest: dict, visual: dict, status: str, duration: float) -> dict:
    return {
        "phase": phase,
        "source": source_meta,
        "status": status,
        "duration_s": round(duration, 2),
        "steps": steps,
        "gates": gates,
        "ctest": ctest,
        "visual": visual,
    }


def execute_phase(
    phase: str,
    *,
    run_dir: Path,
    work_root: Path,
    mirror: Path,
    build_dir: Path,
    env_base: dict,
    snapshot: dict,
    remote: dict,
    baseline_dir: Path,
    build_parallel: int,
    ctest_parallel: int,
    ctest_timeout: float,
) -> dict:
    phase_started = time.time()
    phase_started_dt = now_local()
    phase_dir = run_dir / "phases" / phase
    phase_dir.mkdir(parents=True, exist_ok=True)
    log_dir = phase_dir / "logs"
    temp_dir = run_dir / "tmp" / phase
    temp_dir.mkdir(parents=True, exist_ok=True)
    env = env_base.copy()
    env["TEMP"] = str(temp_dir / "temp")
    env["TMP"] = str(temp_dir / "temp")
    env["APPDATA"] = str(temp_dir / "appdata")
    env["LOCALAPPDATA"] = str(temp_dir / "localappdata")
    for key in ("TEMP", "TMP", "APPDATA", "LOCALAPPDATA"):
        Path(env[key]).mkdir(parents=True, exist_ok=True)
    steps: list[dict] = []
    gates: list[dict] = []
    status = "passed"
    source_meta = {
        "phase": phase,
        "mode": phase,
        "head": remote.get("sha") if phase == "remote" else snapshot["head"],
        "branch": snapshot["branch"],
        "local_fingerprint": None if phase == "remote" else snapshot["worktree_fingerprint"],
        "remote_sha": remote.get("sha"),
        "remote_error": remote.get("error"),
        "local_dirty": False if phase == "remote" else snapshot["has_local_changes"],
    }

    def add_step(step_id: str, label: str, result: dict, summary: str = "") -> dict:
        entry = {
            "id": step_id,
            "label": label,
            "command": result.get("command", ""),
            "returncode": result.get("returncode"),
            "timed_out": result.get("timed_out", False),
            "duration_s": result.get("duration_s", 0),
            "log": result.get("log", ""),
            "status": "passed" if result.get("returncode") == 0 and not result.get("timed_out") else "failed",
            "summary": summary,
        }
        steps.append(entry)
        return entry

    # Prepare source mirror.
    if phase == "local":
        sync = sync_source_tree(ROOT, mirror, [".git", "out", ".githooks", ".vscode"])
        add_step(
            "mirror",
            "同步本地工作区到独立源码副本",
            {"command": sync["command"], "returncode": sync["returncode"], "duration_s": sync["duration_s"], "log": ""},
            f"copied={sync['copied']} deleted={sync['deleted']} unchanged={sync['unchanged']}",
        )
        if not sync["ok"]:
            status = "failed"
            return aggregated_phase_report(phase, source_meta, steps, gates, parse_junit(Path("__missing__"), {}), {"count": 0, "screenshots": [], "baseline": {"created": [], "unchanged": [], "changed": [], "missing": []}}, status, time.time() - phase_started)
    else:
        remote_sync = prepare_remote_source(
            work_root, remote.get("url") or "origin", remote["sha"], mirror
        )
        sync_log = phase_dir / "logs" / "remote-source.log"
        sync_log.write_text(json.dumps(remote_sync, ensure_ascii=False, indent=2), encoding="utf-8")
        entry = {
            "command": "git fetch --depth 1 origin <remote-sha>; git archive; tar -xf; robocopy /MIR",
            "returncode": 0 if remote_sync.get("ok") else 1,
            "duration_s": remote_sync.get("sync", {}).get("duration_s", 0),
            "log": str(sync_log),
            "timed_out": False,
        }
        add_step("mirror", "提取远端最新提交到独立源码副本", entry, remote_sync.get("error", ""))
        source_meta["remote_sha"] = remote.get("sha")
        source_meta["mode"] = "remote"
        status = "passed" if remote_sync.get("ok") else "failed"
        if not remote_sync.get("ok"):
            return aggregated_phase_report(phase, source_meta, steps, gates, parse_junit(Path("__missing__"), {}), {"count": 0, "screenshots": [], "baseline": {"created": [], "unchanged": [], "changed": [], "missing": []}}, status, time.time() - phase_started)

    # Seed the private shader cache from the repository's read-only offline
    # cache.  Compiling the reference ray-tracing shader with FXC from scratch
    # takes minutes; the files are content-addressed so copying is safe.
    shared_shader_cache = ROOT / "out" / "shader-cache"
    private_shader_cache = work_root / "shader-cache"
    if shared_shader_cache.is_dir():
        private_shader_cache.mkdir(parents=True, exist_ok=True)
        for cached in shared_shader_cache.iterdir():
            if not cached.is_file():
                continue
            target = private_shader_cache / cached.name
            try:
                if not target.exists() or target.stat().st_size != cached.stat().st_size:
                    shutil.copy2(cached, target)
            except OSError:
                pass

    # Configure.
    configure_cmd = [
        str(CMAKE),
        "-S",
        str(mirror / "code" / "cmake" / "portable-editor"),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_PREFIX_PATH={QT_DIR.as_posix()}",
        f"-DMDS_DXC={(ROOT / 'out' / 'dxc-dist' / 'dxc.exe').as_posix()}",
        f"-DMDS_SPIRV_VAL={(ROOT / 'out' / 'tools' / 'spirv-val.exe').as_posix()}",
        f"-DMDS_VULKAN_INCLUDE={(ROOT / 'out' / 'tools' / 'KhronosGroup-Vulkan-Headers-6802bb4' / 'include').as_posix()}",
        f"-DMDS_SHADER_CACHE_DIR={(work_root / 'shader-cache').as_posix()}",
        f"-DFETCHCONTENT_SOURCE_DIR_MDS_MEDIA_HEADERS={(ROOT / 'out' / 'tools' / 'ffmpeg-7.1.1').as_posix()}",
        f"-DMDS_EDITOR_FONT_FILE={(ROOT / 'out' / 'editor-fonts' / 'NotoSansCJK-Regular.ttc').as_posix()}",
        f"-DMDS_DIST_DIR={(work_root / 'dist').as_posix()}",
        f"-DMDS_DIST_ARCHIVE_DIR={(work_root / 'releases').as_posix()}",
    ]
    cfg_log = log_dir / "configure.log"
    cfg = run_command(
        configure_cmd, cwd=mirror, env=env, log_path=cfg_log, timeout=600, inherit_console=True
    )
    cfg["log"] = str(cfg_log)
    missing_rules = (
        ninja_missing_rules(build_dir)
        if cfg["returncode"] == 0 and not cfg.get("timed_out")
        else []
    )
    if missing_rules:
        note = (
            "\n\n[runner] configure wrote build.ninja but CMakeFiles/rules.ninja is missing "
            f"{len(missing_rules)} rule(s) (e.g. {', '.join(missing_rules[:5])}). "
            "CMake 3.31.6-msvc6 omits rules.ninja unless it inherits a console; "
            "run this acceptance from a console-attached (hidden) host.\n"
        )
        cfg["returncode"] = 1
        cfg["missing_ninja_rules"] = len(missing_rules)
        cfg["text"] = (cfg.get("text", "") + note).strip()
        try:
            with cfg_log.open("a", encoding="utf-8") as handle:
                handle.write(note)
        except OSError:
            pass
    entry = add_step("configure", "CMake 配置独立构建", cfg)
    if entry["status"] != "passed":
        status = "failed"
        visual = collect_screenshots(build_dir, phase_started, run_dir, phase, baseline_dir)
        return aggregated_phase_report(phase, source_meta, steps, gates, parse_junit(Path("__missing__"), {}), visual, status, time.time() - phase_started)

    # Repository gates (run after sync so they inspect the snapshot under test).
    for gate in gate_commands(phase):
        cwd = ROOT if gate["cwd"] == ROOT else mirror
        command = gate["command"]
        log = log_dir / f"gate-{gate['id']}.log"
        if gate.get("skip_reason"):
            log.write_text(gate["skip_reason"], encoding="utf-8")
            gates.append(
                {
                    "id": gate["id"],
                    "label": gate["label"],
                    "required": gate["required"],
                    "status": "skipped",
                    "command": " ".join(command),
                    "returncode": None,
                    "duration_s": 0,
                    "log": str(log),
                    "tail": gate["skip_reason"],
                }
            )
            continue
        result = run_command(command, cwd=cwd, env=env, log_path=log, timeout=300)
        gate_status = "passed" if result["returncode"] == 0 and not result["timed_out"] else "failed"
        entry = {
            "id": gate["id"],
            "label": gate["label"],
            "required": gate["required"],
            "status": gate_status,
            "command": result["command"],
            "returncode": result["returncode"],
            "duration_s": result["duration_s"],
            "log": str(log),
            "tail": result["text"][-1200:],
        }
        gates.append(entry)
        if gate_status != "passed" and gate["required"]:
            status = "failed"

    # Build every target (full unit/integration/GPU/UI suites).
    build_cmd = [
        str(CMAKE),
        "--build",
        str(build_dir),
        "--target",
        "all",
        "--parallel",
        str(build_parallel),
        "--",
        "-k",
        "0",
    ]
    build_log = log_dir / "build.log"
    build = run_command(
        build_cmd, cwd=mirror, env=env, log_path=build_log, timeout=4200, inherit_console=True
    )
    build["log"] = str(build_log)
    entry = add_step("build", "全量构建 all 目标", build, "\n".join(build["text"].splitlines()[-8:]))
    build_failed = entry["status"] != "passed"
    if build_failed:
        status = "failed"

    # CTest inventory and full run.
    inventory_log = log_dir / "ctest-inventory.json"
    inv = run_command(
        [str(CTEST), "--test-dir", str(build_dir), "--show-only=json-v1"],
        cwd=mirror,
        env=env,
        timeout=120,
    )
    labels_by_test: dict[str, set[str]] = {}
    inventory_error = None
    try:
        inventory_path = Path(inventory_log)
        inv_text = inv["text"]
        first_brace = inv_text.find("{")
        last_brace = inv_text.rfind("}")
        if first_brace >= 0 and last_brace > first_brace:
            inv_json = inv_text[first_brace : last_brace + 1]
            inventory_path.write_text(inv_json, encoding="utf-8")
            inventory = json.loads(inv_json)
            for test in inventory.get("tests", []):
                raw_properties = test.get("properties", {})
                if isinstance(raw_properties, dict):
                    properties = raw_properties
                elif isinstance(raw_properties, list):
                    properties = {
                        entry.get("name"): entry.get("value")
                        for entry in raw_properties
                        if isinstance(entry, dict) and entry.get("name")
                    }
                else:
                    properties = {}
                raw_labels = properties.get("LABELS", [])
                if isinstance(raw_labels, str):
                    raw_labels = raw_labels.split(";")
                labels_by_test[test.get("name", "")] = set(raw_labels or [])
        else:
            inventory_error = inv["text"][-500:]
    except (OSError, ValueError) as exc:
        inventory_error = str(exc)
    inventory_info = {
        "test_count": len(labels_by_test),
        "labels": {name: sorted(labels) for name, labels in sorted(labels_by_test.items())},
        "error": inventory_error,
    }
    write_json(phase_dir / "ctest-inventory.json", inventory_info)
    # F5: new Velvet tests must be reachable from a CI workflow, not only from
    # a local CTest invocation.  The current editor workflow filters by labels
    # (p4/p5), so a velvet-labelled test is silently skipped unless the
    # workflow mentions it explicitly or includes the velvet label.
    velvet_tests = sorted(
        name
        for name, labels in labels_by_test.items()
        if "velvet" in labels or "velvet" in name.lower()
    )
    if velvet_tests:
        workflow_dir = mirror / ".github" / "workflows"
        workflow_text = ""
        if workflow_dir.is_dir():
            for workflow in sorted(workflow_dir.glob("*.y*ml")):
                workflow_text += "\n" + workflow.read_text(encoding="utf-8", errors="replace")
        covered = "velvet" in workflow_text.lower() or any(
            name in workflow_text for name in velvet_tests
        )
        ci_log = log_dir / "gate-ci-velvet.txt"
        if covered:
            ci_log.write_text(
                "Velvet tests reachable from workflow: " + ", ".join(velvet_tests) + "\n",
                encoding="utf-8",
            )
            ci_status = "passed"
        else:
            ci_log.write_text(
                "CI workflows do not mention velvet or any Velvet test: "
                + ", ".join(velvet_tests)
                + "\nCurrent ctest invocations filter by labels `p4|p5` or explicit regexes; "
                "velvet tests are labelled frontend_qt;velvet.\n",
                encoding="utf-8",
            )
            ci_status = "failed"
            status = "failed"
        gates.append(
            {
                "id": "ci_velvet_workflow",
                "label": "Velvet 新测试接入 CI workflow",
                "required": True,
                "status": ci_status,
                "command": "inspect labels + .github/workflows",
                "returncode": 0 if covered else 1,
                "duration_s": 0,
                "log": str(ci_log),
                "tail": "" if covered else "Velvet tests not referenced by workflows",
            }
        )

    junit = phase_dir / "ctest-junit.xml"
    ctest_log = log_dir / "ctest.log"
    ctest = run_command(
        [
            str(CTEST),
            "--test-dir",
            str(build_dir),
            "--output-on-failure",
            "--output-junit",
            str(junit),
            "--parallel",
            str(ctest_parallel),
            "--timeout",
            "600",
            "--no-tests=error",
        ],
        cwd=mirror,
        env=env,
        log_path=ctest_log,
        timeout=ctest_timeout,
    )
    ctest["log"] = str(ctest_log)
    entry = add_step(
        "ctest",
        "全量 CTest（含慢速/GPU/RT 用例）",
        ctest,
        "\n".join(ctest["text"].splitlines()[-12:]),
    )
    parsed = parse_junit(junit, labels_by_test)
    parsed["command"] = ctest["command"]
    parsed["returncode"] = ctest["returncode"]
    parsed["timed_out"] = ctest["timed_out"]
    parsed["duration_s"] = round(ctest["duration_s"], 2)
    parsed["junit"] = str(junit)
    parsed["log"] = str(ctest_log)
    parsed["inventory_count"] = len(labels_by_test)
    parsed["inventory_error"] = inventory_error
    parity_gate = summarize_rt_parity_gate(parsed)
    gates.append(parity_gate)
    parity_log = log_dir / "gate-rt_parity_full_gate.txt"
    parity_log.write_text(
        f"status={parity_gate['status']}\n"
        f"duration_s={parity_gate['duration_s']}\n"
        f"command={parity_gate['command']}\n"
        f"{parity_gate['tail']}\n",
        encoding="utf-8",
    )
    parity_gate["log"] = str(parity_log)
    if parity_gate["status"] in ("failed", "missing"):
        status = "failed"
    if entry["status"] != "passed" or parsed["failed_count"] > 0:
        status = "failed"
    elif parsed["skipped"] > 0:
        # Skipped suites are kept visible but do not fail the cycle by themselves.
        pass

    visual = collect_screenshots(build_dir, phase_started, run_dir, phase, baseline_dir)
    if visual["count"] == 0:
        visual["note"] = "没有在构建目录发现本次运行的 PNG 截图"
    return aggregated_phase_report(phase, source_meta, steps, gates, parsed, visual, status, time.time() - phase_started)


def combine_reports(
    run_id: str,
    started: dt.datetime,
    ended: dt.datetime,
    *,
    update_info: dict,
    env_info: dict,
    snapshot_start: dict,
    snapshot_end: dict,
    remote: dict,
    phases: list[dict],
    work_root: Path,
    build_dir: Path,
    trigger: str,
    status_override: str | None = None,
    process_check: dict | None = None,
) -> dict:
    duration = (ended - started).total_seconds()
    changed_during = snapshot_start["worktree_fingerprint"] != snapshot_end["worktree_fingerprint"]
    required_gate_failures = []
    gates = []
    for phase_report in phases:
        for gate in phase_report["gates"]:
            gate = dict(gate)
            if len(phases) > 1:
                gate["id"] = f"{phase_report['phase']}:{gate['id']}"
            gates.append(gate)
            if gate["status"] != "passed" and gate.get("required", True):
                required_gate_failures.append(gate["id"])
    ctest_total = {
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
    for phase_report in phases:
        phase_name = phase_report["phase"]
        c = phase_report["ctest"]
        for key in ("total", "passed", "failed_count", "skipped"):
            ctest_total[key] += c.get(key, 0)
        for key in ("ui", "unit"):
            for field in ("total", "passed", "failed", "skipped"):
                ctest_total[key][field] += c.get(key, {}).get(field, 0)
            ctest_total[key]["duration_s"] = round(
                ctest_total[key]["duration_s"] + c.get(key, {}).get("duration_s", 0), 2
            )
            ctest_total[key]["failed_names"].extend(
                [f"{phase_name}:{name}" if len(phases) > 1 else name for name in c.get(key, {}).get("failed_names", [])]
            )
        ctest_total["failed"].extend(
            [f"{phase_name}:{name}" if len(phases) > 1 else name for name in c.get("failed", [])]
        )
        ctest_total["skipped_tests"].extend(
            [f"{phase_name}:{name}" if len(phases) > 1 else name for name in c.get("skipped_tests", [])]
        )
        ctest_total["duration_s"] = round(ctest_total["duration_s"] + c.get("duration_s", 0), 2)
        ctest_total["tests"].extend(c.get("tests", []))
    ctest_total["failed"].sort()
    if phases:
        ctest_total["command"] = phases[0]["ctest"].get("command", "")
        ctest_total["returncode"] = max((p["ctest"].get("returncode", 0) for p in phases), default=0)
        ctest_total["timed_out"] = any(p["ctest"].get("timed_out") for p in phases)
        ctest_total["junit"] = phases[0]["ctest"].get("junit", "")
        ctest_total["log"] = phases[0]["ctest"].get("log", "")
        ctest_total["inventory_count"] = phases[0]["ctest"].get("inventory_count", 0)
    failed_tests = ctest_total["failed"]
    steps = []
    for phase_report in phases:
        for step in phase_report["steps"]:
            step = dict(step)
            if len(phases) > 1:
                step["id"] = f"{phase_report['phase']}:{step['id']}"
            steps.append(step)
    failed_steps = [s for s in steps if s["status"] != "passed"]

    status = "passed"
    if failed_steps or failed_tests or required_gate_failures:
        status = "failed"
    else:
        visual_changed = any(p["visual"]["baseline"]["changed"] for p in phases)
        if changed_during or visual_changed:
            status = "passed_with_warnings"
    if status_override:
        status = status_override

    # Failure candidates use the acceptance severity vocabulary.  They remain
    # candidates until the test engineer reviews and de-duplicates them.
    candidates = []
    for gate in gates:
        if gate["status"] != "passed":
            candidates.append(
                {
                    "severity": "阻塞" if gate.get("required", True) else "建议",
                    "kind": "gate",
                    "id": gate["id"],
                    "expected": "仓库自检通过",
                    "actual": f"退出码 {gate.get('returncode')}",
                    "evidence": gate.get("log"),
                    "status": "待复核",
                }
            )
    for step in failed_steps:
        if step["id"].endswith(":ctest") or step["id"] == "ctest":
            continue
        candidates.append(
            {
                "severity": "阻塞",
                "kind": "step",
                "id": step["id"],
                "expected": "构建/准备步骤成功",
                "actual": f"退出码 {step.get('returncode')}（超时={step.get('timed_out')}）",
                "evidence": step.get("log"),
                "status": "待复核",
            }
        )
    if failed_tests:
        test_messages = {
            t["name"]: t.get("message", "")
            for p in phases
            for t in p["ctest"].get("tests", [])
            if t["outcome"] == "failed"
        }
        for name in failed_tests:
            candidates.append(
                {
                    "severity": "重要",
                    "kind": "ctest",
                    "id": name,
                    "expected": "测试通过",
                    "actual": "测试失败" + (f"：{test_messages.get(name.split(':')[-1], '')}" if test_messages else ""),
                    "evidence": ctest_total.get("junit"),
                    "status": "待复核",
                }
            )
    visual_changes = []
    for p in phases:
        for entry in p["visual"]["baseline"]["changed"]:
            visual_changes.append({"phase": p["phase"], **entry})
    for entry in visual_changes:
        candidates.append(
            {
                "severity": "建议",
                "kind": "visual",
                "id": entry["relative"],
                "expected": "与基线截图一致",
                "actual": f"MAE={entry.get('mae')}，变化像素比例={entry.get('changed_ratio')}",
                "evidence": entry.get("diff"),
                "status": "待验收Agent复核",
            }
        )
    if changed_during:
        candidates.append(
            {
                "severity": "重要",
                "kind": "snapshot",
                "id": "source-changed-during-run",
                "expected": "验收期间工作区保持稳定",
                "actual": "工作区快照在运行期间发生变化，本轮结果对应混合快照",
                "evidence": "report.json 的 snapshot_start / snapshot_end",
                "status": "需下一轮复验",
            }
        )
    if process_check and process_check.get("checked") and process_check.get("status") != "passed":
        candidates.append(
            {
                "severity": "阻塞",
                "kind": "process",
                "id": "leftover-mds-process",
                "expected": "关闭后 MikuDanceStudioNG（含 --velvet-probe）与测试进程全部退出，无残留",
                "actual": (
                    f"残留 {process_check['leftover_count']} 个进程，已清理 PID "
                    + (",".join(str(pid) for pid in process_check.get("cleaned_pids", [])) or "无")
                    + f"；清理后仍残留 {process_check.get('residue_after_count', 0)} 个；"
                    + f"扫描错误：{process_check.get('scan_errors', [])}"
                ),
                "evidence": process_check.get("log"),
                "status": "待复核",
            }
        )
        if status in ("passed", "passed_with_warnings"):
            status = "failed"
    candidates.sort(key=lambda item: ({"阻塞": 0, "重要": 1, "建议": 2}.get(item["severity"], 9), item["id"]))

    failure_ids = sorted({c["id"] for c in candidates if c["kind"] in ("gate", "step", "ctest")})
    bug_signature = sha256_bytes("\n".join(failure_ids).encode("utf-8"))[:16] if failure_ids else ""
    report = {
        "schema": 1,
        "run_id": run_id,
        "trigger": trigger,
        "started_at": iso(started),
        "ended_at": iso(ended),
        "duration_s": round(duration, 2),
        "status": status,
        "update": update_info,
        "environment": env_info,
        "snapshot_start": snapshot_start,
        "snapshot_end": snapshot_end,
        "source_changed_during_run": changed_during,
        "remote": remote,
        "work_root": str(work_root),
        "build_dir": str(build_dir),
        "silent": True,
        "visible_windows": False,
        "phases": phases,
        "steps": steps,
        "gates": gates,
        "ctest": ctest_total,
        "visual_changes": visual_changes,
        "process_exit_check": process_check
        or {"checked": False, "leftover_count": 0, "leftover": [], "cleaned_pids": [], "status": "not_run"},
        "bug_candidates": candidates,
        "bug_signature": bug_signature,
        "failed_count": len(failed_steps) + len(failed_tests) + len(required_gate_failures),
        "blocked_count": 0,
        "warning_count": len(visual_changes) + (1 if changed_during else 0),
        "limitations": [
            "默认静默模式不运行可见窗口/抢焦点的 --velvet-probe，真实前台路由探针由验收Agent在安全时段单独执行。",
            "仅在本机 Windows x64 + 当前工具链环境验证；跨平台、真实混合 DPI、真实触摸/IME 硬件未在本轮执行。",
            "全量 CTest 中标记跳过的用例按未验证记录，不等同于通过。",
        ],
    }
    return report


def render_markdown(report: dict) -> str:
    lines = [
        f"# 自动验收报告 · {report['run_id']}",
        "",
        f"- 状态：**{report['status']}**",
        f"- 开始/结束：{report['started_at']} → {report['ended_at']}，耗时 {report['duration_s']} 秒",
        f"- 触发：{report.get('trigger', 'manual')}；静默模式：{report.get('silent')}（无可见窗口）",
        f"- 写入策略：仅 `out/evidence/auto-acceptance/`；构建目录：`{report['work_root']}`（项目外独立构建）",
        "",
        "## 更新检测与快照",
        "",
        f"- 本地 HEAD：`{report['snapshot_start']['head']}`，分支 `{report['snapshot_start']['branch']}`，"
        f"工作区改动 {report['snapshot_start']['status_count']} 条，指纹 `{report['snapshot_start']['worktree_fingerprint'][:16]}`",
        f"- 远端 `{report['remote'].get('remote')}/{report['remote'].get('branch')}`："
        f"`{report['remote'].get('sha')}`；错误：{report['remote'].get('error') or '无'}",
        f"- 本轮执行阶段：{', '.join(p['phase'] for p in report['phases'])}；"
        f"运行期间工作区变化：{report['source_changed_during_run']}",
        "",
        "## 结果摘要",
        "",
        "| 项 | 结果 | 耗时(s) | 证据 |",
        "|---|---|---|---|",
    ]
    for step in report["steps"]:
        lines.append(
            f"| {step['label']} | {step['status']} | {step['duration_s']} | `{step.get('log') or '见 report.json'}` |"
        )
    c = report["ctest"]
    lines.extend(
        [
            f"| CTest 全量合计 | {c['passed']} 通过 / {c['failed_count']} 失败 / {c['skipped']} 跳过，共 {c['total']} | {c['duration_s']} | `{c.get('junit', '')}` |",
            f"| ↳ UI/功能验收 | {c['ui']['passed']} 通过 / {c['ui']['failed']} 失败 / {c['ui']['skipped']} 跳过，共 {c['ui']['total']} | {c['ui']['duration_s']} | 同上 |",
            f"| ↳ 单元/集成/GPU/RT | {c['unit']['passed']} 通过 / {c['unit']['failed']} 失败 / {c['unit']['skipped']} 跳过，共 {c['unit']['total']} | {c['unit']['duration_s']} | 同上 |",
            "",
            "## 仓库门禁",
            "",
        ]
    )
    if report["gates"]:
        for gate in report["gates"]:
            lines.append(
                f"- `{gate['id']}`：{gate['status']}（退出码 {gate['returncode']}，必需={gate['required']}）— `{gate['log']}`"
            )
    else:
        lines.append("- 未执行")
    lines.extend(["", "## 失败测试", ""])
    if c["failed"]:
        for name in c["failed"]:
            lines.append(f"- `{name}`")
    else:
        lines.append("- 无")
    lines.extend(["", "## 跳过用例（未验证）", ""])
    if c["skipped_tests"]:
        for name in c["skipped_tests"]:
            lines.append(f"- `{name}`")
    else:
        lines.append("- 无")
    lines.extend(["", "## 进程退出检查", ""])
    process_check = report.get("process_exit_check") or {}
    if process_check.get("checked"):
        lines.append(
            f"- 结果：{process_check.get('status')}（强制检查项，基于真实进程表扫描+清理后复扫）；残留 "
            f"{process_check.get('leftover_count', 0)} 个；已清理 PID："
            f"{', '.join(str(pid) for pid in process_check.get('cleaned_pids', [])) or '无'}；"
            f"清理后仍残留 {process_check.get('residue_after_count', 0)} 个；"
            f"扫描错误：{process_check.get('scan_errors', [])}；"
            f"观察到其他角色/非本轮的 MikuDanceStudioNG 进程 {process_check.get('observed_other_count', 0)} 个（未干预）；"
            f"证据：`{process_check.get('log', '')}`"
        )
        for item in process_check.get("leftover", []):
            lines.append(
                f"  - PID {item.get('ProcessId')} {item.get('Name')} "
                f"`{item.get('ExecutablePath')}` cmd=`{item.get('CommandLine')}`"
            )
        for item in process_check.get("residue_after", []):
            lines.append(
                f"  - 清理后仍存活 PID {item.get('ProcessId')} {item.get('Name')} "
                f"`{item.get('ExecutablePath')}` cmd=`{item.get('CommandLine')}`"
            )
    else:
        lines.append("- 未执行")
    lines.extend(["", "## 视觉与截图", ""])
    for phase in report["phases"]:
        visual = phase["visual"]
        base = visual["baseline"]
        lines.append(
            f"- `{phase['phase']}`：收集 {visual['count']} 张 PNG；基线新建 {len(base['created'])}、"
            f"一致 {len(base['unchanged'])}、变化 {len(base['changed'])}。"
        )
        for entry in base["changed"]:
            lines.append(
                f"  - 变化 `{entry['relative']}`：MAE={entry.get('mae')}，变化像素={entry.get('changed_pixels')}，diff=`{entry.get('diff')}`"
            )
    lines.extend(["", "## Bug 候选（待去重分级）", ""])
    if report["bug_candidates"]:
        lines.extend(["| 级别 | 类型 | 项 | 期望 | 实际 | 证据 |", "|---|---|---|---|---|---|"])
        for item in report["bug_candidates"]:
            lines.append(
                f"| {item['severity']} | {item['kind']} | {item['id']} | {item['expected']} | {item['actual']} | `{item.get('evidence') or ''}` |"
            )
    else:
        lines.append("- 无")
    lines.extend(["", "## 限制与未验证", ""])
    for item in report.get("limitations", []):
        lines.append(f"- {item}")
    lines.append("")
    return "\n".join(lines)


def write_cycle_outputs(evidence: Path, report: dict, report_dir: Path) -> dict:
    report_json = report_dir / "report.json"
    report_md = report_dir / "report.md"
    write_json(report_json, report)
    report_md.write_text(render_markdown(report), encoding="utf-8")
    summary = {
        "run_id": report["run_id"],
        "status": report["status"],
        "started_at": report["started_at"],
        "ended_at": report["ended_at"],
        "duration_s": report["duration_s"],
        "report_json": str(report_json),
        "report_md": str(report_md),
        "ctest": {
            "total": report.get("ctest", {}).get("total", 0),
            "passed": report.get("ctest", {}).get("passed", 0),
            "failed_count": report.get("ctest", {}).get("failed_count", 0),
            "skipped": report.get("ctest", {}).get("skipped", 0),
            "ui": report.get("ctest", {}).get("ui", {}),
            "unit": report.get("ctest", {}).get("unit", {}),
        },
        "failed_count": report.get("failed_count", 0),
        "blocked_count": report.get("blocked_count", 0),
        "warning_count": report.get("warning_count", 0),
        "bug_signature": report.get("bug_signature", ""),
        "head": report.get("snapshot_start", {}).get("head", ""),
        "head_end": report.get("snapshot_end", {}).get("head", ""),
        "worktree_fingerprint": report.get("snapshot_start", {}).get("worktree_fingerprint", ""),
        "source_changed_during_run": report.get("source_changed_during_run", False),
        "skipped_reason": report.get("skipped_reason", ""),
    }
    write_json(evidence / "latest.json", summary)
    (evidence / "latest.md").write_text(render_markdown(report), encoding="utf-8")
    if report["status"] in ("failed", "blocked"):
        write_json(evidence / "latest_failure.json", summary)
    elif report["status"] in ("passed", "passed_with_warnings") and report.get("phases"):
        # A later successful evaluation resolves the previous failure notice.
        # Skipped-no-update cycles leave the marker intact; only a later
        # successful evaluation clears the previous failure notice.
        try:
            (evidence / "latest_failure.json").unlink()
        except OSError:
            pass
    history_entry = dict(summary)
    history_entry["kind"] = "evaluated" if report.get("phases") else "skipped"
    with (evidence / "history.jsonl").open("a", encoding="utf-8") as handle:
        handle.write(json.dumps(history_entry, ensure_ascii=False) + "\n")
    return summary


def acquire_lock(evidence: Path, run_id: str) -> tuple[bool, Path]:
    evidence.mkdir(parents=True, exist_ok=True)
    lock = evidence / ".run.lock"
    if lock.exists():
        owner = read_json(lock / "owner.json", {}) or {}
        if pid_alive(int(owner.get("pid", 0))):
            return False, lock
        shutil.rmtree(lock, ignore_errors=True)
    try:
        lock.mkdir()
    except OSError:
        return False, lock
    write_json(lock / "owner.json", {"pid": os.getpid(), "run_id": run_id, "started_at": iso(now_local())})
    return True, lock


def release_lock(lock: Path, active_marker: Path) -> None:
    try:
        active_marker.unlink()
    except OSError:
        pass
    shutil.rmtree(lock, ignore_errors=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work-root", type=Path, default=DEFAULT_WORK_ROOT)
    parser.add_argument("--evidence-dir", type=Path, default=EVIDENCE)
    parser.add_argument("--trigger", default="manual", choices=["manual", "schedule", "selftest"])
    parser.add_argument("--build-parallel", type=int, default=4)
    # Heavy GPU/RT parity tests have tight TIMEOUT properties (300-1800s).
    # Running them beside other multi-threaded tests on a busy desktop made
    # rt_parity_ab_quick time out at 300s even though it passes alone; keep
    # the full run serial by default to avoid false timeout failures.
    parser.add_argument("--ctest-parallel", type=int, default=1)
    parser.add_argument("--ctest-timeout", type=float, default=7200)
    parser.add_argument("--force", action="store_true", help="ignore the no-update skip and run anyway")
    parser.add_argument("--selftest-hooks", action="store_true", help="internal: exercise skip/update paths only")
    args = parser.parse_args(argv)
    evidence = args.evidence_dir.resolve()
    work_root = args.work_root.resolve()
    run_started = now_local()
    run_id = run_started.strftime("%Y%m%d-%H%M%S")
    run_dir = evidence / "runs" / run_id
    suffix = 2
    while run_dir.exists():
        run_id = f"{run_started.strftime('%Y%m%d-%H%M%S')}-{suffix}"
        run_dir = evidence / "runs" / run_id
        suffix += 1
    ok_lock, lock = acquire_lock(evidence, run_id)
    if not ok_lock:
        print(f"another acceptance run is active ({lock})")
        return 3
    active_marker = evidence / "active_run.json"
    run_dir.mkdir(parents=True, exist_ok=True)
    write_json(active_marker, {"run_id": run_id, "pid": os.getpid(), "started_at": iso(run_started)})
    try:
        evidence.mkdir(parents=True, exist_ok=True)
        work_root.mkdir(parents=True, exist_ok=True)
        (work_root / "logs").mkdir(exist_ok=True)
        env_base = load_msvc_env()
        env_info = toolchain_fingerprint(env_base)
        snapshot_start = snapshot_worktree()
        remote = remote_state(snapshot_start["branch"])
        state_path = evidence / "state" / "last_evaluated.json"
        previous = read_json(state_path, {}) or {}
        # If there was no previous state and remote is reachable equal to HEAD,
        # phases contains local (dirty or clean); clean+remote-ahead tests the
        # latest remote commit instead of a stale local HEAD.
        update_info, phases = decide_phases(
            previous,
            snapshot_start,
            remote,
            env_info["fingerprint"],
            force=args.force,
        )
        write_json(run_dir / "snapshot_start.json", snapshot_start)
        write_json(run_dir / "environment.json", env_info)
        write_json(run_dir / "update.json", {"update": update_info, "remote": remote})

        if args.selftest_hooks:
            print(json.dumps({"update": update_info, "previous": previous is not None}, ensure_ascii=False))
            return 0

        if not phases:
            ended = now_local()
            report = {
                "schema": 1,
                "run_id": run_id,
                "trigger": args.trigger,
                "started_at": iso(run_started),
                "ended_at": iso(ended),
                "duration_s": round((ended - run_started).total_seconds(), 2),
                "status": "skipped_no_update",
                "skipped_reason": "no local/remote/acceptance-baseline/toolchain change since last evaluated run",
                "update": update_info,
                "environment": env_info,
                "snapshot_start": snapshot_start,
                "snapshot_end": snapshot_start,
                "source_changed_during_run": False,
                "remote": remote,
                "work_root": str(work_root),
                "build_dir": str(work_root / "build"),
                "silent": True,
                "visible_windows": False,
                "phases": [],
                "steps": [],
                "gates": [],
                "ctest": {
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
                },
                "gates": [],
                "visual_changes": [],
                "bug_candidates": [],
                "bug_signature": "",
                "failed_count": 0,
                "blocked_count": 0,
                "warning_count": 0,
                "limitations": [],
            }
            write_cycle_outputs(evidence, report, run_dir)
            print(f"{run_id}: skipped_no_update ({report['duration_s']}s)")
            return 0

        mirror = work_root / "source"
        build_dir = work_root / "build"
        baseline_dir = evidence / "baseline"
        phase_reports = []
        for phase in phases:
            print(f"{run_id}: executing phase {phase}")
            phase_report = execute_phase(
                phase,
                run_dir=run_dir,
                work_root=work_root,
                mirror=mirror,
                build_dir=build_dir,
                env_base=env_base,
                snapshot=snapshot_start,
                remote=remote,
                baseline_dir=baseline_dir,
                build_parallel=args.build_parallel,
                ctest_parallel=args.ctest_parallel,
                ctest_timeout=args.ctest_timeout,
            )
            phase_reports.append(phase_report)
            # Persist partial results so a long remote phase leaves evidence.
            write_json(run_dir / "phases" / phase / "report.json", phase_report)
        ended = now_local()
        snapshot_end = snapshot_worktree()
        process_check = check_process_exit(evidence, run_id, build_dir, work_root, run_dir / "phases" / "process")
        write_json(run_dir / "snapshot_end.json", snapshot_end)
        report = combine_reports(
            run_id,
            run_started,
            ended,
            update_info=update_info,
            env_info=env_info,
            snapshot_start=snapshot_start,
            snapshot_end=snapshot_end,
            remote=remote,
            phases=phase_reports,
            work_root=work_root,
            build_dir=build_dir,
            trigger=args.trigger,
            process_check=process_check,
        )
        write_cycle_outputs(evidence, report, run_dir)

        # Only mark a snapshot as evaluated after the full cycle completed.
        # If the worktree changed during the run, save the start fingerprint:
        # the next tick will see the newer fingerprint and re-run.
        evaluated = dict(previous)
        tested_local = "local" in phases
        tested_remote = "remote" in phases or (
            not snapshot_start["has_local_changes"]
            and not remote_differs
            and "local" in phases
        )
        if tested_local:
            evaluated["worktree_fingerprint"] = snapshot_start["worktree_fingerprint"]
        if tested_remote:
            evaluated["remote_sha"] = remote.get("sha")
        if tested_local or tested_remote:
            evaluated["toolchain_fingerprint"] = env_info["fingerprint"]
        evaluated["run_id"] = run_id
        evaluated["evaluated_at"] = iso(ended)
        evaluated["status"] = report["status"]
        evaluated["head"] = snapshot_start["head"]
        write_json(state_path, evaluated)

        # Clean the isolated temp folder; keep the incremental build cache and
        # source mirror outside the project for the next cycle.
        shutil.rmtree(run_dir / "tmp", ignore_errors=True)
        print(
            f"{run_id}: {report['status']} "
            f"(CTest {report['ctest']['passed']}/{report['ctest']['total']}, "
            f"failed={report['ctest']['failed_count']}, skipped={report['ctest']['skipped']})"
        )
        print(f"report: {run_dir / 'report.md'}")
        return 0 if report["status"] in ("passed", "passed_with_warnings") else 1
    except Exception as exc:  # keep evidence on unexpected runner failures
        trace = traceback.format_exc()
        ended = now_local()
        error_report = {
            "schema": 1,
            "run_id": run_id,
            "trigger": args.trigger,
            "started_at": iso(run_started),
            "ended_at": iso(ended),
            "duration_s": round((ended - run_started).total_seconds(), 2),
            "status": "blocked",
            "error": f"{type(exc).__name__}: {exc}",
            "traceback": trace,
            "update": {},
            "environment": {},
            "snapshot_start": {},
            "snapshot_end": {},
            "source_changed_during_run": False,
            "remote": {},
            "work_root": str(work_root),
            "build_dir": str(work_root / "build"),
            "silent": True,
            "visible_windows": False,
            "phases": [],
            "steps": [],
            "gates": [],
            "ctest": {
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
            },
            "gates": [],
            "visual_changes": [],
            "bug_candidates": [
                {
                    "severity": "重要",
                    "kind": "runner",
                    "id": "runner-exception",
                    "expected": "自动验收脚本正常完成",
                    "actual": f"{type(exc).__name__}: {exc}",
                    "evidence": str(run_dir),
                    "status": "待复核",
                }
            ],
            "bug_signature": "runner-exception",
            "failed_count": 1,
            "blocked_count": 1,
            "warning_count": 0,
            "limitations": [],
        }
        try:
            write_cycle_outputs(evidence, error_report, run_dir)
            (run_dir / "runner-exception.txt").write_text(trace, encoding="utf-8")
        except Exception:
            pass
        print(f"{run_id}: blocked runner exception: {error_report['error']}", file=sys.stderr)
        return 2
    finally:
        release_lock(lock, active_marker)


if __name__ == "__main__":
    raise SystemExit(main())
