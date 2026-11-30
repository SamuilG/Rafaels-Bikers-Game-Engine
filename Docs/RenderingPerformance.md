# Forward / Deferred GPU comparison — 2026-11-30

The current evidence favors keeping both paths, using Deferred for heavier light
workloads, and optimizing SSAO and recursive Portal shadow/geometry work before
prioritizing Tile/Cluster or Deferred MSAA. The ordinary two-light result is a
small measured advantage, with block variation of a similar magnitude; it is
not evidence that Deferred is universally faster.

## Workload and measurement

- NVIDIA GeForce RTX 2060 SUPER; device reports Vulkan 1.4.357.
- Release engine and optimized `/O2` harness; profiling enabled on both paths.
- Real Bikers `Assets/Models/Level.glb`, 420 instances, at the same 2x transform
  used by `level::Init`. Camera: `(-145,10,-72)` toward `(-152,3,-84)`.
- Frozen scene/shader time, no gameplay, physics, rider animation or particles.
  This measures a Bikers environment workload, not full-game FPS.
- Two lights = a shadowed sun and spotlight. Sixteen lights add fourteen point
  lights. A separate two-light case enables recursive Portal rendering.
- Actual targets checked at 1280x720 and 1920x1080. The hidden helper window is
  undecorated so the native title bar does not reduce the requested client area.
- Main paths both use 1x+TAA with the same IBL, SSR, SSAO, Bloom and ACES settings.
  Order is Forward/Deferred/Deferred/Forward (ABBA), then a Forward 4x+TAA reference.
  Every block warms up 60 frames and measures 120 distinct completed GPU frames:
  30 blocks and 3,600 measured frames in total.
- No other rendering test/editor was run concurrently during the final run.
  GPU clocks and desktop scheduling were not locked. Device validation layers
  were unavailable; real timestamp availability, frame identity, finite values,
  interval sums, resize and freeze were checked independently.

Times are graphics-command completion intervals in milliseconds. They include
the barriers/stalls attributed to each logical Pass, exclude CPU/present waits,
and are not isolated shader timings. The benchmark's UI panel is closed while
capture remains enabled. See [measurement details](Performance.md).

Asset SHA-256:
`17FBBD528513CB2580CD587A2A01B0B23A7DF79A995AED1D019830AD1E1DD593`.

## Matched 1x+TAA results

Each path/condition below pools two 120-frame blocks. Negative percentages mean
less GPU time for Deferred.

| Target | Workload | Forward mean | Deferred mean | Deferred vs Forward |
| --- | --- | ---: | ---: | ---: |
| 1280x720 | 2 lights | 7.80 ms | 7.16 ms | -8.1% |
| 1280x720 | 16 lights | 10.68 ms | 8.34 ms | -21.9% |
| 1280x720 | Recursive Portal | 29.37 ms | 29.97 ms | +2.0% |
| 1920x1080 | 2 lights | 15.00 ms | 13.72 ms | -8.5% |
| 1920x1080 | 16 lights | 20.57 ms | 15.31 ms | -25.6% |
| 1920x1080 | Recursive Portal | 43.28 ms | 43.15 ms | -0.3% |

At 1080p, the ordinary Deferred blocks averaged 14.50 and 12.94 ms, compared with
Forward's 14.90 and 15.09 ms. The 1.28 ms pooled improvement is smaller than the
1.55 ms spread between the Deferred block means. Treat that result as a trend
requiring more repeats. The 16-light blocks separate more clearly: Forward
19.97–21.16 ms versus Deferred 14.93–15.70 ms. Portal means differ by less than
their block variation and are effectively comparable in this run.

| 1080p workload | Forward 1x P95 | Deferred 1x P95 | Forward 4x+TAA mean / P95 |
| --- | ---: | ---: | ---: |
| 2 lights | 17.40 ms | 16.55 ms | 15.80 / 19.24 ms |
| 16 lights | 23.17 ms | 18.81 ms | 21.15 / 24.51 ms |
| Recursive Portal | 48.09 ms | 48.50 ms | 46.30 / 50.52 ms |

The 4x reference has 120 samples per condition, not an ABBA pair. Its cost does
not predict Deferred 4x cost. Deferred's Portal case additionally resolves its
independent Portal HDR histories; Forward's Portal temporal quality/work differs.
The Portal comparison therefore represents the current complete paths, not an
isolated change of opaque lighting technique.

## Where the GPU time goes

1080p Deferred category means, with repeated Passes summed within each block:

