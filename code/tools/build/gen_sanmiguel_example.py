#!/usr/bin/env python3
"""Import the pbrt-v4 "San Miguel courtyard" scene into the RayTracing example.

`mmp/pbrt-v4-scenes` ships San Miguel as a pbrt scene that instances thousands of
binary PLY meshes through `ObjectBegin`/`ObjectInstance`. An MMD accessory `.x`
holds exactly one static `Mesh`, and the runtime caps one file at 64 MiB / 1e6
vertices, so this tool

  * parses the pbrt subset the scene uses (`Include`, attribute state,
    `Transform`/`ObjectInstance`, `MakeNamedMaterial`, `Texture`, plymesh
    shapes),
  * converts the Z-up right-handed studio space to MMD's Y-up space,
  * drops fixtures the reference still never shows (candle chandeliers, roof
    tiles, water, the restaurant furniture, the baked light quads) and meshes
    outside the still camera frustum,
  * clusters the instanced plants into whole plants and imports the full set by
    default (`--vegetation-triangles N` thins it to the N triangles nearest the
    still camera),
  * welds vertices, splits the result into `<stem>_NN.x` chunks that respect the
    runtime limits, and writes a per-face material list using the same PBR
    encoding `code/tools/build/gen_rt_examples.py` documents,
  * packs each chunk into MMD's MSZIP container so the six accessories stay small,
  * copies the referenced textures to `tex/`, downscaled to `--texture-size` and
    re-encoded as palette PNG (the runtime decodes PNG/BMP/TGA only); textures
    with a separate pbrt `*_Mask` / `*_alpha` cutout keep an RGBA alpha channel,
  * cuts alpha-card foliage against those masks as well, so the path tracer
    (which samples RGB only) does not see leaf rectangles,
  * writes the `.rtscene` manifest and `.ray.txt` lighting sidecar, runs
    `mds_rt_examples` to build the `.pmm`, and aims the PMM main light.

The source checkout must contain `sanmiguel/sanmiguel-courtyard.pbrt` with its
`geometry/` PLY files and `textures/`. Pass `--fetch` to download just those
files (about 160 MB) from `raw.githubusercontent` instead of cloning the whole
7 GB scene repository.

Usage:
  python code/tools/build/gen_sanmiguel_example.py --source <pbrt-v4-scenes checkout> \
      --fetch --out res/examples/RayTracing [--texture-size 384] [--max-triangles N]
"""

from __future__ import annotations

import argparse
import math
import re
import shutil
import struct
import subprocess
import sys
import zlib
from dataclasses import dataclass, field
from pathlib import Path

# ---------------------------------------------------------------------------
# Scene configuration
# ---------------------------------------------------------------------------

#: Scene file this importer understands, relative to `--source`.
SCENE_FILE = "sanmiguel/sanmiguel-courtyard.pbrt"
#: Accessory basename: chunks are written as ``<stem>_00.x`` and so on.
SCENE_STEM = "sanmiguel_courtyard"
#: ``scale = 0.1`` makes one `.x` unit one MMD world unit.
ACCESSORY_SCALE = 0.1
#: Baked light fixtures: black `diffuse` quads that only add occluders.
DROP_MATERIALS = ("Sun_Light", "Fill_Light_Patio")
#: Fixtures above the courtyard roof, inside lantern glass, or under the water
#: surface: invisible from the reference still and dominant in the triangle count.
DROP_MATERIAL_PATTERN = r"^(Candil|Teja|Agua|Fake Foco)"
#: The courtyard cafe furniture. It is the reference still's foreground, so the
#: import keeps the pieces standing on the patio and drops the tables and chairs
#: of the interior rooms and the upper terrace.
FURNITURE_MATERIAL_PATTERN = r"^(Sila|Silla|Tela |Plato|Copas|Cromo|Individual|" \
                             r"VidrioSalero|Plastico|Base Vela|Vela|Cenicero|Pimienta|" \
                             r"Sal|Madera Silla|Mesa )"
#: Patio rectangle in MMD units (x, z) plus the ground-floor height range.
PATIO_BOUNDS = ((-10.6, -6.6, -0.5), (10.6, 6.6, 5.0))
#: The courtyard opens toward the pbrt camera, which MMD stages usually face the
#: other way (-Z). The import rotates the studio 180 degrees about Y and centres
#: the patio on the world origin, which also gives the PMM camera a sane orbit
#: pivot. `PIVOT` is the patio centre in the rotated space.
PIVOT = (-16.47, 0.0, -6.72)
#: Default still camera, in MMD coordinates (one pbrt metre is one MMD unit):
#: the `sanmiguel-courtyard` Camera14 (`LookAt 22.8676 -12.9289 1.94784 ...
#: 22.2116 -12.1807 2.04755`) mapped into the MMD frame.
CAMERA_EYE = (-6.40, 1.948, -6.21)
CAMERA_TARGET = (-5.74, 2.048, -5.46)
CAMERA_DISTANCE = -9.0
CAMERA_FOV = 84
#: Still-lighting sidecar values. MMD stores the main-light direction twice inside
#: the PMM, so the generator patches the document as well (see `patch_light`).
SUN_DIRECTION = (-0.40, -0.72, 0.57)
SUN_COLOR = (1.0, 0.94, 0.84)
SUN_INTENSITY = 4.0
SKY_ZENITH = (0.45, 0.60, 0.85)
SKY_HORIZON = (0.70, 0.75, 0.82)
SKY_GROUND = (0.35, 0.33, 0.30)
IBL_INTENSITY = 6.0
EXPOSURE = 3.2
#: Texture format written next to the meshes. The runtime decodes PNG/BMP/TGA only
#: (`STBI_ONLY_PNG`), so the scene ships palette PNGs downscaled to 384 px.
#: Cutout foliage is RGBA because its mask is the texture alpha channel.
TEXTURE_FORMAT = "png"
TEXTURE_COLORS = 96
TEXTURE_QUALITY = 88
#: Write the `.x` chunks through MMD's MSZIP container (set by `--no-compress`).
COMPRESS = True
#: Upstream location of the courtyard package used by `--fetch`.
RAW_BASE = "https://raw.githubusercontent.com/mmp/pbrt-v4-scenes/master/sanmiguel/"

#: Vegetation is modelled as dense leaf geometry and alpha-cut cards, so it
#: imports as-is but is heavy: the full `plantas`/`enredadera`/`hojas`/`tronco`
#: set is about 3.6M triangles, 5x the courtyard itself. The whole set ships by
#: default; `--vegetation-triangles N` thins it to the N triangles closest to the
#: still camera instead.
VEGETATION_PREFIXES = ("plantas_", "enredadera_", "hojas_", "tronco", "arbol")
VEGETATION_TRIANGLES = 0
#: Instances whose centres are this close belong to the same plant.
VEGETATION_CLUSTER_RADIUS = 1.2

#: Runtime limits of `AccessoryResource::ParseImpl`: one mesh may hold at most
#: 1e6 of any count, and a node payload (three floats per vertex, four values per
#: face) must stay below 4e6 values / 64 MiB.
MAX_X_VERTICES = 380000
MAX_X_FACES = 700000
MAX_X_VALUES = 3900000
#: Soft chunk targets, kept well below the hard limits.
CHUNK_FACES = 140000
CHUNK_VERTICES = 260000
CHUNK_BYTES = 20 * 1024 * 1024

