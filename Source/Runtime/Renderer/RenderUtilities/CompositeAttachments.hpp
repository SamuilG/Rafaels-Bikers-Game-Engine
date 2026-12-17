#pragma once
#include <volk/volk.h>
#include <array>

// The full-screen triangle tests solar visibility once per vertex. The
// fragment stage only consumes the resulting coverage and lens parameters.
inline constexpr std::array<VkDescriptorSetLayoutBinding, 7> CompositeDescriptorBindings() {
    constexpr auto texture = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    constexpr auto buffer = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    return {{
        {0, texture, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, // Scene
        {1, texture, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, // Bloom
        {2, buffer,  1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, // Mosaic
        {3, texture, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, // SSR
        {4, texture, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, // AO
        {5, texture, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},   // Resolved depth
        {6, buffer,  1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}    // SceneUniform
    }};
}
