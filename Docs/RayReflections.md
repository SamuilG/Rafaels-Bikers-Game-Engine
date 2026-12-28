# Single-bounce reflections with indirect lighting

In **Render Settings → Lighting → Reflections**, turn on reflections and select **Reflection Mode**.
Use the Deferred renderer and Default shading. The default preset is **Hybrid
SSR + RT**, **GGX glossy (7.3)** and **64 Hybrid SSR steps**. The step count
limits the screen-space march. Each eligible RT cell still traces at most
one reflection ray. Forward rendering and devices without ray queries use SSR.

New scenes and missing fields in older scenes inherit these defaults. For
example, a saved Hybrid mode without a technique now uses GGX. Explicit
mode, technique, step budget, distance, strength and `ssrEnabled` settings
are preserved, including disabled reflections. For **Hybrid** and **Ray Traced**,
use **RT technique** to select **Legacy**, **Stable mirror**, **GGX glossy**
or **Stabilized GGX**. Diagnostics are temporary.

## Choosing a technique

| RT technique | Ray direction | Material at the reflected hit | Filtering |
| --- | --- | --- | --- |
| Legacy (7.1) | Perfect mirror | Triangle normal and 16 × 16 proxy maps | Original resolve, no reflection history |
| Stable (7.2) | Perfect mirror | Interpolated vertex normal and selectable texture detail | Highlight suppression and temporal reprojection |
| GGX glossy (7.3) | Mirror below the threshold, GGX visible normal above it | Same as Stable | Two spatial scales and temporal reprojection |
| Stabilized GGX | GGX visible normals with stratified samples | Same as GGX glossy | Adaptive history, neighborhood variance and partial SSR stabilization |

For a direct comparison start with **Ray Traced**, half resolution, and a
metallic receiver with roughness 0.24. Switch between the four techniques.
Lower the roughness below 0.08 to check mirror detail. Use **Hybrid** to
compare mixed sources, and **Reflection source** to see their actual coverage.
Pure **SSR** always uses its original screen-only path.

## Controls

