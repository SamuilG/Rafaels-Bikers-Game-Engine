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
the **right mouse button** to sample every pixel of the 384 × 216 scan probe in
one frame and add soft Gaussian splats. Each burst starts a three-second
cooldown. Both styles use material base colors and stay visible
together. The scan history belongs to the current level and replaces the
oldest returns when full.
Press **`'`** (apostrophe) to clear both styles.
Press **T** again to return to the follow camera. If the scene starts with an
authored Free Camera, use **T** to enter follow mode first.

In the follow camera, press **0** to toggle restricted vision. This view shades
the environment in grayscale using inverted SSAO and fades it to black at 15 m.
The rider and bike retain their normal surface colors and hide scan points
behind them. Scanned points remain visible through the environment.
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
