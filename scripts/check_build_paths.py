#!/usr/bin/env python3
"""Report repo-local file paths referenced by CMake files that do not exist.

Usage:  python scripts/check_build_paths.py [--root .]

A rename or move that forgets one CMake reference shows up here immediately,
without needing a configured build tree.  Tokens containing CMake variable
expansions are skipped because their value is only known at configure time.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

EXT = (
    "cpp|cc|cxx|c|hpp|h|hxx|inl|inc|mm|rc|in|hlsl|hlsli|fx|fxh|json|py|txt|md|"
    "def|ts|qrc|png|ico|bmp|jpg|svg|x|pmm|rtscene|cmake|glsl|vert|frag|comp"
)
TOKEN = re.compile(
    r"(?<![\w$/@{})>+\-.])[\w][\w./+\\-]*\.(" + EXT + r")(?![\w])", re.IGNORECASE
)

SKIP_DIRS = {"out", ".git", "third_party", "node_modules", "__pycache__", "tests"}

# References that are deliberately not repo source paths: shader logical names
# resolved by a cmake helper, external SDK headers, and prose inside messages.
KNOWN = {
    ("cmake/RaySpirvShaders.cmake", "ray_pt_passes.hpp"),  # generated into build tree
    ("cmake/Win32LegacyTests.cmake", "Color/outline.fx"),
    ("cmake/Win32LegacyTests.cmake", "ray.fx"),
    ("cmake/VulkanShaders.cmake", "vulkan/vulkan.h"),
}


def cmake_files(root: Path) -> list[Path]:
    found = []
    for path in root.rglob("*"):
        if path.is_dir() or path.suffix.lower() not in {".cmake", ""}:
            continue
        if path.name != "CMakeLists.txt" and path.suffix.lower() != ".cmake":
            continue
        if any(part in SKIP_DIRS for part in path.relative_to(root).parts):
            continue
        found.append(path)
    return sorted(found)


def resolves(raw: str, cmake_path: Path, root: Path) -> bool:
    probe = Path(raw)
    if probe.is_absolute():
        return probe.is_file()
    for base in (cmake_path.parent, root):
        if (base / probe).is_file():
            return True
    # Shader helpers take a bare file name and resolve it against the shader dir.
    if probe.suffix.lower() in {".hlsl", ".hlsli", ".glsl"}:
        return (root / "src/render/shaders" / probe).is_file()
    return False


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".", help="repository root")
    args = parser.parse_args()
    root = Path(args.root).resolve()

    files = cmake_files(root)
    missing: dict[str, list[str]] = {}
    checked = 0
    for cmake_path in files:
        try:
            text = cmake_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        rel_cmake = cmake_path.relative_to(root).as_posix()
        for match in TOKEN.finditer(text):
            token = match.group(0)
            if "$" in token or "@" in token or token.startswith(("-", "_")):
                continue
            checked += 1
            raw = token.replace("\\", "/")
            if (rel_cmake, raw) in KNOWN:
                continue
            if not resolves(raw, cmake_path, root):
                missing.setdefault(rel_cmake, []).append(raw)

    print(f"scanned {len(files)} cmake files, {checked} literal paths")
    if not missing:
        print("OK: every literal path resolves")
        return 0
    total = 0
    for rel_cmake, paths in sorted(missing.items()):
        uniq = sorted(set(paths))
        total += len(uniq)
        print(f"\n{rel_cmake}: {len(uniq)} missing")
        for item in uniq:
            print(f"  - {item}")
    print(f"\nFAIL: {total} missing path references")
    return 1


if __name__ == "__main__":
    sys.exit(main())
