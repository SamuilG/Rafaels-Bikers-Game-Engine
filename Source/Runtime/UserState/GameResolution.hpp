#pragma once

#include <array>

namespace engine {

struct GameResolution {
    int width = 0;
    int height = 0;

    constexpr bool IsAutomatic() const { return width == 0 && height == 0; }
    constexpr bool IsValid() const {
        return IsAutomatic() || (width >= 640 && height >= 360 && width <= 7680 && height <= 4320);
    }
    constexpr bool operator==(const GameResolution&) const = default;
};

inline constexpr std::array<GameResolution, 5> kGameResolutions{{
    {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}
}};

} // namespace engine
