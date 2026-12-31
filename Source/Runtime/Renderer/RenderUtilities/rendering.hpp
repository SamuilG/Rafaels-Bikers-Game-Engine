#pragma once

#include <volk/volk.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>
#include <memory>
#include <future>
#include <optional>
#include <span>
#include <unordered_map>

#include "setup.hpp"
#include "AntiAliasing.hpp"
#include "AoTraceParameters.hpp"
#include "VolumetricLighting.hpp"
#include "PortalShadowCache.hpp"
namespace engine { class PathTracer; }
namespace engine { struct RigidInstancing; class RayQueryScene; class DdgiRenderer; class StaticEmitterRenderer; class SunGpuDraw; struct SunShadowStatistics; class RayReflections; }
#include "../../Scene/PortalShardEmitter.hpp"
#include "camera.hpp"
#include "../../Rhi/vkobject.hpp"
#include "../../Rhi/vulkan_window.hpp"
#include "../../Rhi/GpuFrameTimer.hpp"
#include "../../Rhi/GpuPassTimer.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Scene/SceneManager.hpp"
#include "../../Particle/ParticleSystem.hpp"
#include "../../Debug/DebugRenderer.hpp"
#include "../../UserState/SceneScannerSettings.hpp"

namespace lut = labut2;
namespace engine { class FrameGraph; class DeferredRendering; class SceneComposition; class Bloom; struct BloomSettings; struct ScreenSpaceGiFrame; class DlssPass; class EyeAdaptationMeter; }
namespace engine { class SsrDepthHierarchy; class SceneScanCapture; class ScanPointCloudDraw; class RestrictedPlayerDepth; }
namespace engine { class SceneScanSmoothing; }

struct SceneScanFrame {
	engine::SceneScanCapture& capture;
	const engine::ScanPointCloudDraw& draw;
	glm::mat4 projection;
	bool captureRequested;
	bool emitting;
	bool gaussianCapture;
	std::size_t frameSlot;
	engine::SceneScannerSettings settings;
	engine::SceneScanSmoothing* smoothing = nullptr;
};

struct RestrictedViewSnapshot {
	lut::ImageWithView depth;
	lut::Buffer parameters;
	lut::DescriptorPool pool;
	VkDescriptorSet descriptor{};
	VkExtent2D extent{};
};

struct RestrictedPlayerView {
	VkPipeline pipeline;
	VkPipelineLayout layout;
	VkDescriptorSet inputs;
	glm::vec3 playerPosition;
	engine::RestrictedPlayerDepth* depth;
	std::span<const RenderBatch> rigid;
	std::span<const RenderBatch> skinned;
	std::span<const RestrictedViewSnapshot> snapshots;
	ImageAndView revealMask{};
	VkPipeline revealMaskPipeline{};
};

struct RestrictedViewDepthCapture {
	ImageAndView target;
};

struct ScanDroneFrame {
	VkPipeline pipeline{};
	VkPipelineLayout layout{};
	VkDescriptorSet inputs{};
	glm::mat4 worldFromDrone{1.0f};
	glm::mat4 projection{1.0f};
	engine::RestrictedPlayerDepth* terrain{};
	bool refresh{};
	std::vector<RenderBatch> batches;
};

struct PortalShardPass {
	std::span<const engine::PortalShardVisual> shards;
	VkImage sceneCopy;
	VkPipeline pipeline;
	VkDescriptorSet sceneCopyDescriptor;
	std::array<const glm::mat4*, 2> portalSurfaces;
	VkDescriptorSet portalSceneCopyDescriptor;
	VkPipeline backfacePipeline;
	ImageAndView ssaoDepth;
	VkPipeline backfaceDepthPipeline;
	VkDescriptorSet backfaceSsaoDescriptor;
	const glm::mat4* skipMainExit = nullptr;
};

struct SsaoPass {
	ImageAndView output;
	VkPipeline tracePipeline;
	VkPipelineLayout layout;
	VkDescriptorSet traceDescriptor;
	bool enabled;
	bool gtao = false;
	engine::AoTraceParameters parameters{};
	ImageAndView halfOutput{};
	VkExtent2D halfExtent{};
	VkPipeline upsamplePipeline = VK_NULL_HANDLE;
	VkDescriptorSet upsampleDescriptor = VK_NULL_HANDLE;
	ImageAndView restrictedOutput{};
	const ImageAndView& RestrictedInput() const { return restrictedOutput.image ? restrictedOutput : output; }
};

