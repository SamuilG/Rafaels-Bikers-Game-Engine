# Deferred rendering

Select **Forward** or **Deferred** in the editor's top **Renderer** menu, which
shows the selected path. The same control is at the top of **Render Settings**.
Selecting a renderer while the Scene viewport shows a diagnostic returns that
viewport to Default. Deferred is the initial path for the session. Switching
paths resets temporal history and frame statistics.

The [world-space ray query views](RayQuery.md) can be used with Default shading
to inspect the geometry available for DDGI in either rendering path.
See [DDGI diffuse probe lighting](DDGI.md) for the optional Deferred lighting
pass, probe update budgets and comparisons against SSGI.
[Main directional shadows](ContactShadows.md) defaults to cascaded shadow maps.
The optional hybrid mode traces a short ray towards the sun after G-buffer
generation. Deferred lighting combines this R8 mask with the cascade visibility
for direct light. Other light sources keep their original shadows.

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
| Material AO / dielectric specular | RGBA16F | Material occlusion in R and [packed dielectric F0 and weight](PBR-MaterialInstances.md) in GBA. Use an unfiltered texel fetch. |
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
shadow sampling, IBL controls and HDR clamp. It writes the same HDR scene and
coverage targets. Tone mapping stays in the existing composite pass.

Frame Graph displays the HDR sequence and its render target dependencies:

```mermaid
flowchart TD
    P[Portal Forward views and sorted transparency] --> PT[Independent Portal HDR TAA]
    G[Opaque / skinned G-buffer] --> L[Deferred PBR lighting]
    L --> S[Skybox and Portal surfaces]
    PT --> S
    S --> E[SSR and SSAO]
    E --> H[HDR screen-space composition]
    H --> V[Main-view volumetric lighting when enabled]
    V --> A[Sorted Forward transparency]
    A --> T[Main HDR TAA]
    T --> B[HDR Bloom prefilter and pyramid]
    B --> C[Composite / exposure / ACES]
    C --> O[Refraction, particles and debug overlays]
    O --> F[Camera effects and UI]
```

**Deferred HDR effects (SSR / SSAO)** applies opaque screen-space effects before
transparency. Portal pixels keep their remote-camera radiance instead of
receiving main-camera SSR/AO. The final composite bypasses these effects once
they have been applied in HDR, so neither effect nor tone mapping runs twice.
Deferred SSR applies the receiver's GGX split-sum specular response and replaces
only the environment specular term in proportion to hit confidence. A miss
retains the environment term. Both paths of the Deferred HDR composition use
the same signed specular correction, then the SSGI path adds the diffuse bounce.
The Forward renderer and the SSR buffer view use the existing trace output.

Forward and Deferred SSR trace four consecutive samples at a time. For each
complete group, the tracer bounds the projected segment and its bilinear
depth taps. It selects a mip where at most two tiles per axis cover that
rectangle and combines their minimum and maximum depths. A group can be
skipped only when the entire segment misses the surface depth range,
including the configured thickness. A missing or insufficient hierarchy
falls back to native depth samples. The first hit or viewport exit in sample
order ends the march. The final group stays within the distance-dependent
step budget, and a hit keeps the same five binary refinement steps.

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
depth. Bloom is extracted from resolved HDR using a scene mask that includes
transparent and remote Portal coverage. Sky pixels keep their source Bloom
eligibility. The same mask retains the Portal marker for camera effects. Refraction shards,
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

## Volumetric lighting

Use **Render Settings → Rendering → Volumetric Lighting** in a Deferred view
with a primary directional light or a spotlight. The effect defaults to off. Settings are
stored in the scene, and **Reset Volumetric Lighting** restores the defaults.

| Control | Default | Effect |
| --- | ---: | --- |
| Fog density | 0.015 | Extinction per scene unit through the medium |
| Fog scattering strength | 1.0 | Scales the light scattered toward the camera |
| Fog anisotropy (g) | 0.35 | Positive values favor views looking toward a light source |
| Fog distance | 40 | Caps the ray length, including sky rays |
| Fog ray steps | 16 | Sets the integration steps along each light's visible ray segment |

