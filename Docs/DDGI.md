# DDGI · Large scenes and diffuse sky lighting

For the shared DDGI and SSGI controls see [GI calibration (Phase 11.0)](GiLighting.md).
The per-method options below describe Legacy mode. Unified mode keeps them
saved while using a shared preset for the current frame.

Choose **Deferred**, leave the viewport in **Default** shading and set
**Ray Query diagnostics → Ray view** to **Off**. Under **Render Settings → Global Illumination**,
enable **GI** and select **DDGI** in **GI Method**. Use **Show DDGI only** to inspect the
indirect contribution. DDGI defaults to off. The editor saves lighting
settings with the scene and keeps diagnostic displays local to the viewport.
Large scenes automatically use a second, denser grid. For other scenes enable
**Camera-following near grid** for more detail near the viewer.
Disable **Adaptive probe updates** and **Rapid relight** for phase 4 behavior.
To compare with phase 3, leave the near grid off and disable **Fast response**.
For a phase 2 comparison, disable **Relocate probes**, **Classify probes**
and **Multiple diffuse bounces**. Allow the same number of sweeps for each view.

DDGI replaces the screen-space diffuse bounce while active. The engine keeps
the selected SSGI method and settings for immediate fallback. SSR, AO, specular
IBL and direct lighting retain their existing roles. Turning DDGI off restores
SSGI if it was enabled.

## Large outdoor scenes

With **Fit grid to scene** and **Adapt to large scenes** on, the renderer checks
the original scene bounds. A span over 128 world units and a probe step over
8 units on any axis trigger the following changes. Manual volumes and smaller
scenes keep their previous behavior.

* The fixed grid keeps the full horizontal footprint. To keep a single tower
  from spreading every row into empty air, the renderer sorts mesh bounds by
  bottom and top independently and trims the outer 2% at each end of the
  height range. It leaves a guard cell where the original bounds permit.
  With fewer than 50 valid bounds it retains the full height.
* During follow-camera gameplay the near grid follows the player, so orbiting
  or zooming with a stationary rider keeps the lighting field in place.
  Free, editor scene and portal cameras use the eye position. The grid step is
  `min(fixed step, 8) × Near spacing` on each axis. The default gives at most
  4 units. The panel shows the actual spacing of each grid. The two grids
  share the existing update budget and use separate atlas slots.
* As the focus crosses horizontal cells, nearby mesh bounds guide the height
  of the near grid. This keeps probes close to streets while looking down from
  above. The near grid can also shade an elevated surface beyond the fixed
  grid. A distant isolated tower above both volumes receives the ordinary
  diffuse IBL fallback when IBL is enabled. Long lighting rays still use the
  original scene extent.
* Placement limits each survey to 1.5 cells along its fastest-changing grid
  axis. This prevents a long horizontal spacing from keeping distant probes
  active high above a road. The receiver normal bias uses a step of at most
  8 units, giving a maximum offset of 1.6 units at default bias.
* The near grid reuses the placement rays to recognize walls and floors
  aligned with the grid. An axial hit needs matching projected depths along
  both tangents. The filter and the receiver reject samples across these
  planes. At a joint, two confirmed planes allow a small tolerance for
  mixed depths. Slopes and unconfirmed surfaces retain moment visibility.
  Disabling both relocation and classification skips this survey.
* Each probe keeps its ray directions across sweeps, including when the near
  grid scrolls past it. Other grids rotate the directions between sweeps.
  Geometry, visibility and lighting are still traced on scheduled updates.
* **Sampled static emitters** counts compact regions of emissive geometry
  that receive explicit visibility samples. This can exceed the number of
  draw calls because a single mesh can contain many separated lamp heads.

Disable **Adapt to large scenes** to restore the original automatic fit and
manual near-grid toggle. Use **Clear DDGI history** after major geometry edits.

Bikers [Level 1](../Projects/Bikers/Scenes/Main.snapshot.json) starts with SSGI
and stores **DDGI strength** 2 for use when enabled.
[BackToLeeds](../Projects/Bikers/Scenes/BackToLeeds.scene.json) requests DDGI
at strength 4.8 and retains SSGI as a fallback. Both levels store **Sky Lighting
Mode** DDGI and **Sky Contribution** 0.65. With DDGI active, shaded streets
can receive indirect sky light even when the directional light is off.
Keep IBL on and allow several sweeps to settle. In **Show DDGI only** the
sky background is black. For a matched lit reference keep DDGI enabled
and set both **DDGI strength** and
**Sky Contribution** to zero. This preserves the legacy diffuse IBL baseline.

### Independent direct lighting (Phase 12.0 and 12.1)

Open **Render Settings → GI & Sky → Direct emitter lighting** in the default
deferred view on a device with Ray Query. **Independent emitters** works
even when **Enable GI** is unchecked. It defaults to off to preserve existing
scenes. The old DDGI policy is retained and takes effect again when independent
lighting is switched off. The two paths share the sampling method and tuning.

* The independent path starts with **Stable highlights (12.5)**. Its menu
  also offers **Legacy**, **ReSTIR DI (v1)**, **ReSTIR DI 2** and the three
  earlier unified methods. Integrated DDGI retains its original three choices.
* **Emitter intensity** scales the visible contribution from 0 to 4 (default
  1). Zero keeps indexed first hits excluded, skips the receiver dispatch
  and releases the active history. To return ownership to GI, turn off
  **Independent emitters**.
* **Emitter lighting only** isolates the direct contribution for inspection.
  It is transient. A black result is normal when no eligible source reaches
  the current view. The count describes the entire loaded scene.
* A scene stores nondefault `independentEmitters` and `emitterIntensity`
  alongside the existing render settings. Neither the runtime light index
  nor reservoir history is written to disk.

The independent path shares the view's acceleration structure, binds a single
runtime emitter table and evaluates one receiver grid per frame. It uses a
4-pixel step at 720p, independent of probe quality. No probe volume is needed
when GI is off. The direct resolve adds linear diffuse light before tone
mapping. Volumetric, specular and dynamic analytic lights keep their existing
paths. The first frame can include index construction and acceleration
structure work when other features have not already requested it.

| GI selection | How light from an indexed source is counted |
| --- | --- |
| Off | The independent pass connects the visible surface to the light. |
| DDGI | The integrated receiver pass is skipped. Probe hits exclude indexed emission and the secondary estimator supplies reflected light when feedback is enabled. |
| RTGI Classic or Guided | The first hit omits tagged emission but retains reflected light. Guided tracing skips its extra source proposal for the shared index. |
| RTGI with probe cache | The cache retains actual hit emission one segment deeper. Its probe update and the primary receiver use distinct paths. |
| SSGI slices, rays or cascades | The camera keeps visible glow. The screen trace source excludes indexed emission and receives the reflected direct contribution using the same receiver samples. |

Unindexed sources retain ordinary hit emission. The geometry shader identifies
indexed instances separately from other copies of the same material. Screen
space still loses bounce sources outside the viewport. Light groups use the
disk approximation described below. ReSTIR falls back to the explicit Legacy
estimator if its optional history exceeds the 64 MiB receiver budget. The
original settings stay available when ray queries are unavailable.

### Unified ReSTIR DI (Phase 12.2)

In the default Deferred view with Ray Query, enable **Independent emitters**
and select **Unified ReSTIR DI** under **Emitter sampling method**. This
fourth choice works with GI off, SSGI, DDGI and RTGI. Existing scenes keep
their saved ownership and sampling method. Turning off independent lighting
restores the DDGI policy. Its three original sampler choices remain available.

* The shared DI 2 reservoir samples the **front diffuse** response of visible
  point lights, spotlights and indexed static emitter disks. Local lights
  come from the same 16-slot scene packet as Deferred, including the slots
  reserved for directional lights. Directions, cone cosines, squared range
  falloff, color and intensity follow the scene lights. The resolve uses the
  full-resolution diffuse response with Fresnel at normal incidence. View-
  dependent Disney diffuse and the sampled response can differ at grazing angles.
