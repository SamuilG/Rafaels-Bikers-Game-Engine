# Rafael's Bikers project

Open `Bikers.steerproj` in the Steer Editor to load the Bikers content project.
The repository descriptor locates resources through `../../Assets`, relative to
the descriptor itself. The process working directory does not determine project
paths. `Scenes/Main.snapshot.json` is the project-local scene snapshot; its
absence is allowed for a project that has not been saved yet.

Use the editor's top **Play / Pause / Stop** controls to run inside the **Game
Viewport** tab. **Scene Viewport** has an independent editor camera; the two
viewports share one rendering surface and remain peer tabs. Stop returns to
the original editable scene, preserving unsaved edits. The optional **Project >
Run Saved Project in Separate Window** command launches the saved project in
the standalone Demo application.

During Play, capture the mouse in the **Game Viewport**. From the follow camera,
press **T** to enter free flight and scan surfaces in view up to 100 m away.
Hold the **left mouse button** to scan continuously into round points. Click
the **right mouse button** to sample 950,000 positions by default in one
frame and add soft Gaussian splats that follow the surface. The splats store
the scene's lighting, shadows and tone-mapped colors at the moment of capture.
Gaussian scans blend a sharp layer with a depth-aware softened layer. Sparse
coverage softens over neighboring pixels on the same surface, while dense
coverage keeps more of the captured detail. Dense points matching a visible
scene surface also pick up local texture contrast from the rendered scene
while retaining their recorded color. Nearby returns that surround a small
gap on the same visible surface can fill it and even out coverage. The search
uses the same local screen-space range at all distances.
Recent gap coverage is reprojected onto the matching surface as the camera
moves, and fades when current scan support is intermittent. Depth changes
and actor occlusion reject old coverage.
Round points use material base colors. Each burst starts a three-second
cooldown. Both styles stay visible together. The scan history belongs to the
current level and replaces the oldest returns when full.
Open **Window > Render Settings > Scene Scanner** during Play to set the
next right-click scan's sample count, template, and center density. Choose
horizontal rows, vertical columns, staggered rows, or a spiral. At 0.00 the
rays are distributed uniformly across the view. Higher settings concentrate
the rays near the center for any template. The minimum screen radius adjusts
existing points in restricted vision and limits how thin a surface splat can
appear when viewed at a grazing angle. The count is editable from 20,736
to 1,000,000, and the radius from 0.5 to 5 px. Samples turn into splats when
they hit visible surfaces. Reset returns to 950,000 samples, horizontal rows,
a center density of 0.35, and a 3 px restricted radius setting.
Press **Y** in free flight to add a snapshot of visible surfaces within the
same 100 m scan range.
Snapshots stay fixed in the world for the current level.
Press **`'`** (apostrophe) to clear all snapshots and both point cloud styles.
Press **T** again to return to the follow camera. If the scene starts with an
authored Free Camera, use **T** to enter follow mode first.

In the follow camera, press **0** to toggle restricted vision. This view shades
the environment in grayscale using inverted SSAO and fades it to black at 15 m.
While snapshots are active, surfaces visible in any snapshot use normal scene
shading. Unseen surfaces remain black. Clearing snapshots restores the
distance-based grayscale.
Scans keep their round or Gaussian shapes and the colors recorded during
capture. They remain visible through the environment. The rider and bike retain
their normal surface colors and hide scan points behind them.
Bloom is disabled in this view. When volumetric lighting is enabled, only the
bike's headlight contributes to the restricted view.

Create a portable content package from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Package-BikersProject.ps1
# Or choose a new destination directory:
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Package-BikersProject.ps1 -Destination 'D:\Exports\Bikers'
```

The default output is `Intermediate/Packages/Bikers`. Packaging refuses an
existing destination and does not delete or overwrite it. The package contains
`Bikers.steerproj`, this README, the complete `Assets` directory, `gamecontrollerdb.txt`, an existing
scene snapshot if present, and the Bikers module/scene/controller/HUD source
files under their original `Source` paths. It does not include engine binaries
or a copy of the complete engine source tree. The packaged descriptor uses
`assetRoot: "Assets"`, so the complete package directory can be moved and opened
from another location with the current Editor.

The `bikers` C++ content module is compiled into the current Editor and Demo
applications. This package carries resources and source code; opening it does
not compile C++, load a DLL, or hot-reload changed source files. A new C++ content
module must be built and registered in the application's project factory before
the Editor can open a descriptor naming it. Rebuild the hosts to use changes to
the packaged Bikers source.

During gameplay, press **Up Arrow** to collect one fuel tank and **Down Arrow**
to undo the most recent fuel collection. Each press changes the count once,
between zero and the six tanks in the level. These test controls update mounted
tanks, collection state and bike mass together; removed tanks return to their
original pickup locations. Use **W/S** for forward/backward movement.
