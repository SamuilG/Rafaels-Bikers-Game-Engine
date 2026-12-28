# DDGI phase 1 · World-space ray queries

The same geometry supports [DDGI](DDGI.md), [per-pixel RTGI](Rtgi.md),
[single-bounce reflections](RayReflections.md) and [sun contact shadows](ContactShadows.md).

Use **Render Settings → Ray Query diagnostics → Ray view** with **Default** shading.
The selection is temporary and starts at **Off**. The controls are disabled when
the device cannot run the queries. The debug pass runs after the regular scene
and before the editor UI. Turning it off restores the normal viewport.
The SSGI, SSR and lighting settings are independent of this diagnostic.

| View | How to read it |
| --- | --- |
| Hit distance | Yellow near the camera, blue far away, dark pixels on misses. The logarithmic ramp starts at the near plane and reaches blue at 127 world units. |
| Geometric normals | RGB encodes world-space triangle normals from −1 to +1, using the original index winding. |
| Instance IDs | A stable color per entity ID during this session. |
| Panorama | Equirectangular world normals from the camera position. The center points along −Z and the top points along +Y. Turning in place should leave the image unchanged. |

## Geometry and cost

- The renderer uses the rigid candidates before frustum culling and HLOD selection.
  A mesh upload generation identifies each bottom-level acceleration structure (BLAS).
  Reusing a released mesh slot cannot alias the previous upload. A top-level
  acceleration structure (TLAS) holds one instance per eligible render batch.
  Camera movement and changing between active views reuse the structures.
  The rigid snapshot records changed slots while comparing live entity data.
  For transform-only updates the renderer patches those matrices in the CPU
  instance array and uploads a private copy for the new TLAS. In-flight frames
  share the immutable BLAS lookup and mesh buffer. Material overrides update
  the DDGI hit table independently. Changes to mesh uploads, visibility, slot
  order or eligibility and gaps in the snapshot sequence trigger a full refresh.
- [Skinned reflections](RayReflections.md), [sun contact shadows](ContactShadows.md),
  [DDGI](DDGI.md) and [variance-guided RTGI](Rtgi.md) can independently request the same animated instance
  range after the rigid prefix. Each pose uses private, updatable
  BLAS storage per frame slot. The instance indices match the corresponding
  mesh and reflection material records. Visibility bits `0x01` (rigid) and
  `0x02` (skinned) select geometry for reflections, hit-point occlusion and
  diagnostics. Reflections and RTGI use `0x01` when their own skin switch is off and
  `0x03` when animated hits are enabled. Classic RTGI always uses the rigid prefix.
  The occlusion-only path accepts animated hits before looking up surface materials.
  Sun contact rays use separate solid
  caster bits `0x04` (rigid) and `0x08` (skinned), with `0x10` and `0x20`
  for textured cutout casters. Opacity or caster changes update the instance
  masks without rebuilding triangle geometry. DDGI always fits and places
  probes against `0x01`. Its light visibility rays can add animated casters,
  and its primary rays can add `0x02` when character bounce is enabled.
  The diagnostic view pauses lighting but keeps geometry requested by
  skinned reflections or skinned DDGI. It can therefore show an independently
  enabled DDGI rider even with reflections disabled.
- Diagnostic rays treat meshes as two-sided, solid triangles by default.
  Shared RT alpha test also applies to this view. Portal clones and procedural surfaces outside the mesh streams
  are excluded. The diagnostic range is 5,000 world units.
- Vulkan Ray Query, acceleration structures, buffer device addresses and a graphics
  queue with compute support are required. Compatible devices register mesh buffer
  addresses during upload. The first active frame creates the pipelines and builds
  the acceleration structures. Build and trace work stops when DDGI, ray-traced
  reflections, contact shadows and diagnostics are all off. In-flight frames release their references after the corresponding fences.
- Independent BLAS builds use disjoint, aligned scratch ranges. Each build
  call handles up to 256 meshes within a 16 MiB scratch budget. A single
  larger build gets the space it needs. A barrier protects scratch reuse
  between batches. The TLAS builds separately after the final BLAS batch.
- **AS memory** counts the current TLAS and cached BLAS storage only. Additional
  allocations include build scratch, instance data, descriptors and a packed
  four-byte output per viewport pixel per frame slot. The frame graph reports
  **Ray Query build BLAS**, **Ray Query build TLAS**, **Ray Query trace** and
  **Ray Query display** separately. Trace measures one primary ray per pixel.
  Animated scenes also report **Ray Query skinning** and **Ray Query build
  skinned BLAS**. The **Dynamic RT** counter in either panel tracks
  animated allocations across active frame slots. It overlaps AS memory,
  so these counters should not be added together.