* The main camera relinquishes a local diffuse term only after the sampler
  is ready. The G-buffer layer shader and the SSGI radiance source respect
  the same mask. DDGI and RTGI can still light subsequent hits. The original
  GGX specular, layered backlighting, sun, transparent surfaces, portal
  cameras and volumetrics keep their existing lighting. In the unified
  path SSR sees the resolved lighting even with GI off.
* Local visibility uses the current TLAS when the light casts shadows.
  A point light can therefore be blocked where the old raster path lit
  through a wall. Before 12.6 a local light's specular highlight uses
  raster visibility. Stable highlights offers optional shared RT visibility. The receiver grid can miss thin detail. Reconstruction
  predicts reciprocal depth along sloped surfaces to reduce gaps on roads.
* **Local light share** targets 10% to 90% of fresh candidates for point
  lights and spots, default 50%. Only overlapping local lights participate.
  Each nonempty family receives at least one draw where possible, and the
  other family reclaims spare capacity. A single draw uses a random family
  choice. Weights use the actual selection probability in each case.
  The same candidate, neighbor, visibility and memory limits apply as in
  DI 2. No per-light reservoir or additional probe volume is allocated.
* **Emitter intensity** scales just the static proposal before resampling.
  Zero still evaluates active local lights. **Unified lighting only** shows
  the diffuse resolve. Counts cover the loaded scene, so a light can be
  active without reaching the current view. With no eligible local lights
  DI 2 samples only the static table. With no eligible sources the dispatch
  is skipped. Without Ray Query or on reservoir allocation failure Deferred
  retains local lighting.
* Changes to the active slots, distribution or static gain restart the
  mixed history. Moving a light rejects history in its old and new range.
  The scene stores nondefault `unifiedDi` and `localLightShare`. The
  diagnostic isolation switch is transient. The headless comparison is
  described in [Rendering tests](../Tests/Rendering/README.md).

### Adaptive unified DI (Phase 12.3)

Under **GI & Sky → Direct emitter lighting** enable **Independent emitters**.
Choose **Adaptive unified DI (12.3)** in **Emitter sampling method**.
Choose **Unified ReSTIR DI** for the 12.2 comparison. The new mode is opt-in and shares the same
direct-light ownership, material response, receiver grid, fallback paths and
seven-plane storage. It also operates on a static-only table. With no light
sources the pass stays idle.

* **DI importance** (0–1, default 0.85) mixes a uniform local distribution
  with incident luminance after range, cone and surface-cosine attenuation.
  When the local quota is smaller than the eligible set, stratified draws
  walk the cumulative distribution once. Each proposal accounts for both
  the family probability and the conditional probability of the light.
  With enough draws, visit each eligible local once, brightest first.
  Static disks keep their stratified draws from the spatial index.
* **Visibility budget** (1–4, default 2) bounds the number of fresh visibility
  tests per receiver. One additional ray can check a reused winner. When
  both families have draws and at least two fresh tests are used, each
  gets its own test. With one test their proposals compete for a common
  winner. A single candidate still has support for both.
  If enumeration was exhaustive and each group had at most one positive
  contribution, output the current sum directly. No spatial resampling or
  temporal lag is needed in that case.
* **DI stability** (0–1, default 0.8) controls the additional weight given to
  independent current observations during energy correction. It also
  stabilizes the four-neighbor footprint and the short stationary filter.
  Motion recovery discounts old color on partially covered moving surfaces.
  Changes to a spotlight reject history in the old and new cones. Changing
  mode or tuning invalidates the DI history.
* **Adaptive candidates** reduces proposal work on well-covered surfaces
  and refreshes the full count every eight frames per tile. Stable receivers
  whose light set exceeds the candidate cap can halve the fresh visibility
  budget on alternating tiles, or every frame when there are no local draws.
  Small sets keep their full split to avoid oscillating between exact and
  stochastic results.
  With history and strong correction (energy correction times stability
  at least 0.7), each 8×8 tile resolves a reused winner once every four
  frames. On the other frames it uses the independent, spatially filtered
  estimate. Current visibility and temporal reservoirs still update each
  frame. Disable **Adaptive candidates** to compare fixed budgets.
* The shader specialization reuses the independent pass's spare uniform
  slots. No extra light table, history image or dispatch is required. The
  ray bound limits visibility work per receiver, not total GPU time.
  Dense buckets, alpha-tested geometry and driver scheduling still affect
  timing. Very low budgets can show noise near small occluded lights.

Use the [rendering tests](../Tests/Rendering/README.md) with
`-AdaptiveDi -Scene all` for the same-preset comparison and Leeds night pan.

### Enhanced emitters (Phase 12.4)

In Deferred Default view with Ray Query, open **GI & Sky → Direct emitter
lighting**, enable **Independent emitters** and select **Enhanced emitters
(12.4)**. Select **Adaptive unified DI (12.3)** to compare. The new method
is opt-in. All five controls affect indexed static emitters. Point and spot
diffuse still use the unified sampler, and their specular lighting stays in
Deferred. The method works with GI disabled.

| Control | Default | What it changes |
| --- | ---: | --- |
| Emitter range | 1.35 | Multiplies the area and radiance dependent attenuation radius by 0.5–2. The former 16 m limit becomes at most 32 m. |
| Emitter direction | 0.65 | Blends the isotropic profile toward a front-facing cosine lobe. Set to zero for meshes with unreliable face orientation. |
| Emitter specular | 0.70 | Scales static GGX highlights from 0–2. Zero disables the highlight path independently of diffuse light. |
| Emitter roughness | 0.18 | Sets the minimum perceptual roughness for those highlights, from 0.06–0.60. Higher values broaden the lobe. |
| Area calibration | 0.50 | Interpolates the effective disk area from twice the geometry at zero to the actual geometry at one. The default uses 1.5 times the area. |

The CPU sums world-space triangle area vectors per group. Mirrored transforms
preserve the authored front. Opposing faces lower the directional confidence,
so a closed lamp can illuminate all sides. The cosine lobe has unit spherical
mean. Flux and projected area share the same calibration. This corrects a
geometric approximation and does not convert authored RGB values to lumens.
The grid indexes conservative radius tiers of 1, 1.5 and 2. Moving across a
tier can rebuild the index. A fine adjustment within one tier only updates
the shader parameters and lighting history. Borrowed DDGI secondary lighting
uses the same disk profile when multi-bounce is active.

A visible static winner supplies diffuse and GGX from the same current
shadow test. No additional visibility ray is required. The finite angular
size of the disk broadens the GGX distribution. The shader uses correlated
Smith visibility and filters separate normal and grazing Fresnel coefficients
before applying the full-resolution metallic and dielectric material response.
The history checks receiver geometry, view direction and roughness. A turn or
a glossy material change shortens the filter. The SSGI bounce source excludes
the camera-dependent term. For clearcoat and other layered
receivers the pass decodes the same effective roughness and packed reflection
response as SSR. This approximates the combined lobes without a second
Fresnel factor. Scattering profiles keep their existing specular path.

Two alternating 16-byte planes at the DI grid resolution add 1.76 MiB at
1280×720. The seven reservoir planes are unchanged. If nine history planes
would exceed 64 MiB or the receiver buffer would exceed the device limit,
the renderer omits the additional highlights. Static highlights are sampled
from the same approximate disk groups as diffuse. Small highlights can
still show variance, and the approximation does not model detailed fixture
optics. Screen and ray reflections retain their own hit logic.

See the [rendering tests](../Tests/Rendering/README.md) for the five-scene
comparison and the separate wet-road control with emitter specular at zero.

### Stable highlights (Phase 12.5)

