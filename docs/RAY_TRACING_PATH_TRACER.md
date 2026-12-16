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
| `HERO` (default) | Three wavelength bands share one path up to the first dispersive interface. Each band then traces its own continuation with its wavelength-specific IOR. |
| `FULL` | Trace all 48 bands for the same camera ray and average their sensor contributions. The wavelength integral is deterministic for a fixed set of geometric samples. |

All spectral modes use the same 48 midpoint bands from 380 to 780 nm. Material
colours are authored in linear sRGB (Rec.709 primaries, D65) at the reference
API boundary. The integrator's RGB working space is ACEScg (ACES AP1 primaries,
D60 white, Bradford-adapted from D65): scene colours, material/texture
modulation and the film are ACEScg. The spectral basis is fitted on linear
sRGB, so `ToSpectrum`/`ToFilm` apply the exact ACEScg change of primaries; the
reconstructed spectra are unchanged. Light spectra use D65 as the white
reference. The CIE 1931 observer projects spectral energy to signed linear
sRGB, which is converted to ACEScg before accumulation, exposure and
tonemapping. An unfiltered visible RGB emitter or background can be integrated
analytically. HERO samples three-band packets with positive weights. Every
packet reconstructs the chromaticity of neutral D65 light. Across packets, each
of the 48 bands has the weight of the full quadrature. The offline fit
minimizes variance on the RGB reflectance primaries. Each pixel uses a shifted
additive sequence to sample the integer packet CDF across successive viewport
refinements. SINGLE visits each band once in 48 samples. FULL traces 48 paths
per camera sample.

At a dispersive interface the renderer saves the hit and incoming throughput.
The three continuations start with the same random numbers. Each follows its
own Fresnel and refraction decisions, and contributes only its own wavelength
to the film. A camera sample can split once.

PMM materials contain RGB values and a single IOR. Their spectra are reconstructed.
Imported glass uses its single IOR across wavelengths. A scene can specify
`rt_glass_abbe = 58` in its reference sidecar for crown-like dispersion. Native
materials can specify their individual `abbeNumber` for the two-term Cauchy fit. The spectral reference integrates this discrete material and sensor model.

## Color space

| Layer | Space |
| --- | --- |
| Public `RtScene` / `RtRenderOptions` colours | linear sRGB (Rec.709 primaries, D65) |
| Texture/material modulation, transport and film | ACEScg (ACES AP1 primaries, D60) |
| Display RGBA8 and PNG | ACEScg converted to linear sRGB, then exposure, ACESFilmic fit and exact sRGB OETF |
| `.pfm` / optional linear film | signed, unexposed linear sRGB |

The boundary conversion is a Bradford adaptation from D65 to D60 followed by
the sRGB-to-AP1 change of primaries (`src/render/shaders/acescg.hlsli`). Rows
sum to one, so neutral RGB values are preserved. The 48-band basis stays in its
original linear-sRGB parameterization; `ToSpectrum` and `ToFilm` convert before
and after the basis lookup. This is exactly equivalent to expressing the
checked-in table in AP1 coordinates and keeps the optimized reflectance
spectra. Texture bytes remain sRGB and are decoded and converted per texel.

ACEScc is a logarithmic encoding for colour grading, not a transport space, so
the path tracer never integrates in ACEScc. A grading or output step can
convert the ACEScg film to ACEScc without changing the integrator; the
checked-in display path keeps the ACESFilmic fit plus sRGB encoding for
compatibility. The `.pfm`/linear API output converts back to signed linear sRGB so existing
comparisons and downstream tools keep their convention.

## Camera sample sequence

The camera ray is jittered inside its pixel with a Sobol' (0,2)-sequence
(dimensions 0 and 1) Owen-scrambled by a key that depends only on the pixel and
the seed (`src/render/shaders/reference_sampler.hlsli`). Every 2^k prefix stays a
digital net: 16 samples hit each 4x4 sub-pixel cell exactly once, and 64 samples
hit each 8x8 cell once. Neighbouring pixels receive independent scrambles, so
residual aliasing behaves like noise instead of a fixed pattern. A sample's
value depends only on its absolute index, so a progressive preview reproduces
the samples it already accumulated and a one-shot render matches the accumulated
preview for the same seed.