IDENTITY = (1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 0.0, 1.0)

TOKEN_RE = re.compile(
    r'"[^"]*"|\[[^\]]*\]|[A-Za-z_][A-Za-z0-9_]*|[-+]?\d+(?:\.\d+)?(?:[eE][-+]?\d+)?')
NUMBER_RE = re.compile(r"[-+]?\d+(?:\.\d+)?(?:[eE][-+]?\d+)?")
PARAM_TYPES = ("string", "float", "integer", "rgb", "bool", "texture", "spectrum",
               "point", "point3", "vector", "vector3", "normal")


# ---------------------------------------------------------------------------
# pbrt text front end
# ---------------------------------------------------------------------------


def tokenize(text: str) -> list[str]:
    stripped = []
    in_quote = False
    for ch in text:
        if ch == '"':
            in_quote = not in_quote
            stripped.append(ch)
        elif ch == "#" and not in_quote:
            stripped.append("\n")
            # `#` comments run to the end of the line; the newline keeps the
            # token boundaries intact and `in_quote` cannot span lines here.
            while stripped and stripped[-1] != "\n":
                stripped.pop()
            stripped.append("\n")
            in_quote = False
        else:
            stripped.append(ch)
    return TOKEN_RE.findall("".join(stripped))


def parse_numbers(token: str) -> list[float]:
    return [float(v) for v in NUMBER_RE.findall(token)]


def parse_string(token: str) -> str:
    return token[1:-1] if token.startswith('"') else token


def read_vector(tok, i, count):
    """Read `count` scalars: pbrt writes them bare (`Scale -1 1 1`) or bracketed."""
    values: list[float] = []
    if i < len(tok) and tok[i].startswith("["):
        return parse_numbers(tok[i]), i + 1
    while len(values) < count and i < len(tok):
        found = parse_numbers(tok[i])
        if not found or NUMBER_RE.sub("", tok[i]).strip():
            break
        values.extend(found)
        i += 1
    if len(values) != count:
        raise ValueError(f"expected {count} numbers near token {i}: {tok[i - 1:i + 1]}")
    return values, i


def is_param_key(token: str) -> bool:
    return token.startswith('"') and token[1:-1].startswith(PARAM_TYPES)


def is_type_token(token: str) -> bool:
    return token.startswith('"') and " " not in token[1:-1]


def mul(a, b):
    out = [0.0] * 16
    for r in range(4):
        for c in range(4):
            out[r * 4 + c] = sum(a[r * 4 + k] * b[k * 4 + c] for k in range(4))
    return out


def transform_point(p, m):
    x, y, z = p
    return (x * m[0] + y * m[4] + z * m[8] + m[12],
            x * m[1] + y * m[5] + z * m[9] + m[13],
            x * m[2] + y * m[6] + z * m[10] + m[14])


def transform_direction(p, m):
    x, y, z = p
    return (x * m[0] + y * m[4] + z * m[8],
            x * m[1] + y * m[5] + z * m[9],
            x * m[2] + y * m[6] + z * m[10])


def to_mmd(p):
    """3ds Max Z-up studio space -> MMD Y-up stage space, centred on the patio.

    The pbrt scene is authored Z up; this rotates it to MMD's Y-up stage and
    offsets the patio to the origin. The rotation is proper, so the authored
    winding survives (and `cutout_face` fixes any face whose winding disagrees
    with its normals).
    """
    x, y, z = p
    return (-x - PIVOT[0], z - PIVOT[1], y - PIVOT[2])


def to_mmd_direction(v):
    """Same rotation as `to_mmd`, without the patio offset (for normals)."""
    x, y, z = v
    return (-x, z, y)


def rotation(angle, axis):
    x, y, z = axis
    length = math.sqrt(x * x + y * y + z * z) or 1.0
    x, y, z = x / length, y / length, z / length
    radians = math.radians(angle)
    c, s = math.cos(radians), math.sin(radians)
    m = (c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s,
         y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s,
         z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c))
    return (m[0], m[1], m[2], 0.0,
            m[3], m[4], m[5], 0.0,
            m[6], m[7], m[8], 0.0,
            0.0, 0.0, 0.0, 1.0)


@dataclass
class TextureDef:
    name: str
    filename: str


@dataclass
class MaterialDef:
    name: str
    kind: str = "diffuse"
    reflectance: tuple[float, float, float] = (0.6, 0.6, 0.6)
    reflectance_texture: TextureDef | None = None
    # pbrt's `diffuse` material has no alpha input, but the San Miguel source
    # ships a separate leaf/flower mask next to most alpha-cut textures. The
    # importer uses it to bake the cutout into geometry (the path tracer and
    # MMD's fixed-function material have no alpha-test slot).
    alpha_texture: TextureDef | None = None
    eta: float = 1.5


@dataclass
class Instance:
    matrix: tuple
    material: str
    ply: Path


@dataclass
class Scene:
    textures: dict[str, TextureDef] = field(default_factory=dict)
    materials: dict[str, MaterialDef] = field(default_factory=dict)
    instances: list[Instance] = field(default_factory=list)
    missing: list[Path] = field(default_factory=list)


