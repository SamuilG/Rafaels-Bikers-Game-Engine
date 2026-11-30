# Deferred rendering

Select **Forward** or **Deferred** in the editor's top **Renderer** menu, which
shows the selected path. The same control is at the top of **Render Settings**.
Selecting a renderer while the Scene viewport shows a diagnostic returns that
viewport to Default. Forward is the initial path for the session. Switching
paths resets temporal history and frame statistics.

Deferred moves the main viewport's opaque material rendering to a G-buffer,
then evaluates lighting in a fullscreen pass. Static, skinned and procedural
checkpoint geometry use their existing vertex transforms, clipping and material
inputs. Material sampling, normal mapping and geometric roughness are shared
with Forward. Their derivatives are evaluated before alpha, dither and portal
clip discards so both paths agree at cut edges.

The initial G-buffer prioritizes parity over memory compression:

| Attachment | Format | Contents |
| --- | --- | --- |
| Albedo / alpha | RGBA16F | Linear base color, material alpha |
| Normal / roughness | RGBA16F | World normal, final roughness; existing normal target |
| Emissive / metallic | RGBA16F | HDR emissive radiance, metallic |
| Material AO | RGBA16F | Material occlusion in R, remaining channels reserved |
| Depth | D32F | Existing scene depth; world position is reconstructed |

Three new RGBA16F targets add 24 bytes per pixel, approximately 47.5 MiB at
1920 x 1080 before allocation overhead. Existing normal/depth and HDR outputs
remain shared with the rest of the renderer. Targets are reconfigured on resize
and released with the renderer.

HDR composition adds one reusable RGBA16F scratch target and three R8 reactive
masks (main view and two portal cameras). The HDR scratch is allocated on first
use of Deferred; switching back retains it for reuse. Each visible portal's TAA
resources are allocated lazily and own two RGBA16F histories plus a motion target.
At 1080p the scratch/masks add approximately 21.8 MiB, and each allocated portal
TAA adds approximately 47.5 MiB, before allocation overhead. Size changes rebuild
these resources after outstanding work completes.

The lighting shader shares Forward's direct PBR, directional cascade and spot
shadow sampling, IBL controls, HDR clamp and Bloom extraction. It writes the same
HDR scene and bright targets. Tone mapping stays in the existing composite pass.

Frame Graph displays the HDR sequence and its render target dependencies:

```mermaid
flowchart TD
    P[Portal Forward views and sorted transparency] --> PT[Independent Portal HDR TAA]
    G[Opaque / skinned G-buffer] --> L[Deferred PBR lighting]
    L --> S[Skybox and Portal surfaces]
    PT --> S
    S --> E[SSR and SSAO]
    E --> H[HDR screen-space composition]
    H --> A[Sorted Forward transparency]
    A --> T[Main HDR TAA]
    T --> B[Bloom extraction and blur]
    B --> C[Composite / exposure / ACES]
    C --> O[Refraction, particles and debug overlays]
    O --> F[Camera effects and UI]
```

**Deferred HDR effects (SSR / SSAO)** applies opaque screen-space effects before
transparency. Portal pixels keep their remote-camera radiance instead of
receiving main-camera SSR/AO. The final composite bypasses these effects once
they have been applied in HDR, so neither effect nor tone mapping runs twice.

glTF **BLEND** materials use **Forward transparency (HDR)** with the same PBR,
shadow and IBL code. Rigid and skeletal draws are sorted together by view-space
bounds center, blended with premultiplied alpha, and depth-tested without writing
depth or opaque normals. They do not cast opaque shadows. Masked/cutout materials
remain in the G-buffer. Sorting is per object: intersecting meshes and internal
triangle ordering are not order-independent transparency. Forward and recursive
Portal views also use this transparent-material path at 1x sampling.

With TAA enabled, final Portal A and B views have independent HDR histories;
recursive scratch layers use current-frame rendering. Histories advance only
for scheduled views and reset when disabled/culled, resized or cut. Reactive
masks reject recursive portal coverage, transparent pixels and their one-pixel
neighborhood. Crossing-wave frames conservatively invalidate the portal view.
The main view treats portal surfaces as reactive while sampling the already
resolved remote view, avoiding incorrect surface-plane motion vectors for the
remote world.

Main TAA resolves HDR after transparency and before Bloom/exposure/ACES. RGB-only
history writeback preserves scene coverage alpha; history alpha remains linear
depth. Bloom is extracted from resolved HDR while retaining authored
Portal/transparent Bloom and the Portal coverage marker. Refraction shards,
ground waves, particles, debug overlays and camera effects retain their existing
display-stage ordering; overlays use the unjittered camera. Diagnostic view
modes keep their existing pipelines.

Deferred currently uses **1x sampling**. The editor disables MSAA while it is
selected and retains the user's Forward MSAA preference for the return switch.
Enable **Temporal Anti-aliasing (TAA)** to use the main and visible Portal
histories; it is not enabled automatically.
Resize, path changes and diagnostics keep the existing history invalidation
rules. This implementation does not add Deferred MSAA, tiled/clustered light
culling or order-independent transparency. Transparent
pixels conservatively use current-frame color, so they avoid history ghosts
without receiving temporal accumulation themselves.

Frame Graph now includes per-Pass GPU timing and guarded Forward/Deferred
comparisons. See [the measured performance assessment](RenderingPerformance.md)
for the current workload results and Tile/Cluster/MSAA priorities.

## Verification

`Tests/Rendering/run-deferred-gpu-tests.ps1` compiles the production shaders and
reads back Forward and Deferred outputs for fourteen controlled cases. It checks
material/normal packing, D32 depth, direct lights, metallic and roughness
extremes, IBL settings, CSM/spot shadows, normal maps, alpha cutoff, partial alpha,
dither, clipping, HDR emission, Bloom and an empty background. Its standalone
pipeline fixture shares Vulkan setup with the PBR regression suite through
`PbrGpuHarness.hpp`; it does not instantiate the engine's pipeline factories.
It also checks premultiplied HDR transparency, low alpha, depth occlusion
without writes, reactive coverage, mixed rigid/skinned sorting, HDR SSR/AO
composition, Portal exclusion and Bloom coverage preservation.

`Tests/Rendering/run-pbr-gpu-tests.ps1` checks the existing Forward regression
suite. `Tests/Rendering/run-anti-aliasing-integration-tests.ps1` instantiates the
production renderer and checks repeated path switches, retained MSAA, G-buffer
resources and graph dependencies, resize, TAA, linked portals, diagnostics and
reinitialization with an older project's asset root. These tests verify behavior
and rendering parity; they do not establish a performance advantage.
The integration suite also checks HDR/TAA/Bloom/tone-map order, reactive inputs,
effect toggles, transparent depth/normal preservation and separate Portal
histories across a resize. The AA GPU suite checks HDR accumulation, reactive
rejection and coverage-preserving writeback.