The first six camera-path vertices each reserve nine Owen-scrambled Sobol
dimensions. Three select and sample an emitter, two sample the sun, three
sample the BSDF and its discrete branch, and one controls roulette. Skipped
decisions leave subsequent dimensions in place. The packed directions span
65,536 samples per scramble block. Later vertices use a hash of the dimension,
pixel key and absolute sample index. Coverage, auxiliary light walks and
spectral packets keep their own streams.

For scenes with finite emitters, 16,384 independent pilot walks estimate
an incident direction moment per surface after a diffuse bounce. Sparse
estimates shrink towards zero. A strong tangential component warps the
azimuth of the cosine sample using a disk automorphism. The diffuse PDF
includes its Poisson-kernel factor in both BSDF sampling and light MIS.
Weak directional evidence leaves the cosine distribution intact.

For opaque solar scenes, about one quarter of camera samples probe a
horizontal or vertical slice of the pixel. Holding the other coordinate
and branch draws fixed, up to four secant evaluations through up to twelve
specular events estimate a narrow interval of width `w`. A successful fit
adds one draw uniform on that interval. Inside it the two solar contributions
each receive weight `w/(1+w)`. Outside it the original sample has unit weight.
The ordinary camera sample supplies alpha and other lighting. Failed fits
retain the full original sample.

## Editor reference renderer

Under **Preferences > Rendering > Render path**, choose **RayTracing (CPU)** for
the portable reference or **RayTracing (GPU)** for the GPU path tracer. Both
consume the same posed PMM, camera, materials, textures, lights and export
settings. Projects opened with the previous RayTracing preference retain the CPU
reference. `MDS_RENDER_PATH=raytracing-cpu` and `raytracing-gpu` select the two
paths for automated rendering. The original `raytracing` value selects CPU.

| Presentation backend | GPU intersection implementation |
| --- | --- |
| DX12 | Inline ray queries (`cs_6_5` DXIL) through `rhi::Device` when the device exposes DXR tier 1.1 and shader model 6.5; otherwise D3D12 compute traverses a triangle BVH. |
| Vulkan | Inline ray queries when the device exposes acceleration structures and ray queries, otherwise Vulkan compute traverses the same scene; both through `rhi::Device`. |
| DX11 on Windows | A D3D11 feature-level 11.0 compute device traces the scene through `rhi::Device`. |

The portable Qt editor exposes DX11, DX12 and Vulkan on Windows when built with
those backends. Its build disables the DX9 adapter, and its device factory has
no DX9 window presenter. The `dx9` case in `rt_gpu_reference_test` requests the
D3D9 backend, which has no compute contract, so the worker falls back to the
D3D11 RHI device and checks the pixels read back from it.

The GPU worker owns an offscreen `rhi::Device` independently of the window; it
includes no native graphics API and reaches D3D/Vulkan only through that
boundary. It traces small tiles,
accumulates ACEScg radiance over bounded sample batches and converts the result
to display RGBA for the viewport or export. The compute fallback builds its
triangle BVH using a binned surface-area heuristic on all three axes. At an exact
distance tie it uses the original primitive order. If every surface has full
coverage, shadow rays can stop at the first intersection. Materials and textures
with partial coverage use the stochastic visibility test. An empty scene uses
compute for its background. The
`reference_executor` column in `MDS_FRAME_TIMINGS` records the selected executor. D3D builds use the
embedded `cs_5_0` DXBC blob (or the same HLSL compiled at runtime when no blob
is available) for compute traversal, and the embedded `cs_6_5` DXIL query
program when the D3D12 device reports inline ray query.
Vulkan builds embed the corresponding SPIR-V. Shader
execution and floating-point rounding can produce differences from the CPU
reference. Native Metal tracing is outside the current implementation.

Reference previews accumulate independent samples at native resolution in
ACEScg before the display conversion, exposure, tonemapping and sRGB encoding.
CPU starts with four samples per pixel and GPU with one. Both add four per update while the traced view is
unchanged, including playback of a static pose. Camera, geometry, material,
lighting, configuration or viewport-size changes start a new film. The timing
CSV records the displayed sample count in `reference_spp`. The FP32 film stops
at 16,777,216 samples per pixel, the largest consecutive integer weight it can
represent exactly. PNG stills and sequence exports use 64 samples per pixel, seed 1 and compensated Russian roulette. To increase export quality, set
`rt_reference_samples = 512` in the project's sibling `.ray.txt` or selected
Ray config. Use the same dimensions, project, camera mode and frame for A/B.
The editor honors environment and emission settings from the sidecar. Only the
standalone CLI uses its still-camera overrides.

