#pragma once

#include "../../Scene/MaterialInstance.hpp"
#include <cstdint>

namespace engine {
// std140, material set 1 binding 8. Keep the 128-byte draw push constants
// available for transforms, cutouts, skinning and both portal clip planes.
struct alignas(16) MaterialUniform {
    glm::vec4 strengths;
    glm::vec4 specular;

    explicit MaterialUniform(const MaterialProperties& p = MaterialProperties::Legacy())
        : strengths(p.normalScale, p.occlusionStrength, p.emissiveStrength, p.ior),
          specular(p.specularColorFactor, p.specularFactor) {}
};
static_assert(sizeof(MaterialUniform) == 32);
inline constexpr uint32_t kMaterialTextureCount = 8;
}