### Animated instance uploads

Every animated frame slot has its own TLAS inputs. A [page tracker](../Source/Runtime/Renderer/RenderUtilities/RayInstanceUpdates.hpp)
records the last change to each group of 64 rigid instances. When a slot
returns, it receives all pages changed since its previous use plus the
animated suffix. A new layout, a new buffer or more than eight disjoint
page runs cause a full upload. Both transforms and caster flags participate.
**TLAS upload** shows the bytes written this frame alongside the full
instance table size. The counter excludes vertex skinning and AS storage.

At 16,384 rigid instances or more, **Refit TLAS** also enables page tracking
and in-place updates for [rigid-only worlds](../Source/Runtime/Renderer/RenderUtilities/RayQueryScene.cpp).
A slot must have completed its fence, own its TLAS exclusively and retain
the same mesh table. A change in instance layout (e.g. collecting an item)
requires a new build in each active slot. Static frames can share the last
world without uploading or submitting a job. Disabling refit or failing to
allocate the updatable TLAS falls back to a full build for moving objects.
Smaller rigid-only worlds keep the previous policy.

Large animated TLAS and large updatable rigid TLAS get dedicated
device-preferred storage. The instance inputs still use mapped memory.
The material uploader also [packs redundant channels](../Source/Runtime/Rhi/TexturePacking.hpp)
into R8 or RG8 when sampling, filtering and mip generation are supported.
It checks every source pixel, preserves dimensions and color space, and
reconstructs repeated or zero/one channels with an image-view swizzle.
CPU alpha and probe maps are captured before packing.

When the rigid list reaches 16,384 instances, newly built rigid BLAS use
the [Vulkan low-memory build hint](https://docs.vulkan.org/refpages/latest/refpages/source/VkBuildAccelerationStructureFlagBitsKHR.html)
alongside the existing fast-trace preference. This gives more room to the
frame buffers and animated geometry on crowded maps. Cache hits reuse the
original BLAS. This policy leaves all triangles, instance IDs and material
bindings intact. Savings and traversal costs depend on the driver. The
operating system can still evict allocations under pressure.

## Shared RT alpha test

Enable **Rendering path → Shared RT alpha test** to use the same
[visibility test](../Assets/Shaders/ray_cutout.glsl) for DDGI placement,
primary and secondary rays, emitter visibility, reflected rays and their
shadows, sun contacts and diagnostic rays. The option defaults to off.
The separate textured-reflection option is retained when shared testing is off.
Rasterized shadows, material blending and refraction keep their existing paths.

The TLAS identifies MASK instances. Solid triangles remain opaque to
hardware traversal, even when two instances share a BLAS. For a candidate
triangle the shader interpolates UVs from the actual hit and compares
base-color alpha times the instance factor with the material cutoff. Rejected
hits let the same query continue to the next layer. The same linear repeat
sampler applies to every ray type, at a fixed resolution. Subpixel silhouettes
can differ from raster mip selection.

On Ray Query devices the asset loader retains one CPU alpha plane per used
mask texture, capped at 1,024 pixels per axis. Enabling the feature uploads
packed 8-bit planes and a 32-byte record per TLAS instance when needed.
The active table has a 32 MiB cap including the planes. Pose-only changes
reuse the table. Previous submissions retain their resources until the
corresponding fence completes. If creation fails the editor reports the
reason and the ray passes keep their original visibility rules.

## Sponza integration test

Generate the projects with `premake5.exe vs2026`, build **Editor** in Release x64
including shaders, and run the following from the repository root on a supported GPU.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Tests/Rendering/run-ray-query-integration-tests.ps1
```

The test loads levels 1 and 3 of `Projects/Sponza/Sponza.steerproj` in the same
renderer. It compares the distance view to independently reconstructed D32 raster
depth, checks camera rotation against the fixed panorama and toggles the Color Room
ceiling in memory. It then uploads three copies of the 14 Color Room meshes to
trigger the shared-page path and compares the last 14 slices with the original
normal and panorama images. A second process sets `STEER_DISABLE_RAY_QUERY=1` to exercise
fallback with SSGI enabled. Images and logs go to
`Intermediate/Diagnostics/ray-query-integration/`. Scene files are left untouched.
