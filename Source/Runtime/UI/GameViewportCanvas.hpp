#pragma once

#include <imgui.h>
#include "EditorViewportRouting.hpp"
#include "../UserState/GameResolution.hpp"

namespace engine::editor_viewport {

struct GameCanvasLayout {
    ImVec2 offset{};
    ImVec2 size{};
    glm::uvec2 pixels{};
};

inline GameCanvasLayout ComputeGameCanvas(const ImVec2& available, const ImVec2& framebufferScale,
    GameResolution resolution) {
    if (!resolution.IsValid() || !std::isfinite(available.x) || !std::isfinite(available.y) ||
        available.x <= 1.0f || available.y <= 1.0f || !std::isfinite(framebufferScale.x) ||
        !std::isfinite(framebufferScale.y) || framebufferScale.x <= 0 || framebufferScale.y <= 0)
        return {};
    if (resolution.IsAutomatic()) return {{}, available, CanvasPixelSize(available, framebufferScale)};

    // The render target is fixed in physical pixels. Fit its logical rectangle
    // into the panel, including when the framebuffer has a different DPI scale.
    const ImVec2 logical(float(resolution.width) / framebufferScale.x,
        float(resolution.height) / framebufferScale.y);
    const float fit = std::min(available.x / logical.x, available.y / logical.y);
    const ImVec2 size(logical.x * fit, logical.y * fit);
    return {{(available.x - size.x) * 0.5f, (available.y - size.y) * 0.5f}, size,
        {uint32_t(resolution.width), uint32_t(resolution.height)}};
}

struct CanvasInput {
    bool hovered = false;
    bool focused = false;
};

inline void DrawViewportImage(ImTextureID texture, const ImVec2& size) {
    // Keep the texture, overlays and input target on the same canvas rectangle.
    ImGui::PushStyleVar(ImGuiStyleVar_ImageBorderSize, 0.0f);
    if (texture != ImTextureID{}) ImGui::Image(texture, size);
    else ImGui::Dummy(size);
    ImGui::PopStyleVar();
}

// Runtime widgets are drawn into this canvas but handle their own mouse events.
// Give their parent surface an ImGui input ID so the first press focuses Game
// before input forwarding, rather than at EndFrame after an empty Image click.
inline CanvasInput DrawGameCanvas(ImTextureID texture, const ImVec2& size) {
    const ImVec2 position = ImGui::GetCursorScreenPos();
    DrawViewportImage(texture, size);
    ImGui::SetCursorScreenPos(position);
    ImGui::InvisibleButton("##GameCanvasInput", size,
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    return {ImGui::IsItemHovered(), ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)};
}

} // namespace engine::editor_viewport