Projects can opt into `rt_preview_fireflies = suppress` for display.
After eight camera samples the viewport scales the largest per-pixel glass-to-sun
contribution to at most four times the second largest. All wavelengths in a
camera sample count together. This can dim genuine sparsely sampled caustics.
Use `rt_preview_fireflies = raw` for the arithmetic mean in the viewport.
Raw is the default for projects without this setting. Stills, sequence exports
and CLI output always use the arithmetic mean.

The reference covers scene geometry, base textures, direct and indirect lighting,
reflection, refraction and emissive geometry. MMD toon ramps, outlines, sphere
maps, custom MME effects, background media and editor guides are outside its
material model. PNGs convert the ACEScg film to linear sRGB, then apply
exposure, ACES and sRGB encoding. A reference render
with a `.pfm` output path stores signed, unexposed linear sRGB in 32-bit floats.
Use the linear film to compare energy or compute a mean across seeds.

For comparisons with older renders, the CLI accepts `--legacy-glass-shadows`
(straight tint) or `--refracted-glass-shadows` (straight visibility with
Fresnel and estimated optical thickness). Both diagnostics add an approximate
direct connection through glass. Omit these flags for ground-truth measurements.

## Surface transport and validation

The CPU, compute and inline ray-query paths all compile the same camera-sample
sequence, scattering and transport code in `reference_sampler.hlsli`,
`reference_bsdf.hlsli` and `reference_transport.hlsli`.
The expectation being estimated is camera radiance for the imported triangle
scene, its discrete spectra and the following material model.

* Opaque materials use a convex mixture of Lambertian diffuse, dielectric GGX
  reflection and tinted conductor GGX reflection. The fractions are
  `(1-metallic)*(1-smoothness)`, `(1-metallic)*smoothness` and `metallic`.
  Authored vertex normals are interpolated with barycentric weights. Sampling
  and BSDF evaluation use the same shading frame. Missing or unusable normals
  fall back to the oriented geometric normal. The triangle plane determines
  medium transitions, ray offsets and projected emitter area. Triangle winding
  determines single-sided emission. Ideal reflections and refractions use the
  smooth normal when their directions stay on the correct sides of the triangle.
* Rough surfaces sample isotropic GGX visible normals with separable Smith
  masking. Glass uses exact unpolarized dielectric Fresnel, Snell refraction
  and the squared incident/transmitted IOR ratio for camera radiance. Roughness
  below 0.01 selects the ideal specular limit. Absorption follows Beer-Lambert
  along actual path segments in homogeneous glass. A transmitted ray enters
  the new medium or resumes the enclosing one. Each interface uses the ratio
  of the two wavelength-dependent indices. An interior camera starts in the
  medium containing its origin. A back face can end the active medium only
  when its material matches the entered material. Exiting a cached enclosing
  volume before the active one removes that parent. An unmatched secondary
  exit has unit relative IOR, so repeated back faces cannot amplify radiance.
* A sample on an emitting triangle and a BSDF continuation use matching
  solid-angle PDFs and balance-heuristic MIS. Rectangle lights enter the same
  geometry table. The sun samples its angular disk and can be hit by a bounce.
  A zero angular radius selects a directional delta light. With this setting,
  specular chains ending at the sun (including ideal glass caustics) are
  inaccessible to the unidirectional estimator. Use a finite angular radius to
  include those paths in a reference image. HDR sky maps are
  sampled on escape with their authored radiance. Dielectric interfaces block
  a straight shadow ray. Ideal glass and mirror vertices evaluate radiance
  at each possible next endpoint, including mesh emitters and escapes to
  the sky or sun. The Fresnel masses, radiance-mode IOR factor and segment
  absorption weight these contributions. One branch continues among the
  endpoints that hit geometry. Its next hit and emission are reused.
