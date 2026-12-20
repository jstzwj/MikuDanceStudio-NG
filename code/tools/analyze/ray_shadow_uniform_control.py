"""Evaluate the fixed-pose Ray shadow control from an offscreen frame's published parameters."""
import itertools
import json
import math
import re
import struct


def shadow_draw(schedule):
    with schedule.open(encoding="utf-8") as stream:
        record = next((line for line in stream if line.startswith("{")), None)
    if not record:
        raise ValueError(f"{schedule}: missing frame schedule")
    plan = json.loads(record)
    sizes = {t["id"]: (t["width"], t["height"]) for t in plan["targets"]}
    for binding in plan["bindings"]:
        if binding["name"] != "PSSM1":
            continue
        for step in plan["steps"]:
            if step["effect"] == binding["effect"] and binding["id"] in step["sampled"]:
                width, height = sizes[binding["id"]]
                if width <= 0 or width != height:
                    raise ValueError("expected a square PSSM target")
                return step["parameters"], width
    raise ValueError("no PSSM1 sampling draw in schedule")


def control_matrices(source, schedule):
    params, size = shadow_draw(schedule)
    config = (source / "ray_advanced.conf").read_text(encoding="utf-8-sig")

    def scalar(name):
        match = re.search(r"^\s*static\s+const\s+float\s+" + name +
                          r"\s*=\s*([\d.eE+\-]+)f?\s*;", config, re.MULTILINE)
        if not match:
            raise ValueError(f"missing literal Ray setting {name}")
        return struct.unpack("<f", struct.pack("<f", float(match[1])))[0]

    def uniform(name, count):
        words = params[name]["value"]
        return struct.unpack(f"<{count}f", struct.pack(f"<{count}I", *words))

    sun = uniform("SunDirection", 3)
    view = uniform("matViewInverse", 16)
    projection = uniform("matProjectInverse", 16)
    distance = scalar("mLightDistance")
    x, y, z = sun
    length = math.hypot(x, y)
    right = (-y / length, x / length, 0) if length else (1, 0, 0)
    up = (-z * right[1], z * right[0], x * right[1] - y * right[0]) if length else (0, 0, 0)
    columns = [(*axis, sum((component * distance) * basis for component, basis in zip(sun, axis)))
               for axis in (right, up, sun)]
    columns.append((0, 0, 0, 1))
    matrix = [[sum(view[4*r+k] * col[k] for k in range(4)) for col in columns] for r in range(4)]

    near, far, blend = (scalar("mPSSMCascade" + n) for n in ("ZMin", "ZMax", "Lambda"))
    splits = [near]
    for fraction in (.25, .5, .75, 1):
        linear = near + (far - near) / near * fraction
        splits.append(linear + (near * (far / near)**fraction - linear) * blend)
    crops = []
    for start, end in zip(splits, splits[1:]):
        bounds = []
        for c in (0, 1):
            points = [((sx * projection[0] + projection[12]) * depth * matrix[0][c] +
                       (sy * projection[5] + projection[13]) * depth * matrix[1][c] +
                       depth * matrix[2][c] + matrix[3][c])
                      for sx, sy, depth in itertools.product((-1, 1), (-1, 1), (start, end))]
            low, high = min(points), max(points)
            scale = 64 / math.ceil(32 * (high - low))
            half = size * .5
            offset = math.ceil(-.5 * (low + high) * scale * half) / half
            bounds.append((scale, offset))
        crops.append((bounds[0][0], bounds[1][0], bounds[0][1], bounds[1][1]))
    return matrix, crops


def matrix_literal(rows):
    def literal(value):
        value, = struct.unpack("<f", struct.pack("<f", value))
        return (f"{value:.1f}" if value.is_integer() else f"{value:.9g}") + "f"
    return ("float4x4(" + ",".join(literal(v) for row in rows for v in row) + ")").encode("ascii")
