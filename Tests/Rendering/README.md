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

Two focused tests cover [RTGI motion and cache response](../../Docs/RtgiMotionCache.md).
The sweep replays one BackToLeeds recording for 1, 2 and 4 SPP at two gains,
with and without Hybrid reflections. The cache test checks a point-light
pulse and closed rooms separated by a 4 cm wall and a 4 cm floor.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RtgiSweep
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RtgiCacheCheck
```

Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RestirGi`
for the closed-room switches, the three-way BackToLeeds replay and the forced
SSGI fallback. The comparison uses the same camera, bike and skin poses for
all three solvers. It writes the 1,080 timing rows, 90 pose pairs, static
image metrics, work counts and PNGs under
`Intermediate/Diagnostics/rtgi/guided/restir-gi/phase111-level2/level2`.
The fixed-pose follow-up measures ReSTIR GI alone and with DDGI feedback
set to zero and 0.5. Each path gets 96 warm-up frames and 24 timed frames.
`restir-cache-summary.csv` reports separate probe and RTGI costs and the
median of their per-frame sum. Set `STEER_RESTIR_GI_RIDE` to an absolute
filename in an existing directory to save the initial 61 poses and replay
them on subsequent runs. This fixture restores the camera, bike and rider
matrices. Other gameplay state may still differ between launches.
See [ReSTIR GI](../../Docs/RestirGi.md) for the measurement protocol.

Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -HybridGi`
for the closed-room bounce checks, a four-way BackToLeeds replay and
forced SSGI fallback with hybrid GI requested. The same ride fixture
works for both suites. The replay compares ReSTIR GI alone, with DDGI
and with hybrid secondary budgets of 25% and 100%. Each variant gets
four rounds of 96 warm-up and 120 timed frames with rotated order.
The `hybrid-gi-summary.csv` and source CSVs under
`Intermediate/Diagnostics/rtgi/guided/hybrid-gi/phase111-level2/level2`
cover GPU timing, retired secondary ray counts, 120 matched image pairs
and eight fixed-pose measurements. Inspect `hybrid25-*.png` and
`hybrid100-*.png` for the seven diagnostic views per budget.
See [Hybrid GI](../../Docs/HybridGi.md) for settings and interpretation.

Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RtgiLighting`
to check local-light visibility at secondary hits, mixed lights, the shadow
switch and tiny emissive triangles. The two charts write per-case GPU trace
timings and image measurements under `Intermediate/Diagnostics/rtgi/guided/lighting`.
See [RTGI lighting and path reuse](../../Docs/RtgiLighting.md) for the separate
CPU experiment and its assumptions.

Run the Phase 12 direct-light comparison after a Release x64 build.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -IndependentEmitters -Scene all
Tests/Rendering/run-ray-query-integration-tests.ps1
```

The first command checks a single preset across all five levels, the Leeds
night camera and the no-Ray-Query fallback. It compares disabled lighting,
three independent samplers with GI off, integrated and independent DDGI,
three SSGI methods, Classic and Guided RTGI and the RTGI cache. Inspect
`Intermediate/Diagnostics/independent-emitters/summary-all.csv` and each
camera's captures. City runs use 80 timed frames per configuration, others
use 20. The independent direct time includes receiver sampling, additive
composition and the additional bounce source draw when using SSGI. The
integrated DDGI pass includes its composite in GI time. Compare whole frame
times for end-to-end cost. The second command also tests a two-lamp scene
with separate intensity and bounce controls and verifies material ownership.

Run the Phase 12.2 comparison separately to keep the earlier results.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -UnifiedDi -Scene all
```

This pairs static-only ReSTIR DI 2 and unified ReSTIR DI with GI disabled,
DDGI, SSGI and Guided RTGI on the same cameras. All levels use the 32/8
adaptive preset, 24-frame reuse, four neighbors, radius 2, unit gains and
50% local-light share. The test checks point and spot counts against the
scene, takes over local lights only when present, tests the static gain at
zero, restores integrated DDGI and runs the no-Ray-Query fallback.

See `Intermediate/Diagnostics/unified-di/summary-all.csv`. The `lights`
column counts static emitters. `points` and `spots` count eligible scene
lights in both modes. `unified` reports actual local-light takeover.
`surface_ms` includes deferred lighting and the direct pass with its
composites. `paired_mae_rgb8` compares each unified image against its
static-only counterpart. Differences can include deliberate shadow changes.
The last pair, `rig-restir2` and `rig-unified`, adds one camera-relative
point and one spot after testing the original lights. This exercises the
local path even on cameras away from the rider or with no authored lights.
Both temporary lights have zero specular gain and are removed before the
isolated checks. The four Leeds night `-pan` rows measure 48 frames of camera motion per
solver with GI disabled. A separate 25-frame sweep captures the lit scene.
`pan_mae_rgb8` compares 12 mirrored pairs at identical bearings.
`settled_mae_rgb8` compares the final stationary image before motion with
the image 16 frames after returning to the starting pose. Image readback
is outside GPU timing windows. Use `-Scene level2` to repeat Leeds only.

