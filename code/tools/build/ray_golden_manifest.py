#!/usr/bin/env python3
"""Golden manifest schema and validation for the Ray pass A/B tests.

A manifest pins one A/B baseline: which scene, model and Ray checkout were
rendered, through which backend and render path, with which camera and
tolerance. Two baselines are supported:

  ng-dx9        the NG DX9 path of this repository. Always comparable and the
                current primary baseline.
  original-mmd  the original Windows MikuMikuDance render, produced on Windows
                or under Wine. Interface only for now: tests must skip unless a
                capture is present and its render path is trusted for every
                captured target.

Trust rules come from measurement, not preference:

  * D24S8 sampled in a shader reads 0.0 under wined3d and 1.0 under DXVK, so
    any capture that samples depth cannot use a Wine render path as golden.
    R32F readbacks are bit-identical across both and stay usable.
  * RGBA16F has not been validated under Wine yet, so a Wine baseline may not
    claim it as trusted.
  * R32F readbacks are bit-identical between wined3d and DXVK and are the
    trusted Wine channel. A Wine baseline built from R32F captures (for example
    the PSSM1..4 shadow targets, declared Format="R32F") is usable.
  * wined3d misreports the adapter (NVIDIA GTX 470), so the vendor it reports
    is recorded as reported-only and never used to identify the device.
"""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'code/scripts'))
try:  # Reuse the port's own identity fields: path + sha256 + git commit/status.
    from compare_native_scene import identity as _port_identity
except Exception:  # pragma: no cover - the script is always present in-tree
    _port_identity = None

SCHEMA_VERSION = 1
BASELINES = ('original-mmd', 'ng-dx9')
BACKENDS = ('vulkan', 'd3d11', 'd3d12', 'metal', 'dx9')
RENDER_PATHS = ('native-d3d9', 'wined3d', 'dxvk')
CAPTURE_FORMATS = ('rgba8', 'rgba16f', 'rg8unorm', 'r16float', 'r32float')
WINE_PATHS = ('wined3d', 'dxvk')
SHA256 = re.compile(r'^[0-9a-f]{64}$')


