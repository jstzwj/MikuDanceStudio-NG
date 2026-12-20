#!/usr/bin/env python3
"""Compare two raw Ray pass target readbacks.

Inputs are tightly packed raw files written by the pass tests:

  rgba8   4 bytes per texel, RGBA in memory order
  rgba16f 8 bytes per texel, four little-endian IEEE-754 halves

Comparison units follow docs/rhi/RHI_MME_STANDARDS.md: UNORM8 targets compare in
code steps (alpha stays exact), RGBA16F targets compare in half ULP, and NaN or
infinity never compare numerically - they must match bit exactly.

Outputs diff.png and report.json. The diff image is a three-panel sheet:
reference | candidate | amplified difference.
"""

import argparse
import datetime
import hashlib
import json
import struct
import sys
from pathlib import Path

try:
    from PIL import Image, ImageDraw
except ImportError:  # pragma: no cover - Pillow is an existing tools dependency
    Image = None

FORMATS = {
    'rgba8': {'channels': 4, 'bytes': 4},
    'rgba16f': {'channels': 4, 'bytes': 8},
}
DEFAULT_OUTPUT_ROOT = Path('out/evidence/ray-ab')


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def half_bits(raw, element):
    return struct.unpack_from('<H', raw, element * 2)[0]


def half_is_nan(bits):
    return (bits & 0x7C00) == 0x7C00 and (bits & 0x03FF) != 0


def half_is_inf(bits):
    return (bits & 0x7FFF) == 0x7C00


def half_ordered(bits):
    return -(bits & 0x7FFF) if bits & 0x8000 else (bits & 0x7FFF)


def half_ulp_distance(a, b):
    if half_is_nan(a) or half_is_nan(b) or half_is_inf(a) or half_is_inf(b):
        return 0 if a == b else 0xFFFFFFFF
    return abs(half_ordered(a) - half_ordered(b))


def load(path, fmt, width, height):
    raw = path.read_bytes()
    expected = width * height * FORMATS[fmt]['bytes']
    if len(raw) != expected:
        raise SystemExit(f'{path}: expected {expected} bytes for {width}x{height} {fmt}, '
                         f'got {len(raw)}')
    if not raw:
        raise SystemExit(f'{path}: empty readback')
    return raw


