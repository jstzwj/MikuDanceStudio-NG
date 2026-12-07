"""Downsample a Radiance .hdr environment to a small committed asset."""

import math
import pathlib
import sys


def read_hdr(path):
    data = pathlib.Path(path).read_bytes()
    pos = 0

    def line():
        nonlocal pos
        end = data.index(b"\n", pos)
        text = data[pos:end].decode("latin-1").strip()
        pos = end + 1
        return text

    while True:
        text = line()
        if not text:
            break
    res = line()
    parts = res.split()
    height = int(parts[1])
    width = int(parts[3])
    pixels = []
    for _ in range(height):
        pixels.append(None)
    rows = []
    for _y in range(height):
        head = data[pos:pos + 4]
        pos += 4
        scan = [[0] * width for _ in range(4)]
        if len(head) == 4 and head[0] == 2 and head[1] == 2:
            assert (head[2] << 8 | head[3]) == width
            for c in range(4):
                x = 0
                while x < width:
                    code = data[pos]
                    pos += 1
                    if code > 128:
                        run = code - 128
                        value = data[pos]
                        pos += 1
                        for _ in range(run):
                            scan[c][x] = value
                            x += 1
                    else:
                        for _ in range(code):
                            scan[c][x] = data[pos]
                            pos += 1
                            x += 1
        else:
            raise SystemExit("unsupported HDR layout")
        rows.append(scan)
    return width, height, rows


def downsample(width, height, rows, target=1024):
    factor = max(1, width // target)
    ow, oh = width // factor, height // factor
    out = [[0.0] * (ow * 3) for _ in range(oh)]
    for y in range(height):
        row = rows[y]
        by = min(y // factor, oh - 1)
        for x in range(width):
            e = row[3][x]
            if e == 0:
                continue
            scale = math.ldexp(1.0, e - 136)
            bx = min(x // factor, ow - 1)
            o = bx * 3
            out[by][o] += row[0][x] * scale
            out[by][o + 1] += row[1][x] * scale
            out[by][o + 2] += row[2][x] * scale
    inv = 1.0 / (factor * factor)
    return ow, oh, [[v * inv for v in row] for row in out]


def encode(ow, oh, rows):
    def to_rgbe(r, g, b):
        v = max(r, g, b)
        if v < 1e-8:
            return (0, 0, 0, 0)
        m, e = math.frexp(v)
        scale = m * 256.0 / v
        return (
            min(255, max(0, int(r * scale))),
            min(255, max(0, int(g * scale))),
            min(255, max(0, int(b * scale))),
            min(255, max(0, e + 128)),
        )

    out = bytearray()
    out += b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n"
    out += f"-Y {oh} +X {ow}\n".encode()
    for row in rows:
        rgbe = [to_rgbe(row[x * 3], row[x * 3 + 1], row[x * 3 + 2]) for x in range(ow)]
        out += bytes([2, 2, (ow >> 8) & 0xFF, ow & 0xFF])
        for c in range(4):
            x = 0
            while x < ow:
                run = 1
                while x + run < ow and run < 127 and rgbe[x + run][c] == rgbe[x][c]:
                    run += 1
                if run >= 4:
                    out += bytes([128 + run, rgbe[x][c]])
                    x += run
                    continue
                end = x
                limit = min(ow, x + 128)
                while end < limit:
                    if (end + 3 < ow and rgbe[end][c] == rgbe[end + 1][c] ==
                            rgbe[end + 2][c] == rgbe[end + 3][c]):
                        break
                    end += 1
                if end == x:
                    end = x + 1
                out.append(end - x)
                for k in range(x, end):
                    out.append(rgbe[k][c])
                x = end
    return bytes(out)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    w, h, rows = read_hdr(src)
    ow, oh, small = downsample(w, h, rows)
    pathlib.Path(dst).parent.mkdir(parents=True, exist_ok=True)
    pathlib.Path(dst).write_bytes(encode(ow, oh, small))
    print(f"{src} {w}x{h} -> {dst} {ow}x{oh}")


if __name__ == "__main__":
    main()
