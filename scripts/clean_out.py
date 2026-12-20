#!/usr/bin/env python3
"""Remove scratch data below out/, and nothing else.

The tool is a dry run unless ``--apply`` is passed. Scopes can be combined:

    --task NAME        out/scratch/NAME (repeatable)
    --stale 7d         every out/scratch/* idle for longer than 7 days
    --all-scratch      every task directory below out/scratch/
    --loose            files at the out/ root (never AGENTS.md/README.md)
    --purge-unknown    top-level entries that are not in the whitelist

Running it without a scope prints an overview and deletes nothing.

Refused, always: the whitelisted directories, the two rule files, paths that
resolve outside out/, symlinks, directories that hold a registered git
worktree, and git clones with uncommitted changes (``--force`` overrides only
the last one).
"""
from __future__ import annotations

import argparse
import os
import shutil
import stat
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from check_out_layout import (  # noqa: E402  (path is set up above)
    ALLOWED_DIRS,
    ALLOWED_ROOT_FILES,
    human_bytes,
    is_within,
    registered_worktrees,
    tree_bytes,
)


def parse_age(spec: str) -> float:
    """Turn ``7``, ``7d``, ``12h`` or ``30m`` into seconds."""
    text = spec.strip().lower()
    unit = "d"
    if text.endswith(("d", "h", "m")):
        unit, text = text[-1], text[:-1]
    try:
        value = float(text)
    except ValueError:
        raise SystemExit(f"invalid age {spec!r}; use e.g. 7, 7d, 12h")
    if value < 0:
        raise SystemExit(f"age must not be negative: {spec!r}")
    return value * {"d": 86400.0, "h": 3600.0, "m": 60.0}[unit]


def display(path: Path, root: Path) -> str:
    """Repository-relative path for messages, with a leading ``..`` collapsed."""
    normalized = Path(os.path.normpath(path))
    try:
        return normalized.relative_to(root).as_posix()
    except ValueError:
        return normalized.as_posix()


def _onexc(func, path, _error) -> None:
    """Retry a failed removal after clearing the read-only bit (Windows)."""
    os.chmod(path, stat.S_IWRITE)
    func(path)


def _onerror(func, path, _error_info) -> None:
    _onexc(func, path, None)


def delete(target: Path) -> None:
    """Delete a file, symlink or directory tree; read-only files are retried."""
    if target.is_symlink() or target.is_file():
        target.unlink()
        return
    if sys.version_info >= (3, 12):
        shutil.rmtree(target, onexc=_onexc)
    else:  # pragma: no cover - kept for older interpreters
        shutil.rmtree(target, onerror=_onerror)


def refusal_reason(
    target: Path, out: Path, worktrees: list[Path], force: bool
) -> str | None:
    """Why *target* must not be deleted, or None when it is safe."""
    if target.is_symlink():
        return "symlink"
    try:
        resolved = target.resolve()
    except OSError:
        return "path cannot be resolved"
    if resolved == out:
        return "refuses to delete out/ itself"
    if not is_within(resolved, out):
        return "resolves outside out/"
    if resolved.parent == out:
        if resolved.name in ALLOWED_DIRS:
            return "whitelisted directory"
        if resolved.name in ALLOWED_ROOT_FILES:
            return "rule file"
    for worktree in worktrees:
        if is_within(worktree, resolved):
            return (
                f"holds the registered git worktree {worktree}; "
                "run `git worktree remove` first"
            )
    if (resolved / ".git").exists() and not force:
        try:
            proc = subprocess.run(
                ["git", "-C", str(resolved), "status", "--porcelain"],
                capture_output=True, text=True,
            )
        except OSError:
            return None
        if proc.returncode == 0 and proc.stdout.strip():
            return "git repository with uncommitted changes; commit or back it up, then use --force"
    return None


def collect(args: argparse.Namespace, out: Path) -> list[Path]:
    """Build the target list from the requested scopes, in a stable order."""
    targets: list[Path] = []

    def add(path: Path) -> None:
        if path.exists() and path not in targets:
            targets.append(path)

    if args.purge_unknown:
        for entry in sorted(out.iterdir(), key=lambda path: path.name):
            if entry.is_dir() and entry.name in ALLOWED_DIRS:
                continue
            if entry.is_file() and entry.name in ALLOWED_ROOT_FILES:
                continue
            add(entry)

    if args.loose:
        for entry in sorted(out.iterdir(), key=lambda path: path.name):
            if entry.is_file() and entry.name not in ALLOWED_ROOT_FILES:
                add(entry)

    scratch = out / "scratch"
    if args.task:
        for name in args.task:
            candidate = scratch / name
            if candidate.exists():
                add(candidate)
            else:
                print(f"note: no such scratch task: {display(candidate, out.parent)}")

    if args.all_scratch and scratch.is_dir():
        for entry in sorted(scratch.iterdir(), key=lambda path: path.name):
            add(entry)

    if args.stale is not None and scratch.is_dir():
        cutoff = time.time() - parse_age(args.stale)
        for entry in sorted(scratch.iterdir(), key=lambda path: path.name):
            try:
                idle = entry.stat().st_mtime < cutoff
            except OSError:
                continue
            if idle:
                add(entry)

    return targets


