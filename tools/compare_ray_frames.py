"""Compare independent off/on/off Ray captures, including raw HDR exceptional values."""
import argparse
import json
from pathlib import Path
import struct

from PIL import Image, ImageDraw

from analyze_editor_composite import visual_difference


SIZE = (320, 240)


def capture(directory):
    frames = {}
    unlit_hdr = None
    for stage in ('off', 'on', 'off-again'):
        root = directory / stage
        color = (root / 'final.rgba').read_bytes()
        hdr = (root / 'light-specular.rgba16f').read_bytes()
        if len(color) != SIZE[0] * SIZE[1] * 4 or len(hdr) != 2 * len(color):
            raise ValueError(f'{root}: unexpected attachment extent')
        # A half with exponent 31 and nonzero mantissa is a NaN, independent
        # of its sign and payload. Track channel as well as pixel location.
        mask = set()
        peak = 0.
        for index, (bits,) in enumerate(struct.iter_unpack('<H', hdr)):
            if bits & 0x7fff == 0x7c00:
                raise ValueError(f'{root}: infinite specular component at {index}')
            if bits & 0x7fff > 0x7c00:
                if index % 4 == 3:
                    raise ValueError(f'{root}: NaN in specular alpha at {index}')
                mask.add(index)
            elif index % 4 < 3:
                peak = max(peak, abs(struct.unpack_from('<e', hdr, index * 2)[0]))
        if (stage == 'on') != (peak > 0):
            raise ValueError(f'{root}: unexpected finite specular light contribution {peak}')
        if stage == 'off':
            unlit_hdr = hdr
        if stage == 'off-again' and hdr != unlit_hdr:
            raise ValueError(f'{root}: specular attachment changed after turning the lamp off again')
        frames[stage] = color, mask, peak
    if frames['off'] != frames['off-again'] or frames['off'][0] == frames['on'][0]:
        raise ValueError(f'{directory}: off/on/off final image or NaN mask did not round trip')
    if frames['off'][1] != frames['on'][1]:
        raise ValueError(f'{directory}: light toggle changed the specular NaN mask')
    return frames


def coordinates(mask):
    return [[i // 4 % SIZE[0], i // 4 // SIZE[0], 'RGBA'[i % 4]] for i in sorted(mask)]


def compare(reference, candidate, output, candidate_label=None):
    a, b = capture(reference), capture(candidate)
    output.mkdir(parents=True, exist_ok=True)
    report = {}
    for stage in a:
        left, lm, left_peak = a[stage]
        right, rm, right_peak = b[stage]
        sheet = Image.new('RGB', (SIZE[0] * 2, SIZE[1] + 24), 'white')
        labels = ImageDraw.Draw(sheet)
        for column, (name, data) in enumerate(((reference.name, left), (candidate_label or candidate.name, right))):
            x = SIZE[0] * column
            labels.text((x + 4, 4), name, fill='black')
            sheet.paste(Image.frombytes('RGBA', SIZE, data).convert('RGB'), (x, 24))
        sheet.save(output / (stage + '.png'))
        rgb = [abs(x - y) for i, (x, y) in enumerate(zip(left, right)) if i % 4 < 3]
        changed_pixels = {i // 3 for i, delta in enumerate(rgb) if delta > 2}
        mask_difference = {i // 4 for i in lm ^ rm}
        report[stage] = {
            'rgb_channels_over_2': sum(d > 2 for d in rgb), 'rgb_max': max(rgb),
            'pixels_over_2': len(changed_pixels),
            'pixels_over_2_at_specular_mask_difference': len(changed_pixels & mask_difference),
            'alpha_differences': sum(x != y for x, y in zip(left[3::4], right[3::4])),
            'reference_specular_nan': coordinates(lm), 'candidate_specular_nan': coordinates(rm),
            'reference_specular_peak': left_peak, 'candidate_specular_peak': right_peak,
            'specular_nan_mask_matches': lm == rm, 'visual': visual_difference(left, right, *SIZE),
        }
    (output / 'comparison.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    for stage, row in report.items():
        print(stage, 'RGB channels > 2:', row['rgb_channels_over_2'], 'max:', row['rgb_max'],
              'NaN components:', len(row['reference_specular_nan']), len(row['candidate_specular_nan']),
              'same mask:', row['specular_nan_mask_matches'], 'visual:', row['visual']['accepted'])
    return all(row['visual']['accepted'] and row['specular_nan_mask_matches']
               for row in report.values())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--require-parity', action='store_true',
                        help='Return failure on a visual or specular mask mismatch after writing evidence')
    args = parser.parse_args()
    accepted = compare(args.reference, args.candidate, args.output)
    raise SystemExit(1 if args.require_parity and not accepted else 0)
