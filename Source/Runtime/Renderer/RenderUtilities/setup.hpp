#pragma once
#include "Atmosphere.hpp"

#include <volk/volk.h>
#include "../../Rhi/vulkan_window.hpp"
#include "../../Rhi/vkobject.hpp"
#include "../../Rhi/vkimage.hpp"
#include "camera.hpp"
#include "Ibl.hpp"
#include "RenderParameters.hpp"
#include <array>
#include <cstddef>
#include <vector>
#include "light.hpp"
#include "DirectionalShadowCache.hpp"
#include <string>

namespace lut = labut2;
constexpr std::uint32_t kShadowMapResolution = engine::kDirectionalShadowMapResolution;
constexpr std::uint32_t kCascadeCount = 4;

namespace engine {
	enum class LightType : uint32_t;

}


// A snapshot of exactly what the rigid depth pass consumes. Vulkan handles are
// borrowed, never dereferenced on a cache hit and never used to own resources.
struct ShadowLayerHistory {
	struct Caster {
		glm::mat4 transform;
		VkBuffer positions, texCoords, indices;
		VkDescriptorSet material;
		uint32_t indexCount;
		uint32_t meshIndex, materialIndex;
		bool operator==(const Caster&) const = default;
	};
	struct Key {
		glm::mat4 lightVP;
		glm::vec2 bias;
		uint64_t resourceRevision, lightEntityId;
		float gpuPixelError = 0;
		bool gpu = false;
		uint64_t staticRevision = 0;
		bool operator==(const Key&) const = default;
	};
	Key key{};
	std::vector<Caster> casters;
	std::vector<Caster> moving;
	std::vector<uint8_t> gpuMask, nextMask;
	uint64_t selectionGeneration = 0;
	uint32_t gpuCount = 0;
	engine::SunDepthHistory depth;
	lut::Image staticDepth;
	bool initialized = false, allocationFailed = false;
	bool valid = false;
	bool EnsureStorage(VmaAllocator allocator, uint32_t resolution);
};

struct ShadowMapResources {
	lut::ImageWithView mainArray;
	std::array<lut::ImageView, kCascadeCount> layerViews;
	uint32_t resolution = 0;
	VmaAllocator allocator{};
	// One history per directional layer. Replacing the backing image resets all three.
	std::array<ShadowLayerHistory, kCascadeCount - 1> mainHistory;
};


namespace glsl {
	struct SceneUniform {
		glm::mat4 camera;
		glm::mat4 projection;
		glm::mat4 projCam;
		glm::vec4 cameraPos;
		engine::GpuLight lights[16];

		glm::vec4 lightPos;
		glm::vec4 lightColor;

		uint32_t lightCount;
		uint32_t renderMode;

		uint32_t iblEnabled; // <--- 【修改】：把 _pad0 替换为 iblEnabled
		float deferredSky{}; // Main view diffuse sky fraction handled by GI.

		glm::mat4 lightVP[4];
		glm::vec4 cascadeSplits;
		glm::vec4 portalClipPlane;
		EnvironmentParameters environment;
		engine::DirectionalShadowGpu directionalShadow;
		CheckpointWaveParameters checkpointWave;
		CheckpointDustMotion checkpointDust;
		glm::vec4 portalViewport{0.0f};
		glm::vec4 occlusionTargetAndRadius{0.0f}; // world position and radius at target depth
        engine::AtmosphereData atmosphere{};
        glm::vec4 sunDisk{}; // angular radius, disk, halo, lens flare
        glm::vec4 sunLens{}; // ghosts, streak, background gain, temporal resolve mode
        uint32_t sampledDiffuseMask{}; // Main Deferred view only. One bit per light.
        uint32_t localVisibilityMask{}; // Low 16 light slots, high 16 penumbra settings
        float localVisibilityDistance{};
        uint32_t localVisibilityQuality{}; // UNORM16 reuse + UNORM16 light radius
	};
    static_assert(offsetof(SceneUniform, environment) == 1568 && offsetof(SceneUniform, directionalShadow) == 1600 &&
        offsetof(SceneUniform, checkpointWave) == 1632 && offsetof(SceneUniform, checkpointDust) == 1664 &&
        offsetof(CheckpointDustMotion, history) == 16 && offsetof(SceneUniform, portalViewport) == 2192 &&
        offsetof(SceneUniform, occlusionTargetAndRadius) == 2208 && offsetof(SceneUniform, atmosphere) == 2224 &&
        offsetof(SceneUniform, lightPos) == 1232 && offsetof(SceneUniform, lightColor) == 1248 &&
        offsetof(SceneUniform, sunDisk) == 2288 && offsetof(SceneUniform, sunLens) == 2304 &&
        offsetof(SceneUniform, sampledDiffuseMask) == 2320 && offsetof(SceneUniform, localVisibilityMask) == 2324 &&
        offsetof(SceneUniform, localVisibilityDistance) == 2328 &&
        offsetof(SceneUniform, localVisibilityQuality) == 2332 && sizeof(SceneUniform) == 2336);
}

