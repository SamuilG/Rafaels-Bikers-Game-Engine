# Sponza scene project

The project opens in **Main**, the original Sponza scene. The second scene,
**PBR Studio**, contains 15 individually editable material balls, a stepped
display, three lights and a dedicated studio environment. The third scene,
**Color Room**, uses Main's camera, sun, skybox and render settings.

## Open the project

1. Check out the `HowFarCanItGo` branch and download the Git LFS assets:

   ```powershell
   git lfs install
   git lfs pull
   ```

2. Build **Editor** and its **Shaders** dependency as described in the
   [repository README](../../README.md#building-on-windows).
3. In Editor, use **File > Open Project...** / **Ctrl+O** and select
   `Projects/Sponza/Sponza.steerproj`. Alternatively, from the repository root:

   ```powershell
   .\Bin\Release-x64\Editor.exe --project .\Projects\Sponza\Sponza.steerproj
   ```

   Use `Debug-x64` instead if that is the configuration you built. The project
   opens in edit mode. **Play** runs the selected scene in the Game viewport.

4. In edit mode, choose **File → Open Scene → PBR Studio**. Use a 16:9 Game
   viewport for the preset camera. Expand **Materials** in the hierarchy and
   select a ball to edit its PBR material. Stop Play before switching scenes.

5. Choose **File → Open Scene → Color Room**. Expand **Color Room** to
   select the four walls, floor and ceiling individually. Expand **Columns**
   to select any of the eight square columns. The white wall has four square
   openings and the ceiling has a skylight. Turn around to see the red wall.

Keep `Sponza.steerproj` and the adjacent `Sponza.steer` directory together when
copying the project. Paths are relative to the project file, so a different
checkout location or working directory is supported. Use an Editor built from
the same revision of this repository; shaders come from that engine build.

## Shared files

- `Sponza.steerproj`: project entry point.
- `Sponza.steer/Scenes/Main.scene.json`: the Sponza startup scene.
- `Sponza.steer/Scenes/PBRStudio.scene.json`: the material preview scene.
- `Sponza.steer/Scenes/ColorRoom.scene.json`: the third scene, with one
  selectable entity for each of the 14 meshes in `ColorRoom.glb`.
- `Source/ColorRoom.blend`: editable Blender source. Its preview camera
  and sun stay in Blender. Export just the Architecture and Columns meshes
  as GLB with +Y up. The scene places the room under a single root.
- `Sponza.steer/Assets/Models`: the Sponza, Beacon, PBR Studio and Color Room models,
  tracked through the repository's `*.glb` Git LFS rule.
- `Sponza.steer/Assets/Skybox`: Main and Color Room use `StandardCubeMap.png`. The
  `PBRStudio.png` cross map matches the second scene's filename and supplies
  its softbox reflections and ambient lighting.
- `Sponza.steer/Assets`: the required font, skybox, particle textures and editor
  icons, so opening the project does not depend on a local package directory.
- `Sponza.steer/.steer-project.json`: ownership marker required by **Ctrl+S**.

Main references the approximately 50 MB `Assets/Models/sponza.glb`. The
separate 2.3 GB `Assets/Sponza.glb` is unused by this scene and is not part of this
project. Each included asset is below the GitHub LFS per-file upload limit.
Personal layout files, generated shaders and caches remain ignored.

Edit this version under `Projects/Sponza` when preparing shared changes. A
previously saved copy under `Intermediate/Packages` is a separate workspace and
changes there will not update this version automatically.

## Validate the package

From the repository root, with Visual Studio C++ build tools installed:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Project/run-sponza-project-tests.ps1
```
