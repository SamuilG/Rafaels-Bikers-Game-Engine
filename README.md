# Steer Engine

**A Performance-Focused ECS Engine for Vehicular Action Games**

Steer Engine is a custom high-performance game engine built entirely in C++. Designed from the ground up to eliminate the overhead of monolithic toolsets, it leverages the explicit graphics control of Vulkan, the rigorous data-locality of Flecs ECS, and the deterministic physical simulation capabilities of Jolt Physics. 

The engine currently powers a fast-paced bicycle action game requiring high-speed collision resolution and physics-driven mechanics.

## Core Technologies

* **Language**: C++
* **Graphics API**: Vulkan (Dynamic Rendering)
* **Architecture**: Flecs (Entity-Component-System)
* **Physics**: Jolt Physics
* **Audio**: Miniaudio
* **UI/Tooling**: Dear ImGui

## Peer multiplayer

For a two-player example, open [Badminton](Projects/Badminton/README.md) and press **F10**. The host presses **H** and the second player enters the host's IPv4 address and presses **Enter**. See [direct multiplayer](Docs/PeerMultiplayer.md) for the engine API and network requirements.

## Building on Windows

Install Visual Studio with the **Desktop development with C++** workload and a Windows SDK. Run the bundled Premake from the repository root in PowerShell:

```powershell
# Visual Studio 2026 (v145 toolset)
.\premake5.exe vs2026
```

Open (or reload) `EngineWorkspace.slnx` in Visual Studio 2026, select `Debug | x64`, and build the solution. `Debug` and `Release` are build configurations; Editor and Demo are separate application targets. The default startup project is **Demo**.

After a pull or branch switch that adds, removes or renames source files or
shaders, run Premake again with the same options and reload the solution.
The Visual Studio **Shaders** target also discovers new shader entry points at
build time. Until you regenerate the project, changes to any shared `.glsl`
file rebuild those new shaders. Run `Tests/Build/verify-targets.ps1` below to
check the generated project lists.

Premake enables Vulkan DLSS when it finds a complete Windows SDK in
`Intermediate/ThirdParty/DLSS` or a versioned `DLSS-*` directory under
`Intermediate/ThirdParty`. Use `--dlss-sdk=<path>` for another SDK location
or `--no-dlss` for a build without the SDK.

| Target | Responsibility | Debug output |
| --- | --- | --- |
| Engine | Shared static runtime library; no application entry point or concrete demo scene | `Intermediate/Bin/Debug-x64/Engine/Engine.lib` |
| BikersProject | Native Bikers scene, vehicle, HUD and project configuration shared by both hosts | `Intermediate/Bin/Debug-x64/BikersProject/BikersProject.lib` |
| Editor | Project workspace, editor panels and free camera | `Bin/Debug-x64/Editor.exe` |
| Demo | Runs the selected Bikers project with game menus and splash screen | `Bin/Debug-x64/Demo.exe` |

Release executables use `Bin/Release-x64`. Both applications link the same Engine and BikersProject libraries for their configuration. The bundled `glslc.exe` compiles shared shaders automatically. Project-relative paths are resolved from the `.steerproj` file; Editor and Demo save separate layouts in the project's `.steer` directory. The empty editor uses `Intermediate/Layouts`.

```powershell
# Run the game demo after building Debug.
.\Bin\Debug-x64\Demo.exe
# Run the standalone editor.
.\Bin\Debug-x64\Editor.exe
# Verify generated project ownership and dependency boundaries.
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Build/verify-targets.ps1
```

Select **Editor** as the startup project to debug editor work. The previous `Game` configuration and monolithic `Bin/Engine.exe` output have been replaced by these named targets; an old `Bin/Engine.exe` left by an earlier build is not updated.

For distribution, open **Project > Package Game...** in Editor. This builds a dedicated Windows x64 Release player with editor tools excluded. Choose a scene, game name and output directory. **Save and Package** saves the current scene first. **Package Saved Scene** reads the selected scene from disk. Each build gets its own folder under `Bin/Packages` by default. See the [packaging guide](Docs/GamePackaging.md) and [build boundaries](Docs/BuildTargets.md).