namespace cfg
{
	// Compiled shader code for the graphics pipeline
	// See sources in a12/shaders/*. 
#	define SHADERDIR_ "Assets/Shaders/spirv/"
	constexpr char const* kVertShaderPath = SHADERDIR_ "default.vert.spv";
	constexpr char const* kInstancedVertShaderPath = SHADERDIR_ "default_instanced.vert.spv";
	constexpr char const* kFragShaderPath = SHADERDIR_ "default.frag.spv";
	
	constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;

	constexpr char const* kAlphaVertShaderPath = SHADERDIR_ "default.vert.spv";
	constexpr char const* kAlphaFragShaderPath = SHADERDIR_ "alpha.frag.spv";
	
	constexpr char const* kDebugVertShaderPath = SHADERDIR_ "debug.vert.spv";
	constexpr char const* kDebugMipFragShaderPath = SHADERDIR_ "debug_mip.frag.spv";
	constexpr char const* kDebugDepthFragShaderPath = SHADERDIR_ "debug_depth.frag.spv";
	constexpr char const* kDebugDerivFragShaderPath = SHADERDIR_ "debug_deriv.frag.spv";
	constexpr char const* kDebugAlbedoFragShaderPath = SHADERDIR_ "debug_albedo.frag.spv";
	constexpr char const* kDebugShadowFragShaderPath = SHADERDIR_ "debug_shadow.frag.spv";
	constexpr char const* kDebugWireframeFragShaderPath = SHADERDIR_ "debug_wireframe.frag.spv";
	constexpr char const* kDebugBufferFragShaderPath = SHADERDIR_ "debug_buffer.frag.spv";
	constexpr char const* kFullscreenVertShaderPath = SHADERDIR_ "fullscreen.vert.spv";
	constexpr char const* kFullscreenFragShaderPath = SHADERDIR_ "fullscreen.frag.spv";

	constexpr char const* kOverdrawFragShaderPath = SHADERDIR_ "overdraw.frag.spv";
	constexpr char const* kPassthroughFragShaderPath = SHADERDIR_ "passthrough.frag.spv";

	// p2_1.5 shadow mapping
	constexpr char const* kShadowVertShaderPath = SHADERDIR_ "shadowmap.vert.spv";
	constexpr char const* kShadowInstancedVertShaderPath = SHADERDIR_ "shadowmap_instanced.vert.spv";
	constexpr char const* kShadowGpuVertShaderPath = SHADERDIR_ "shadowmap_gpu.vert.spv";
	constexpr char const* kShadowFragShaderPath = SHADERDIR_ "shadowmap.frag.spv";
	constexpr char const* kShadowSkinnedVertShaderPath = SHADERDIR_ "shadowmap_skinned.vert.spv";
	constexpr VkFormat kShadowMapFormat = VK_FORMAT_D32_SFLOAT;
	
	//Particle shaders
	constexpr char const* kParticleVertShaderPath = SHADERDIR_"particles.vert.spv";
	constexpr char const* kParticleFragShaderPath = SHADERDIR_"particles.frag.spv";

	//

	constexpr char const* kCompositeVertShaderPath = SHADERDIR_ "composite.vert.spv";
	constexpr char const* kComShaderPath = SHADERDIR_ "composite.frag.spv";

	//Debug Line
	constexpr char const* kDebugLineVertShaderPath = SHADERDIR_"debug_line.vert.spv";
	constexpr char const* kDebugLineFragShaderPath = SHADERDIR_"debug_line.frag.spv";


	constexpr char const* kSpeedPostFragShaderPath = SHADERDIR_"speed_postprocess.frag.spv";
	constexpr char const* kFocusVolumeFragShaderPath = SHADERDIR_"focus_volume.frag.spv";
	constexpr char const* kPortalWaveMaskPath = "Textures/PortalWaveCells.png";
	constexpr uint32_t kPortalWaveMaskSize = 128;
	constexpr char const* kPortalGroundVertShaderPath = SHADERDIR_"portal_ground_wave.vert.spv";
	constexpr char const* kPortalGroundFragShaderPath = SHADERDIR_"portal_ground_wave.frag.spv";
	constexpr char const* kPortalWaveSurfaceFragShaderPath = SHADERDIR_"portal_wave_surface.frag.spv";