In **GI & Sky → Direct emitter lighting**, enable **Independent emitters**.
**Stable highlights (12.5)** is the default for a new selection. The master
switch still starts off. The renderer resolves ReSTIR DI 2 for unified
sampling without changing the integrated DDGI default. Turning the switch
off and back on restores the selected method, including after saving.
Existing scenes with an active sampler retain their method. In particular
an older active 12.4 scene omitting `stableEmitterDi` still selects
**Enhanced emitters (12.4)**. The bundled BackToLeeds scene explicitly
selects 12.5. All 12.4 light and material controls remain available. The three additional settings affect static emitter sampling
and the filter on its direct specular contribution.

| Setting | Default | Effect |
| --- | ---: | --- |
| Specular importance | 0.80 | Increases the probability of selecting a disk near the GGX highlight. Zero restores the diffuse selection target and keeps the new filter. |
| Specular history | 32 | Sets the maximum smoothing window in frames, from 1 to 64. One disables temporal blending. Disabling ReSTIR history also disables specular history. |
| Highlight response | 0.80 | Higher values reject old highlights more quickly on motion and sustained darkening. Lower values favor smoothing. |

The fresh reservoir retains the diffuse luminance floor. Each positive
disk proposal can gain a bounded extra weight using the same projected
disk, roughness and Smith visibility as the final GGX evaluation. The
fresh estimator divides by the selected mixed target. Before merging
into the diffuse reservoir it converts both the selected target and
the weight sum back to diffuse density. This keeps the view-dependent
factor out of the bounce estimator. Point and spot specular remain in
Deferred. The independent highlight is excluded from the SSGI source.

The first dispatch gathers compatible history over the diffuse
reprojection footprint, with additional tests for view direction,
normal rotation and roughness. The second dispatch filters current
coefficients over the existing spatial taps. It gives stationary
surfaces longer history and shortens the window for motion or lost
support. An isolated zero sample does not immediately erase a highlight.
Exhaustive, single-winner visibility groups use the current result
directly. A sampler or tuning change invalidates history.

The receiver allocation is identical to 12.4. During generation the
output plane holds the reprojected history and the scratch plane holds
fresh coefficients. After the compute barrier the spatial pass reads
immutable scratch samples and writes the final history plane and diffuse
output. No additional visibility rays, render passes or images are
required. The cost is extra GGX evaluation and memory traffic. Blended
highlights are still an approximation on layered receivers and thin or
newly revealed highlights have little history.

Run the [five-scene comparison](../Tests/Rendering/README.md) with
`-StableDi -Scene all` for camera sweeps and separate wet-road metrics.

### Adaptive penumbra (Phase 12.9)

**Adaptive penumbra (12.9)** is the default local shadow mode under **Stable
highlights (12.5) → Local RT visibility (12.6)**. It preserves the light
selection, receiver distance fade, disk radius and intensity from 12.8.
It affects the shadow-casting point lights and spotlights selected by that
pass. Static emissive meshes and sunlight keep their existing samplers.

The budget depends on how large a lamp appears from the receiving surface.
The renderer compares the effective radius with the distance to the lamp
times the tangent of **Angle cutoff (deg)**. The default 0.6° and a radius
of 0.08 m allow a reduced initial test beyond about 7.64 m from the lamp,
before any camera-range fade. This distance is independent of the light's
attenuation range. Setting the angle to zero keeps all four initial taps.

* Smaller apparent lights start with an opposing pair of disk taps.
  Only two **clear** samples can end the test early. A blocked sample
  requires the orthogonal taps. Wider lights start with all four.
* Compatible quads vote on the budget together. If any voting lane in
  the subgroup detects a blocker, the remaining lanes complete the same
  four-tap pattern as 12.8. This protects thin penumbrae near other
  occluders. Neighbours can request more work but cannot donate visibility
  across quads. A quad straddling the cutoff keeps all four initial taps.
  Receivers without valid donors test their own disk.
* **Refine penumbra** adds four complementary taps for partial coverage
  after the initial four. Disabling it caps the pattern at four taps.
  Leave it enabled with a zero cutoff for the 12.8 reference. A zero light
  radius still gives the adaptive hard shadow from 12.7.

Both the Deferred pass and the ReSTIR DI fallback for diffuse-only receivers
read the same policy. The upper 16 bits of the scene uniform's light mask
and the per-light work entry carry the quantized tangent and refinement flag.
The CPU selection mask and the push constants retain their original slots.
Effective policy changes reset temporal history. The technique adds no render
target or random frame seed. A narrow occluder can be missed if both
initial taps pass beside it. Lower the cutoff for difficult silhouettes or return to 12.8.
The cutoff controls sample count, with no fixed GPU time guarantee.

Use the [paired replay](../Tests/Rendering/README.md) with
`-PenumbraBudget -Scene all` to compare the two modes.

### Adaptive visibility and soft local shadows (Phases 12.7 and 12.8)

Under **Stable highlights (12.5)**, **Local RT visibility (12.6)** starts
enabled with adaptive penumbra. **Independent emitters** remains opt-in.
Use **Local shadow mode** for a live comparison. Distance and light count
limits apply to all modes. Older sparse files with only a true visibility
flag retain per-pixel hard shadows. A mode stored without the flag retains
its disabled state. New overrides store both fields. A scene with neither
field inherits the current default, including BackToLeeds.

| Mode | Visibility calculation |
| --- | --- |
| Per-pixel hard shadows (12.6) | One centre ray per eligible specular receiver and light. |
| Adaptive hard shadows (12.7) | Reuse one centre ray on compatible neighbouring pixels within a single fragment quad. |
| Soft shadows (12.8) | Integrate coverage of a finite light disk. Its projection naturally widens as a shadow separates from the blocker. |

**Visibility reuse** defaults to 0.85. Reducing it tightens the normal
and position tests. Zero disables cross-pixel reuse. Receiver compatibility
includes the light slot, screen adjacency, world separation and distance
from the donor plane. A missing donor falls back to a local ray. There is
no previous-frame shadow cache. Devices without the required fragment
subgroup operations keep per-pixel evaluation.

**Local light radius (m)** defaults to 0.08. It controls the visibility
disk for selected shadow-casting point lights and spotlights. Radius zero
uses the 12.7 path. The spot disk follows the cone axis and a point light
faces the receiver. The primary four taps are deterministic. A compatible
quad shares the taps across its four pixels. Incomplete quads and surface
boundaries evaluate their own disk. Mixed visibility triggers four extra
taps near the penumbra. Light falloff, cone and material response still use
the original light centre. This is a bounded shadow approximation. Small
occluders can fall between the samples and a large disk can show steps.

For soft shadows, two negative FP16 mask channels store four 5-bit coverage
codes. They distinguish an untested lamp from full shadow. Each ReSTIR stage
uses the current receiver's coverage, with the same four to eight disk taps on selected
diffuse-only receivers in range. No additional render targets are required
beyond 12.6. The occlusion view mixes red and green for partial coverage or
overlapping lamps. Mode or effective parameter changes invalidate history.
Use the [three-mode replay](../Tests/Rendering/README.md) for measurements.

### Shared local visibility (Phase 12.6)

In the default Deferred view select **Independent emitters → Stable highlights
(12.5)**. Turn off **Local RT visibility (12.6)** to restore the previous
split between local GGX shadows and ReSTIR diffuse shadows.
No other GI method is required. The switch does not change
the saved static emitter model, intensity or proposal distribution.

| Control | Initial value | Effect |
| --- | ---: | --- |
| Local RT distance | 32 | Camera-to-surface distance in world units, from 1 to 150. The last 15% blends back to the raster specular shadow. Light range and cone still apply. |
| Local RT budget | 2 | Select 1–4 shadow-casting lights with nonzero specular gain. Spotlights have priority, then points, in stable scene slot order. |
| Local occlusion only | Off | Temporary display. Red indicates a blocker, green a clear path, mixtures show overlapping lights, black indicates no test. |

The extra Deferred variants use the same TLAS and cutout table as the
sun contact pass. Local shadows can run with the sun off. Outside a lamp's
range or cone, or behind the receiver, no visibility ray is needed. Each
participating light traces a bounded segment to the lamp. The result replaces
the spotlight shadow factor once and preserves the pixel's GGX, Fresnel,
energy compensation and light multiplier. The ordinary Deferred light loop
still omits the front diffuse term for lights owned by unified DI.

