# Frame timing and presentation

Open **Window > Diagnostics** to inspect timings. **Render Settings > Presentation >
VSync** requests synchronized presentation. It is off by default, which requests
an unlimited mode. Diagnostics reports the actual mode. The driver, desktop
compositor, or an external limiter can still constrain the observed FPS.
Immediate presentation may tear. If no unlimited mode is supported, the panel
reports the synchronized fallback instead of claiming that VSync was disabled.

CPU and GPU histories independently retain up to 120 valid measurements. During
warmup, averages use only the available samples. GPU results are read from recently
completed frames, so their sample count and time interval can differ from CPU
samples. Missing or invalid results are not recorded as zero-duration frames.

| Display | Meaning |
| --- | --- |
| FPS / frame total | Reciprocal of the average measured frame wall time, not an estimate of GPU rendering speed. |
| CPU work | Frame wall time minus fence wait, acquisition, and the presentation call. Includes updates, UI, command recording, submission, and other CPU/driver work. This is not CPU utilization. |
| GPU execution | Device timestamp interval around the frame's graphics commands, including rendering, editor UI and device-side stalls within that interval. Does not measure screen scanout or the complete presentation queue latency. |
| Fence wait | CPU time waiting to reuse GPU rendering resources from a completed frame. Queued frames and presentation back-pressure can contribute; this is not a substitute for GPU execution time. |
| Acquire wait | CPU time inside swapchain image acquisition, including any wait for an available image. |
| Present call | CPU time inside the presentation API call, including driver overhead and any blocking. It is not GPU execution time. |
| Presentation wait | Acquire wait + present call; already part of frame total. This includes driver overhead and is not display latency. |

CPU and GPU work overlap. **Do not add CPU work and GPU execution** to calculate
the frame time. A stable 60 FPS with low CPU and GPU durations and significant
acquire/present overhead is consistent with synchronization, but these measurements
alone do not identify driver settings or display latency. VSync back-pressure can
also surface in the fence wait rather than in acquire/present; compare the modes
instead of diagnosing GPU load from a large fence wait alone. Compare performance with a **Release** build and the
same scene, viewport size, camera, and rendering settings.

Unsupported GPU timestamps show `N/A`; supported queries without a completed
result show an awaiting-sample message. Profiling must not introduce an extra
per-frame GPU wait merely to obtain a number. Startup, scene reload, Play/Stop and swapchain transition
frames are excluded from steady-state CPU timing. Histories reset on editor transport
and swapchain transitions. VSync changes made during Play are retained after Stop.
Scene and Game tabs share the
renderer: the GPU time describes the currently rendered view, not two independent
viewport renders.

