"""PNG inspection and image-diff helpers for the automated acceptance runner.

Only the Python standard library is used so the automated acceptance runner can
run without installing Pillow or numpy.  The reader supports the 8-bit,
non-interlaced PNGs written by Qt's QImage::save() (greyscale, RGB, RGBA and
palette) plus the small synthetic images used by the script's self-test.
"""

from __future__ import annotations

import struct
import zlib
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _chunks(data: bytes):
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError("not a PNG file")
    offset = len(PNG_SIGNATURE)
    while offset + 8 <= len(data):
        length, kind = struct.unpack(">I4s", data[offset : offset + 8])
        offset += 8
        payload = data[offset : offset + length]
        offset += length + 4
        yield kind, payload
        if kind == b"IEND":
            break


def read_png_info(path: str | Path) -> dict:
    """Return the IHDR fields without decoding pixel data."""
    data = Path(path).read_bytes()
    for kind, payload in _chunks(data):
        if kind == b"IHDR":
            width, height, depth, color, compression, filter_method, interlace = struct.unpack(
                ">IIBBBBB", payload
            )
            return {
                "width": width,
                "height": height,
                "bit_depth": depth,
                "color_type": color,
                "interlace": interlace,
            }
    raise ValueError("PNG has no IHDR chunk")


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter(raw: bytes, width: int, height: int, bpp: int) -> bytearray:
    stride = width * bpp
    expected = height * (stride + 1)
    if len(raw) < expected:
        raise ValueError("PNG pixel data is truncated")
    out = bytearray(height * stride)
    previous = bytearray(stride)
    pos = 0
    for y in range(height):
        filter_type = raw[pos]
        pos += 1
        row = bytearray(raw[pos : pos + stride])
        pos += stride
        if filter_type == 0:
            pass
        elif filter_type == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                row[i] = (row[i] + previous[i]) & 0xFF
        elif filter_type == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                upper_left = previous[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(left, previous[i], upper_left)) & 0xFF
        else:
            raise ValueError(f"unsupported PNG filter {filter_type}")
        out[y * stride : (y + 1) * stride] = row
        previous = row
    return out


def decode_png(path: str | Path) -> dict:
    """Decode a PNG into interleaved 8-bit samples.

    Returns {"width", "height", "channels", "color_type", "pixels"}.  Palette
    images are expanded to RGB so callers never need to interpret PLTE.
    """
    data = Path(path).read_bytes()
    info = None
    palette = b""
    idat = bytearray()
    for kind, payload in _chunks(data):
        if kind == b"IHDR":
            width, height, depth, color, _compression, _filter, interlace = struct.unpack(
                ">IIBBBBB", payload
            )
            info = (width, height, depth, color, interlace)
        elif kind == b"PLTE":
            palette = payload
        elif kind == b"IDAT":
            idat.extend(payload)
    if info is None:
        raise ValueError("PNG has no IHDR chunk")
    width, height, depth, color, interlace = info
    if depth != 8:
        raise ValueError(f"unsupported PNG bit depth {depth}")
    if interlace != 0:
        raise ValueError("interlaced PNG is not supported")
    channels_by_color = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color not in channels_by_color:
        raise ValueError(f"unsupported PNG color type {color}")
    channels = channels_by_color[color]
    raw = zlib.decompress(bytes(idat))
    pixels = _unfilter(raw, width, height, channels)
    if color == 3:
        if not palette:
            raise ValueError("palette PNG has no PLTE chunk")
        rgb = bytearray(width * height * 3)
        for i, index in enumerate(pixels):
            base = index * 3
            rgb[i * 3 : i * 3 + 3] = palette[base : base + 3]
        pixels = rgb
        channels = 3
    return {
        "width": width,
        "height": height,
        "channels": channels,
        "color_type": color,
        "pixels": pixels,
    }


