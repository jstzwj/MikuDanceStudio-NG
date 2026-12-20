#!/usr/bin/env python3
"""Check that relative ``#include "../..."`` paths resolve from their own file.

Bare includes are resolved through the include directories at build time, so they
are not checked here; a ``./`` or ``../`` include is a promise about the file's
location, and moving the file silently breaks it. Sixty of them broke exactly
that way when the tests were regrouped, and the failure only showed up in the
build, so this check exists to keep it from happening again.

Usage:  python code/scripts/check_relative_includes.py [--root .]
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"')
SUFFIXES = {".cpp", ".cc", ".cxx", ".c", ".hpp", ".h", ".hxx", ".inl", ".inc", ".mm"}
# Vendored trees keep upstream's optional-SPU includes, which reference files
# that are not part of the vendored subset.
SKIP_PREFIXES = ("out/", "code/third_party/", "code/recipes/bullet275/bullet-src/")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".")
    args = parser.parse_args()
    root = Path(args.root).resolve()

    files = subprocess.run(
        ["git", "ls-files", "-z"], cwd=root, capture_output=True, check=True
    ).stdout.split(b"\0")
    problems: list[str] = []
    checked = 0
    for raw in files:
        if not raw:
            continue
        rel = raw.decode("utf-8")
        if rel.startswith(SKIP_PREFIXES) or Path(rel).suffix.lower() not in SUFFIXES:
            continue
        path = root / rel
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            match = INCLUDE.match(line)
            if not match:
                continue
            target = match.group(1)
            if not target.startswith(("./", "../")) or "$" in target or "{" in target:
                continue
            checked += 1
            if not (path.parent / target).resolve().exists():
                problems.append(f"{rel}:{number}: {target}")

    print(f"checked {checked} relative includes in {len(files)} tracked files")
    if problems:
        print(f"\n{len(problems)} relative include(s) do not resolve:")
        for item in problems:
            print("  " + item)
        return 1
    print("OK: every relative include resolves")
    return 0


if __name__ == "__main__":
    sys.exit(main())
