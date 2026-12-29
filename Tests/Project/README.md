# Project descriptor regressions

## Local multiplayer windows on Windows

Run `Tests/Project/run-local-play-tests.ps1` to exercise the named startup
channel without a GPU. Add `-WithGames` after building Release x64 Demo to
launch the real Badminton host and guest. The test checks duplicate prevention,
connection and shutdown, then reuses the launcher for Racket Clash. It opens
two game windows at a time and closes only its own test processes.

## Sponza sample portability

`Tests/Project/run-sponza-project-tests.ps1` can be invoked from any working
directory. It compiles the production project loader and CPU GLB decoder, then
loads `Projects/Sponza/Sponza.steerproj` from an unrelated working directory and
from an independent copy of the complete project. It verifies the scene's
resource dependencies, every saved model part against the decoded geometry,
relative project paths, the Save Project ownership marker, and exclusion of the
unrelated 2.3 GB model. The copied scene must retain all authored settings.

Run `git lfs pull` first so the sample's GLBs are available. No GPU or prebuilt
engine is required. Build logs and results go to
`Intermediate/Diagnostics/sponza-project`; uniquely created relocation fixtures
are removed after the test without changing the source project.

## Generic scene projects

The storage suite also covers migration from a single Main scene, saving and
moving a three-level project, independent edits to a copy, startup selection,
invalid scene lists and rollback after a failed descriptor update.

Run `Tests/Project/run-generic-play-integration-tests.ps1 -MultiSceneOnly` to
test the File menu, Play/Stop in a non-startup level and startup selection in
the standalone runtime. It uses temporary scene files, actual ImGui input
and hidden Vulkan windows. The full integration suite includes these checks.

`Tests/Project/run-generic-project-tests.ps1` compiles the production scene validator and transactional project storage service. It covers stable IDs, parent cycles/missing parents, finite transforms, rigid camera poses, resource traversal, Unicode Save As, changed/new asset synchronization, saving an opened package, project relocation, protected unrelated destinations, and rollback after a read-only scene blocks the commit. Fixtures are created under `Intermediate/Diagnostics/generic-project` and cleaned up without touching repository assets.

After building Release Editor/Engine, `Tests/Project/run-generic-play-integration-tests.ps1` runs a hidden real Vulkan Application. It imports repeated multi-mesh GLBs and static/dynamic instances, deletes a mesh, authors a hierarchy/light/camera/particle group, and checks reconstruction before physics, simulation, pause/resume, restart, Stop restoring original entity/body handles, another Play, and scene reopening. This suite needs a working Vulkan device and the repository Assets.

Model lifetime checks run ten import/delete cycles and ten Play/Stop cycles.
They measure actual VMA allocation bytes returning to baseline, preview/import
and repeated-instance sharing, last-reference deletion, stable slot reuse while
another asset remains alive, and direct Flecs destruction. A submitted production
frame is followed by deletion to verify that allocations stay alive until a frame
fence completes. Play and Restart must reuse authoring assets without new uploads.

Model lifetime checks run ten import/delete cycles and ten Play/Stop cycles.
They measure actual VMA allocation bytes returning to baseline, preview/import
and repeated-instance sharing, last-reference deletion, stable slot reuse while
another asset remains alive, and direct Flecs destruction. A submitted production
frame is followed by deletion to verify that allocations stay alive until a frame
fence completes. Play and Restart must reuse authoring assets without new uploads.

The integration suite also rejects a malformed document after subsystem initialization, then reopens a valid document with a Unicode filename to verify cleanup. Its native Bikers smoke check links `BikersProject`, loads the shipped C++ scene factory, advances the vehicle simulation, pauses, and verifies Stop retains the original compound body. Test windows remain hidden, native game audio is muted, and existing project snapshots/layouts are not modified.

On Windows, restricted process sandboxes may deny `std::filesystem::weakly_canonical` metadata access even where file writes are allowed, or block MSVC PDB service communication. Run these local test scripts in the normal developer terminal when those environment restrictions occur.

## Native descriptor and snapshot compatibility

After building Release x64, run
`Tests/Project/run-generic-play-integration-tests.ps1 -BikersLevel2Only`
to exercise the Bikers scene menu callbacks and the Leeds level. This test
uses a temporary copy of the two scene files and the repository's GLB assets.
It checks the scaled bike and rider, speed threshold, ground contact and
temporary lights. A probe along the asphalt collects six tanks and unlocks
jumping, the horn and radio. A separate probe opens the newspaper. Stop must
restore the authored world, and a save must preserve the complete document.
Standalone play also checks the sun, render settings and automatic lens.

Run `Tests/Physics/run-bike-scale-tests.ps1` with a Debug x64 Jolt build to
compare matched pedal, steering, braking and jump input at both scales.

From the repository root, run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Project/run-project-descriptor-tests.ps1
```

The runner requires Visual Studio C++ build tools. It compiles the production
header-only `ProjectDescriptor` loader and exercises actual temporary descriptor
files and resource directories without opening a window or requiring a GPU.
Build and result logs are written to `Intermediate/Diagnostics/project-descriptor`.

The first eight groups cover descriptor-relative paths under an unrelated working
directory; packaged assets and default/absent snapshots; schema, malformed JSON,
and missing descriptors; required string fields; asset directory validation;
snapshot containment and path normalization; invalid snapshot field types; and
content-module names being preserved for host-owned factory validation. The
loader validates project format and paths, while the host decides whether a
particular C++ content module is built and registered.

The ninth group calls the production `FrameScheduler` with a committed Playing
state. Project editing must suppress gameplay, events, physics, physics feedback,
animation, and game effects while scene updates, presentation, and audio remain
active. Leaving editing mode must restore the complete simulation order.

The tenth group gives the loader an otherwise valid descriptor with an existing
snapshot. Invalid JSON, invalid entity vector dimensions/types, and particle
counts outside `uint32_t` must fail before opening the scene, with the snapshot
file path in the error. Legacy snapshots may omit entity/particle arrays and
optional particle properties.

The suite creates unique directories under
`Intermediate/Diagnostics/project-descriptor/fixtures` and only removes those
owned fixture directories when each test finishes. It does not
modify repository assets or saved project snapshots.