* With a finite concentrated sun and ideal glass or mirrors, the unrestricted
  integrator also traces flux from the solar disk. A disk perpendicular to each
  sampled direction encloses the ideal optics. After the first ideal event,
  the light walk connects visible diffuse or rough opaque surfaces to the
  camera, and can continue through further scattering events. Each connection
  adds signed linear radiance to its projected pixel using the camera Jacobian.
  At a smooth ideal interface the camera can switch to the geometric normal
  to keep reflection and transmission on the correct sides of the boundary.
  A single incident light direction can then have two valid camera directions.
  The adjoint walk tests both inverse normal choices against the camera rule,
  samples their sum by projected flux, and counts coincident normals once.
  The camera leaves this class of solar paths to the light walk. Light walks use roulette and
  can traverse arbitrarily many ideal interfaces. This runs on the CPU and
  GPU in both the progressive viewport and still renders.
* Looking through glass can hide the receiver from the light walk's camera
  connection. At the first opaque receiver with continuous scattering, the
  camera walk draws an additional direction from the solar pilots. The guide
  samples cones around the last optical footprints or collimated incident directions.
  Each draw follows the actual reflection, refraction and visibility through
  ideal surfaces to the finite sun. At every such interface, both outgoing
  directions that intersect the solar disk contribute with their Fresnel
  weights and visibility. Sampling one branch continues the walk to the
  next surface. The guide and the existing camera and
  connection estimators use complementary weights for this solar contribution.
  They evaluate the competing directional density at the receiver using the
  ray before the first light-side reflection or refraction.
  The same receiver also connects to diffusely or roughly scattering vertices
  on an independent walk from the sun through the optics. Each visible pair
  uses both BSDFs, projected solid angle and segment absorption. The first
  continuous camera receiver after the glass owns this connection. Its camera
  continuation covers close pairs within one tenth of the optical launch
  radius, where the inverse-square connection factor would have high variance.
  The two walks use the same eligibility rule to account for each path once.
  Other illumination follows the usual camera walk. Camera jitter in this mode
  uses the same per-pixel Owen-scrambled Sobol sequence as the other camera paths.
* On an opaque raw film, a rare, large solar-caustic sample also evaluates
  the same wavelengths, subpixel offset and transport random numbers at the
  camera rays in a randomly aligned 8-by-8 pixel block. Let `g_i` be the
  positive excess of the maximum absolute linear RGB component above 8 at
  pixel `i`. A seed of mass `g_i` assigns the fraction
  `g_j / sum(g)` to pixel `j`, with the signed colour evaluated at
  that pixel. At fixed random parameters the sum over seeds gives each pixel
  its own excess. The remaining radiance is accumulated at its original
  pixel. Blocks at the film boundary use only valid pixels. This conditional
  energy redistribution applies to CPU and GPU caustic films, including exports.
* Compute BVH traversal projects triangles into ray space and evaluates
  each edge from its two endpoints with symmetric floating-point operations.
  Adjacent triangles then agree on a shared edge even for a very small
  sensor footprint. Hardware ray queries retain native triangle tests.
* For camera paths outside that partition, scene preparation traces pilot rays from the solar
  disk direction through ideal glass and mirror facets. Each spatial cell stores
  the observed facet sequences and their selection frequencies. At a diffuse
  receiver the integrator draws one sequence when the catalogue contains curved
  optics, or stratifies up to eight draws in an entirely planar catalogue.
  For planar sequences it samples a direction on the finite disk,
  transforms the solid angle through the facets at each active wavelength, and
  traces the connection back through the scene to test occlusion and absorption.
  For smooth optical normals the pilot also records a receiver position and
  direction. Perturbing each in the observed facet sequence estimates where
  the solar disk falls in the receiver's tangent plane. At the actual receiver,
  a trial ray through the supporting planes measures the angular error at the
  sun. With one or two interfaces the pilot inverse Jacobian recenters the
  proposal in a single step. For longer sequences a shooting solver eliminates
  the intermediate specular vertices and solves for the two incident direction
  coordinates. It uses up to four evaluations and inverse Broyden updates,
  retaining the best measured direction if the residual grows or the branch
  becomes invalid. Sampling and density evaluation use the same deterministic
  correction. The pilot axes still define a finite sampling window.
  Within a cell, sequences sharing the same ordered optical patches and
  reflection or transmission events form a mixture. A patch joins up to 32
  smooth facets across common edges with matching materials, continuous
  endpoint normals and similar geometric normals. Flat facets remain singletons.
  Each observed sequence keeps its own proposal and selection probability.
  A singleton first facet clips the parallelogram to its projected bounding box.
  A shared first patch uses the whole parallelogram so the ray can cross an edge.
  Both estimators sum the selection-weighted solid-angle densities of all beams
  in the matching group. A connection traces actual intersections, checks patch
  membership at every bounce and tests the outgoing ray against the disk and
  occluders. The competing camera
  density includes the product of the Fresnel branch probabilities. Fits can
  miss a caustic, especially near silhouettes. Longer sequences can also be
  sampled by the directional guide after camera-side glass.
  The film uses the actual BSDF and radiance of this path. Camera paths carry
  the complementary weight for the same sequence. Unobserved sequences retain
  their full camera contribution. The pilot rays contribute no energy to the film.
