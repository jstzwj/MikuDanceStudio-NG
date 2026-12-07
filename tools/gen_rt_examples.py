#!/usr/bin/env python3
"""Generate the ray-tracing PMM example scenes and their .x accessory assets.

The three scenes reproduce the reference stills of Timroo/RayTracing-unity
(see docs/RAY_TRACING_PATH_TRACER.md):

  01_sphere_grid  -- stepped checker room with a 5x3 grid of spheres
  02_glass_orbs   -- frosted/polished glass spheres above colored emissive pads
  03_cornell_box  -- Cornell box with a glass teapot, spheres and a glass rod

The script is the source of truth for Example/RayTracing/: it writes the .x
meshes (text X format, triangles + explicit normals + UVs + materials), the
checker texture, the .rtscene manifests consumed by mds_rt_examples and the
.ray.txt lighting configuration consumed by mds_rt_render.

Usage: python tools/gen_rt_examples.py [--root Example/RayTracing]
"""
import argparse
import math
import os
import struct
import sys

# ---------------------------------------------------------------------------
# X file writer
# ---------------------------------------------------------------------------


class Material:
    def __init__(self, diffuse, power=0.0, specular=None,
                 emissive=(0.0, 0.0, 0.0), texture=None, alpha=1.0,
                 metallic=0.0, ior=1.5):
        self.diffuse = (diffuse[0], diffuse[1], diffuse[2], alpha)
        self.power = power
        if specular is None:
            # Opaque encoding: metallic in r/g, (ior - 1) / 1.8 in b.
            specular = (metallic, metallic, max(0.0, (ior - 1.0) / 1.8))
        self.specular = specular
        self.emissive = emissive
        self.texture = texture


class Mesh:
    def __init__(self):
        self.positions = []
        self.normals = []
        self.uvs = []
        self.faces = []  # (i0, i1, i2, material)
        self.materials = []

    def vertex(self, position, normal, uv):
        index = len(self.positions)
        self.positions.append(position)
        self.normals.append(normal)
        self.uvs.append(uv)
        return index

    def triangle(self, a, b, c, material):
        self.faces.append((a, b, c, material))

    def add_quad(self, p0, p1, p2, p3, normal, uv, material):
        # Keep the triangle winding consistent with the authored normal: the
        # raster Ray-MMD preview culls back faces, while the path tracer is
        # double-sided. A mismatched winding makes room interiors (and their
        # reflections in metal) disappear in the editor preview.
        geometric = normal3(p0, p1, p2)
        if (geometric[0] * normal[0] + geometric[1] * normal[1] +
                geometric[2] * normal[2]) < 0:
            p1, p3 = p3, p1
            uv = [uv[0], uv[3], uv[2], uv[1]]
        a = self.vertex(p0, normal, uv[0])
        b = self.vertex(p1, normal, uv[1])
        c = self.vertex(p2, normal, uv[2])
        d = self.vertex(p3, normal, uv[3])
        self.triangle(a, b, c, material)
        self.triangle(a, c, d, material)

    def finish(self):
        materials = list(self.materials)
        return {
            "positions": self.positions,
            "normals": self.normals,
            "uvs": self.uvs,
            "faces": self.faces,
            "materials": materials,
        }


def normal3(a, b, c):
    ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
    vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
    nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    length = math.sqrt(nx * nx + ny * ny + nz * nz) or 1.0
    return (nx / length, ny / length, nz / length)


def fmt(value):
    return f"{value:.6f}".rstrip("0").rstrip(".") if value != int(value) else str(int(value))


