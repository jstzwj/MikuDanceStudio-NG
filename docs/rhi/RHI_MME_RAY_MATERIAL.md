# Ray material import and ordered material scripts

The [latest same-scene qualification](#live-fx9-shadow-matrices)
records the production DX11, DX12 and Vulkan comparison with the original
DX9 frame for two fixed views. The [far-camera sequence](#far-cascade-camera-sweep)
extends coverage to transitions between shadow cascades. The sections below
follow the implementation in chronological order.

This batch imports the local, **unmodified** `Materials/material_2.0.fx` into
the shared shader contract. It does not enable the full Ray scene on RHI.
The first remaining root-source blocker is a computed non-const `static`
initializer (`mSSAOScale`, `ray.fx:61`); execution still requires additional shader, resource
and script semantics. Unsupported frames continue to use the current CPU
state through DX9 before any RHI scene submission.

## Source diagnostics and import scope

The v3 native requirements report distinguishes source import, wrapper export,
and actual VS/PS SM5 compilation. Source failures include the declaration,
technique/pass, token, expanded byte offset and file/line/column from `#line`.
Resource and execution support remain separate from successful compilation.

The source importer now supports literal constant arrays (1..256 elements),
internal structs without stage semantics, bare or bracketed sampler texture
references, explicit anisotropy requests and overloaded helpers. Stage entry
overloads are rejected. It emits a conservative reachable helper graph across
all declared pass entries and all overloads; unused sampler-parameter library
helpers need no invented texture/state binding. Anisotropic declarations must
provide an explicit `MaxAnisotropy` in 1..16; an inherited native value is not
guessed. A reachable untranslatable
sampler argument still fails. Immutable FX9 constants become `static const`
in modern HLSL so they do not create an implicit `$Globals` constant buffer.

Ordinary PMX materials default to portable trilinear sampling. In the Qt
effect graph, viewport and export use the filter, addressing and mip settings
of each FX9 sampler. This lets two passes read the same texture with different
filters. The legacy Win32 replay offers portable trilinear and native
anisotropy profiles. The generic sampler contract accepts anisotropic mip
requests with anisotropic minification or magnification.

## Material script contract

Selected object/object_ss techniques may execute up to eight shader passes.
Empty native techniques suppress their draw, including empty edge/shadow/zplot
techniques. Native SAS, rather than a second string parser, exports the selected
technique's command table. The initial material subset supports only:

- `RenderColorTarget0..3`, with no mip or cube-face selector;
- ordered `Pass` commands, with a maximum of 32 draws.

Clearing slot zero restores the calling draw's primary color attachment;
clearing another slot disables it. Outputs must be dense and unique. Shared
targets retain publisher identity, format and resolved viewport size. Feedback,
unknown targets, output-count mismatches and incompatible extents are rejected.

Frame assembly splits the pending host pass at each scripted object, preserving
object and pass order. It loads the caller's depth and each color attachment,
then resumes the host pass with Load semantics. It never invents a clear.
The surrounding scene script must initialize shared attachments before use.
A single-color scene capture remaps only the calling color attachment within
an existing material MRT group. Nested MRT captures remain unsupported.

Material states may inherit only the explicit supported CPU draw state.
Inherited alpha testing, stencil, partial color writes or unsupported blending
keep DX9 fallback. Explicit unsupported fixed state also fails. Scene Buffer
passes retain the stricter explicit-state requirement. This bounded inheritance
does not assert that an arbitrary Ray editor frame is supported.

## Public fixtures and gates

`LegacyMaterialMap.fx` and `LegacyMaterialMapScene.fx` are original CC0 fixtures
without alternate shader branches or portable annotations. The material uses
two ordered four-output geometry passes. The scene explicitly clears all seven
shared targets, captures the material, and combines the two groups. Signed and
greater-than-one values remain in RGBA16F targets. The public GPU tests require
both groups to cover pixels without overlapping; the hidden editor also checks
these masks on the native DX9 inputs before accepting its composite as an oracle.

`mme_material_script_test` uses generated real PMD/PMX inputs through the CPU
producer and actual texture preparation. It has independent paths:

- `null`: dependency/binding validation, missing initialization, feedback,
  stale handles, extent conflicts and atomic preparation failure.
- `<api>-compile`: compile and execute both material passes, compare all eight
  targets with DX11, verify strict final copy, repeated submission and device
  replacement. This path requires no DX9 device.
- `<api>`: run the native DX9 SAS technique against the same geometry and
  textures, then compare all eight raw targets. The oracle explicitly selects
  the portable trilinear profile for this comparison. It does not claim exact
  native-anisotropic parity.

Each GPU path covers opaque and translucent material values and widths
128 -> 163 -> 128. RGBA8 comparisons permit at most two code values; RGBA16F
comparisons permit at most one half ULP and reject nonfinite values. Copy,
repeat and replacement comparisons require byte equality.

The optional Ray gates load the original material and includes from
`MIKUDANCESTUDIO_RAY_TEST_EFFECT`'s directory. The public publisher initializes
its shared targets. This isolates the real material child; it does not execute
Ray's root, lighting, DefaultEffect chain or final composition. No Ray source,
model or texture bytes are copied into the repository.

The hidden editor gates additionally exercise public scripted materials through
production effect assignment, once-only updates, zero DX9 scene draws on RHI
frames, odd resize, switching, reconstruction and missing-publisher fallback.

## Validation on 2026-10-30

The x64 independent CPU/RHI scope passed all 51 gates, including ten public/Ray
material execution gates and DX12 debug/Vulkan validation variants. For every
one of the 120 material/viewport/opacity cases, all eight material attachments
and the combined FinalColor measured zero delta against DX11, including zero
half ULP on the two RGBA16F targets. Exact final copy, five repeat submissions
and device replacement retained byte equality. Limits were not widened.
Evidence: `out/mme-ray-material-x64-test.log` and `-details.log`.

Both architecture application builds and the diagnostics-off x64 product
build succeeded. All tests are offscreen or use never-shown HWNDs.

The corresponding x86 scope finished with 37 passes, 14 explicit Vulkan
runtime-HLSL/validation-capability skips and zero failures. Its 72 material
cases on DX11/DX12, including DX12 debug, also measured zero difference for
every intermediate and combined output. Evidence:
`out/mme-ray-material-x86-test.log` and `-details.log`.

The first recovered DX9 run passed x64 `mme_ray_material_dx11` against the
original Ray material child. It also exposed a public-oracle initialization
error: RHI used the attachment default Alpha of one while DX9 cleared to zero.
Shared MRT clears now use transparent black on both sides. The public UV clip
plane moves from .5 to .473 to avoid an exact pixel-center `clip(0)` decision
whose interpolated sign can differ between SM3 and SM5. Both ordered passes
and their coverage remain in the fixture; image limits are unchanged.

After these fixture changes, the focused independent x64 suite passed 11/11
gates. Its 120 material cases produced 1,080 attachment/final-color comparisons
with zero difference, including zero half ULP. The x86 rerun passed seven gates
with four explicit Vulkan runtime-HLSL/validation-capability skips and no failures.
Both architecture test builds succeeded. Evidence:
`out/mme-ray-material-resume-x64-test.log`, `-details.log`, and the corresponding
`out/mme-ray-material-resume-x86-test.log` / `-details.log`.

## RDP follow-up and native clip limitation

After the user restored the RDP session, both x64 public/Ray material DX11
native gates passed. They cover all eight raw attachments, generated PMD/PMX,
opaque/translucent material values, resize, repeat and replacement. RGBA8
differences were zero; RGBA16F stayed within one half ULP. Evidence:
`out/mme-ray-material-rdp-resume-material.log` and `-details.log`.

The editor's scripted-material composite initially still differed by 120 code
values. Temporary native readbacks localized this to the public transparent
shader's `clip(uv.x-.473)`: its target was empty before that draw, but afterward
covered the entire 1,803-pixel triangle, overlapping all 853 pixels in the
primary group. The UV attachment was interpolated normally, and the bound
native shader contained the subtract/add and `texkill` instructions. Target
restoration and composite texture bindings were correct. Disabling depth or
changing alpha test, filtering and shader-object recreation did not resolve it.
This is an observed native arithmetic-clip anomaly; its underlying cause is
not established. Evidence: `out/mme-ray-material-rdp-target-trace6.log`,
`out/mme-ray-material-rdp-target-trace7.log` and the state probe logs.

The public fixture now expresses the same inclusive half-plane as
`clip(uv.x>=.473 ? 1 : -1)`. It uses that expression on every backend, retaining
both material passes and the original image thresholds. The test additionally
requires both groups to have coverage with no overlap, and checks the native
editor inputs before accepting their composite. The original arithmetic form
is **not repaired or certified** by this fixture change. To reproduce it, replace
the transparent fixture's comparison with `clip(uv.x-.473)` and run
`ctest --test-dir build-x64/build -C Release -R '^editor_frame_dx11$' --output-on-failure`.
Temporary native tracing, forced states and readbacks were removed from
production code.

With the comparison fixture and production tracing removed, the x64
`editor_frame_dx11` and `editor_ray_fallback_dx11` gates passed for both PMD and
PMX. These exercise the earlier DefaultEffect/nested scenes, ordinary MRT/HDR,
the scripted material composite, odd resize, backend switching, reconstruction,
missing-publisher fallback, once-only updates and zero DX9 scene draws on RHI
frames. This confirms the tested fixture's composition; it does not execute a
complete Ray scene on RHI.

The attempted 29-gate x64 matrix finished with 15 passes and 14 failures:
all 11 independent gates, the two DX11 native gates and the two DX11 editor
gates passed. DX9 became unavailable again before the DX12/Vulkan native and
editor gates and both requirements gates could initialize. Errors were
`0x8876086C` / `0x8876086A`; the user identified RDP lock/disconnect as the
cause of earlier device interruptions. These failures remain failures, not
capability skips. Evidence: `out/mme-ray-material-rdp-x64-test.log` and
`-details.log`. Requirement files still dated 14:50 are old inventories;
they are not evidence of regeneration in this attempt.

After adding the explicit coverage assertions, the independent x64 suite
passed 11/11 gates: 120 cases, 1,080 attachment/final-color comparisons and
180 public coverage checks. Every comparison measured zero difference.
The x86 suite passed seven gates, with four explicit Vulkan capability skips
and no failures: 72 cases, 648 zero-difference comparisons and 108 public
coverage checks. Both architecture test builds succeeded. Evidence:
`out/mme-ray-material-rdp-coverage-x64-test.log`, `-details.log`, and the
corresponding `out/mme-ray-material-rdp-coverage-x86-test.log` / `-details.log`.

When DX9 became available again, the final x64 native matrix passed all 18
gates. All 120 public/Ray material cases and their 960 raw attachment
comparisons measured zero difference, including zero half ULP. All 180
hidden-editor image comparisons also measured zero RGBA difference. The six
editor gates cover all three backends with generated PMD/PMX, switching,
resize, device reconstruction, same-frame fallback and once-only updates.
The new native coverage assertions passed. DX12 debug and Vulkan validation
reported no errors. Both v3 requirement inventories were freshly regenerated;
each still reports 13 native pixel-sampler slots and the root import blocker
at `ray.fx:61`, `mSSAOScale`. Evidence:
`out/mme-ray-material-rdp-final-native-x64-test.log`, `-details.log`,
`-mme-ray-requirements.txt` and `-mme-ray-shared-requirements.txt`.

The final x86 native matrix finished with 14 passes, four explicit Vulkan
runtime-HLSL capability skips and zero failures. Its 72 native material cases
produced 576 zero-difference raw attachment comparisons. The 120 supported
editor image comparisons also measured zero difference; all six editor gates
passed, including safe fallback where Vulkan runtime shaders are unavailable.
That fallback is not Vulkan material execution. Both x86 v3 inventories were
freshly regenerated with the same 13-slot observation and root source blocker.
Evidence uses the corresponding `out/mme-ray-material-rdp-final-native-x86-*`
logs and inventory files. Together with the independent coverage suite, the
final focused scope is 29 passes on x64 and 21 passes/eight capability skips
on x86, with no remaining failures in these final runs.

These native results cover the bounded public scenes and isolated Ray material
child. They do not certify the original arithmetic clip expression or a complete
Ray scene on RHI. The earlier intermittent Vulkan/Ray crash observation also
remains open; see the preceding subeffect batch's stability note. This batch
makes no full-Ray or general FX9 compatibility claim.

## C3 root-effect baseline (2026-11-19)

The refreshed inventory uses the local `ray.fx` with SHA-256
`602f106f1a30cc3c77f27d27ffadd9a108228fc70a9a105c638f2176071408b4`.
Build `mme_ray_smoke_test` and `mme_offscreen_turn_test` with
`MIKUDANCESTUDIO_RAY_TEST_EFFECT` set to that file. Run
`ctest -C Release -R '^mme_ray_(shared_)?requirements$' --output-on-failure`
in the build directory. Both gates passed on a hidden Windows x64 DX9 HAL
device. They write `mme-ray-requirements.txt` and
`mme-ray-shared-requirements.txt` locally; Ray's sources and scene assets
remain external.

| Measurement | Result |
| --- | --- |
| Root script | 39 resource records, selected `DeferredLighting` technique, 31 successful `Draw=Buffer` calls; main target, depth and viewport restored |
| Shared resource turn | `MaterialMap` selected the expected child, with the native repeat-boundary and first-draw regression passing |
| Highest native pixel binding count | `DeferredLighting/ShadingTransparent` uses 13 bindings in slots 0–12, measured from the compiled FX9 shader |
| Strict importer, native-expanded root | `MME_legacy_static_initializer` at `ray.fx:61`, `mSSAOScale`. The initializer depends on live controller values |
| Cross-platform metadata import | `mds_effect_cli inspect` describes 170 parameters, 39 targets, 40 sampler declarations and 31 passes. Target names and pass declarations match the DX9 inventory in order |
| Portable instance initialization | `MME_runtime/mSSAOScale/default_reference_or_function` on the controller-derived static initializer |
| Shader specialization and sampler states | 23 passes carry FX9 compile arguments, beginning with `ShadowBlurX`. 18 sampler declarations have states outside the execution profile. Examples are `Gbuffer1Map` min/mag `NONE` and the black border on `BloomSamp1st` |

The public parser regressions cover nested default expressions, integer-vector
target dimensions, source sampler states and arguments to compiled pass entries.
The source inventory retains all declarations. Execution still checks sampler
states and the 16-slot layout limit. The current inventory distinguishes the
40 declarations across the effect from the maximum of 13 live bindings in a
single DX9 pass.

A generated DX9 fixture on NVIDIA TITAN Xp confirmed that changing an effect
parameter from 0 to 1 changes a static `lerp(0.25, 0.75, Control)` from
`0x404040` to `0xBFBFBF` in 8-bit RGB readback. Another generated fixture
applied min/mag `NONE` with either point or linear state inherited. The effect
set both states to 0 in each case. The sampled texel matched explicit point
in that fixture. Portable execution still requires qualification of `NONE`,
pass-local sampler allocation and compile arguments. The native root gate
covers an empty scene and the separate material turn. Root lighting and final
composition require a portable execution comparison with live controller inputs.

### Controller-derived shader initializers

Shader-private non-const statics now initialize in compiled HLSL from the
current draw's bound parameters. The existing host default and shared parameter
ABI keeps these values private. The public layout fixture changes its host
parameter after device replacement and checks alpha in every pixel. The
DX11 and DX12 WARP runs and hardware Vulkan on TITAN Xp passed this check
with the existing strict repeat, MRT and HDR comparisons. The local software
Vulkan gate could not start because the installed loader exposes no software
device.

The Ray instance now advances past `mSSAOScale`. Its next initializer
diagnostic is `MME_runtime/BloomScale/default_reference_or_function` on the
`static const` expression that reads the viewport aspect. The native-expanded
strict importer advances to the `FogMap` scene-target annotation. Both hidden
DX9 inventories still pass. Pass specialization, sampler allocation and
unsupported target/state semantics continue to block full root execution.

### Viewport constants and target declarations

The portable initializer now accepts the original Ray root effect. Shader
compilation owns viewport-dependent `static const` declarations such as
`BloomScale`. Host defaults still resolve earlier constants that the CPU can
evaluate. A generated DX9 pixel test confirmed that a chained static vector
and scalar follow a changed effect parameter. The shared FX layout fixture
verified the same initialization pattern with `VIEWPORTPIXELSIZE`, resizes
and device replacement on DX11 WARP, DX12 WARP and hardware Vulkan.

The scheduler evaluates constant expressions in target clear annotations
such as the `EnvLightMap` clear color. It retains the native clamp and
8-bit truncation before using the value in a render pass. It accepts the
fixed two-component `Dimensions` used by the cascade shadow targets and
rejects conflicts with the separate width, height or viewport ratio annotations.
The parameter, target and schedule tests passed.

On the original root effect, scheduling now stops at
`MME_schedule/target_format/SSAOMap/A8`. Shader lowering independently
stops at `MME_shader_sampler_budget` before it reaches individual passes.
The native comparison needs alpha-only `A8` and luminance `L8` channel
semantics, `R32F` cascade targets, and binding allocation for the samplers
reachable from each specialized pass.

In the hidden DX9 probe on TITAN Xp, all three formats reported render-target
support. Point sampling an uploaded byte value of 127 and writing to RGBA8
gave ARGB `0x7F000000` for `A8` and `0xFF7F7F7F` for `L8`. An uploaded
red value of 0.25 in `R32F` gave `0xFF40FFFF`. These channel values provide
references for render-to-texture and sampling tests on the portable backends.

### Root rendering with generated inputs

The source-only FX renderer compiles the tested Ray configuration's 31
`DeferredLighting` passes. Pass-local sampler bindings keep the 13 inputs
of `ShadingTransparent` within the shared 16-slot layout. The FX profile
retains HLSL 2018 component-wise conditionals, legacy pixel coordinates,
and sampler arguments specialized by pass. The portable runtime binds
three-component standard vectors and can leave unused unsupported semantic
declarations at their instance values. Referenced unsupported semantics
still fail preparation.

`L8` uses a native R8 attachment, `R32F` uses a native float attachment,
and `A8` uses the alpha channel of an RGBA8 attachment. Shader bindings
present the measured DX9 channels for these formats. The generated
`ChannelTargets.fx` regression covers these channels, point sampling,
black borders, legacy `NONE` min/mag and mip values, stencil and repeated
submission after resize and device replacement.

Replacement buffer passes can initialize their scratch colors at first
write. Pixels outside the draw coverage start at zero. For a single-sample
RGBA or HDR buffer draw gated by read-only stencil, the scheduler can copy
the initialized destination to a separate attachment before point sampling
it. Ray's `SSSSBlurY` uses this route. The RHI validates each attachment
dependency, including the copy, before drawing.

The optional external argument to `mme_render_gpu_test` runs this Ray case
with a locally supplied `ray.fx`. For the tested configuration the command
is `mme_render_gpu_test <dx11|dx12|vulkan|metal> <dxc> <evidence-directory> <ray.fx>`.
The harness initializes GBuffer attachments 2–8 and the three auxiliary
lighting attachments after scene capture. It preserves the original 31
Draw=Buffer calls and uses shared frame assembly to execute them. The frame
has 57 GPU passes including the generated input clears and the stencil
color snapshot. The test verifies alpha and byte-identical repeat
submission, then writes the 64 × 48 final RGBA image and a PPM preview.

| Offscreen comparison on TITAN Xp | Result |
| --- | --- |
| Complete root with generated inputs | DX11 and DX12 agreed on all 12,288 bytes. Vulkan differed in 1,260 bytes by at most 2. |
| Original `ShadowBlurX/Y`, patterned input | DX11, DX12 and Vulkan agreed on all 3,072 luminance bytes per pass. |
| Original HDR tone mapping and FXAA, isolated with bright generated input | DX11 and DX12 agreed on all bytes. Vulkan differed in 1,297 bytes by at most 2. |

The empty-carrier run with no generated inputs reaches `ShadowMapGen`
and reports `sample_before_write` for the missing GBuffer producers.
Ray's `material_2.0.fx` draws those buffers in its material turn. The
`skylighting_none.fx` object script clears the three auxiliary lighting
targets. The real scene below exercises those producers, the shadow
cascades and the visibility turns with actual geometry.

### Real PMX scene and point-light execution

The opt-in `mme_ray_scene_test` runs the editor's scene producer and effect
assembler on the original Ray assets. The scene uses Sour Miku, the
`ray.x` carrier, `Main/main.fx` in the main material slot and the supplied
sky hemisphere PMX. `DefaultEffect` selects `material_2.0.fx`, four PSSM
casters, SSAO visibility and `skylighting_none.fx`. The material emits two
four-output draws per subset. The sky effect clears the auxiliary lights
in its object script. The root runs all 31 original buffer passes and
produces a 320 × 240 final image. This path uses the GBuffer and shadow
textures written by the scene's original shaders.

The test checks that seven GBuffer attachments, all four cascades and the
SSAO visibility attachment have producers before `ShadowMapGen`. All
seven GBuffer readbacks show material coverage on the three tested
backends. Raw readback shows geometry in the two near cascades in this
scene. The far cascades remain at their clear value. The SSAO alpha reads
back as 255 with the original visibility shader configured to one.

The point-light variant uses the supplied `PointLight.pmx`, a position of
{0, 15, -8}, and the PMX's `R+` morph to control the lamp. Ray selects the
default point-light effect for its light turn. Its original material pass
writes diffuse, specular and transparent light into three RGBA16F targets
with additive color blending. Their measured peak values on all three
Windows backends were 6.015625, 0.372802734375 and 3.046875. Finite values
read back zero with the lamp off. The original specular pass produced
48 NaN components across 16 transparent-only pixels on all three backends.
The test retains and compares that mask through the lamp toggle. DX9
comparison is pending for those pixels.

| Windows hardware at 320 × 240 | DX12 versus DX11 | Vulkan versus DX11 |
| --- | --- | --- |
| Original PMX scene, 261 passes | Byte-identical RGB | 262 RGB channels exceed 2/255, maximum difference 58/255 |
| Point light on, 270 passes | Byte-identical RGBA | 145 channels exceed 2/255, maximum difference 32/255 |

Side-by-side frames, including enlarged crops of the model, show the same
composition and lighting response. On/off changes 6,030 final channel
values on DX11 and DX12 and 6,002 on Vulkan. The comparisons leave the
raw difference counts in the report. Turning the light off again
restored the original image byte for byte on each device. The local
evidence is under `out/evidence/c3-real-*` and `out/evidence/c3-toggle-*`.

Build the opt-in `mme_ray_scene_test` target from the portable editor
build directory. Run it as
`mme_ray_scene_test <dx11|dx12|vulkan|metal> <dxc> <res/assets> <ray-dir> <model.pmx> <evidence-dir> [toggle]`.
`toggle` runs the same prepared scene on one device through light off,
on and off again. The app's source loader also checks a missing assigned
effect and the test verifies that a failed build preserves the scene
cursor and the caller's previously prepared frame. The evidence contains
schedule reports, raw attachments and final PPM previews.

The production Metal path selects the native attachment-only
depth/stencil format for these FX depth surfaces. Metal execution still
requires a macOS device. The isolated DX9 HAL still reports
`0x8876086C`, so the DX9 frame oracle and native same-frame fallback
remained unverified in that run. The same-scene hardware results follow below.

## Same-scene DX9 reference, Metal status and frame recovery

The hidden native harness loads the x64 MikuMikuDance 9.32 executable and its
original MMHack and MMEffect DLLs. The reference used the D3D9Ex HAL on an
NVIDIA TITAN Xp with the test fixture's managed-allocation adapter. The
ordinary D3D9 HAL returned `D3DERR_NOTAVAILABLE` during setup. This run
covers draws and readbacks on Ex. Managed-pool eviction and reset have
separate coverage.

Both paths load Sour Miku, the Ray accessory, the hemisphere sky and one
point light. They assign `Main/main.fx`, `ray.fx` and `Sky with box.fx` to
the same objects. They use a 320 × 240 frame, a 128 × 128 shadow map and the
same camera, light bone and red morph. The lamp is off, on, then off again on
one device. Original MMD executes ten rendering turns with 31 fullscreen
draws per frame. DX11, DX12 and Vulkan submit 270 passes per frame, including
the 31 root passes. Each of the four paths restores both its final RGBA
image and raw half-float specular attachment byte for byte when the lamp
is turned off again.

| Reference / candidate | Unlit RGB channels over 2/255 (maximum) | Lit RGB channels over 2/255 (maximum) | Specular NaN components, reference / candidate |
| --- | ---: | ---: | ---: |
| Original DX9 / DX11 | 3,819 (217) | 3,669 (208) | 0 / 48 |
| Original DX9 / DX12 | 3,819 (217) | 3,669 (208) | 0 / 48 |
| Original DX9 / Vulkan | 3,841 (217) | 3,675 (208) | 0 / 48 |
| DX11 / DX12 | 0 (0) | 0 (0) | 48 / 48, identical locations |
| DX11 / Vulkan | 228 (46) | 145 (38) | 48 / 48, identical locations |
| Original DX9 / Metal | Pending native Metal hardware run with these assets | Pending | Pending |

Omitting the sky material previously put 225,495 unlit DX11 channel values
outside tolerance against the original. The first different background sample
appeared in root pass 13, `ShadingTransparent`. The same sky effect now
compiles its static `float3x3` rotation in shader code. The top-left RGB
components of that pass read back as FP16 `0x3bfd` on both DX9 and DX11,
and the final top-left RGBA is (243, 244, 243, 255) on all four paths.

The side-by-side frames show matching background, model placement and red
light response. Local differences remain on the model. The original has
finite values throughout the specular light MRT. The three newer backends
agree on 16 pixels with NaNs in all three color channels. With the lamp on,
the finite RGB peak is 0.396484375 on the original and 0.372802734375 on
the newer backends. Alpha matches across the final frames. The automated
visual and specular checks against the original remain open.
All 16 exceptional pixels also differ in the final image. The unlit DX9/DX11
comparison has 1,468 differing pixels over 2/255, and the lit comparison
has 1,561. Further material and coverage differences extend beyond the NaN mask.

The hidden Win32 editor test removes a live material file during PMX
playback. It exercises both whole-model and subset assignments through the
normal file watcher, including its grace poll. The fallback frame advances
the cursor from 0.40 s to 0.45 s, performs one DX9 scene draw, submits zero
RHI frames and uploads the current CPU geometry. Restoring the file at the
same path returns presentation to the selected backend. The portable Ray
test separately fails an assigned Ray source, restores it on the same device
and compares the recovered image, scene time and model publication.
These exercise two host entry points. The Qt Ray scene has no native DX9
presentation fallback on macOS or in this portable harness.

### Reproduce offscreen

Use the same Ray distribution and PMX on each machine. The SHA-256 of
`ray.fx` is `602f106f1a30cc3c77f27d27ffadd9a108228fc70a9a105c638f2176071408b4`.
The PMX SHA-256 is `4542728612d1055186dc500bfc897cf458ce5530a87bb2c84de1dfeffeb6e5fa`.
The fixtures reference local copies of the original binaries and models.

```text
native_scene_render_test --original <mmd.exe> --mmhack <MMHack.dll> --mme <MMEffect.dll> --output <dx9-dir> --model <model.pmx> --ray-dir <ray-dir> --hardware-vp 1
mme_ray_scene_test <dx11|dx12|vulkan|metal> <dxc> <res/assets> <ray-dir> <model.pmx> <candidate-dir> toggle
python code/tools/analyze/compare_ray_frames.py <dx9-dir> <candidate-dir> <comparison-dir> --require-parity
```

Build `native_scene_render_test` and `editor_frame_test` in the Windows legacy
configuration. Set `MDS_TEST_DX9EX=1` to reproduce the tested Ex profile.
Set `MDS_SELF_SHADOW_PMX` to the model and run CTest with
`-R ^editor_missing_effect_` for the three playback recovery cases.
Build `mme_ray_scene_test` explicitly in the portable Qt build. On macOS,
use the Metal-enabled build and a native DXC. Record the adapter printed
by the executable. An earlier Metal run on generated assets does not cover
this scene.

Set `MDS_RAY_TRACE=1` to save every bound color attachment after each unlit
root draw and the material MRT draws. `MDS_RAY_PIXELS` accepts semicolon-separated
final-frame coordinates such as `0,0;184,109;150,63;152,84;154,184`. The
tracers map pixel centers into smaller targets and write the underlying
component bytes in RGBA order. Read `off/material-samples.txt` and
`off/root-samples.txt` alongside the schedule.
The comparison tool writes labeled PNGs and `comparison.json` before it
returns a parity failure. Local evidence for this run is under
`out/evidence/c3-sky-*` and `out/evidence/c3-parity-*`.

### Static pose, empty edge techniques and SM3 square roots

The original frame-zero harness poses and skins Sour Miku before a Bullet
step. The portable reference now selects the same static pose before import.
Previously two triangles from subset 8 covered (184,109) only in the modern
fixture. For example, vertex 22431 had Y=11.694744 there and Y=11.712513 on
DX9. Matching the pose removes that coverage discrepancy. A second draw at
the same pixel came from the host outline. The production effect path now
resolves the subset's main assignment for both the edge and projected shadow
techniques. An absent technique forwards the host draw, an explicit empty one
consumes it, and an active custom auxiliary pass reports an unsupported frame.
At (184,109) the final unlit RGB is (236,236,237) on DX9 and (236,236,236)
on DX11. The previous DX11 value was (19,20,31).

At (150,63) transparent geometry covers a pixel with no opaque normal write.
Ray's normal decoder can take the square root of a negative argument there.
D3DX's SM3 square root uses RSQ and RCP for a varying argument. Native RSQ
takes the magnitude of its source. The public MRT fixture exercises both
`sqrt` and `rsqrt` with varying negative inputs and compares the raw FP16
attachments to DX9. The FX9 translator preserves that instruction behavior.
All 48 exceptional specular components are finite across off/on/off and
resource recovery. The original and all three modern backends measure a lit
FP16 specular peak of 0.396484375 and a zero unlit peak.

These captures use a TITAN Xp at 320 × 240. A pixel counts once if any
RGB channel differs by more than 2/255. Alpha matches throughout.

| Comparison | Unlit pixels over 2 (max channel delta) | Lit pixels over 2 (max channel delta) |
| --- | ---: | ---: |
| Original D3D9Ex / DX11 | 749 (180) | 814 (179) |
| Original D3D9Ex / DX12 | 749 (180) | 814 (179) |
| Original D3D9Ex / Vulkan | 785 (180) | 856 (178) |
| DX11 / DX12 | 0 (0) | 0 (0) |
| DX11 / Vulkan | 109 (52) | 88 (69) |

The side-by-side frames agree on the sky, silhouette and light response at
scene scale. The automated visual gate still fails against the original.
At (154,184) in subset 8, the encoded normal (149,69,248,0) and FP16 depth
match. The sampled GBuffer color is (128,121,127,37) on the original and
(115,112,120,37) on DX11. The following material comparison traces this
difference upstream of the root shader.

The hidden editor's missing-file playback recovery and the portable Qt MME
regressions passed. The public generated effects also passed on DX11/DX12
WARP and Vulkan lavapipe 26.2.6. Chrome's SwiftShader returned
`render_texture_format_not_supported` for that suite. Native Metal still
needs this PMX, the same Ray assets
and the independent DX9 captures on Apple hardware. The current sources,
FP16 readbacks, paired PNGs and JSON reports can be reproduced using the
commands above. Local results are under `out/evidence/c3-pixel-*` and
`out/evidence/c3-compare-dx9-*`.

### Subset 8 at (154,184) — authored filters and alpha coverage

The original D3D9Ex and DX11 runs load byte-identical 2048 × 2048 RGBA8
albedo at level zero. The original texture uses linear autogeneration.
Explicit-LOD readback exposed all twelve levels down to 1 × 1. The lower
levels differ from the portable box-filtered chain by up to three RGB units
and two alpha units on the TITAN Xp.

Ray's material GBuffer samples albedo and alpha with 16× anisotropy.
Its main scene pass samples the same image with linear minification,
magnification and mip interpolation. The two filters put this pixel on
opposite sides of Ray's 0.999 alpha threshold. The original GBuffer
receives an opaque material sample while the main scene target retains
the sky. The first root draw to use this difference is `ShadingTransparent`.

| Unlit DX11 experiment | Transparent GBuffer RGBA | Final RGB |
| --- | --- | --- |
| Original D3D9Ex reference | 128,121,127,37 | 225,225,224 |
| Trilinear in both passes, portable mips | 115,112,120,37 | 46,45,45 |
| Trilinear in both passes, captured original mips | 114,110,119,37 | 45,44,44 |
| Authored filters, portable mips (shipping path) | 129,123,128,37 | 225,225,225 |
| Authored filters, captured original mips | 128,121,127,37 | 225,225,225 |

Forcing anisotropy on the main pass as well makes the final pixel dark
again, RGB (44,43,44). The captured mip substitution isolates the residual
GBuffer color difference. Production uses the PMX's own texture and generated
mips. The public layout fixture checks independent anisotropic, point and
trilinear samplers of one texture through the viewport sampling policy.

On the same 320 × 240 frame, the unlit/lit counts below measure pixels with
at least one RGB channel over 2/255 relative to the original.

| Backend | Before (unlit / lit) | After (unlit / lit) | After, peak delta (unlit / lit) |
| --- | ---: | ---: | ---: |
| DX11 | 749 / 814 | 174 / 182 | 71 / 83 |
| DX12 | 749 / 814 | 174 / 182 | 71 / 83 |
| Vulkan | 785 / 856 | 386 / 421 | 181 / 179 |

DX11 and DX12 produce identical final frames. All three backends restore
the unlit frame after a light toggle and reproduce the export pixels with the
viewport sampling policy after an effect reload. Alpha matches the original
throughout, the specular attachments are finite, and the lit peak agrees at
0.396484375. The full-frame visual gate against DX9 remains open on each
backend. The largest remaining unlit DX11 difference is at (162,130).

Before the driver qualification below, the Vulkan transparent GBuffer color
at (154,184) was (128,122,127,37).
The opaque draw leaves that texel unwritten, and the final unlit RGB is
(44,45,45). The discrepancy starts at material alpha coverage, before root
composition. The existing [material sampling tests](RHI_MATERIAL_SAMPLING.md)
also record cross-API differences with native anisotropy and multiple mips.
This PMX still awaits a native Metal comparison.

Run the offscreen commands above with `MDS_RAY_PIXELS=154,184` and
`MDS_RAY_TRACE=1`. Local reference, candidate and paired captures are under
`out/evidence/c3-mips-dx9`, `out/evidence/c3-authored-*` and
`out/evidence/c3-authored-parity-*`.

### Vulkan mip weights at the transparent edge

On Windows with a TITAN Xp and NVIDIA 576.88, the opaque material triangle
starting at index 96216 covers (154,184) on DX11, DX12 and Vulkan. Single
triangle replay yields identical 32-bit UV and derivative words on all three:

| Shader input | X | Y |
| --- | ---: | ---: |
| UV | 0.687264621 | 0.954808116 |
| ddx(UV) | 0.00297838449 | 0.0291931033 |
| ddy(UV) | 0.0463837385 | 0.0484970808 |

Feeding the DX11 words to `SampleGrad` on the other devices reproduces their
implicit samples. DX11 and DX12 return alpha 1, while native Vulkan returns
0.990630984. All three return 1 at explicit LOD zero. Replacing each uploaded
mip with a constant channel marker isolates its contribution. The entries
below are weights for mip 5 / mip 6, rounded to four decimals. Other mips
have zero weight at these footprints.

| Change in footprint, in octaves | DX11 and DX12 | Vulkan native | Vulkan FX9 after qualification |
| ---: | ---: | ---: | ---: |
| −0.50 | 1 / 0 | 1 / 0 | 1 / 0 |
| −0.25 | 1 / 0 | 1 / 0 | 1 / 0 |
| 0 | 1 / 0 | 0.5078 / 0.4922 | 1 / 0 |
| +0.25 | 0.5000 / 0.5000 | 0 / 1 | 0.5000 / 0.5000 |
| +0.50 | 0 / 1 | 0 / 1 | 0 / 1 |

The qualified Vulkan sampler uses a −0.25 mip LOD bias on Windows, PCI
`10de:1b02`, Vulkan driver version `0x90160000` (576.88), for mipmapped FX9
sampler blocks specifying anisotropic min, mag and mip with maximum 16.
Each binding identifies its source, and the native sampler cache distinguishes
both variants. Switching the same device back to native sampling reproduces
alpha 0.990630984. Reapplying the FX9 binding restores alpha 1.

The 720-case public matrix exposed the danger of applying this offset
globally. It resolved all 60 previously failing 16× cases but broke 72
previously matching 1× cases. The separate `fx9-16x-gate` exercises the
shipping binding with generated textures, multiple mips, perspective, wrap
and clamp, and alpha clipping. Its 36 DX11/DX12/Vulkan comparisons pass
byte-for-byte on this configuration. The native matrix still reports its
original differences.

| Vulkan compared to original DX9 | Unlit pixels over 2 (peak) | Lit pixels over 2 (peak) |
| --- | ---: | ---: |
| Native sampler | 386 (181) | 421 (179) |
| Nearest mip control with authored min/mag | 360 (172) | 418 (178) |
| Qualified FX9 sampler | 197 (71) | 198 (84) |

The Vulkan opaque GBuffer now contains (129,123,128,37), identical to DX11.
The unlit final RGB is (225,225,225), one blue unit from the original.
Fresh original D3D9Ex off/on/off readbacks matched the preceding reference
byte-for-byte. A later diagnostic attempt to read pre-clip alpha on DX9
could not create an Ex device. The raw alpha measurements above come from
the three modern APIs.
All final alpha bytes match the original, the lit HDR specular peak remains
0.396484375, and light toggling and effect recovery reproduce the unlit frame.
The full-frame visual gate against DX9 still reports differences.

To reproduce, append `probe 8 154 184` to the Ray scene command in place of
`toggle`. Give the Vulkan invocation the DX11 `sampling-inputs.txt` as its
last argument to replay the six float words. The probe uses private targets
and an independent renderer. `material-probe.txt` records the covering index,
inputs, alpha and mip weights. Set `MDS_RAY_NEAREST_CONTROL=1` with `toggle`
to save the independent nearest-mip experiment. The ordinary `final.rgba`
continues to contain the original Ray shader output. Local evidence is under
`out/evidence/c3-sweep-*`, `c3-foot-dx9` and `c3-qualified-*`.

### Tone-map dithering and the FXAA edge at (162,130)

The unlit DX9 and DX11 captures agree at this pixel through
`DeferredLighting/ShadingTransparent` (root pass 13). Its RGBA16F value is
(0.99853515625, 0.99853515625, 0.99853515625, 10024). Pass 30 adds Ray's
screen-space dither and writes luminance to alpha. Before the fix, the
center luminance was 0.958984375 on DX9 and 0.9609375 on DX11.

The FXAA edge search explains how this small difference affects the final
RGB. On DX9 the positive endpoint at 4.5 texels has a luminance difference of
0.239907, above its 0.238723 threshold. DX11 measured 0.239205, just below
its 0.239355 threshold, and extended the search to 20.5 texels. The resulting
0.32-texel shift moved the final sample toward the dark side of the edge.

D3DX lowers varying sine to a range reduction followed by SM3 `sincos`.
The pixel shader bound by original MME in pass 30 contains both dither
samples and uses 0.159154937, 0.5, 6.28318548 and −3.14159274 for each.
The FX9 translator now emits the same two multiply-adds and fractional part
for sine arguments that directly use a non-uniform function parameter.
The CC0 scalar-target fixture exercises both signs at a varying angle of
2²⁰ radians and a literal at the same angle. The import test also covers
vectors, nested calls, effect parameters and user-defined functions.

Range reduction alone left a Vulkan difference. A 320 × 240 fullscreen
probe gave bit-identical UV coordinates on DX11 and Vulkan at every pixel.
The first two-component dot product differed at 16,638 pixels. At (162,130)
the values were 66.2509994506836 and 66.25100708007812. Multiplying the X
components first and accumulating Y with an explicit multiply-add reproduced
the DX11 dot at all 76,800 pixels on both devices. The FX9 translation uses
this order for a two-component dot directly inside a varying sine.

On the TITAN Xp, the number of unlit DX11 pixels with all four tone-mapped
FP16 components bit-identical to DX9 increased from 15,852 to 74,837 of
76,800. The preceding transparent attachment had 74,655 matching pixels
both before and after the change. At (162,130), all four tone-mapped words
now match and the final unlit RGB is (237,237,238).
On Vulkan the range reduction alone produced 45,863 bit-identical
tone-mapped pixels. Preserving the dot accumulation order raised that to
74,829 and restored the same final RGB at (162,130).

| Backend on TITAN Xp | Unlit pixels over 2/255 (before → after) | Peak RGB error | Lit pixels over 2/255 (before → after) | Peak RGB error |
| --- | ---: | ---: | ---: | ---: |
| DX11 / DX12 | 174 → 128 | 71 → 40 | 182 → 162 | 83 → 83 |
| Vulkan | 197 → 139 | 71 → 40 | 198 → 170 | 84 → 83 |

The remaining errors exceed the full-frame visual gate. Final alpha agrees
at every pixel, the lit specular peak remains 0.396484375 and turning the
light off again restores the initial frame.

The largest remaining unlit D3D difference is at (161,57), where the
original subset 24 color write is (32,23,14,37) and the DX11
`Gbuffer5RT` readback is (59,41,39,37). The other three attachments of
that MRT match at the same pixel, including the binary16 depth. This
color difference is already present before tone mapping.

The public Vulkan fixture completed all 36 submissions, including resize,
device replacement, unload and repeated rendering, on a retry. The first
invocation exited after writing the HDR case and before recording the scalar
target result. Its Windows dump shows a fault on an NVIDIA worker thread
after the Vulkan loader had unloaded. The cause of this intermittent exit
remains open. The public execution fixture also passed on both D3D hardware
backends and their WARP devices. Metal has no new measurement in this run.

For a local comparison, run the offscreen `toggle` fixture above with
`MDS_RAY_TRACE=1`. Each `off` directory includes `transparent.rgba16f` and
`tonemapped.rgba16f` at 320 × 240, tightly packed RGBA binary16. The alpha
channel in the latter is the FXAA input luminance. Use
`code/tools/analyze/compare_ray_frames.py` on the normal off/on/off output directories
for final RGB, alpha, specular and visual results.

### Non-power-of-two material maps at (161,57)

On the TITAN Xp the original MMD draw for Sour Miku subset 24 binds a
512 × 512 albedo texture for the 500 × 500 source `saku.png`. Its sampled
mips 7 and 8 are 4 × 4 and 2 × 2. The previous portable file path built
its mip chain directly from the decode and sampled 3 × 3 and 1 × 1 at
those levels. The portable model and accessory producers now apply MMD's
power-of-two extent and D3DX triangle filter with ordered dithering before
generating mips. The original decode remains available for reload.

The isolated DX11 triangle starts at index 294783. Its UV, gradients,
view depth (43.3259811) and authored alpha (1) agree before and after the
change. The weights of mips 7 and 8 changed from 0.3438 / 0.6562 to
0.2734 / 0.7266. All 1,048,576 bytes of the prepared base level match the
texture bound by the original draw. At levels 7 and 8 the portable box
filter differs from the DX9 driver's autogeneration by at most 2 and 3
UNORM8 steps respectively. A control replay of the same triangle with
only its albedo binding switched to the DX9 mip chain reproduces the
original RGBA write exactly.

| At (161,57) | Original DX9 | Previous DX11 | Updated DX11 / DX12 / Vulkan |
| --- | --- | --- | --- |
| Material color attachment | (32,23,14,37) | (59,41,39,37) | (33,24,14,37) |
| Unlit final RGB | (81,68,51) | (112,93,91) | (82,69,51) |

| Backend | Unlit pixels over 2/255 (before → after) | Peak RGB error | Lit pixels over 2/255 (before → after) | Peak RGB error |
| --- | ---: | ---: | ---: | ---: |
| DX11 / DX12 | 128 → 95 | 40 → 27 | 162 → 120 | 83 → 83 |
| Vulkan | 139 → 110 | 40 → 36 | 170 → 129 | 83 → 83 |

The unlit samples at (154,184) and (162,130) still match original DX9 on
all three backends. Final alpha matches throughout. Switching the light
off again and recovering from a missing effect both restore the first
frame byte for byte. The independent lit difference at (169,58) remains,
with original RGB (215,12,13) and modern RGB (226,95,96). The red specular
light component at this pixel is exactly 0.025054931640625 on all four
APIs. Compare the remaining light targets and the subsequent root passes
at the same pixel to locate the first lit divergence. The full-frame visual
gate remains open. This run covered Windows and the TITAN Xp.

The public `p4_scene_frame_contract` case loads a generated PMX with a
3 × 3 BMP and verifies the 4 × 4, 2 × 2 and 1 × 1 levels published to the
renderer. To repeat the real-asset control, enable `MDS_RAY_TRACE=1` and
`MDS_RAY_TEXTURE_SUBSET=24` for the hidden original DX9 fixture. Set
`MDS_RAY_PROBE_NATIVE_MIPS` to its `off` directory and run the modern
fixture with `probe 24 161 57`. The optional `albedo-comparison.txt`
records each mip difference and the two isolated material writes.

### Model mip rounding and the lit edge at (169,58)

With the point light on, original DX9 writes RGB (215,12,13) at this hair
edge. DX11 previously wrote (226,95,96). The first relevant difference is
in the color written by material subset 24. Isolating the triangle at
index 296592 reproduced it. The first two light outputs, including
specular, agree exactly at this pixel. The third incorporates the material
color and already differs before the root effect runs.

| Lit sample at (169,58) | Original DX9 | Previous DX11 | Updated DX11 |
| --- | --- | --- | --- |
| Subset 24 color, RGBA8 | (81,55,62,37) | (82,56,63,37) | (81,55,62,37) |
| Point light, red in slots 0 / 1 / 2 | 1.0390625 / 0.02505493 / 0.35522461 | 1.0390625 / 0.02505493 / 0.359375 | Same as DX9 |
| Transparent composite, red (pass 13) | 0.35522461 | 0.35913086 | 0.35522461 |
| Tone-mapped luminance (pass 30) | 0.25073242 | 0.25122070 | 0.25073242 |
| FXAA output, RGB8 (pass 31) | (215,12,13) | (226,95,96) | (215,12,13) |

Pass 30 already agreed in green and blue. In the DX9 tone-mapped image,
the first positive FXAA search sample has an absolute luminance difference
of 0.178467, above the 0.177185 edge threshold. The previous DX11 values
were 0.176147 and 0.177063, extending the search and blending more of the
bright neighbor into the result. The updated DX11 input reproduces the
original endpoint decision. DX12 and Vulkan also reproduce the original
final RGB at this pixel with the light on and off.

The model-file mip recipe reproduces the linear RGBA8 quantization
measured on the TITAN Xp with driver 576.88. A generated 64 × 64 texture
covers all 1,021 possible four-texel channel sums. Separate 1024 × 1 and
1 × 1024 textures cover both two-texel tails. All 29 levels match hidden
DX9 readback byte for byte, including alpha. The real `saku.png` upload
also matches the original on all ten levels. The shared renderer prepares
these mips from the decoded model or accessory file on the CPU.

| Backend on TITAN Xp | Unlit pixels over 2/255 | Unlit peak | Lit pixels over 2/255 | Lit peak |
| --- | ---: | ---: | ---: | ---: |
| DX11 / DX12 | 95 → 69 | 27 → 17 | 120 → 74 | 83 → 27 |
| Vulkan | 110 → 86 | 36 → 37 | 129 → 79 | 83 → 35 |

Final alpha matches throughout. All three backends restore the initial
frame after toggling the light and after a missing-effect retry. At
(162,130) all three still match DX9. At (154,184) unlit D3D now reads
(224,224,224) against (225,225,224), within the existing two-step
tolerance. At (161,57) D3D now matches DX9 in both states and Vulkan
differs by one green step. Full-frame visual qualification remains open.
The largest remaining lit D3D difference is at (160,107). The largest
remaining Vulkan difference is unlit at (163,99). Metal was not measured.

Run `rhi_texture_preparation` for the recorded DX9 mip fingerprints,
`rhi_texture_preparation_d3d9_test --model-mips` for a live hardware
comparison, and `rhi_material_sampling` for a generated minified
alpha-threshold draw on DX11, DX12 and Vulkan. For the real scene use
`toggle` with `MDS_RAY_TRACE=both` and `MDS_RAY_PIXELS=169,58` to collect
the two sets of pass readbacks. The comparison sheets for this run are
under `out/evidence/c3-lit-compare-*`.

### Sun shadow generation and the remaining FXAA edges

On the TITAN Xp, replacing just the input to Ray's first bilateral blur
with the original DX9 `ShadowMapGen` R8 readback reproduces both edge
pixels on DX11, DX12 and Vulkan. The receiving backend still runs both
blur passes, lighting, tone mapping and FXAA.

| Final pixel | Original DX9 | DX11 / DX12 | Vulkan | With DX9 shadow input, all three |
| --- | --- | --- | --- | --- |
| Light off, (163,99) | 88,104,96 | 89,104,97 | 65,67,71 | 88,104,96 |
| Light on, (160,107) | 254,180,141 | 253,153,116 | 254,180,141 | 254,180,141 |

At (163,99) the original first-pass shadow byte is 210. At (160,107)
the center is fully lit on all devices, but the blur samples neighboring
texels with different shadow values. In the baseline, the final blurred
shadow at that pixel was 206 on DX9 and 201 on DX11. Substituting the
original shadow input leaves 9 unlit and 10 lit pixels over 2/255 across
the full 320 × 240 frame on each backend. Replaying each backend's own
shadow readback through the same upload reproduces its normal off/on/off
frames byte for byte.

A separate fixed-input draw forms the three-component shadow hash from
integer screen cells. With the same inputs, DX11 reproduced the original
DX9 R8 image. Vulkan differed at 461 pixels. The imported FX9
`frac(dot(value, float3(...)))` now rounds the X product first and
accumulates Y and Z in that order. The new draw matches all 76,800 bytes
on DX11, DX12 and Vulkan. The public `ChannelTargets.fx` regression uses
three generated cells whose reference bytes (0, 183, 96) also hold for
split multiply/add. The previous Vulkan ordering returned 247 for the
first cell. Hardware D3D, Vulkan and both D3D WARP runs pass the fixture.

| Production backend | Unlit pixels over 2/255 | Unlit peak | Lit pixels over 2/255 | Lit peak |
| --- | ---: | ---: | ---: | ---: |
| DX11 / DX12 | 69 → 69 | 17 | 74 → 74 | 27 |
| Vulkan | 86 → 83 | 37 | 79 → 72 | 35 |

Alpha is exact throughout. All three return to their initial frame after
the light toggle and after restoring a missing effect. Full-frame visual
qualification remains open. The two largest edge errors in the table
above persist under production rendering.

The next comparison starts with the original FX9 preshader. Its 368
instructions calculate the light transform and cascade parameters before
the pixel shader reads registers c0–c6. In a diagnostic HDR pass at
(163,99), the fractional shadow texel coordinates were
(0.293457, 0.519043) on DX9, (0.293213, 0.518555) on DX11 and
(0.293945, 0.519531) on Vulkan. The corresponding normalized rotation
seeds were 0.0625, 0.4375 and 0.765625. Compare the native register bytes,
the interpolated view direction and the first projected XY separately.
An experiment substituting D3DX matrix inversion alone increased the
number of lit D3D outliers from 74 to 90.

To repeat the capture, run the hidden native fixture with
`MDS_RAY_TRACE=both` and `MDS_RAY_SHADOW_PROGRAM=1`. Each traced stage
writes `shadow.r8`, `shadow.ps3` and `shadow-registers.bin`. Set
`MDS_RAY_SHADOW_REFERENCE` to the native evidence directory and run the
RHI fixture in `toggle` mode. Each light state writes the independent
control to `reference-shadow-final.rgba`. The normal render in
`final.rgba` feeds `code/tools/analyze/compare_ray_frames.py`. Metal has no measurement
for this change.

## Shadow projection and Windows same-scene qualification

The original Ray effects on Sour Miku pass the existing whole-frame visual
and specular gates on the TITAN Xp. All three Windows backends ran 270 passes
per frame. Each restored the first frame byte for byte after turning the lamp
off again and after restoring a missing effect. Final alpha matches DX9 at
all 76,800 pixels. The lit specular peak is 0.396484375 with zero NaNs.

| Backend | Unlit pixels over 2/255, before → after | Unlit peak, before → after | Lit pixels over 2/255, before → after | Lit peak, before → after |
| --- | ---: | ---: | ---: | ---: |
| DX11 / DX12 | 69 → 25 | 17 → 16 | 74 → 29 | 27 → 15 |
| Vulkan | 83 → 24 | 37 → 16 | 72 → 30 | 35 → 35 |

Both original FXAA edge samples now match DX9 RGB exactly on all three
backends, (88,104,96) at (163,99) unlit and (254,180,141) at (160,107)
lit. In the side-by-side frames the silhouette, background and point-light
response agree. The largest remaining Vulkan lit difference is at (168,98),
with DX9 RGB (221,185,188) and Vulkan RGB (208,150,154).
At that pixel the raw shadow byte is 153 on DX9 and DX11 and 161 on Vulkan.
The other eight shadow samples in its 3 × 3 neighborhood match. This gives
a receiver to trace before the final FXAA pass amplifies the difference.

Four R32F readbacks isolated the light projection from the camera inverse
and the interpolated receiver. All 16 cascade scale and offset values already
matched. The host now reproduces the measured x64 D3DX camera inverse and
direction rounding for these inputs. The FX9 importer preserves cancellation
when translating a uniform vector into a local basis and normalizes its
cross-product axis before rounding the direction cosines. A control using
only the native X and Y projection columns recovered the lit edge. Replacing
only the receiver-depth column left that edge unchanged. After the change
DX11 and Vulkan match the native c0–c5 register bytes. The translation in
c6 is still one binary32 ULP higher.

The public `ChannelTargets.fx` tests the perpendicular translation and the
two normalized axis components across resize and device replacement. It
passes hardware DX11, DX12 and Vulkan and both D3D WARP runs. The CPU tests
compare 162 view/projection pairs and 64 light directions to D3DX on x64.

To inspect the projection, prepare a separate Ray tree.

```text
python code/tools/analyze/probe_ray_shadow_projection.py <ray-dir> <new-probe-dir>
```

Use the copy as the Ray directory in the two offscreen commands above, with
`MDS_RAY_TRACE=1` and `MDS_RAY_PIXELS` set to
`0,0;1,0;2,0;3,0;4,0;5,0;6,0;7,0;8,0;9,0;10,0;11,0;163,99;160,107`.
In `off/root-samples.txt`, root draw 2 slots 0–3 each hold one little-endian
float. Row 0 columns 0–6 expose c0–c6, and columns 7–11 expose the source
light and camera values. Other rows expose view direction XY and projected
XY. The hidden DX9 probe reproduces the original program's 112 register
bytes. Run the final comparison on the unmodified Ray directory.

## Two-view Ray qualification

On 2026-12-02, the original DX9 renderer and the DX11, DX12 and Vulkan
backends rendered Sour Miku and unmodified Ray on a Windows NVIDIA TITAN Xp.
Both camera poses use the same model and point light. The second camera
orbits the model (pitch 0.18 and yaw 0.55 radians, distance −73, vertical
FOV 24°) with directional light (0.65, −0.85, −0.35). The front view
has 2,710 receivers in cascade one. In the orbit view the original selects
cascade one at 1,751 pixels and cascade two at 2,011. The complete orbit
cascade-index images from DX9, DX11 and Vulkan match byte for byte.

At front pixel (168,98), the reconstructed receiver and projection column
match the original. Vulkan rounded the projected X one binary32 ULP higher.
That changed the rotation of the shadow filter by 45° and its raw R8 value
from 153 to 161. The FX9 importer now preserves X, Y, Z, W accumulation for
a varying point projected by a shader-private 4×4 matrix. Vulkan returns
the original lit RGB (221,185,188). A generated projection in
`ChannelTargets.fx` fails against the previous Vulkan importer and passes
on hardware DX11, DX12, Vulkan and both D3D WARP paths with the change.

| Camera and backend | Unlit pixels over 2/255 | Unlit peak | Lit pixels over 2/255 | Lit peak |
| --- | ---: | ---: | ---: | ---: |
| Front, DX11 / DX12 / Vulkan | 25 | 16 | 29 | 15 |
| Orbit, DX11 / DX12 | 56 | 28 | 57 | 63 |
| Orbit, Vulkan | 49 | 28 | 53 | 63 |

All 18 full-frame comparisons pass the existing visual gate. Alpha is
exact, the specular attachments are finite and the second unlit frames
repeat the first byte for byte. Each RHI run also removes and restores an
effect and verifies that the recovered image and scene time match. The lit
orbit image still differs at (142,93), where DX9 RGB is (96,96,96) and
all three RHI backends write (33,33,33). DX9 and DX11 match at this pixel
through draw 30 (HDR tone mapping). In the surrounding 3×3 tone-mapped
neighborhood, only (141,92) differs. At that neighbor in the first cascade,
ShadowMapGen already returns 214 on DX9 and 194 on DX11. Replaying the native
shadow map into the DX11 blur restores (96,96,96) at (142,93) and reduces
the lit frame from 57 pixels over 2/255 to nine, with peak 11. The same
control gives nine pixels and peak 11 with the lamp off. These controls
isolate the largest error upstream of FXAA. The [cascade-one tap trace](#orbit-shadow-filter-at-14192)
records the receiver inputs and all 25 sample weights at (141,92).

### Repeating the comparison on another GPU

The two-view reference ZIP contains DX9 RGBA8 and specular RGBA16F readbacks
and a manifest of SHA-256 hashes. Supply the model with its textures and the
same Ray tree locally. The Windows capture above used reference ZIP SHA-256
`16441f321bd4f7551ed3d689215ae486767568e72477ebf4ba81957e2c3475a2`.
Regenerating it captured identical pixels in two independent runs. To capture
a new reference with the hidden Windows fixture and the original binaries:

```text
python code/tools/capture/qualify_ray_scene.py reference --test <native_scene_render_test.exe> --mmd-dir <MMD-9.32-x64-dir> --model <model.pmx> --ray-dir <ray-mmd-dir> --output dx9-reference.zip
```

For Apple Silicon, use native DXC with SPIR-V support, `spirv-val` on PATH,
Ninja, Xcode Command Line Tools and Python with Pillow. From the repository
root, with the external asset paths and reference ZIP available:

```sh
cmake -S code/cmake/portable-editor -B out/ray-metal -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DMDS_EDITOR_QT=OFF -DMIKUDANCESTUDIO_RHI_VULKAN=OFF -DMIKUDANCESTUDIO_RHI_METAL=ON \
  -DMDS_DXC="$DXC"
cmake --build out/ray-metal --target mme_ray_scene_test
python3 code/tools/capture/qualify_ray_scene.py run --backend metal --test out/ray-metal/mme_ray_scene_test \
  --dxc "$DXC" --ray-dir "$RAY_DIR" --model "$MODEL" --reference dx9-reference.zip \
  --output out/evidence/ray-metal
```

Each run writes the reported adapter, renderer and compiler hashes, per-view
logs, side-by-side images and JSON metrics to a fresh directory. A mismatched
asset or failed comparison exits with an error. The Qt-free build and both
views ran on Windows DX11. Native Apple Silicon results are pending.

## Orbit shadow filter at (141,92)

On the TITAN Xp, the unlit native DX9 and shipping DX11 draws reconstruct the
same receiver XYZ (−2.33269858, 3.43765903, 69.31249237) from depth 69.3125.
Their first-cascade UVs differ by less than one millionth on each axis.
The coordinate hash amplifies this into a different rotation. Ten of 25
sample weights change. At this receiver each weight is exactly zero or one.

| Orbit capture | Filter angle (radians) | Biased receiver depth | Unit-weight taps | Reconstructed / drawn R8 |
| --- | ---: | ---: | ---: | ---: |
| Original DX9 | 2.7979810 | 991.7882690 | 21 | 214 / 214 |
| Production DX11 / DX12 / Vulkan | 0.0490874 | 991.7882080 | 19 | 194 / 194 |
| Experimental affine inverse, DX11 | 4.1233406 | 991.7882690 | 20 | 204 / 204 |

The third row used an experimental CPU inverse. Its 64 affine cases matched
the x64 D3DX oracle, and the camera inverse and light direction recovered
their native values for this pose. DX11 and DX12 then failed the complete
orbit-frame visual gate. Production retains the previously qualified path.

A second experiment evaluated the light basis, its product with the camera
inverse, and the four frustum crop scales and offsets in binary64, then
rounded the result to binary32. The inputs came from the corrected host
parameters and the Ray configuration. Two fixed-pose effect copies isolated
the contribution of these uniforms:

| DX11 lit orbit control | Pixels over 2/255 | Peak RGB difference | RGB at (142,93) |
| --- | ---: | ---: | --- |
| Production | 57 | 63 | (33,33,33) |
| Experimental inverse and binary64 light projection | 30 | 62 | (34,34,34) |
| Also use binary64 cascade crops | 21 | 14 | (96,96,96) |

The last control also restores the native shadow byte 214 at (141,92).
Vulkan gives the same 21 pixels and peak 14. These measurements describe
the fixed-pose experiment. The production implementation and live-motion
results follow below.

### Reproducing the tap trace

Use a separate effect tree and the same model, pose and cascade on both devices.

```text
python code/tools/analyze/probe_ray_shadow_projection.py <ray-dir> <new-probe-dir> --mode taps --pixel 141 92 --cascade 1
```

Set `MDS_RAY_VIEW=orbit` and `MDS_RAY_TRACE=off`. For `MDS_RAY_PIXELS`,
include every coordinate from `0,0` to `24,0`, followed by `141,92`, with a
semicolon between coordinates. Run the hidden native and offscreen candidate
fixtures directly with the probe directory. Draw 1 retains the authored R8.
Draw 2 exports the receiver UV, angle and depth. Draw 3 uses those inputs
to write one column per tap with UV, sampled depth and weight. The comparison
checks that the 25 weights reproduce the authored R8 on each device and
writes each individual sample to JSON.

```text
python code/tools/analyze/compare_ray_shadow_taps.py <dx9>/off/root-samples.txt <candidate>/off/root-samples.txt --pixel 141 92 --output taps.json
```

To isolate preshader precision with another fixed pose, pass its offscreen
schedule to the binary64 control. This reads the camera, light, cascade
extent and Ray configuration and replaces the two uniforms in a separate
root-effect copy. The accuracy of the input camera inverse affects the
result. For the last row of the control table use the experimental inverse
schedule. Repeating this command for another pose uses that pose's schedule.

```text
python code/tools/analyze/probe_ray_shadow_projection.py <ray-dir> <new-control-dir> --mode uniform-control --schedule <capture>/off/schedule.txt
```

## Live FX9 shadow matrices

The FX importer recognizes static 4×4 matrices derived from uniform parameters,
including helper calls, local branches and row-major matrix products. Frame
assembly evaluates these expressions in binary64 from the draw's parameter
snapshot, then rounds the resulting matrix components to binary32 in the
existing effect constant block. Draws with identical input words reuse the
result within the frame. Unsupported expressions retain their authored HLSL.
The affine camera inverse follows the D3DX operation order and checks the
residual before publishing the result.

On 2026-12-02, Sour Miku and the original Ray files passed the 320 × 240
DX9 comparison on DX11, DX12 and Vulkan on the Windows TITAN Xp. All three
produced the counts below. The reference ZIP has SHA-256
`16441f321bd4f7551ed3d689215ae486767568e72477ebf4ba81957e2c3475a2`.

| Camera | Point light | Pixels exceeding 2/255 in any RGB channel | Peak RGB delta (8-bit) |
| --- | --- | ---: | ---: |
| Front | Off / off again | 25 | 16 |
| Front | On | 29 | 15 |
| Orbit | Off / off again | 20 | 11 |
| Orbit | On | 21 | 14 |

At (142,93), the lit orbit pixel is RGB (96,96,96) in DX9 and all three
candidates. All 18 comparisons passed the existing visual criterion, with
matching alpha and finite specular readbacks. The largest remaining lit
orbit difference is at (187,85).

`qualify_ray_scene.py run` also runs a motion sequence on one device.
The fixture moves the camera, changes only the sun direction, then changes
only the field of view. It checks the actual receiver matrices bound to
ShadowMapGen and reads finalColor after every change. Restoring the initial
parameters reproduces both matrices and every color byte. All three Windows
backends passed. Metal still needs this sequence and both DX9 comparisons
on Apple Silicon with the matching assets. The command is in
[Two-view Ray qualification](#two-view-ray-qualification).

## Far-cascade camera sweep

The hidden DX9 fixture and offscreen DX11, DX12 and Vulkan fixtures each
render 22 frames on one device. The camera pulls back from distance 135 to
370 at a fixed 12° field of view, then returns to its initial position.
The sun and point light stay fixed. One run captures the authored finalColor.
A separate run uses the cascade-index probe and reads the R8 output of
ShadowMapGen before the blur reuses its target. The mask encodes cascades
one through four as 51, 102, 153 and 204. Cleared pixels read 255.

On the Windows TITAN Xp all 22 cascade maps matched DX9 byte for byte on
each of the three backends. At distance 147, the original selected cascades
two and three at 1,829 and 1,966 pixels. At distance 356, cascades three
and four covered 327 and 313 pixels. Returning the camera reproduced the
initial mask and finalColor exactly on every device.

| Check against DX9 on the TITAN Xp | DX11 | DX12 | Vulkan |
| --- | ---: | ---: | ---: |
| Authored finalColor under the existing visual criterion | 22/22 | 22/22 | 22/22 |
| Signed RGB changes between adjacent frames | 21/21 | 21/21 | 21/21 |
| Selected cascade and output alpha, pixel-exact | 22/22 | 22/22 | 22/22 |

The temporal comparison applies the existing visual metric to the increases
and decreases of each color channel separately. The transition to 345 starts
at 220 and covers a larger camera step than the samples near each boundary.
The two-view front and orbit qualification remains independent.

The first sweep had three frame and four transition failures. Its DX9
fixture aimed the device camera at the orbit center. The editor instead
aims 80 units along +Z from the eye (`SetupFrameWorldTransform`'s device-view
setup in `code/src/render/debug_geometry.cpp`). D3DX rounds the two normalized
bases differently at some distances. Separately, the portable FX9 inverse
could switch to the general inverse as the camera moved away. Its absolute
residual check treated float rounding of the inverse translation as an error
in the camera basis. The FX9 affine translation check now scales with the
terms of each cancelling dot product. The rotation and the general inverse
retain their existing residual limits.

The table uses a fresh original-DX9 capture with the editor camera and the
authored Ray shaders throughout. The reference manifest SHA-256 is
`444a904a3724c8518a0f715b05da0666f686858f83f050d44577ec6d7b639b3e`.
The qualification tool rejects older far-sweep manifests. Across all 22
frames at most 27 pixels per frame exceeded 2/255. The largest individual
RGB difference was 53/255 at (168,103), distance 354. The side-by-side
frames passed the existing visual criterion. The independent front/orbit
suite also passed all 18 light-state images and three motion checks.

At distance 141, pixel (173,55) has shadow R8 **62** and final RGB
**(133,106,111)** on all four APIs. The DX9/DX11 tap probes agree on the
receiver, rotation and all 25 sample locations and depths. Six weights
differ on DX11 and DX12 by at most 9.32e-9. All 25 match on Vulkan.
At distance 352, pixel (160,89) has shadow R8 **122** and final RGB
**(27,32,36)** on all four.
Here the filter patterns still differ. With identical projected X (12.496826171875),
crop scale and offset, DX9's multiply-add rounds once to -0.36961278319358826.
DX11's separate multiply and add give -0.36961275339126587. This single
binary32 step changes the rotation hash and 12 of the 25 weights. Both
filters sum to the same shadow value. The distance-145 edge at (162,45)
also matches the corrected reference, RGB **(185,0,1)**.

To reproduce individual receivers, run the original and candidate fixtures
with `MDS_RAY_VIEW=far-141` or `far-352` and the tap probe described above.
`probe_ray_shadow_projection.py --mode crop --cascade 3` exposes the
projected XY and cropped XY in four R32F attachments at the third cascade.

Use the same original binaries, model and Ray assets as the two-view test.
The native capture prints its output directory and records its input hashes.
Pass that directory to each candidate run. Each comparison writes per-frame
metrics and paired screenshots. The normal capture determines the exit
status even when the optional shadow control passes.

```text
python code/tools/capture/qualify_ray_scene.py sweep --backend dx9 --test <native_scene_render_test.exe> --mmd-dir <MMD-9.32-x64-dir> --model <model.pmx> --ray-dir <ray-mmd-dir> --output <evidence-dir>
python code/tools/capture/qualify_ray_scene.py sweep --backend dx11 --test <mme_ray_scene_test.exe> --dxc <dxc.exe> --model <model.pmx> --ray-dir <ray-mmd-dir> --reference <dx9-capture-dir> --output <evidence-dir> --shadow-control
```

Use `--backend dx12` or `--backend vulkan` for the other Windows backends.
Apple Silicon execution is deferred.