class PbrtLoader:
    """Minimal pbrt statement interpreter: geometry, materials and textures."""

    def __init__(self, root: Path):
        self.root = root
        self.scene = Scene()
        self.ctm = IDENTITY
        self.material = "__default__"
        self.stack: list[tuple] = []
        self.objects: dict[str, list[Instance]] = {}
        self.pending: list[Instance] = []
        self.capture: list[Instance] | None = None
        self.object_stack: list[tuple] = []
        self.scene.materials["__default__"] = MaterialDef(
            name="__default__", reflectance=(0.55, 0.53, 0.5))

    def load(self, relative: Path):
        path = self.root / relative
        if not path.is_file():
            raise FileNotFoundError(f"scene file not found: {path}")
        self._run(tokenize(path.read_text(errors="replace")))

    def _run(self, tok: list[str]):
        i = 0
        count = len(tok)
        while i < count:
            key = tok[i]
            i += 1
            if key == "Include":
                include = parse_string(tok[i])
                i += 1
                child = self.root / include
                if child.is_file():
                    self._run(tokenize(child.read_text(errors="replace")))
                else:
                    print(f"warning: missing include {child}", file=sys.stderr)
            elif key == "WorldBegin":
                self.ctm = IDENTITY
                self.material = "__default__"
            elif key == "AttributeBegin":
                self.stack.append((self.ctm, self.material))
            elif key == "AttributeEnd":
                if self.stack:
                    self.ctm, self.material = self.stack.pop()
            elif key == "Transform":
                self.ctm = tuple(parse_numbers(tok[i])); i += 1
            elif key == "ConcatTransform":
                self.ctm = mul(tuple(parse_numbers(tok[i])), self.ctm); i += 1
            elif key in ("Translate", "Scale"):
                values, i = read_vector(tok, i, 3)
                m = list(IDENTITY)
                if key == "Scale":
                    m[0], m[5], m[10] = values
                else:
                    m[12], m[13], m[14] = values
                self.ctm = mul(tuple(m), self.ctm)
            elif key == "Rotate":
                values, i = read_vector(tok, i, 4)
                self.ctm = mul(rotation(values[0], values[1:4]), self.ctm)
            elif key == "LookAt":
                _values, i = read_vector(tok, i, 9)
            elif key == "NamedMaterial":
                self.material = parse_string(tok[i]); i += 1
            elif key == "MakeNamedMaterial":
                name = parse_string(tok[i])
                params, i = self._params(tok, i + 1)
                self.scene.materials[name] = self._material_def(name, params)
            elif key == "Material":
                if is_type_token(tok[i]):
                    i += 1
                params, i = self._params(tok, i)
                self.scene.materials["__default__"] = self._material_def("__default__", params)
            elif key == "Texture":
                i = self._texture(tok, i)
            elif key == "Shape":
                i = self._shape(tok, i)
            elif key == "ObjectBegin":
                name = parse_string(tok[i]); i += 1
                self.object_stack.append((self.ctm, self.material, self.capture))
                self.objects[name] = []
                self.capture = self.objects[name]
                self.ctm, self.material = IDENTITY, "__default__"
            elif key == "ObjectEnd":
                self.ctm, self.material, self.capture = self.object_stack.pop()
            elif key == "ObjectInstance":
                name = parse_string(tok[i]); i += 1
                for instance in self.objects.get(name, ()):
                    self.pending.append(Instance(mul(instance.matrix, self.ctm),
                                                 instance.material, instance.ply))
            elif key == "CoordSysTransform" or key == "CoordSys":
                i += 1
            else:
                # Camera / Film / Sampler / Integrator / LightSource / ...: only
                # their typed parameter list matters, none of it is geometry.
                if is_type_token(tok[i]):
                    i += 1
                i = self._skip_params(tok, i)
        self.scene.instances.extend(self.pending)
        self.pending.clear()

    def _skip_params(self, tok, i):
        while i + 1 < len(tok) and is_param_key(tok[i]):
            i += 2
        return i

    def _params(self, tok, i):
        params = {}
        while i + 1 < len(tok) and is_param_key(tok[i]):
            name = tok[i][1:-1].split()[-1]
            value = tok[i + 1]
            if value.startswith("["):
                strings = re.findall(r'"([^"]*)"', value)
                params[name] = strings[0] if strings else parse_numbers(value)
            elif value.startswith('"'):
                params[name] = parse_string(value)
            else:
                numbers = parse_numbers(value)
                params[name] = numbers[0] if len(numbers) == 1 else numbers
            i += 2
        return params, i

    def _texture(self, tok, i):
        name = parse_string(tok[i])
        j = i + 1
        # pbrt v2/v3 spelling: Texture "name" "spectrum" "imagemap" params.
        for _ in range(2):
            if j < len(tok) and is_type_token(tok[j]) and not is_param_key(tok[j]):
                j += 1
        params, j = self._params(tok, j)
        filename = params.get("filename")
        if isinstance(filename, str):
            self.scene.textures[name] = TextureDef(name, filename)
        return j

    def _material_def(self, name, params):
        kind = str(params.get("type", "diffuse"))
        material = MaterialDef(name=name, kind=kind)
        # `diffusetransmission` petals and leaves carry their colour in
        # `transmittance`; treating it as albedo keeps them from falling back to
        # the flat 0.6 grey default, which read as pale washed-out blossoms.
        reflectance = params.get("reflectance")
        if reflectance is None and kind == "diffusetransmission":
            reflectance = params.get("transmittance")
        if isinstance(reflectance, str):
            texture = self.scene.textures.get(reflectance)
            if texture is None:
                print(f"warning: {name}: unknown texture {reflectance!r}", file=sys.stderr)
            material.reflectance_texture = texture
        elif isinstance(reflectance, list) and len(reflectance) >= 3:
            material.reflectance = (reflectance[0], reflectance[1], reflectance[2])
        eta = params.get("eta")
        if isinstance(eta, float):
            material.eta = eta
        alpha = params.get("alpha")
        if isinstance(alpha, str):
            material.alpha_texture = self.scene.textures.get(alpha)
        return material

    def _shape(self, tok, i):
        shape = parse_string(tok[i]) if is_type_token(tok[i]) else "trianglemesh"
        if is_type_token(tok[i]):
            i += 1
        params, i = self._params(tok, i)
        if shape != "plymesh":
            print(f"warning: unsupported shape {shape}", file=sys.stderr)
            return i
        filename = params.get("filename")
        if not isinstance(filename, str):
            return i
        path = self.root / filename
        if not path.is_file():
            self.scene.missing.append(path)
            return i
        instance = Instance(self.ctm, self.material, path)
        if self.capture is not None:
            self.capture.append(instance)
        else:
            self.pending.append(instance)
        return i


def resolve_alpha_textures(scene: Scene):
    """Attach the scene's unused leaf/flower mask textures to their materials.

    The pbrt materials are all `diffuse`, which has no `alpha` parameter, so the
    `*_Mask` / `*_alpha` imagemaps defined next to each leaf texture are never
    bound. They are nonetheless the intended card silhouettes; without them the
    importer would keep every leaf as a textured rectangle. Match them by the
    material name first (`Leave A_c_Alpha`) and by the reflectance filename stem
    (`FL17lef2_Mask`), and leave materials with neither untouched.
    """
    textures = sorted(scene.textures.values(), key=lambda texture: texture.name)
    for material in scene.materials.values():
        if material.alpha_texture is not None:
            continue
        diffuse = material.reflectance_texture
        diffuse_stem = Path(diffuse.filename).stem.lower() if diffuse else ""
        material_name = material.name.lower()
        best = None
        best_score = 0
        for texture in textures:
            name = texture.name.lower()
            file_stem = Path(texture.filename).stem.lower()
            if not any(tag in name or tag in file_stem
                       for tag in ("alpha", "alpah", "mask", "clip")):
                continue
            score = 0
            if diffuse_stem and (file_stem == diffuse_stem or
                                 file_stem.startswith(diffuse_stem + "_") or
                                 file_stem.startswith(diffuse_stem + "-")):
                score = max(score, 6)
            if diffuse_stem and diffuse_stem in name:
                score = max(score, 2)
            # The ivy leaves use `l37-upper` for colour and `l37-clip` for the
            # cutout; match that shared leading stem when the full stem differs.
            diffuse_prefix = diffuse_stem.split("-")[0]
            file_prefix = file_stem.split("-")[0]
            if (len(diffuse_prefix) >= 3 and diffuse_prefix == file_prefix and
                    diffuse_prefix != diffuse_stem):
                score = max(score, 4)
            if material_name and (name == material_name or
                                  name.startswith(material_name + "_") or
                                  name.startswith(material_name + " ")):
                score = max(score, 5)
            if score > best_score:
                best, best_score = texture, score
        material.alpha_texture = best


# ---------------------------------------------------------------------------
# PLY reader (binary only: that is what the scene ships)
# ---------------------------------------------------------------------------


@dataclass
class Mesh:
    positions: list[tuple]
    normals: list[tuple]
    uvs: list[tuple]
    faces: list[tuple]


_SCALAR = {
    "char": "b", "uchar": "B", "int8": "b", "uint8": "B",
    "short": "h", "ushort": "H", "int16": "h", "uint16": "H",
    "int": "i", "uint": "I", "int32": "i", "uint32": "I",
    "float": "f", "float32": "f", "double": "d", "float64": "d",
}

PLY_CACHE: dict[Path, Mesh] = {}


