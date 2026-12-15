# Spatial HLOD for large static models

Open **Render Settings → Visibility & detail → Spatial HLOD** to compare against
the original geometry. The switch and **HLOD pixel error** (0.5–6 px, default
2 px) are saved in the scene. Higher values allow substitution closer to the
camera. The diagnostic panel reports selected cells, replaced parts and
generated batches before frustum culling. Proxy memory is included in the
total GPU allocation figure. Disabling drawing keeps the proxies resident
for an immediate comparison.

## Import and ownership

- A static default-layer import with at least 512 parts and 500,000 triangles
  including instances triggers the build. Preview alone, skinned or animated
  assets and dynamic imports skip it. No files are written into the project.
- `HlodBuilder.cpp` assigns eligible parts by the center of their bounds to
  40 m cells in the asset's XZ plane. Groups of 2 × 2 cells form an 80 m
  level. Transparent draws, malformed streams and
  meshes with little simplification potential stay on the source path.
- A separate path handles meshes at least 320 m across with at least
  10,000 triangles. It bins whole triangles by centroid in 160 m or 320 m
  tiles. Each tile bounds the complete faces it draws, including portions
  crossing the tile edges. These batches retain all source positions,
  attributes and the part's transform even at close range. Camera and
  shadow frusta can reject them independently.
- Positions cluster independently within each source part. At a shared
  position the original normals and UV splits survive. The builder drops
  collapsed and inverted faces and checks triangle area before accepting
  the simplification. A finer grid protects narrow geometry. Parents are
  rebuilt from source and must cover every child part and reduce index
  count by at least 20%. A 400 MiB per-asset geometry budget bounds the
  committed proxy streams. Omitted tiles retain their existing detail.
- Materials reuse the original descriptors. Proxies use separate paged
  mesh slots. The editor and Play share these with the source asset. The
  final lease retires both sets of buffers after outstanding submissions.
  The first static load builds synchronously, with event polling. No proxy
  disk cache is maintained.

## Per-view selection

`HlodSelection.cpp` visits parents first. The estimated pixel error combines
the camera focal length in render pixels, import scale, a displacement
estimate and distance to the nearest point of the world-space cell box.
A minimum error of 0.25 m for leaves and 0.60 m for parents protects thin
details. An active cell stays selected down to 90% of its entry distance.
This is a heuristic for visible detail. It does not bound shading changes
or guarantee that every silhouette survives.

Each proxy replaces all of its members or none. A missing or hidden source,
transform edit, fade, mesh or material change, or per-instance override
invalidates the affected cell and its ancestors. Independent siblings
remain eligible. Rigid movement of an import can update its common placement.
The renderer culls proxy batches using their own bounds. Directional shadows
consume the same selection before camera culling so offscreen casters survive.
Frames with a visible portal aperture use full detail for the shared shadow
list and views. Physics, picking, scene persistence and the entity hierarchy
always operate on the original parts.

## Regression coverage

- `Tests/Rendering/run-shadow-caster-tests.ps1` checks simplification, zoom,
  hierarchy, hysteresis, edited members, reused IDs, caster visibility and
  weak ownership.
- `Tests/Project/run-generic-play-integration-tests.ps1` checks Vulkan proxy
  allocation, sharing, slot reuse and release.
- `Tests/Project/run-generic-project-tests.ps1` checks defaults, invalid
  settings and scene round trips.

## Leeds benchmark, 2026-12-15

Leeds-Detail-TreeLOD.glb (713,667,696 bytes) has 17,549 placed parts,
11,667 source meshes, 587 materials and 16,824,673 source triangles
counting instances. All original meshes and physics bodies remain in the scene.

Measurements compare the original renderer → spatial HLOD at 2 px. The two
Release builds used the same pre-change material implementation and shaders
to isolate the geometry changes from concurrent shading work. Both ran the
editor scene view at 1920 × 1080 on an RTX 2060 SUPER. Deferred, frustum
culling, GPU instancing, SSR, SSAO and 4096 sun shadows were enabled. TAA
and VSync were off, with one sample per pixel and a 75° vertical field of view.

| View | Main Mtri | Frame Mtri | CPU ms | GPU ms | FPS | Luma SSIM |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Street | 2.935 → 1.157 | 2.939 → 1.160 | 11.54 → 13.12 | 9.49 → 9.49 | 44.8 → 41.8 | 0.9999 |
| Tree-lined street | 2.231 → 0.347 | 2.234 → 0.350 | 13.38 → 10.51 | 5.20 → 4.68 | 50.2 → 60.9 | 1.0000 |
| District | 4.245 → 2.392 | 4.249 → 2.395 | 11.96 → 11.84 | 6.10 → 6.08 | 51.8 → 52.1 | 0.9988 |
| Overview | 9.974 → 3.944 | 9.977 → 3.947 | 12.36 → 12.19 | 5.56 → 4.30 | 52.1 → 56.4 | 0.9860 |
| Flyover | 9.073 → 3.344 | 22.275 → 7.017 | 14.35 → 13.89 | 8.65 → 6.48 | 41.2 → 46.0 | 0.9804–0.9854 |

Each version ran twice in separate processes in A-B-B-A order. Each camera
warmed up for 30 frames, then contributed 90 frames per run. The moving
camera translated from (−260, 265, −246) to (−201, 177, −359) while looking
at (−195, 68, −549). Screenshot readbacks ran outside the timing interval.
The last column uses 8 × 8 luminance windows, with a range for 10 moving frames.

Triangle counts come from Vulkan draw parameters including instance counts.
Frame totals include sun shadows, auxiliary passes and UI. Stationary views
reuse the sun shadow cache. The flyover redraws cascades. CPU work includes
editor overhead and excludes fence, acquire and present waits. GPU durations
use completed timestamp queries. FPS uses the measured mean frame interval.

Street frame time changed from 21.69 to 21.37 ms at the median and from
26.34 to 37.27 ms at P95. The longest frame took 97.44 ms, of which 86.54
ms were in Present. All samples, including stalls, contribute to FPS.
The flyover median changed from 23.52 to 20.77 ms and P95 from 29.67 to
26.54 ms. The first and second runs experienced different background load.

The proxy streams add 301.45 MiB to 1,071.12 MiB of model allocations.
The integration benchmark measured 15.8 s → 15.7 s for initial model loading,
including the physics bodies. This figure is sensitive to filesystem caching.
The closest tree-lined view was pixel-identical. Distant foliage, thin window
frames and some specular highlights show the largest differences. Fewer
triangles do not guarantee fewer material submissions or faster pixel shading.
