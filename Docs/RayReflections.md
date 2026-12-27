# Phase 7.1 · Single-bounce reflections with indirect lighting

In **Render Settings → Rendering**, enable **Reflections** and select **Reflection Mode**.
Use the Deferred renderer and Default shading. **SSR** remains the default for new
and existing scenes. Older scene files retain their `ssrEnabled` setting.
The dropdown and quality controls are saved with the scene. Diagnostics are temporary.

| Control | Default | Effect |
| --- | --- | --- |
| Reflection Mode | SSR | SSR uses the existing screen trace. Hybrid uses SSR and fills missing or fading regions with ray queries. Ray Traced skips the SSR trace. |
| Half-resolution RT | On | Trace one sample per 2 × 2 cell, then reconstruct at full resolution. The hybrid screen pass still runs at full resolution. |
| Max roughness | 0.45 | Fade the replacement back to GGX IBL towards this limit. |
| Ray distance | 40 | Maximum length of the reflected world-space ray in scene units. |
| Reflection strength | 1 | Scale the replacement. Zero leaves the original specular IBL. Values above 1 boost the hit radiance. |
| Reflection source | Off | Cyan shows a screen hit, orange shows a ray hit, blue shows the environment fallback and black indicates no source or an excluded surface. Mixed colors show transitions. |
| RT hit distance | Off | Yellow indicates a near ray hit and blue a distant one, scaled logarithmically. SSR and misses are black. |

## Data flow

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
5. **RT reflections resolve** checks bright ray hits against the eight adjacent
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
  and portal clones are excluded. Cutouts are solid. Rays do not cross portals.
- This version uses geometric normals and compact 16 × 16 material maps for
  offscreen hits. The reflection direction is deterministic. Rough surfaces use
  an IBL fade, without stochastic glossy sampling or a dedicated temporal denoiser.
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
- Captures and GPU timings are in
  `Intermediate/Diagnostics/ray-reflection-integration/`. The timing sum covers
  SSR and its depth hierarchy where used, ray tracing including hit shading,
  resolve and GI reflection correction. It excludes the shared diffuse GI
  update and composite, acceleration structure construction, other rendering,
  presentation and screenshot readback.