| Workload | Shadows | Portal Forward MRT | G-buffer | Deferred lighting | Post processing |
| --- | ---: | ---: | ---: | ---: | ---: |
| 2 lights | 4.12 ms | — | 1.26 ms | 1.64 ms | 4.70 ms |
| 16 lights | 4.11 ms | — | 1.21 ms | 2.80 ms | 4.95 ms |
| Recursive Portal | 20.19 ms | 11.86 ms | 1.21 ms | 1.47 ms | 4.70 ms |

Other categories, including motion/history AA, transfers, HDR composition and
UI, account for the remaining time. These rows are not the whole frame total.

In the two-light Deferred case, **SSAO alone averages 3.62 ms**, more than the
1.64 ms lighting Pass. Main shadow layers total 4.12 ms; the spotlight layer is
about 1.52 ms. In the recursive Portal case, repeated shadows plus Portal MRT
total about 32.05 ms, roughly 74% of the 43.15 ms frame. Changing only main-view
lighting cannot remove this repeated view rendering.

For sixteen lights, Forward's main MRT averages 8.12 ms, while Deferred geometry
plus lighting total about 4.00 ms. This explains the stronger many-light result
without implying that all post-processing or shadow work improved.

## Tile / Cluster assessment

Do not make it the first optimization for the current two-light workload.
Deferred lighting is about 12% of the ordinary frame and 18% of the sixteen-light
frame. Moving from two to sixteen lights adds approximately 1.15 ms to Deferred
lighting. A light-list implementation cannot eliminate its IBL and global shadow
work, and needs its own per-view culling, buffers and synchronization.

First investigate SSAO sample/resolution/filtering cost and repeated Portal
shadow/caster/recursion work, measuring both quality and time after each change.
Low-risk light-loop rejection of zero attenuation can also be evaluated before
building a new light-list pipeline.

Tile/Cluster becomes a reasonable separate milestone if the project needs many
more local lights. The current CPU/shader budget is sixteen lights; that budget
and shader interfaces must be expanded too. A shared light-list design should
cover Forward transparent objects and each Portal camera, with the extra
per-view culling cost measured. This run does not establish a benefit for an
unimplemented culling algorithm.

## Deferred MSAA assessment

Keep **1x+TAA** as the current Deferred configuration. Forward 4x is a useful
quality/cost reference, but its three-target resolve does not establish the cost
or correctness of multisampled deferred lighting across different materials.

For the two-light 1080p captures, the active RT logical estimates were 433.98 MiB
for Forward 1x, 497.26 MiB for Deferred 1x and 655.46 MiB for Forward 4x. These
exclude model textures, swapchain images, padding and allocator overhead, and do
not describe total process VRAM or the size of retained unused allocations.

With the current four RGBA16F G-buffer targets and D32 depth, retaining resolved
1x images and adding a straightforward 4x attachment set would add approximately
**284.8 MiB at 1080p** before padding/allocator overhead:
`1920 * 1080 * (4 * 8 + 4) * 4` bytes. This is an allocation estimate, not a
measured Deferred-MSAA implementation. Correct edge/per-sample lighting and
resolve behavior need separate design and measurement. Existing 1x transparent
and post-effect passes would not automatically gain MSAA.

The frozen benchmark does not measure temporal image quality. If moving-camera,
thin-geometry or foliage tests still show unacceptable aliasing after TAA tuning,
prototype an edge-aware/per-sample approach and compare image quality, Pass cost
and memory before shipping a Deferred MSAA option.

## Reproduction and retained evidence

Build Release, then run:

```powershell
Tests/Rendering/run-rendering-performance-benchmark.ps1
Tests/Rendering/summarize-rendering-performance.ps1
```

The original final-run data is retained under
[the benchmark directory](Benchmarks/2026-11-30-forward-deferred/summary.csv):
[all frame samples](Benchmarks/2026-11-30-forward-deferred/frames.csv),
[ordered Pass aggregates](Benchmarks/2026-11-30-forward-deferred/passes.csv),
[pooled conditions](Benchmarks/2026-11-30-forward-deferred/conditions.csv),
[categories](Benchmarks/2026-11-30-forward-deferred/categories.csv) and
[analysis JSON](Benchmarks/2026-11-30-forward-deferred/analysis.json).

Regression checks passed for query lifecycle/overflow/availability, CPU profiling
statistics/comparison guards, all four production Frame Graph tabs, and 756
hidden-editor presented frames including real matched Forward/Deferred captures,
timestamp sums, freeze, resize, Portal/AA switches and an older project's assets.
