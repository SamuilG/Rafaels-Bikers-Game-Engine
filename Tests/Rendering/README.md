# Rendering GPU regression tests

Pass profiling checks:

```powershell
Tests/Rendering/run-gpu-pass-timer-tests.ps1
Tests/Rendering/run-frame-graph-profiling-tests.ps1
Tests/Rendering/run-frame-graph-ui-tests.ps1
Tests/Rendering/run-anti-aliasing-integration-tests.ps1
```

These check bounded per-slot query slices, availability without WAIT, exact
frame IDs, overflow/unavailable/unsupported states, value-only snapshots,
rolling and per-path statistics, comparison guards, the production timing UI,
and real device publication/freeze/resize. Build Release first for the UI and
integration suites. The benchmark is separate from regression tests:

```powershell
Tests/Rendering/run-rendering-performance-benchmark.ps1
Tests/Rendering/summarize-rendering-performance.ps1
```

It uses an optimized harness and the real Bikers Level asset, static camera,
2/16-light and recursive Portal cases, 720p/1080p, 1x+TAA on both paths, ABBA order,
Forward 4x+TAA reference, 60 warmup frames and 120 measured frames per block.
Run it without other GPU work. CSV and analysis output stay under
`Intermediate/Diagnostics/rendering-performance`. See [Performance](../../Docs/Performance.md)
for measurement scope and limitations.

## Per-pixel RTGI

Build Release x64 with the shaders, Editor and Demo. Run these suites separately
on the same GPU. The first compares DDGI, SSGI and classic RTGI. The second
compares classic and variance-guided RTGI on the same frozen scenes and on
recorded rider poses from the two playable Bikers levels. The third toggles the
DDGI world cache on the same guided RTGI preset across all five levels.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -Phase111
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -Phase114
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RtgiCache
```

Run the standalone DDGI static-emitter comparison after a Release build.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RestirDi -Scene all
```

The suite loads Sponza Main, PBR Studio, Color Room and both playable Bikers
levels. It also captures a midnight view in Leeds and tests the SSGI fallback.
One preset is enforced across scenes. Each fixed camera uses Legacy, ReSTIR,
ReSTIR, Legacy in that order at 1280 × 720, with 72 warm-up and 40 timed frames
per lane. Check `Intermediate/Diagnostics/restir-di/summary-all.csv` for GPU
medians, P95 values and active emitter counts. Zero emitters skip the pass.
The extra night sequence contains 25 GI-only images per mode. Compare poses
`i` and `24-i` to measure repeatability while panning. The separate
`run-ray-query-integration-tests.ps1` suite exercises two static emitters,
occlusion, index changes and restoring legacy sampling.

The cache suite writes paired still and ride timings under
`Intermediate/Diagnostics/rtgi/cache`. Its `gi_ms` sums the probe update and
RTGI passes on each frame, with TLAS timing listed separately. Inspect
`cache-only.png` at normal exposure, `cache-preview.png` at +4 EV, and the
black controls `cache-cold.png` and `cache-reset.png` in each scene folder.
The extra views cover the Sponza aisle, the wall joint in Bikers level 1 and
the clock tower at midnight in level 2. The 16x16 block statistics in
`images.csv` measure adjacent-frame changes in mean Rec.709 luma. The wall
joint also has a second lit sequence after 320 additional warm-up frames.
Compare `ride-delta.csv` with `ride-settled.csv` for the same 15 poses on
consecutive trips. `summary-all.csv` keeps the two windows separate and
reports the median and P95 of the combined GI cost.

Look under `Intermediate/Diagnostics/rtgi/guided` for `summary-all.csv`,
`stability-all.csv`, and `ride-all.csv`. The stability report uses 17 adjacent
pairs from 18 consecutive frames. The last-to-first difference measures drift
separately. Frame readbacks run outside GPU timing windows. See the
[RTGI test guide](../../Docs/Rtgi.md) for the high-gain, cold-start and VRAM tests.

`run-deferred-gpu-tests.ps1` compares production Forward and Deferred shader
outputs in controlled GPU cases, including material and normal packing,
depth, PBR/IBL/shadows, alpha/dither/clip coverage, HDR and the scene mask.
Material cases verify normal scale zero, AO and emissive strengths, packed
dielectric color and weight, GI source and receiver response, and SSR metal
isolation. The transparency cases compare legacy and imported emission.
Both suites share Vulkan setup in `PbrGpuHarness.hpp`. The AA integration
suite additionally exercises the production renderer's Forward/Deferred hot
switch, retained MSAA, G-buffer resources, resize, TAA, portals and diagnostics.
See [Deferred rendering](../../Docs/DeferredRendering.md) for controls and scope.

