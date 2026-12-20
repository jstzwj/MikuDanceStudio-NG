#!/usr/bin/env python3
"""Validate the repository map and the per-directory agent notes.

Checks:
1. every directory listed in the AGENTS.md map exists;
2. every repo path mentioned in AGENTS.md resolves (glob tokens skipped);
3. every directory listed in L2_DIRS has an AGENTS.md with the required
   sections, so a directory note cannot rot into a stub;
4. docs/README.md is in sync with its generator.

Usage:  python code/scripts/check_dir_docs.py [--root .]
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

L2_DIRS = [
    "code/src/render/rhi",
    "code/src/render/graphics",
    "code/src/render/scene_passes",
    "code/src/io",
    "code/tests",
    "code/tools",
    "code/cmake",
    "docs/wiki",
]
REQUIRED_SECTIONS = ["## 边界", "## 改完必须验证"]
MAP_ROW = re.compile(r"^\| `([^`|]+)`")
INLINE_CODE = re.compile(r"`([^`\n]+)`")
PATHLIKE = re.compile(r"^[A-Za-z0-9_./{}-]+$")


def map_dirs(agents: Path) -> list[str]:
    """Every backticked directory listed in the AGENTS.md map table."""
    dirs: list[str] = []
    inside = False
    for line in agents.read_text(encoding="utf-8").splitlines():
        if line.startswith("## 目录地图"):
            inside = True
            continue
        if inside and line.startswith("## "):
            break
        if inside and line.startswith("|"):
            # A row may cover several directories: `a/` `b/` `c/`.
            cells = line.split("|")[1:2]
            for cell in cells:
                for token in INLINE_CODE.findall(cell):
                    token = token.strip()
                    if token.endswith("/") or "/" in token:
                        dirs.append(token)
    return dirs


def expand(token: str) -> list[str]:
    """Expand a `code/src/render/{mme,rt}` style token into concrete paths."""
    match = re.search(r"\{([^}]+)\}", token)
    if not match:
        return [token]
    out = []
    for option in match.group(1).split(","):
        out.extend(expand(token[: match.start()] + option + token[match.end():]))
    return out


def repo_paths(agents: Path) -> list[tuple[int, str]]:
    found: list[tuple[int, str]] = []
    for number, line in enumerate(agents.read_text(encoding="utf-8").splitlines(), 1):
        for match in INLINE_CODE.finditer(line):
            token = match.group(1).strip()
            if not token or "*" in token or "@" in token or " " in token:
                continue
            if "/" not in token:
                continue
            if not PATHLIKE.match(token):
                continue
            if token.startswith(("http", "C:", "D:")):
                continue
            # A bare component such as `mikudancestudio/` names a prefix, not a path.
            if "/" not in token.rstrip("/"):
                continue
            # Build output and local artefacts are legitimately absent in a clean clone.
            if token.startswith(("out/", "design/")):
                continue
            found.append((number, token))
    return found


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".")
    args = parser.parse_args()
    root = Path(args.root).resolve()
    problems: list[str] = []

    agents = root / "AGENTS.md"
    if not agents.is_file():
        print("FAIL: AGENTS.md missing")
        return 1

    for entry in map_dirs(agents):
        for token in expand(entry):
            if not (root / token).exists():
                problems.append(f"AGENTS.md map: directory not found: {token}")

    for number, token in repo_paths(agents):
        target = token.rstrip("/")
        if "%" in target:
            continue
        if not (root / target).exists():
            problems.append(f"AGENTS.md:{number}: path does not exist: {token}")

    for rel in L2_DIRS:
        path = root / rel / "AGENTS.md"
        if not path.is_file():
            problems.append(f"L2 note missing: {rel}/AGENTS.md")
            continue
        text = path.read_text(encoding="utf-8")
        for section in REQUIRED_SECTIONS:
            if section not in text:
                problems.append(f"{rel}/AGENTS.md: missing section {section}")
        if len(text.splitlines()) > 40:
            problems.append(f"{rel}/AGENTS.md: longer than 40 lines, keep it focused")

    index = subprocess.run(
        [sys.executable, str(root / "code/scripts" / "gen_docs_index.py"), "--check"],
        cwd=root, capture_output=True, text=True,
    )
    if index.returncode != 0:
        detail = (index.stdout + index.stderr).strip().replace("\n", " ")[:400]
        problems.append(f"docs index check failed: {detail}")

    tree = subprocess.run(
        [sys.executable, str(root / "code/scripts" / "gen_directory_tree.py"), "--check"],
        cwd=root, capture_output=True, text=True,
    )
    if tree.returncode != 0:
        detail = (tree.stdout + tree.stderr).strip().replace("\n", " ")[:400]
        problems.append(f"directory tree check failed: {detail}")

    if problems:
        print(f"{len(problems)} problem(s):")
        for item in problems:
            print("  " + item)
        return 1
    print("OK: directory map, L2 notes and docs index are consistent")
    return 0


if __name__ == "__main__":
    sys.exit(main())