struct CheckpointSurfacePass {
	static constexpr glm::vec4 strike{0.14f, 0.62f, 0.0f, 0.0f}; // Crown and road contact times.
	std::span<const engine::CheckpointSurfaceParticle> particles;
	bool upload;
	VkBuffer buffer;
	VkPipeline pipeline;
	VkPipelineLayout layout;
	VkDescriptorSet descriptor;
	glm::vec4 crownAndHeight; // Local crown, distance down to wheels. w is zero after placement.
	glm::vec3 groundOffset;
	glm::vec3 groundNormal;
};

struct VolumetricLightingFrame {
	const engine::VolumetricLighting& renderer;
	const engine::VolumetricLightingSettings& settings;
	std::array<const engine::VolumetricLighting::PortalTarget*, 2> portals{};
	std::array<float, 2> portalWeights{};
	engine::VolumetricLightSelection lights{};
};

struct PortalRenderResolution {
    VkExtent2D primary[2], nested[2];
    glm::vec4 aperture[2]{{0, 0, 1, 1}, {0, 0, 1, 1}};
};

// Leave room for filtering and refraction outside the sampled rectangle.
inline constexpr float kPortalGuardUV = 0.02f;

inline constexpr uint32_t PortalShadowCacheResolution(uint32_t layerResolution) {
    return std::min(layerResolution, 2048u);
}

struct PortalFarShadowTarget {
    VkImage image = VK_NULL_HANDLE;
    engine::PortalFarShadowHistory* history = nullptr;
    bool* initialized = nullptr;
};

using MainShadowCasters = std::array<std::vector<const RenderBatch*>, kCascadeCount - 1>;

struct PortalDirectionalShadowPass {
    std::array<PortalFarShadowTarget, 2> roots{};
    uint64_t resourceRevision = 0;
    uint64_t skinFingerprint = 0;
    uint64_t lightEntityId = 0;
    const MainShadowCasters* mainCasters = nullptr;
    std::array<engine::SunCasterSelection, kCascadeCount - 1> selections{};
    engine::SunGpuDraw* gpu = nullptr;
    VkPipeline gpuPipeline{};
    float gpuPixelError = 0;
    uint64_t staticRevision = 0;
    engine::SunShadowStatistics* stats = nullptr;
    bool separateStatic = false;
    static constexpr size_t minGpuCasters = 2048;
};

struct PortalGroundDraw {
	uint32_t materialIndex;
	uint32_t firstSlab;
	uint32_t slabCount;
};

struct PortalNestedView {
	glsl::SceneUniform camera;
	std::vector<RenderBatch> batches;
	glm::vec4 aperture{0, 0, 1, 1};
};

using PortalNestedViews = std::array<std::optional<PortalNestedView>, 2>;

struct PortalGroundPass {
	engine::PortalWaveVisual wave;
	VkDescriptorSet descriptor;
	VkBuffer groundBuffer;
	VkBuffer groundMaterialBuffer;
	float groundSpacing = 0.0f;
	std::span<const float> groundUpload;
	std::span<const glsl::PortalGroundMaterialMapping> groundMaterialUpload;
	std::span<const PortalGroundDraw> groundDraws;
};

struct PortalWavePass {
	PortalGroundPass crossing;
	PortalGroundPass checkpoint;
	VkImage maskImage;
	VkImage sceneCopy;
	VkPipeline groundPipeline;
	VkPipelineLayout groundLayout;
	std::array<VkDescriptorSet, 4> portalDescriptors;
	VkPipeline surfacePipeline;
	VkImage portalSceneCopy = VK_NULL_HANDLE;
	// Camera post reuses binding 3 for the previous aperture instead of refraction.
	VkDescriptorSet cameraDescriptor = VK_NULL_HANDLE;
	VkImage handoffMask = VK_NULL_HANDLE;
	VkExtent2D handoffExtent{};
	bool captureHandoff = false;
};

namespace engine {
// The platform thread owns ImGui and its command pool. A slot can only be
// recorded again after the same fence as its primary command buffer.
class UiCommandStream {
public:
    VkCommandBuffer Record(const lut::VulkanWindow&, std::size_t slot);
private:
    lut::CommandPool mPool;
    std::vector<VkCommandBuffer> mCommands;
};

struct UiRecording {
    VkClearColorValue clear;
    bool srgb;
    std::future<VkCommandBuffer> commands;
};
}

