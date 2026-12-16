# DDGI phase 6 · Diffuse sky lighting

Choose **Deferred**, leave the viewport in **Default** shading and set
**Ray Query diagnostics → Ray view** to **Off**. In **Render Settings → Rendering**,
enable **DDGI (world-space probes)**. Use **Show DDGI only** to inspect the
indirect contribution. DDGI defaults to off. The editor saves lighting
settings with the scene and keeps **Show probe markers** local to the viewport.
Enable **Camera-following near grid** for higher probe density near the viewer.
Disable **Adaptive probe updates** and **Rapid relight** for phase 4 behavior.
To compare with phase 3, leave the near grid off and disable **Fast response**.
For a phase 2 comparison, disable **Relocate probes**, **Classify probes**
and **Multiple diffuse bounces**. Allow the same number of sweeps for each view.

DDGI replaces the screen-space diffuse bounce while active. The engine keeps
the selected SSGI method and settings for immediate fallback. SSR, AO, specular
IBL and direct lighting retain their existing roles. Turning DDGI off restores
SSGI if it was enabled.

## Choosing the diffuse sky source

Open **Render Settings → Rendering → DDGI (world-space probes) → Sky Lighting Mode**.
Scenes with no saved sky settings use **Legacy IBL**. Choose **DDGI** to let
the probe rays see the sky through windows and other openings. Keep **Image-based
Lighting (IBL)** enabled. The two modes share total intensity, diffuse strength,
environment rotation, tint and saturation. The visible background, specular
environment and SSR keep their own paths. The scene stores the mode and three
sliders. Sky debug views are local to the current session.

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
| Probes per frame | 256 | Upper bound on updated probes. A coprime stride distributes updates across the volume. |
| Fit grid to scene | On | Fits rigid geometry and tries the dominant mesh's yaw if that reduces the horizontal footprint by at least 10%. Manual center and size use world axes. |
| DDGI strength | 1 | Scales local bounced light independently of the dedicated sky cache. |
| Relocate probes | On | Tries to move embedded or near-surface probes into open space. |
| Surface clearance | 0.12 | Target clearance in units of the smallest axis spacing, adjustable from 0.02 to 0.35. |
| Classify probes | On | Skips lighting rays and shading for probes inside solids or far from any detected surface. |
| Multiple diffuse bounces | On | Adds indirect lighting from the last filtered probe atlas at diffuse ray hits. |
| Bounce feedback | 0.50 | Scales the returned diffuse light. Zero gives a single bounce. Maximum 0.85. |
| Show probe markers | Off | Depth-tested markers. Cyan means active, orange relocated, red inactive and gray pending. White rims identify the near grid. |
| Camera-following near grid | Off | Adds a scrolling grid inside the fixed grid. Both share the ray budget. |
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

The default budget visits 1,536 probes in six frames with up to 16,384 primary
rays per frame. At an even split the two grids visit 128 probes each per frame
and need 12 frames for a full sweep of 3,072 cells. The default near grid adds
about 2.27 MiB of probe data. A processed cell may be inactive. Placement costs at most 52
extra rays per scheduled cell, or 13,312 per frame at the default budget.
Static scenes reuse placement after the first sweep. A moving rigid object
can trigger placement work every frame. The editor reads GPU counters a few
frames later and excludes shadow rays from both ray counts. The memory figure
covers the probe atlas, 16 bytes of placement data per cell, counters, ray
scratch, frame uniforms and hit materials. The acceleration
structures, raster targets and resources retained by earlier submissions are
separate. The probe update budget is independent of viewport size. The final
gather scales with the internal render resolution.

**Clear DDGI history** also refits automatic bounds. Use it after changing the
size of the scene. The base grid stays fixed while the camera or a rigid prop moves.
Geometry changes and clearance edits recheck placement on each cell's
next scheduled visit. Moving a probe or changing its activity clears its own
history. Switching placement, near-grid or bounce modes resets the full volume.

## Scrolling and convergence

The near grid uses the same orientation as the fixed grid. Its center snaps
to whole cells with a small dead band and stays within the fixed bounds.
Camera rotation leaves both grids in place. A toroidal index maps logical
coordinates to persistent atlas slots. On translation, a compute pass retires
only the incoming slabs before any shading reads them. A stable partition
of the CPU update queue puts empty slots first. The first update clears the
old radiance and distance history of each recycled slot. Changing the spacing
recycles the full near grid and keeps the fixed grid.

The receiver and fine-grid hit shader blend the grids near the boundary,
falling back to fixed lighting while the fine neighborhood is incomplete.
The blend follows the continuous camera position. The fixed grid reads only
its own previous lighting, keeping its feedback independent of the camera.
The per-frame update budget applies across both levels. Blending and the
extra atlas still have a cost, especially at high viewport resolution.

Fast response tracks changes in light parameters, environment, hit materials
and the ray scene. For one sweep of the slower grid after the last change, the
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
   a range of 1.5 cell diagonals. With classification enabled, a probe still
   inside or with no nearby hits sleeps until the next placement check.
2. **DDGI trace** skips inactive probes. A
   Fibonacci distribution rotates per probe and sweep. Hits use interpolated
   UVs, 16 × 16 linear material samples and per-entity overrides. Direct lighting
   uses directional, point and spot lights with visibility rays. In legacy
   mode hits can also reflect diffuse IBL or emit light and misses return zero.
   Sky mode extends the ray range to include rigid geometry outside a manual
   grid. Misses sample the original linear sky cube before cosine convolution.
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
4. **DDGI composite** reconstructs world position from the current jittered
   G-buffer. It blends the eight cell corners using trilinear, receiver-facing
   and variance-based visibility weights. The result is multiplied by the
   receiver's diffuse response and combined with the existing HDR scene before
   transparency and tone mapping. Optional probe markers draw in this pass.
   During sky takeover the main opaque lighting pass defers the front diffuse
   environment lobe to this composite. It blends the sky cache with the legacy
   irradiance cube once, before screen-space AO. The first fixed sweep keeps
   legacy diffuse lighting and the second fades in the probe sky. Uncovered
   surfaces retain IBL. A dark, classified cell remains dark. A newly scrolled
   near cell uses the fixed grid while its history fills in.

This implementation uses up to two grids for the main Deferred viewport. Forward
portal views, specular transport, skinned emitters and alpha cutouts are
outside this phase. Lighting rays treat rigid surfaces as solid and two-sided.
Placement assumes consistent face winding. Thin or open geometry can confuse
the inside test. Sparse probes and small emitters can still cause light leaks
and low-frequency variation. Rapid changes in occlusion can leave residual
light while distance moments and multi-bounce history converge.

## Verification

After a Release x64 Editor build, run
`Tests/Rendering/run-ray-query-integration-tests.ps1` on a Ray Query device.
It covers Sponza levels 1 and 3, matched single and dual-grid captures,
clamped scrolling in both directions, camera jumps, budget splits,
offscreen emission changes without a reset, phase 2 and 3 captures, zero and
nonzero feedback, convergence, marker visibility, live slider edits, a moving
wall with embedded probes, offscreen red and blue emission, a small update
budget, manual bounds, history reset, SSGI restoration and a separate
process with `STEER_DISABLE_RAY_QUERY=1`.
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
