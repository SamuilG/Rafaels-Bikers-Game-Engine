# Static mesh collision in large scenes

The editor and game use the same colliders. A scene document collects enabled
static parts after resolving the saved hierarchy. Direct imports collect the
parts of one static model. At 1,024 parts per batch the engine switches to
spatial blocks. Smaller batches and dynamic models keep individual bodies.

## What is shared

Each source mesh is cooked once per batch. Scaled instances wrap the same
triangle shape. For large inputs up to four workers cook separate meshes,
then the calling thread creates the bodies in deterministic order.

World-space bounds centres select 32 m grid cells on all three axes. A block
contains at most 128 parts. Geometry wider than 64 m along any axis stays
separate, and a block is split if Jolt cannot encode its child IDs. Blocks
remain resident. They preserve the authored triangles independently of visual
LOD, visibility and HLOD selection.

## Working with parts

- A static `PhysicsBody::bodyID` can be shared. Use `SceneManager::raycast_entity`
  for selection. The physics system resolves the hit's child ID to the full
  Flecs entity ID. Camera occlusion collects all intersected parts in one ray.
- Use `EditorSceneAdapter::SetTransform` and `SceneManager::DestroyEntity` for
  edits. A subtree edit rebuilds each affected block once, retaining its body
  ID until the last member is removed. A moved part keeps its block until the
  next load, so moving it far away can temporarily enlarge the block's bounds.
- Scene files retain the original model references, transforms and per-part
  physics flags. Block membership and Jolt IDs are local to each world.

## Regression checks

After building Release x64, run from the repository root in PowerShell.

```powershell
./Tests/Project/run-generic-play-integration-tests.ps1 -StaticCollisionOnly
./Tests/Project/run-generic-play-integration-tests.ps1 -BikersLevel2Only
```

The first test needs no GPU. It imports 65,539 parts and checks mesh reuse,
subshape selection, occlusion, transforms and deletion. The second also opens
the Leeds document in a scratch project and checks the editor, Play, Stop,
save/reopen, vehicle support, pickups and standalone game.
