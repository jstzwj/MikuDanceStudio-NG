"""Format the project's C/C++ sources, or check their clang-format style."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]
SOURCE_DIRS = (ROOT / "code/include" / "mikudancestudio", ROOT / "code/src", ROOT / "code/tests")
SOURCE_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc", ".mm"}


def find_formatter(explicit):
    explicit = explicit or os.environ.get("CLANG_FORMAT")
    if explicit:
        command = shutil.which(explicit)
        if command:
            return Path(command)
        raise FileNotFoundError(f"clang-format executable not found: {explicit}")

    command = shutil.which("clang-format")
    if command:
        return Path(command)
    # Match the VS Code C/C++ extension's default formatter when installed.
    executable = "clang-format.exe" if os.name == "nt" else "clang-format"
    for editor in (".vscode", ".vscode-insiders"):
        extensions = Path.home() / editor / "extensions"
        candidates = sorted(
            extensions.glob(f"ms-vscode.cpptools-*/LLVM/bin/{executable}"),
            key=lambda path: path.stat().st_mtime,
            reverse=True,
        )
        if candidates:
            return candidates[0]

    if os.name == "nt":
        # Visual Studio's optional C++ Clang tools component provides this too.
        for variable in ("ProgramFiles", "ProgramFiles(x86)"):
            program_files = os.environ.get(variable)
            if not program_files:
                continue
            installations = Path(program_files) / "Microsoft Visual Studio"
            candidates = sorted(installations.glob("*/*/VC/Tools/Llvm/bin/clang-format.exe"))
            if candidates:
                return candidates[-1]

    raise FileNotFoundError(
        "Install code/requirements/format.txt (clang-format 21.1.8), "
        "or pass --clang-format PATH."
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Check without modifying files")
    parser.add_argument("--clang-format", metavar="PATH", help="Use a specific clang-format executable")
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--changed", metavar="REV", help="Format only changes since a Git revision, including new files")
    scope.add_argument("--staged", action="store_true", help="Check the source contents staged for commit")
    parser.add_argument("paths", nargs="*", help="Optional source files or directories")
    args = parser.parse_args()
    candidates = set()
    if args.staged:
        if not args.check:
            parser.error("--staged requires --check")
        # Only files whose *content* changed are formatted here. A pure rename
        # (0 added, 0 deleted) keeps its existing bytes, so re-checking it would
        # turn a move-only commit into a mass reformat of untouched code.
        candidates.update(ROOT / name for name in staged_content_changes())
    elif args.changed:
        candidates.update(ROOT / name for name in content_changes_since(args.changed))
        untracked = subprocess.check_output(
            ["git", "ls-files", "--others", "--exclude-standard", "-z"], cwd=ROOT
        )
        candidates.update(ROOT / name for name in untracked.decode("utf-8").split("\0") if name)
    else:
        for entry in args.paths or SOURCE_DIRS:
            path = (ROOT / entry).resolve()
            candidates.update(path.rglob("*") if path.is_dir() else [path])
    requested = [(ROOT / path).resolve() for path in args.paths]
    files = sorted(str(path.relative_to(ROOT)) for path in candidates
                   if (args.staged or path.is_file()) and path.suffix.lower() in SOURCE_EXTENSIONS
                   and any(path.is_relative_to(directory) for directory in SOURCE_DIRS)
                   and (not requested or any(path == item or path.is_relative_to(item)
                                             for item in requested)))
    if not files:
        return 0
    try:
        formatter = find_formatter(args.clang_format)
    except FileNotFoundError as error:
        parser.error(str(error))
    subprocess.run([str(formatter), "--version"], check=True)
    options = ["--style=file", "--fallback-style=none"]
    options += ["--dry-run", "--Werror"] if args.check else ["-i"]
    result = 0
    if args.staged:
        # Read the index so partial staging and Windows checkout line endings are preserved.
        for filename in files:
            blob = subprocess.check_output(["git", "cat-file", "blob", ":" + Path(filename).as_posix()], cwd=ROOT)
            completed = subprocess.run(
                [str(formatter), *options, "--assume-filename", filename], input=blob, cwd=ROOT
            )
            if completed.returncode:
                result = completed.returncode
    else:
        # Keep each invocation below Windows' command-line length limit.
        for start in range(0, len(files), 40):
            completed = subprocess.run(
                [str(formatter), *options, *files[start:start + 40]], cwd=ROOT
            )
            if completed.returncode:
                result = completed.returncode
    if result == 0:
        action = "Checked" if args.check else "Formatted"
        print(f"{action} {len(files)} C/C++ source files.")
    return result


def staged_content_changes() -> list[str]:
    """Staged paths that actually changed content (renames with no edit excluded)."""
    return _content_changes(["--cached"])


def content_changes_since(revision: str) -> list[str]:
    """Paths changed since ``revision`` whose content actually differs."""
    return _content_changes([revision])


def _content_changes(extra: list[str]) -> list[str]:
    """Paths whose content changed; pure renames and mode changes are excluded."""
    raw = subprocess.check_output(
        ["git", "diff", *extra, "--numstat", "-z", "-M", "--diff-filter=ACMRT", "--"], cwd=ROOT
    ).decode("utf-8")
    parts = raw.split("\0")
    changed: list[str] = []
    index = 0
    while index < len(parts):
        entry = parts[index]
        if not entry:
            index += 1
            continue
        added, deleted, path = entry.split("\t", 2)
        if path == "":
            # Rename/copy entry: the old and new paths follow in their own fields.
            name = parts[index + 2]
            index += 3
        else:
            name = path
            index += 1
        if added == "-" or deleted == "-":
            changed.append(name)
            continue
        if int(added) or int(deleted):
            changed.append(name)
    return changed


if __name__ == "__main__":
    sys.exit(main())