	//skybox
	constexpr char const* skyboxVertShaderPath = SHADERDIR_"skybox.vert.spv";
	constexpr char const* skyboxFragShaderPath = SHADERDIR_"skybox.frag.spv";
	// Skeletal skinning
	constexpr char const* kSkinnedVertShaderPath = SHADERDIR_"skinned.vert.spv";
	constexpr char const* kPortalVertShaderPath = SHADERDIR_ "portal.vert.spv";
	constexpr char const* kPortalShardVertShaderPath = SHADERDIR_ "portal_shard.vert.spv";
	constexpr char const* kPortalShardFragShaderPath = SHADERDIR_ "portal_shard.frag.spv";
	constexpr char const* kPortalBackfaceVertShaderPath = SHADERDIR_ "portal_backface.vert.spv";
	constexpr char const* kPortalBackfaceFragShaderPath = SHADERDIR_ "portal_backface.frag.spv";
	constexpr char const* kPortalBackfaceDepthFragShaderPath = SHADERDIR_ "portal_backface_depth.frag.spv";
	constexpr char const* kPortalFragShaderPath = SHADERDIR_ "portal.frag.spv";
	// 【新增】：SSR 屏幕空间反射
	constexpr char const* kSsrFragShaderPath = SHADERDIR_ "ssr.frag.spv";
	constexpr char const* kSsaorFragShaderPath = SHADERDIR_ "ssao.frag.spv";

#	undef SHADERDIR_

	//particle textures
	constexpr char const* RocketFlameTexture = "Assets/Textures/fire/F2.PNG";
	constexpr char const* ParticleTextures[] = {
	"Assets/Textures/MainMenu_Bg.png",
	"Assets/Textures/fire.png",
	"Assets/Textures/aa.png",
	"Assets/Textures/fire5.png",
	"Assets/Textures/ww.png",
	"Assets/Textures/particleIcon.png",
	RocketFlameTexture,
	};

}

struct ImageAndView
{
	VkImage image;
	VkImageView view;
};


// =====================================================================
// 1. 【核心修改】主场景描述符布局 (Set 0)
// 原本只有：Binding 0 = UBO, Binding 1 = ShadowMap
// 现在新增：Binding 2 = Skybox Cubemap (用于 PBR 金属环境反射采样)
// =====================================================================
lut::DescriptorSetLayout create_scene_descriptor_layout(lut::VulkanWindow const& aWindow);

// =====================================================================
// 2. 【核心新增】用于 IBL 预过滤环境贴图（可选：如果你使用高级烘焙天空盒，建议留出接口）
// =====================================================================


// 如果你要从外部加载单独的 HDR/Cube 纹理作为 PBR 采样，可以在此处添加辅助创建声明：
lut::ImageWithView create_skybox_cubemap(lut::VulkanWindow const& aWindow, lut::Allocator const& aAllocator, std::string const& aPath);
lut::DescriptorSetLayout create_object_descriptor_layout( lut::VulkanWindow const& );
lut::DescriptorSetLayout create_post_proc_descriptor_layout( lut::VulkanWindow const& );

lut::ImageWithView create_depth_buffer( lut::VulkanWindow const&, lut::Allocator const&, VkExtent2D extent = {}, VkImageUsageFlags extraUsage = 0);
lut::ImageWithView create_offscreen_buffer(lut::VulkanWindow const&, lut::Allocator const&,
	VkImageUsageFlags extraUsage = 0);
lut::ImageWithView create_offscreen_buffer(lut::VulkanContext const&, lut::Allocator const&,
	VkExtent2D extent, VkImageUsageFlags extraUsage = 0,
    VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT);

// 【新增】：创建用于存储世界空间/观察空间法线的 G-Buffer
lut::ImageWithView create_normal_buffer(lut::VulkanWindow const&, lut::Allocator const&, VkExtent2D extent = {});

lut::ImageWithView create_ssao_raw_buffer(lut::VulkanWindow const& aWindow, lut::Allocator const& aAllocator, VkExtent2D extent = {});

lut::ImageWithView create_vis_image(lut::VulkanWindow const&, lut::Allocator const&);

lut::ImageWithView create_vis_image( lut::VulkanWindow const&, lut::Allocator const& );

// p2_1.5 shadow mapping
ShadowMapResources create_shadow_map(lut::VulkanWindow const&, lut::Allocator const&, uint32_t resolution);
lut::Sampler create_shadow_sampler( lut::VulkanWindow const& );