The G and B channels of the existing scene mask store the tested and blocked
light bits for this frame. Bloom coverage and portal markers stay in R and A.
Each ReSTIR receiver reads the corresponding raster tap for fresh proposals
and spatial reuse. A separate slot map translates the dense DI light index
to the shared bit. Untested lights retain the original DI visibility query.
Only visibility is shared. The temporal diffuse estimator still uses its
own sampling lattice, filtering and history, so its boundaries can differ
from full-resolution specular. No additional history is allocated.

Coated and other layered materials evaluate their exact lobes while tangent
frames and material textures are available. For each selected lamp, the
G-buffer passes the unshadowed share to Deferred in one RGB9E5 word. The
remaining share stays in the existing material output. This also preserves
the separate diffuse source for SSGI. Negligible highlights fade back to
the previous shadow. The debug view shows only rays actually traced.

The optional fifth attachment uses 16 bytes per internal pixel, about
14.1 MiB at 720p or 31.6 MiB at 1080p. No eligible light means no extra
attachment. Submitted frames retain their references until retirement.
The 128 MiB limit, missing format support or unavailable shaders all
restore the original local specular path. A resize retries allocation.
Without Ray Query the main Deferred light loop retains both lobes.
Transparent objects, portal cameras, fog and secondary hits keep their
original lighting.

Compare using
`Tests/Rendering/run-ray-reflection-integration-tests.ps1 -LocalVisibility -Scene all`.
Include **Deferred geometry**, **Deferred lighting** and **Direct lighting**
when comparing GPU cost. Skin and TLAS work also contributes to frame time.

### Integrated DDGI static emitter sampling

In **GI & Sky → Global Illumination**, select **DDGI**. Under **DDGI Settings**,
**Explicit static emitter sampling** controls which sources get a separate
visibility query. This control is available in every scene under both GI
calibration modes. The scene stores the selection. The renderer builds the
emitter index at runtime without a bake or disk cache.

| Setting | Behavior |
| --- | --- |
| **Auto** (default) | Preserves existing scenes. Legacy uses explicit sampling on adapted large grids. Both ReSTIR DI versions request it on any grid. |
| **On** | Enables explicit sampling of eligible sources even on small or manually placed grids with Legacy. |
| **Off** | Uses ordinary probe hits for emission. Keeps the selected method and tuning for later. |

**Emitter sampling method** selects **Legacy** (default), **ReSTIR DI (v1)**
or **ReSTIR DI 2**. Changing the active sampling path invalidates the affected
lighting histories. **Probe Status** distinguishes disabled sampling from an
empty emitter index. Without eligible emitters, the renderer skips the emitter
pass and reservoir allocation. The integrated policy applies to standalone DDGI only.
The RTGI world cache, dynamic light components and specular reflections
have separate sampling paths.

### Streetlights and small emitters

At a spacing of several meters a small signal lens can fall between every
probe ray. A single lucky hit can instead light most of a cell. With explicit sampling
enabled, the renderer samples compact static sources at the
visible surface and at secondary hits. This keeps the light attached to its
source when the near grid scrolls. **DDGI strength** scales the local result.
**Multi-bounce** and **Feedback** control its subsequent reflections.

The renderer groups nearby triangle centers within each static instance and
uses world-space area and material emission to approximate each group with
a disk. It uses a centroid visibility ray and a short transition at the
source to account for closed bulbs and housings. This approximation can
soften shadows near the fixture. The influence fades with distance and ends
within 16 world units. A world-space hash grid lists the overlapping sources
in each 8-unit cell. Material or layout changes and moving a static emitter
rebuild this index. Moving ordinary props only changes the visibility query
scene. Explicitly sampled emission is removed from that instance's probe-hit
term to avoid counting the same source twice.

Moving objects, emission textures, meshes with triangle edges over 2 units,
and meshes that require more than 512 groups per instance keep ordinary
probe-hit sampling. Very small features in these materials can still be
missed. Check **Sampled static emitters** to see the number of indexed groups.

### ReSTIR DI for static emitters

Select **Auto** or **On** and choose a ReSTIR version under **Emitter sampling
method**. Files saved with ReSTIR enabled before DI 2 continue to use v1.
**Probe Status** shows whether ReSTIR is active or has fallen back to Legacy.

| Control | Initial value | Range | Effect |
| --- | ---: | ---: | --- |
| ReSTIR candidates | 32 | 1–32 | Maximum proposals from the local hash bucket per receiver. Smaller buckets are fully enumerated. |
| ReSTIR history | 24 | 0–32 | Cap on reused candidate mass in frames and on color accumulation. Zero disables temporal reuse. |
| ReSTIR neighbors | 4 | 0–4 | Spatial proposals per receiver. Zero disables spatial reuse. |
| ReSTIR radius | 2 | 1–8 | Search radius in receiver lattice steps. Larger values increase the risk of light crossing edges. |

