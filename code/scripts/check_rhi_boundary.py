#!/usr/bin/env python3
"""Reject native D3D11/D3D12/DXGI includes outside the RHI implementation.

RHI is the single backend boundary: application, editor, tool, RenderGraph and
scene-pass code must reach the GPU through ``rhi::Device``. Native graphics
headers are allowed only inside the backend implementation files under
``code/src/render/rhi/rhi_*``.

``BASELINE`` records the violations that predate
``docs/architecture/RHI_COMPUTE_BACKFILL_PLAN.md``. ``--check`` fails only for files outside
the baseline; ``--strict`` fails for the baseline too, so the plan's S3 stage can
turn it on once ``rt_gpu.cpp`` stops including ``d3d11.h``/``d3d12.h``. Never add
entries to ``BASELINE``.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCAN_ROOTS = ("code/src", "code/include", "code/tools")
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".mm", ".inl"}
NATIVE_HEADERS = {
    "d3d11.h",
    "d3d11_1.h",
    "d3d11_2.h",
    "d3d11_3.h",
    "d3d11_4.h",
    "d3d12.h",
    "d3d12sdklayers.h",
    "dxgi.h",
    "dxgi1_2.h",
    "dxgi1_3.h",
    "dxgi1_4.h",
    "dxgi1_5.h",
    "dxgi1_6.h",
}
# d3dcompiler.h / d3d11shader.h / dxgiformat.h are compile-time helpers (shader
# compilation, reflection, format enums), not device APIs; the MME effect
# translator and the RHI shader headers use them without touching a device.
# Backend implementations own the native calls; nothing else may include them.
ALLOWED_PREFIXES = ("code/src/render/rhi/rhi_",)
# Pre-existing violations. Empty since the S3 stage moved the scheme-2 worker
# onto rhi::Device; never add entries here.
BASELINE = set()

INCLUDE = re.compile(r'^\s*#\s*include\s*[<"](?P<header>[^>"]+)[>"]')


def relative(path: pathlib.Path) -> str:
    return path.relative_to(ROOT).as_posix()


def iter_sources():
    for root in SCAN_ROOTS:
        directory = ROOT / root
        if not directory.is_dir():
            continue
        for path in sorted(directory.rglob("*")):
            if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES:
                yield path


def native_includes(path: pathlib.Path):
    """Yield (line, header) for every forbidden include in one file."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError as error:  # pragma: no cover - unreadable file is reported
        print(f"{relative(path)}: cannot read: {error}", file=sys.stderr)
        return
    for number, line in enumerate(text.splitlines(), 1):
        match = INCLUDE.match(line)
        if match and match.group("header") in NATIVE_HEADERS:
            yield number, match.group("header")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check", action="store_true", help="exit nonzero on unbaselined violations"
    )
    parser.add_argument(
        "--strict", action="store_true", help="also fail on baselined violations"
    )
    arguments = parser.parse_args(argv)
    strict = arguments.strict or not arguments.check

    violations = 0
    baseline = 0
    for path in iter_sources():
        name = relative(path)
        if any(name.startswith(prefix) for prefix in ALLOWED_PREFIXES):
            continue
        found = list(native_includes(path))
        if not found:
            continue
        if name in BASELINE:
            baseline += 1
            if strict:
                violations += 1
            for line, header in found:
                print(f"{name}:{line}: #include <{header}> (baseline, S3 removes it)")
            continue
        violations += 1
        for line, header in found:
            print(f"{name}:{line}: #include <{header}>")
        print(f"{name}: native D3D include outside the RHI boundary")

    if violations:
        print(
            f"check_rhi_boundary: {violations} file(s) outside the RHI boundary",
            file=sys.stderr,
        )
        return 1
    if baseline:
        print(
            f"check_rhi_boundary: {baseline} baseline violation(s) stay until S3",
            file=sys.stderr,
        )
    print("check_rhi_boundary: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
