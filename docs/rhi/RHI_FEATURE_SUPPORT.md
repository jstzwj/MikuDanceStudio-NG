# RHI feature support

The baseline includes main v10.11 (`4648314`), including restoration of omitted
EMM assignments. Support means implemented behavior with a named acceptance
test; an API's theoretical capabilities do not imply adapter support.

| Contract / feature | Null | DX9 editor | DX11 | DX12 | Vulkan |
| --- | --- | --- | --- | --- | --- |
| CPU PMD/PMX scene, IK, Bullet and PMM evaluation | CPU validation | Native | Independent CPU producer | Independent CPU producer | Independent CPU producer |
| Resident immutable geometry/material versions | Validation | Native | Implemented | Implemented | Implemented |
| Single RGBA8 + D24S8 model frame | Validation | Native | Implemented | Implemented | Implemented |
| Explicit final color GPU copy and Win32 presentation | Validation | Native | Hidden acceptance | Hidden acceptance | Hidden acceptance + synchronization validation |
| Explicit portable trilinear material profile | Pipeline contract | Oracle only; editor unchanged | Public sampling gate | Public sampling gate | Public sampling gate |
| Explicit sequential passes and sampled attachment dependencies | `rhi_render_pass` / `rhi_frame_passes` | Native implicit state | Generated-scene gate | Generated-scene gate | Generated-scene gate + synchronization validation |
| R32 float shadow color + independent D24S8 attachment | Clear/read validation | Built-in effect | Generated-scene gate | Generated-scene gate | Generated-scene gate |
| Built-in self-shadow generation and composition | No rasterization | Native | CPU PMD/PMX producer; bounded hardware comparison | CPU PMD/PMX producer; bounded hardware comparison | Portable PMD/PMX comparison; native anisotropic PMX difference remains |
| Multiple simultaneous color attachments (MRT) | Rejected | Native API only | Not exposed | Not exposed | Rejected |
| Mips / layers / MSAA on explicit render textures | Rejected | Separate legacy paths | Rejected | Rejected | Rejected |
| Native MME `.fx` execution | Unsupported | Implemented | Unsupported | Unsupported | Unsupported |
| Ordinary material sampling of Pass output | Dependency validation | Native | Implemented | Implemented | Implemented |
| Shared fullscreen copy / RGBA transform / chaining | Pipeline validation | Native | Exact copy gate | Exact copy gate | Exact copy gate |
| Explicit history / dynamic accessory `screen.bmp` | Initialization and dependency validation | Native | Generated + CPU PMM gate | Generated + CPU PMM gate | Generated + CPU PMM + synchronization gate |

## Compute support

`rhi::Device` compute is implemented per backend; the capability flags report the
implementation, never the API's hypothetical ability:

| Backend | `compute` | `asyncCompute` | Storage buffer stride | Storage texture |
| --- | --- | --- | --- | --- |
| Null | true | true (validation only) | any | any |
| D3D11 | true (feature level 11.0) | **false** (immediate context) | required when bound | Rgba8 / Rgba16Float / R32Float |
| D3D12 | true | true (dedicated compute queue + fence) | required when bound | Rgba8 / Rgba16Float / R32Float |
| Vulkan | true | true (second queue) | descriptor-level | yes |
| Metal | false (see plan S5) | false | — | — |

D3D11 compute runs on the immediate context: `DispatchCompute` is synchronous,
`DispatchComputeAsync` returns an empty token and `PollCompute` reports
`Invalid`. That is intentional — a synchronous dispatch must not masquerade as
asynchronous work. D3D12 runs synchronous dispatch on a dedicated direct-queue
allocator/list and waits for its fence; `DispatchComputeAsync` records on a real
`D3D12_COMMAND_LIST_TYPE_COMPUTE` queue, returns a pollable/waitable token and
`SetComputeWait` makes the next graphics submission wait for it. If the compute
queue cannot be created the capability reports `false` and async dispatch is
rejected with `async_compute_not_supported`; synchronous compute stays
available. `BufferDesc::stride` declares the structured element size; a storage
buffer created with `stride == 0` is a raw byte view and a structured binding of
it is rejected with `compute_buffer_stride_required`. Declared bindings are
checked against shader reflection (`compute_binding_mismatch`,
`compute_binding_ambiguous`, `duplicate_compute_binding`,
`compute_binding_conflict`), so a slot that is not the shader's register index
fails at preparation instead of reading a stale register.
`ShaderModule::dxbc` accepts a precompiled `cs_5_0` container; both D3D backends
prefer it over `hlsl`. `ShaderModule::dxil` accepts a precompiled `cs_6_x`
container and is required for D3D12 inline ray query; D3D11 rejects it with
`compute_dxil_not_supported`. DXIL has no `D3DReflect`, so its binding namespaces
come from the declared kinds plus `ShaderBinding::readOnly` (read-only storage
buffer → SRV `t#`, writable → UAV `u#`).