lut::PipelineLayout create_triangle_pipeline_layout( lut::VulkanContext const&, VkDescriptorSetLayout, VkDescriptorSetLayout );
lut::PipelineLayout create_post_proc_pipeline_layout( lut::VulkanContext const&, VkDescriptorSetLayout );
lut::PipelineLayout create_composite_pipeline_layout(lut::VulkanContext const& aContext, VkDescriptorSetLayout aDescriptorLayout);
lut::DescriptorSetLayout create_composite_descriptor_layout(lut::VulkanWindow const& aWindow);
lut::DescriptorSetLayout create_post_image_descriptor_layout(lut::VulkanContext const& aContext,
    VkShaderStageFlags stages = VK_SHADER_STAGE_FRAGMENT_BIT);
lut::PipelineLayout create_scan_drone_layout(const lut::VulkanContext&, VkDescriptorSetLayout depth, VkDescriptorSetLayout scene);
lut::Pipeline create_scan_drone_pipeline(const lut::VulkanWindow&, VkPipelineLayout);
lut::DescriptorSetLayout create_restricted_view_input_layout(lut::VulkanContext const& context);
lut::DescriptorSetLayout create_restricted_view_snapshot_layout(lut::VulkanContext const& context);

lut::Pipeline create_triangle_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkFormat = VK_FORMAT_B8G8R8A8_SRGB, VkSampleCountFlagBits = VK_SAMPLE_COUNT_1_BIT );
lut::Pipeline create_instanced_triangle_pipeline(lut::VulkanWindow const&, VkPipelineLayout, VkFormat,
	VkSampleCountFlagBits = VK_SAMPLE_COUNT_1_BIT);
lut::Pipeline create_gbuffer_pipeline(lut::VulkanWindow const&, VkPipelineLayout, bool local = false);
lut::Pipeline create_instanced_gbuffer_pipeline(lut::VulkanWindow const&, VkPipelineLayout, bool local = false);
lut::Pipeline create_gbuffer_skinned_pipeline(lut::VulkanWindow const&, VkPipelineLayout, bool local = false);
lut::Pipeline create_gbuffer_checkpoint_pipeline(lut::VulkanWindow const&, VkPipelineLayout, bool local = false);
lut::Pipeline create_transparent_pipeline(lut::VulkanWindow const&, VkPipelineLayout);
lut::Pipeline create_transparent_skinned_pipeline(lut::VulkanWindow const&, VkPipelineLayout);
lut::Pipeline create_portal_surface_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkFormat = VK_FORMAT_B8G8R8A8_SRGB, VkSampleCountFlagBits = VK_SAMPLE_COUNT_1_BIT );
bool supports_wireframe(VkPhysicalDevice physicalDevice);
lut::Pipeline create_debug_pipeline( lut::VulkanWindow const&, VkPipelineLayout, char const* aVertPath, char const* aFragPath, VkFormat = VK_FORMAT_B8G8R8A8_SRGB, bool skinned = false, bool accumulate = false, bool depthTest = true, bool wireframe = false );
lut::Pipeline create_alpha_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkFormat = VK_FORMAT_B8G8R8A8_SRGB );
lut::Pipeline create_alpha_pipeline_1_attachment( lut::VulkanWindow const&, VkPipelineLayout, VkFormat = VK_FORMAT_B8G8R8A8_SRGB );
lut::Pipeline create_post_proc_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkDescriptorSetLayout );
lut::Pipeline create_composite_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout);
lut::Pipeline create_overdraw_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkFormat = VK_FORMAT_R8G8B8A8_UNORM, bool skinned = false );
lut::Pipeline create_overshading_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkFormat = VK_FORMAT_R8G8B8A8_UNORM, bool skinned = false );
lut::Pipeline create_vis_resolve_pipeline( lut::VulkanWindow const&, VkPipelineLayout, VkDescriptorSetLayout );
lut::DescriptorSetLayout create_portal_wave_descriptor_layout(lut::VulkanContext const& context);
lut::PipelineLayout create_portal_ground_pipeline_layout(lut::VulkanContext const& context,
	VkDescriptorSetLayout descriptorLayout, VkDescriptorSetLayout materialLayout, VkDescriptorSetLayout sceneLayout);
lut::Pipeline create_portal_ground_pipeline(lut::VulkanWindow const& window, VkPipelineLayout layout);
lut::PipelineLayout create_speed_post_pipeline_layout(lut::VulkanContext const& aContext,
	VkDescriptorSetLayout aDescriptorLayout, VkDescriptorSetLayout aWaveLayout,
	VkDescriptorSetLayout restrictedInputs = VK_NULL_HANDLE, VkDescriptorSetLayout restrictedSnapshot = VK_NULL_HANDLE);