The same exporter is available on the command line with Python 3.9+ and the Visual Studio 2022 or 2026 C++ toolchain.

```powershell
python Tools/Package-Game.py --project Projects/Bikers/Bikers.steerproj --scene level1 --name BikersDemo
```

For Visual Studio 2022, use `.\premake5.exe vs2022` and open `EngineWorkspace.sln`; this requires the v143 C++ toolset. An MSB8020 error naming v143 means that toolset is missing. If using Visual Studio 2026 with v145, regenerate with `vs2026` instead of editing generated project files. Regenerate after changing `premake5.lua` or switching Visual Studio versions.

## Opening the Bikers project

In Editor, choose **File > Open Example Project**, or **Open Project...** and select `Projects/Bikers/Bikers.steerproj`. The complete level opens with simulation stopped and a free editor camera. The top **Play / Pause / Stop** controls run the game inside the peer **Game Viewport** tab; Stop restores the editable scene and its unsaved changes. **Scene Viewport** retains its own editor camera. Scene and Game share one rendering surface and switch as tabs. **Project > Run Saved Project in Separate Window** remains available for a standalone Demo. **Save Scene Snapshot** persists existing named-entity transforms and particle settings; adding/deleting models is not yet part of scene serialization.

```powershell
.\Bin\Debug-x64\Editor.exe --project .\Projects\Bikers\Bikers.steerproj
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Package-BikersProject.ps1
```

The package in `Intermediate/Packages/Bikers` contains its own Assets and project content source. Its `.steerproj` can be opened from another directory with this editor. The native Bikers module is compiled into the hosts; changing C++ requires rebuilding, and opening a project does not load arbitrary DLLs. See [project workflow](Docs/Projects.md).

## Opening the Sponza project

The saved Sponza workspace is included at `Projects/Sponza/Sponza.steerproj`.
After `git lfs install` and `git lfs pull`, build Editor and open that file through
**File > Open Project...** / **Ctrl+O**, or run:

```powershell
.\Bin\Release-x64\Editor.exe --project .\Projects\Sponza\Sponza.steerproj
```

Its scene, camera, lighting, rendering settings and required assets are included.
Use the version under `Projects/Sponza` to save shared edits. See the
[Sponza project instructions](Projects/Sponza/README.md) for portability and
validation details.

## Technical Highlights

| Subsystem | Key Capabilities |
| :--- | :--- |
| **Renderer** | Physically Based Rendering (PBR), Cascaded Shadow Maps (CSM), Screen Space Reflections (SSR), SSAO, and multi-pass Bloom. |
| **Architecture** | Pure ECS paradigm ensuring high-performance entity management with negligible CPU bottlenecks and optimized memory contiguity. |
| **Physics** | Jolt Physics integration featuring a specialized Vehicle Constraint system for robust and tunable bicycle control alongside deterministic rigid-body resting states. |
| **Tooling** | Custom UI framework leveraging ImGui for real-time visibility into ECS states, rendering batches, and specialized runtime debugging. |
| **Assets & Animation** | glTF loading, GPU vertex skinning and an [animation editor](./Docs/Animation.md) with state machines, 1D blend trees, root motion, events and two-bone IK. |

## Project Media

### Engine Showcase Video
[![Steer Engine Presentation](./Docs/SteerEngineThumbnail.png)](https://youtu.be/cVQpITH5PKc)
*Click the image above to watch the full high-resolution engine showcase.*

### Academic Poster
[![Steer Engine Academic Poster](./Docs/SteerEnginePoster.png)](./Docs/SteerEnginePoster.pdf)
*Click the image above to view the full PDF poster.*

### Full Technical Documentation
[Read the full Steer Engine Group Report (PDF)](./Docs/Rafael_s_Bikers-2.pdf)

***
*Developed by Sicheng Chen, Samuil Georgiev, Qidan Guo, Junxian Li, and Chenghao Zhu under the supervision of Rafael Kuffner dos Anjos at the University of Leeds.*