Use the Phase 12.3 comparison after building Release.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -AdaptiveDi -Scene all
```

The `unified` and `adaptive` rows compare Phase 12.2 and 12.3 with GI
disabled. The `ddgi-`, `ssgi-` and `guided-` pairs repeat the comparison
with each GI method. The `rig-` pair adds the same two test lights as in
Phase 12.2. Both methods use independent emitters and unified ReSTIR DI 2
with the shared preset above. Phase 12.3 uses importance 0.85, temporal
stability 0.8 and visibility budget 2 across all scenes. `adaptive_di`
indicates the requested Phase 12.3 switch. `unified` tracks actual point
and spot takeover, so scenes without local lights can report zero.

See `Intermediate/Diagnostics/adaptive-di/summary-all.csv`. Each row reports
the median, nearest-rank P95 and P99, and maximum of 120 GPU samples per
pass or total. Each Leeds night `-pan` row covers five 24-frame round trips
and uses the same timing window in both methods. The separate image sweep
measures repeat and settled errors as above. On stationary images,
`mae_rgb8` measures consecutive-frame change and `drift_rgb8` compares the
first and last frames. `paired_mae_rgb8` compares each Phase 12.3 result
with its Phase 12.2 counterpart. These differences measure change in the
final lit image in 8-bit RGB units, including any effects outside DI.
Use `-Scene level2` for Leeds and its night camera, `-Scene level1` for the
other Bikers level or `-Scene sponza` for the three Sponza levels. These
runs refresh the selected captures and produce a separate summary CSV.

Use the Phase 12.4 comparison after building Release.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -EnhancedDi -Scene all
```

The `adaptive` and `enhanced` rows compare Phase 12.3 and 12.4 at 1280 × 720.
All scenes use the adaptive preset above, unit static intensity, range
multiplier 1.35, direction weight 0.65, GGX gain 0.7, roughness floor 0.18
and area calibration 0.5. Both modes run with GI off, DDGI, SSGI and
guided RTGI. Only the final `rig-` pair adds temporary local lights. The
five levels and the additional Leeds midnight camera produce 72 rows of
120 timed frames in `Intermediate/Diagnostics/enhanced-di/summary-all.csv`.
The no-Ray-Query fallback is a separate functional check.

The Leeds test fixes the in-memory sky to noon and midnight regardless of
the saved time. The daytime pan uses the live ride camera's pose and lens, frozen
after 140 gameplay frames. Both daytime and midnight views include a
GI-off `enhanced-no-specular` control with only the static emitter GGX gain
set to zero. The same sweep runs in each GI-off lane. For this control,
`paired_mae_rgb8` compares the normal Phase 12.4 image with the muted
image. The stationary control also compares the lower-center road window
(x 320–719 at noon or 320–852 at midnight, y 576–679 inclusive) in the
first pair of full-color captures. The narrower noon window excludes the sidewalk.
`road_mae_rgb8` measures absolute channel changes, `road_gain_rgb8` the
signed mean change with GGX enabled, and `road_brighter_fraction` the
fraction of pixels that gain at least one code value averaged over RGB.
These are final image measurements. Inspect the PNGs alongside the metrics,
as the window may include lane markings, shadows or moving objects.
Use `-Scene level2` to repeat both Leeds cameras.

For Phase 12.5, compare stabilized highlights against Phase 12.4.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -StableDi -Scene all
```

This run starts in Leeds, then checks the other four levels and the fallback.
It uses the Phase 12.4 matrix and timing windows above. The new controls
are fixed across scenes at 0.8 specular importance, 32 frames of specular
history and 0.8 highlight response. Compare `enhanced` with `stable`, or the
matching GI, rig and pan pairs, in
`Intermediate/Diagnostics/stable-di/summary-all.csv`. Use `-Scene level2`
for a repeat limited to noon and midnight.

For each Leeds view, inspect the same asphalt window as in Phase 12.4.
Static rows report `road_mean_rgb8` and `road_static_mae_rgb8` on nine
successive transitions after warm-up. The mean uses the later frame in
each transition. `road_static_p99_rgb8` is the 99th percentile of absolute
channel changes averaged per pixel, pooled across the transitions.
On pan rows, `road_pan_mae_rgb8` compares 12 matching outbound and return
bearings. `road_settled_mae_rgb8` compares the restored view after 16
frames with the last stationary capture. All readbacks are outside GPU
timing windows.

Check that lower temporal error preserves the reflected light. In each
`stable-no-specular` row, compare `road_gain_rgb8` and `road_ggx_p99_rgb8`
with `road_baseline_gain_rgb8` and `road_baseline_ggx_p99_rgb8`. These
compare the stabilized and Phase 12.4 captures respectively against the
same muted capture, using signed mean and P99 absolute RGB8 differences.
Changes in sampling can also affect diffuse light. Inspect the three
PNGs for highlight width and motion trails before interpreting lower
error as a quality gain.

Run the Phase 12.6 local light visibility comparison after a Release build.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -LocalVisibility -Scene all
```