lut::Pipeline create_speed_post_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout, char const* fragPath = cfg::kSpeedPostFragShaderPath);
lut::Pipeline create_restricted_view_snapshot_mask_pipeline(lut::VulkanWindow const& window, VkPipelineLayout layout);
lut::Pipeline create_portal_wave_surface_pipeline(lut::VulkanWindow const& window, VkPipelineLayout layout);
lut::Pipeline create_portal_shard_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout);
lut::Pipeline create_portal_backface_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout);
lut::Pipeline create_portal_backface_depth_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout);
lut::Pipeline create_checkpoint_surface_pipeline(lut::VulkanWindow const& window, VkPipelineLayout layout,
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
// p2_1.5 shadow mapping
lut::Pipeline create_shadow_pipeline( lut::VulkanWindow const&, VkPipelineLayout );
lut::Pipeline create_instanced_shadow_pipeline(lut::VulkanWindow const&, VkPipelineLayout);
lut::Pipeline create_gpu_shadow_pipeline(lut::VulkanWindow const&, VkPipelineLayout);
// Skinned shadow pipeline (uses shadowmap_skinned.vert + shadowmap.frag, 5 vertex bindings)
lut::Pipeline create_shadow_skinned_pipeline( lut::VulkanWindow const&, VkPipelineLayout );

lut::Pipeline create_particle_pipeline(lut::VulkanWindow const&, VkPipelineLayout, VkFormat);

lut::Sampler create_debug_sampler( lut::VulkanWindow const& );
lut::Sampler create_post_proc_sampler( lut::VulkanWindow const&, VkFilter filter = VK_FILTER_LINEAR );


lut::DescriptorSetLayout create_skybox_descriptor_layout(lut::VulkanWindow const& window);
lut::PipelineLayout create_skybox_pipeline_layout(lut::VulkanWindow const& window, VkDescriptorSetLayout dsetLayout);
lut::Pipeline create_skybox_pipeline(lut::VulkanWindow const& window, VkPipelineLayout pipeLayout, VkFormat colorFormat, VkSampleCountFlagBits = VK_SAMPLE_COUNT_1_BIT);

// 【新增】：SSR 描述符布局 (需要绑定 Color, Depth, Normal, 还有 UBO)
lut::DescriptorSetLayout create_ssr_descriptor_layout(lut::VulkanWindow const& aWindow);
// 【新增】：SSR 管线布局
lut::PipelineLayout create_ssr_pipeline_layout(lut::VulkanContext const& aContext, VkDescriptorSetLayout aDescriptorLayout);
// 【新增】：SSR 渲染管线 (输出一张存储了反射倒影的图像)
lut::Pipeline create_ssr_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout);

// =============================================================================
// SSAO (Screen Space Ambient Occlusion) 
// =============================================================================
lut::DescriptorSetLayout create_ssao_descriptor_layout(lut::VulkanContext const& aContext);

lut::PipelineLayout create_ssao_pipeline_layout(lut::VulkanContext const& aContext, VkDescriptorSetLayout aSsaoLayout);

lut::Pipeline create_ssao_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout);



// debug render
lut::Pipeline create_debug_line_pipeline(lut::VulkanWindow const& aWindow, VkPipelineLayout aPipelineLayout, VkFormat aColorFormat);

// ------- Skeletal animation / skinning -------
// Descriptor set layout for the bone-matrices SSBO (set = 2, binding = 0)
lut::DescriptorSetLayout create_bone_descriptor_layout(lut::VulkanContext const& aContext);

// Pipeline layout: [set0=scene, set1=material, set2=bones] + 128-byte push constants
lut::PipelineLayout create_skinned_pipeline_layout(lut::VulkanContext const& aContext,
                                                   VkDescriptorSetLayout aSceneLayout,
                                                   VkDescriptorSetLayout aObjectLayout,
                                                   VkDescriptorSetLayout aBoneLayout);

// Skinned opaque pipeline (uses skinned.vert.spv + default.frag.spv, 5 vertex bindings)
lut::Pipeline create_skinned_pipeline(lut::VulkanWindow const& aWindow,
                                      VkPipelineLayout aPipelineLayout,
                                      VkFormat aColorFormat = VK_FORMAT_B8G8R8A8_SRGB,
                                      VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);

// Skinned alpha-masked pipeline
lut::Pipeline create_skinned_alpha_pipeline(lut::VulkanWindow const& aWindow,
                                            VkPipelineLayout aPipelineLayout,
                                            VkFormat aColorFormat = VK_FORMAT_B8G8R8A8_SRGB);
