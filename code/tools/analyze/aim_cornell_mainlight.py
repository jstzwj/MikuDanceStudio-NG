"""Copy the Cornell box PMM and aim its MMD main light into the box.

The PMM stores the light twice: light key 0 and the live light state. Both are
6 consecutive little-endian floats (RGB, direction). Patch both so the editor and
the offline path tracer agree.

usage: aim_cornell_mainlight.py [travel_x travel_y travel_z [r g b]]
"""

import math
import struct
import sys
from pathlib import Path

SRC = Path("res/examples/RayTracing/03_cornell_box.pmm")
DST = Path("res/examples/RayTracing/03_cornell_box_mainlight.pmm")

# Direction the light travels. The box opening faces -Z; this enters the opening
# from the front-right at a low angle so the beam reaches the back wall.
TRAVEL = (-0.5009, -0.3506, 0.7913)
COLOR = (1.0, 0.96, 0.90)

if len(sys.argv) == 4:
    TRAVEL = tuple(float(v) for v in sys.argv[1:4])
elif len(sys.argv) == 7:
    TRAVEL = tuple(float(v) for v in sys.argv[1:4])
    COLOR = tuple(float(v) for v in sys.argv[4:7])
elif len(sys.argv) != 1:
    raise SystemExit(__doc__)

DEFAULT_COLOR = (0.602, 0.602, 0.602)
DEFAULT_DIR = (-0.5, -1.0, 0.5)
PATTERN = DEFAULT_COLOR + DEFAULT_DIR


def close(a, b, eps=1e-5):
    return abs(a - b) <= eps


def main():
    if not all(math.isfinite(v) for v in (*TRAVEL, *COLOR)):
        raise SystemExit("light direction and RGB must be finite")
    n = math.hypot(*TRAVEL)
    if not math.isfinite(n) or n == 0:
        raise SystemExit("light direction must have finite, nonzero length")
    travel = tuple(c / n for c in TRAVEL)
    data = bytearray(SRC.read_bytes())
    hits = []
    for off in range(0, len(data) - 23):
        vals = struct.unpack_from("<6f", data, off)
        if all(close(v, p) for v, p in zip(vals, PATTERN)):
            hits.append(off)
    print("light records:", [hex(o) for o in hits])
    if len(hits) != 2:
        raise SystemExit(f"expected 2 light records, found {len(hits)}")

    for off in hits:
        struct.pack_into("<6f", data, off, *COLOR, *travel)

    for off in hits:
        print(hex(off), tuple(round(v, 4) for v in struct.unpack_from("<6f", data, off)))

    DST.write_bytes(data)
    print("wrote", DST, len(data), "bytes")


if __name__ == "__main__":
    main()