def read_ply(path: Path) -> Mesh | None:
    cached = PLY_CACHE.get(path)
    if cached is not None:
        return cached
    data = path.read_bytes()
    if not data.startswith(b"ply"):
        return None
    header_end = data.index(b"end_header")
    header_end = data.index(b"\n", header_end) + 1
    lines = data[:header_end].decode("ascii", "replace").splitlines()
    fmt = lines[1].split()[1]
    if fmt == "ascii":
        raise NotImplementedError(f"ascii PLY is not supported: {path}")
    endian = "<" if "little" in fmt else ">"
    elements = []
    for line in lines:
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "element":
            elements.append({"name": parts[1], "count": int(parts[2]), "props": []})
        elif parts[0] == "property" and elements:
            elements[-1]["props"].append(parts[1:])
    positions, normals, uvs, faces = [], [], [], []
    offset = header_end
    for element in elements:
        struct_props = [p for p in element["props"] if p[0] != "list"]
        list_props = [p for p in element["props"] if p[0] == "list"]
        layout = "".join(_SCALAR[p[0]] for p in struct_props)
        size = struct.calcsize(endian + layout)
        index = {p[1]: k for k, p in enumerate(struct_props)}
        if element["name"] == "vertex":
            unpack, unpack_from = struct.unpack_from, struct.unpack_from
            for _ in range(element["count"]):
                values = unpack_from(endian + layout, data, offset)
                offset += size
                positions.append((values[index["x"]], values[index["y"]], values[index["z"]]))
                if "nx" in index:
                    normals.append((values[index["nx"]], values[index["ny"]], values[index["nz"]]))
                if "u" in index:
                    uvs.append((values[index["u"]], values[index["v"]]))
                elif "s" in index:
                    uvs.append((values[index["s"]], values[index["t"]]))
        elif element["name"] == "face":
            head = _SCALAR[list_props[0][1]]
            item = _SCALAR[list_props[0][2]]
            head_size = struct.calcsize(head)
            item_size = struct.calcsize(item)
            unpack_head = struct.Struct(endian + head).unpack_from
            for _ in range(element["count"]):
                corners = unpack_head(data, offset)[0]
                offset += head_size
                values = struct.unpack_from(endian + item * corners, data, offset)
                offset += item_size * corners
                for k in range(1, corners - 1):
                    faces.append((values[0], values[k], values[k + 1]))
        else:
            offset += size * element["count"]
    mesh = Mesh(positions, normals, uvs, faces)
    PLY_CACHE[path] = mesh
    return mesh


# ---------------------------------------------------------------------------
# Camera frustum
# ---------------------------------------------------------------------------


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def normalize(a):
    length = math.sqrt(dot(a, a)) or 1.0
    return (a[0] / length, a[1] / length, a[2] / length)


def frustum_planes(aspect: float, margin: float = 1.15):
    eye = CAMERA_EYE
    forward = normalize(sub(CAMERA_TARGET, eye))
    right = normalize(cross(forward, (0.0, 1.0, 0.0)))
    up = cross(right, forward)
    half_v = math.atan(math.tan(math.radians(CAMERA_FOV) * 0.5) * margin)
    half_h = math.atan(math.tan(half_v) * aspect)
    tan_v, tan_h = math.tan(half_v), math.tan(half_h)
    planes = []
    for normal in (forward, (forward[0] * tan_v - up[0], forward[1] * tan_v - up[1],
                             forward[2] * tan_v - up[2]),
                   (forward[0] * tan_v + up[0], forward[1] * tan_v + up[1],
                    forward[2] * tan_v + up[2]),
                   (forward[0] * tan_h - right[0], forward[1] * tan_h - right[1],
                    forward[2] * tan_h - right[2]),
                   (forward[0] * tan_h + right[0], forward[1] * tan_h + right[1],
                    forward[2] * tan_h + right[2])):
        planes.append((normal, dot(normal, eye)))
    planes[0] = (forward, dot(forward, eye) - 4.0)
    return planes


def box_visible(bounds, planes) -> bool:
    lo, hi = bounds
    for normal, offset in planes:
        if all(normal[0] * x + normal[1] * y + normal[2] * z < offset
               for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])):
            return False
    return True


# ---------------------------------------------------------------------------
# .x writer
# ---------------------------------------------------------------------------


def fmt(value: float, digits: int) -> str:
    text = f"{value:.{digits}f}"
    return text.rstrip("0").rstrip(".") if "." in text else text


@dataclass
class XMaterial:
    albedo: tuple
    power: float
    specular: tuple
    emissive: tuple = (0.0, 0.0, 0.0)
    alpha: float = 1.0
    texture: str | None = None


def write_x(path: Path, vertices, faces, material_indices, materials: list[XMaterial]):
    lines = ["xof 0303txt 0032", "", "Mesh {", f"  {len(vertices)};"]
    for position, _normal, _uv in vertices:
        lines.append(f"  {fmt(position[0], 3)};{fmt(position[1], 3)};"
                     f"{fmt(position[2], 3)};,")
    lines.append(f"  {len(faces)};")
    for a, b, c in faces:
        lines.append(f"  3;{a},{b},{c};,")
    lines.append("  MeshNormals {")
    lines.append(f"    {len(vertices)};")
    for _position, normal, _uv in vertices:
        lines.append(f"    {fmt(normal[0], 3)};{fmt(normal[1], 3)};{fmt(normal[2], 3)};,")
    lines.append(f"    {len(faces)};")
    for a, b, c in faces:
        lines.append(f"    3;{a},{b},{c};,")
    lines.append("  }")
    lines.append("  MeshTextureCoords {")
    lines.append(f"    {len(vertices)};")
    for _position, _normal, uv in vertices:
        lines.append(f"    {fmt(uv[0], 4)};{fmt(uv[1], 4)};,")
    lines.append("  }")
    lines.append("  MeshMaterialList {")
    lines.append(f"    {len(materials)};")
    lines.append(f"    {len(faces)};")
    lines.append("    " + ",".join(str(m) for m in material_indices) + ";")
    for material in materials:
        lines.append("    Material {")
        lines.append(f"      {fmt(material.albedo[0], 4)};{fmt(material.albedo[1], 4)};"
                     f"{fmt(material.albedo[2], 4)};{fmt(material.alpha, 3)};;")
        lines.append(f"      {fmt(material.power, 3)};")
        lines.append("      " + ";".join(fmt(v, 5) for v in material.specular) + ";;")
        lines.append("      " + ";".join(fmt(v, 4) for v in material.emissive) + ";;")
        if material.texture:
            lines.append(f'      TextureFilename {{ "{material.texture}"; }}')
        lines.append("    }")
    lines.append("  }")
    lines.append("}")
    text = ("\r\n".join(lines) + "\r\n").encode("ascii")
    path.write_bytes(compress_x(text) if COMPRESS else text)


