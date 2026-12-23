#pragma once
#include <memory>
namespace engine { class GameScene; }

namespace badminton {
std::unique_ptr<engine::GameScene> createMatchScene();
std::unique_ptr<engine::GameScene> createRacketScene();
}
