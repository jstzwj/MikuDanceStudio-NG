# Ray tracing path tracer

This document describes the portable Monte-Carlo path tracer added for the
RayTracing-unity scene reproductions, and records how the reference
implementation works so the GPU implementation can stay faithful.

## Wavelength sampling

Configure the reference renderer with `-DMDS_RT_SPECTRAL_MODE=HERO` and rebuild.
The same option controls the CPU library, GPU compute and ray-query shaders, the
editor viewport, still exports and `mds_rt_render`.

| CMake value | Per camera sample |
| --- | --- |
| `RGB` | One RGB path, with the material's constant index of refraction. |
| `SINGLE` | One wavelength band per path. |
| `HERO` (default) | Three bands sampled from the sensor-response distribution share intersections. At dispersive glass only the hero continues, with its subsequent contribution weighted by three. |
| `FULL` | Trace all 48 bands for the same camera ray and average their sensor contributions. The wavelength integral is deterministic for a fixed set of geometric samples. |

All spectral modes use the same 48 midpoint bands from 380 to 780 nm. Linear
sRGB material colours map to smooth, bounded reflectance spectra. Light spectra
use D65 as the white reference. The CIE 1931 observer projects spectral energy
to signed linear sRGB before accumulation, exposure and tonemapping. An
unfiltered visible RGB emitter or background can be integrated analytically.
HERO allocates 384 equal-probability slots to the 48 bands in proportion to
the length of their linear sRGB sensor vectors, with at least one slot per band.
Each packet samples three points spaced one third apart in that distribution.
The film weights each band by the inverse of its actual sampling probability.
Each pixel visits every hero slot in 384 camera samples, including across viewport
refinements. SINGLE visits each band once in 48 samples. FULL traces 48 paths
per camera sample.

PMM materials contain RGB values and a single IOR. Their spectra are reconstructed.
Transmissive .x accessories use a two-term Cauchy fit with an assumed Abbe number
of 58; a native `RtMaterial` can specify its own `abbeNumber` (zero for constant
IOR). The spectral reference integrates this discrete material and sensor model.

## Editor reference renderer

Under **Preferences > Rendering > Render path**, choose **RayTracing (CPU)** for
the portable reference or **RayTracing (GPU)** for the GPU path tracer. Both
consume the same posed PMM, camera, materials, textures, lights and export
settings. Projects opened with the previous RayTracing preference retain the CPU
reference. `MDS_RENDER_PATH=raytracing-cpu` and `raytracing-gpu` select the two
paths for automated rendering. The original `raytracing` value selects CPU.

| Presentation backend | GPU intersection implementation |
| --- | --- |
| DX12 | DXR 1.1 inline ray queries with BLAS/TLAS on supported devices, otherwise a compute shader traverses a triangle BVH. Older shader models use the D3D11 compute device. |
| Vulkan | Inline ray queries when the device exposes acceleration structures and ray queries, otherwise Vulkan compute traverses the same scene. |
| DX11 on Windows | A hardware D3D11 feature-level 11.0 compute device traces the scene. |

The portable Qt editor exposes DX11, DX12 and Vulkan on Windows when built with
those backends. Its build disables the DX9 adapter, and its device factory has
no DX9 window presenter. The `dx9` case in `rt_gpu_reference_test` exercises the
D3D11 compute fallback and checks the pixels read back from that device.

The GPU worker owns its device independently of the window. It traces small tiles,
accumulates linear radiance over bounded sample batches and returns straight RGBA
to the viewport or export. An empty scene uses compute for its background. The
`reference_executor` column in `MDS_FRAME_TIMINGS` records the selected executor. The DX12 build uses DXC to
embed both DXIL variants. Vulkan builds embed the corresponding SPIR-V. Shader
execution and floating-point rounding can produce differences from the CPU
reference. Native Metal tracing is outside the current implementation.

Reference previews accumulate independent samples at native resolution before
exposure, tonemapping and sRGB conversion. CPU starts with four samples per
pixel and GPU with one. Both add four per update while the traced view is
unchanged, including playback of a static pose. Camera, geometry, material,
lighting, configuration or viewport-size changes start a new film. The timing
CSV records the displayed sample count in `reference_spp`. The FP32 film stops
at 16,777,216 samples per pixel, the largest consecutive integer weight it can
represent exactly. PNG stills and sequence exports use 64 samples per pixel, seed 1 and compensated Russian roulette. To increase export quality, set
`rt_reference_samples = 512` in the project's sibling `.ray.txt` or selected
Ray config. Use the same dimensions, project, camera mode and frame for A/B.
The editor honors environment and emission settings from the sidecar. Only the
standalone CLI uses its still-camera overrides.