void record_commands(
	VkCommandBuffer aCmdBuff,
	VkPipeline aGraphicsPipe,
	ImageAndView const& aSwapchainAttach,
	ImageAndView const& aDepthAttach,
	VkExtent2D const& aImageExtent,
	VkExtent2D const& aSwapchainExtent,
	VkBuffer aSceneUBO,
	glsl::SceneUniform const& aSceneUniform,
	VkPipelineLayout aGraphicsLayout,
	VkDescriptorSet aSceneDescriptors,
	std::vector<lut::Buffer> const& aMeshPositions,
	std::vector<lut::Buffer> const& aMeshTexCoords,
	std::vector<lut::Buffer> const& aMeshNormals,
	std::vector<lut::Buffer> const& aMeshIndices,
	std::vector<EngineMesh> const& aMeshInfos,
	std::vector<EngineMaterial> const& aMaterials,
	std::vector<VkDescriptorSet> const& aMaterialDescriptors,
	std::vector<RenderBatch> const& aBatches,
	// Independent of main/portal camera visibility; includes offscreen casters.
	std::vector<RenderBatch> const& aShadowBatches,
	engine::Bloom& aBloom,
	VkPipeline aCompositePipe,
	VkPipelineLayout aCompositeLayout,
	VkDescriptorSet aCompositeDS,
	ImageAndView const& aOffscreenColor,
	ImageAndView const& aBrightColor,
	ImageAndView const& aNormalImage,   // <--- 【新增】法线缓冲
	ImageAndView const& aSsrOutput,     // <--- 【新增】SSR 结果输出缓冲
	VkPipeline aSsrPipe,                // <--- 【新增】
	VkPipelineLayout aSsrLayout,        // <--- 【新增】
	VkDescriptorSet aSsrDS,             // <--- 【新增】
	const SsaoPass& aSsao,
	// ==============================================================
	bool aSsrEnabled,
	ImageAndView const& aCompositeOutput, // modified from aFinalSceneColor; used for bloom transfer
	VkClearColorValue aClearColor,
	float aBloomStrength,
	engine::BloomSettings const& aBloomSettings,
	float aExposure,
	engine::ToneMappingSettings const& aToneMapping,
	bool aEditorBackdrop,
	VkPipeline aBufferViewPipe,
	VkPipelineLayout aBufferViewLayout,
	VkDescriptorSet aBufferViewDS,

	// ==============================================================
	// 极速后处理效果
	// ==============================================================
	VkPipeline aSpeedPipe,
	VkPipelineLayout aSpeedLayout,
	VkDescriptorSet aSpeedDesc,
	const glsl::CameraPostParameters& aCameraEffects,
	const glsl::FocusVolumeParameters* aFocusVolume,
	const PortalWavePass& aPortalWave,
	ImageAndView const& aFinalSceneColor, // 最终场景渲染缓冲区（输出到 ImGui）
	// ==============================================================

	// --- 原有后处理/阴影/粒子参数 ---
	VkPipeline aPostProcPipe,
	VkDescriptorSet aPostProcDescriptors,
	VkPipelineLayout aPostProcLayout,
	VkPipeline aShadowPipe,
	ShadowMapResources& aShadows,
	bool particlesEnabled,
	VkPipeline particlePipe,
	const std::vector<std::unique_ptr<ParticleSystem>>& allParticles,
	VkPipeline aDebugLinePipe,
	engine::DebugRenderer& aDebugRenderer,
	// --- Skeletal skinning (optional; pass VK_NULL_HANDLE to skip) ---
	VkPipeline aSkinnedPipe                                          = VK_NULL_HANDLE,
	VkPipelineLayout aSkinnedPipeLayout                              = VK_NULL_HANDLE,
	VkDescriptorSet  aBoneDescriptorSet                              = VK_NULL_HANDLE,
	const std::unordered_map<uint32_t, lut::Buffer>* aMeshJoints    = nullptr,
	const std::unordered_map<uint32_t, lut::Buffer>* aMeshWeights   = nullptr,
	const std::vector<RenderBatch>*                  aSkinnedBatches = nullptr,
	VkPipeline aSkinnedShadowPipe                                    = VK_NULL_HANDLE,

	// 在 record_commands 的最后追加：
	VkPipeline skyboxPipe = VK_NULL_HANDLE,
	VkPipelineLayout skyboxPipeLayout = VK_NULL_HANDLE,
	VkDescriptorSet skyboxDescSet = VK_NULL_HANDLE,
	VkBuffer skyboxVBO = VK_NULL_HANDLE,
	float backgroundEv = 0.f,

	bool aPortalEnabled = false,
	glsl::SceneUniform const* aPortalSceneUniform = nullptr,
	PortalNestedViews const* aPortalNestedViews = nullptr,
	const std::vector<RenderBatch>* aPortalBatches = nullptr,
	ImageAndView const* aPortalColor = nullptr,
	ImageAndView const* aPortalBright = nullptr,
	ImageAndView const* aPortalNormal = nullptr,
	ImageAndView const* aPortalDepth = nullptr,
	ImageAndView const* aPortalRecursiveColor = nullptr,
	ImageAndView const* aPortalRecursiveBright = nullptr,
	ImageAndView const* aPortalRecursiveNormal = nullptr,
	ImageAndView const* aPortalRecursiveDepth = nullptr,
	VkPipeline aPortalSurfacePipe = VK_NULL_HANDLE,
	VkDescriptorSet aPortalSurfaceDesc = VK_NULL_HANDLE,
	VkDescriptorSet aPortalRecursiveSurfaceDesc = VK_NULL_HANDLE,
	uint32_t aPortalMeshIndex = UINT32_MAX,
	glm::mat4 const* aPortalSurfaceTransform = nullptr,

	bool aPortal2Enabled = false,
	glsl::SceneUniform const* aPortal2SceneUniform = nullptr,
	PortalNestedViews const* aPortal2NestedViews = nullptr,
	const std::vector<RenderBatch>* aPortal2Batches = nullptr,
	ImageAndView const* aPortal2Color = nullptr,
	ImageAndView const* aPortal2Bright = nullptr,
	ImageAndView const* aPortal2Normal = nullptr,
	ImageAndView const* aPortal2Depth = nullptr,
	ImageAndView const* aPortal2RecursiveColor = nullptr,
	ImageAndView const* aPortal2RecursiveBright = nullptr,
	ImageAndView const* aPortal2RecursiveNormal = nullptr,
	ImageAndView const* aPortal2RecursiveDepth = nullptr,
	VkDescriptorSet aPortal2SurfaceDesc = VK_NULL_HANDLE,
	VkDescriptorSet aPortal2RecursiveSurfaceDesc = VK_NULL_HANDLE,
	glm::mat4 const* aPortal2SurfaceTransform = nullptr,
	float aPortalEffectTime = 0.0f,
	const lut::GpuFrameTimer* aGpuTimer = nullptr,
	std::uint32_t aGpuTimerSlot = 0,
	const engine::AntiAliasingFrame* aAntiAliasing = nullptr,
	engine::FrameGraph* aFrameGraph = nullptr,
	const PortalShardPass* aPortalShards = nullptr,
	const CheckpointSurfacePass* aCheckpointSurface = nullptr,
	engine::DeferredRendering* aDeferred = nullptr,
	engine::SceneComposition* aComposition = nullptr,
	lut::GpuPassTimer* aPassTimer = nullptr,
	const engine::ScreenSpaceGiFrame* aGi = nullptr,
	engine::DlssPass* aDlss = nullptr,
	engine::TemporalAntiAliasing* aDlssTemporal = nullptr,
	engine::EyeAdaptationMeter* aEyeMeter = nullptr,
	const VolumetricLightingFrame* aVolumetric = nullptr,
	const PortalRenderResolution* aPortalResolution = nullptr,
	const PortalDirectionalShadowPass* aPortalShadows = nullptr,
	const engine::SsrDepthHierarchy* aSsrDepthHierarchy = nullptr,
	const SceneScanFrame* aSceneScan = nullptr,
	const RestrictedPlayerView* aRestrictedView = nullptr,
	const RestrictedViewDepthCapture* aRevealCapture = nullptr,
	const engine::RigidInstancing* aInstancing = nullptr,
	engine::RayQueryScene* aRayQuery = nullptr,
	engine::DdgiRenderer* aDdgi = nullptr,
	engine::StaticEmitterRenderer* aEmitters = nullptr,
	engine::UiRecording* aUi = nullptr,
	engine::RayReflections* aReflections = nullptr,
	const ScanDroneFrame* aDrone = nullptr,
	engine::PathTracer* aPathTracer = nullptr
);


void submit_commands(
	lut::VulkanContext const& aContext,
	VkCommandBuffer aCmdBuff,
	VkFence aFence,
	VkSemaphore aWaitSemaphore,
	VkSemaphore aSignalSemaphore
);

void present_results(
	VkQueue aPresentQueue,
	VkSwapchainKHR aSwapchain,
	std::uint32_t aImageIndex,
	VkSemaphore aRenderFinished,
	bool& aNeedToRecreateSwapchain
);