* The reference film accumulates signed ACEScg radiance. Starting at the third
  scattering event, non-ideal vertices use compensated Russian roulette.
  The early survival probability starts from the square root of the
  eta-corrected peak throughput and blends back to throughput by depth nine.
  Surviving paths divide their weight by the selected probability.
  Ideal interfaces defer roulette until path depth 32 to avoid repeatedly
  amplifying the few surviving glass paths. At depth `d >= 32`, ideal vertices
  survive with probability `(d/(d+1))^2`. The product over an uninterrupted
  optical chain telescopes, giving finite expected work even in a closed
  mirror room and quadratic compensation along long chains. Explicit CLI
  `--bounces N` requests a truncated diagnostic with N opaque and N+2 glass
  events. The editor and default CLI use roulette.
* The medium model supports closed, consistently oriented glass solids nested
  in air. Interpenetrating volumes with ambiguous boundaries, participating
  media and measured conductor optical constants are outside this model.
  An open PMM effect mesh imported as glass can therefore behave differently
  from an artist's intended beam.
  Finite precision, ray-origin offsets, 48-band quadrature and the imported
  material approximations limit comparisons to a physical object.

The regression suite compares the unexposed film with analytic radiance for a
plane dielectric interface, a rough white conductor, an HDR environment and a
closed emitting Lambertian box. A finite area emitter behind rough glass also
checks transmission MIS against independent numerical quadrature. Nested slabs
exercise absorption, relative IOR and an interior camera. Overlapping slabs
and unpaired exits check medium identity. Six, ten, twelve and fourteen light-side interfaces
exercise both packed catalogue rows and the longer directional walk. Two facing diffuse
patches seen through clear glass check the solar light-subpath connection
against a projected solid-angle integral and against complete occlusion.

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
| accessory diffuse alpha | surface coverage, multiplied by animated object opacity and texture alpha |
| non-additive accessory with authored alpha < 0.99 and positive specular G or B | packed dielectric material; object opacity and texture alpha control coverage |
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
`--bounces 6`). Tests: `ctest -R "rt_"` runs `rt_sampler` (camera sequence
nets), `rt_path_tracer` (unit, portable) and `rt_render_example` (Windows
end-to-end PMM -> PNG).

## GPU path tracer (VK_KHR_ray_query)

The same shading model is available on the GPU for RT-capable hardware and
Mesa Lavapipe:

| File | Role |
|---|---|
| `include/mikudancestudio/ray_pt_passes.hpp` | public mesh/material/camera/sky/light types, `RayPTSceneResources`, `RayTracedPathTracePass` |
| `src/render/scene_passes/ray/ray_pt_pass.cpp` | merged BLAS/TLAS, geometry and material SSBOs, parameter UBO, compute program, RenderGraph import |
| `src/render/shaders/ray_pt_passes.hlsl` | `RayTracedPathTraceCS`: inline `RayQuery` path tracer with the Unity lobe sampling, glass, Russian roulette, sun and 4 area lights |

`RayTracedPathTracePass` is the standalone graphics API example. It keeps its
own linear-sRGB inputs and ACES + 2.2 output, so it is not the ACEScg reference
executor used by the editor, `mds_rt_render` or the export path.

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
* The explicit solar connection covers observed sequences of up to twelve ideal
  interfaces. Behind camera-side glass, a second proposal can follow longer
  sequences. Its efficiency depends on how well the pilot rays predict the
  direction at each receiver. Caustics from rough glass, small mesh emitters
  and bright HDR environments can still produce isolated high-energy samples.
