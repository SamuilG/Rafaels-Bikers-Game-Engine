# PBR rendering

The default material combines Disney diffuse, isotropic GGX specular,
height-correlated Smith visibility and Schlick Fresnel. Static meshes, skinned
meshes, portal views and model thumbnails share the material sampler in
`pbr_fragment.glsl`. See [Phase 1 material instances and visual changes](PBR-MaterialInstances.md)
for the Inspector workflow, glTF import policy and regression cases. The
[material guide and GPU comparisons](PBR-Stages.md) cover all four stages,
the layered G-buffer format and the transparent refraction pass.

Imported glTF materials use their authored factors by default. An absent
emissive map samples white so that the emissive factor and strength still
work. An omitted emissive factor is black. An authored entity override takes
precedence until it is cleared in the Inspector. Procedural meshes retain
the legacy defaults. Shared draws use an aligned range of the model's
immutable uniform buffer. See MaterialUniform.hpp for the binding layout.
The RGB dielectric reflectance is `clamp(((ior-1)/(ior+1))² * tint, 0, 1)`.
Scale both that reflectance and the grazing endpoint by specular weight before
mixing with the conductor endpoints (base color and 1) using metallic.

## Rigid draw submission

Large static imports can replace distant geometry with [spatial HLOD](SpatialHlod.md)
before frustum culling and draw submission. The HLOD and instancing switches are independent.

`Render Settings → Visibility & detail → GPU Instancing + Indirect Draw`
is enabled by default and saved with the scene. The CPU builds indexed indirect
commands from visible rigid objects. The main Forward and Deferred passes and
dirty main directional cascades consume these commands. Each compatible run
of at least 16 objects is grouped by resolved material and mesh. One indexed
command can draw many transforms. Commands sharing a material and geometry
page use one Vulkan call, split at the device's maximum indirect draw count.
Diagnostics shows API calls, commands and instances for these indirect passes
only. Direct draws, including UI, are excluded from these counters.

Grouping changes the order of opaque draws. At equal depth a different surface
can win. Disable the setting for scenes relying on the original order. The
renderer also uses direct draws when the device lacks multi-draw indirect or
indirect first-instance support, or the corresponding shader is missing.
Blended, skinned, per-object clipping and fade draws keep their own paths.
Portal views, diagnostic modes and motion vectors use mesh-local offsets.

Assets with at least 32 meshes can share position, UV, normal and index buffers
in pages of up to 128 MiB. Mesh indices stay local. Skin attributes have their
own streams. One slot per page owns each allocation. All slices retire with
the asset after the last submission completes. Each in-flight frame has a
separate mapped transform and command stream reused after its fence signals.

## 1. Direct lighting

Directional entities use an affine transform and a local ray-travel direction.
The same normalized world direction supplies both their direct lighting vector
and the primary light's cascade matrices. Primary selection is explicit, with
MainSun/stable-entity fallback, and is retained in the 16-light GPU budget.
Only that directional light samples the cascade shadows; other directional
lights remain independent illumination sources. Scene and portal cameras share
the light/settings and fit their own cascades. Shadow distance/splits, receiver
bias, filtering, blending, strength, raster bias and depth padding are editable
entity data and are persisted in both scene documents and native snapshots.

All shadow views start from the same caster list, collected before camera
culling. Entity and ancestor visibility and non-casting layers still apply.
Portal clones never cast duplicate shadows. Each main directional cascade tests
rigid bounds against the light frustum and the camera slice swept towards the
sun. This retains offscreen casters that can shadow visible receivers. The
slice includes cascade blending, projection jitter and PCF neighbours. Missing
bounds pass through. Portal and spotlight views keep their own light frusta.

The main view recomputes membership per cascade each frame. A layer can be
sampled directly from the previous frame if its light matrix, raster bias,
light identity, model upload revision and ordered rigid depth draws match.
Frame Graph marks these layers as imported. Replacing the image or disabling
shadows invalidates the history. Portal writes to the shared array force a
main redraw. Skinned draws use the uploaded bone slices and prevent main
layer reuse while active.

`Assets/Shaders/pbr_common.glsl` supplies GGX and Smith functions shared by
runtime shading and IBL baking. Material roughness is perceptual roughness:
`alpha = max(roughness * roughness, 0.001)`. The GGX distribution squares alpha
internally. The Smith function already includes `G / (4 NoL NoV)`; the runtime
does not divide by this factor a second time.