def compress_x(text: bytes) -> bytes:
    """Wrap an ASCII `.x` in MMD's MSZIP container (`xof 0303tzip0032`).

    MMD writes compressed accessories as a 16-byte header, a little-endian
    decompressed size, then 32 KiB blocks of `u16 unpacked, u16 packed, "CK"` plus
    a raw DEFLATE stream that may reference the previous 32 KiB of output. The
    runtime's `DecompressX` decodes exactly this layout, which keeps the checked-in
    scene a small fraction of its uncompressed text.
    """
    out = bytearray(b"xof 0303tzip0032")
    body = text[16:] if text[:4] == b"xof " else text
    out += struct.pack("<I", 16 + len(body))
    position = 0
    while position < len(body):
        chunk = body[position:position + 32768]
        history = body[max(0, position - 32768):position]
        compressor = zlib.compressobj(9, zlib.DEFLATED, -15, 9, 0, history)
        payload = compressor.compress(chunk) + compressor.flush()
        out += struct.pack("<HH", len(chunk), len(payload) + 2)
        out += b"CK" + payload
        position += len(chunk)
    return bytes(out)


def x_material(material: MaterialDef, texture: str | None) -> XMaterial:
    """Encode a pbrt material into the example's documented `.x` PBR mapping."""
    if material.kind == "dielectric":
        return XMaterial(albedo=(1.0, 1.0, 1.0), power=0.0,
                         specular=(0.0, (material.eta - 1.0) / 1.8, 0.0), alpha=0.6)
    albedo = (1.0, 1.0, 1.0) if texture else material.reflectance
    smoothness = 0.35 if material.kind == "coateddiffuse" else 0.0
    return XMaterial(albedo=albedo, power=smoothness * 64.0,
                     specular=(0.0, 0.0, (1.5 - 1.0) / 1.8), texture=texture)


# ---------------------------------------------------------------------------
# Import
# ---------------------------------------------------------------------------


def sanitize(name: str) -> str:
    stem = Path(name).name
    stem = re.sub(r"[^A-Za-z0-9._-]+", "_", stem).lower()
    if TEXTURE_FORMAT:
        stem = Path(stem).with_suffix("." + TEXTURE_FORMAT).name
    return stem


def flatten_alpha(image, mask=None):
    """Drop the cutout by filling it with the texture's own colour.

    Leaf, flower and ivy textures are alpha-cut cards: two thirds of their texels
    are background. The path tracer samples textures as RGB only, so keeping the
    background makes every card render as a rectangle. Compositing onto the mean
    colour of the opaque texels turns the background into foliage colour, which
    reads as a dense plant instead of a sheet.

    `mask` is the separate pbrt `*_Mask` / `*_alpha` imagemap when the colour
    texture has no alpha channel of its own; white is opaque.
    """
    from PIL import Image, ImageStat

    rgba = image.convert("RGBA")
    if mask is not None:
        alpha = mask.convert("L").resize(rgba.size, Image.Resampling.BILINEAR)
    else:
        alpha = rgba.getchannel("A")
    opaque = alpha.point(lambda value: 255 if value > 200 else 0)
    stats = ImageStat.Stat(rgba.convert("RGB"), mask=opaque)
    mean = (110, 120, 90)
    if stats.count and stats.count[0]:
        mean = tuple(int(round(c)) for c in stats.mean)
    background = Image.new("RGBA", rgba.size, mean + (255,))
    return Image.alpha_composite(background, rgba).convert("RGB")


def convert_texture(source: Path, destination: Path, size: int, mask: Path | None = None):
    if not source.is_file():
        raise FileNotFoundError(f"missing texture {source}")
    try:
        from PIL import Image
    except ImportError:  # pragma: no cover - Pillow ships with the dev runtime
        if source.suffix.lower() != destination.suffix.lower():
            raise
        shutil.copyfile(source, destination)
        return
    with Image.open(source) as image:
        image.load()
        mask_image = None
        if mask is not None and mask.is_file():
            with Image.open(mask) as opened:
                opened.load()
                mask_image = opened.convert("L")
        has_alpha = image.mode in ("RGBA", "LA") or (image.mode == "P" and
                                                     "transparency" in image.info)
        alpha_image = None
        if mask_image is not None:
            alpha_image = mask_image
            image = flatten_alpha(image, mask_image)
        elif has_alpha:
            alpha_image = image.convert("RGBA").getchannel("A")
            image = flatten_alpha(image)
        if max(image.size) > size:
            scale = size / float(max(image.size))
            image = image.resize((max(1, round(image.width * scale)),
                                  max(1, round(image.height * scale))), Image.LANCZOS)
        if alpha_image is not None:
            # Keep the cutout in the texture as well. The fixed-function path
            # alpha-tests at 1/255 and blends the 1..254 edge texels, while the
            # reference path tracer ignores alpha and sees the flattened
            # background colour instead of a pale sheet.
            alpha_image = alpha_image.resize(image.size, Image.Resampling.LANCZOS)
            image = image.convert("RGBA")
            image.putalpha(alpha_image)
        elif image.mode not in ("RGB", "L"):
            image = image.convert("RGB")
        if (destination.suffix.lower() in (".png",) and TEXTURE_COLORS and
                image.mode != "RGBA"):
            image = image.convert("RGB").quantize(colors=TEXTURE_COLORS,
                                                  method=Image.Quantize.MEDIANCUT,
                                                  dither=Image.Dither.FLOYDSTEINBERG)
        elif destination.suffix.lower() in (".jpg", ".jpeg"):
            image.convert("RGB").save(destination, quality=TEXTURE_QUALITY, optimize=True,
                                      progressive=True)
            return
        image.save(destination, optimize=True)


