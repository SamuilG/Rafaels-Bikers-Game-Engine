# Rafael's Bikers project

Open `Bikers.steerproj` in the Steer Editor to load the Bikers content project.
The repository descriptor locates resources through `../../Assets`, relative to
the descriptor itself. The process working directory does not determine project
paths. The default scene is **Level 1**. Its optional overrides live in
`Scenes/Main.snapshot.json`.

Use **File > Open Scene > Level 2 - BackToLeeds** to switch to the Leeds
streets. Save or discard edits when prompted. **Ctrl+S** saves only the active
level. Level 2 uses the complete `Scenes/BackToLeeds.scene.json` document and
`Assets/Leeds-Streets-TreeLOD-PBR-Repaired.glb`. It retains its own lighting,
materials, physics, camera settings and post-processing. Play adds the bike
and rider on the road facing +Z. Both are 75% of their Level 1 size. The same
pedal input gives 75% of the speed, with matching steering and jump timing.
Ride straight from spawn to collect the spring, horn, radio and six fuel
tanks. The newspaper sits off to the side just past the last tank. Stop
returns to the authored scene. The rocket finish stays in Level 1.
Switch back via **File > Open Scene > Level 1**.

From the repository root, run `Bin\Release-x64\Demo.exe --scene level2` to
start directly in Leeds. For a packaged copy, add `--project <path to Bikers.steerproj>`.

Use the editor's top **Play / Pause / Stop** controls to run inside the **Game
Viewport** tab. **Scene Viewport** has an independent editor camera; the two
viewports share one rendering surface and remain peer tabs. Stop returns to
the original editable scene, preserving unsaved edits. The optional **Project >
Run Saved Project in Separate Window** command launches the selected saved level in
the standalone Demo application.

Both levels use the same controls. During Play, capture the mouse in the
**Game Viewport** with the middle button. In the follow camera, alternate
**left and right mouse clicks** to pedal. Use **A/D** to steer and **S** to
brake or reverse. Pick up the spring to jump with **Space**, the horn to honk
with **F**, and the radio to switch tracks with **N** or mute with **M**
after the opening broadcast.

Press **8** (top row or numeric keypad) to toggle **Day / night cycle** when
the atmosphere and solar clock are enabled. This also works in the editor;
typing in an editor field does not toggle it. Turning
the cycle off keeps the current solar time. Holding the key toggles only once.

Press **C** to place a beacon. At extreme speed, hold **R** for 1.5 seconds
to open a portal ahead of the bike linked to the beacon. The speed threshold
is 36 m/s in Level 1 and 27 m/s in Leeds. Press **Q** while riding to close
the pair. After a crash, hold **R** to respawn in place.

Press **T** to switch between the rider's follow camera and the free camera.
The follow camera tracks the bike during free flight. The free camera keeps
its position, orientation and lens while you ride. It starts at the scene's
authored free pose or, for a follow start, 1.5 m above the initial follow
camera. Both cameras reset when the level reloads.

In free flight, move with **WASD**, ascend or descend with **E/Q** and scan
surfaces in view up to 100 m away.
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
Press **T** to return to the follow camera. A small quadrotor marks the
free camera's position and orientation. It stays parked when the rider moves
and is hidden from its own camera.

In either level's follow camera, press **0** to toggle restricted vision. This view shades
the environment in grayscale using inverted SSAO and fades it to black at 15 m.
While snapshots are active, surfaces visible in any snapshot use normal scene
shading. Unseen surfaces remain black. Clearing snapshots restores the
distance-based grayscale.
With or without snapshots, the restricted view shows a continuous grid in
the free camera's field of view. It has no distance cutoff. Distant rows
thin out to keep individual symbols readable. Move or turn the free camera
to aim the scan. Cyan rings mark gentle ground up to 20°, yellow
triangles mark slopes up to 40°, and orange crosses mark steeper surfaces.
A pulse travels outward from the drone every three seconds. Sweeping beams
connect the lens to contacts on static terrain. In restricted vision the
drone and its contacts show through scenery, with a coarser grid on hidden
surfaces. The rider and bike still block them. Clearing manual scans leaves
the drone, beams and terrain markers in place.
Scans keep their round or Gaussian shapes and the colors recorded during
capture. They remain visible through the environment. The rider and bike retain
their normal surface colors and hide scan points behind them.
Bloom is disabled in this view. When volumetric lighting is enabled, only the
bike's headlight contributes to the restricted view.

## Standalone Level 1 player for Windows

Open **Project > Package Game...**, choose **Level 1** and enter `BikersDemo`
as the game name. Use **Level 2 - BackToLeeds** for a separate build of the
second level. The [game packaging guide](../../Docs/GamePackaging.md) covers
project setup, game assets and command-line options.

```powershell
python Tools/Package-Game.py --project Projects/Bikers/Bikers.steerproj --scene level1 --name BikersDemo
```

The older `python Tools/Package-BikersDemo.py` shortcut uses the same player
and retains its fixed destination at `Bin/Packages/BikersDemo.zip`. Supply
`--destination D:\Exports\BikersDemo` to choose a fresh location.

Extract the full ZIP and run `BikersDemo.exe` on Windows x64 with a Vulkan 1.4
graphics driver. The player starts in the game menu with a follow camera.
The project camera is preserved. Editor panels, free-flight inspection,
scanner shortcuts and test fuel keys are excluded from this build.

## Portable project for the editor

Create a portable content package from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Package-BikersProject.ps1
# Or choose a new destination directory:
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Package-BikersProject.ps1 -Destination 'D:\Exports\Bikers'
```

The default output is `Intermediate/Packages/Bikers`. Packaging refuses an
existing destination and does not delete or overwrite it. The package contains
`Bikers.steerproj`, this README, the complete `Assets` directory, `gamecontrollerdb.txt`,
the Leeds scene, the optional Level 1 snapshot, and the Bikers module/scene/controller/HUD source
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

In either level, press **Up Arrow** to collect one fuel tank and **Down Arrow**
to undo the most recent fuel collection. Each press changes the count once,
between zero and the six tanks in the level. These test controls update mounted
tanks, collection state and bike mass together; removed tanks return to their
original pickup locations.