The metallic/roughness texture stores perceptual roughness in green and
metallic in blue. Roughness is bounded to 0.02–1 and metallic to 0–1.
Specular antialiasing combines variance from the length of the sampled normal
before normalization with screen-space shading-normal derivatives. The squared
GGX alpha correction ramps up as the pixel footprint grows from half a texel
to one texel. Its limit tracks material roughness to preserve the HDR peak of
polished surfaces for Bloom. Forward and the G-buffer use the same filtered
roughness for direct lighting and environment reflections. Directional, point
and spot lights retain their shadows and per-light specular multiplier.

Compared with the old Beckmann distribution and Cook–Torrance geometry factor,
GGX produces a longer highlight tail. Roughness controls the lobe width and
the environment reflection blur consistently.

## 2. Environment lighting

`Ibl.cpp` runs a one-time graphics-queue bake after the background cubemap is
loaded. It creates these linear RGBA16F textures:

| Resource | Default size | Purpose |
| --- | --- | --- |
| GGX-prefiltered cubemap | 128² × 6, 8 mip levels | Environment reflection at different roughness values |
| Diffuse cubemap | 32² × 6 | Cosine convolution storing irradiance / pi |
| DFG lookup table | 128² | Matching GGX/Smith/Schlick integration, indexed by NoV and roughness |

`IblBakeSettings` controls dimensions and sample counts. The defaults use 512
samples for the cubemap convolutions and 1024 for the DFG integral. Baking adds
startup work and approximately 1.2 MiB of texture storage, without a per-frame
convolution or dependence on the swapchain size. Resizing retains the textures
and updates scene descriptors.

Scene descriptor set 0 uses bindings 0–4 for scene UBO, shadow map, prefiltered
environment, diffuse environment and DFG lookup respectively. Background skybox
rendering retains its separate source cubemap and descriptor set.

Runtime specular IBL uses the split-sum approximation:

```text
lod      = roughness * (prefilterMipCount - 1)
specular = prefilteredEnvironment(R, lod) * (F0 * DFG.x + F90 * DFG.y)
```

The former roughness fade, nonmetal reflection multiplier and black-environment
fallback are removed. Rough materials receive blurred reflections; nonmetal
reflection strength follows Fresnel instead of an arbitrary attenuation.

An approximate multiple-scattering compensation scales direct and indirect
specular by `1 + F0 * (1 / E - 1)`, where `E = DFG.x + DFG.y`. This restores the
missing single-scattering energy for a white conductor under a uniform white
environment, including rough and grazing views. It is an approximation, not a
complete layered Disney BSDF or a full multiple-scattering simulation.

The current source remains the project's sRGB PNG skybox, decoded to linear
when sampled. Baking cannot recover HDR radiance absent from that source.
Source samples use LOD 0 because that cubemap currently has one mip level;
convolution noise for very small bright features can be reduced with higher
sample counts. Clear coat reuses the GGX prefilter with its own normal and
roughness. Anisotropic materials approximate the elongated environment lobe
with three taps. HDR source loading and offline bake caching remain separate.

## 3. HDR and display output

Scene and portal colors remain linear HDR. SSAO, SSR, Bloom and exposure precede
the single ACES-style fitted tone curve in `composite.frag`. Final sRGB targets
receive linear values for hardware encoding; UNORM presentation receives
explicit sRGB encoding. The editor's neutral backdrop keeps its authored color.
The composite pipeline declares RGBA16F color and D32 depth to match its actual
offscreen render attachments, independently of the swapchain's color format.
Existing SSAO multiplication and SSR mixing are retained; this change does not
make SSR a full BRDF-weighted reflection solution.

Default exposure is 4.5. Render Settings exposes exposure under Tone Mapping / ACES.
Render Settings also exposes an Environment / IBL section with overall intensity
(0–4), separate diffuse/specular IBL strengths (0–4), RGB tint, saturation (0–2)
and rotation around world up (−180° to 180°). Overall intensity, tint, saturation
and rotation affect both the visible sky and material environment lighting;
diffuse/specular strengths affect surfaces only. These are runtime parameters:
editing them updates the next frame without rebaking the environment maps.
A scene IBL override is shown explicitly, with an opt-in debugging checkbox to
use the user's IBL switch instead. Reset environment enables IBL and restores the
default total, diffuse and specular strengths of 1.0, 0.42 and 0.12, respectively,
with neutral tint, saturation of 1.0 and zero rotation.