D3D12 ray query is reported only when `ID3D12Device5`, DXR tier 1.1 and shader
model 6.5 are all present. BLAS/TLAS build and the acceleration-structure
binding then use the same compute contract with a `cs_6_5` DXIL program. Devices
without those tiers report `rayQuery=false` and reject AS creation with a
specific reason (`ray_query_tier_below_1_1`, `ray_query_shader_model_below_6_5`,
`ray_query_device5_unavailable`). D3D11 and Metal report `rayQuery=false` and
reject AS creation with `ray_query_not_supported`.

Coverage: `rhi_compute_contract` runs the Null backend plus D3D11 and D3D12
(hardware + WARP), and `graphics_compute` runs one program per backend with
storage buffer, constant buffer and storage texture, the precompiled DXBC path,
the RenderGraph compute lowering, and 100 alternating async-compute/raster
frames on backends with a second queue. `rhi_boundary` fails when
`d3d11.h`/`d3d12.h`/DXGI headers appear outside the RHI implementation files.
Remaining stages are tracked in
[RHI compute backfill plan](../architecture/RHI_COMPUTE_BACKFILL_PLAN.md).

`rhi_render_pass.hpp` describes render textures separately from immutable uploaded
material textures. Access is declared at creation: color attachment, depth/stencil
attachment, sampled, and copy source. The current subset is one mip, one layer,
one sample, at most one color attachment and one D24S8 attachment per pass.
RGBA8 and R32Float color targets may be sampled; D24S8 sampling is not advertised.
No implicit resolve, format substitution or depth/color history transfer occurs.

Passes execute in declaration order on one graphics queue. Each pass names all
sampled render textures, and specifies load/clear/discard and store/discard for
its attachments. Load and sampling require initialized contents. A clear defines
the complete attachment; discarded loads cannot promise complete writes and must
also discard their result in this subset. Simultaneous attachment write and
sampling is rejected. Matching dimensions are required for color/depth pairs.

`RenderPassState` validates the same rules in Null and native adapters. Rejected
passes do not commit content state. Native barriers and view unbinding follow
the accepted accesses. Bindings are reset at pass and pipeline boundaries.
Creation, destruction, resize/reset, and readback cannot occur within a frame.
Readback requires initialized contents and CopySource access. Reset invalidates
contents; device identity, handle generation and submission epoch prevent stale
work from being reused. Texture content is never treated as preserved just
because an allocation survived a resize.

## Acceptance and review units

1. Portable attachment/dependency/lifetime contract and Null negative tests.
2. DX11/DX12 generated shadow map, composition, readback, resize/unload/recovery.
3. Real PMD/PMX CPU scene producer, built-in self-shadow, DX9 comparisons.

`RenderFrame` adds ordered passes to the resident `SceneRenderer`. Immutable
geometry/material uploads remain shared across passes. Mutable targets have a
separate scene ID namespace, are retired with GPU completion tokens on resize or
unload, and are rebuilt from CPU descriptions after device replacement. Whole
frame validation precedes allocations and submissions. The earlier single-target
`ModelReplayStream` remains supported and cannot silently execute shadow draws.

`CreateD3D11OffscreenDevice` and `CreateD3D12OffscreenDevice` need no HWND or
swapchain; their returned bundle has a device and a null swapchain. The generated
`rhi_multipass_*` tests check actual R32 shadow coverage, lit and shadowed pixels,
100 resident submissions, target resizing, stale commands/prepared frames,
unload, replacement and (DX12 WARP only) isolated native device removal/recovery.
The test colors avoid UNORM half-byte rounding boundaries; no image tolerance is
introduced. All five x64 generated-scene variants passed on this workstation,
including hardware, WARP and the DX12 debug layer. Portable resource tests: 15/15.

Documented exception, narrowed by W292/T-008 (`b5b`): the two Vulkan
clear-color tests `graphics_render_graph` and `ray_pass_fixture_self_vulkan`
clear to (0.5, 0.25, 1.0, 1.0) in UNORM8. Only the 0.5 channel is an exact
half-way tie (127.5) and may resolve to **127 or 128**; the 0.25 channel must
be **exactly 64** and 1.0/alpha **exactly 255**. There is no tolerance on the
0.25 channel (the earlier 63/64 allowance was removed), and the self-test has
negative cases proving a difference of two fails (125/126/129/130 on the 0.5
channel, 62/63/65/66 on the 0.25 channel, 254 on 1.0/alpha).

