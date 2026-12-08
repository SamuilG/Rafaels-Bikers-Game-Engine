# Runtime Frame Graph

Open **Window > Frame Graph** in the editor. The panel captures the last
graphics frame for the active Scene or Game viewport. When timestamps are
supported, the panel publishes a completed frame together with its own GPU
results, normally a few frames after recording. A changed path can temporarily
show its pending snapshot while that exact frame's queries complete.
When Frame Graph shares the viewport dock, selecting its tab retains the last
Scene/Game camera and render mode instead of silently switching camera routes.
The frame caption identifies a hidden source viewport. A frozen capture keeps
its original source caption and conditional-pass statuses.

- **Graph** displays blue Pass nodes and orange RT content versions. A write
  creates a new `vN` of the same physical image; reads connect to the version
  they actually consume. This keeps reused shadow maps, Portal scratch images
  and in-place overlays understandable without cyclic resource nodes.
- Use the wheel to zoom at the cursor and middle-drag to pan. **Fit graph**
  frames the complete graph. Click a Pass or RT for its access list, versions,
  format, dimensions, sample count, image identity and first/last use.
  **Focus selection** centers a selected item at a readable zoom level.
- **RT lifetime** shows execution-ordered Pass columns and physical RT rows.
  Blue cells read, orange cells write and purple cells load and write. The gray
  interval connects an RT's first and last use in this frame; it is not an
  allocation/free interval. Hover a cell or Pass header for details.
- **Render targets** lists metadata and nominal image sizes. **Unused RTs**
  includes registered targets skipped by the current path. Search filters this
  list and the lifetime rows, and dims nonmatching graph nodes.
- **GPU timings** keeps Passes in execution order. Enable **Sort by GPU average**
  to rank them by average GPU time. The table also shows captured and peak times,
  frame share and sample count. Selecting a row opens its RT
  details. Pass nodes and the detail pane also display GPU time. Histories keep
  up to 120 completed samples with the same path/settings/Pass layout.
  The comparison table retains the latest Forward and Deferred windows; a
  percentage is shown only after 30 samples each with matching rendering settings
  and an unchanged scene/camera. Target size, MSAA, TAA and light count are shown.
- Live display updates once per second. GPU sampling continues on every captured
  frame, and the tables, summary, graph nodes and details show one consistent
  snapshot. Drag the lower-right corner of a table or RT list to resize that area.
  Drag a divider in a table header to resize a column.
- **Ordering edges** adds write-after-read and write-after-write constraints.
  Horizontal placement reflects dependency depth; Pass numbers retain actual
  command recording order. It does not indicate concurrent GPU execution.
- **Freeze capture** retains a value-only snapshot while the scene continues.
  It remains safe across resizing and AA resource recreation. Unfreeze to
  capture again. A pending frozen frame may receive its own completed queries
  once; it never receives another frame's timings. Invalidated pending queries
  show N/A. Capturing is disabled while the panel or editor is closed, except
  when explicitly enabled by the benchmark API.

The capture includes directional/spot shadow layers, recursive Portal views,
Forward MRT, the shared MSAA scratch attachments and fixed-function resolves,
SSR/SSAO (including their clear-only disabled paths), Bloom, Composite, TAA
motion/history initialization/resolve/copy, overlays, viewport output, UI and
presentation. Geometry and buffer diagnostic early-outs record their actual
paths. TAA histories retain their previous-frame origin. MSAA resolve is part
of the MRT rendering instance, so its scratch and resolved images belong to
the same Pass. Particle/debug stages are logical stages within rendering
instances and can contain no draws.

Portal status rows explain conditional branches even when they have no recorded
Pass: not deployed/configured, disabled by the current diagnostic view, culled
(outside the view or back-facing), or missing render resources. Active rows
report the number of recorded Portal view passes, including recursion.
The graph contains executed passes; these status rows do not create fake
execution nodes. **Unused RTs** can reveal allocated Portal targets in a frame
where no Portal view rendered.

In the Bike example, Portals are deployed dynamically by the `DEPLOY` action
(default keyboard binding: **R**) after the game's checkpoint and speed
conditions are met. Starting or playing that project alone does not imply that
its Portal branch executes every frame.

`FrameGraph::Compile()` derives content versions, RAW/WAR/WAW constraints,
per-frame use intervals and unwritten-read diagnostics from access declarations
at recording sites. The graph currently serves inspection and validation of
the existing graphics command stream: it does not schedule passes, allocate or
alias images or generate Vulkan barriers. Its GPU profiler writes sequential
completion checkpoints when recording each logical Pass, including barriers and
device-side stalls before the next checkpoint. Values are execution intervals,
not isolated shader costs or a claim of concurrent Pass execution. Presentation
is a host operation and shows N/A. Unsupported/unavailable queries and Passes
beyond the query capacity also show N/A rather than zero.
Its scope is render targets in the frame; uploaded model textures, IBL baking,
thumbnail jobs, buffers and arbitrary texture descriptors used by ImGui are
outside this capture. The displayed memory total counts used engine images
once (array layers separately), excludes the external swapchain, and estimates
uncompressed texel bytes without allocation padding, tiling or heap overhead.

## Verification

```powershell
Tests/Rendering/run-frame-graph-tests.ps1
Tests/Rendering/run-frame-graph-profiling-tests.ps1
Tests/Rendering/run-gpu-pass-timer-tests.ps1
Tests/Rendering/run-frame-graph-ui-tests.ps1
Tests/Rendering/run-anti-aliasing-integration-tests.ps1
```

The CPU suite covers physical image identity, independent array layers,
content versions, all three ordering hazards, read/write accesses, imported
history, presentation, intervals, memory estimates, repeat compilation,
snapshot isolation and invalid/unwritten uses.

The standalone UI suite exercises the production panel's four tabs, selection,
empty and reset states with a graph fixture. It software-rasterizes actual ImGui
draw data to PNGs under `Intermediate/Diagnostics/frame-graph-ui` for layout
review; those fixture images are not captures of the running game.

GPU queries are reset per in-flight command-buffer slot and consumed only after
the existing slot fence completes, without a query WAIT flag or an additional
GPU wait. Recording callbacks are stripped from copies and detached before a
snapshot is published. Freeze and resize never retain query-pool ownership.
See [timing and benchmarking](Performance.md) for measurement scope.

The Vulkan integration suite opens the actual panel and verifies captured
paths for MSAA 1x/2x/4x/8x and TAA, diagnostics, a Portal, resizing, camera cuts,
freezing through a resize and resumed capture, also after mounting an older
project's asset directory. It checks presentation and graph validation.
It also docks Frame Graph with the viewport tabs and checks that Game camera
Portal passes remain present when both viewport canvases are hidden. Separate
checks cover configured-but-culled, diagnostic-disabled and undeployed statuses.
The standalone editor layout suite tests the same tab switch with real ImGui
docking for both Game and Scene cameras.
