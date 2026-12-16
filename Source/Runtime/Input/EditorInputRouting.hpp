#pragma once

#include "../UserState/EditorState.hpp"

namespace engine {

// GLFW's disabled cursor reports unbounded virtual coordinates. Hover and
// ImGui focus are useful for choosing an owner, not for keeping capture alive.
class EditorInputRouting {
public:
    enum class Viewport { None, Scene, Game };

    void UpdateCapture(bool captured, const EditorState& editor, bool gameAvailable) {
        if (!captured) {
            mOwner = Viewport::None;
        } else if (!mCaptured) {
            if (!editor.showEngineUi || (gameAvailable && editor.focusGameViewport))
                mOwner = Viewport::Game;
            else if (gameAvailable && editor.isGameViewportVisible && editor.isGameViewportHovered)
                mOwner = Viewport::Game;
            else if (editor.isSceneViewportVisible && editor.isSceneViewportHovered)
                mOwner = Viewport::Scene;
            else if (gameAvailable && editor.isGameViewportVisible && editor.isGameViewportFocused)
                mOwner = Viewport::Game;
            else if (editor.isSceneViewportVisible && editor.isSceneViewportFocused)
                mOwner = Viewport::Scene;
        }
        mCaptured = captured;
    }

    bool HasCapture() const { return mCaptured && mOwner != Viewport::None; }

    bool GameAcceptsInput(const EditorState& editor, bool gameAvailable) const {
        if (!editor.showEngineUi) return true;
        if (mCaptured) return gameAvailable && mOwner == Viewport::Game;
        return gameAvailable && editor.isGameViewportVisible && editor.isGameViewportFocused &&
            editor.isGameViewportHovered && !editor.inputCapturesKeyboard;
    }

    bool SceneAcceptsInput(const EditorState& editor) const {
        if (!editor.showEngineUi || !editor.isSceneViewportVisible) return false;
        if (mCaptured) return mOwner == Viewport::Scene;
        return editor.isSceneViewportFocused && editor.isSceneViewportHovered &&
            !editor.inputCapturesKeyboard;
    }

private:
    bool mCaptured = false;
    Viewport mOwner = Viewport::None;
};

} // namespace engine