The two compute dispatches in v1 follow the [ReSTIR reservoir resampling approach](https://research.nvidia.com/publication/2020-07_spatiotemporal-reservoir-resampling-real-time-ray-tracing-dynamic-direct).
The first makes stratified proposals weighted by estimated luminance,
rejects a fully blocked winner, and combines it with a reprojected sample.
World position, plane distance and normal gate reuse. Color can interpolate
across up to four compatible receivers. A light ID comes from one receiver.
The second combines nearby reservoirs, rechecks visibility at the current
surface and accumulates filtered irradiance. There are at most two visibility
queries per valid receiver. Secondary probe hits keep the original light loop.

This is a biased real-time estimate. Occlusion, finite history and the radiance
clamp can change brightness around small lights. Motion can expose shimmer,
and new blockers can take several frames to settle. Try shorter history for
trails, a smaller radius for thin walls, and more candidates for noisy streets.
For sparse lights, compare with **Legacy**, which can be faster and steadier.

Camera cuts, resizing, changes to the light index or reuse settings, and a
probe reset discard history. The two histories cost 96 bytes per receiver
(5.27 MiB at 320 × 180). The 64 MiB limit applies to that allocation. Retiring
allocations survive until their in-flight frames finish. Failure to allocate
or load the optional pipeline uses the legacy sampler. Without ray queries
the existing GI fallback policy applies.

#### ReSTIR DI 2

The new path keeps the same receiver grid, lamp table and radiance limit.
It stores an extra current-frame measurement before history or neighbor
reuse. Each stratum contributes its visible estimate in proportion to its
sample count. Only compatible neighbors contribute to the local reference.
The final estimate blends this reference with the resampled lamp before
applying the HDR clamp. The estimator remains biased, especially at
occlusion boundaries. The correction control is independent of GI gain.

| Additional control | Initial value | Range | Effect |
| --- | ---: | ---: | --- |
| Adaptive candidates | On | Off / On | Reduce proposal work as compatible history accumulates. Off uses the maximum available up to the candidate cap. |
| Min candidates | 8 | 1–32 | Lower bound before limiting by bucket size and the shared candidate cap. |
| Energy correction | 1 | 0–1 | Weight of the current reference and correction for missing support at the old receiver. |
| Motion recovery | 1 | 0–1 | Adjust color history and proposal reuse when the footprint moves or coverage drops. |

Reprojection tests previous coverage and pixel displacement separately.
It tolerates subpixel jitter and detects a pan by an entire grid step.
Low confidence can split the same proposal budget into up to four groups.
The upper bound is two visibility queries per stable receiver or five per
recovering receiver. When the final choice already passed visibility at
the same point this frame, that test can be reused.

V2 keeps a short filtered signal in the history for stationary receivers.
The light address used for lookup remains full width. A compact visibility
tag helps detect a changed blocker. After motion, eight settled updates
are needed before reducing the candidate budget. Each group revisits the
full budget every eight frames. A low budget reduces proposals but does
not guarantee a shorter GPU time on every view. Disabling history also
disables the stable budget reduction. The transient reference adds one
16-byte plane, bringing V2
to 112 bytes per receiver (6.15 MiB at 320 × 180). Switching versions or
changing active sampling controls starts fresh histories. No V2 resources
are needed by Legacy or v1.

#### DI 2 validation on five levels

The Release test on an RTX 2060 SUPER used one preset at 1280 × 720 in
all five levels. Both gains were 1 with Unified Balanced, multi-bounce,
256 probes × 64 rays, no eye adaptation and each level's own exposure.
The preset was 32 proposals, 24 frames, 4 neighbors, radius 2, minimum 8
and both correction controls at 1. The fixed V2 arm disabled adaptation.
Bikers ran 140 gameplay frames before fixing the camera. Each mode had
two 40-frame timing windows in reversed order, following 72 warm-up frames
per window. These are median GPU times for **DDGI emitters** alone in ms.

| Camera | Legacy | v1 | DI 2 fixed | DI 2 adaptive |
| --- | ---: | ---: | ---: | ---: |
| Sponza Main | skipped | skipped | skipped | skipped |
| Sponza PBR Studio | skipped | 0.071 | 0.078 | 0.074 |
| Sponza Color Room | skipped | skipped | skipped | skipped |
| Bikers Level 1 | 0.014 | 0.027 | 0.030 | 0.030 |
| Leeds ride | 0.812 | 0.547 | 0.441 | 0.432 |
| Leeds midnight | 1.640 | 0.377 | 0.316 | 0.315 |
| Leeds midnight pan | 1.552 | 0.368 | 0.487 | 0.477 |

PBR Studio indexed 68 emitter groups in the three ReSTIR modes. Level 1
had five groups and Leeds had 39,744. Main and Color Room had none.
During a separate 48-frame pan without readback, adaptive DI 2 cost
0.109 ms more than v1 at the median and reached 0.539 ms at P95.
At rest, total DDGI dropped from 2.207 to 2.141 ms and full-frame GPU
time from 8.796 to 8.731 ms. The fixed and adaptive budgets were close
in cost, so prefer fixed sampling for the cleanest stationary night view.

| Leeds midnight image metric | v1 | DI 2 fixed | DI 2 adaptive |
| --- | ---: | ---: | ---: |
| GI signed mean luma difference from Legacy | −0.162 | −0.071 | −0.075 |
| GI mean absolute luma difference from Legacy | 0.182 | 0.166 | 0.181 |
| GI mean absolute RGB change across 11 frame pairs | 0.00802 | 0.00325 | 0.00438 |
| GI peak 16 × 16 tile change on return pan | 24.54 | 18.06 | 18.02 |
| GI mean absolute luma error 16 frames after stopping | 0.270 | 0.232 | 0.236 |

These comparisons use 8-bit display values and Rec.709 luma coefficients.
They measure differences from Legacy after tone mapping. They do not
establish physically unbiased irradiance. The right storefront facade
(x 1120–1279, y 216–343) had less signed darkening in the lit image,
from −0.94 to −0.29, but its local mean absolute error rose from 0.95
to 1.02 with adaptive sampling. Fixed DI 2 reached 0.92. Some screen-edge
variation remains. Across 12 matched return poses, the number of tiles
with differences over 10 fell from 98 to 46 with both DI 2 presets.

#### First version five-level comparison

The first Release comparison used an RTX 2060 SUPER at 1280 × 720.
All scenes used Unified Balanced, 256 probes × 64 rays, both gains at 1,
multi-bounce on, eye adaptation off, and the four initial values above.
Each level retained its own exposure. Bikers ran the playable bike and
follow camera for 140 frames before the fixed-pose comparisons. The night
view changed the time to midnight and the camera in memory. Timings are GPU
medians in milliseconds over 80 frames per mode after warm-up.

| Scene | Indexed groups, Legacy → DI | Emitter pass, Legacy → DI | All DDGI, Legacy → DI |
| --- | ---: | ---: | ---: |
| Sponza Main | 0 → 0 | skipped | 0.671 → 0.671 |
| Sponza PBR Studio | 0 → 68 | 0 → 0.070 | 0.565 → 0.757 |
| Sponza Color Room | 0 → 0 | skipped | 0.556 → 0.557 |
| Bikers Level 1 | 5 → 5 | 0.014 → 0.027 | 0.604 → 0.634 |
| Leeds ride | 39,744 → 39,744 | 0.971 → 0.610 | 3.105 → 2.598 |
| Leeds midnight | 39,744 → 39,744 | 1.709 → 0.375 | 3.795 → 2.239 |

Leeds midnight full-frame median dropped from 11.375 to 9.775 ms and P95
from 12.814 to 10.889 ms. PBR Studio includes the extra work of indexing
lights that Legacy leaves to probe hits. The two skipped cases check for
regressions without eligible lights. These results depend on camera and GPU.

At midnight the mean absolute difference between the first two matched
lit images was 0.163 luma units on a 0–255 scale. The brightest local
difference in 16 × 16 tile means was 6.83 near the shop. In 12 still
GI-only captures the largest adjacent tile change was 0.31 for ReSTIR DI
and 0.04 for Legacy. The 12 matching poses during a return pan showed
more residual variation with ReSTIR DI (mean absolute luma difference 0.449
versus <0.001). The largest tile difference reached 24.54 at the screen
edge as the lit facade entered view. Inspect moving edges and occlusion
changes before enabling this mode for a level.

See the [rendering tests](../Tests/Rendering/README.md) for the command,
capture locations and timing protocol.

## Choosing the diffuse sky source

Open **Render Settings → Global Illumination → DDGI Settings → Advanced DDGI Settings → Sky Lighting Mode**.
Scenes with no saved sky settings use **Legacy IBL**. Choose **DDGI** to let
the probe rays see the sky through windows and other openings. Keep **Image-based
Lighting (IBL)** enabled. The two modes share total intensity, diffuse strength,
environment rotation, tint and saturation. The visible background, specular
environment and SSR keep their own paths. The scene stores the mode and three
sliders. Sky debug views are local to the current session.

Probe sky uses the same view-independent diffuse material response as the
local bounce on standard PBR surfaces. The remaining legacy IBL fraction
keeps its original Fresnel weighting. A nonzero receiver view bias still
deliberately moves the sample toward the eye. Use zero to compare two views
of the same surface point. Reflections can still change at grazing angles.

| Control | Default | Effect |
| --- | --- | --- |
| Sky Lighting Mode | Legacy IBL | Selects global diffuse IBL or the probe-based sky in the main Deferred view. |
| Sky Contribution | 1 | Blends from legacy at 0 to full probe coverage at 1. Zero also releases the sky buffers. |
| Sky Intensity | 1 | Multiplies total environment intensity × diffuse strength for the probe sky. Range 0 to 8. |
| Sky Radiance Clamp | 10 | Limits the peak RGB channel per sky sample before integration. Range 0.1 to 100. |
| Show Sky GI Only | Off | Isolates the probe sky including bounced sky. Excludes the unoccluded IBL fallback. |
| Sky Occlusion Debug | Off | Displays cosine-weighted sky visibility in covered cells. White is open. Black is blocked or outside the grid. Scene exposure and ACES are bypassed. |

Set **Sky Contribution** above zero for the sky debug views. For a mixed
interior and exterior scene, compare 1 and 0.8 at the same exposure. At 0.8,
20% of the original diffuse environment remains even in a closed room. Raising
**Sky Intensity** instead increases only the sky energy reaching the probes.
**DDGI strength** still scales the ordinary bounce cache, including any legacy
environment reflected at hits. It never multiplies the dedicated sky cache.
This keeps high local bounce gains from amplifying all of the sky.

Sky mode reuses the scheduled probe rays, so the primary ray count is unchanged.
It adds two RGBA16F planes of 64 texels per probe and 8 bytes per scheduled
ray. The default single grid adds 1.625 MiB. The second grid adds another
1.5 MiB with the same ray budget. Both layers contribute to convergence.
Adjusting sky intensity or a debug view leaves the cached lighting intact.
Changing the environment rotation, radiance clamp or geometry wakes the grid.

## Controls and cost

| Control | Default | Effect |
| --- | --- | --- |
| Probes (XYZ) | 16 × 8 × 12 | Dimensions per grid. Each probe stores 64 directional texels, 1.5 KiB total. |
| Rays per probe | 64 | Uniform sphere samples per update. Secondary shadow rays depend on visible lights. |
| Update Budget | 256 | Upper bound on scheduled probes across both layers, shared by local work and the ordinary sweep. |
| Probe scheduling | Round robin | Local priority refreshes cells near changed rigid geometry and participating characters earlier. Both paths keep the current lighting when switching. |
| Skinned indirect occlusion | Off | Include eligible animated casters when testing light visibility at a probe hit and sampling compact emitters. |
| Character bounce and sky | Off | Also intersect animated surfaces with primary lighting rays. Character sky occlusion needs DDGI sky mode. |
| Pose radius | 1.25 | Expand the previous and current pose bounds by 0.5–4 cells. Local priority shares its existing budget with rigid objects. |
| Pose response | 0.65 | Additional radiance history rejection from 0 to 1 for a changed pose. Requires Fast response. |
| Local budget share | 0.25 | Fraction of each layer's budget reserved for local work, from 0.05 to 0.75. Unused slots return to the ordinary sweep. |
| Local radius | 1.50 | Extra lighting coverage around each old and new bound, from 1 to 4 probe spacings on each axis. |
| Show local updates | Off | Magenta marks priority visits and green marks affected probes reached by the ordinary sweep. A white rim identifies the near layer. |
| Fit grid to scene | On | Fits rigid geometry and tries the dominant mesh's yaw if that reduces the horizontal footprint by at least 10%. Manual center and size use world axes. |
| Adapt to large scenes | On | Fits the vertical range and enables a dense near grid when automatic spacing is too large. |
| DDGI strength | 1 | Scales local bounced light independently of the dedicated sky cache. |
| Relocate probes | On | Tries to move embedded or near-surface probes into open space. |
| Surface clearance | 0.12 | Target clearance in units of the smallest axis spacing, adjustable from 0.02 to 0.35. |
| Classify probes | On | Skips lighting rays and shading for probes inside solids or far from any detected surface. |
| Multiple diffuse bounces | On | Adds indirect lighting from the last filtered probe atlas at diffuse ray hits. |
| Bounce feedback | 0.50 | Scales the returned diffuse light. Zero gives a single bounce. Maximum 0.85. |
| Probe Visualization | Off | Depth-tested markers. Cyan means active and orange relocated. White rims identify the near grid. |
| Include inactive and pending probes | Off | Adds red inactive and gray pending slots to the viewport. Both marker controls are temporary. |
| Camera-following near grid | Off | Manually adds a scrolling grid when large-scene adaptation is inactive. Both grids share the ray budget. |
| Near spacing | 0.50 | Fraction of fixed-grid spacing, adjustable from 0.20 to 0.80. Smaller values concentrate probes closer to the eye. |
| Near budget share | 0.50 | Fraction of scheduled updates for the near grid, adjustable from 0.20 to 0.80. Unused capacity on a small grid goes to the other grid. |
| Fast response | On | Reduces reliance on old lighting or depth in affected directions during a scene change. |
| Rapid relight | On | With fast response, reject stale secondary illumination when the light or material changes. |
| Adaptive probe updates | On | Pause placement, tracing and integration when both grids settle. Keep shading the current view. |
| Convergence threshold | 2.50% | Upper bound on mean relative probe change for a quiet sweep, adjustable from 0.10% to 10%. |
| DDGI history weight | 0.90 | Larger values smooth changes over successive sweeps and delay lighting changes. |
| Normal bias | 0.20 | Moves the visibility query toward the visible side of a surface, in units of local probe spacing. |
| Visibility power | 3 | Suppresses probes whose directional distance distribution suggests occlusion. |
| Radiance clamp | 12 | Limits peak scene-linear radiance from an individual ray, preserving color ratios. |

Round robin at the default budget visits 1,536 probes in six frames with up to 16,384 primary
rays per frame. At an even split the two grids visit 128 probes each per frame
and need 12 frames for a full sweep of 3,072 cells. The default near grid adds
about 2.27 MiB of probe data. Inactive cells still take a turn in the update
queue but skip lighting rays. Placement costs at most 52
extra rays per scheduled cell, or 13,312 per frame at the default budget.
Static scenes reuse placement after the first sweep. A moving rigid object
can trigger placement work every frame. The editor reads GPU counters a few
frames later and excludes shadow rays from both ray counts. The memory figure
covers the probe atlas, 16 bytes of placement data per cell, 8 extra bytes
per automatic near cell for the plane survey (12 KiB for 1,536 cells), counters, ray
scratch, frame uniforms, hit materials and the optional emitter index. The acceleration
structures, raster targets and resources retained by earlier submissions are
separate. The probe update budget is independent of viewport size. The final
gather scales with the internal render resolution.

When measuring DDGI, separate startup from continuous updates. The first
active frame builds mesh acceleration structures. A wait for that work can
appear several frames later when the renderer reuses a frame slot. During
play, moving rigid objects still require a TLAS build. Include **Ray Query
build TLAS** in the GPU cost and compare CPU frame work with pass profiling
off. The probe budget only affects probe passes. Measure **DDGI emitters**
and **DDGI composite** separately. Both depend on the internal viewport size
and still run as needed when the probe atlas is sleeping.

**Clear DDGI history** also refits automatic bounds. Use it after changing the
size of the scene. The base grid stays fixed while the camera or a rigid prop moves.
Round robin rechecks placement on each cell's next visit after a geometry change.
Clearance edits with relocation enabled recheck both modes. Moving a probe or changing its activity clears its own
history. Switching placement, near-grid or bounce modes resets the full volume.

## Local priority for rigid motion

Select **DDGI Settings → Probe scheduling → Local priority**. Start at 0.25 and
1.50. Increase the share if the oldest queued update keeps getting older. Reduce
the radius if too many cells compete for the same slots. Larger shares can slow
down distant bounces. **Reset local scheduling** restores the two sliders and
hides the local markers. The scene stores the mode and slider overrides. Existing
scenes continue to use round robin. Switching back triggers one global placement
revision so no deferred placement check is lost.

The scheduler caches the last rigid world bounds. It projects the old and new
boxes separately onto each oriented grid. A teleport affects both endpoints
without marking the intervening path. The lighting queue is independent of
placement checks. The latter include the survey range and a possible relocation
of 0.45 cells. They execute on the next visit even outside the priority radius.
The toroidal near grid retains pending work for overlapping cells and retires
work when a slot is recycled. A change to the rigid layout, a missed revision,
invalid bounds or a workload over 2,048 moved batches or 65,536 cell visits
falls back to a global placement revision within the same per-frame budget.

Empty cells have first claim on the budget. Then each layer takes distinct
lighting tasks in arrival order, followed by the ordinary coprime walk. At
default settings up to 64 of the 256 slots are prioritized. The share rounds
down per layer with at least one priority slot when available. At least one
ordinary visit remains per layer. On large adapted volumes, repeated visits
would trace the same directions. A probe refreshed for a moving object skips
the priority queue for the next frame only. Its task stays queued and eligible
for an ordinary visit until processed. A sky replacement takes a complete ordinary
sweep. Global response and convergence count cursor advances, including any
prioritized cell encountered again during that same walk. Each cell is written
at most once per frame. The shader consumes a packed task list in the existing
uniform block. No extra acceleration structure, GPU buffer or dispatch is needed.

With **Fast response** enabled, affected probes compare the old and new
distance distributions. A displaced surface in any direction can shorten
the history of a strong signal that disappears from the probe's broader
irradiance kernel. Other probes keep their normal history. The editor shows
current CPU queue lengths, oldest wait, placement requests, cursors and CPU
scheduling time. GPU placement rays and active rays arrive after the frame
fence. Inactive cells can consume a slot without firing a lighting ray.
Camera movement or rider pose alone does not enqueue rigid lighting work.

## Character lighting

**Skinned indirect occlusion** requests the animated geometry directly.
It works even with SSR only, contact shadows off and a character outside the
camera frustum. It tests the path from a surface to a light. With this option
alone the original primary intersection, depth moments and sky remain rigid.
The direct sun contact mask never multiplies the diffuse probe output.

Add **Character bounce and sky** to use animated hit positions, normals
derived from the deformed triangle, original indices, UVs and per-instance
materials. The mesh and material tables follow the same rigid prefix and
animated suffix as the TLAS. Character emission can contribute through
primary hits. The compact static light index excludes animated emitters.
The legacy IBL sky remains independent. **Shared RT alpha test** applies
the same [cutout rule](RayQuery.md#shared-rt-alpha-test) to light visibility,
primary hits and rigid probe placement.

The three animated consumers share the [ray scene](RayQuery.md), triangle
budget and TLAS update policy. With the default 64,000 triangles the two
sections of the Bikers rider fit together. Budget eviction removes both.
The DDGI panel reports participating draws and the number of scheduled
pose updates. A stationary character can have zero updates and still be
part of the lighting solution.

[Pose bounds](../Source/Runtime/Renderer/RenderUtilities/DdgiSkinning.hpp)
cache a box for each influencing joint. Current joint transforms and the
root yield a conservative world box without a GPU readback. Changes mark
the old and new boxes independently, including when the caster disappears
or the option is switched off. Endpoint processing is capped at 16,384
cell visits per frame. The regular sweep covers any remaining cells.
Moving bones wake the volume without moving the grid or invalidating rigid
placement. Round robin consumes response tags in its original order.

With fast response enabled, primary and secondary intersections mark
affected rays. Each directional texel remembers whether animated hits
covered more than 12.5% of its cosine-weighted hemisphere and exceeded one
full-weight ray on the previous visit. This uses the sign of the raw history confidence. The filtered
confidence remains positive. An isolated grazing sample still contributes
light at the ordinary rate. Unaffected directions keep a longer history
during repeated priority updates to limit visible flicker.

## Scrolling and convergence

The near grid uses the same orientation as the fixed grid. Its center snaps
to whole cells with a small dead band. The original scene bounds guide the
large-scene grid. Other near grids stay within the fixed bounds.
Camera rotation leaves both grids in place. A toroidal index maps logical
coordinates to persistent atlas slots. On translation, a compute pass retires
only the incoming slabs before any shading reads them. A stable partition
of the CPU update queue puts empty slots first. The first update clears the
old radiance and distance history of each recycled slot. Changing the spacing
recycles the full near grid and keeps the fixed grid.

The receiver and fine-grid hit shader blend the grids near the boundary,
falling back to fixed lighting while the fine neighborhood is incomplete.
The blend follows the continuous focus position. On large scenes the horizontal
transition spans 1.75 to 3.25 cells, depending on grid dimensions. Moving the
focus far enough still replaces local lighting with a coarser estimate.
The fixed grid reads only
its own previous lighting, keeping its feedback independent of the camera.
The per-frame update budget applies across both levels. Blending and the
extra atlas still have a cost, especially at high viewport resolution.

Fast response tracks changes in light parameters, environment, hit materials
and the ray scene. Rotation of a point light and specular-only edits leave
diffuse history alone. On a large grid, moving a local light or aiming a
spotlight wakes updates while preserving history throughout the city.
Changing light color, intensity or range still triggers fast response.
For one sweep of the slower grid after the last change, the
integrator compares new and historical colors per direction. Strong changes
reduce the lighting history weight. Geometry changes use a variance-aware
distance test so a displaced surface can update its visibility more quickly.
The response window ends after the sweep. Directions with significant
changes rebuild temporal confidence over subsequent visits so stale secondary
bounces have less influence. Edits preserve the update cursor. A continuously
changing scene may need a larger budget or lower history weight.

### Adaptive probe updates

The design follows the [RTXGI probe variability approach](https://github.com/NVIDIAGameWorks/RTXGI-DDGI/blob/main/docs/DDGIVolume.md#probe-variability)
of measuring lighting stability before pausing probe updates. This renderer
compares consecutive filtered estimates in the square-root space used by
the gather. For each active cell, sum absolute RGB differences over the 64
directions and divide by the sum of channel-wise maxima. A 0.001 floor
before the square root limits the influence of dark texels.

Each filter workgroup reuses the completed ray scratch buffer for one float.
The renderer reads those values after the frame slot fence, without waiting
on a new GPU fence. It averages active probes by layer over a full sweep of
the slower grid. The editor reports the larger of the two means. Both must
remain under the threshold for three consecutive sweeps, with a minimum of
12 sweeps since the last change. Multi-bounce lighting also waits for three
history half-lives (20 sweeps at 0.90) to let indirect energy build up.
With highly variable lighting the grid may
continue to update indefinitely. A looser threshold can freeze noisier lighting.

While updates are paused, the current camera, material and depth data still
drive the composite. Turning the camera, viewing indirect light alone or
showing markers preserves the cache. Lighting, material, geometry, grid or
integration edits and incoming near-grid slabs wake the scheduler. A change
also invalidates queued measurements from before the edit.

### Rapid relighting

Changing illumination can leave the previous color in both temporal history
and multi-bounce feedback. For three sweeps the trace stores the fraction of
each RGB channel supplied by the old atlas in the unused fourth component of
the direction vector. The integrator attenuates this portion in fading
channels when the direction changes significantly. Newly traced emission
and direct light remain intact. The rejection fades over those sweeps.
This heuristic needs no additional rays. It can still leave a short color
trail and can temporarily reduce indirect light after large changes.

## Render passes

1. **DDGI placement** samples the 26 axis, edge and corner directions of the
   grid against the [world-space ray query scene](RayQuery.md). A majority of
   back-facing hits with at least eight back faces suggests an embedded probe.
   Try the nearest exit or retreat from a nearby front face. Reject exterior
   moves through a second surface and offsets longer than 0.45 in grid units.
   Validate a candidate position with a second survey. The two surveys have
   a range of 1.5 cell diagonals outside large-scene mode. With classification enabled, a probe still
   inside or with no nearby hits sleeps until the next placement check.
2. **DDGI trace** skips inactive probes. A Fibonacci distribution rotates per
   probe, with additional rotation per sweep outside adapted large scenes. Hits use interpolated
   UVs, 16 × 16 linear material samples and per-entity overrides. Direct lighting
   uses directional, point and spot lights with visibility rays. In legacy
   mode hits can also reflect diffuse IBL or emit light and misses return zero.
   Sky mode extends the ray range to include rigid geometry and participating
   animated surfaces outside a manual grid. Misses sample the original linear sky cube before cosine convolution.
   A hit receives only the remaining legacy fraction, plus any bounced sky
   from the preceding filtered probes when multi-bounce is enabled.
   Multi-bounce shading gathers irradiance divided by π from the previous
   filtered atlas using the same visibility weights as the receiver. The hit
   reflects that light according to its diffuse albedo and feedback gain.
   This adds a cache lookup per diffuse hit without tracing recursive rays.
   All reads finish before the new samples are integrated.
3. **DDGI integrate** updates one 8 × 8 octahedral map per active scheduled probe.
   Cosine-weighted radiance stores irradiance divided by π. A sharper kernel
   stores the mean and second moment of hit distance. New probes initialize
   immediately and ramp up temporal filtering. A second dispatch smooths the
   result using the six adjacent probes when distance statistics support
   visibility in both directions. The unfiltered history stays separate.
   The optional sky planes share the same directions, distance moments and
   spatial weights. Alpha stores direct sky visibility without bounced light.
4. **DDGI emitters** reuses the ray scratch after integration and readback.
   When the index is populated, the pass evaluates nearby emitters using
   the current G-buffer and the ray scene, including offscreen rigid blockers
   and optionally skinned casters. The buffer uses a base step of 2–6 pixels depending
   on viewport height. Near the horizon, distant stretches of road can
   project to a single row. The pass samples every row in a narrow band,
   doubling the horizontal step there and spacing outer rows farther apart
   to stay within budget. The band follows the jittered horizon. Fractional
   rows interpolate nearby depth unless a depth discontinuity is detected.
   This can soften thin vertical features in the band. Sky-only views and
   zero strength skip this pass.
5. **DDGI composite** reconstructs world position from the current jittered
   G-buffer. It blends the eight cell corners using trilinear, receiver-facing
   and variance-based visibility weights. It reconstructs the optional emitter
   term with four depth- and normal-weighted taps. The result is multiplied by the
   receiver's diffuse response and combined with the existing HDR scene before
   transparency and tone mapping. Optional probe markers draw in this pass.
   During sky takeover the main opaque lighting pass defers the front diffuse
   environment lobe to this composite. It blends the sky cache with the legacy
   irradiance cube once, before screen-space AO. The first fixed sweep keeps
   legacy diffuse lighting and the second fades in the probe sky. Uncovered
   surfaces retain IBL. Large scenes derive sky coverage from active corners,
   including fully dark samples. Inactive corners lack a sky estimate. A newly scrolled
   near cell uses the fixed grid while its history fills in.

This implementation uses up to two grids for the main Deferred viewport. Forward
portal views and specular transport are outside this phase. Lighting rays
use two-sided geometry with optional alpha testing.
Placement assumes consistent face winding. Thin or open geometry can confuse
the inside test. Sparse probes and small emitters can still cause light leaks
and low-frequency variation. Rapid changes in occlusion can leave residual
light while distance moments and multi-bounce history converge.

## Verification

Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -Phase10`
after building Editor in Release x64. Add `-FunctionalOnly` for the shorter
image and invariant checks. This also verifies that a stationary rider
can sleep with the threshold saved by each level. The full suite uses
the same 10% idle tolerance as the Phase 9 stress test and disables sleep
for all continuously timed comparisons. Select `-Scene chart` for the offscreen blocker,
colored bounce, sky recovery and perforated surfaces. The full suite exercises
the same five levels as the local scheduler, including the actual Bikers rider.
It writes image pairs, response curves and timing CSV files to
`Intermediate/Diagnostics/ddgi-characters/`. The summary separates DDGI as
the first animation consumer from reuse of existing animated ray geometry.
In an animated scene the renderer persists a rigid TLAS input prefix per
flight slot. [Instance pages](../Source/Runtime/Renderer/RenderUtilities/RayInstanceUpdates.hpp)
track transform and mask changes across submissions. The test logs bytes
written to the instance buffer separately from total live allocations.
Use `-Phase10 -Scene level2 -FixedResolution 720p` or `1080p` for a separate
Bikers replay without changing viewport size. This also works for `level1`.
These timing-only outputs live in `fixed-720p` and `fixed-1080p` respectively.

Use `-Phase10 -FunctionalOnly -Scene level1` for the Level 1 rider and wall
checks. The `checks/ddgi-corners` captures compare a strip above the floor to
the same wall one unit higher in the lit and indirect views. The sky check
isolates a fixed point at normal and grazing incidence. The camera check
orbits the stationary player and requires zero recycled cells after arrival.

Run `Tests/Rendering/run-ray-reflection-integration-tests.ps1 -LocalDdgi`
after a Release x64 build. Use `-Scene chart`, `-Scene sponza`, `-Scene bikers`,
`-Scene level1` or `-Scene level2`
to isolate a group. The full run exercises the offscreen emitter, Sponza Main,
PBR Studio, Color Room and two Bikers levels including live gameplay, matched
replays, headlight changes, a rigid-only pass and the no-Ray-Query fallback.
Captures, per-frame timestamps and `summary-all.csv` are written under
`Intermediate/Diagnostics/ddgi-scheduling`. See [Phase 9.0](RayTracingRoadmap.md)
for the test conditions and measured results. BackToLeeds runs in 30-frame
blocks to limit differences between adjacent samples from the two modes.
Each four-block round still covers the same 120-frame path. The other levels
run a complete path per block.

To isolate the rigid-only comparison from viewport resizing, use
`-LocalDdgi -Scene level2 -RigidOnly` or the same command with `level1`.
Each mode gets 960 samples at 1280 × 720 after a 240-frame warmup and
the regular per-block warmup. This writes a separate `fixed-720p` folder.

After a Release x64 Editor build, run
`Tests/Rendering/run-ray-query-integration-tests.ps1` on a Ray Query device.
It covers Sponza levels 1 and 3, matched single and dual-grid captures,
clamped scrolling in both directions, camera jumps, budget splits,
offscreen emission changes without a reset, phase 2 and 3 captures, zero and
nonzero feedback, convergence, marker visibility, live slider edits, a moving
wall with embedded probes, offscreen red and blue emission, a small update
budget, manual bounds, history reset, SSGI restoration and a separate
process with `STEER_DISABLE_RAY_QUERY=1`.
The large-scene case adds distant meshes and an isolated height outlier.
It checks the fixed and near spacing, scrolling, the shared ray budget and
the return to the original grid after opting out. It also measures the
stationary view under a green point light while a remote mesh moves for
two sweeps, then checks that removing the light changes the image.
The emitter test uses two small lights in a single mesh and compares symmetric
floor patches. A blocker must darken just one patch. Moving the lights, returning
them and editing their emission exercise index invalidation. A second view
52 units away measures the same floor signal through seven half-pixel tilt
positions to catch pulsing as the light moves between rows. A CPU test covers
dim emission, texture offsets and routing to ordinary probe hits.
Captures and per-pass GPU timestamps are under
`Intermediate/Diagnostics/ray-query-integration/hardware/`.
Compare `*-ddgi-sky-authored-legacy.png` with the corresponding `ddgi`,
`blend` (80% takeover) and `boost` (full takeover at 4× sky intensity) images.
The controlled sky comparison uses 12 fixed-grid sweeps, exposure 4.5, no SSR,
bloom or volumetric light, and a separate GPU timing CSV for each mode.
Additional tests cover the first frame, zero contribution, material response,
unchanged skybox pixels, radiance clamp, lighting gain independence, exposure
invariance of the visibility view, dual-grid sleep and wake, and grid fallback.
The Color Room test temporarily removes and restores the ceiling in memory and
checks sky visibility on the same part of the floor.

The Color Room benchmark fixes the camera, environment intensity at 0.57
and diffuse intensity at 0.18 to keep the spacing comparison reproducible.
The Main benchmark fixes diffuse IBL at 0.24, volumetric density at 0.007 and
scattering strength at 0.42 for comparisons with earlier runs. For scenes
with DDGI enabled, the `authored` and `authored-base` captures instead use the
saved DDGI, environment and volumetric settings, with final DDGI strength
set to zero in the latter. Both use the benchmark camera and resolution.
The test does not write any scene files.
Compare `*-ddgi-phase3.png` with `*-ddgi-near-lit.png` at the same 48-frame
budget. The `*-ddgi-response-slow.png` and `*-ddgi-response-fast.png` images
show a single-grid red-to-blue change after one sweep. The corresponding
`slow3` and `fast3` images show three sweeps. The `response-blue` reference
starts with a blue emitter and has no red history.
The `response-rapid` and `response-rapid3` captures use rapid relighting.
Compare `sleep` with `late` for a fixed-camera reference after 32 continuously
updated sweeps. The sleep benchmark times the composite alone. The continuous
benchmark sums all four passes. Both exclude acceleration structure builds,
the rest of the frame and screenshot readback.
