# DDGI phase 1 · World-space ray queries

The same geometry supports [DDGI](DDGI.md), [single-bounce reflections](RayReflections.md)
and [sun contact shadows](ContactShadows.md).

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
- [Skinned reflections](RayReflections.md) and skinned sun contact shadows can
  independently request the same animated instance range after the rigid prefix. Each pose uses private, updatable
  BLAS storage per frame slot. The instance indices match the corresponding
  mesh and reflection material records. Visibility bits `0x01` (rigid) and
  `0x02` (skinned) select geometry for reflections, hit-point occlusion and
  diagnostics. Reflections use `0x01` when their own skin switch is off and
  `0x03` when animated hits are enabled. Sun contact rays use separate solid
  caster bits `0x04` (rigid) and `0x08` (skinned). Opacity or caster changes
  update the instance masks without rebuilding triangle geometry.
  DDGI uses `0x01` and tracks the rigid scene revision, so pose changes alone
  leave probe placement intact.
  A diagnostic by itself does not request animated geometry.
- Diagnostic rays treat meshes as two-sided, solid triangles, including
  alpha masks. Portal clones and procedural surfaces outside the mesh streams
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