The integrator samples a uniform medium at half the native render resolution
using stable spatial jitter. The primary directional light reuses its three CSM
cascades. Spotlights use their authored color, intensity, range, and inner and
outer cone angles. Each spotlight marches only the part of the view ray inside
its range and outer cone, which concentrates samples on narrow beams.
The engine's assigned shadow-casting spotlight uses shadow layer 3. Additional
spotlights contribute unshadowed scattering within their cones. Spotlights can
illuminate the fog on their own or alongside the sun. The depth-guided upscale
composites linear HDR
scattering and Beer–Lambert attenuation at full native resolution. Frame Graph
reports integration, composition and the copy to scene color separately.

The main pass runs after SSR, SSAO and optional SSGI, before HDR transparency,
TAA or DLSS, exposure and Bloom. The main view integrates to the Portal surface
using its depth. A visible primary linked Portal integrates from its exit plane
at quarter viewport width and height with eight ray steps, then blends the
reconstructed scattering and transmittance into the Portal's HDR color. The
contribution fades in as the aperture grows or the camera approaches. Forward
and diagnostic views bypass the effect.

## Screen-space global illumination

Select **Deferred**, then enable **Screen Space Global Illumination (SSGI)**
under **Render Settings > Rendering** in a Default viewport. It is off by
default. **SSGI strength** (0–8, default 1) scales local diffuse bounces
in HDR before tone mapping. **SSGI radius** (0.5–32, default 4) limits
the source distance in scene units.

