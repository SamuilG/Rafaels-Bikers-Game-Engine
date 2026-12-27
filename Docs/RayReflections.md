# Single-bounce reflections with indirect lighting

In **Render Settings → Rendering**, enable **Reflections** and select **Reflection Mode**.
Use the Deferred renderer and Default shading. **SSR** remains the default for new
and existing scenes. Older scene files retain their `ssrEnabled` setting.
For **Hybrid** and **Ray Traced**, a second dropdown called **RT technique** selects
the algorithm. Existing scenes open in **Legacy (7.1)**. The dropdowns and
quality controls are saved with the scene. Diagnostics are temporary.

## Choosing a technique

| RT technique | Ray direction | Material at the reflected hit | Filtering |
| --- | --- | --- | --- |
| Legacy (7.1) | Perfect mirror | Triangle normal and 16 × 16 proxy maps | Original resolve, no reflection history |
| Stable (7.2) | Perfect mirror | Interpolated vertex normal and selectable texture detail | Highlight suppression and temporal reprojection |
| GGX glossy (7.3) | Mirror below the threshold, GGX visible normal above it | Same as Stable | Two spatial scales and temporal reprojection |

For a direct comparison start with **Ray Traced**, half resolution, and a
metallic receiver with roughness 0.24. Switch between the three techniques.
Lower the roughness below 0.08 to check mirror detail. Use **Hybrid** to
compare mixed sources, and **Reflection source** to see their actual coverage.
Pure **SSR** always uses its original screen-only path.

## Controls

| Control | Default | Effect |
| --- | --- | --- |
| Reflection Mode | SSR | SSR uses the existing screen trace. Hybrid uses SSR and fills missing or fading regions with ray queries. Ray Traced skips the SSR trace. |
| Half-resolution RT | On | Trace one sample per 2 × 2 cell, then reconstruct at full resolution. The hybrid screen pass still runs at full resolution. |
| Max roughness | 0.45 | Fade the replacement back to GGX IBL towards this limit. |
| Ray distance | 40 | Maximum length of the reflected world-space ray in scene units. |
| Reflection strength | 1 | Scale the replacement. Zero leaves the original specular IBL. Values above 1 boost the hit radiance. |
| Reflection source | Off | Cyan shows a screen hit, orange shows a ray hit, blue shows the environment fallback and black indicates no source or an excluded surface. Mixed colors show transitions. |
| RT hit distance | Off | Yellow indicates a near ray hit and blue a distant one, scaled logarithmically. SSR and misses are black. |
| Hit material | Balanced | Proxy uses 16 × 16 maps. Balanced and High limit the effective longest dimension to 128 and 512 texels. Native uses the original mip chain. |
| Hit normal maps | On | Use tangent-space normal maps and material normal scale at textured ray hits. Vertex normals remain available without normal maps. |
| RT alpha test | Off | Evaluate the base alpha and cutoff of masked meshes during reflected-ray traversal. Profile dense foliage before enabling it. Shadow rays remain opaque. |
| Hybrid SSR steps | 64 | Budget from 16 to 128 steps. Legacy and plain SSR keep 128. Reducing steps can shift more work to RT. |
| Mirror roughness | 0.08 | In GGX mode the ray direction transitions to the stochastic lobe across the next 0.08 roughness units. Hybrid fades the planar screen hit across this band and skips the screen march above it. |
| RT spatial filter / strength | On / 1 | Limit unsupported peaks. GGX also filters the lobe at two spatial scales, weighting by the receiver plane, normal and roughness. |
| RT temporal filter / history frames | On / 12 | Accumulate 2–32 frames independently of TAA. Higher caps trade response speed for lower variance. |
| Raw RT / Filtered RT | Off | Compare incoming ray light before the material response. The display uses the engine's buffer viewer. |
| RT history length / rejection | Off | Brightness shows the fraction of the history cap. Red starts a new history, green reuses history and black skips RT. Allow a few frames after changing the diagnostic. |

## Hit shading and reconstruction in 7.2 and 7.3

The shared BLAS and TLAS continue to use the original position and index streams.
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
- The acceleration structure contains eligible rigid triangles. Skinned objects
  and portal clones are excluded. Cutouts are solid unless RT alpha testing
  and indexed textures are both active. Rays do not cross portals.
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