The shader suite also verifies premultiplied HDR transparency, low-alpha
materials, opaque occlusion without depth writes, mixed rigid/skinned sorting,
Portal exclusion from SSR/SSAO and reactive-mask seeding. The integration suite
checks Forward/Deferred Bloom order, half-resolution extents, disabled-pass
skipping, transparent depth/normal preservation and two independent Portal
histories across resize. On NGX hardware it also checks Bloom history reuse
and reset under DLSS Quality and DLAA with built-in TAA disabled.
The AA GPU suite checks HDR history and reactive rejection.

`run-frame-graph-tests.ps1` checks the CPU runtime graph model: content versions,
RAW/WAR/WAW dependencies, array layers, use intervals, imported history,
footprint estimates and frozen snapshots. The AA integration suite also opens
the Frame Graph panel, checks actual captured paths and freezes capture across
a resize. See [Frame Graph](../../Docs/FrameGraph.md) for controls and scope.
`run-frame-graph-ui-tests.ps1` exercises all three production panel tabs and
selection/reset states; it renders fixture layout PNGs under
`Intermediate/Diagnostics/frame-graph-ui` for visual inspection.
The integration suite also tests Game -> docked Frame Graph camera retention,
visible recursive Portal passes and explanations for culled, diagnostic-disabled
and undeployed Portal branches.

`run-anti-aliasing-gpu-tests.ps1` executes production MSAA attachment resolve and
TAA shaders. It checks subpixel coverage, three MRT resolves, depth resolve,
history accumulation/reset, rigid and skeletal motion, and disocclusion, both
with and without MSAA. It also compares indirect and direct motion output
pixel by pixel across mesh pages and draw limits, including entity reuse,
transparent geometry and a skinned tail. `run-anti-aliasing-integration-tests.ps1` links the Release
engine and cycles AA settings, diagnostics, a portal and resizing in a hidden
editor window, including renderer reinitialization after mounting an older
project with missing TAA and stale shader copies. See [Anti-aliasing](../../Docs/AntiAliasing.md) for controls,
resource lifetime and scope.

`run-shadow-caster-tests.ps1` compares indexed camera and spotlight selection
against ordered linear scans. It checks bounds, edits, entity reuse, HLOD
eligibility, offscreen casters and independent portal views.

`run-directional-lighting-tests.ps1` exercises production light preparation and
CSM math without a GPU: transformed direction agreement, stable primary
selection, explicit directional/spot shadow assignment, 16-light retention,
authored parameters, narrow clip ranges, serialization and malformed-data rejection.
The PBR GPU suite also checks independent colored directional lights against a
controlled shadow map; only the assigned primary is shadowed, and live strength
and enable settings modify its actual radiance. The view-mode GPU suite checks
strength, receiver bias and disabled-shadow sampling in the production CSM shader.

Run `Tests/Rendering/run-pbr-gpu-tests.ps1` for the production PBR, IBL, portal,
skybox and composite shaders. Skybox checks use the shared production attachment
configuration with three HDR targets and D32 depth: source radiance remains HDR,
and a dedicated two-binding skybox descriptor layout exposes the scene UBO to
both vertex and fragment stages. Tests share that production binding definition.
The scene mask and normals retain their contents, and foreground depth blocks skybox drawing.
The image-sky sun disk follows the primary light. Tests cover direction, power,
angular diameter and occlusion. The production `composite.vert` and `composite.frag`
share the renderer's descriptor layout. A black scene isolates lens flare under
clear, partly occluded and blocked D32 depth. Tests check streaks, ghosts,
projection jitter on native and reconstructed depth, cloud cover, disabled
flare, zero sun intensity and the sun behind the camera.
Live controls are tested with global/diffuse/specular IBL gains, tint, saturation
on the actual skybox, coordinated IBL/sky rotation, ACES bypass and all five curve
coefficients. The material tests use the production 32-byte uniform and compare
HDR and thumbnail emission, AO strength, dielectric IOR, specular texture alpha,
sRGB tint, direct and IBL grazing response, and pure metals. The PBR scene UBO
is 2320 bytes and the composite push constants are 48 bytes.
Bloom readbacks verify color preservation, the threshold and soft knee, the HDR
clamp, coverage, Forward screen effects, extreme highlights, odd extents, and
normalized filtering for both uniform and localized inputs. Temporal tests
measure alternating highlight energy on a flat surface and at a jittered
silhouette, and check rejection of mismatched depth, motion and Portal history.
Eye Adaptation readbacks verify HDR luminance, Portal and backdrop masks, and
Forward screen-space lighting. `run-eye-exposure-controller-tests.ps1` checks
histogram percentiles, exposure limits, adaptation speeds, frame-step consistency,
and manual fallback. The AA integration suite exercises the actual meter and
its readback on Forward, Deferred TAA and DLSS paths.
The harness builds its own pipeline and does not instantiate `RenderSystem`.
See [PBR documentation](../../Docs/PBR.md) for the full suite and limitations.

