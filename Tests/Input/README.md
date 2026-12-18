# Mouse capture regression tests

Native game-window resolution tests:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Input/run-game-window-tests.ps1
```

These use a real hidden GLFW window and cover repeated resize, actual size queries,
invalid/unsupported requests, OS size constraints, and placement on available monitors.
They do not change the display's video mode. Game canvas geometry, DPI scaling and
letterbox hit testing are covered by `Tests/EditorUI/run-game-resolution-tests.ps1`.

Run from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Input/run-mouse-capture-tests.ps1
```

The suite compiles the production InputSystem with GLFW test doubles. It checks
middle-button edges, capture persistence, cursor-warp suppression, active
viewport bounds/ownership, menu and Pause/Stop release, Shift+F1 and Escape,
focus loss and return, neutralized held controls, and shutdown. It does not test
native OS confinement; GLFW_CURSOR_DISABLED supplies that in the running host.
It also checks keyboard reassignment for fuel test shortcuts: Up/Down press
edges, held-key suppression, gameplay gating and preservation of W/S movement.

The separate EditorUI layout suite executes the production CapturedInput helper
against real ImGui widgets, checking that captured virtual input cannot click
editor buttons or replay after release.

In the editor, click a running Game canvas to capture. Shift+F1 or the middle
mouse button releases it; Escape also preserves the game's pause command. UI
menus, editor pause/stop, leaving the owning viewport and Alt+Tab release the
mouse. Captured gameplay keys/buttons remain independent of ImGui.
