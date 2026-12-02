"""Compare a same-device far-camera sequence with the hidden DX9 reference."""
import argparse
import json
from pathlib import Path
import re
import sys

from PIL import Image, ImageChops, ImageDraw

from analyze_editor_composite import visual_difference
from compare_ray_frames import SIZE


def sequence(root):
    frames = []
    for entry in (root / "color").glob("frame-*"):
        match = re.fullmatch(r"frame-(\d+)-d(\d+)", entry.name)
        if not match:
            raise ValueError(f"unexpected camera frame: {entry}")
        frames.append((int(match[1]), int(match[2]), entry.name))
    frames.sort()
    distances = [d for _, d, _ in frames]
    if (len(frames) < 4 or [i for i, _, _ in frames] != list(range(len(frames))) or
            distances[:-1] != sorted(set(distances[:-1])) or distances[0] != distances[-1]):
        raise ValueError(f"{root}: expected a complete outward sweep and a return to its start")
    if {p.name for p in (root / "mask").glob("frame-*")} != {name for _, _, name in frames}:
        raise ValueError(f"{root}: color and cascade captures have different camera steps")
    return frames


def read(root, name, shadow_control=None):
    color_path = (shadow_control / name / "reference-shadow-final.rgba" if shadow_control else
                  root / "color" / name / "final.rgba")
    color = color_path.read_bytes()
    mask = (root / "mask" / name / "shadow.r8").read_bytes()
    pixels = SIZE[0] * SIZE[1]
    if len(color) != pixels * 4 or len(mask) != pixels:
        raise ValueError(f"{root}/{name}: invalid readback extent")
    if set(mask) - {51, 102, 153, 204, 255}:
        raise ValueError(f"{root}/{name}: expected the cascade-index probe in the mask run")
    return color, mask


def temporal(reference, current, previous):
    # Two unsigned half-waves preserve both the sign and magnitude of an
    # intensity change. Alpha is checked exactly on the original RGBA frames.
    images = [Image.frombytes("RGBA", SIZE, raw).convert("RGB")
              for raw in (reference, current, *previous)]
    result = {}
    for label, (a, b, c, d) in (("brighter", (0, 2, 1, 3)), ("darker", (2, 0, 3, 1))):
        left = ImageChops.subtract(images[a], images[b]).convert("RGBA")
        right = ImageChops.subtract(images[c], images[d]).convert("RGBA")
        result[label] = visual_difference(left.tobytes(), right.tobytes(), *SIZE)
    return result


def compare(reference, candidate, output, shadow_control=None):
    frames = sequence(reference)
    if frames != sequence(candidate):
        raise ValueError("reference and candidate have different camera steps")
    output.mkdir(parents=True, exist_ok=True)
    label = candidate.name + (" + DX9 shadow" if shadow_control else "")
    report = {"backend": candidate.name, "shadow_control": bool(shadow_control), "frames": {}, "passed": True}
    previous = None
    mixed = set()
    for index, _, name in frames:
        left, left_mask = read(reference, name)
        right, right_mask = read(candidate, name, shadow_control)
        masks = [left_mask.count(i * 51) for i in range(1, 5)]
        mixed.update(i for i in (2, 3) if masks[i - 1] and masks[i])
        metrics = visual_difference(left, right, *SIZE)
        # The authored root pass writes an opaque image; this is also the
        # assumption behind comparing signed RGB changes across two frames.
        if min(left[3::4]) != 255:
            raise ValueError(f"{name}: expected opaque DX9 finalColor")
        if previous and previous[0] == left:
            raise ValueError(f"{name}: moving the native camera produced a stale frame")
        a, b = (Image.frombytes("RGBA", SIZE, data).convert("RGB") for data in (left, right))
        r, g, b_diff = ImageChops.difference(a, b).split()
        error = ImageChops.lighter(r, ImageChops.lighter(g, b_diff))
        peak = error.getextrema()[1]
        y, x = divmod(error.tobytes().index(peak), SIZE[0])
        metrics.update(peak=peak, peak_xy=[x, y], pixels_over_2=sum(error.histogram()[3:]))
        changes = temporal(left, right, previous) if previous else {}
        differing = sum(a != b for a, b in zip(left_mask, right_mask))
        if index == 0:
            first = left, left_mask, right, right_mask
        elif index == len(frames) - 1 and (left, left_mask, right, right_mask) != first:
            raise ValueError("camera return changed finalColor or the cascade map")
        passed = (differing == 0 and metrics["accepted"] and metrics["alpha_differences"] == 0 and
                  all(change["accepted"] for change in changes.values()))
        report["frames"][name] = {"receivers": masks, "mask_differences": differing,
                                  "color": metrics, "temporal": changes, "passed": passed}
        report["passed"] &= passed
        previous = left, right
        sheet = Image.new("RGB", (2 * SIZE[0], SIZE[1] + 22), "white")
        labels = ImageDraw.Draw(sheet)
        for x, image, title in ((0, a, "DX9"), (SIZE[0], b, label)):
            sheet.paste(image, (x, 22))
            labels.text((x + 4, 4), f"{title}  {name}", fill="black")
        sheet.save(output / (name + ".png"))
    if mixed != {2, 3}:
        raise ValueError("the reference must exercise mixed receivers at both far cascade boundaries")
    (output / "comparison.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"{label}: {sum(f['passed'] for f in report['frames'].values())}/{len(frames)} "
          f"camera steps passed all checks. Details: {output / 'comparison.json'}")
    return report["passed"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("reference", "candidate", "output"):
        parser.add_argument(option, type=Path)
    parser.add_argument("--shadow-control", type=Path, help="directory of reference-shadow-final readbacks")
    args = parser.parse_args()
    try:
        sys.exit(0 if compare(args.reference, args.candidate, args.output, args.shadow_control) else 1)
    except (ValueError, OSError) as error:
        sys.exit(str(error))