def emit_x(path, mesh):
    positions = mesh["positions"]
    normals = mesh["normals"]
    uvs = mesh["uvs"]
    faces = mesh["faces"]
    materials = mesh["materials"]
    lines = ["xof 0303txt 0032", "", "Mesh {"]
    lines.append(f"  {len(positions)};")
    for p in positions:
        lines.append(f"  {fmt(p[0])};{fmt(p[1])};{fmt(p[2])};,")
    lines.append(f"  {len(faces)};")
    for face in faces:
        lines.append(f"  3;{face[0]},{face[1]},{face[2]};,")
    lines.append("  MeshNormals {")
    lines.append(f"    {len(normals)};")
    for n in normals:
        lines.append(f"    {fmt(n[0])};{fmt(n[1])};{fmt(n[2])};,")
    lines.append(f"    {len(faces)};")
    for face in faces:
        lines.append(f"    3;{face[0]},{face[1]},{face[2]};,")
    lines.append("  }")
    lines.append("  MeshTextureCoords {")
    lines.append(f"    {len(uvs)};")
    for uv in uvs:
        lines.append(f"    {fmt(uv[0])};{fmt(uv[1])};,")
    lines.append("  }")
    lines.append("  MeshMaterialList {")
    lines.append(f"    {len(materials)};")
    lines.append(f"    {len(faces)};")
    lines.append("    " + ",".join(str(face[3]) for face in faces) + ";")
    for material in materials:
        r, g, b, a = material.diffuse
        lines.append("    Material {")
        lines.append(f"      {fmt(r)};{fmt(g)};{fmt(b)};{fmt(a)};;")
        lines.append(f"      {fmt(material.power)};")
        lines.append(
            f"      {fmt(material.specular[0])};{fmt(material.specular[1])};"
            f"{fmt(material.specular[2])};;")
        lines.append(
            f"      {fmt(material.emissive[0])};{fmt(material.emissive[1])};"
            f"{fmt(material.emissive[2])};;")
        if material.texture:
            lines.append(f'      TextureFilename {{ "{material.texture}"; }}')
        lines.append("    }")
    lines.append("  }")
    lines.append("}")
    with open(path, "w", encoding="ascii", newline="\r\n") as stream:
        stream.write("\n".join(lines) + "\n")


# ---------------------------------------------------------------------------
# Geometry builders
# ---------------------------------------------------------------------------


def _face_uv(points, tile=2.0):
    """World-space proportional UVs (one checker square per world unit)."""
    normal = normal3(points[0], points[1], points[2])
    dominant = max(range(3), key=lambda i: abs(normal[i]))
    axes = [i for i in range(3) if i != dominant]
    return [(p[axes[0]] / tile, p[axes[1]] / tile) for p in points]