The `stable` and `visibility` rows use the same Phase 12.5 preset with GI
off. Only the latter enables local ray visibility, with a 32 m limit from
camera to receiver and a budget of two lights. Both keep the scene lights.
The `rig-stable` and `rig-visibility` pair adds a shadow-casting point light
and spotlight with specular gain 1. The spotlight aims across the foreground
and both lights stay fixed in world space throughout the camera sweep.

See `Intermediate/Diagnostics/local-visibility/summary-all.csv` for 36 rows
of 120 GPU samples across five levels, including separate stationary and
pan rows for Leeds at noon and midnight. The no-ray-query fallback runs
separately. Compare `combined_ms` and `p95_combined_ms` for per-frame
totals of deferred geometry, deferred lighting, emitter resolve and
composition. The older `surface_ms` excludes the G-buffer. Compare `frame_ms`
and `p95_frame_ms` for the full GPU frame. The Leeds road window and
temporal metrics match Phase 12.5. On stationary visibility rows,
`road_gain_rgb8` measures the signed change against the matching stable
capture. Use `-Scene level2` for a Leeds-only run.

In Leeds the test checks that the live bike spotlight is powered, has
specular gain and is included in the scene shadow mask. The midnight
tower view may be far from the bike. Check `headlight_distance` in metres
and inspect the extra midnight ride-camera images in
`phase11-level2/level2/headlight-*.png`, taken before adding test lights.
Use the `headlight-*` rows for the stationary and panning midnight bike
timings. The occlusion view checks for both visible and blocked receivers.
All diagnostic captures are outside timing windows.

Compare Phase 12.6, 12.7 and 12.8 under the same light and camera settings.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -AdaptiveVisibility -Scene all
```

The `full` rows use Phase 12.6 (mode 0), `adaptive` uses Phase 12.7 (mode 1)
and `soft` uses Phase 12.8 (mode 2) for soft shadows. Local ray visibility
stays on in all three modes. Each uses the same 32 m camera-to-receiver
limit, two-light budget, 0.85 reuse setting and 0.08 m light radius.
The runner checks these settings in every timed frame.

`Intermediate/Diagnostics/adaptive-visibility/summary-all.csv` contains
54 rows of 120 GPU samples, 18 rows per mode. Compare `combined_ms`,
`p95_combined_ms`, `frame_ms` and `p95_frame_ms` for the same scene,
light set and camera motion. The `headlight-` and `rig-` prefixes retain
the midnight bike and added light setups above. The `-pan` suffix marks
camera motion. On stationary rows both `adaptive` and `soft` report
`paired_mae_rgb8` against the matching `full` capture. Leeds road changes
use that same reference. Inspect the separate `*-occlusion.png` views
for shadow edges and partially covered receivers. Use `-Scene level2`
to replay the 30 Leeds rows only.

Compare the adaptive penumbra budget against the Phase 12.8 disk.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -PenumbraBudget -Scene all
```

The `soft` rows use Phase 12.8 (mode 2) as the reference for `budget`
(Phase 12.9, mode 3). Both replay the five levels with GI off and the
same local visibility settings as above, a 0.6 degree angular threshold
and refinement enabled. Only mode 3 uses the new budget controls.
`Intermediate/Diagnostics/penumbra-budget/summary-all.csv` has 36 rows of
120 GPU samples each. Use `-Scene level2` for the 20 Leeds rows only.
Compare `deferred_ms`, `combined_ms` and their P95 values separately
for each light set and camera motion. The stationary `budget` rows
report `paired_mae_rgb8` and Leeds road differences against the matching
`soft` image. Compare the `*-occlusion.png` captures for shadowed receivers
and the `-pan` rows for wet-road stability during camera sweeps.

Run the standalone DDGI static-emitter comparison after a Release build.

```powershell
Tests/Rendering/run-ray-reflection-integration-tests.ps1 -RestirDi -Scene all
```

The suite loads Sponza Main, PBR Studio, Color Room and both playable Bikers
levels. It also captures a midnight view in Leeds and tests the SSGI fallback.
The test enforces one parameter set across scenes. At each fixed camera it
runs Legacy, ReSTIR DI v1, DI 2 fixed and DI 2 adaptive, then reverses the
order. Both DI 2 lanes share the same settings except for adaptive sampling.
Each lane has 72 warm-up and 40 timed frames per round at 1280 × 720.
Check `Intermediate/Diagnostics/restir-di-v2/summary-all.csv` for GPU medians,
P95 values, emitter counts and scratch bytes. Zero emitters skip the pass.
After timing, the suite switches **Explicit static emitter sampling** between
Auto, On and Off in each of the five levels. It checks the Legacy index on
small and large grids, pass scheduling, stable probe counts, and clean history
restarts for both ReSTIR versions. See `PASS emitter policy` in each results log.
The night sequence contains 25 GI-only pan images per mode. Compare poses
`i` and `24-i` to measure repeatability. Also compare each `*-settle-N.png`
at 1, 2, 4, 8 and 16 frames after stopping with the same camera's
`legacy-gi.png` to separate persistent bias from recovery time.
The additional `*-motion.csv` files contain 48 timed frames per mode in a
fully lit camera pan after 24 warm-up frames. They exclude image readback.
The separate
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
is 2336 bytes and the composite push constants are 48 bytes.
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
