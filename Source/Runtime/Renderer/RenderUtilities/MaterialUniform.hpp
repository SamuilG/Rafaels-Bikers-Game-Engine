#pragma once

#include "../../Scene/MaterialInstance.hpp"
#include <cstdint>

namespace engine {
// std140, material set 1 binding 21. Keep the 128-byte draw push constants
// available for transforms, cutouts, skinning and both portal clip planes.
struct alignas(16) MaterialUniform {
    glm::vec4 strengths;
    glm::vec4 specular;
    glm::vec4 coat;
    glm::vec4 sheen;
    glm::vec4 fibers;
    glm::vec4 diffuseTransmission;
    glm::vec4 parallax;
    glm::vec4 volume;
    glm::vec4 absorption;
    glm::vec4 subsurface;
    glm::vec4 film;

    explicit MaterialUniform(const MaterialProperties& p = MaterialProperties::Legacy())
        : strengths(p.normalScale, p.occlusionStrength, p.emissiveStrength, p.ior),
          specular(p.specularColorFactor, p.specularFactor),
          coat(p.clearcoatFactor, p.clearcoatRoughness, p.clearcoatNormalScale, 0.0f),
          sheen(p.sheenColor, p.sheenRoughness),
          fibers(p.anisotropyStrength, p.anisotropyRotation, 0.0f, p.UsesLayers() ? 1.0f : 0.0f),
          diffuseTransmission(p.diffuseTransmissionColor, p.diffuseTransmissionFactor),
          parallax(p.parallaxScale, float(p.parallaxSteps), float(p.heightSource), 0.0f),
          volume(p.transmissionFactor, p.thickness, p.attenuationDistance, p.fadeOutDistance),
          absorption(p.attenuationColor, p.subsurfaceRadius),
          subsurface(p.subsurfaceColor, p.subsurfaceFactor),
          film(p.iridescenceFactor, p.iridescenceIor, p.iridescenceThicknessMin, p.iridescenceThicknessMax) {}
};
static_assert(sizeof(MaterialUniform) == 176);
inline constexpr uint32_t kMaterialTextureCount = 21;
}