| Control | Default | Effect |
| --- | --- | --- |
| Reflection Mode | Hybrid SSR + RT | SSR uses the existing screen trace. Hybrid uses SSR and fills missing or fading regions with ray queries. Ray Traced skips the SSR trace. |
| RT technique | GGX glossy (7.3) | Select the reflection algorithm independently of the source. |
| Skinned reflections | Off | Include animated meshes in Hybrid and Ray Traced hits, even outside the camera view. Works with all four RT techniques. |
| Skin triangle budget | 64,000 | Total animated triangles, from 1,000 to 256,000. Admit whole bone palettes with player attachments first. |
| Refit TLAS | On | Update an existing top-level structure for a compatible animated scene. Turn off to compare with a full build. |
| Half-resolution RT | On | Trace one sample per 2 × 2 cell, then reconstruct at full resolution. The hybrid screen pass still runs at full resolution. |
| Max roughness | 0.45 | Fade the replacement back to GGX IBL towards this limit. |
| Ray distance | 40 | Maximum length of the reflected world-space ray in scene units. |
| Reflection strength | 1 | Scale the replacement. Zero leaves the original specular IBL. Values above 1 boost the hit radiance. |
| Reflection source | Off | Cyan shows a screen hit, orange shows a ray hit, blue shows the environment fallback and black indicates no source or an excluded surface. Mixed colors show transitions. |
| RT hit distance | Off | Yellow indicates a near ray hit and blue a distant one, scaled logarithmically. SSR and misses are black. |
| Hit material | Balanced | Proxy uses 16 × 16 maps. Balanced and High limit the effective longest dimension to 128 and 512 texels. Native uses the original mip chain. |
| Hit normal maps | On | Use tangent-space normal maps and material normal scale at textured ray hits. Vertex normals remain available without normal maps. |
| RT alpha test | Off | Original reflection-only option for textured hits. Its shadow rays keep opaque traversal. |
| Shared RT alpha test | Off | Under Rendering path. Uses one [cutout test](RayQuery.md#shared-rt-alpha-test) for all reflection techniques, their hit-point shadows, DDGI and contact rays. Takes priority over the reflection-only option. |
| Hybrid SSR steps | 64 | Budget from 16 to 128 steps. Legacy and plain SSR keep 128. Reducing steps can shift more work to RT. |
| Mirror roughness | 0.08 | In GGX mode the ray direction transitions to the stochastic lobe across the next 0.08 roughness units. Hybrid fades the planar screen hit across this band and skips the screen march above it. |
| RT spatial filter / strength | On / 1 | Limit unsupported peaks. GGX also filters the lobe at two spatial scales, weighting by the receiver plane, normal and roughness. |
| RT temporal filter / history frames | On / 12 | Stable mirror and GGX glossy accumulate 2–32 frames independently of TAA. |
| Stable history limit | 32 | Stabilized GGX uses a separate 2–48 frame cap. Raise this for noisy stationary surfaces. |
| History clip sigma | 2.00 | Width of the accepted luminance range in local standard deviations, from 0.5 to 4. Lower this if bright highlights linger. |
| RT motion response | 0.75 | From 0 to 1. A higher value shortens history during motion. Check moving highlights for noise. |
| SSR transition | 0.85 | From 0 to 1. Stabilizes partial screen hits in Hybrid. Zero keeps the live screen contribution. |
| Combined hit radiance | Off | Shows the incoming screen and ray signal before the receiver BRDF, environment replacement and post processing. Use a separate lit capture to assess final color and motion. |
| Raw RT / Filtered RT | Off | Compare incoming ray light before the material response. The display uses the engine's buffer viewer. |
| RT history length / rejection | Off | Brightness shows the fraction of the history cap. Red starts a new history, green reuses history and black skips RT. Allow a few frames after changing the diagnostic. |
| Skinned RT hits | Off | Stable mirror and both GGX techniques. Green marks stationary animated hits. Yellow, orange and red indicate increasing motion. Other hits, including SSR, are black. |

## Stabilized GGX

Select **Hybrid SSR + RT → RT technique → Stabilized GGX**. Expand
**Reflection filters**. Start with the same roughness limits, material
quality and 64 steps as GGX glossy. Let the camera rest for at least 32
frames. Then repeat a short pan past a thin silhouette and a glossy floor.
**Reset stabilization** restores just the four stabilization controls.
Changing the technique or filter parameters clears reflection history.

The new path scrambles a 4 × 4 stratification of the progressive GGX sequence.
It measures luminance spread from the existing plane- and normal-tested
neighborhood after limiting isolated peaks. A thin receiver may have
too few adjacent samples to identify a lone firefly. The temporal filter
checks both the previous signal and the second brightest nearby sample.
If neither supports a bright impulse, the filter applies a soft knee
to its RGB magnitude, preserving hue and hit coverage. This correction
eases off during camera motion and skips exact mirrors and moving hits.
The spatial filter strength also controls this correction.

The six-bit roughness guide preserves which side of the mirror threshold
the traced surface was on. This matters on a window just rough enough
to use random samples. Different samples can hit the sky and the frame
on successive frames. Exact hit identity and distance checks apply only
to deterministic mirrors. At a stationary, narrow glossy silhouette, the
filter weakens the history clamp and tolerates a single empty footprint.
Camera travel, known rigid motion and skinned hits disable this relaxation.

Stabilized GGX reuses the packed geometry and history pair from GGX glossy. No additional ray,
render target or velocity prepass is scheduled. A traced miss contributes
zero coverage, leaving environment lighting available. Invalid below-surface
directions have zero sampling weight. A newly exposed surface can have
the same coverage and luminance as the previous hit. The filter tests
the old color against the current per-channel range so a disappearing
object cannot keep tinting that surface just because the ray still hits.
The motion response also tightens the range during small translations
that slide reflections across distant receivers. Camera jitter alone
does not move the eye.

Within the Hybrid roughness transition the filter accepts part of the
screen hit at the chosen trace pixel. The resolve uses the same selected
corners and bilateral weights to estimate how much screen radiance is
already in the filtered signal. A fully confident screen hit stays at
display resolution. Above the transition the screen march is already
disabled. The SSR transition slider has no effect there.

A static receiver can reflect a moving object. For stochastic lobes, the filter
keeps a compact rigid-hit ID even across an isolated miss. The existing
TLAS update loop marks changed transforms in a 128-bit mask. The filter
reads this mask from the unused translation column of its eye-relative
projection. A changed reflected object can then shorten its own history
without resetting the whole image. If a moving hit brings a bright light
into view, a second bright sample can confirm its arrival. This lets the
highlight appear immediately even against a background of the same hue.
IDs separated by a multiple of 128 share a bit, so unrelated motion can
occasionally shorten history as well.
Mirror hits keep their pose and hit-distance test. Skinned hits keep their
per-hit displacement classification.

## Animated reflections in 7.4

In **Hybrid** or **Ray Traced**, enable **Skinned reflections (7.4)** and
watch the draw, triangle and skipped draw counts. The Bikers rider uses
two draws and 35,858 triangles. At a budget of 20,000 both draws are skipped.
Increasing the budget to 64,000 admits the whole rider again. A maximum of
64 animated draws and three vertices per budgeted triangle also bound the
cost of fragmented or sparsely indexed meshes. The limits apply before
camera culling. A mesh outside the view can still be visible in a mirror.

[Sun contact shadows](ContactShadows.md) and [DDGI](DDGI.md) share this budget, the TLAS update
policy and the poses. Each effect has its own caster switch. For example, a
rider can cast a contact shadow even with SSR alone. Turning off animated
reflections masks the rider out of reflection rays and their hit-point
occlusion, while the shadow pass can keep using the same geometry.
The engine retires animated resources after the last consumer releases them.

[GPU skinning](../Assets/Shaders/ray_skin.comp) produces positions, normals
and displacement from the last rendered pose. The same joint weights, bone
palette and root transform drive the raster and ray paths. The
[ray scene](RayQuery.md) reuses indices, UVs and rigid BLAS storage. Each
in-flight slot owns its writable vertex buffers, animated BLAS and TLAS.
Changes to pose update the affected BLAS. When only the root moves, the
TLAS can move the instance without deforming its geometry. Layout changes
start a new build. The refit toggle affects the TLAS only.

Stable mirror and both GGX techniques interpolate displacement at the actual hit using the triangle's
barycentric coordinates. This includes root and joint motion and excludes
camera motion. The diagnostic changes color at 0.15, 0.6 and 1.5 estimated
RT sample widths of displacement. The existing packed guide carries the
motion class and the low six bits of each animated instance index. The
animated range is contiguous with at most 64 entries, so the indices remain
distinct even across a 64-entry boundary. Fast hits reject history locally,
while slower motion limits the number of reused frames. Stationary regions
can accumulate as usual. No extra screen-sized target is needed. Legacy
uses the deformed triangles directly and has no temporal filter.

## Hit shading and reconstruction in 7.2 and 7.3

Rigid BLAS use the original position and index streams.
The hit material extends the probe record with a vertex-normal address, texture
indices, normal scale, cutoff and dielectric factors. Barycentrics interpolate
UVs and normals. The inverse-transpose transform handles nonuniform scale.
A triangle's UV-to-world area ratio and a pixel cone select explicit mip levels.
The shader reuses raster image views, including their sRGB decode. It samples
base color, metal/roughness, emission and optional normal maps. The descriptor
table includes only textures referenced by the ray scene, with a capacity up to
1,024 views subject to device limits. If nonuniform sampled-image indexing or
runtime arrays are unavailable, or the scene exceeds the table capacity, the
whole ray pass uses the compact maps and the editor shows the fallback.
DDGI keeps its original 16 × 16 maps.

The GGX path follows [Heitz's visible-normal sampling](https://jcgt.org/published/0007/04/01/paper.pdf).
One ray samples the rough reflection lobe per eligible trace cell using a
progressive sequence. The estimator normalizes the remaining Smith visibility
weights and uses the existing split-sum receiver response. This is a real-time
approximation to specular convolution. The ray never multiplies the final
receiver Fresnel or environment term a second time.

The filter stores linear radiance premultiplied by hit coverage. A packed
RG32UI guide stores receiver depth, octahedral normal, roughness, chosen
pixel, logarithmic hit distance, a compact instance/pose key and history age.
For a smooth plane, the reflected hit behaves like a virtual point behind the
mirror. Project this point with the previous jittered camera and intersect
the previous view ray with the receiver plane to test the two depths.
Broad lobes anchor closer to the receiver because their hit can change every
frame. Reuse the existing TAA, DLSS or screen-GI motion vectors when present.
Only the residual object motion is added to camera reprojection. With all
three off, reprojection uses the camera and surface tests alone.

Each bilinear history tap is validated before blending. Sharp hits require
agreement on the key and distance. On a moving mirror, repeated fractional
pixel shifts would blur details. The filter limits feedback by the variance
of the interpolation weights, so integer shifts and fully stochastic
lobes retain their history. The current neighborhood constrains
history color and coverage. When a bright source leaves the entire
neighborhood, history is discarded. A change of scene, ray layout, material
records, resolution or filter settings also invalidates the relevant history.
The second GGX spatial pass reuses the raw image and never feeds its wider
blur back into the next frame.

The additional image payload is 40 bytes per trace cell. This includes a
raw guide and two history pairs. At 1280 × 720 it is 8.79 MiB at half
resolution or 35.16 MiB at full resolution, excluding allocation padding,
existing ray targets, driver state and shared acceleration structures. The
frame graph reports the filter and optional spatial pass separately.
With temporal accumulation disabled only one filtered pair is needed
(24 bytes per cell, 5.27 MiB at half resolution). Legacy and SSR do not
allocate these images.

## Shared lighting and Legacy data flow

1. **Scene preparation** requests the [same acceleration structures](RayQuery.md) as
   DDGI. The two features work independently or together. Material records use
   the instance custom index, including the current entity overrides. A texture
   or material change refreshes the hit data without requiring a new BLAS.
2. **Diffuse lighting** finishes before the screen trace when DDGI or SSGI is
   active. The existing HDR scratch image contains direct and environment
   lighting, AO and diffuse GI. There is no reflection correction in this
   image, so the trace cannot feed its own output back into the mirror.
3. **SSR** uses the existing depth hierarchy. Linear depth filtering can create
   a false intersection between a narrow foreground object and a distant wall.
   After refinement, the trace checks the facing and tangent plane of the
   nearest unfiltered depth and normal sample. Rejected hits leave the IBL
   intact in SSR mode and request a ray in hybrid mode. Hybrid publishes HDR
   radiance and screen edge and distance confidence separately from the material
   response. Independent ray tracing skips the screen pass. Radiance Cascades can
   still request the depth hierarchy for its own use.
4. **RT reflections trace** shares [view-space reconstruction](../Assets/Shaders/reflection_view.glsl)
   with SSR, including the current projection jitter. Trace and resolve rotate
   the receiver offset into world axes and keep it relative to the camera.
   Only the ray origin needs the camera translation. This avoids cancellation
   near depth 1 that can place a ray inside its own wall, especially at grazing
   angles far from the world origin. Each eligible pixel or half-resolution
   cell launches at most one reflected ray. In hybrid mode a fully covered SSR hit
   skips traversal. The hit shader interpolates UVs and evaluates emission, GGX
   direct lighting, environment lighting and the hit material's diffuse response.
   With DDGI it reads the current probe atlas, placement and grid parameters.
   Local bounce and sky use the same near-grid blend, coverage and sky handoff
   as visible surfaces. The query gathers no diffuse light on a fully metallic
   hit. It can trace one primary shadow ray. No extra GI ray is launched.
5. **Legacy RT reflections resolve** checks bright ray hits against the eight adjacent
   trace cells before upsampling. The second brightest neighbor sets a soft
   limit on isolated peaks, so a single ray hitting a small lamp cannot
   reinforce itself through interpolation. Misses have zero radiance. Skipped
   and out-of-bounds cells do not count. With fewer than two neighbors the
   sample passes through. Roughness and local normal variation control the
   compression at both resolutions. This also covers glossy, normal-mapped
   wet roads. Smooth flat mirrors and the diagnostic views bypass compression.
   Half-resolution reconstruction weights the sampled receiver's normal and
   distance to the center pixel's tangent plane.
   A skipped ray and a miss are distinct. A miss contributes the original IBL.
   The screen and ray weights sum to at most one. The resolve applies the
   receiver's GGX split-sum response, material AO and alpha once, subtracting
   only the replaced share of the environment. A black hit is still a hit.
6. **GI reflection correction** adds the signed result to the same scratch
   image after the trace. Only the correction gets screen AO here. The
   receiver's existing diffuse bounce and alpha are preserved. When GI is
   disabled the original single-pass HDR composition is used. The pass is also
   skipped for GI-only views and when reflections are disabled.

## Limits and verification

- Forward, unsupported hardware or unavailable ray geometry fall back to SSR.
  Disabling the master switch disables both reflection traces. Specular IBL
  remains controlled by the environment settings.
- The acceleration structure contains eligible rigid triangles and optional
  animated meshes. Each consumer selects its own subset. Portal clones are
  excluded and rays do not cross portals. Cutouts are solid in reflections
  unless shared alpha testing or the textured reflection-only option is active.
- The glossy estimator is single bounce. Very small sources and changing
  visibility can leave residual noise. The short pose key can collide, and
  camera-only reprojection cannot recover every moving receiver.
  Small isolated highlights can appear dimmer on rough or bumpy surfaces.
  Thin geometry can still alias. Try full resolution on small curved objects.
  A screen trace cannot see offscreen surfaces. If a trace
  misses with specular IBL set to zero there is no environment fallback.
- SSR sees visible AO, sky and diffuse bounce. An offscreen ray uses world-space
  [DDGI](DDGI.md) when available. Without DDGI it uses diffuse IBL in place of
  screen-space sky visibility. Screen AO, SSGI and the screen-only sparse
  emitter resolve are unavailable at offscreen hits.
- After a Release x64 Editor build, run
  `Tests/Rendering/run-ray-reflection-integration-tests.ps1`. The test loads Sponza
  Main and Color Room, captures their normal views, then adds a mirror, metal ball
  and an offscreen emissive surface in memory. It switches the emission from red
  to blue, checks half/full resolution, debug views, distance, roughness, gain,
  DDGI, SSGI and a separate process with `STEER_DISABLE_RAY_QUERY=1`.
  The Color Room test also moves the camera past an isolated, nearly edge-on
  mirror far from the origin. The center patch must keep the blue environment
  source at both trace resolutions. It also checks a subpixel offscreen lamp
  against a smooth mirror and a wider emitter at both resolutions.
  `Tests/Rendering/run-deferred-gpu-tests.ps1`
  checks that jittered SSR preserves a real strip reflection and rejects
  back-facing and interpolated hits in front of a wall.
  Additional cases set metallic to 1, roughness to 0 and specular IBL to 0.
  With the sun disabled they isolate diffuse sky on a visible and an offscreen
  card. A separate red panel tests local DDGI bounce with all sky light disabled.
- Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -Skinned` for
  the [Phase 7.4 checks and performance comparison](RayTracingRoadmap.md).
  Use `-Scene sponza` or `-Scene bikers` to limit the run. Results are in
  `Intermediate/Diagnostics/reflection-skinned/`. The full run exercises
  all three native Sponza views, in-memory animated probes, the real Bikers
  Level 1 controller and rider, an offscreen mirror, budget changes, a
  recorded pose replay and a separate process without ray queries. In
  `skinned-bikers/replay.csv`, `inclusive_ms` already includes shared AS
  work and skinning once per frame. Compare that column by mode and check
  `frame_ms` for the corresponding whole GPU frame. The script writes a
  `summary.csv` next to the replay with medians, P95 and peak buffer sizes.
  It warns if refit adds over 0.30 ms at the median or 0.50 ms at P95
  compared with the same replay with animated reflections off.
- Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -HybridStability`
  to compare GGX glossy and Stabilized GGX. The release suite uses the three
  authored Sponza views, both Bikers levels and a second outdoor run in
  Level 1. Two extra Color Room tests change only floor roughness in memory.
  The suite also checks a moving test card, resizing and SSR fallback.
  Use `-Scene level2 -FixedResolution 1080p` for a separate stress run.
  Use `-HybridOrbit` for a separate Bikers stress test. It keeps the bike
  rolling during capture and sweeps the follow camera from −20° to +24°
  relative to the rider. The test checks the actual change in view direction
  and writes the 61 replay poses and the stationary reference to `orbit.csv`.
  Both techniques replay identical camera, rigid and skeletal transforms.
  Results go to `Intermediate/Diagnostics/hybrid-reflections/`.
  Each timing lane measures four 120-frame samples per technique in ABBA
  then BAAB order (A is original GGX, B is Stabilized GGX).
  For static views, `static.csv` also counts pixels changing by at least
  64 or 128 levels in any RGB8 channel, averaged over 23 adjacent pairs.
  Compare the counts at equal resolution. This exposes rare bright pops
  that have little impact on the frame mean.
  The GPU timestamps exclude screenshot readback. Reflection time includes
  the SSR hierarchy, screen march, RT trace, filters, resolve and GI
  correction. Shared acceleration structure costs are listed separately.
  Each row in `memory.csv` samples device-local VMA allocation and reserved
  block sizes at the end of one timing block. These counters exclude
  allocations owned by the graphics driver. Optional TAA and DLAA checks
  run after both timing stages, with reflections off as a separate control.
  At 720p, PBR Studio and two outdoor Bikers routes record 32 adjacent
  frame pairs and 17 pairs separated by 16 frames in `aa.csv`. The test
  checks that each delayed pair has identical projection jitter. The
  two comparisons separate changes within the jitter cycle from longer
  term variation. Neither measures reflection noise in isolation.
  The primary comparison fixes exposure and disables TAA and upscaling.
  The fixed-camera metric averages absolute RGB8 differences over 23 frame
  pairs. The moving metric compares 15 identical poses visited from opposite
  directions. It includes history lag, sampling differences and disocclusion.
  Full shading also includes GI noise. Use the separate reflection-off
  control to assess that contribution.
- The Hybrid chart writes `roughness.csv` for the mirror threshold sweep,
  `history.csv` for equal history caps, `occlusion.csv` for a red emitter
  leaving a blue backdrop and `arrival.csv` for its arrival against blue,
  black and dim red. Compare the first frame with the settled reference
  and the error of a fresh render with no history. A fresh single-frame
  render can itself contain noise.
- Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -Quality` on
  a ray-query device for the extended comparison. Use `-Scene sponza`,
  `-Scene bikers` or `-Scene chart` to limit it. Output goes to
  `Intermediate/Diagnostics/reflection-quality/`. The test loads all three
  Sponza levels and runs the native Bikers Level 1 factory with the actual
  controller, chassis, follow camera and physics. It samples the starting
  room, then places the bike on the tower platform and in the lower arena
  and records gameplay timings. A frozen simulation frame and identical
  camera sweeps are used for the mode comparisons, including 32 and 64
  step GGX Hybrid runs. PBR Studio enables reflections in memory.
  Color Room preserves the authored midnight and daylight controls before
  applying a metallic floor override for the comparison. Main adds a
  separate mirror witness after the native runs. A synthetic chart tests
  mip detail, cutouts, noise, the first frame after a disocclusion,
  lateral mirror motion and resizing to 923 × 517 and back.
- The quality test collects 96 GPU timestamp samples per fixed view and
  mode. In addition, four fresh Bikers processes run the same spawn and
  two course placements with the original Hybrid, GGX Hybrid (64 or 32
  steps), and GGX Ray Traced settings. Live CSVs are in `bikers-legacy`,
  `bikers`, `bikers-fast`, and `bikers-rt` under the quality output directory.
  Frames 48–104 cover the platform and 128–188 cover the lower course.
  The live simulation uses real frame deltas. Use the frozen view for pixel
  comparisons and the live runs to measure the cost of dynamic geometry.
  To include acceleration structure updates, sum `total_ms` and `as_ms`
  for each row before taking the percentile.
- The original regression suite's captures and GPU timings are in
  `Intermediate/Diagnostics/ray-reflection-integration/`. The timing sum covers
  SSR and its depth hierarchy where used, ray tracing including hit shading,
  both filter scales where active, resolve and GI reflection correction.
  `as_ms` reports shared acceleration structure work separately.
  The reflection total excludes the shared diffuse GI
  update and composite, acceleration structure construction, other rendering,
  presentation and screenshot readback.