def fetch_scene(source: Path):
    """Download the courtyard package (scene, includes, PLY meshes, textures).

    Only the files this scene actually includes are fetched, so a bare checkout
    grows by the ~160 MB the courtyard needs instead of the whole 7 GB scene
    repository. Existing files are left alone, which makes the step resumable.
    """
    import concurrent.futures
    import urllib.parse
    import urllib.request

    root = source / Path(SCENE_FILE).parent
    scene_file = source / SCENE_FILE

    def download(relative: str):
        target = root / relative
        if target.is_file():
            return 0
        target.parent.mkdir(parents=True, exist_ok=True)
        url = RAW_BASE + urllib.parse.quote(relative)
        for _ in range(3):
            try:
                with urllib.request.urlopen(url, timeout=120) as response:
                    target.write_bytes(response.read())
                return target.stat().st_size
            except Exception:  # noqa: BLE001 - retried below
                continue
        raise RuntimeError(f"could not download {url}")

    if not scene_file.is_file():
        scene_file.parent.mkdir(parents=True, exist_ok=True)
        url = RAW_BASE + urllib.parse.quote(Path(SCENE_FILE).name)
        with urllib.request.urlopen(url, timeout=120) as response:
            scene_file.write_bytes(response.read())

    scene_text = scene_file.read_text(errors="replace")
    # Commented-out includes (the exporter keeps many, e.g. the extra tree
    # canopies) are not part of the scene and must not be fetched.
    active = "\n".join(line for line in scene_text.splitlines()
                       if not line.lstrip().startswith("#"))
    includes = re.findall(r'Include\s+"([^"]+)"', active)
    for include in includes:
        download(include)

    meshes, textures = set(), set()
    for include in includes:
        text = (root / include).read_text(errors="replace")
        meshes.update(re.findall(r'"([^"]+\.ply)"', text))
        textures.update(re.findall(r'"(textures/[^"]+)"', text))
    wanted = sorted(meshes) + sorted(textures)
    print(f"fetch: {len(wanted)} files from {RAW_BASE}")
    total = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
        for size in pool.map(download, wanted):
            total += size
    print(f"fetch: downloaded {total / 1e6:.1f} MB")


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", required=True, help="pbrt-v4-scenes checkout")
    parser.add_argument("--fetch", action="store_true",
                        help="download the missing scene files from pbrt-v4-scenes first")
    parser.add_argument("--out", default="res/examples/RayTracing", help="example directory")
    parser.add_argument("--texture-size", type=int, default=512)
    parser.add_argument("--max-triangles", type=int, default=0,
                        help="stop after N triangles (0 = keep everything visible)")
    parser.add_argument("--no-cull", action="store_true", help="disable frustum culling")
    parser.add_argument("--vegetation-triangles", type=int, default=VEGETATION_TRIANGLES,
                        help="triangle budget for imported plants and ivy (0 = all)")
    parser.add_argument("--no-furniture", action="store_true",
                        help="drop the courtyard cafe tables, chairs and tableware")
    parser.add_argument("--no-compress", action="store_true",
                        help="write plain text .x chunks instead of the MSZIP container")
    parser.add_argument("--no-cutout-cards", action="store_true",
                        help="keep texture alpha but skip the geometric card cutout; "
                             "faster, but the RGB-only path tracer sees card rectangles")
    parser.add_argument("--sun-direction", default=None,
                        help="main light travel direction, e.g. `-0.45,-1,0` (written "
                             "into the PMM light records and the .ray.txt sidecar)")
    parser.add_argument("--skip-pmm", action="store_true")
    parser.add_argument("--mds-rt-examples", default="out/build/mds_rt_examples.exe")
    parser.add_argument("--width", type=int, default=1600)
    parser.add_argument("--height", type=int, default=900)
    args = parser.parse_args(argv)

    global COMPRESS, SUN_DIRECTION, CUTOUT_CARDS
    COMPRESS = not args.no_compress
    CUTOUT_CARDS = not args.no_cutout_cards
    if args.sun_direction:
        values = tuple(float(v) for v in args.sun_direction.split(","))
        if len(values) != 3:
            raise SystemExit("--sun-direction needs three comma-separated numbers")
        SUN_DIRECTION = values

    source = Path(args.source)
    out = Path(args.out)
    asset_dir = out / "sanmiguel"
    texture_dir = asset_dir / "tex"
    asset_dir.mkdir(parents=True, exist_ok=True)
    texture_dir.mkdir(parents=True, exist_ok=True)
    # Textures are regenerated from the checkout, so stale formats must not linger
    # next to the new ones (the `.x` files reference them by bare name).
    for stale in texture_dir.iterdir():
        if stale.is_file() and stale.suffix.lower() in (".png", ".jpg", ".jpeg", ".bmp"):
            stale.unlink()

    scene_path = source / SCENE_FILE
    if args.fetch:
        fetch_scene(source)
    # pbrt resolves Include and shape paths against the scene file's directory.
    loader = PbrtLoader(scene_path.parent)
    loader.load(Path(scene_path.name))
    scene = loader.scene
    resolve_alpha_textures(scene)
    if scene.missing:
        print(f"warning: {len(scene.missing)} PLY files missing from the checkout",
              file=sys.stderr)
        for path in sorted(scene.missing)[:5]:
            print(f"  {path}", file=sys.stderr)

    drop = re.compile(DROP_MATERIAL_PATTERN)
    furniture = re.compile(FURNITURE_MATERIAL_PATTERN)
    architecture: list[Instance] = []
    vegetation: list[Instance] = []
    cafe: list[Instance] = []
    for instance in scene.instances:
        if instance.material not in scene.materials:
            continue
        if instance.material in DROP_MATERIALS or drop.match(instance.material):
            continue
        if furniture.match(instance.material):
            if not args.no_furniture:
                cafe.append(instance)
            continue
        if instance.ply.name.startswith(VEGETATION_PREFIXES):
            vegetation.append(instance)
        else:
            architecture.append(instance)
    vegetation = select_vegetation(vegetation, args.vegetation_triangles,
                                   None if args.no_cull
                                   else frustum_planes(args.width / float(args.height)))
    selected = architecture + vegetation + cafe
    print(f"scene: {len(scene.instances)} instances, {len(architecture)} architecture + "
          f"{len(vegetation)} vegetation + {len(cafe)} cafe kept after the material filter")

    # Textures for the materials that survived the filter.
    used_materials = sorted({instance.material for instance in selected})
    texture_map: dict[str, str] = {}
    missing_textures: list[str] = []
    for name in used_materials:
        material = scene.materials[name]
        texture = material.reflectance_texture
        if texture is None or texture.filename in texture_map:
            continue
        source_texture = scene_path.parent / texture.filename
        if not source_texture.is_file():
            missing_textures.append(texture.filename)
            continue
        mask = None
        if material.alpha_texture is not None:
            candidate = scene_path.parent / material.alpha_texture.filename
            if candidate.is_file():
                mask = candidate
        destination = texture_dir / sanitize(texture.filename)
        texture_map[texture.filename] = f"tex/{destination.name}"
        convert_texture(source_texture, destination, args.texture_size, mask)
    if texture_map:
        print(f"textures: {len(texture_map)} written to {texture_dir}")
    if missing_textures:
        print(f"warning: {len(missing_textures)} textures missing from the checkout; "
              "those materials fall back to their flat reflectance", file=sys.stderr)

    materials: list[XMaterial] = []
    material_ids: dict[tuple, int] = {}
    for name in used_materials:
        material = scene.materials[name]
        texture = material.reflectance_texture
        key = (name, texture.filename if texture else None)
        material_ids[key] = len(materials)
        materials.append(x_material(material, texture_map.get(texture.filename)
                                    if texture else None))

    for stale in asset_dir.glob("sanmiguel_*.x"):
        stale.unlink()

    planes = None if args.no_cull else frustum_planes(args.width / float(args.height))
    chunks: list[tuple[str, int]] = []
    vertices: list[tuple] = []
    faces: list[tuple[int, int, int]] = []
    face_materials: list[int] = []
    weld: dict[tuple, int] = {}
    chunk_material_ids: dict[int, int] = {}
    chunk_materials: list[XMaterial] = []
    triangles = 0
    cafe_instances = 0
    cafe_triangles = 0
    budget = args.max_triangles
    index = 0

    def flush():
        nonlocal vertices, faces, face_materials, weld, chunk_material_ids, chunk_materials, index
        if not faces:
            return
        name = f"sanmiguel_{index:02d}.x"
        write_x(asset_dir / name, vertices, faces, face_materials, chunk_materials)
        chunks.append((name, len(faces)))
        index += 1
        vertices, faces, face_materials, weld = [], [], [], {}
        chunk_material_ids, chunk_materials = {}, []

    for instance in selected:
        if budget and triangles >= budget:
            break
        mesh = read_ply(instance.ply)
        if mesh is None or not mesh.faces:
            continue
        matrix = instance.matrix
        positions = [to_mmd(transform_point(p, matrix)) for p in mesh.positions]
        normals = [to_mmd_direction(transform_direction(n, matrix)) for n in mesh.normals] \
            if mesh.normals else []
        uvs = [(u, 1.0 - v) for u, v in mesh.uvs] if mesh.uvs else []
        bounds_lo = (min(p[0] for p in positions), min(p[1] for p in positions),
                     min(p[2] for p in positions))
        bounds_hi = (max(p[0] for p in positions), max(p[1] for p in positions),
                     max(p[2] for p in positions))
        if furniture.match(instance.material):
            centre = [(bounds_lo[k] + bounds_hi[k]) * 0.5 for k in range(3)]
            if not all(PATIO_BOUNDS[0][k] <= centre[k] <= PATIO_BOUNDS[1][k] for k in range(3)):
                continue
            cafe_triangles += len(mesh.faces)
            cafe_instances += 1
        if planes is not None and not box_visible((bounds_lo, bounds_hi), planes):
            continue
        if faces and (len(faces) + len(mesh.faces) > CHUNK_FACES or
                      len(vertices) + len(mesh.positions) > CHUNK_VERTICES or
                      payload_values(len(vertices), len(faces)) > MAX_X_VALUES or
                      estimated_bytes(vertices, faces) > CHUNK_BYTES):
            flush()
        material = scene.materials[instance.material]
        texture = material.reflectance_texture
        key = (instance.material, texture.filename if texture else None)
        if material_ids[key] not in chunk_material_ids:
            chunk_material_ids[material_ids[key]] = len(chunk_materials)
            chunk_materials.append(materials[material_ids[key]])
        local_material = chunk_material_ids[material_ids[key]]
        local = [-1] * len(positions)
        grid = (alpha_grid_for(scene.materials[instance.material], scene_path.parent)
                if CUTOUT_CARDS else None)
        added = 0
        for face in mesh.faces:
            for tri in cutout_face(face, positions, normals, uvs, grid):
                corners = []
                for position, normal, uv in tri:
                    weld_key = (round(position[0], 3), round(position[1], 3),
                                round(position[2], 3), round(normal[0], 2), round(normal[1], 2),
                                round(normal[2], 2), round(uv[0], 4), round(uv[1], 4))
                    existing = weld.get(weld_key)
                    if existing is None:
                        existing = len(vertices)
                        weld[weld_key] = existing
                        vertices.append((position, normal, uv))
                    corners.append(existing)
                a, b, c = corners
                if a == b or b == c or a == c:
                    continue
                geometric = cross(sub(vertices[b][0], vertices[a][0]),
                                  sub(vertices[c][0], vertices[a][0]))
                if dot(geometric, tri[0][1]) < 0:
                    b, c = c, b
                faces.append((a, b, c))
                face_materials.append(local_material)
                added += 1
        triangles += added
        if (len(faces) >= MAX_X_FACES or len(vertices) >= MAX_X_VERTICES or
                payload_values(len(vertices), len(faces)) >= MAX_X_VALUES):
            flush()
    flush()
    if not chunks:
        print("error: nothing visible was imported", file=sys.stderr)
        return 1
    print(f"wrote {len(chunks)} .x chunks, {triangles} triangles: " +
          ", ".join(f"{name}({count})" for name, count in chunks))
    print(f"cafe furniture: {cafe_instances} instances on the patio, "
          f"{cafe_triangles} triangles")

    write_manifest(out, chunks, args)
    if not args.skip_pmm:
        tool = Path(args.mds_rt_examples)
        if tool.is_file():
            subprocess.run([str(tool), str(out / f"{SCENE_STEM}.rtscene"),
                            str(out / f"{SCENE_STEM}.pmm")], check=True)
            patch_light(out / f"{SCENE_STEM}.pmm")
        else:
            print(f"note: {tool} not found; run mds_rt_examples manually")

    total = sum(path.stat().st_size for path in asset_dir.rglob("*") if path.is_file())
    print(f"asset size: {total / 1e6:.1f} MB")
    return 0


