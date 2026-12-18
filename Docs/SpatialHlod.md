# Spatial HLOD for large static models

Open **Render Settings → Visibility & detail → Spatial HLOD** to compare against
the original geometry. The switch and **HLOD pixel error** (0.5–6 px, default
2 px) are saved in the scene. Higher values allow substitution closer to the
camera. The diagnostic panel reports selected cells, replaced parts and
generated batches before frustum culling. Proxy memory is included in the
total GPU allocation figure. Disabling drawing keeps the proxies resident
for an immediate comparison.

## GPU culling in the main Deferred view

**Render Settings → Visibility & detail → GPU static culling + Hi-Z (Deferred)**
controls the second stage of visibility. It defaults to on and requires frustum
culling, GPU instancing and support for compute and indexed indirect counts.
To measure its impact, toggle only this switch and keep the camera, HLOD error
and temporal settings fixed. The CPU path remains available on older devices,
in Forward and debug views, and during portal crossings or scanner probes.

The renderer builds the resident buffers at first use for scenes with at least
2,048 rigid candidates and 1,024 eligible tasks. This first frame includes
partitioning and uploading a second index stream for large meshes. These
buffers are separate from the HLOD proxy budget. The original vertex pages,
mesh IDs, collision data and authored materials stay intact.

1. The main G-buffer receives broad occluders, selected HLOD proxies and
   CPU-managed opaque draws. The GPU reduces their actual depth into six
   maximum-depth levels covering 4×4 through 128×128 pixel tiles.
2. A compute dispatch tests the remaining static opaque instances against
   the current jittered camera and depth. Meshes spanning at least 80 world
   units on one axis with 4,096 or more triangles use spatial meshlets of
   up to 64 vertices and 126 triangles. The shader keeps a box visible if it
   crosses the near plane or cannot be covered conservatively by the samples.
3. Consecutive visible meshlets can share a command. The second G-buffer
   pass loads the first pass's attachments and uses the compacted commands.
   The main motion-vector pass replays those commands. Portal views and
   shadow casters use independent frusta.

Per-frame masks select HLOD sources and route fading objects through the CPU.
A scene edit remaps the immutable slots by full entity ID including generation.
Added or moved parts use the regular draw stream. Removing a part does not
repartition its neighbours. Retiring a referenced mesh invalidates the cache.
A new scene or the first large upload can therefore take more time than a
steady-state frame.

In the **Visibility** panel, camera statistics count coarse objects. GPU tasks
count individual meshlets and unsplit instances before masking. Frustum and
Hi-Z counts exclude masked tasks. The GPU draw and triangle counts cover only
the resident portion of the main view and arrive after the frame-slot fence.
The Frame Graph separates **Hi-Z + static culling** and the resumed G-buffer
from the initial opaque pass.

## Hierarchical meshlet LOD (P3)

In **Visibility & detail**, enable **Hierarchical meshlet LOD** with GPU static
culling. **Meshlet pixel error** controls the estimated deviation in render
pixels (0.25 to 4, default 0.25). Lower values keep more detail. Both settings
are saved per scene. To isolate this stage, keep Spatial HLOD, render scale
and the camera fixed and toggle only the meshlet switch. Turning it off
uses the original leaf indices and retains the prepared buffers for reuse.

* Each unique eligible mesh gets up to three coarser levels. The builder
  groups up to eight neighbouring Morton-ordered meshlets, then up to four
  children per group. Compact meshes use one full-mesh leaf when they have
  at least 512 triangles, or 96 triangles and multiple resident instances.
