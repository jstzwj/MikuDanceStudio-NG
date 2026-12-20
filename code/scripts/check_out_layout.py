#!/usr/bin/env python3
"""Check that out/ only holds the artefacts the repository expects.

The contract lives in ``out/AGENTS.md``; the rationale and the operating
procedure live in ``docs/process/OUT_ARTIFACTS.md``. This check is read-only:
``code/scripts/clean_out.py`` is the tool that removes scratch data.

Enforced:

1. top-level entries of ``out/`` are limited to the whitelist below;
2. the only regular files at the ``out/`` root are ``AGENTS.md``/``README.md``;
3. no second build tree (``out/build-*``, ``out/*-build``, ``out/*-check``);
4. no git worktree is registered below ``out/``;
5. only ``AGENTS.md`` and ``README.md`` are tracked below ``out/``.

Reported as warnings unless ``--strict`` is given:

6. ``out/scratch/<task>/`` directories idle for longer than ``--ttl-days``;
7. trees above the size budgets.

Usage:
    python code/scripts/check_out_layout.py [--root .] [--ttl-days 14]
        [--max-total-gb 25] [--max-scratch-gb 5] [--max-task-gb 2]
        [--json] [--strict]
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path

GIB = 1024**3

# Every directory that may exist directly below out/. Keep this table, out/AGENTS.md
# and docs/process/OUT_ARTIFACTS.md in sync when the contract changes.
ALLOWED_DIRS: dict[str, str] = {
    "build": "the only CMake build directory; extra configurations use build/<preset>",
    "dist": "the runnable package produced by the dist target",
    "qt": "pinned Qt SDK; offline machine, never delete",
    "tools": "offline toolchain (ffmpeg source, ninja, spirv-val, cmake, jdk17); never delete",
    "dxc-dist": "DXC runtime; never delete",
    "editor-fonts": "CJK font used when packaging; never delete",
    "shader-cache": "path-tracer kernel cache; deleting forces a long recompile",
    "refs": "reference assets for the ray examples; never delete",
    "releases": "packaged archives",
    "bullet": "Bullet/conan build staging",
    "evidence": "visual and CI evidence that must be kept",
    "scratch": "the only scratch area: scratch/<task>/ is deleted when the task ends",
    "android-test-ime": "test IME apk referenced by code/tests/scripts/test_android_distribution.py",
}
ALLOWED_ROOT_FILES = {"AGENTS.md", "README.md"}
ALLOWED_TRACKED = {"out/AGENTS.md", "out/README.md"}


def human_bytes(size: float) -> str:
    """Render a byte count with two decimals in the largest unit that fits."""
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if size < 1024.0 or unit == "TB":
            return f"{size:.0f} B" if unit == "B" else f"{size:.2f} {unit}"
        size /= 1024.0
    return f"{size:.2f} TB"


def tree_bytes(path: Path) -> int:
    """Total size of a file or directory tree; symlinks are not followed."""
    try:
        if path.is_symlink():
            return 0
        if path.is_file():
            return path.stat().st_size
    except OSError:
        return 0
    total = 0
    for current, _dirs, files in os.walk(path, followlinks=False):
        for name in files:
            try:
                total += os.stat(os.path.join(current, name)).st_size
            except OSError:
                continue
    return total


def is_within(path: Path, parent: Path) -> bool:
    """True when *path* equals *parent* or lives below it (both resolved)."""
    try:
        path.relative_to(parent)
    except ValueError:
        return False
    return True


def registered_worktrees(root: Path) -> list[Path]:
    """Absolute paths of the git worktrees registered for this repository."""
    try:
        proc = subprocess.run(
            ["git", "worktree", "list", "--porcelain"],
            cwd=root, capture_output=True, text=True,
        )
    except OSError:
        return []
    if proc.returncode != 0:
        return []
    found: list[Path] = []
    for line in proc.stdout.splitlines():
        if not line.startswith("worktree "):
            continue
        try:
            found.append(Path(line[len("worktree "):]).resolve())
        except OSError:
            continue
    return found


def tracked_below(root: Path, relative: str) -> list[str] | None:
    """Files git tracks below *relative*, or None when git is unavailable."""
    try:
        proc = subprocess.run(
            ["git", "ls-files", "-z", "--", relative],
            cwd=root, capture_output=True,
        )
    except OSError:
        return None
    if proc.returncode != 0:
        return None
    return [item.decode("utf-8") for item in proc.stdout.split(b"\0") if item]


def second_build_hint(name: str) -> str:
    """Explain the usual cause of a rejected directory name."""
    if name.startswith("build-") or name.endswith(("-build", "-check", "-probe", "-baseline")):
        return ("looks like a one-off build/probe tree; use build/<preset> for extra "
                "configurations and scratch/<task>/ for probes")
    if name.startswith("_") or name.startswith("."):
        return "temporary working directory; put it under scratch/<task>/"
    return "use scratch/<task>/ for temporary output, or delete it"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=".", help="repository root (default: .)")
    parser.add_argument("--ttl-days", type=float, default=14.0,
                        help="idle days before a scratch task is reported (default: 14)")
    parser.add_argument("--max-total-gb", type=float, default=25.0,
                        help="budget for the whole out/ tree (default: 25)")
    parser.add_argument("--max-scratch-gb", type=float, default=5.0,
                        help="budget for out/scratch (default: 5)")
    parser.add_argument("--max-task-gb", type=float, default=2.0,
                        help="budget for a single out/scratch/<task> (default: 2)")
    parser.add_argument("--json", action="store_true", help="emit machine-readable JSON")
    parser.add_argument("--strict", action="store_true", help="fail on warnings as well")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    out = root / "out"
    if not out.exists():
        print("OK: out/ does not exist; nothing to check")
        return 0
    if not out.is_dir():
        print("FAIL: out exists but is not a directory")
        return 1

    violations: list[str] = []
    warnings: list[str] = []
    sizes: dict[str, int] = {}

    entries = sorted(out.iterdir(), key=lambda path: path.name)
    for entry in entries:
        name = entry.name
        sizes[name] = tree_bytes(entry)
        if entry.is_symlink():
            violations.append(f"out/{name}: symlink; out/ holds real trees only")
        elif entry.is_dir():
            if name not in ALLOWED_DIRS:
                violations.append(f"out/{name}: not whitelisted ({second_build_hint(name)})")
        elif name not in ALLOWED_ROOT_FILES:
            allowed = "/".join(sorted(ALLOWED_ROOT_FILES))
            violations.append(
                f"out/{name}: files at the out/ root are limited to {allowed}; "
                "keep scratch output in out/scratch/<task>/"
            )

    for worktree in registered_worktrees(root):
        if is_within(worktree, out):
            violations.append(
                f"git worktree registered below out/: {worktree}; "
                "unregister it with `git worktree remove` instead of deleting the directory"
            )

    tracked = tracked_below(root, "out")
    if tracked is not None:
        for relative in tracked:
            if relative not in ALLOWED_TRACKED:
                violations.append(
                    f"tracked file below out/: {relative}; out/ is ignored except AGENTS.md/README.md"
                )

    scratch_tasks: list[dict[str, object]] = []
    scratch_total = 0
    scratch = out / "scratch"
    if scratch.is_dir() and not scratch.is_symlink():
        now = time.time()
        for item in sorted(scratch.iterdir(), key=lambda path: path.name):
            if not item.is_dir() or item.is_symlink():
                violations.append(
                    f"out/scratch/{item.name}: scratch entries must be task directories"
                )
                continue
            size = tree_bytes(item)
            scratch_total += size
            try:
                idle_days = max(0.0, (now - item.stat().st_mtime) / 86400.0)
            except OSError:
                idle_days = 0.0
            scratch_tasks.append({"name": item.name, "bytes": size, "idle_days": round(idle_days, 1)})
            if idle_days > args.ttl_days:
                warnings.append(
                    f"out/scratch/{item.name}: idle {idle_days:.0f} d, TTL {args.ttl_days:g} d; "
                    f"run `python code/scripts/clean_out.py --apply --task {item.name}`"
                )
            if size > args.max_task_gb * GIB:
                warnings.append(
                    f"out/scratch/{item.name}: {human_bytes(size)} exceeds the "
                    f"{args.max_task_gb:g} GB per-task budget"
                )

    total = sum(sizes.values())
    if total > args.max_total_gb * GIB:
        warnings.append(
            f"out/ holds {human_bytes(total)}, over the {args.max_total_gb:g} GB budget; "
            "run `python code/scripts/clean_out.py` for the current scratch state"
        )
    if scratch_total > args.max_scratch_gb * GIB:
        warnings.append(
            f"out/scratch holds {human_bytes(scratch_total)}, over the "
            f"{args.max_scratch_gb:g} GB budget"
        )

    failed = bool(violations) or (args.strict and bool(warnings))
    if args.json:
        payload = {
            "root": str(out),
            "total_bytes": total,
            "entries": [
                {"name": name, "bytes": sizes[name], "allowed": name in ALLOWED_DIRS or name in ALLOWED_ROOT_FILES}
                for name in sorted(sizes)
            ],
            "scratch": scratch_tasks,
            "violations": violations,
            "warnings": warnings,
            "failed": failed,
        }
        print(json.dumps(payload, ensure_ascii=False, indent=2))
        return 1 if failed else 0

    print(f"out/ layout: {human_bytes(total)} in {len(entries)} top-level entry/entries")
    if scratch_tasks:
        print(f"  scratch: {len(scratch_tasks)} task dir(s), {human_bytes(scratch_total)}")
    largest = sorted(sizes.items(), key=lambda item: item[1], reverse=True)[:3]
    if largest:
        print("  largest: " + ", ".join(f"{name} {human_bytes(size)}" for name, size in largest))
    for item in violations:
        print(f"VIOLATION: {item}")
    for item in warnings:
        print(f"WARNING:   {item}")
    if failed:
        print(f"FAIL: {len(violations)} violation(s), {len(warnings)} warning(s)")
        return 1
    print(f"OK: out/ layout matches the whitelist ({len(warnings)} warning(s))")
    return 0


if __name__ == "__main__":
    sys.exit(main())
