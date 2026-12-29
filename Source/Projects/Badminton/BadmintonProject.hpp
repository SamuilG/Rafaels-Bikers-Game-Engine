#pragma once
#include <cstdint>
#include <functional>
#include <memory>
namespace engine { class GameScene; }

namespace badminton {
// Only the editor's two standalone test windows receive this rendezvous.
// Gameplay still runs through the regular TCP session.
struct LocalOpponent {
    bool host;
    std::function<std::uint16_t()> readPort;
    std::function<void(std::uint16_t)> publishPort;
    std::function<void(bool)> reportConnection;
    std::function<bool(bool)> switchWindow;
    std::function<bool()> receiveControl;
};
std::unique_ptr<engine::GameScene> createLocalScene(bool second,LocalOpponent opponent);
std::unique_ptr<engine::GameScene> createMatchScene();
std::unique_ptr<engine::GameScene> createRacketScene();
}
