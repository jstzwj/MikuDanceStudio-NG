#!/usr/bin/env python3
"""Report repo-local file paths referenced by CMake files that do not exist.

Usage:  python code/scripts/check_build_paths.py [--root .]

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

# Paths built from these prefixes still name files relative to the repo root
# (or to the including cmake file), so they are checked like literal paths.
ROOT_VARS = {
    "MDS_SOURCE",
    "CMAKE_SOURCE_DIR",
    "CMAKE_CURRENT_SOURCE_DIR",
    "PROJECT_SOURCE_DIR",
    "root",
}
LIST_DIR_VARS = {"CMAKE_CURRENT_LIST_DIR", "CMAKE_CURRENT_FUNCTION_LIST_DIR"}
PREFIXED = re.compile(
    r"\$\{(MDS_SOURCE|CMAKE_SOURCE_DIR|CMAKE_CURRENT_SOURCE_DIR|PROJECT_SOURCE_DIR|root"
    r"|CMAKE_CURRENT_LIST_DIR|CMAKE_CURRENT_FUNCTION_LIST_DIR)\}/([\w./+-]+\.(?:"
    + EXT
    + r"))(?![\w])",
    re.IGNORECASE,
)

# References that are deliberately not repo source paths: shader logical names
# resolved by a cmake helper, external SDK headers, and prose inside messages.
KNOWN = {
    ("code/cmake/RaySpirvShaders.cmake", "ray_pt_passes.hpp"),  # generated into build tree
    ("code/cmake/Win32LegacyTests.cmake", "Color/outline.fx"),
    ("code/cmake/Win32LegacyTests.cmake", "ray.fx"),
    ("code/cmake/VulkanShaders.cmake", "vulkan/vulkan.h"),
    ("code/cmake/portable-baseline/CMakeLists.txt", "vulkan/vulkan.h"),
    # Root CMakeLists: names that appear in comments, in an external SDK header
    # list, or that configure_file writes into the build tree.
    ("CMakeLists.txt", "RaySpirvShaders.cmake"),
    ("CMakeLists.txt", "HashGridCommon.h"),
    ("CMakeLists.txt", "HashGridTypes.h"),
    ("CMakeLists.txt", "SharcCommon.h"),
    ("CMakeLists.txt", "SharcTypes.h"),
    ("CMakeLists.txt", "d3dx_api.hpp"),
    ("CMakeLists.txt", "mmhack_state.h"),
    ("CMakeLists.txt", "generated/mikudancestudio/version.hpp"),
    ("CMakeLists.txt", "generated/rhi_generic_shaders.hpp"),
    ("CMakeLists.txt", "generated/rhi_model_shaders.hpp"),
    ("CMakeLists.txt", "generated/version.rc"),
}


def cmake_files(root: Path) -> list[Path]:
    found = []
    for path in root.rglob("*"):
        if path.is_dir():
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
        return (root / "code/src/render/shaders" / probe).is_file()
    return False


def strip_comments(text: str) -> str:
    """Drop CMake comments so prose mentioning a file is not a path reference.

    Quoted strings are kept (paths are normally written in quotes). Both line
    comments and bracket comments ``#[[...]]`` / ``#[=[...]=]`` are skipped.
    """
    out = []
    i = 0
    length = len(text)
    in_string = False
    while i < length:
        ch = text[i]
        if in_string:
            out.append(ch)
            if ch == "\\" and i + 1 < length:
                out.append(text[i + 1])
                i += 2
                continue
            if ch == '"':
                in_string = False
            i += 1
            continue
        if ch == '"':
            in_string = True
            out.append(ch)
            i += 1
            continue
        if ch == "#":
            bracket = re.match(r"#\[(=*)\[", text[i:])
            if bracket:
                closing = "]" + bracket.group(1) + "]"
                end = text.find(closing, i + len(bracket.group(0)))
                i = length if end < 0 else end + len(closing)
                out.append(" ")
                continue
            newline = text.find("\n", i)
            i = length if newline < 0 else newline
            continue
        out.append(ch)
        i += 1
    return "".join(out)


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
            text = strip_comments(cmake_path.read_text(encoding="utf-8", errors="replace"))
        except OSError:
            continue
        rel_cmake = cmake_path.relative_to(root).as_posix()
        # 1) Paths spelled as `${MDS_SOURCE}/...`: the variable only changes the base.
        for match in PREFIXED.finditer(text):
            var, tail = match.group(1), match.group(2).replace("\\", "/")
            checked += 1
            # The build inputs live under code/. ``root`` (defined in cmake
            # functions) and ``MDS_SOURCE`` (entry projects) both point at that
            # container; the other variables point at the repo root or at the
            # directory owning the cmake file.
            if var in {"root", "MDS_SOURCE"}:
                bases = [root / "code", cmake_path.parent.parent]
            else:
                bases = [root, cmake_path.parent]
            if not any((base / tail).is_file() for base in bases):
                missing.setdefault(rel_cmake, []).append(f"${{{var}}}/{tail}")
            text = text.replace(match.group(0), " " * len(match.group(0)))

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
