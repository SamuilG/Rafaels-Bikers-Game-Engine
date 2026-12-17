#pragma once

#include <imgui_internal.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <unordered_map>

namespace engine::numeric_edit {

enum class Domain { Scene, UiDocument, Workspace, GameUiWorkspace, RuntimeUiDebug, Count };

namespace detail {
// Current controls have up to four components of at most eight bytes each.
using Value = std::array<std::byte, 32>;
struct Entry {
    Value saved{}, current{};
    ImGuiDataType type = ImGuiDataType_COUNT;
    std::size_t count = 0;
    bool checkpointed = false;
};

using Fields = std::unordered_map<ImGuiID, Entry>;
inline std::array<Fields, static_cast<std::size_t>(Domain::Count)> fields;
inline Domain domain = Domain::Scene;
inline bool wasRestored = false;

inline Fields& ForDomain(Domain which) { return fields[static_cast<std::size_t>(which)]; }

struct Baseline {
    const void* live;
    const void* saved;
    std::size_t length;
    const Baseline* previous;
};
inline const Baseline* currentBaseline = nullptr;

inline const void* SavedAddress(const void* live, std::size_t size) {
    const auto address = reinterpret_cast<std::uintptr_t>(live);
    for (auto* range = currentBaseline; range; range = range->previous) {
        const auto begin = reinterpret_cast<std::uintptr_t>(range->live);
        if (address >= begin && size <= range->length && address - begin <= range->length - size)
            return range->saved ? static_cast<const std::byte*>(range->saved) + (address - begin) : nullptr;
    }
    return nullptr;
}
} // namespace detail

// Use each editor's own Save boundary. Runtime/debug preferences can be scoped
// to Workspace, where they do not get checkpointed by saving a scene.
class DomainScope {
public:
    explicit DomainScope(Domain domain) : previous(detail::domain) { detail::domain = domain; }
    ~DomainScope() { detail::domain = previous; }
    DomainScope(const DomainScope&) = delete;
    DomainScope& operator=(const DomainScope&) = delete;
private:
    Domain previous;
};

// Attach authored/restored data when available, including controls that were
// hidden at save time. A null baseline uses the observed value for that item.
class BaselineScope {
public:
    template<class T>
    BaselineScope(const T& live, const T* saved) : range{&live, saved, sizeof(T), detail::currentBaseline} {
        detail::currentBaseline = &range;
    }
    template<class T>
    BaselineScope(const T& live, std::nullptr_t) : BaselineScope(live, static_cast<const T*>(nullptr)) {}
    ~BaselineScope() { detail::currentBaseline = range.previous; }
    BaselineScope(const BaselineScope&) = delete;
    BaselineScope& operator=(const BaselineScope&) = delete;
private:
    detail::Baseline range;
};

inline void Checkpoint(Domain domain) {
    for (auto& [id, entry] : detail::ForDomain(domain)) {
        entry.saved = entry.current;
        entry.checkpointed = true;
    }
}

inline void Reset(Domain domain) { detail::ForDomain(domain).clear(); }

inline void ResetAll() {
    for (auto& domain : detail::fields) domain.clear();
}

inline bool WasRestored() { return detail::wasRestored; }

namespace detail {

template<class T>
inline T Read(const std::byte* source) {
    T value;
    std::memcpy(&value, source, sizeof(T));
    return value;
}

template<class T>
inline bool Near(T a, T b) {
    return a == b || std::abs(a - b) <= std::numeric_limits<T>::epsilon() * T(4) * std::max(std::abs(a), std::abs(b));
}

inline bool Equal(const Value& a, const Value& b, ImGuiDataType type, std::size_t count, std::size_t size) {
    if (type != ImGuiDataType_Float && type != ImGuiDataType_Double)
        return std::memcmp(a.data(), b.data(), count * size) == 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* x = a.data() + i * size;
        const auto* y = b.data() + i * size;
        if (type == ImGuiDataType_Float ? !Near(Read<float>(x), Read<float>(y)) : !Near(Read<double>(x), Read<double>(y)))
            return false;
    }
    return true;
}

inline bool Finite(const std::byte* value, ImGuiDataType type) {
    if (type == ImGuiDataType_Float) return std::isfinite(Read<float>(value));
    if (type == ImGuiDataType_Double) return std::isfinite(Read<double>(value));
    return true;
}

inline bool RestoreButton(ImGuiID id, bool hasSavedValue) {
    ImGui::PushID(static_cast<int>(id));
    const float side = ImGui::GetFrameHeight();
    const bool clicked = ImGui::Button("##RestoreSaved", ImVec2(side, side));
    if (ImGui::IsItemVisible()) {
        const auto min = ImGui::GetItemRectMin();
        const ImVec2 center(min.x + side * 0.52f, min.y + side * 0.54f);
        const float radius = side * 0.21f;
        auto* draw = ImGui::GetWindowDrawList();
        const auto color = ImGui::GetColorU32(ImGuiCol_Text);
        draw->PathArcTo(center, radius, -IM_PI * 0.55f, IM_PI * 0.92f, 12);
        draw->PathStroke(color, ImDrawFlags_None, std::max(1.0f, side * 0.075f));
        draw->AddTriangleFilled(ImVec2(center.x - radius * 1.4f, center.y - radius * 0.24f),
            ImVec2(center.x - radius * 0.66f, center.y + radius * 0.06f),
            ImVec2(center.x - radius * 1.15f, center.y + radius * 0.69f), color);
    }
    ImGui::SetItemTooltip("%s", hasSavedValue ? "Restore last saved value" : "Restore initial value");
    ImGui::PopID();
    return clicked;
}

template<class Draw>
inline bool Field(const char* label, ImGuiDataType type, std::span<void* const> components, Draw draw, bool showInputTip = true) {
    wasRestored = false;
    auto& g = *ImGui::GetCurrentContext();
    if (g.CurrentWindow->SkipItems) return false;
    const auto count = components.size();
    const auto size = ImGui::DataTypeGetInfo(type)->Size;
    IM_ASSERT(count * size <= Value{}.size());
    const ImGuiID id = ImGui::GetID(label);
    Value original{}, saved{};
    std::array<const void*, 4> sources{};
    bool needsFallback = false;
    for (std::size_t i = 0; i < count; ++i) {
        std::memcpy(original.data() + i * size, components[i], size);
        sources[i] = SavedAddress(components[i], size);
        needsFallback |= sources[i] == nullptr;
    }
    Entry* observed = nullptr;
    bool hasSavedValue = !needsFallback;
    if (needsFallback) {
        auto& entry = ForDomain(domain)[id];
        if (entry.type != type || entry.count != count)
            entry = {original, original, type, count, false};
        observed = &entry;
        saved = entry.saved;
        hasSavedValue = entry.checkpointed;
    }
    for (std::size_t i = 0; i < count; ++i)
        if (sources[i]) std::memcpy(saved.data() + i * size, sources[i], size);

    const float width = ImGui::CalcItemWidth();
    const float reserve = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(std::max(1.0f, width - reserve));
    const bool oldClickInput = g.IO.ConfigDragClickToInputText;
    g.IO.ConfigDragClickToInputText = true;
    const bool edited = draw();
    g.IO.ConfigDragClickToInputText = oldClickInput;
    ImGuiLastItemData fieldItem = g.LastItemData;
    if (showInputTip && !ImGui::IsItemActive())
        ImGui::SetItemTooltip("Drag to adjust. Double-click or Ctrl+click to type. Enter confirms, Esc cancels.");

    Value current{};
    for (std::size_t i = 0; i < count; ++i) {
        auto* value = current.data() + i * size;
        std::memcpy(value, components[i], size);
        if (!Finite(value, type)) {
            std::memcpy(value, original.data() + i * size, size);
            std::memcpy(components[i], value, size);
        }
    }

    if (!Equal(saved, current, type, count, size)) {
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        if (RestoreButton(id, hasSavedValue)) {
            for (std::size_t i = 0; i < count; ++i)
                std::memcpy(components[i], saved.data() + i * size, size);
            current = saved;
            wasRestored = true;
            fieldItem.StatusFlags |= ImGuiItemStatusFlags_Edited;
        }
    }
    ImGui::EndGroup();
    g.LastItemData = fieldItem;
    if (observed) observed->current = current;
    return wasRestored || (edited && std::memcmp(original.data(), current.data(), count * size) != 0);
}

template<std::size_t N, class T, class Draw>
inline bool Field(const char* label, ImGuiDataType type, T* value, Draw draw, bool showInputTip = true) {
    std::array<void*, N> components{};
    for (std::size_t i = 0; i < N; ++i) components[i] = value + i;
    return Field(label, type, std::span<void* const>(components), draw, showInputTip);
}
} // namespace detail