def estimated_bytes(vertices, faces) -> int:
    return len(vertices) * 86 + len(faces) * 15


def payload_values(vertices: int, faces: int) -> int:
    """Values in one `Mesh` node: three floats per vertex, four per face."""
    return vertices * 3 + faces * 4


#: pbrt's tree canopies, ivy and a few blossoms are alpha-cut cards, and neither
#: MMD `.x` nor the reference path tracer has an alpha-test slot. The importer
#: therefore bakes the cutout into geometry: every card-sized face is subdivided
#: and the sub-triangles whose texel is transparent are dropped. Four steps per
#: side keeps leaf silhouettes readable while staying far below the cost of the
#: surrounding architecture. The mask comes from the separate `*_Mask` / `*_alpha`
#: imagemap when the material has one, otherwise from the colour texture alpha.
CARD_SUBDIVISION = 4
CARD_ALPHA_CUTOFF = 0.5
CARD_SPAN = 0.3
ALPHA_GRID = 128
#: `--no-cutout-cards` keeps the alpha channel in the textures but skips the
#: geometric cut. The raster Ray-MMD and fixed-function paths still clip/blend
#: correctly; only the CPU/GPU path tracer, which samples RGB only, sees the
#: flattened card background instead of a leaf silhouette.
CUTOUT_CARDS = True

_ALPHA_GRIDS: dict[tuple[Path, bool], tuple | None] = {}


def alpha_grid_for(material: MaterialDef, scene_root: Path):
    """Return the cutout grid of a material, or None when it is opaque.

    The separate `*_Mask` / `*_alpha` imagemap is white where the card is
    opaque. The colour texture's own alpha channel is the fallback for the few
    materials that ship one; `None` only when neither exists.
    """
    mask_texture = material.alpha_texture
    masked = (mask_texture is not None and
              (scene_root / mask_texture.filename).is_file())
    texture = mask_texture if masked else material.reflectance_texture
    if texture is None:
        return None
    path = scene_root / texture.filename
    key = (path, masked)
    if key in _ALPHA_GRIDS:
        return _ALPHA_GRIDS[key]
    grid = None
    try:
        from PIL import Image

        with Image.open(path) as image:
            image.load()
            if masked:
                alpha = image.convert("L")
            elif image.mode in ("RGBA", "LA") or (image.mode == "P" and
                                                  "transparency" in image.info):
                alpha = image.convert("RGBA").getchannel("A")
            else:
                alpha = None
            if alpha is not None:
                alpha = alpha.resize((ALPHA_GRID, ALPHA_GRID),
                                     Image.Resampling.BILINEAR)
                grid = alpha.point(
                    lambda value: 255 if value > CARD_ALPHA_CUTOFF * 255 else 0).tobytes()
    except Exception:  # noqa: BLE001 - a missing decoder disables the cutout only
        grid = None
    _ALPHA_GRIDS[key] = grid
    return grid


def alpha_at(grid, u: float, v: float) -> bool:
    x = min(ALPHA_GRID - 1, max(0, int((u % 1.0) * ALPHA_GRID)))
    y = min(ALPHA_GRID - 1, max(0, int((v % 1.0) * ALPHA_GRID)))
    return bool(grid[y * ALPHA_GRID + x])


