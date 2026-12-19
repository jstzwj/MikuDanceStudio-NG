"""Compare two ShadowMapGen tap probes and check that they reproduce the authored draw."""
import argparse
import json
import math
from pathlib import Path
import re
import struct


def read_probe(path, x, y):
    rows = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        match = re.match(r"([123]) slot=([0-3]) ", line)
        if not match:
            continue
        key = tuple(map(int, match.groups()))
        if key in rows:
            raise ValueError(f"{path}: duplicate draw and attachment {key}")
        rows[key] = dict(re.findall(r" (\d+,\d+)=([\d,]+)", line))

    def sample(draw, slot, pixel):
        try:
            raw = bytes(map(int, rows[draw, slot][pixel].split(",")))
        except KeyError as exc:
            raise ValueError(f"{path}: missing draw {draw}, slot {slot}, pixel {pixel}") from exc
        if draw == 1 and len(raw) == 1:
            return raw[0]
        if draw != 1 and len(raw) == 4:
            value, = struct.unpack("<f", raw)
            if math.isfinite(value):
                return value
        raise ValueError(f"{path}: invalid sample at draw {draw}, slot {slot}, pixel {pixel}")

    receiver = f"{x},{y}"
    shadow = sample(1, 0, receiver)
    u, v, angle, depth = (sample(2, slot, receiver) for slot in range(4))
    if angle < 0:
        raise ValueError(f"{path}: the receiver selected a different cascade")
    taps = []
    for i in range(25):
        tap_u, tap_v, tap_depth, weight = (sample(3, slot, f"{i},0") for slot in range(4))
        if not 0 <= weight <= 1:
            raise ValueError(f"{path}: tap {i} has weight {weight}")
        taps.append({"u": tap_u, "v": tap_v, "depth": tap_depth, "weight": weight})
    average = 255 * math.fsum(t["weight"] for t in taps) / len(taps)
    if abs(average - shadow) > 0.5:
        raise ValueError(f"{path}: replayed taps give {average:.3f}, authored R8 is {shadow}")
    return {"uv": [u, v], "angle": angle, "receiver_depth": depth, "shadow_r8": shadow,
            "weighted_shadow_255": average, "taps": taps}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, help="native root-samples.txt")
    parser.add_argument("candidate", type=Path, help="candidate root-samples.txt")
    parser.add_argument("--pixel", type=int, nargs=2, required=True, metavar=("X", "Y"))
    parser.add_argument("--output", type=Path, help="save all tap positions, depths and weights as JSON")
    args = parser.parse_args()
    reference, candidate = (read_probe(path, *args.pixel) for path in (args.reference, args.candidate))
    changed = [i for i, (a, b) in enumerate(zip(reference["taps"], candidate["taps"]))
               if a["weight"] != b["weight"]]
    report = {"pixel": args.pixel, "reference": reference, "candidate": candidate,
              "changed_weight_indices": changed}
    print(f"Shadow R8 {reference['shadow_r8']} vs {candidate['shadow_r8']}, "
          f"rotation (radians) {reference['angle']:.8g} vs {candidate['angle']:.8g}, "
          f"{len(changed)}/25 weights differ")
    if args.output:
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