def add_box(mesh, center, half, material, inward=False, uv_scale=1.0, uv_offset=(0.0, 0.0)):
    """Axis-aligned box; `inward` flips normals for room interiors."""
    cx, cy, cz = center
    hx, hy, hz = half
    x0, x1 = cx - hx, cx + hx
    y0, y1 = cy - hy, cy + hy
    z0, z1 = cz - hz, cz + hz
    del uv_offset

    def quad(a, b, c, d, normal):
        uvs = _face_uv([a, b, c, d], tile=2.0 * uv_scale)
        if not inward:
            mesh.add_quad(a, b, c, d, normal, uvs, material)
        else:
            mesh.add_quad(d, c, b, a, tuple(-n for n in normal), list(reversed(uvs)), material)

    quad((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, 1, 0))
    quad((x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0), (0, -1, 0))
    quad((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, -1))
    quad((x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (0, 0, 1))
    quad((x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (-1, 0, 0))
    quad((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (1, 0, 0))


def add_open_room(mesh, half_extents, material, uv_scale=1.0):
    """Room interior open toward -Z (the camera side)."""
    cx, cy, cz = 0.0, 0.0, 0.0
    hx, hy, hz = half_extents
    x0, x1 = -hx, hx
    y0, y1 = -hy, hy
    z0, z1 = -hz, hz

    # Floor / ceiling (inward: ceiling faces down).
    mesh.add_quad((x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0), (0, -1, 0),
                  _face_uv([(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)],
                           tile=2.0 * uv_scale), material)
    mesh.add_quad((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, 1, 0),
                  _face_uv([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)],
                           tile=2.0 * uv_scale), material)
    # Back wall.
    mesh.add_quad((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, -1),
                  _face_uv([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)],
                           tile=2.0 * uv_scale), material)
    # Left wall.
    mesh.add_quad((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (1, 0, 0),
                  _face_uv([(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)],
                           tile=2.0 * uv_scale), material)
    # Right wall.
    mesh.add_quad((x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (-1, 0, 0),
                  _face_uv([(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)],
                           tile=2.0 * uv_scale), material)
    del cx, cy, cz, x0, x1, y0, y1, z0, z1


def add_sphere(mesh, center, radius, material, segments=32, rings=16):
    cx, cy, cz = center
    grid = []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        row = []
        for s in range(segments + 1):
            theta = 2.0 * math.pi * s / segments
            nx = math.sin(phi) * math.cos(theta)
            ny = math.cos(phi)
            nz = math.sin(phi) * math.sin(theta)
            row.append(mesh.vertex((cx + radius * nx, cy + radius * ny, cz + radius * nz),
                                   (nx, ny, nz), (s / segments, r / rings)))
        grid.append(row)
    for r in range(rings):
        for s in range(segments):
            a = grid[r][s]
            b = grid[r][s + 1]
            c = grid[r + 1][s + 1]
            d = grid[r + 1][s]
            mesh.triangle(a, b, c, material)
            mesh.triangle(a, c, d, material)


def add_cylinder(mesh, center, radius, half_length, material, segments=24, axis="y"):
    cx, cy, cz = center
    bottom, top = [], []
    for s in range(segments):
        theta = 2.0 * math.pi * s / segments
        ox, oz = radius * math.cos(theta), radius * math.sin(theta)
        if axis == "y":
            bottom.append(mesh.vertex((cx + ox, cy - half_length, cz + oz),
                                      (math.cos(theta), 0.0, math.sin(theta)),
                                      (s / segments, 0.0)))
            top.append(mesh.vertex((cx + ox, cy + half_length, cz + oz),
                                   (math.cos(theta), 0.0, math.sin(theta)),
                                   (s / segments, 1.0)))
        else:  # z axis
            bottom.append(mesh.vertex((cx + ox, cy - half_length, cz),
                                      (math.cos(theta), math.sin(theta), 0.0),
                                      (s / segments, 0.0)))
            top.append(mesh.vertex((cx + ox, cy + half_length, cz),
                                   (math.cos(theta), math.sin(theta), 0.0),
                                   (s / segments, 1.0)))
    for s in range(segments):
        n = (s + 1) % segments
        mesh.triangle(bottom[s], top[s], top[n], material)
        mesh.triangle(bottom[s], top[n], bottom[n], material)
    # Caps (triangles fan around a center vertex).
    if axis == "y":
        cb = mesh.vertex((cx, cy - half_length, cz), (0, -1, 0), (0.5, 0.5))
        ct = mesh.vertex((cx, cy + half_length, cz), (0, 1, 0), (0.5, 0.5))
    else:
        cb = mesh.vertex((cx, cy, cz - half_length), (0, 0, -1), (0.5, 0.5))
        ct = mesh.vertex((cx, cy, cz + half_length), (0, 0, 1), (0.5, 0.5))
    for s in range(segments):
        n = (s + 1) % segments
        mesh.triangle(cb, bottom[n], bottom[s], material)
        mesh.triangle(ct, top[s], top[n], material)


def load_obj(path, scale, center_offset=(0.0, 0.0, 0.0), max_faces=None):
    positions = []
    faces = []
    with open(path, "r", encoding="utf-8", errors="replace") as stream:
        for line in stream:
            if line.startswith("v "):
                parts = line.split()
                positions.append((float(parts[1]), float(parts[2]), float(parts[3])))
            elif line.startswith("f "):
                parts = line.split()[1:]
                indices = [int(p.split("/")[0]) - 1 for p in parts]
                for n in range(1, len(indices) - 1):
                    faces.append((indices[0], indices[n], indices[n + 1]))
    return positions, faces, scale, center_offset


def mesh_from_obj(path, material, scale, max_faces=None):
    positions, faces, _, _ = load_obj(path, scale)
    # Center and normalize the model to roughly [-1, 1] on its longest axis.
    lo = [min(p[i] for p in positions) for i in range(3)]
    hi = [max(p[i] for p in positions) for i in range(3)]
    center = [(lo[i] + hi[i]) * 0.5 for i in range(3)]
    extent = max(hi[i] - lo[i] for i in range(3)) or 1.0
    factor = 2.0 / extent * scale
    mesh = Mesh()
    mesh.materials.append(material)
    remap = {}
    face_normals = {}
    for face in faces[:max_faces] if max_faces else faces:
        p = [tuple((positions[i][k] - center[k]) * factor for k in range(3)) for i in face]
        n = normal3(p[0], p[1], p[2])
        for i in face:
            if i not in remap:
                pp = positions[i]
                pos = tuple((pp[k] - center[k]) * factor for k in range(3))
                remap[i] = mesh.vertex(pos, (0.0, 0.0, 0.0), (0.0, 0.0))
        a, b, c = remap[face[0]], remap[face[1]], remap[face[2]]
        mesh.faces.append((a, b, c, 0))
        for index in (a, b, c):
            old = mesh.normals[index]
            mesh.normals[index] = (old[0] + n[0], old[1] + n[1], old[2] + n[2])
    # Normalize accumulated vertex normals and give the OBJ simple box UVs.
    for i, normal in enumerate(mesh.normals):
        length = math.sqrt(normal[0] ** 2 + normal[1] ** 2 + normal[2] ** 2) or 1.0
        mesh.normals[i] = (normal[0] / length, normal[1] / length, normal[2] / length)
        p = mesh.positions[i]
        mesh.uvs[i] = (0.5 + 0.5 * math.atan2(p[2], p[0]) / math.pi, 0.5 - p[1] * 0.25)
    return mesh


# ---------------------------------------------------------------------------
# Texture generation (checkerboard)
# ---------------------------------------------------------------------------


def write_checker(path, size=512, squares=2, light=(214, 214, 214), dark=(96, 96, 96)):
    try:
        from PIL import Image
    except ImportError:
        Image = None
    cell = size // squares
    pixels = bytearray(size * size * 4)
    for y in range(size):
        for x in range(size):
            value = light if ((x // cell) + (y // cell)) % 2 == 0 else dark
            i = (y * size + x) * 4
            pixels[i:i + 4] = bytes((value[0], value[1], value[2], 255))
    if Image is not None:
        Image.frombytes("RGBA", (size, size), bytes(pixels)).save(path)
        return
    # Fallback: write an uncompressed PNG with stored deflate blocks.
    import zlib
    raw = bytearray()
    for y in range(size):
        raw.append(0)
        raw.extend(pixels[y * size * 4:(y + 1) * size * 4])

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(path, "wb") as stream:
        stream.write(png)


# ---------------------------------------------------------------------------
# Materials used by the scenes
# ---------------------------------------------------------------------------

CHECKER = "checker.png"
CHECKER_LIGHT = "checker_light.png"


def mat_checker():
    return Material((1.0, 1.0, 1.0), power=8, texture=CHECKER)


def mat_white(power=8.0):
    return Material((1.0, 1.0, 1.0), power=power)


def mat_colored(color, power=4.0):
    return Material(color, power=power)


def mat_emissive(color, power=0.0):
    return Material((0.0, 0.0, 0.0), power=power, emissive=color)


def mat_glass(tint, ior, power=128.0, alpha=0.35, extinction=2.0):
    # specular.g encodes (ior - 1) / 1.8, specular.b encodes extinction / 20.
    spec = (0.04, (ior - 1.0) / 1.8, max(0.0, extinction) / 20.0)
    return Material(tint, power=power, specular=spec, alpha=alpha)


# ---------------------------------------------------------------------------
# Scene construction
# ---------------------------------------------------------------------------


def build_room_and_steps(root, textured=True, texture=CHECKER, suffix=""):
    mesh = Mesh()
    mesh.materials.append(Material((1.0, 1.0, 1.0), power=8, texture=texture)
                          if textured else mat_white())
    add_open_room(mesh, (12.0, 8.0, 12.0), 0, uv_scale=1.0)
    emit_x(os.path.join(root, f"room_checker{suffix}.x"), mesh.finish())

    steps = Mesh()
    steps.materials.append(Material((1.0, 1.0, 1.0), power=8, texture=texture))
    add_box(steps, (0.0, -7.0, 0.4), (10.0, 1.0, 1.8), 0, uv_scale=1.0)
    add_box(steps, (0.0, -5.0, 3.2), (10.0, 1.0, 1.8), 0, uv_scale=1.0)
    add_box(steps, (0.0, -3.0, 6.0), (10.0, 1.0, 1.8), 0, uv_scale=1.0)
    emit_x(os.path.join(root, f"steps{suffix}.x"), steps.finish())


def build_scene1(root, objs):
    build_room_and_steps(root)
    # Unity OpaqueTest grid: near row uses Smoothness1..5, the middle row
    # Matallic1..5 and the far row IOR1..5. All spheres are white; the metal
    # row carries _Metallic 0..1 and the smoothness row _Smoothness 0..1.
    columns = [0.0, 0.25, 0.5, 0.75, 1.0]
    variants = []
    for row in range(3):
        for col in range(5):
            if row == 0:
                smoothness, metallic, ior = columns[col], 0.5, 1.5
            elif row == 1:
                smoothness, metallic, ior = 0.5, columns[col], 1.5
            else:
                smoothness, metallic = 0.5, 0.0
                ior = [1.0, 1.5, 2.0, 2.5, 2.8][col]
            name = f"sphere_{row}{col}.x"
            mesh = Mesh()
            mesh.materials.append(Material((1.0, 1.0, 1.0), power=128.0 * smoothness,
                                           metallic=metallic, ior=ior))
            add_sphere(mesh, (0.0, 0.0, 0.0), 1.0, 0)
            emit_x(os.path.join(root, name), mesh.finish())
            variants.append(name)
    lines = ["# 01_sphere_grid -- Unity OpaqueTest-style stepped checker room",
             "camera eye=0,0,0 target=0,0,0 distance=-14 fov=60",
             "accessory file=room_checker.x pos=0,0,0 scale=0.1"]
    lines.append("accessory file=steps.x pos=0,0,0 scale=0.1")
    xs = [-8.4, -4.2, 0.0, 4.2, 8.4]
    rows_z = [0.4, 3.2, 6.0]
    rows_y = [-4.7, -2.7, -0.7]
    for row in range(3):
        for col in range(5):
            name = variants[row * 5 + col]
            lines.append(f"accessory file={name} pos={xs[col]},{rows_y[row]},{rows_z[row]} "
                         f"scale=0.13")
    with open(os.path.join(root, "01_sphere_grid.rtscene"), "w", encoding="utf-8") as stream:
        stream.write("\n".join(lines) + "\n")
    with open(os.path.join(root, "01_sphere_grid.ray.txt"), "w", encoding="utf-8") as stream:
        stream.write("""# White studio environment of the Unity OpaqueTest reference.\nrt_camera_eye = 0,1.4,-13.5\nrt_camera_target = 0,-2.6,3.0\nrt_camera_fov = 50
sun_direction = 0.12, 0.42, -0.9
sun_color = 1.0, 0.98, 0.96
sun_intensity = 1.0
sky_zenith_color = 0.94, 0.95, 0.96
sky_horizon_color = 0.90, 0.91, 0.92
sky_ground_color = 0.72, 0.73, 0.74
ibl_intensity = 1.5
exposure = 0.85
enable_ssr = true
ssr_intensity = 1.0
ssr_min_smoothness = 0.05
tonemap_operator = aces
""")


def build_scene2(root, objs):
    build_room_and_steps(root, texture=CHECKER_LIGHT, suffix="_light")
    # Frosted glass row.
    frosted = []
    for i, roughness in enumerate([0.0, 0.025, 0.05, 0.075, 0.1]):
        name = f"glass_frosted_{i}.x"
        mesh = Mesh()
        mesh.materials.append(mat_glass((1.0, 1.0, 1.0), 1.5, power=128.0 - roughness * 512.0,
                                     extinction=0.0))
        add_sphere(mesh, (0.0, 0.0, 0.0), 1.0, 0)
        emit_x(os.path.join(root, name), mesh.finish())
        frosted.append(name)
    # Polished glass with an IOR sweep.
    polished = []
    for i, ior in enumerate([1.2, 1.4, 1.6, 1.8, 2.0]):
        name = f"glass_ior_{i}.x"
        mesh = Mesh()
        mesh.materials.append(mat_glass((1.0, 1.0, 1.0), ior, extinction=1.0))
        add_sphere(mesh, (0.0, 0.0, 0.0), 1.0, 0)
        emit_x(os.path.join(root, name), mesh.finish())
        polished.append(name)
    # Colored glass orbs sitting on emissive pads.
    # Unity AbsorptionTest1..5: cyan glass with extinction 0..8.
    extinctions = [0.0, 2.0, 4.0, 6.0, 8.0]
    orbs = []
    for i, extinction in enumerate(extinctions):
        name = f"orb_tint_{i}.x"
        mesh = Mesh()
        mesh.materials.append(mat_glass((0.0, 0.82, 1.0), 1.7, power=128.0,
                                        extinction=extinction))
        add_sphere(mesh, (0.0, 0.0, 0.0), 1.0, 0)
        emit_x(os.path.join(root, name), mesh.finish())
        orbs.append(name)
    ceiling = Mesh()
    ceiling.materials.append(mat_emissive((0.9, 0.9, 0.9)))
    ceiling.add_quad((-7.0, 0.0, -5.0), (7.0, 0.0, -5.0), (7.0, 0.0, 5.0), (-7.0, 0.0, 5.0),
                     (0, -1, 0), [(0, 0), (1, 0), (1, 1), (0, 1)], 0)
    emit_x(os.path.join(root, "ceiling_light.x"), ceiling.finish())
    pads = []
    pad_colors = [(0.35, 0.85, 1.0), (0.15, 0.75, 1.0), (0.05, 0.5, 1.0),
                  (0.02, 0.3, 1.0), (0.0, 0.15, 1.0)]
    for i, color in enumerate(pad_colors):
        name = f"pad_{i}.x"
        mesh = Mesh()
        mesh.materials.append(mat_emissive(color))
        add_box(mesh, (0.0, 0.0, 0.0), (0.95, 0.05, 0.95), 0)
        emit_x(os.path.join(root, name), mesh.finish())
        pads.append(name)
    # Colored glass slabs on the floor (Unity RedGlass/GreenGlass/BlueGlass):
    # thick dielectric plates that tint the checker below instead of emitters.
    slabs = []
    for name, tint, half, alpha in [
        ("slab_red.x", (1.0, 0.0, 0.0), (3.0, 0.06, 2.0), 0.55),
        ("slab_green.x", (0.0, 1.0, 0.0), (3.0, 0.06, 2.0), 0.55),
        ("slab_blue.x", (0.0, 0.0, 1.0), (3.0, 0.06, 2.0), 0.55),
        ("slab_layer_r.x", (1.0, 0.0, 0.0), (3.0, 0.05, 2.0), 0.6),
        ("slab_layer_g.x", (0.0, 1.0, 0.0), (3.0, 0.05, 2.0), 0.6),
        ("slab_layer_b.x", (0.0, 0.0, 1.0), (3.0, 0.05, 2.0), 0.6),
    ]:
        mesh = Mesh()
        mesh.materials.append(mat_glass(tint, 1.5, power=128.0, alpha=alpha,
                                        extinction=20.0))
        add_box(mesh, (0.0, 0.0, 0.0), half, 0)
        emit_x(os.path.join(root, name), mesh.finish())
        slabs.append(name)

    lines = ["# 02_glass_orbs -- frosted/polished glass and colored emissive panels",
             "camera eye=0,0,0 target=0,0,0 distance=-16 fov=55",
             "accessory file=room_checker_light.x pos=0,0,0 scale=0.1",
             "accessory file=ceiling_light.x pos=0,7.9,0 scale=0.1",
             "accessory file=steps_light.x pos=0,0,0 scale=0.1"]
    xs = [-8.4, -4.2, 0.0, 4.2, 8.4]
    for i in range(5):
        lines.append(f"accessory file={frosted[i]} pos={xs[i]},-0.7,6.0 scale=0.14")
    for i in range(5):
        lines.append(f"accessory file={polished[i]} pos={xs[i]},-2.7,3.2 scale=0.14")
    for i in range(5):
        lines.append(f"accessory file={orbs[i]} pos={xs[i]},-4.7,0.4 scale=0.17")
        lines.append(f"accessory file={pads[i]} pos={xs[i]},-6.0,0.4 scale=0.1")
    lines.append("accessory file=slab_red.x pos=-5.5,-7.9,-1.5 scale=0.1")
    lines.append("accessory file=slab_green.x pos=1.5,-7.9,-1.5 scale=0.1")
    lines.append("accessory file=slab_blue.x pos=8.5,-7.9,-1.5 scale=0.1")
    lines.append("accessory file=slab_layer_r.x pos=-10.5,-7.96,-1.2 scale=0.1")
    lines.append("accessory file=slab_layer_g.x pos=-10.35,-7.86,-1.05 scale=0.1")
    lines.append("accessory file=slab_layer_b.x pos=-10.2,-7.76,-0.9 scale=0.1")
    with open(os.path.join(root, "02_glass_orbs.rtscene"), "w", encoding="utf-8") as stream:
        stream.write("\n".join(lines) + "\n")
    with open(os.path.join(root, "02_glass_orbs.ray.txt"), "w", encoding="utf-8") as stream:
        stream.write("""# Studio environment; the colored panels and pads provide most of the light.\nrt_camera_eye = 0,1.0,-12.5\nrt_camera_target = 0,-1.0,2.0\nrt_camera_fov = 80
sun_direction = 0.2, 0.95, -0.3
sun_color = 1.0, 1.0, 1.0
sun_intensity = 1.0
sky_zenith_color = 0.90, 0.92, 0.95
sky_horizon_color = 0.86, 0.88, 0.90
sky_ground_color = 0.66, 0.67, 0.69
ibl_intensity = 1.0
exposure = 0.95
tonemap_operator = aces
""")


def build_scene3(root, objs):
    # Cornell box: five walls, each with its own material.
    mesh = Mesh()
    mesh.materials.extend([
        mat_white(),                    # floor
        mat_white(),                    # ceiling
        mat_white(),                    # back
        mat_colored((1.0, 0.2465, 0.1179)),  # left red (Unity _RedWall)
        mat_colored((0.1752, 1.0, 0.0)),     # right green (Unity _GreenWall)
    ])
    hx, hy, hz = 5.0, 4.0, 4.0
    # Floor.
    mesh.add_quad((-hx, 0.0, hz), (hx, 0.0, hz), (hx, 0.0, -hz), (-hx, 0.0, -hz),
                  (0, 1, 0), [(0, 0), (1, 0), (1, 1), (0, 1)], 0)
    # Ceiling.
    mesh.add_quad((-hx, 2 * hy, -hz), (hx, 2 * hy, -hz), (hx, 2 * hy, hz), (-hx, 2 * hy, hz),
                  (0, -1, 0), [(0, 0), (1, 0), (1, 1), (0, 1)], 1)
    # Back.
    mesh.add_quad((-hx, 0.0, hz), (hx, 0.0, hz), (hx, 2 * hy, hz), (-hx, 2 * hy, hz),
                  (0, 0, -1), [(0, 0), (1, 0), (1, 1), (0, 1)], 2)
    # Left red.
    mesh.add_quad((-hx, 0.0, -hz), (-hx, 0.0, hz), (-hx, 2 * hy, hz), (-hx, 2 * hy, -hz),
                  (1, 0, 0), [(0, 0), (1, 0), (1, 1), (0, 1)], 3)
    # Right green.
    mesh.add_quad((hx, 0.0, hz), (hx, 0.0, -hz), (hx, 2 * hy, -hz), (hx, 2 * hy, hz),
                  (-1, 0, 0), [(0, 0), (1, 0), (1, 1), (0, 1)], 4)
    emit_x(os.path.join(root, "cornell.x"), mesh.finish())

    # Outer white shell: the box must read as an object standing in the forest
    # IBL, matching the reference which frames it from outside the opening.
    shell = Mesh()
    shell.materials.append(mat_white())
    ox, oy, oz = hx + 0.4, 2 * hy + 0.4, hz + 0.4
    fz = -oz
    white_uv = [(0, 0), (1, 0), (1, 1), (0, 1)]
    shell.add_quad((-ox, -0.4, fz), (-hx, -0.4, fz), (-hx, oy, fz), (-ox, oy, fz),
                   (0, 0, -1), white_uv, 0)
    shell.add_quad((hx, -0.4, fz), (ox, -0.4, fz), (ox, oy, fz), (hx, oy, fz),
                   (0, 0, -1), white_uv, 0)
    shell.add_quad((-ox, 2 * hy, fz), (ox, 2 * hy, fz), (ox, oy, fz), (-ox, oy, fz),
                   (0, 0, -1), white_uv, 0)
    shell.add_quad((-ox, -0.4, fz), (ox, -0.4, fz), (ox, 0.0, fz), (-ox, 0.0, fz),
                   (0, 0, -1), white_uv, 0)
    shell.add_quad((-ox, oy, fz), (ox, oy, fz), (ox, oy, oz), (-ox, oy, oz),
                   (0, 1, 0), white_uv, 0)
    shell.add_quad((-ox, -0.4, fz), (-ox, -0.4, oz), (-ox, oy, oz), (-ox, oy, fz),
                   (-1, 0, 0), white_uv, 0)
    shell.add_quad((ox, -0.4, fz), (ox, -0.4, oz), (ox, oy, oz), (ox, oy, fz),
                   (1, 0, 0), white_uv, 0)
    shell.add_quad((-ox, -0.4, fz), (ox, -0.4, fz), (ox, -0.4, oz), (-ox, -0.4, oz),
                   (0, -1, 0), white_uv, 0)
    shell.add_quad((-ox, -0.4, oz), (ox, -0.4, oz), (ox, oy, oz), (-ox, oy, oz),
                   (0, 0, 1), white_uv, 0)
    emit_x(os.path.join(root, "cornell_shell.x"), shell.finish())

    # Ceiling light panel. A single downward-facing quad keeps area-light
    # sampling efficient (a closed emissive box wastes 5/6 samples on faces
    # that the interior can never see).
    panel = Mesh()
    panel.materials.append(mat_emissive((3.95, 2.7505, 1.0134)))
    panel.add_quad((-0.9, 0.0, -0.9), (0.9, 0.0, -0.9), (0.9, 0.0, 0.9), (-0.9, 0.0, 0.9),
                   (0, -1, 0), [(0, 0), (1, 0), (1, 1), (0, 1)], 0)
    emit_x(os.path.join(root, "light_panel.x"), panel.finish())

    # White pedestals.
    pedestal_a = Mesh()
    pedestal_a.materials.append(mat_white())
    add_box(pedestal_a, (0.0, 0.0, 0.0), (1.0, 2.0, 1.0), 0)
    emit_x(os.path.join(root, "pedestal_a.x"), pedestal_a.finish())
    pedestal_b = Mesh()
    pedestal_b.materials.append(mat_white())
    add_box(pedestal_b, (0.0, 0.0, 0.0), (1.25, 1.0, 1.25), 0)
    emit_x(os.path.join(root, "pedestal_b.x"), pedestal_b.finish())

    # Glass teapot.
    teapot = mesh_from_obj(objs["teapot"], mat_glass((1.0, 1.0, 1.0), 1.729, alpha=0.4, extinction=3.8), 1.0)
    emit_x(os.path.join(root, "teapot.x"), teapot.finish())

    teapot_lid = Mesh()
    teapot_lid.materials.append(mat_glass((1.0, 1.0, 1.0), 1.729, alpha=0.4, extinction=3.8))
    add_sphere(teapot_lid, (0.0, 0.0, 0.0), 0.15, 0, segments=16, rings=8)
    emit_x(os.path.join(root, "teapot_lid.x"), teapot_lid.finish())

    green = Mesh()
    green.materials.append(mat_glass((0.0, 1.0, 0.117), 1.643, alpha=0.4, extinction=3.69))
    add_sphere(green, (0.0, 0.0, 0.0), 1.0, 0)
    emit_x(os.path.join(root, "glass_green.x"), green.finish())

    cyan = Mesh()
    cyan.materials.append(mat_glass((0.0, 0.631, 0.772), 1.974, alpha=0.5, extinction=0.0))
    add_sphere(cyan, (0.0, 0.0, 0.0), 1.0, 0)
    emit_x(os.path.join(root, "glass_cyan.x"), cyan.finish())

    rod = Mesh()
    rod.materials.append(mat_glass((1.0, 1.0, 1.0), 1.535, alpha=0.35, extinction=0.0))
    add_cylinder(rod, (0.0, 0.0, 0.0), 0.35, 1.4, 0, segments=32)
    emit_x(os.path.join(root, "glass_rod.x"), rod.finish())

    lines = ["# 03_cornell_box -- red/green Cornell box with glass teapot",
             "camera eye=0,0,0 target=0,0,0 distance=-16 fov=60",
             "accessory file=cornell_shell.x pos=0,0,0 scale=0.1",
             "accessory file=cornell.x pos=0,0,0 scale=0.1",
             "accessory file=light_panel.x pos=0,7.85,0 scale=0.1",
             "accessory file=pedestal_a.x pos=-2.2,2.0,2.4 scale=0.1",
             "accessory file=pedestal_b.x pos=2.1,1.0,1.9 scale=0.1",
             "accessory file=glass_cyan.x pos=-2.4,4.5,2.2 scale=0.05",
             "accessory file=teapot.x pos=2.1,3.3,1.9 scale=0.26",
             "accessory file=teapot_lid.x pos=2.1,4.6,1.9 scale=0.09",
             "accessory file=glass_green.x pos=-3.3,0.85,0.9 scale=0.085",
             "accessory file=glass_rod.x pos=0.6,0.7,0.3 rot=90,0,55 scale=0.1"]
    with open(os.path.join(root, "03_cornell_box.rtscene"), "w", encoding="utf-8") as stream:
        stream.write("\n".join(lines) + "\n")
    with open(os.path.join(root, "03_cornell_box.ray.txt"), "w", encoding="utf-8") as stream:
        stream.write("""# Forest IBL: the box stands in the environment and the ceiling panel lights the interior.\nrt_env_map = env/forest.hdr\nrt_env_intensity = 0.35\nrt_camera_eye = 0,4.6,-13\nrt_camera_target = 0,4.2,0\nrt_camera_fov = 55\nrt_emission_scale = 1.0
sun_intensity = 0.0
exposure = 1.0
tonemap_operator = aces
""")


# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default="Example/RayTracing")
    parser.add_argument("--teapot", default="out/refs/rt-assets/teapot.obj")
    args = parser.parse_args()
    root = args.root
    os.makedirs(root, exist_ok=True)
    write_checker(os.path.join(root, CHECKER))
    write_checker(os.path.join(root, CHECKER_LIGHT), light=(205, 205, 205),
                  dark=(140, 140, 140))
    objs = {"teapot": args.teapot}
    build_scene1(root, objs)
    build_scene2(root, objs)
    build_scene3(root, objs)
    print(f"generated examples in {root}")


if __name__ == "__main__":
    main()