The Tone Mapping / ACES section provides an ACES switch, exposure (0.01–8), and
an expandable five-coefficient curve editor. Its curve is
`x*(A*x+B)/(x*(C*x+D)+E)` with defaults `(2.51, 0.03, 2.43, 0.59, 0.14)`.
Disabling ACES preserves exposure and display encoding, with HDR values clipped
to the SDR display range. A denominator guard keeps extreme edits finite.
Reset tone mapping restores the default curve, enables ACES and sets exposure to 4.5.

### Eye Adaptation

Select **Enable Eye Adaptation** under **Tone Mapping / ACES** to meter
the active viewport. The setting defaults to off. The manual **Exposure** value
is the starting gain and anchors the automatic range. The default −4 to +4 EV
range permits gains from 1/16 to 16 times the manual gain. The panel shows
the measured linear luminance, target gain and current gain.

The meter samples 96×54 points in linear HDR after scene lighting and any HDR
TAA or DLSS, before Bloom, tone mapping, and display overlays. It includes the
Game sky and skips uncovered editor backdrop pixels and Portal interiors.
It builds a histogram in log luminance, using the center 80% by default
(10th to 90th percentile). The target gain maps the metered luminance to
0.18 before tone mapping. Exposure compensation offsets the target in stops.
The histogram and percentile controls follow established automatic-exposure
practice. [Epic's eye adaptation documentation](https://dev.epicgames.com/documentation/unreal-engine/auto-exposure-in-unreal-engine)

The default bright-scene and dark-scene speeds are 3.0 and 1.5 stops per second.
Exposure advances at the selected speed away from the target and eases in
exponentially over the final stop. GPU readback uses the existing per-frame fence.
Scene changes, Scene/Game viewport transitions and leaving automatic mode clear
the previous measurements. Camera movement and Portal traversal in the same
view adapt continuously. Buffer diagnostics bypass exposure. The SSGI-only view
uses manual exposure. **Reset Eye Adaptation** restores the automatic-exposure
settings and turns the feature off.

### Viewport presentation

Diagnostic view modes bypass these effects and disable their controls. The neutral
Scene backdrop retains its authored color; the Game sky receives the environment
controls. Portal and recursive views inherit the main scene's environment settings
and receive tone mapping at final composite only. Thumbnail caches keep their
independent default lighting/display settings. Settings are session preferences
and are not written into scene assets. They survive scene reload and Play/Stop;
restarting the application restores defaults.

Scene uniforms append 32 bytes of environment parameters and 32 bytes of
directional shadow parameters after the unchanged 1568-byte camera/light/clip
prefix (1632 bytes total); composite push constants are
48 bytes. Both application configurations must match these shader interfaces.
The skybox pipeline matches the scene's three RGBA16F color attachments and D32
depth attachment. Only scene color is writable; the scene mask and normals retain
their contents when the skybox fills background pixels.
The skybox's dedicated descriptor layout exposes scene UBO binding 0 to both
vertex and fragment stages: camera matrices and environment parameters share
that buffer. The GPU suite uses this production binding definition and its
separate two-binding skybox set/pipeline layout, rather than the material layout.
Portal surfaces keep HDR radiance until this same composite pass. A new Play
scene creates its own portal mesh on first use; portal texture descriptors use
the renderer's persistent pool so scene material-pool exchanges cannot invalidate
them. Portal visibility follows the active viewport's render mode, including
the Game viewport when the Scene viewport uses a diagnostic mode.

Punctual GGX peaks at very low roughness can exceed the finite range of RGBA16F.
The scene shader bounds stored radiance to 65504 before Bloom extraction, avoiding
infinities while retaining the attachment's usable HDR range.

### Bloom

Render Settings → Post-processing applies these controls in the next frame.

| Control | Default | Effect |
| --- | --- | --- |
| Enable Bloom | On | Schedules the filter chain when Strength is positive |
| Bloom Strength | 3.63 | Scales the filtered halo added to the scene |
| Bloom Threshold | 0.37 | Sets the scene-linear highlight threshold using the brightest RGB channel |
| Bloom Soft Knee | 0.84 | Sets the width of the transition as a fraction of the threshold |
| Bloom Spread | 0.87 | Gives progressively coarser levels more weight as it increases |
| Bloom HDR Clamp | 5.0 | Limits the peak channel of each extracted sample before filtering |

Reset Bloom restores these controls together. Exposure is applied after Bloom
is added, so changing it keeps the selection of Bloom sources stable. Source
RGB channels receive the same scale to preserve highlight color. The initial
half-resolution prefilter reduces the weight of isolated bright samples, and
normalized downsampling and reconstruction blend up to five levels. The
normalization keeps the gain of a flat highlight consistent as Spread or the
number of levels changes. The filter hierarchy follows the approach described
in [Next Generation Post Processing](https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/).

Forward uses the SSAO and SSR inputs that reach its composite. Deferred
prefilters scene HDR after screen-space lighting, transparency and built-in
TAA. DLSS Quality and DLAA prefilter the scene HDR that feeds NGX to retain
narrow highlights. Both modes reproject the Bloom seed at half the input
resolution before building the pyramid. A 3×3 search around the jittered
sample tracks the nearest surface as thin lights cross prefilter block edges.
Each history tap must agree with that surface's depth. Portal coverage or
conflicting foreground and center motion prevents history reuse. A camera
cut, viewport resize, or render settings change resets the history.

The scene mask controls which foreground and Portal samples seed Bloom. The
resulting halo can extend past a foreground silhouette. Frame Graph shows the
source, `Bloom temporal resolve`, and the filter passes. Turning off Bloom
or setting its strength to zero skips the chain, as do buffer diagnostics and
SSGI's **Show SSGI only** view.

Model thumbnails bypass the composite pass. Fragment specialization constant 0
enables tone mapping and sRGB encoding for their RGBA8 UNORM output. Their cache
version is `thumb_v3_512_ggx`, and their point light now has a valid range and
specular multiplier. Old thumbnails are regenerated on demand.

## Validation

The application configurations share `Assets/Shaders/spirv`. Rebuild both Debug
and Release when changing the shader/descriptor interface. An old executable
with the three-binding scene layout cannot bind the new irradiance/DFG resources
required by the five-binding shader. Use `Bin/Debug-x64` or `Bin/Release-x64`
Editor/Demo; the historical `Bin/Engine.exe` is not a current build target.

Run from the repository root:

```powershell
Tests/Rendering/run-pbr-gpu-tests.ps1
Tests/Rendering/run-view-mode-gpu-tests.ps1
Tests/Rendering/run-shadow-caster-tests.ps1 # build Release x64 first
```

The PBR suite calls the production baker and runs the production PBR vertex /
fragment and composite shaders on a headless Vulkan graphics queue. It checks
constant-radiance preservation at every mip/face, diffuse normalization, bounded
DFG values, face identity, rough reflection broadening, the white-furnace test,
direct GGX tails, finite sharp highlights and Bloom filtering, per-light specular
controls, HDR output, thumbnail display conversion, portal HDR copying and
near-plane coverage, skybox HDR output / auxiliary-buffer preservation / depth
occlusion with the production attachment configuration, neutral midtone brightness in both presentation paths,
live IBL gains/tint/saturation/rotation, editable ACES coefficients and bypass,
exposure order and editor
backdrop output. These are controlled GPU readbacks, not full-scene screenshots
or an interactive engine acceptance test.

The suite also loads the actual `StandardCubeMap.png` as an sRGB cubemap using
the production cross-face mapping and default bake resolutions. It verifies
nonblack irradiance in every direction and renders metal/nonmetal controls with
no direct lights: IBL enabled produces environment illumination and disabled
produces zero. This catches problems hidden by the synthetic white-environment
tests, including source loading, format decoding and toggle behavior.

Compiler logs and results stay in `Intermediate/Diagnostics/pbr-gpu`. Validation
layers are enabled when available; an unavailable layer is reported explicitly.
The suite and existing view-mode GPU regressions passed on an NVIDIA GeForce RTX
2060 SUPER. This environment did not expose the Khronos validation layer.

The directional-lighting tests cover receiver-to-light rays, blend bands and
filter padding. The Vulkan integration suite checks layer reuse under TAA and
invalidation by camera, sun, caster, resolution and portal changes.
The caster regression exercises real ECS extraction with offscreen casters,
independent main/portal frusta, inherited visibility, non-casting layers, transformed mesh bounds,
bone slices and unchanged camera statistics. The view-mode GPU suite also renders
an offscreen caster with the production depth shaders: the old culled list loses
the shadow, and the separate caster list matches culling-disabled pixels exactly.

For scene comparison, inspect the same metal and nonmetal materials at roughness
0.1, 0.5 and 0.9, including grazing views. Check softened environment detail on
rough metal, broad highlight tails, emissive Bloom, portal rendering, model
thumbnails and scene/game viewport resizing. Lighting and exposure may need
artistic retuning because the previous double tone mapping and IBL attenuation
are no longer present.
