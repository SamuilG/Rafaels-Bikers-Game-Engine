#pragma once

#include <volk/volk.h>
#if !defined(GLFW_INCLUDE_NONE)
#	define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include "../../Rhi/angle.hpp"
#include "../../UserState/CameraController.hpp"
#include "light.hpp"

namespace lut = labut2;
namespace glsl {
	struct SceneUniform; // 告诉编译器这个结构体存在，具体定义稍后再看
}
namespace cfg
{
	constexpr float kCameraNear  = 0.1f;
	constexpr float kCameraFar   = 1000.f;
	constexpr auto kCameraFov    = labut2::literals::operator""_degf(60.0);

	constexpr float kPortalSurfaceHalfDepth = 0.04f;
	constexpr float kPortalCameraClipSafetyMargin = 0.06f;
	
	constexpr float kCameraBaseSpeed = 2.0f;
	constexpr float kCameraFastMult = 5.f;
	constexpr float kCameraSlowMult = 0.05f;
	constexpr float kCameraMouseSensitivity = 0.005f;
}



namespace engine {
	struct EditorState;
}


namespace engine { class InputSystem; }

void update_camera(engine::CameraController& controller, const engine::PlayerState& player,
    const engine::EditorState& editor, float dt, engine::InputSystem* inputSys, bool allowZoomOut = true);

void update_scene_uniforms(glsl::SceneUniform& aSceneUniforms, std::uint32_t aFramebufferWidth, std::uint32_t aFramebufferHeight, const engine::CameraState& camera, int renderMode);
void update_directional_shadows(glsl::SceneUniform& uniforms, const engine::DirectionalLightState& light,
    float nearPlane, float farPlane, uint32_t resolution = engine::kDirectionalShadowMapResolution);



