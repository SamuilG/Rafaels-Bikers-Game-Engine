#pragma once
#include <glm/glm.hpp>
#include "SceneMutableAccess.hpp"

struct LocalTransform { glm::mat4 matrix; };
struct WorldTransform { glm::mat4 matrix; };

template<> inline LocalTransform* flecs::entity_view::try_get_mut<LocalTransform>() const {
    return engine::MutableSceneComponent<LocalTransform, true, false>(*this);
}
template<> inline WorldTransform* flecs::entity_view::try_get_mut<WorldTransform>() const {
    return engine::MutableSceneComponent<WorldTransform, true>(*this);
}