The reference covers scene geometry, base textures, direct and indirect lighting,
reflection, refraction and emissive geometry. MMD toon ramps, outlines, sphere
maps, custom MME effects, background media and editor guides are outside its
material model. PNGs apply exposure, ACES and sRGB encoding. A reference render
with a `.pfm` output path stores signed, unexposed linear RGB in 32-bit floats.
Use the linear film to compare energy or compute a mean across seeds.

For comparisons with older renders, the CLI accepts `--legacy-glass-shadows`
(straight tint) or `--refracted-glass-shadows` (straight visibility with
Fresnel and estimated optical thickness). Both diagnostics add an approximate
direct connection through glass. Omit these flags for ground-truth measurements.

## Surface transport and validation

The CPU, compute and inline ray-query paths all compile the same scattering and
transport code in `reference_bsdf.hlsli` and `reference_transport.hlsli`.
The expectation being estimated is camera radiance for the imported triangle
scene, its discrete spectra and the following material model.

* Opaque materials use a convex mixture of Lambertian diffuse, dielectric GGX
  reflection and tinted conductor GGX reflection. The fractions are
  `(1-metallic)*(1-smoothness)`, `(1-metallic)*smoothness` and `metallic`.
  Authored vertex normals are barycentrically interpolated and stored unflipped;
  transport uses that shading normal consistently for sampling, evaluation and
  projected area, while the geometric winding normal only stands in when a mesh
  carries no usable normals and alone decides which side of a one-sided emitter
  is luminous.
* Rough surfaces sample isotropic GGX visible normals with separable Smith
  masking. Glass uses exact unpolarized dielectric Fresnel, Snell refraction
  and the squared incident/transmitted IOR ratio for camera radiance. Roughness
  below 0.01 selects the ideal specular limit. Absorption follows Beer-Lambert
  along actual path segments in homogeneous glass.
* A sample on an emitting triangle and a BSDF continuation use matching
  solid-angle PDFs and balance-heuristic MIS. Rectangle lights enter the same
  geometry table. The sun samples its angular disk and can be hit by a bounce.
  A zero angular radius selects a directional delta light. With this setting,
  specular chains ending at the sun (including ideal glass caustics) are
  inaccessible to the unidirectional estimator. Use a finite angular radius to
  include those paths in a reference image. HDR sky maps are
  sampled on escape with their authored radiance. Dielectric interfaces block
  a direct connection and participate through BSDF paths.
* The reference film accumulates signed linear radiance. From the third
  scattering event onward Russian roulette compensates survivors and limits
  survival to 0.95, including in closed mirror rooms. Explicit CLI
  `--bounces N` requests a truncated diagnostic with N opaque and N+2 glass
  events. The editor and default CLI use roulette.
* The medium model assumes glass solids in air with consistently oriented
  boundaries. Nested media, participating volumes and measured conductor
  optical constants are outside this model. An open PMM effect mesh imported
  as glass can therefore behave differently from an artist's intended beam.
  Finite precision, ray-origin offsets, 48-band quadrature and the imported
  material approximations limit comparisons to a physical object.

The regression suite compares the unexposed film with analytic radiance for a
plane dielectric interface, a rough white conductor, an HDR environment and a
closed emitting Lambertian box. A finite area emitter behind rough glass also
checks transmission MIS against independent numerical quadrature.