inline bool SliderFloat(const char* label, float* value, float min, float max,
    const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::SliderFloat(label, value, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool SliderFloatUnclampedInput(const char* label, float* value, float min, float max,
    const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::SliderFloat(label, value, min, max, format, flags);
    });
}

inline bool SliderFloat2(const char* label, float value[2], float min, float max,
    const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
    return detail::Field<2>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::SliderFloat2(label, value, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool SliderInt(const char* label, int* value, int min, int max,
    const char* format = "%d", ImGuiSliderFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_S32, value, [&] {
        return ImGui::SliderInt(label, value, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool SliderAngle(const char* label, float* value, float min = -360.f, float max = 360.f,
    const char* format = "%.0f deg", ImGuiSliderFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::SliderAngle(label, value, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool DragFloat(const char* label, float* value, float speed = 1.f, float min = 0.f, float max = 0.f,
    const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::DragFloat(label, value, speed, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool DragFloat2(const char* label, float value[2], float speed = 1.f, float min = 0.f, float max = 0.f,
    const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
    return detail::Field<2>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::DragFloat2(label, value, speed, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool DragFloat3(const char* label, float value[3], float speed = 1.f, float min = 0.f, float max = 0.f,
    const char* format = "%.3f", ImGuiSliderFlags flags = 0) {
    return detail::Field<3>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::DragFloat3(label, value, speed, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool DragInt(const char* label, int* value, float speed = 1.f, int min = 0, int max = 0,
    const char* format = "%d", ImGuiSliderFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_S32, value, [&] {
        return ImGui::DragInt(label, value, speed, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool DragInt3(const char* label, int value[3], float speed = 1.f, int min = 0, int max = 0,
    const char* format = "%d", ImGuiSliderFlags flags = 0) {
    return detail::Field<3>(label, ImGuiDataType_S32, value, [&] {
        return ImGui::DragInt3(label, value, speed, min, max, format, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool DragFloatRange2(const char* label, float* minimum, float* maximum, float speed = 1.f, float min = 0.f,
    float max = 0.f, const char* format = "%.3f", const char* maxFormat = nullptr, ImGuiSliderFlags flags = 0) {
    const std::array<void*, 2> components{minimum, maximum};
    return detail::Field(label, ImGuiDataType_Float, components, [&] {
        return ImGui::DragFloatRange2(label, minimum, maximum, speed, min, max, format, maxFormat, flags | ImGuiSliderFlags_ClampOnInput);
    });
}

inline bool InputInt(const char* label, int* value, int step = 1, int fast = 100, ImGuiInputTextFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_S32, value, [&] {
        return ImGui::InputInt(label, value, step, fast, flags);
    }, false);
}

inline bool InputFloat(const char* label, float* value, float step = 0.f, float fast = 0.f,
    const char* format = "%.3f", ImGuiInputTextFlags flags = 0) {
    return detail::Field<1>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::InputFloat(label, value, step, fast, format, flags);
    }, false);
}

inline bool ColorEdit3(const char* label, float value[3], ImGuiColorEditFlags flags = 0) {
    return detail::Field<3>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::ColorEdit3(label, value, flags);
    }, false);
}

inline bool ColorEdit4(const char* label, float value[4], ImGuiColorEditFlags flags = 0) {
    return detail::Field<4>(label, ImGuiDataType_Float, value, [&] {
        return ImGui::ColorEdit4(label, value, flags);
    }, false);
}

} // namespace engine::numeric_edit