Verified 2026-12-20 with this narrowed rule on **hardware Vulkan** (NVIDIA
GeForce GTX 1070, driver 560.94 / Vulkan 1.3.280; `rt_preview_svgf_test vulkan`
reports the adapter) and **software Vulkan** (lavapipe, LLVM 23.1.6, Vulkan
1.4.363; `--software`): both `graphics_render_graph` and
`ray_pass_fixture_self_vulkan` pass. `Vulkan` in this doc is the hardware
device selected by the loader; the earlier note claiming Vulkan was lavapipe
only was incorrect. D3D11/D3D12 do not use these assertions. Evidence:
`out/evidence/b5b/`; related RT parity evidence and §7.18 corrections:
`out/evidence/b5a/` and `docs/ray/SCHEME3_CPU_PARITY_PLAN.md`.

The built-in shadow shader is a separate program from fixed-function model
emulation. Its contract follows the stock effect's depth plot and shadow
comparison (1500 / 8000, perspective Y factor, 0.3 threshold), material/toon and
specular inputs. This is not a native MME effect interpreter. Real material
coverage, bounded numerical acceptance and strict DX9 differences are recorded in
[self-shadow validation](RHI_SELF_SHADOW_VALIDATION.md). Explicit-pass
HUD/fixed pipelines, D24S8 readback on DX12, UV1 and material morph shading are
not accepted by this milestone's native program.

Tests use offscreen devices or always-hidden nonactivating windows: no visible
window, focus changes, desktop
input, minimize/restore calls, or editor automation. GPU failures and unavailable
devices must be reported separately. The inherited `rhi_d3d9_null_texture_warp`
one-channel precision failure remains independent: do not alter its tolerance or
baseline to accept this work. Generated-scene and repeated-submission gates
retain exact comparisons. The real-model self-shadow gate allows RGB errors
of at most one byte and depth errors of at most 1e-6, with exact alpha and
coverage. Exact DX9 comparisons remain available as opt-in diagnostics.

`RuntimeCpuSceneProducer::BuildFrame` produces the explicit shadow/main frame.
It shares the native DX9 CPU shadow projection, preserves PMX caster/receiver
flags and outline colors, and reuses geometry versions between passes. An empty
caster pass clears and stores a white map. Non-casting accessories use their
native fixed material path; self-shadow accessories with shadow enabled,
UV1 and material morph shading fail explicitly. The preview controller accepts
both single-target streams and explicit frames.
See [screen textures and postprocessing](RHI_SCREEN_POSTPROCESS.md) for ordinary
target references, exact copies, explicit double-buffered history, native capture
mode semantics, resize tolerances, and the remaining AVI/MME boundaries.
`RenderFrame::finalColor` selects the shared RGBA8 output; native GPU copies
connect it to readback or presentation without a CPU image round trip.

The optional [Vulkan offscreen adapter](RHI_VULKAN_OFFSCREEN.md) implements
Vulkan 1.3 devices, uploaded resources, explicit attachments, SPIR-V graphics
pipelines, Synchronization2 barriers, timeline completion and staging readback.
`BackendAvailable(Backend::Vulkan)` reports build availability;
`CreateOffscreenBackendDevice` selects DX11, DX12 or Vulkan without a window.
On Win32, `CreateBackendDevice` also creates the Vulkan surface and swapchain.
The independent preview host accepts Vulkan and explicit self-shadow frames.
See [material sampling and output](RHI_MATERIAL_SAMPLING.md) for the explicit
portable/native profiles, public reproducer, hidden WSI tests and remaining
native anisotropic difference. Native MME remains unsupported.

### P4 additional UV extension

The current shared vertex contract preserves zero to four PMX float4 UV sets
(32/48/64/80/96-byte strides). DX11, DX12 and Vulkan sample UV1 in fixed material
and built-in self-shadow programs, including UV morphs and subtexture-only/base
plus subtexture variants. Generic shader input descriptions expose all four sets.
A missing UV1 attribute still fails replay validation. Fixed material sampling
applies the captured row-vector texture transform to the full float4 UV1.
Earlier UV1 rejection statements above describe those historical milestones;
P4 execution and outstanding DX9 acceptance are recorded in
[CROSS_PLATFORM_P4.md](../platforms/CROSS_PLATFORM_P4.md).
