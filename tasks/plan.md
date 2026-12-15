# Implementation Plan: Space Bike (微型星球与太空摩托)

Source spec: Docs/SpaceBikeHandoff.md

## Overview
Implement a self-contained Space Bike prototype scene on top of the existing Bikers content
module: a blue planet A with two orbiting satellites (A1, A2) and a fixed red planet B, plus a
`canFly` space bike that follows spherical surfaces, takes off with a mixed lift model, flies
freely (including mouse look while the cursor is captured), auto/Ctrl-assisted lands, and can
take off again from orbiting satellites. All gameplay logic is kept in pure C++ functions /
controller classes with standalone tests; the Engine side only gains additive sphere-body
helpers and the Bikers project descriptor/dispatch changes.

## Architecture Decisions
- Pure logic lives in `Source/Projects/Bikers/SpaceBike/` (`SpaceBikeConfig.hpp`,
  `SpaceBikeMath.hpp`, `SpaceBikeController.*`) and depends only on GLM, so it can be compiled
  and tested without Jolt/Vulkan.
- The scene (`SpaceBikeScene.*`) owns Jolt bodies/entities, mesh/material creation, input
  sampling, chase camera and telemetry; it implements `GameScene` and uses existing frame order
  (`Update -> physics -> RefreshPlayerMotion -> scene sync -> presentation`).
- `PhysicsSystem` gets additive static/kinematic/vehicle sphere creation helpers; existing
  `create_sphere_body` and global gravity are untouched.
- `SpaceBike.steerproj` uses `contentModule: bikers`, `startupScene: space_bike`; `CreateOptions`
  dispatches `space_bike` before rejecting non-`level1` scenes. Demo starts playing directly;
  Editor keeps authoring mode with Play/Pause/Stop.
- Dark background reuses the existing `renderOverrides.iblEnabled = false` path (no renderer
  changes); lighting comes from scene light entities.
- Mouse look in flight is only consumed while `InputSystem::IsMouseCaptured()`; A/D turns around
  local up in every driving state. Existing input bindings (W/S/A/D, Space, Shift, Ctrl) are
  reused, no new bindings.
- No snapshot file is pre-created; the config table is the initial source of truth. When the
  controller detects `d` near zero it respawns at planet A's top spawn point without resetting
  simulation time.

## Task List

### Phase 1: Pure logic foundations
- [x] Task 1: SpaceBike config, orbit/surface math, and validation
- [x] Task 2: SpaceBike driving controller state machine

### Checkpoint: Pure logic
- [x] Native clang++ tests for config/orbit/kinematics/controller pass

### Phase 2: Engine integration
- [x] Task 3: Additive Jolt sphere body helpers + orbit/collision Jolt test
- [x] Task 4: SpaceBikeScene, visuals, input, camera, project dispatch

### Checkpoint: Integration
- [x] Source review for API/compile correctness; pure tests still pass

### Phase 3: Verification assets
- [x] Task 5: Windows test runner scripts and verification report

### Checkpoint: Complete
- [x] All acceptance criteria from handoff covered in code/tests
- [x] Unverified Windows/Vulkan items listed with exact commands

## Risks and Mitigations
| Risk | Impact | Mitigation |
|---|---|---|
| Windows-only Engine build cannot run on macOS | Med | Keep pure logic compilable with clang++; carefully verify Engine APIs against source; list unverified runtime items |
| Jolt kinematic/contact semantics | Med | Use documented `MoveKinematic` + Jolt-backed regression test; sync visual transforms from body poses |
| Editor Play entity/body copy overwrites | Low | Deterministic entity names matching between authoring/play scenes; controller reads actual body poses each step |
| Runtime mesh/material lifetime | Low | Follow existing `add_runtime_mesh` + `ClearSceneTransientResources` ownership; destroy entities on Shutdown |

## Open Questions
- None (resolved in Q&A: worktree fast-forward, code-correctness focus, mouse policy, IBL dark
  background, Editor-only pause, no pre-created snapshot, A-top respawn).