* The [meshoptimizer simplifier](https://github.com/zeux/meshoptimizer#simplification)
  targets half the triangles with normal and UV weights and fixed outer
  boundaries. A replacement must save at least 20% and pass surface area,
  facing and degeneracy checks. It references the same vertex attributes.
  Rejected groups keep their existing children.
* Following the group replacement approach in
  [Nanite's SIGGRAPH presentation](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf#page=46),
  every child tests the same parent bound and cumulative error. The GPU
  selects a level when its error fits the budget and its parent's does
  not. Projected error uses focal length, an upper bound on the instance
  scale and the nearest depth of the group box. A box crossing the camera
  stays at finer detail. The metric is an estimate, so fine silhouettes
  and highlights can still change as levels switch.
* The selected cut goes through the same frustum and Hi-Z tests as the
  leaves. The G-buffer and motion vectors share the result. Large main sun
  cascades use the same hierarchy with an independent orthographic cut and
  light-space depth pyramid, as described in [Daylight shadows](Performance.md#daylight-shadows-in-large-scenes).
  Portal views, physics, animation and the earlier spatial HLOD selection
  remain independent. The original fine indices stay available during streaming.

The first eligible frame builds the hierarchy on CPU workers. Large inputs
cache partitioning and levels in `Intermediate/ClusterLodCache`. A content
key includes geometry, material IDs, split decisions and a format version.
Bump the version in `ClusterLodCache.cpp` when changing partitioning or
simplification. Missing or invalid entries rebuild at runtime. Cache writes
are optional. With streaming off, the GPU index budget adds up to 96 MiB
beyond the leaf partition. Unused space can hold compact original indices to share material
batches with coarse draws. Task records, indirect commands and counters
are separate allocations. Trees that exceed device or index limits retain
their original representation.

**Static leaves / LOD groups** counts resident tasks before selection.
**Coarse draws / triangles** is a subset of the submitted GPU draws and
triangles. Compare frame time as well as these counters. Larger group bounds
can reduce occlusion efficiency, and pixel shading or CPU work can dominate
even when geometry cost falls.

## Geometry page streaming (P4)

**Render Settings → Visibility & detail → Stream meshlet LOD pages** enables
on-demand P3 index data. **LOD page pool** sets GPU page capacity in MiB
(default 40, range 1–96). These options persist per scene. Changing either
rebuilds the resident scene on its next eligible frame. This can stall that
frame and briefly overlap old and new allocations. A scene whose simplified
indices already fit stays on the fully resident path.

### Ownership and memory

P4 streams simplified index ranges for the main Deferred view. Original
vertices, fine indices, transforms, task metadata, spatial HLOD proxies and
resources used by shadows and portals remain resident. The budget applies
only to the page pool. The **Static index buffer** counter includes the
pinned partition, any copied leaf indices and the allocated pool. Readback,
staging, material buffers and ordinary model allocations are separate.

The builder packs complete groups into 64 KiB pages once per unique mesh.
Compact levels are packed separately. Oversized groups stay pinned and
compact leaf copies use at most 12 MiB when streaming. Trees can fall back
to fine geometry when the virtual packing limit (512 MiB), pinned allowance
or storage limits are reached. The normal P3 cache still supplies geometry
during initial setup. Streaming reduces steady-state GPU memory and does
not remove the model import or the initial CPU packing work.

A content-keyed `.cpages` file in `Intermediate/ClusterLodCache` backs the
virtual pages. A worker reads them through a bounded 64-entry queue.
Checksums are derived from the original packed data and verified on each
read. If disk caching is unavailable, the page source keeps its CPU copy.
A failed page is excluded for the current scene, with its finer cut still
available. A failed checksum marks the file for regeneration when the
cache is writable. A bad header or length triggers rebuilding on open.

### Selection and synchronization

1. The compute shader votes for the preferred visible pages after frustum
   and current-frame depth tests. Each visible P3 group contributes its
   triangle count. The frame-slot fence allows feedback to reach the CPU
   without waiting for a new GPU submission.
2. The render thread prioritizes heavier pages with a 25% preference for
   residents, protects recent hits for up to four frames against jitter
   and evicts the oldest unprotected slots. A frame can upload at most
   16 pages (1 MiB). Reads, staging and GPU copies are bounded independently.
3. The pool shares one device index buffer across frames. Each fence slot
   owns its own staging buffer, page table and feedback. Graphics-queue
   barriers order prior index reads before replacement and copies before
   new index reads. G-buffer and motion passes use the same indirect list.
4. On a miss the GPU walks past absent levels and draws the best available
   finer cut, up to the original leaves. A fast turn can temporarily increase
   triangle count. A small pool may keep some groups at full detail.
   **Requested / missing pages** counts unique pages. **Fallback groups**
   counts preferred visible groups with absent indices. Feedback and upload
   counters are asynchronous and can describe different frames.

The design draws on [geometry streaming feedback](https://dev.epicgames.com/community/learning/tutorials/9m9YE/unreal-engine-how-nanite-streaming-works-cpu-gpu-performance-trade-offs)
and [Vulkan synchronization examples](https://docs.vulkan.org/guide/latest/synchronization_examples.html).
For regression checks run the meshlet, cluster LOD, cluster page source,
occlusion GPU, shadow caster and anti-aliasing integration scripts under
`Tests/Rendering` after a Release build. The generic project test covers
setting validation and round trips.

## Import and ownership

- A static default-layer import with at least 512 parts and 500,000 triangles
  including instances triggers the build. Preview alone, skinned or animated
  assets and dynamic imports skip it. Source assets stay unchanged.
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
  The first static load builds synchronously, with event polling.

## Disk cache

The first eligible import saves its tree, cell bounds, part indices and
proxy vertex/index streams under `Intermediate/HlodCache/<path-hash>.hlod`.
The cache sits next to `Intermediate/ThumbnailCache` in the engine's working
directory. Each canonical source path has one entry. Regenerating a model
replaces its entry through a temporary file in the same directory.
A read-only cache or a failed write still allows rendering
from the newly generated data.

On the next load the engine checks source size and modification time, the
format and builder versions, and a hash of the decoded build inputs. Those
include instance transforms, vertex and index streams, bounds, material
assignments and eligibility flags. This also catches geometry edits to
external glTF buffers when the main file's timestamp stays the same.
Checks happen when loading an asset. Already resident instances keep sharing
their existing resources until the asset is loaded again.

The binary format stores asset-local indices. Cache hits still decode the
source for the original meshes and physics, then upload proxies through the
same paged GPU allocator. They skip partitioning and mesh simplification.
The renderer logs `[HLOD] built`, `[HLOD] hit` or `[HLOD] uncached` with
lookup, build and write times. File length, checksum, topology, mesh streams
and index ranges are validated before upload. Stale or damaged entries are
rebuilt automatically. Clearing this generated directory between sessions
is safe. The next eligible load recreates the entries.

Increment `kHlodBuildVersion` in `HlodBuilder.hpp` when changing proxy
generation. Increment `FormatVersion` in `HlodCache.cpp` for binary layout
changes. The per-view pixel threshold does not affect cached geometry.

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
When a portal is visible, each cell uses its nearest distance to the main,
exit and visible nested cameras and the largest focal scale among them.
The cameras and their shadows share this selection. Each portal view culls
to the projected aperture with a filter margin. Physics, picking, scene
persistence and the entity hierarchy always operate on the original parts.

## Regression coverage

- `Tests/Rendering/run-hlod-cache-tests.ps1` compares the generated tree
  and mesh streams to a disk hit and exercises invalidation, damage recovery,
  Unicode paths, same-name models and an unwritable cache.
- `Tests/Rendering/run-shadow-caster-tests.ps1` checks simplification, zoom,
  hierarchy, hysteresis, edited members, reused IDs, caster visibility and
  weak ownership.
- `Tests/Project/run-generic-play-integration-tests.ps1` checks Vulkan proxy
  allocation, sharing, slot reuse and release.
- `Tests/Project/run-generic-project-tests.ps1` checks defaults, invalid
  settings and scene round trips.

## BackToLeeds disk cache benchmark, 2026-12-15

At the time of this benchmark, the second Bikers scene (`level2`, `Scenes/BackToLeeds.scene.json`) used
`Leeds-Detail-TreeLOD-PBR-Repaired.glb` (839,922,800 bytes). The x64 Release
harness used the editor's scene-selection validation, Bikers scene, Vulkan
renderer and first presentation. It kept the same scene, model, shaders and
Bikers settings across versions, including the same skybox setting. Each
sample ran in a new process with the OS file cache left intact.

| Path | Samples | HLOD processing | Loading level → Ready | Scene selection → first frame |
| --- | ---: | ---: | ---: | ---: |
| Original, rebuild every load | 3 | 2.468 s | 28.821 s | 35.051 s |
| First import with disk cache | 1 | 2.494 s | 26.247 s | 33.475 s |
| Disk cache hit | 3 | 0.509 s | 26.805 s | 33.046 s |

Cache hits reduced median HLOD processing by 1.958 s (79.4%) and median
level loading by 2.016 s (7.0%). Each column reports its own median.
Run order was first build, hit, original,
original, hit, hit, original. The first build took 70 ms to fingerprint and
check the cache, 2,113 ms to build, and 310 ms to write. The cache occupied
305.7 MiB (320,596,020 bytes). Each hit performed zero builds and left the
cache modification time unchanged. All seven loads produced the same tree
fingerprint, 642 cells, 248 roots, 5,689 proxies, 17,544 scene entities
and 17,541 physics bodies.

HLOD time covers construction or cache lookup, validation and any writes.
Level loading also includes source import, GPU uploads, ECS and physics.
The selection interval includes the resource preflight that decodes the
source once before level loading. It excludes unloading an old level and
restarting the editor. An independent editor started during the third
sample. Background activity and driver initialization affect total times,
especially the single first build. All samples are included.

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