**Visibility slices** is the default method. It samples both sides of each
screen-space slice in order of increasing screen distance, then projects each
depth sample and its estimated thickness to angular sectors. Only newly covered
sectors contribute. Receiving cosine, emitter facing and the solid angle of a
sector weight the radiance. **SSGI slices** controls angular coverage (1–4,
default 2). **SSGI steps per side** controls samples along each direction (4–16,
default 12). **SSGI thickness** controls the estimated surface depth (0.1–5 scene
units, default 1). Increasing it can help more distant surfaces contribute and
can hide fine occlusion details. See the [three.js SSGI example](https://threejs.org/examples/webgpu_postprocessing_ssgi.html)
and [Screen Space Indirect Lighting with Visibility Bitmask](https://cdrinmatane.github.io/cgspotlight-slides/ssilvb_slides.pdf).

**Ray march** uses cosine-weighted rays with 12 near depth steps and
intersection refinement. Radii above 12 scene units add up to 12 farther steps.
**SSGI rays** sets the maximum rays per half-resolution pixel (4–16, default 4).
The trace compares projected depth directly and refines the first crossing
four times. An unresolved silhouette blocks the ray.

Both methods distribute directions across neighboring pixels and a 32-frame
sequence. With more than four steps per side or at least eight rays, a stable
receiver can use two thirds of its budget, rounded up (minimum four). For
example, 12 steps become 8 and 16 rays become 11. Newly visible surfaces,
depth edges, unreliable history and motion above 1.25 native pixels per frame
use the full budget. Each 8×8 tile of half-resolution pixels refreshes at
full budget once every eight frames. Profile a moving camera as well as a
stationary one when choosing an upper limit.

**Radiance Cascades (RC)** is an optional screen-space method for a single
diffuse bounce. It uses the same strength, scene-unit radius and HDR source as
the other two methods. Existing scenes retain their saved selection. New
settings still default to Visibility slices with SSGI disabled.

| RC control | Default | Effect |
| --- | ---: | --- |
| Cascades | 4 | Split the radius into 1–5 adjacent distance intervals |
| Probe spacing | 4 px | Choose 4 or 8 native render pixels between C0 probes |
| Base directions | 8 | Choose 8 or 16 full-sphere angular bins per C0 probe |
| Trace steps | 8 | Take 4–16 depth steps per active direction per interval |
| Interval scale | 2 | Set the ratio of successive outer distances from 1.5 to 4 |
| Thickness | 0.5 | Set the depth slab for ray hits from 0.05 to 5 scene units |
| History weight | 0.85 | Set the stationary history blend up to 0.95. Zero disables GI history blending. Ray directions stay fixed at every setting |

At radius 4 the default intervals are [0, 0.5], [0.5, 1], [1, 2] and [2, 4].
Each farther level doubles probe spacing and splits each direction into two
equal solid-angle bins. A fullscreen pass for each level traces its interval
and merges the next farther level into it. Each RGBA16F texel holds radiance
in RGB and transmittance in alpha. SSR and RC share the depth hierarchy even
when SSR is off. Without hierarchy support RC falls back to native depth.

**RC v2** keeps the existing atlas sizes and settings. C0 uses one ray per
bin for cosine integration. From C1 onward, a bin traces two directions
aligned with the next angular subdivision. Each ray can inherit the matching
farther interval independently before the two results are averaged. Opaque
hits block continuation. Rays leaving the screen stay open and contribute
no farther radiance. The 2×2 spatial sampling pattern stays fixed across
frames. The extra ray work is confined to the coarser levels. Each interval
refines its first depth crossing three times. A crossing outside the allowed
thickness blocks farther intervals and contributes no radiance. Near the
slab boundary, radiance fades to reduce sudden changes in the hit color.
The resolve evaluates opposite direction pairs together and fetches only
the member facing the receiver.

During both merging and C0 reconstruction, matching surface normals and
plane distances qualify a neighboring probe. One to five depth and portal
samples along the link then check for intervening geometry. Expected depth
accounts for perspective so a receding floor can still share illumination.
Far intervals fade out when too few probes match.

RC reprojects at half resolution and validates the depth and normal of
each history tap. During motion, neighborhood variance bounds the accepted
color along the line between the current and previous RGB values. A drop in
the fraction of blocked directions reduces stale history even on stationary
receivers. The spatial filter follows eight directions, checking every
half-resolution depth sample and stopping at discontinuities or invalid
guides. The material pass then applies the diffuse bounce once.

**RC debug view** can show probe centers, merged radiance or transmittance for
the selected level. **Confidence** shows the cosine-weighted fraction of
directions blocked by screen-space hits at C0. These views bypass GI filtering
and material response. They override **Show SSGI only** until **Normal shading**
is selected. Diagnostic view and level are temporary. **Reset Radiance Cascades**
resets RC controls and keeps the shared radius and strength.

For a comparison, keep the camera and exposure fixed, select **Show SSGI only**
and switch methods. Allow history to settle after each switch. Frame Graph
reports **RC trace / merge Cn** and **RC irradiance resolve** in place of
**SSGI ray trace**. The four default atlases use about 14.9 MiB at 1920 × 1080,
allocated on first use and retained for switching. Camera motion and AA jitter
can change which surfaces are sampled. Very thin dividers can fall between
visibility samples. The method cannot trace hidden or off-screen geometry.

### Diffuse sky lighting

Under **Screen Space Global Illumination (SSGI)**, switch **Sky Lighting Mode**
from **Legacy IBL** (the default) to **SSGI**. Keep **Environment / IBL**
enabled and its total and diffuse strengths above zero. All three SSGI methods
support this mode without hardware ray queries. Active DDGI takes priority.
When DDGI is off or unavailable, enabled SSGI uses its own sky settings.

**Sky Contribution** blends between legacy diffuse IBL at 0 and full SSGI
sky lighting at 1. **Sky Intensity** (0–8, default 1) scales only the SSGI
share. Given the material's usual diffuse environment response, the composite
multiplies it by `(1 - contribution) + contribution × visibility × intensity`
before SSR and SSAO. Specular IBL, the sky background and remote Portal views
keep their existing shading.

Visibility comes from the angular coverage of the existing SSGI samples.
The trace and filters carry it alongside local radiance in the alpha channel.
Dark geometry can block the sky even when it emits no light. Directions with
no screen-space evidence stay open, so occluders outside the view or beyond
the sampling radius can leave interiors too bright.

**Show Sky GI Only** isolates the SSGI sky share. **Sky Occlusion Debug**
shows visible sky in white and full occlusion in black. **Show SSGI only**
includes local bounces and the SSGI sky share. These temporary views exclude
main-view transparency and Bloom. RC diagnostic views take priority.

### Local bounces and history

When enabled, Deferred Lighting writes a separate HDR radiance source. It contains
shadowed direct diffuse, the remaining legacy diffuse IBL share, and emission.
The source is weighted by the emitter's visible coverage.
With legacy IBL a red wall lit by the sky can transfer color onto the floor.
At full takeover, SSGI evaluates the sky once on the receiver. Specular
highlights and previously accumulated GI are
excluded from the source. The final HDR pass uses the same SSR and SSAO base
with the effect on or off, then adds the local diffuse bounce with the receiver's
material response. Samples with no visible source contribute zero.

SSGI has its own temporal accumulation and works with TAA off. Rigid and
skinned motion vectors are shared with TAA. Changing the SSGI sampling
method or its settings invalidates the GI history. The history uses previous
depth, normals and local radiance bounds to reject or constrain history.
Each of the four history taps is validated independently. Reprojection and
upsampling align to the actual native pixel centers, including the shorter
final interval on an odd-sized axis. Slices and rays use a two-ring spatial
filter that checks the intervening surface before accepting an outer sample.
Portal surfaces reject both the
emitter and receiver roles. Transparent surfaces and remote Portal views keep
their existing shading. Areas outside the view or behind visible surfaces
depend on the environment fallback.

The following measurements predate adaptive ray sampling and the shared
history filter. A fixed 720 x 500 view of Sponza on an RTX 2060 SUPER
measured 22,630 upward-facing pixels in the center floor band. At strength 1,
the mean linear GI luminance rose from 0.000343 at radius 12 and four rays to
0.001139 at radius 32 and four rays, 0.001174 at eight rays, and 0.001187 at
sixteen rays. The corresponding trace-only GPU intervals were 0.26, 0.43,
0.82 and 1.60 ms over 80 completed frames per setting. This measurement uses
a fixed view and an isolated linear lighting readback.

With the same camera, radius 32 and strength 1, an A/B run measured a mean
linear GI luminance of 0.001172 for eight rays and 0.001732 for two slices with
twelve steps per side and thickness 3.0. The trace intervals were 1.00 ms and
0.58 ms. The fraction of the floor band above 0.001 rose from 79.8% to 99.0%.
Using thickness 1.0 with those slice settings measured 0.000922. For a visible
comparison in Sponza, use radius 32, thickness 3.0 and strength 6 with the
same camera and switch between the two methods.

The four SSGI passes appear in Frame Graph. One full-resolution and six
half-resolution RGBA16F targets add about 39.6 MiB at 1920 x 1080 before allocator
overhead. The motion system also allocates its existing TAA targets if neither
effect has used them yet. Run the Bikers Level on/off benchmark with
`Tests/Rendering/run-rendering-performance-benchmark.ps1 -Ssgi`.

Before the Deferred specular SSR and long-radius changes, the frozen two-light Level workload on
an RTX 2060 SUPER measured 10.60 ms off
and 12.46 ms on at 1080p with TAA. The four SSGI pass intervals averaged 0.87 ms
for tracing, 0.50 ms for temporal resolve, 0.08 ms for spatial filtering and
0.33 ms for upsampling and composition. At 720p, the off/on means were
6.23/6.79 ms. These are GPU intervals for a fixed view, with 120 measured frames
per block in off/on/on/off order. The trace stays under 1 ms in this run, so
this implementation keeps single-level depth stepping.

## DLSS Super Resolution

In the editor, use **Render Settings → Renderer → Deferred**, select the
**Game Viewport**, and set **Super Resolution** to **DLSS Quality** for upscaling
or **DLAA** for temporal antialiasing at the native viewport resolution. It
defaults to **Off**. Both modes use the NGX temporal pass. If NGX cannot start,
the renderer uses the native output resolution with the configured antialiasing
settings.

For DLSS Quality, the SDK chooses the scene resolution from the viewport render
target's output size. DLAA uses that output size directly. The G-buffer, motion,
Portal views and screen-space effects share the scene resolution. NGX
reconstructs HDR after Portal composition and transparent materials. Bloom
thresholds the scene HDR at the original render resolution so
fine specular peaks can seed the glow. Both modes stabilize the first Bloom
level at half the scene extent, rounded up, using scene depth, jitter and
input-pixel motion. The final composite adds the halo to the reconstructed HDR.
Exposure metering uses the reconstructed HDR. Tone mapping, depth-tested
overlays, refraction and camera effects run at the output resolution. The Frame
Graph shows both sizes and a separate GPU duration for **DLSS Super Resolution**
or **DLAA**, depending on the active mode.

On Windows x64, Premake discovers a complete NVIDIA DLSS SDK in
`Intermediate/ThirdParty/DLSS` or `Intermediate/ThirdParty/DLSS-*`.
The build links the NGX loader and copies the release runtime beside the
executable. Pass `--dlss-sdk` to choose another location or `--no-dlss` to
build without the SDK.

```powershell
.\premake5.exe --dlss-sdk="Intermediate/ThirdParty/DLSS-310.9.16" vs2026
```

## Verification

`Tests/Rendering/run-deferred-gpu-tests.ps1` compiles the production shaders and
reads back Forward and Deferred outputs for controlled lighting cases. It checks
material/normal packing, D32 depth, direct lights, metallic and roughness
extremes, IBL settings, CSM/spot shadows, normal maps, alpha cutoff, partial alpha,
dither, clipping, HDR emission, the scene mask and an empty background. Its standalone
pipeline fixture shares Vulkan setup with the PBR regression suite through
`PbrGpuHarness.hpp`; it does not instantiate the engine's pipeline factories.
It also checks premultiplied HDR transparency, low alpha, depth occlusion
without writes, reactive coverage, mixed rigid/skinned sorting, HDR SSR/AO
composition and Portal exclusion. SSGI readback
checks color bounce from an emissive surface, valid and rejected history,
metallic receivers and Portal exclusion. A fixed perspective camera over a
gray floor checks that the red bounce is stronger near a sky-lit wall and that
the HDR difference matches the isolated GI, with SSAO and SSR held fixed.
The RC tests inject colored radiance on a plane, then insert a two-pixel
foreground wall or portal. Readbacks check both sides of the divider after
merging, reconstruction and spatial filtering. Other fixtures check rays
that leave the screen, suppression of alternating color patches, symmetric
subpixel reprojection, moving outliers and disappearing hits.
The Deferred SSR shader is also traced against that geometry. Its GPU pixels
check the receiver's specular response, the IBL subtraction, the stronger
reflection on metal, and zero correction when a ray misses.

`Tests/Rendering/run-pbr-gpu-tests.ps1` checks the existing Forward regression
suite. `Tests/Rendering/run-anti-aliasing-integration-tests.ps1` instantiates the
production renderer and checks repeated path switches, retained MSAA, G-buffer
resources and graph dependencies, resize, TAA, linked portals, diagnostics and
reinitialization with an older project's asset root. These tests verify behavior
and rendering parity; they do not establish a performance advantage.
The integration suite also checks HDR/TAA/Bloom/tone-map order, reactive inputs,
effect toggles, transparent depth/normal preservation and separate Portal
histories across a resize. It checks that SSGI shares one motion pass with TAA,
accumulates with TAA disabled, and handles an odd render extent and diagnostic
transitions. The AA GPU suite checks HDR accumulation, reactive
rejection and coverage-preserving writeback.