def overview(out: Path) -> None:
    """Print what is stored where, so the operator can pick a scope."""
    entries = sorted(out.iterdir(), key=lambda path: path.name)
    unknown = [
        entry for entry in entries
        if not (entry.is_dir() and entry.name in ALLOWED_DIRS)
        and not (entry.is_file() and entry.name in ALLOWED_ROOT_FILES)
    ]
    scratch = out / "scratch"
    tasks = sorted(scratch.iterdir(), key=lambda path: path.name) if scratch.is_dir() else []
    loose = [entry for entry in entries if entry.is_file() and entry.name not in ALLOWED_ROOT_FILES]
    total = sum(tree_bytes(entry) for entry in entries)

    print(f"out/: {len(entries)} top-level entries, {human_bytes(total)}")
    print(f"  scratch: {len(tasks)} task(s)")
    for task in tasks:
        try:
            idle = (time.time() - task.stat().st_mtime) / 86400.0
        except OSError:
            idle = 0.0
        print(f"    {human_bytes(tree_bytes(task)):>10}  {task.name}  (idle {idle:.0f} d)")
    if unknown:
        print(f"  not whitelisted: {len(unknown)}")
        for entry in unknown[:10]:
            print(f"    {human_bytes(tree_bytes(entry)):>10}  {entry.name}")
        if len(unknown) > 10:
            print(f"    ... and {len(unknown) - 10} more")
    if loose:
        print(f"  loose files at the root: {len(loose)}")

    print()
    print("Scopes: --task NAME | --stale 7d | --all-scratch | --loose | --purge-unknown")
    print("Nothing is deleted without --apply.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=".", help="repository root (default: .)")
    parser.add_argument("--task", action="append", metavar="NAME",
                        help="delete out/scratch/NAME (repeatable)")
    parser.add_argument("--stale", metavar="AGE",
                        help="delete out/scratch/* idle longer than AGE (7, 7d, 12h)")
    parser.add_argument("--all-scratch", action="store_true",
                        help="delete every out/scratch/<task>/ directory")
    parser.add_argument("--loose", action="store_true",
                        help="delete files at the out/ root except the rule files")
    parser.add_argument("--purge-unknown", action="store_true",
                        help="delete top-level entries that are not whitelisted")
    parser.add_argument("--apply", action="store_true", help="actually delete; default is a dry run")
    parser.add_argument("--force", action="store_true",
                        help="allow deleting a git clone with uncommitted changes")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    out = root / "out"
    if not out.is_dir():
        print("nothing to clean: out/ does not exist")
        return 0

    has_scope = bool(
        args.task or args.stale is not None or args.all_scratch
        or args.loose or args.purge_unknown
    )
    if not has_scope:
        overview(out)
        return 0

    targets = collect(args, out)
    if not targets:
        print("nothing to delete for the requested scope")
        return 0

    worktrees = registered_worktrees(root)
    plan: list[tuple[Path, int]] = []
    refused: list[tuple[Path, str]] = []
    for target in targets:
        reason = refusal_reason(target, out, worktrees, args.force)
        if reason is None:
            plan.append((target, tree_bytes(target)))
        else:
            refused.append((target, reason))

    total = sum(size for _path, size in plan)
    for target, size in plan:
        print(f"  {human_bytes(size):>10}  {display(target, root)}")
    print(f"total: {human_bytes(total)} in {len(plan)} path(s)")
    for target, reason in refused:
        print(f"refused: {display(target, root)}: {reason}")

    if not args.apply:
        print("dry run: pass --apply to delete")
        return 0

    deleted = 0
    freed = 0
    failures: list[tuple[Path, str]] = []
    started = time.time()
    for target, size in plan:
        try:
            delete(target)
        except OSError as error:
            failures.append((target, str(error)))
            continue
        deleted += 1
        freed += size
        print(f"deleted: {display(target, root)} ({human_bytes(size)})")
    elapsed = time.time() - started
    print(
        f"freed {human_bytes(freed)} in {elapsed:.1f}s; "
        f"{deleted} deleted, {len(failures)} failed, {len(refused)} refused"
    )
    for target, message in failures:
        print(f"failed: {display(target, root)}: {message}")
    return 1 if failures or refused else 0


if __name__ == "__main__":
    sys.exit(main())