def _to_rgba(image: dict) -> bytearray:
    width = image["width"]
    height = image["height"]
    channels = image["channels"]
    src = image["pixels"]
    if channels == 4:
        return bytearray(src)
    out = bytearray(width * height * 4)
    if channels == 3:
        out[0::4] = src[0::3]
        out[1::4] = src[1::3]
        out[2::4] = src[2::3]
        out[3::4] = b"\xff" * (width * height)
    elif channels == 2:
        out[0::4] = src[0::2]
        out[1::4] = src[0::2]
        out[2::4] = src[0::2]
        out[3::4] = src[1::2]
    elif channels == 1:
        out[0::4] = src
        out[1::4] = src
        out[2::4] = src
        out[3::4] = b"\xff" * (width * height)
    else:
        raise ValueError(f"unsupported channel count {channels}")
    return out


def _chunk(kind: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(
        ">I", zlib.crc32(kind + payload) & 0xFFFFFFFF
    )


def encode_png_rgba(width: int, height: int, rgba: bytes | bytearray) -> bytes:
    stride = width * 4
    if len(rgba) != stride * height:
        raise ValueError("RGBA buffer has the wrong size")
    raw = bytearray()
    for y in range(height):
        raw.append(0)  # filter: none
        raw.extend(rgba[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        PNG_SIGNATURE
        + _chunk(b"IHDR", ihdr)
        + _chunk(b"IDAT", zlib.compress(bytes(raw), 6))
        + _chunk(b"IEND", b"")
    )


def compare_png(reference: str | Path, current: str | Path, diff_path: str | Path | None = None) -> dict:
    """Compare two PNGs.

    Returns dimensions, per-channel mean absolute error over RGB, the largest
    channel error, the changed-pixel ratio (any RGB channel error > 3), and a
    changed-pixel count.  Alpha differences are counted as changed pixels but
    excluded from the RGB MAE.
    """
    ref_info = read_png_info(reference)
    cur_info = read_png_info(current)
    result = {
        "reference": str(reference),
        "current": str(current),
        "reference_size": [ref_info["width"], ref_info["height"]],
        "current_size": [cur_info["width"], cur_info["height"]],
        "dimensions_match": (ref_info["width"], ref_info["height"])
        == (cur_info["width"], cur_info["height"]),
        "mae": None,
        "max_error": None,
        "changed_pixels": None,
        "changed_ratio": None,
        "pixels": ref_info["width"] * ref_info["height"],
        "diff_path": None,
    }
    if not result["dimensions_match"]:
        return result
    ref = _to_rgba(decode_png(reference))
    cur = _to_rgba(decode_png(current))
    width = ref_info["width"]
    height = ref_info["height"]
    pixel_count = width * height
    total_error = 0
    max_error = 0
    changed = 0
    diff = bytearray(pixel_count * 4) if diff_path is not None else None
    for i in range(pixel_count):
        base = i * 4
        r = abs(ref[base] - cur[base])
        g = abs(ref[base + 1] - cur[base + 1])
        b = abs(ref[base + 2] - cur[base + 2])
        a = abs(ref[base + 3] - cur[base + 3])
        total_error += r + g + b
        pixel_max = r if r >= g else g
        if b > pixel_max:
            pixel_max = b
        if a > pixel_max:
            pixel_max = a
        if pixel_max > max_error:
            max_error = pixel_max
        if pixel_max > 3:
            changed += 1
            if diff is not None:
                diff[base] = 255
                diff[base + 1] = min(255, 40 + pixel_max * 4)
                diff[base + 2] = min(255, 40 + pixel_max * 4)
                diff[base + 3] = 255
        elif diff is not None:
            gray = (ref[base] + ref[base + 1] + ref[base + 2]) // 12
            diff[base] = gray
            diff[base + 1] = gray
            diff[base + 2] = gray
            diff[base + 3] = 255
    result["mae"] = round(total_error / max(pixel_count * 3, 1), 6)
    result["max_error"] = max_error
    result["changed_pixels"] = changed
    result["changed_ratio"] = round(changed / max(pixel_count, 1), 8)
    if diff is not None:
        diff_path = Path(diff_path)
        diff_path.parent.mkdir(parents=True, exist_ok=True)
        diff_path.write_bytes(encode_png_rgba(width, height, diff))
        result["diff_path"] = str(diff_path)
    return result