The sampling and radiance conventions follow [Heitz's GGX visible-normal sampler](https://jcgt.org/published/0007/04/01/),
[PBRT's dielectric model](https://pbr-book.org/4ed/Reflection_Models/Dielectric_BSDF)
and [PBRT's path integrator](https://pbr-book.org/4ed/Light_Transport_I_Surface_Reflection/A_Better_Path_Tracer).

`tools/rt_render.cpp` converts a PMM scene through the shared editor pipeline:

```
PMM -> EditorSession -> SceneFrameProducer::ExtractScene -> SceneRenderList
    -> world-space triangles + materials/textures + camera -> rt::RenderRtScene
```

The converter maps MMD material data to the path-tracer material:

| Source | Path-tracer field |
|---|---|
| authored accessory diffuse (stored in ambient), or posed model diffuse RGB | albedo |
| accessory emissive RGB | emission, with a default multiplier of 1 |
| `shininess / 64` | smoothness |
| authored accessory specular red | metallic |
| accessory diffuse alpha < 0.99 | dielectric, `transmission = 1` |
| accessory dielectric `specular.g * 1.8 + 1` | IOR (glass) |
| accessory opaque `specular.b * 1.8 + 1` | IOR (dielectric F0) |
| `1 - shininess / 128` | dielectric roughness |

The example assets follow a small authoring convention so a single text `.x`
file carries the full material: `power = smoothness * 128`; for opaque
surfaces `specular.r/g` hold the metallic value and `specular.b` encodes
`(ior - 1) / 1.8`; for glass `specular.g` encodes the IOR and `specular.b`
the extinction coefficient / 20. This is documented in `Example/RayTracing/README.md`.

## Camera

MMD camera keys store the orbit target in `eye`, the orientation in `target`
(PMM v1 layout), and the eye offset in `distance`. Offline stills therefore use
an explicit `rt_camera_eye` / `rt_camera_target` / `rt_camera_fov` block in the
scene `.ray.txt`; the PMM camera still drives the editor preview.

## Commands

```
python tools/gen_rt_examples.py
out/build/mds_rt_examples Example/RayTracing/01_sphere_grid.rtscene Example/RayTracing/01_sphere_grid.pmm
out/build/mds_rt_render Example/RayTracing/01_sphere_grid.pmm Example/RayTracing/01_sphere_grid.png \
    --width 960 --height 540 --samples 256
```

`mds_rt_render` options: `--width`, `--height`, `--samples`, `--seed`,
`--threads`, `--bounces`, `--exposure`, `--gpu`, `--gpu-software`, `--raster`.
`--gpu` uses the editor's GPU reference integrator, requesting Vulkan with
ray queries or compute BVH traversal. Use `--gpu-software` to require a
software Vulkan device such as Lavapipe.
`--raster` renders the editor's Ray-MMD RenderGraph path through the portable
RHI and is useful for checking what the viewport shows.

Sidecar keys read by the offline renderer (in addition to the shared
`RayConfig` keys):

| Key | Effect |
|---|---|
| `rt_camera_eye` | still camera position |
| `rt_camera_target` | still camera look-at point |
| `rt_camera_up` | still camera up vector (default `0,1,0`) |
| `rt_camera_fov` | vertical field of view in degrees |
| `rt_emission_scale` | multiplier applied to every emissive material |
| `rt_env_map` | equirectangular Radiance `.hdr` used as IBL and background |
| `rt_env_intensity` | multiplier for the environment map (also sky intensity) |

The checked-in stills are `Example/RayTracing/*.png` (800x450, 128 spp,
`--bounces 6`). Tests: `ctest -R "rt_"` runs `rt_path_tracer` (unit, portable)
and `rt_render_example` (Windows end-to-end PMM -> PNG).

## GPU path tracer (VK_KHR_ray_query)

The same shading model is available on the GPU for RT-capable hardware and
Mesa Lavapipe:

| File | Role |
|---|---|
| `include/mikudancestudio/ray_pt_passes.hpp` | public mesh/material/camera/sky/light types, `RayPTSceneResources`, `RayTracedPathTracePass` |
| `src/render/scene_passes/ray/ray_pt_pass.cpp` | merged BLAS/TLAS, geometry and material SSBOs, parameter UBO, compute program, RenderGraph import |
| `src/render/shaders/ray_pt_passes.hlsl` | `RayTracedPathTraceCS`: inline `RayQuery` path tracer with the Unity lobe sampling, glass, Russian roulette, sun and 4 area lights |

Descriptor layout (set 0): `0` TLAS, `1` RGBA8 output storage image, `2` params
UBO, `3` positions, `4` normals, `5` uvs, `6` indices, `7` per-triangle material,
`8` material table (4 `float4` per material). All triangles live in one merged
BLAS, so `PrimitiveIndex()` addresses the global triangle/material tables
directly.

`RayPTSceneResources::UpdateParams` takes `samplesPerPixel`; the shader runs the
whole sample loop inside one dispatch and writes the tonemapped RGBA8 result, so
no accumulation target or multi-frame state is needed.

Verification without RT hardware uses Mesa Lavapipe:

```
set VK_DRIVER_FILES=<mesa>\x64\lvp_icd.x86_64.json
out/build/graphics_pm_rt_path_test
```

The test builds a checker room with diffuse/mirror/glass spheres and an emissive
ceiling panel, traces through `RayTracedPathTracePass`, and checks image range,
glass tint, determinism, CPU-reference parity and the ray-tracing pass
statistics. It skips with exit code 77 when no ray-query device is available.

**Validation status:** the shader compiles and validates, and the pass runs on
Mesa Lavapipe, but Lavapipe intermittently returns empty TLAS traversals for
this pass (the same scene hits or misses across separate processes with
identical inputs). The test is therefore gated behind
`MDS_RUN_GPU_RT_TEST=1` until the synchronization issue is resolved. The CPU
path tracer is the verified reference renderer.

## Status and limitations

* The standalone `RayTracedPathTracePass` graphics API example accepts merged
  meshes, checkerboards and up to four area lights. PMM rendering through the
  editor and `mds_rt_render` uses the shared reference integrators described above.
* No next-event estimation for environment lighting (sky is sampled only when a
  path escapes), no depth of field.
* Glass caustics are path-traced by brute force and stay noisy at low sample
  counts.