## View mode GPU regression tests

Run from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Rendering/run-view-mode-gpu-tests.ps1
```

Requires Visual Studio C++ tools and a Vulkan graphics device supporting Vulkan
1.3 dynamic rendering, synchronization2, scalar block layout and non-solid
polygon fill. The script uses
the repository's `glslc.exe`, Vulkan headers, Volk loader, GLM and stb. It does not
need an installed Vulkan SDK, a window, surface, swapchain or a running Engine.
No settings, scene assets or production SPIR-V files are modified.

The test compiles the current production `debug.vert`, `skinned.vert`,
`debug_mip.frag`, `debug_depth.frag`, `debug_deriv.frag`, `overdraw.frag`,
`debug_albedo.frag`, `debug_wireframe.frag`, `debug_shadow.frag`, `fullscreen.vert`
and `debug_buffer.frag` into
`Intermediate/Diagnostics/view-modes/shaders`. It executes those shaders on the
GPU against a 64 x 64 RGBA16F color attachment and D32 depth attachment, and reads
the half-float pixels back to the CPU. Assertions cover:

- Mipmap magnification, distinct LOD 0/1/2 colors and clamping to available mips.
- Logarithmic camera depth and occlusion with both near/far submission orders.
- Real fragment derivatives on flat, horizontal-slope and vertical-slope planes.
- Additive overdraw without depth rejection, versus depth-passing accumulation
  with near-first and far-first draw orders for Overshading.
- Material alpha cutouts, object clipping, the scene portal clip plane at the
  real uniform offset, and alpha discard during accumulation.
- The production skeletal vertex shader, bone descriptor set, nonzero
  `boneBaseIndex` push constant and actual bone translation in debug output.
- Albedo as a known linear UNORM texture multiplied by the material base-color
  factor, independent of lighting and tone mapping.
- Actual `VK_POLYGON_MODE_LINE` wireframe rasterization: a triangle has visible
  edges and an empty interior, while its filled control covers that interior.
- Directional CSM visibility using a real four-layer D32 texture and comparison
  sampler, with known lit/shadowed halves and different cascade results. The
  production shadow fragment uses the same shadow-sampling include as lighting.
- The production full-screen buffer resolver for SSAO, SSR and Normals. Controlled
  float input textures exercise red-channel grayscale, reflected RGB multiplied
  by confidence, signed/non-unit world-normal decoding, and invalid/background
  normals. An SSR contribution above 1 verifies HDR values survive without tone
  mapping or exposure changes. These inputs test buffer interpretation, not the
  SSAO occlusion kernel, SSR ray marcher, or generation of the engine G-buffer.

The small harness reproduces the production debug pipeline contract: one color
attachment, no culling, `LESS_OR_EQUAL` depth test/write for normal diagnostics
and Overshading, no depth test/write for Overdraw, and `ONE + ONE` RGB blending
with `ONE + ZERO` alpha for accumulation. Wireframe enables the physical device's
`fillModeNonSolid` feature and uses line rasterization. The CSM sampler uses the
production `LESS` comparison and clamp-to-white-border policy. These diagnostic
shaders use the unchanged 1568-byte camera/light/clip prefix of the 1664-byte CPU
scene layout; object push constants use the shared 128-byte layout. The harness
constructs its own pipelines; it does **not** instantiate `RenderSystem`, verify
the full engine's mode routing or post-processing bypass, or call its pipeline
factory. Those integration checks require the engine build and code review or
an engine run, independently of this shader/GPU suite.

`build.log`, `results.txt`, the test executable and diagnostic PNGs stay under
`Intermediate/Diagnostics/view-modes`. PNGs are actual offscreen GPU readbacks,
enlarged with nearest-neighbor sampling and encoded from linear RGB to sRGB for
viewing. They are controlled test geometry, not captures of the running game.
Numerical assertions use the original float pixels before display encoding;
the PNG display clips values above 1, while those HDR values remain checked.

This suite passed on an NVIDIA GeForce RTX 2060 SUPER with Vulkan 1.4.351.
The available driver environment did not expose `VK_LAYER_KHRONOS_validation`;
the successful run therefore verifies GPU output, not validation-layer silence.

## CPU frame timing statistics

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Rendering/run-frame-performance-tests.ps1
```

Builds the production `FramePerformanceStatistics` header with MSVC and tests
warmup without zero padding, independent CPU/GPU histories, multiple 120-frame
ring rollovers, NaN/infinity/negative sample rejection, valid zero samples, and
reset/reuse. No graphics device or application window is needed. Output is written
to `Intermediate/Diagnostics/frame-performance`.

See [the timing guide](../../Docs/Performance.md) for metric definitions and VSync
controls. These CPU tests verify aggregation, not timestamp query placement or
presentation behavior on a graphics device.