def cutout_face(face, positions, normals, uvs, grid):
    """Split a card into sub-triangles and drop the transparent ones."""
    corners = []
    for index in face:
        corners.append((positions[index],
                        normals[index] if normals else (0.0, 1.0, 0.0),
                        uvs[index] if uvs else (0.0, 0.0)))
    if grid is None:
        return [corners]
    span_u = max(c[2][0] for c in corners) - min(c[2][0] for c in corners)
    span_v = max(c[2][1] for c in corners) - min(c[2][1] for c in corners)
    steps = CARD_SUBDIVISION if max(span_u, span_v) > CARD_SPAN else 1

    def point(x: int, y: int):
        weights = (1.0 - (x + y) / steps, x / steps, y / steps)
        position = tuple(sum(weight * corners[k][0][axis] for k, weight in enumerate(weights))
                         for axis in range(3))
        normal = tuple(sum(weight * corners[k][1][axis] for k, weight in enumerate(weights))
                       for axis in range(3))
        uv = tuple(sum(weight * corners[k][2][axis] for k, weight in enumerate(weights))
                   for axis in range(2))
        return (position, normal, uv)

    result = []

    def cell(a, b, c):
        points = [point(*a), point(*b), point(*c)]
        centre_u = sum(p[2][0] for p in points) / 3.0
        centre_v = sum(p[2][1] for p in points) / 3.0
        if alpha_at(grid, centre_u, centre_v):
            result.append(points)

    for i in range(steps):
        for j in range(steps - i):
            cell((i, j), (i + 1, j), (i, j + 1))
            if i + j <= steps - 2:
                cell((i + 1, j), (i + 1, j + 1), (i, j + 1))
    return result


def select_vegetation(instances, budget: int, planes):
    """Keep whole visible plants, nearest first, within a triangle budget.

    The pbrt vegetation is instanced per leaf cluster (31k instances for 53
    species spread over the whole hacienda), so a flat per-instance budget keeps
    fragments behind the camera and half-plants in front of it. Instances are
    clustered by position instead: each cluster is one plant, ranked by whether
    it can be seen from the still camera and then by distance, and only whole
    clusters are kept.
    """
    if budget <= 0:
        return instances
    clusters = []  # dict(center, faces, lo, hi, members)
    for instance in instances:
        mesh = read_ply(instance.ply)
        if mesh is None or not mesh.faces:
            continue
        center = [sum(p[k] for p in mesh.positions) / len(mesh.positions) for k in range(3)]
        world = to_mmd(transform_point(center, instance.matrix))
        corners = [to_mmd(transform_point(p, instance.matrix)) for p in mesh.positions[:64]]
        lo = [min(c[k] for c in corners) for k in range(3)]
        hi = [max(c[k] for c in corners) for k in range(3)]
        for k in range(3):
            lo[k] = min(lo[k], world[k])
            hi[k] = max(hi[k], world[k])
        faces = len(mesh.faces)
        for cluster in clusters:
            dx = world[0] - cluster["center"][0]
            dy = world[1] - cluster["center"][1]
            dz = world[2] - cluster["center"][2]
            if dx * dx + dy * dy + dz * dz <= VEGETATION_CLUSTER_RADIUS ** 2:
                cluster["faces"] += faces
                cluster["members"].append(instance)
                for c in range(3):
                    cluster["lo"][c] = min(cluster["lo"][c], lo[c])
                    cluster["hi"][c] = max(cluster["hi"][c], hi[c])
                break
        else:
            clusters.append({"center": world, "faces": faces, "lo": lo, "hi": hi,
                             "members": [instance]})

    distance_ranked = []
    for cluster in clusters:
        if planes is not None and not box_visible((cluster["lo"], cluster["hi"]), planes):
            continue
        offset = sub(cluster["center"], CAMERA_EYE)
        distance_ranked.append((dot(offset, offset), cluster))
    distance_ranked.sort(key=lambda item: item[0])

    kept, used = [], 0
    for _distance, cluster in distance_ranked:
        if used + cluster["faces"] > budget and kept:
            continue
        kept.append(cluster)
        used += cluster["faces"]
    members = {id(instance) for cluster in kept for instance in cluster["members"]}
    print(f"vegetation: {len(clusters)} plants, keeping {len(kept)} of the "
          f"{len(distance_ranked)} visible, {used} triangles (budget {budget})")
    return [instance for instance in instances if id(instance) in members]


#: MMD writes a fresh document with the stock light: colour (0.602, 0.602, 0.602)
#: and travel direction (-0.5, -1.0, 0.5), stored twice as six little-endian
#: floats (RGB + direction). `code/tools/analyze/aim_cornell_mainlight.py` patches the same pair.
DEFAULT_LIGHT = (0.602, 0.602, 0.602, -0.5, -1.0, 0.5)


def patch_light(path: Path):
    """Aim the MMD main light stored in the PMM at the patio.

    The reference path takes the sun *direction* from the document light state
    (only its intensity comes from the sidecar), so the direction has to live in
    the PMM itself. The light key and the live light state are patched together.
    """
    data = bytearray(path.read_bytes())
    travel = normalize(SUN_DIRECTION)
    records = []
    for offset in range(len(data) - 23):
        values = struct.unpack_from("<6f", data, offset)
        if all(abs(v - d) <= 1e-5 for v, d in zip(values, DEFAULT_LIGHT)):
            records.append(offset)
    if len(records) != 2:
        print(f"warning: expected 2 MMD light records in {path.name}, "
              f"found {len(records)}; leaving the main light untouched", file=sys.stderr)
        return
    for offset in records:
        struct.pack_into("<6f", data, offset, *SUN_COLOR, *travel)
    path.write_bytes(data)


def write_manifest(out: Path, chunks, args):
    camera = (f"camera eye=0,0,0 target=0,0,0 "
              f"distance={fmt(CAMERA_DISTANCE, 3)} fov={CAMERA_FOV}")
    lines = [
        "# San Miguel courtyard, imported from mmp/pbrt-v4-scenes.",
        "# Regenerate with code/tools/build/gen_sanmiguel_example.py.",
        camera,
    ]
    lines += [f"accessory file=sanmiguel/{name} pos=0,0,0 scale={ACCESSORY_SCALE}"
              for name, _count in chunks]
    (out / f"{SCENE_STEM}.rtscene").write_text("\n".join(lines) + "\n", encoding="utf-8")

    ray = [
        "# San Miguel courtyard: late-afternoon sun across the patio, blue sky fill.",
        f"rt_camera_eye = {fmt(CAMERA_EYE[0], 4)}, {fmt(CAMERA_EYE[1], 4)}, {fmt(CAMERA_EYE[2], 4)}",
        f"rt_camera_target = {fmt(CAMERA_TARGET[0], 4)}, {fmt(CAMERA_TARGET[1], 4)}, "
        f"{fmt(CAMERA_TARGET[2], 4)}",
        f"rt_camera_fov = {CAMERA_FOV}",
        "sun_direction = " + ", ".join(fmt(v, 4) for v in SUN_DIRECTION),
        "sun_color = " + ", ".join(fmt(v, 3) for v in SUN_COLOR),
        f"sun_intensity = {SUN_INTENSITY}",
        "sky_zenith_color = " + ", ".join(fmt(v, 3) for v in SKY_ZENITH),
        "sky_horizon_color = " + ", ".join(fmt(v, 3) for v in SKY_HORIZON),
        "sky_ground_color = " + ", ".join(fmt(v, 3) for v in SKY_GROUND),
        f"ibl_intensity = {IBL_INTENSITY}",
        f"exposure = {EXPOSURE}",
        "tonemap_operator = aces",
    ]
    (out / f"{SCENE_STEM}.ray.txt").write_text("\n".join(ray) + "\n", encoding="utf-8")


if __name__ == "__main__":
    sys.exit(main())