def identity(path):
    """Path + sha256 + git commit/status of a local input; None when absent."""
    path = Path(path)
    if not path.exists():
        return None
    if _port_identity is not None:
        return _port_identity(path)
    import hashlib
    return {'path': str(path.resolve()),
            'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}


def _is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def _identity_checks(name, entry, root, mismatches, warnings):
    if not isinstance(entry, dict):
        mismatches.append(f'identities.{name}: must be an object with path and sha256')
        return
    digest = entry.get('sha256')
    if not isinstance(digest, str) or not SHA256.match(digest):
        mismatches.append(f'identities.{name}.sha256: must be 64 lowercase hex characters')
    path = entry.get('path')
    if not isinstance(path, str) or not path:
        mismatches.append(f'identities.{name}.path: must be a non-empty string')
        return
    resolved = Path(path)
    if not resolved.is_absolute():
        resolved = Path(root) / resolved
    if not resolved.exists():
        warnings.append(f'identities.{name}.path: not present locally ({resolved}); '
                        'sha256 cannot be re-verified')
        return
    actual = identity(resolved)
    if actual and digest and actual.get('sha256') != digest:
        mismatches.append(f'identities.{name}.sha256: manifest {digest} but '
                          f'{resolved} hashes to {actual["sha256"]}')
    if entry.get('git_commit') and actual:
        recorded = actual.get('git_commit')
        if recorded and recorded != entry['git_commit']:
            mismatches.append(f'identities.{name}.git_commit: manifest '
                              f'{entry["git_commit"]} but checkout is {recorded}')


def validate(manifest, root=ROOT):
    """Return (mismatches, warnings). Mismatches are hard schema/identity errors."""
    mismatches, warnings = [], []
    if not isinstance(manifest, dict):
        return ['manifest: must be a JSON object'], warnings
    if manifest.get('version') != SCHEMA_VERSION:
        mismatches.append(f'version: expected {SCHEMA_VERSION}, got {manifest.get("version")!r}')
    baseline = manifest.get('baseline')
    if baseline not in BASELINES:
        mismatches.append(f'baseline: expected one of {BASELINES}, got {baseline!r}')

    extent = manifest.get('extent')
    if (not isinstance(extent, list) or len(extent) != 2
            or not all(isinstance(v, int) and v > 0 for v in extent)):
        mismatches.append(f'extent: expected [width, height] positive integers, got {extent!r}')

    backend = manifest.get('backend')
    if backend not in BACKENDS:
        mismatches.append(f'backend: expected one of {BACKENDS}, got {backend!r}')

    render_path = manifest.get('render_path')
    if not isinstance(render_path, dict):
        mismatches.append('render_path: must be an object with implementation/driver/vendor')
    else:
        implementation = render_path.get('implementation')
        if implementation not in RENDER_PATHS:
            mismatches.append(f'render_path.implementation: expected one of {RENDER_PATHS}, '
                              f'got {implementation!r}')
        for field in ('driver', 'vendor'):
            if not isinstance(render_path.get(field), str) or not render_path.get(field):
                mismatches.append(f'render_path.{field}: must be a non-empty string')
        if implementation in WINE_PATHS and render_path.get('vendor_reported_only') is not True:
            mismatches.append('render_path.vendor_reported_only: must be true for '
                              f'{implementation}; wined3d reports a placeholder adapter '
                              '(NVIDIA GTX 470) that does not identify the device')

    camera = manifest.get('camera')
    if not isinstance(camera, dict):
        mismatches.append('camera: must be an object')
    else:
        if not isinstance(camera.get('frame'), int) or camera.get('frame', -1) < 0:
            mismatches.append(f'camera.frame: expected a non-negative integer, got '
                              f'{camera.get("frame")!r}')
        for field in ('eye', 'target'):
            value = camera.get(field)
            if not isinstance(value, list) or len(value) != 3 or not all(map(_is_number, value)):
                mismatches.append(f'camera.{field}: expected three numbers, got {value!r}')
        if not _is_number(camera.get('distance')):
            mismatches.append(f'camera.distance: expected a number, got {camera.get("distance")!r}')
        # docs/process/LOCAL_VISUAL_REGRESSION.md: a bound camera ignores the key
        # distance and renders a blank viewport, so A/B scenes pin both to -1.
        for field in ('parentModel', 'parentBone'):
            if camera.get(field) != -1:
                mismatches.append(f'camera.{field}: must be -1 (a bound camera ignores the key '
                                  f'distance and yields a blank viewport), got {camera.get(field)!r}')

    identities = manifest.get('identities')
    if not isinstance(identities, dict):
        mismatches.append('identities: must be an object with scene/model/ray entries')
    else:
        for name in ('scene', 'model', 'ray'):
            if name not in identities:
                mismatches.append(f'identities.{name}: missing')
            else:
                _identity_checks(name, identities[name], root, mismatches, warnings)

    tolerance = manifest.get('tolerance')
    if not isinstance(tolerance, dict):
        mismatches.append('tolerance: must be an object')
    else:
        for field in ('unorm8_steps', 'accumulated_steps'):
            value = tolerance.get(field)
            if not isinstance(value, int) or value < 0:
                mismatches.append(f'tolerance.{field}: expected a non-negative integer, '
                                  f'got {value!r}')
        if tolerance.get('copy') != 'exact':
            mismatches.append(f'tolerance.copy: expected "exact", got {tolerance.get("copy")!r}')
        if tolerance.get('rgba16f') not in ('half-ulp', 'exact'):
            mismatches.append('tolerance.rgba16f: expected "half-ulp" or "exact", got '
                              f'{tolerance.get("rgba16f")!r}')

    captures = manifest.get('captures')
    if not isinstance(captures, list) or not captures:
        mismatches.append('captures: expected a non-empty list')
    else:
        for index, capture in enumerate(captures):
            where = f'captures[{index}]'
            if not isinstance(capture, dict):
                mismatches.append(f'{where}: must be an object')
                continue
            if not isinstance(capture.get('pass'), str) or not capture.get('pass'):
                mismatches.append(f'{where}.pass: must be a non-empty string')
            if capture.get('format') not in CAPTURE_FORMATS:
                mismatches.append(f'{where}.format: expected one of {CAPTURE_FORMATS}, '
                                  f'got {capture.get("format")!r}')
            if not isinstance(capture.get('samples_depth'), bool):
                mismatches.append(f'{where}.samples_depth: must be true or false')
            digest = capture.get('sha256')
            if digest is not None and (not isinstance(digest, str) or not SHA256.match(digest)):
                mismatches.append(f'{where}.sha256: must be 64 lowercase hex characters')
    return mismatches, warnings


def usability(manifest, root=ROOT):
    """Return (usable, reason). Unusable means the test must skip (return 77)."""
    mismatches, _ = validate(manifest, root)
    if mismatches:
        return False, f'invalid_manifest:{mismatches[0]}'
    baseline = manifest['baseline']
    implementation = manifest['render_path']['implementation']
    captures = manifest['captures']

    if baseline == 'original-mmd':
        golden = manifest.get('golden') or {}
        if not golden.get('enabled'):
            return False, 'original_mmd_golden_not_available'
        if implementation != 'native-d3d9' and golden.get('captures_present') is not True:
            return False, 'original_mmd_captures_not_present'
        if implementation in WINE_PATHS:
            # R32F captures stay usable: only sampled D24S8 and unvalidated
            # RGBA16F are excluded.
            depth = [c['pass'] for c in captures if c.get('samples_depth')]
            if depth:
                return False, ('depth_sampling_not_comparable_under_wine:' + ','.join(depth) +
                               ' (wined3d reads 0.0 and DXVK reads 1.0 for sampled D24S8)')
            half = [c['pass'] for c in captures if c.get('format') == 'rgba16f']
            if half:
                return False, ('rgba16f_unvalidated_under_wine:' + ','.join(half) +
                               ' (only R32F is bit-identical across wined3d/DXVK)')
    else:
        if implementation != 'native-d3d9':
            return False, f'ng_dx9_baseline_requires_native_d3d9_not_{implementation}'
        for capture in captures:
            path = Path(capture.get('path', ''))
            if not path.is_absolute():
                path = Path(root) / path
            if not path.exists():
                return False, f'ng_dx9_capture_missing:{capture.get("pass")}'
    return True, 'usable'


TEMPLATE = {
    'version': SCHEMA_VERSION,
    'baseline': 'ng-dx9',
    'extent': [1600, 980],
    'backend': 'vulkan',
    'render_path': {
        'implementation': 'native-d3d9',
        'driver': 'AMD RADV 26.0.8',
        'vendor': 'AMD',
        'vendor_reported_only': False,
    },
    'camera': {
        'frame': 0,
        'eye': [0.0, 10.0, 0.0],
        'target': [0.0, 0.0, 0.0],
        'distance': -45.0,
        'fov': 30,
        'parentModel': -1,
        'parentBone': -1,
    },
    'identities': {
        'scene': {'path': 'out/evidence/ray-ab/scene.pmm', 'sha256': '0' * 64},
        'model': {'path': 'out/evidence/ray-ab/model.pmx', 'sha256': '0' * 64},
        'ray': {'path': 'ray-mmd', 'sha256': '0' * 64,
                'git_commit': '218a91cd1c53f49850b2772ebbcb98bf258e75b1'},
    },
    'tolerance': {
        'unorm8_steps': 1,
        'accumulated_steps': 2,
        'copy': 'exact',
        'rgba16f': 'half-ulp',
    },
    'captures': [
        {'pass': 'GlareDetection', 'path': 'out/evidence/ray-ab/glare-a.rgba16f',
         'format': 'rgba16f', 'samples_depth': False, 'sha256': '0' * 64},
        {'pass': 'BloomBlurX1', 'path': 'out/evidence/ray-ab/blurx-b.rgba16f',
         'format': 'rgba16f', 'samples_depth': False, 'sha256': '0' * 64},
    ],
}


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', type=Path, help='validate a manifest file')
    parser.add_argument('--root', type=Path, default=ROOT,
                        help='base directory for relative paths (default: repository root)')
    parser.add_argument('--template', action='store_true', help='print an example manifest')
    parser.add_argument('--usability', action='store_true',
                        help='also report whether the baseline is usable (exit 3 when not)')
    args = parser.parse_args()
    if args.template:
        print(json.dumps(TEMPLATE, indent=2))
        return 0
    if not args.check:
        parser.error('provide --check FILE or --template')
    try:
        manifest = json.loads(args.check.read_text(encoding='utf-8'))
    except (OSError, json.JSONDecodeError) as error:
        print(f'manifest: cannot read {args.check}: {error}')
        return 1
    mismatches, warnings = validate(manifest, args.root)
    for warning in warnings:
        print(f'warning: {warning}')
    for mismatch in mismatches:
        print(f'mismatch: {mismatch}')
    usable, reason = usability(manifest, args.root)
    print(f'usable={usable} reason={reason}')
    if mismatches:
        return 1
    if args.usability and not usable:
        return 3
    return 0


if __name__ == '__main__':
    sys.exit(main())