def compare(a, b, reference, candidate, fmt, width, height, tolerance):
    channels = FORMATS[fmt]['channels']
    texels = width * height
    elements = texels * channels
    histogram = {}
    outside = 0
    outside_pixels = set()
    maximum = 0
    alpha_mismatches = 0
    mask_a, mask_b = [], []
    mask_mismatches = 0
    diff = bytearray(texels)

    if fmt == 'rgba8':
        for element in range(elements):
            x = a[element]
            y = b[element]
            delta = abs(x - y)
            channel = element % channels
            alpha = channel == 3
            histogram[delta] = histogram.get(delta, 0) + 1
            if delta:
                maximum = max(maximum, delta)
            is_outside = delta != 0 if alpha else delta > tolerance
            if alpha and delta:
                alpha_mismatches += 1
            if is_outside:
                outside += 1
                outside_pixels.add(element // channels)
            diff[element // channels] = max(diff[element // channels], delta)
        histogram = {str(k): v for k, v in sorted(histogram.items())}
    else:
        for element in range(elements):
            x = half_bits(a, element)
            y = half_bits(b, element)
            channel = element % channels
            x_special = half_is_nan(x) or half_is_inf(x)
            y_special = half_is_nan(y) or half_is_inf(y)
            if x_special or y_special:
                for bits, mask in ((x, mask_a), (y, mask_b)):
                    if half_is_nan(bits) or half_is_inf(bits):
                        mask.append([element // channels // width,
                                     element // channels % width,
                                     'RGBA'[channel]])
                if x != y:
                    mask_mismatches += 1
                    outside += 1
                    outside_pixels.add(element // channels)
                continue
            distance = half_ulp_distance(x, y)
            key = str(distance if distance != 0xFFFFFFFF else 'nonfinite')
            histogram[key] = histogram.get(key, 0) + 1
            if distance:
                maximum = max(maximum, distance)
            if distance > tolerance:
                outside += 1
                outside_pixels.add(element // channels)
            # ULP distances are small; scale for a visible difference image.
            diff[element // channels] = min(255, max(diff[element // channels], distance * 8))
    histogram = {str(key): histogram[key] for key in sorted(histogram)}

    report = {
        'version': 1,
        'format': fmt,
        'width': width,
        'height': height,
        'reference': {'path': str(reference), 'sha256': sha256(reference)},
        'candidate': {'path': str(candidate), 'sha256': sha256(candidate)},
        'tolerance': {'unit': 'unorm8-step' if fmt == 'rgba8' else 'half-ulp',
                      'value': tolerance,
                      'alpha': 'exact' if fmt == 'rgba8' else 'half-ulp'},
        'pixels': texels,
        'elements_outside_tolerance': outside,
        'pixels_outside_tolerance': len(outside_pixels),
        'maximum_difference': maximum,
        'alpha_mismatches': alpha_mismatches,
        'histogram': histogram,
        'non_finite': {'reference': mask_a, 'candidate': mask_b},
        'non_finite_mismatches': mask_mismatches,
        'accepted': outside == 0 and mask_mismatches == 0,
    }
    return report, diff


def write_image(output, a, b, diff, fmt, width, height):
    if Image is None:
        return None
    panels = []
    for raw, amplified in ((a, False), (b, False), (diff, True)):
        image = Image.new('RGB', (width, height))
        pixels = image.load()
        for texel in range(width * height):
            x, y = texel % width, texel // width
            if amplified:
                value = raw[texel]
                pixels[x, y] = (value, value, value)
            elif fmt == 'rgba8':
                base = texel * 4
                pixels[x, y] = (raw[base], raw[base + 1], raw[base + 2])
            else:
                base = texel * 8
                rgb = []
                for channel in range(3):
                    bits = struct.unpack_from('<H', raw, base + channel * 2)[0]
                    rgb.append(max(0, min(255, int(abs(struct.unpack('<e', struct.pack('<H', bits))[0]) * 32)))
                               if not (half_is_nan(bits) or half_is_inf(bits)) else 255)
                pixels[x, y] = tuple(rgb)
        panels.append(image)
    sheet = Image.new('RGB', (width * 3 + 16, height + 22), 'white')
    draw = ImageDraw.Draw(sheet)
    for index, (label, panel) in enumerate(zip(('reference', 'candidate', 'difference'), panels)):
        left = index * (width + 8)
        sheet.paste(panel, (left, 22))
        draw.text((left + 2, 4), label, fill='black')
    path = output / 'diff.png'
    sheet.save(path)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('reference', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('--format', choices=sorted(FORMATS), required=True)
    parser.add_argument('--width', type=int, required=True)
    parser.add_argument('--height', type=int, required=True)
    parser.add_argument('--tolerance', type=int,
                        help='default: 1 code step (rgba8) / 1 half ULP (rgba16f)')
    parser.add_argument('--output', type=Path,
                        help='default: out/evidence/ray-ab/<timestamp>-<reference>/')
    parser.add_argument('--require-parity', action='store_true',
                        help='exit 1 when the comparison is not accepted')
    args = parser.parse_args()
    if args.width <= 0 or args.height <= 0:
        parser.error('width and height must be positive')
    tolerance = args.tolerance if args.tolerance is not None else 1
    if tolerance < 0:
        parser.error('tolerance must not be negative')

    a_path, b_path = args.reference, args.candidate
    a = load(a_path, args.format, args.width, args.height)
    b = load(b_path, args.format, args.width, args.height)

    output = args.output
    if output is None:
        stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
        output = DEFAULT_OUTPUT_ROOT / f'{stamp}-{a_path.stem}'
    output.mkdir(parents=True, exist_ok=True)

    report, diff = compare(a, b, a_path, b_path, args.format, args.width, args.height,
                           tolerance)
    report['image'] = 'diff.png'
    report['image_layout'] = 'reference|candidate|amplified-difference'
    image = write_image(output, a, b, diff, args.format, args.width, args.height)
    if image is None:
        report['image'] = None
        report['image_note'] = 'Pillow unavailable; report only'
    (output / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(f"{output / 'report.json'}")
    print(f"accepted={report['accepted']} outside={report['elements_outside_tolerance']} "
          f"pixels={report['pixels_outside_tolerance']} max={report['maximum_difference']} "
          f"nonfinite_mismatches={report['non_finite_mismatches']}")
    if args.require_parity and not report['accepted']:
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
