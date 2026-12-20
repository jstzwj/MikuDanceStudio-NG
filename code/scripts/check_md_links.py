#!/usr/bin/env python3
"""Check that every relative link in tracked markdown resolves to a real file.

Usage:  python code/scripts/check_md_links.py [--root .] [--quiet]

External URLs, pure anchors and links inside ``docs/wiki/github-wiki/`` (GitHub wiki
page names have no extension) are skipped.  Links that are known to point at
files which were never part of the repository are listed in
``code/scripts/md_link_allowlist.txt`` as ``path/to/file.md|target`` lines.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import unquote

LINK = re.compile(r"!?\[[^\]]*\]\((<[^>]+>|[^)\s]+)(?:\s+\"[^\"]*\")?\)")
REFDEF = re.compile(r"^\s*\[[^\]]+\]:\s*(<[^>]+>|\S+)", re.MULTILINE)
SKIP_SCHEME = ("http://", "https://", "mailto:", "#", "data:", "ftp:", "//", "file:")
WIKI_PAGE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


def tracked_markdown(root: Path) -> list[str]:
    out = subprocess.run(
        ["git", "ls-files", "-z", "*.md"], cwd=root, capture_output=True, check=True
    ).stdout
    return [p.decode("utf-8") for p in out.split(b"\0") if p]


def load_allowlist(root: Path) -> set[tuple[str, str]]:
    path = root / "code/scripts" / "md_link_allowlist.txt"
    allowed: set[tuple[str, str]] = set()
    if not path.is_file():
        return allowed
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        source, _, target = line.partition("|")
        if target:
            allowed.add((source.strip(), target.strip()))
    return allowed


def targets(text: str) -> list[tuple[str, int]]:
    found: list[tuple[str, int]] = []
    for match in LINK.finditer(text):
        line = text.count("\n", 0, match.start()) + 1
        found.append((match.group(1).strip("<>"), line))
    for match in REFDEF.finditer(text):
        line = text.count("\n", 0, match.start(1)) + 1
        found.append((match.group(1).strip("<>"), line))
    return found


def is_allowed(rel_path: str, target: str, allowlist: set[tuple[str, str]]) -> bool:
    if (rel_path, target) in allowlist:
        return True
    # GitHub wiki pages are referenced by page name, not by file name.
    if rel_path.startswith("docs/wiki/github-wiki/") and WIKI_PAGE.match(target):
        return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    root = Path(args.root).resolve()
    allowlist = load_allowlist(root)

    broken: list[str] = []
    total = 0
    for rel_path in tracked_markdown(root):
        path = root / rel_path
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        for raw, line in targets(text):
            if not raw or raw.startswith(SKIP_SCHEME):
                continue
            target = unquote(raw.split("#", 1)[0])
            if not target:
                continue
            total += 1
            if (path.parent / target).exists():
                continue
            if is_allowed(rel_path, raw, allowlist):
                continue
            broken.append(f"{rel_path}:{line}: {raw}")

    if not args.quiet:
        print(f"checked {total} relative links in {len(tracked_markdown(root))} markdown files")
    if broken:
        print(f"\n{len(broken)} broken link(s):")
        for item in broken:
            print("  " + item)
        return 1
    if not args.quiet:
        print("OK: every relative link resolves")
    return 0


if __name__ == "__main__":
    sys.exit(main())
