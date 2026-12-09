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
| `HERO` (default) | Three equally spaced bands share intersections. At dispersive glass only the randomly shifted hero continues, with its subsequent contribution weighted by three. |
| `FULL` | Trace all 48 bands for the same camera ray and average their sensor contributions. The wavelength integral is deterministic for a fixed set of geometric samples. |

All spectral modes use the same 48 midpoint bands from 380 to 780 nm. Linear
sRGB material colours map to smooth, bounded reflectance spectra. Light spectra
use D65 as the white reference. The CIE 1931 observer projects spectral energy
to signed linear sRGB before accumulation, exposure and tonemapping. An
unfiltered visible RGB emitter or background can be integrated analytically.
Each 48-sample cycle visits every hero band once, including across viewport
refinements. SPP counts camera samples; FULL traces 48 paths per camera sample.

PMM materials contain RGB values and a single IOR. Their spectra are reconstructed.
Transmissive .x accessories use a two-term Cauchy fit with an assumed Abbe number
of 58; a native `RtMaterial` can specify its own `abbeNumber` (zero for constant
IOR). Direct-light shadow rays keep following the straight segment for
visibility, but measure their optical thickness along the Snell-refracted
segment and apply Fresnel transmission at each interface plus a small baseline
absorption in the saturated channels. The authored tint is therefore not
treated as an unattenuated coloured light. This is still an approximation, not
a caustic integrator: it corrects the transmitted colour and thickness
response, but it does not bend the umbra into a caustic.
`mds_rt_render --legacy-glass-shadows` restores the previous CPU model for A/B
comparison; the GPU reference always uses the refracted model, so that flag is
CPU-only.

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
represent exactly. PNG stills and sequence exports use 64 samples per pixel, seed 1,
six opaque and eight transmissive bounces. To increase export quality, set
`rt_reference_samples = 512` in the project's sibling `.ray.txt` or selected
Ray config. Use the same dimensions, project, camera mode and frame for A/B.
The editor honors environment and emission settings from the sidecar. Only the
standalone CLI uses its still-camera overrides.

The reference covers scene geometry, base textures, direct and indirect lighting,
reflection, refraction and emissive geometry. MMD toon ramps, outlines, sphere
maps, custom MME effects, background media and editor guides are outside its
material model. Its radiance clamping, approximate glass shadows, finite bounce
budget and finite sampling affect comparisons. Exported PNGs contain tonemapped
sRGB values. Enable alpha on sequence export to get straight coverage alpha.

## Reference implementation

`D:/RayTracing-unity` (`Timroo/RayTracing-unity`, `main@64149ab`) is a Unity DXR
demo. The whole renderer is four small files:

| File | Role |
|---|---|
| `Assets/Shaders/_RayGenerator.raytrace` | `MainRayGenShader` + `MissShader`. One jittered ray per pixel, iterative `TraceRay` loop, progressive accumulation. |
| `Assets/Shaders/_PathTracingStandard.shader` | Opaque closest-hit: probabilistic diffuse/specular selection, Fresnel-weighted specular chance, emissive term. |
| `Assets/Shaders/_PathTracingStandardGlass.shader` | Dielectric closest-hit: Fresnel reflect/refract choice, Beer-Lambert absorption on the back face, optional micro-surface roughness. |
| `Scripts/_PathTracingDemo.cs` | Builds the TLAS, sets globals (`g_BounceCountOpaque`, `g_BounceCountTransparent`, `g_Zoom`, `g_ConvergenceStep`), dispatches and blits. |

Algorithm (per path):

1. `throughput = 1`, `radiance = 0`, opaque/transparent bounce counters.
2. Trace; add `payload.emission * throughput`.
3. `throughput *= payload.albedo / payload.k` where `k` is the probability of
   the sampled lobe.
4. Russian roulette on `max(throughput)`.
5. Repeat while both bounce budgets allow (opaque default 5, transparent 8).
6. Accumulate with `lerp(previous, radiance, 1 / (step + 1))`.

Opaque shading picks specular with probability
`lerp(metallic, 1, fresnel * smoothness)`, mixes the specular direction toward
the diffuse direction by `smoothness`, and uses `k = specularChance` or
`1 - specularChance` accordingly. Glass picks refraction with probability
`1 - fresnel(transparent)` and attenuates by
`exp(-(1 - color) * distance * extinction)` when leaving the medium.

## Implementation in this project

`include/mikudancestudio/rt_scene.hpp` and `src/render/rt/rt_scene.cpp` implement
the same model on the CPU so it runs on machines without a ray-tracing GPU:

* BVH over world-space triangles (median split, 4 triangles per leaf).
* Per-vertex normals and barycentric interpolation; per-material base textures
  with bilinear repeat sampling.
* The opaque/glass sampling above, with equivalent Russian roulette and bounce
  budgets.
* Transparent shadows: shadow rays follow dielectrics and attenuate by
  Beer-Lambert absorption over the geometric thickness, so colored glass tints
  the light it transmits instead of blocking it.

* The sun and rectangular lights use explicit shadow rays. For emissive
  triangles, both CPU and GPU combine a uniform area sample with a diffuse
  bounce using the multiple importance sampling balance heuristic. Sampled
  points on emitters use the same opacity and texture alpha as camera hits.
  Glass samples reflection and transmission in proportion to their Fresnel
  weights, so a clear interface preserves a constant incident radiance.
* Progressive accumulation over `samples` jittered paths per pixel, ACES
  tonemapping and sRGB output.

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
  counts. The colored-glass shadow approximation is not a photon map: it still
  follows the geometric umbra, so it cannot replace a caustic integrator.