CPU history regressions:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Rendering/run-frame-performance-tests.ps1
```

This suite tests warmup, independent delayed GPU samples, repeated ring rollover,
invalid sample rejection, and reset/reuse without requiring a Vulkan device.

`Tests/Rendering/run-present-mode-tests.ps1` checks device-mode selection and
fallback. `run-gpu-frame-timer-tests.ps1` checks the production query lifecycle
with controlled Vulkan responses; `run-gpu-frame-timer-device-tests.ps1` exercises
real device timestamps without opening a window. GPU results are consumed only
after the renderer's existing per-frame fence has completed, without a query WAIT flag.

## Large scene CPU work

The renderer uses a persistent worker on machines with at least four logical
processors when a view has at least 1,024 rigid candidates. It waits for the
next frame slot and reads completed timestamps while the application runs
gameplay and physics. The fence timing shows only the delay still visible to
the application when it needs that slot.

After transform propagation the renderer shares one read-only candidate list
between camera and shadow selection and ray query / DDGI preparation. The
render thread records and submits the primary buffer while the platform
thread records ImGui into a separate secondary buffer. The platform thread
presents after submission. Both threads finish using frame data before the
next simulation step. This adds no queued simulation frame.

Deferred motion vectors can use another secondary buffer when the main
view has at least 1,024 motion draws or 128 static draw calls. Portal views
keep their own serial motion recording. Each worker has an independent
command pool. The normal frame fence protects reuse of the buffers.

For a serial comparison set both environment variables to `1` before launch.
`STEER_DISABLE_RENDER_THREAD` disables frame handoff and parallel lighting.
`STEER_DISABLE_PARALLEL_RECORDING` disables the motion worker. The incremental
scene cache remains active in either mode.

Static Flecs tables reuse packed rows while their tracked inputs, parent
visibility and slot offsets stay unchanged. The scene also tracks typed
mutable component references that can be written later. Prefer `set<T>()`
for one-off edits. Code writing through an untyped pointer must notify
Flecs with `modified<T>()` after the write. `RigidRowsInspected()` reports
the rows revisited by the most recent cached extraction.

## Daylight shadows in large scenes

At sunrise the main view enables three directional shadow cascades. With
at least 128 rigid candidates, each cascade queries the spatial index for
the camera slice swept toward the sun. This retains buildings outside the
camera frustum that shade visible surfaces. The headlight uses its own
spotlight frustum even in daylight. Linked portal views and active model
previews retain the full shared caster list.

The shadow worker starts after HLOD selection and overlaps the main camera
and ray scene work. Each cascade tracks its own volume and source membership.
The static selection is reusable while the camera slice, light projection,
static snapshot, HLOD cut and receiver settings are unchanged. Moving and
posed surfaces are evaluated every frame. The main view uses three stages.

1. **Receiver coverage.** A 64 × 64 light-space grid stores the farthest
   receiver depth per tile, including non-casting surfaces and GPU instances.
   Large scenes use conservative spatial cluster bounds for the receivers.
   The grid covers the cascade blend band, jitter, shadow filter footprint
   and the volume march. Fully fog-covered slices keep the swept volume test.
   Invalid receiver bounds disable fine rejection. A static caster needed
   only by a moving receiver is drawn with that frame's dynamic overlay.
2. **Static and dynamic depth.** A moving camera can render a combined layer.
   Repeated projections with at least 128 static casters and dynamic geometry
   can promote a clean static layer into a private D32 image. Each subsequent
   hit restores that depth before drawing dynamic rigid and skinned casters.
   A static-only view can import an intact atlas layer directly. A private
   layer costs 4 MiB at 1024, 16 MiB at 2048 or 64 MiB at 4096. Allocation
   failure keeps combined rendering. Replacing the shadow array retires these
   images. Light, bias, resource, selection and LOD changes invalidate reuse.
3. **Light-space Hi-Z and Cluster LOD.** Main cascades with at least 2,048
   selected candidates can reuse the Deferred GPU scene. Broad occluders and
   HLOD proxies write depth first. Compute builds a pyramid from this layer
   and tests the remaining static geometry. The orthographic error metric
   uses shadow texels and the scene's meshlet pixel error. Missing stream
   pages fall back to resident geometry. Only the main camera requests pages.
   The three layers share the pyramid and reuse the fenced indirect buffers
   before the G-buffer begins. Disabling GPU static culling or losing GPU
   support retains CPU shadow submission.

**Diagnostics > Sun shadows** counts candidates across cascades, so one object
may appear more than once. Receiver rejection counts objects. Hi-Z counts GPU
tasks, including meshlets. The last GPU counters describe the last completed
cull per layer and can remain displayed while that layer is cached. Use the
Frame Graph to see depth restores, dynamic draws and actual culls in a frame.

For a controlled comparison, set any of the following variables to `1` before
launch and remove it to restore normal behavior. These switches do not change
the camera's culling path, shadow resolution, cascade splits or DDGI budget.

| Variable | Disabled work |
| --- | --- |
| `STEER_DISABLE_SUN_CACHE` | Split depth and retained static draw lists |
| `STEER_DISABLE_SUN_RECEIVERS` | Fine receiver filtering |
| `STEER_DISABLE_SUN_GPU` | Light-space Hi-Z and shadow Cluster LOD |

Run `Tests/Rendering/run-shadow-caster-tests.ps1` for static selection, moving
receivers, cache invalidation, PCF and volume coverage. Run
`Tests/Rendering/run-occlusion-gpu-tests.ps1` for the three light projections,
indirect scratch reuse, orthographic LOD and camera feedback.

With time-of-day lighting and volumetric lighting enabled, the renderer
prepares the volume pipelines and scattering target when the dynamic sky
becomes available. This can move first-use work into the initial night
frame. The renderer still requires an active light before recording either
volumetric pass.

To measure a solar-time regression, compare the same stationary view at
midnight and noon with the clock paused. Separate the first frame after
the edit from sustained frame times. Capture GPU pass timings separately
from the FPS run because frame graph capture also hashes the scene inputs.

## Pass GPU profiling and reproducible path comparisons

Open **Frame Graph > GPU timings**. The caption and Pass rows refer to the same
captured frame, not to the newest CPU frame with older GPU numbers overlaid.
Last/mean/peak values retain a 120-sample rolling window per matching Pass layout;
the Forward/Deferred summary also shows frame P95. A comparison delta requires
at least 30 completed samples per path, equal rendering settings and a stable
scene/camera throughout both windows. Different MSAA levels are shown as
separate conditions and are not treated as a matched comparison.

Sequential completion timestamps partition the recorded graphics commands.
Their intervals include synchronization, layout transitions and stalls assigned
to those sections; they are not isolated shader timings. Logical sub-stages
inside one rendering instance can be measured separately. The Pass-profiler
total excludes its query-pool reset before the first timestamp; Diagnostics'
existing whole-frame interval can therefore be slightly larger. Host acquire,
presentation blocking and scanout are not Pass GPU execution. This follows the
[Vulkan timestamp synchronization scope](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdWriteTimestamp.html).

The pool reserves up to 512 Passes per in-flight slot. Overflow keeps measured
rows and the complete frame total, with N/A for the remaining rows. Unsupported
queues/pools and unavailable results remain N/A. Query reads occur only after
the existing frame fence, without `VK_QUERY_RESULT_WAIT_BIT` or a profiling
`vkDeviceWaitIdle`. Profiling runs when the panel captures a frame or when a
benchmark explicitly enables it.

After building Release, run:

```powershell
Tests/Rendering/run-rendering-performance-benchmark.ps1
```

The optimized harness loads Bikers' actual `Assets/Models/Level.glb` at the same
2x transform as `level::Init`, with the Bikers editor camera fixed at
`(-145, 10, -72)` toward `(-152, 3, -84)`. It freezes simulation and shader time,
disables particles and requests unlimited presentation. It tests 1280x720 and
1920x1080, 2 versus 16 lights, and a recursive Portal case. A hidden undecorated
window avoids native title-bar limits reducing the requested client extent;
every measured block checks the actual render-target size and light count.

Both main paths use 1x+TAA with the same SSR/SSAO/Bloom/ACES/IBL settings. Each
condition uses Forward/Deferred/Deferred/Forward (ABBA), followed by a Forward
4x+TAA reference. Each block warms up 60 frames and records 120 distinct completed
GPU frames. Deferred's Portal case includes its independent Portal HDR histories;
Forward's Portal path has a different temporal quality/cost, which must be
considered when interpreting that comparison. Profiling stays enabled for both.

CSV frame samples, ordered per-Pass aggregates, block means/P95 and logs are
written under `Intermediate/Diagnostics/rendering-performance`. This is a frozen
environment workload with controlled lights and Portals, not a full gameplay
benchmark: it excludes rider animation, gameplay/physics/audio and does not
claim a CPU frame time or game FPS. GPU clocks and desktop scheduling are not
locked. Run measurements without another rendering test or editor consuming
the GPU. Use Pass bottlenecks and repeated-block variation when deciding
whether a small difference is meaningful.

The retained [2026-11-30 Forward/Deferred assessment](RenderingPerformance.md)
includes raw data, Pass bottlenecks and the Tile/Cluster/Deferred-MSAA evaluation.

## Model asset lifetime

Imported models are cached by normalized source path, file size and modification
time. Each mesh entity holds a shared asset lease. Drag previews use the same
asset as committed instances; cancelling a preview drops its lease. Editor and
Play retain independent entities, physics and animation state while sharing
immutable model GPU allocations. Runtime-generated meshes retain a world lease.

After the last lease disappears, the renderer retires the asset before recording
the next frame. Images, views, buffers and the asset's descriptor pool remain alive
until the graphics-queue submission serial is known complete through an existing
frame fence. Vacant index ranges can be reused without renumbering live objects.
Cold imports drain unused retired assets before allocating a replacement.

Diagnostics shows live model assets, meshes, textures, VMA allocation bytes,
pending releases and cumulative uploads. These figures cover model assets only;
they exclude render targets, particles, UI, driver allocations and other apps.
Pending bytes are separate from live bytes. Driver/VMA heap-block capacity may
remain reserved even after individual allocations are freed.

For regression coverage, run `Tests/Project/run-generic-play-integration-tests.ps1`
after building Release Editor/Engine. It checks real allocation recovery and
shared ownership with hidden Vulkan windows; it does not guarantee a particular
FPS or measure input latency.
