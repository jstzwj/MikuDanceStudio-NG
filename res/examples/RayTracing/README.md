# Ray tracing examples

Three PMM scene families reproducing the reference stills of
[`Timroo/RayTracing-unity`](https://github.com/Timroo/RayTracing-unity). The
Cornell box ships in two lighting variants, with and without the MMD main light:

| Scene | Reference | Contents |
|---|---|---|
| `01_sphere_grid.pmm` | `OpaqueTest.unity` | strict Unity world layout: 14x14 room, three 10x10x10 step blocks, 15x15 emissive ceiling, exact camera/FOV 60, smoothness/metallic/IOR rows |
| `02_glass_orbs.pmm` | `GlassTest.unity` | large ceiling light, RoughnessTest / IORTest / AbsorptionTest rows, colored glass orbs over emissive pads, transparent RGB glass slabs on the floor |
| `03_cornell_box.pmm` | `CornellBox.unity` | red/green Cornell box in a forest HDRI, single-quad ceiling light (NEE), glass teapot/spheres/rod; **no main directional light** |
| `03_cornell_box_mainlight.pmm` | `CornellBox.unity` | same box; the MMD main light is aimed through the front opening (warm low sun), ceiling panel dimmed and forest HDRI fills the shade |

Each `.pmm` references the `.x` accessories in this same directory by bare file
name, so the whole folder is relocatable. Open any `.pmm` in the editor to
preview it, or render it with the offline path tracer:

```
out/build/mds_rt_render res/examples/RayTracing/01_sphere_grid.pmm out.png \
    --width 960 --height 540 --samples 256
```

The rendered stills `01_sphere_grid.png`, `02_glass_orbs.png` and
`03_cornell_box.png` are checked in for comparison.

## Cornell lighting variants

The Cornell box ships in two versions so the reference lighting and the MMD main
light can be compared without editing the scene:

| Scene | Main light | Key light |
|---|---|---|
| `03_cornell_box.pmm` | off (`sun_intensity = 0`) | ceiling panel `rt_emission_scale = 1.0`, forest IBL `0.35` |
| `03_cornell_box_mainlight.pmm` | MMD main light through the opening (`sun_intensity = 3.4`) | ceiling panel `0.20`, forest IBL `0.30`, exposure `0.80` |

The main-light version is generated from the default PMM by
`code/tools/analyze/aim_cornell_mainlight.py`, which patches both the light key and the live
light state (MMD stores the light twice) to a warm, low front-right direction.
Its sidecar is checked in as `03_cornell_box_mainlight.ray.txt`; keep the sun,
panel and exposure values there together with the PMM so the editor preview and
`mds_rt_render` agree. The default `03_cornell_box.pmm` is the no-main-light
version and remains the reference for the checked-in still.

Both scenes use the raw progressive film for reference comparisons. The
integrator samples paths between diffuse surfaces and the solar disk through
ideal glass and mirrors. It also evaluates the light at both reflection and
transmission endpoints of ideal glass.

## Source of truth

`code/tools/build/gen_rt_examples.py` generates every `.x`, `checker.png`, `.rtscene`
manifest and the base `.ray.txt` sidecars here. `mds_rt_examples` turns a
`.rtscene` manifest into the `.pmm`:

```
python code/tools/build/gen_rt_examples.py
out/build/mds_rt_examples res/examples/RayTracing/01_sphere_grid.rtscene \
    res/examples/RayTracing/01_sphere_grid.pmm
```

The main-light Cornell variant is generated separately by
`code/tools/analyze/aim_cornell_mainlight.py`; its checked-in `.ray.txt` carries the matching
sun, panel and exposure values.

The teapot mesh is derived from the public-domain Utah teapot OBJ
(`alecjacobson/common-3d-test-models`), tessellated into the text X format.

## Material conventions

MMD `.x` materials have no PBR roughness/metallic/IOR channels, so the generator
uses a small, documented encoding that `mds_rt_render` decodes:

| `.x` field | Meaning for the path tracer |
|---|---|
| `faceColor` | albedo and coverage; on a non-additive accessory, authored alpha < 0.99 with positive packed IOR or absorption channel marks glass |
| `power` | `smoothness * 128` (glass: `1 - roughness * 512`) |
| `specular.r/g` (opaque) | metallic amount |
| `specular.b` (opaque) | `(ior - 1) / 1.8` |
| `specular.g` (glass) | `(ior - 1) / 1.8` |
| `specular.b` (glass) | extinction coefficient / 20 |

The sphere grid follows `OpaqueTest.unity`: the near row is
`Smoothness1..5`, the middle row `Matallic1..5` and the far row `IOR1..5`,
all white. The far row sweeps the opaque dielectric IOR from 1.0 to 2.8, which
drives the Fresnel F0 used by the specular lobe (the Unity `_Metallic 0.5`
value would wash that out, so the row is authored as a dielectric).

The raster Ray-MMD preview now decodes the same encoding for X accessories:
`ray_scene_bridge` undoes the importer's 0.1 colour scale, derives metalness
from the specular channel, and marks low-alpha accessories as glass. Quad
winding is authored to match the supplied normals so the room interior survives
the raster back-face culling. Use `mds_rt_render --raster` to reproduce the
editor preview offline. Metal spheres use gold/copper/chrome tints so they read
as metal under the editor's flat IBL as well as in the path-traced stills.

The glass scene uses a light grey checker (`checker_light.png`) to match the
reference room tone; the frosted row also scatters diffusely (probability grows
with roughness) so rough spheres render milky instead of clear.

## GPU rendering

`mds_rt_render --gpu` renders the same converted scene through the
VK_KHR_ray_query compute path tracer (`ray_pt_passes.hpp`). Add
`--gpu-software` to require Mesa Lavapipe:

```
out/build/mds_rt_render res/examples/RayTracing/03_cornell_box.pmm out.png \
    --gpu-software --width 640 --height 360 --samples 64
```

By default the reference follows glass reflection and refraction on its sampled
paths. For shadow comparisons, pass `--legacy-glass-shadows` for straight tint
or `--refracted-glass-shadows` for Fresnel and estimated optical thickness.
These optional approximations can brighten the geometric shadow.

The GPU pass currently samples checkerboards procedurally and has no texture or
normal-map sampling, so textured walls show a checker approximation instead of
the PNG texture.

> **Validation status:** the GPU pass is experimental. It runs on Mesa Lavapipe,
> but the driver intermittently returns empty TLAS traversals for this pass, so
> the checked-in stills above are rendered with the CPU path tracer (the
> verified reference implementation).

## Scene manifests

`.rtscene` is a line-oriented text manifest:

```
camera eye=0,0,0 target=0,0,0 distance=-22 fov=40
accessory file=room_checker.x pos=0,0,0 scale=0.1
```

`scale = 0.1` makes one `.x` unit equal one MMD world unit (accessories are
scaled by 10 internally). `.ray.txt` holds the path tracer environment
(`sun_*`, `sky_*`, `ibl_intensity`, `exposure`, `rt_env_map`) plus the explicit
still camera (`rt_camera_eye`, `rt_camera_target`, `rt_camera_fov`); the PMM
camera itself keeps the editor preview.

The Cornell scene frames the box from outside and lights it with the forest HDRI
shipped in `env/forest.hdr` (downsampled from
`herkulessaulen_4k.hdr` via `code/tools/build/shrink_env_hdr.py`): a white outer shell
makes the box a physical object in the environment, the ceiling panel provides
the interior key light, and the walls/glass use the Unity material values
(`_Color`, `_IOR`, `_ExtinctionCoefficient`).
