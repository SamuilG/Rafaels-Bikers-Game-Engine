#include "rendering.hpp"
#include "DeferredRendering.hpp"
#include "GpuStaticDraw.hpp"
#include "SunGpuDraw.hpp"
#include "SceneComposition.hpp"
#include "Bloom.hpp"
#include "EyeAdaptationMeter.hpp"
#include "VolumetricLighting.hpp"
#include "ScreenSpaceGi.hpp"
#include "RayQueryScene.hpp"
#include "PathTracer.hpp"
#include "RayReflections.hpp"
#include "DdgiRenderer.hpp"
#include "SsrDepthHierarchy.hpp"
#include "RestrictedPlayerDepth.hpp"
#include "ScanPointCloudDraw.hpp"
#include "SceneScanCapture.hpp"
#include "SceneScanSmoothing.hpp"
#include "DlssPass.hpp"
#include "Transparency.hpp"

#include "../../Rhi/commands.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/to_string.hpp"
#include "setup.hpp"
#include "ViewMode.hpp"
#include "PortalGroundSlabs.hpp"
#include "frustum.hpp"
#include "DirectionalShadowCulling.hpp"
#include "RigidDrawStream.hpp"
#include "../FrameGraphCapture.hpp"
#include "../FrameGraphProfiling.hpp"

#include <glm/glm.hpp>
#include <glm/gtx/transform.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "../../UI/ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <ranges>

struct alignas(16) PortalSurfacePC {
	glm::mat4 transform;
	glm::vec4 portalParams;
};

struct alignas(16) PortalViewPC {
	PortalSurfacePC surface;
	glm::vec4 viewExtents;
};

static PortalViewPC PortalViewConstants(const glm::mat4& transform, float time, float phase,
	VkExtent2D destination, VkExtent2D source) {
	return {{transform, {time, phase, 0.0f, 0.0f}},
		{float(destination.width), float(destination.height), float(source.width), float(source.height)}};
}

struct alignas(16) PortalShardPC {
	glm::mat4 transform;
	glm::vec4 optics;
	glm::vec4 riderCone;
	glm::vec4 riderFade;
};
static_assert(sizeof(PortalShardPC) == 112);

struct alignas(16) PortalBackfacePC {
	PortalSurfacePC surface;
	glm::vec4 clipPlane;
	glm::vec4 viewport{};
};
static_assert(sizeof(PortalViewPC) == 96 && sizeof(PortalBackfacePC) == 112 &&
	offsetof(PortalBackfacePC, clipPlane) == 80 && offsetof(PortalBackfacePC, viewport) == 96);

static constexpr float kPortal2Phase = 5.37f;
static constexpr uint32_t kPortalFacetGridSide = 6;

static std::vector<PortalBackfacePC> FindPortalBackfaces(
	const PortalShardPass& pass, const glsl::SceneUniform& camera, float time, const glm::mat4* skipSurface)
{
	std::vector<PortalBackfacePC> backfaces;
	const auto frustum = engine::BuildFrustum(camera.projCam);
	constexpr glm::vec3 localMin(-0.5f, -0.5f, 0.0f);
	constexpr glm::vec3 localMax(0.5f, 0.5f, 0.0f);
	for (std::size_t portal = 0; portal < pass.portalSurfaces.size(); ++portal) {
		const auto* surface = pass.portalSurfaces[portal];
		if (!surface || (skipSurface && *surface == *skipSurface)) continue;
		const auto relativeCamera = glm::inverse(*surface) * glm::vec4(glm::vec3(camera.cameraPos), 1.0f);
		if (!(relativeCamera.z < 0.0f)) continue;

		const glm::vec4 clip = glm::transpose(*surface) * camera.portalClipPlane;
		const glm::vec3 clipCorner = glm::mix(localMin, localMax, glm::greaterThanEqual(glm::vec3(clip), glm::vec3(0.0f)));
		if (glm::dot(clip, glm::vec4(clipCorner, 1.0f)) < 0.0f) continue;
		glm::vec3 worldMin, worldMax;
		engine::TransformAabb(localMin, localMax, *surface, worldMin, worldMax);
		if (!engine::IntersectsAabb(frustum, worldMin, worldMax)) continue;

		backfaces.push_back({{*surface, {time, portal == 0 ? 0.0f : kPortal2Phase,
			float(kPortalFacetGridSide), 0.0f}}, camera.portalClipPlane});
	}
	std::ranges::sort(backfaces, {}, [&](const auto& backface) {
		return (camera.camera * backface.surface.transform[3]).z;
	});
	return backfaces;
}

// multi-pass rendering
// render scene to offscreen image
// apply post processing and render to swapchain
// function definition

// 鍦?rendering.cpp 椤堕儴鎴栬€?record_commands 鍑芥暟澶栧畾涔夛細
// 涓ユ牸瀵归綈 Shader 鐨?PushConstants 甯冨眬
struct alignas(16) ObjectPC {
	glm::mat4 transform;        // Offset: 0   Size: 64
	glm::vec4 baseColorFactor;  // Offset: 64  Size: 16
	glm::vec4 emissiveFactor;   // Offset: 80  Size: 16  <-- 琛ヤ笂杩欎釜锛屾柟鍧楀氨涓嶇豢浜?
	float metallicFactor;       // Offset: 96  Size: 4
	float roughnessFactor;      // Offset: 100 Size: 4
	float alphaCutoff;          // Offset: 104 Size: 4
	uint32_t boneBaseIndex;     // Offset: 108 Size: 4 (unused for static meshes)
	glm::vec4 clipPlane;        // Offset: 112 Size: 16
};
static_assert(sizeof(ObjectPC) == 128);
static_assert(offsetof(ObjectPC, boneBaseIndex) == 108);
static_assert(offsetof(ObjectPC, clipPlane) == 112);
// 鍦?rendering.cpp 椤堕儴瀹氫箟锛?
VkCommandBuffer engine::UiCommandStream::Record(const lut::VulkanWindow& window, std::size_t slot)
{
    if (!mPool.handle)
        mPool = lut::create_command_pool(window, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
    if (slot >= mCommands.size()) mCommands.resize(slot + 1);
    auto& cmd = mCommands[slot];
    if (!cmd) {
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool = mPool.handle;
        info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        info.commandBufferCount = 1;
        if (auto res = vkAllocateCommandBuffers(window.device, &info, &cmd); res != VK_SUCCESS)
            throw lut::Error("allocate UI commands: {}", lut::to_string(res));
    }

    VkCommandBufferInheritanceRenderingInfo rendering{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &window.swapchainFormat;
    rendering.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    inheritance.pNext = &rendering;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    begin.pInheritanceInfo = &inheritance;
    if (auto res = vkBeginCommandBuffer(cmd, &begin); res != VK_SUCCESS)
        throw lut::Error("begin UI commands: {}", lut::to_string(res));
    imguiRenderer.Render(cmd);
    if (auto res = vkEndCommandBuffer(cmd); res != VK_SUCCESS)
        throw lut::Error("end UI commands: {}", lut::to_string(res));
    return cmd;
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
	std::vector<RenderBatch> const& aShadowBatches,
	engine::Bloom& aBloom,
	VkPipeline aCompositePipe,
	VkPipelineLayout aCompositeLayout,
	VkDescriptorSet aCompositeDS,
	ImageAndView const& aOffscreenColor,
	ImageAndView const& aBrightColor,
	ImageAndView const& aNormalImage,   // <--- 銆愭柊澧炪€戞硶绾跨紦鍐?
	ImageAndView const& aSsrOutput,     // <--- 銆愭柊澧炪€慡SR 缁撴灉杈撳嚭缂撳啿
	VkPipeline aSsrPipe,                // <--- 銆愭柊澧炪€?
	VkPipelineLayout aSsrLayout,        // <--- 銆愭柊澧炪€?
	VkDescriptorSet aSsrDS,             // <--- 銆愭柊澧炪€?
	// ==============================================================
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
	// 鏋侀€熷悗澶勭悊鏁堟灉
	// ==============================================================
	VkPipeline aSpeedPipe,
	VkPipelineLayout aSpeedLayout,
	VkDescriptorSet aSpeedDesc,
	const glsl::CameraPostParameters& aCameraEffects,
	const glsl::FocusVolumeParameters* aFocusVolume,
	const PortalWavePass& aPortalWave,
	ImageAndView const& aFinalSceneColor, // 鏈€缁堝満鏅覆鏌撶紦鍐插尯锛堣緭鍑哄埌 ImGui锛?
	// ==============================================================

	// --- 鍘熸湁鍚庡鐞?闃村奖/绮掑瓙鍙傛暟 ---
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
	VkPipeline aSkinnedPipe,
	VkPipelineLayout aSkinnedPipeLayout,
	VkDescriptorSet  aBoneDescriptorSet,
	const std::unordered_map<uint32_t, lut::Buffer>* aMeshJoints,
	const std::unordered_map<uint32_t, lut::Buffer>* aMeshWeights,
	const std::vector<RenderBatch>* aSkinnedBatches,
	VkPipeline aSkinnedShadowPipe,
	// 鍦?record_commands 鐨勬渶鍚庤拷鍔狅細
	VkPipeline skyboxPipe,
	VkPipelineLayout skyboxPipeLayout,
	VkDescriptorSet skyboxDescSet,
	VkBuffer skyboxVBO,
	float backgroundEv,
	bool aPortalEnabled,
	glsl::SceneUniform const* aPortalSceneUniform,
	PortalNestedViews const* aPortalNestedViews,
	const std::vector<RenderBatch>* aPortalBatches,
	ImageAndView const* aPortalColor,
	ImageAndView const* aPortalBright,
	ImageAndView const* aPortalNormal,
	ImageAndView const* aPortalDepth,
	ImageAndView const* aPortalRecursiveColor,
	ImageAndView const* aPortalRecursiveBright,
	ImageAndView const* aPortalRecursiveNormal,
	ImageAndView const* aPortalRecursiveDepth,
	VkPipeline aPortalSurfacePipe,
	VkDescriptorSet aPortalSurfaceDesc,
	VkDescriptorSet aPortalRecursiveSurfaceDesc,
	uint32_t aPortalMeshIndex,
	glm::mat4 const* aPortalSurfaceTransform,
	bool aPortal2Enabled,
	glsl::SceneUniform const* aPortal2SceneUniform,
	PortalNestedViews const* aPortal2NestedViews,
	const std::vector<RenderBatch>* aPortal2Batches,
	ImageAndView const* aPortal2Color,
	ImageAndView const* aPortal2Bright,
	ImageAndView const* aPortal2Normal,
	ImageAndView const* aPortal2Depth,
	ImageAndView const* aPortal2RecursiveColor,
	ImageAndView const* aPortal2RecursiveBright,
	ImageAndView const* aPortal2RecursiveNormal,
	ImageAndView const* aPortal2RecursiveDepth,
	VkDescriptorSet aPortal2SurfaceDesc,
	VkDescriptorSet aPortal2RecursiveSurfaceDesc,
	glm::mat4 const* aPortal2SurfaceTransform,
	float aPortalEffectTime,
	const lut::GpuFrameTimer* aGpuTimer,
	std::uint32_t aGpuTimerSlot,
	const engine::AntiAliasingFrame* aAntiAliasing,
	engine::FrameGraph* aFrameGraph,
	const PortalShardPass* aPortalShards,
	const CheckpointSurfacePass* aCheckpointSurface,
	engine::DeferredRendering* aDeferred,
	engine::SceneComposition* aComposition,
	lut::GpuPassTimer* aPassTimer,
	const engine::ScreenSpaceGiFrame* aGi,
    engine::DlssPass* aDlss,
    engine::TemporalAntiAliasing* aDlssTemporal,
    engine::EyeAdaptationMeter* aEyeMeter,
    const VolumetricLightingFrame* aVolumetric,
    const PortalRenderResolution* aPortalResolution,
	const PortalDirectionalShadowPass* aPortalShadows,
	const engine::SsrDepthHierarchy* aSsrDepthHierarchy,
	const SceneScanFrame* aSceneScan,
	const RestrictedPlayerView* aRestrictedView,
	const RestrictedViewDepthCapture* aRevealCapture,
	const engine::RigidInstancing* aInstancing,
	engine::RayQueryScene* aRayQuery,
	engine::DdgiRenderer* aDdgi,
	engine::StaticEmitterRenderer* aEmitters,
	engine::UiRecording* aUi,
	engine::RayReflections* aReflections,
	const ScanDroneFrame* aDrone,
	engine::PathTracer* aPathTracer
)
{
	// Begin command buffer
	VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	beginInfo.pInheritanceInfo = nullptr;

	if (auto const res = vkBeginCommandBuffer(aCmdBuff, &beginInfo); VK_SUCCESS != res)
	{
		throw lut::Error("Unable to begin recording command buffer\n"
			"vkBeginCommandBuffer() returned {}", lut::to_string(res)
		);
	}

	if (aGpuTimer) aGpuTimer->Begin(aCmdBuff, aGpuTimerSlot);
	if (aFrameGraph && aPassTimer) {
		if (aPassTimer->Begin(aCmdBuff, aGpuTimerSlot, aFrameGraph->frame)) {
			aFrameGraph->recording.owner = aPassTimer;
			aFrameGraph->recording.pass = [](void* owner, uint32_t id, bool measured) {
				static_cast<lut::GpuPassTimer*>(owner)->Pass(id, measured);
			};
			aFrameGraph->timingState = engine::FrameGraph::TimingState::Pending;
		} else aFrameGraph->timingState = engine::FrameGraph::TimingState::Unsupported;
	}

    const VkExtent2D outputExtent = aDlss ? aDlss->OutputExtent() : aImageExtent;
    const auto overlayDepth = aDlss ? aDlss->Depth() : aDepthAttach;
    const auto resolvedScene = aDlss ? aDlss->Color() : aOffscreenColor;
    const auto portalSceneCopy = aPortalWave.portalSceneCopy ? aPortalWave.portalSceneCopy : aPortalWave.sceneCopy;
	engine::FrameGraphCapture graph(aFrameGraph);
	graph.Pass("Frame setup / uploads", "Setup");
	using GraphAccess = engine::FrameGraph::Access;
	const auto& aShadowMap = aShadows.mainArray;
	const engine::RigidGeometry geometry{aMeshPositions, aMeshTexCoords, aMeshNormals, aMeshIndices, aMeshInfos};
	const uint32_t layerResolution = aShadows.resolution;
	const uint32_t cacheResolution = PortalShadowCacheResolution(layerResolution);
	constexpr uint32_t kSpotShadowLayer = kCascadeCount - 1;
	const bool spotlightShadowEnabled = std::any_of(aSceneUniform.lights, aSceneUniform.lights + aSceneUniform.lightCount,
		[](const engine::GpuLight& light) { return light.params.w == 2.0f; });
	if (graph) {
		graph.Image(aOffscreenColor.image, "Scene color", aImageExtent);
		graph.Image(aBrightColor.image, "Scene coverage + Portal mask", aImageExtent, VK_FORMAT_R16G16B16A16_SFLOAT);
		graph.Image(aNormalImage.image, "Normals + roughness", aImageExtent);
		graph.Image(aDepthAttach.image, "Scene depth", aImageExtent, VK_FORMAT_D32_SFLOAT);
		graph.Image(aSsrOutput.image, "SSR reflection", aImageExtent);
		graph.Image(aSsao.output.image, "SSAO occlusion", aImageExtent, VK_FORMAT_R8_UNORM);
		graph.Image(aCompositeOutput.image, "Composite color", outputExtent);
		if (aPortalWave.crossing.wave.strength > 0.0f || !aPortalWave.checkpoint.groundDraws.empty())
			graph.Image(aPortalWave.maskImage, "Portal wave cellular mask", {cfg::kPortalWaveMaskSize, cfg::kPortalWaveMaskSize},
				VK_FORMAT_R8G8B8A8_UNORM, 1, true);
		for (uint32_t layer = 0; layer < kCascadeCount; ++layer)
			graph.Image(aShadowMap.image, "Shadow layer " + std::to_string(layer),
				{layerResolution, layerResolution}, cfg::kShadowMapFormat, 1, false, false, layer);
		auto portalImages = [&](std::string prefix, const ImageAndView* color, const ImageAndView* bright,
			const ImageAndView* normal, const ImageAndView* depth, VkExtent2D extent) {
			if (color && color->image) graph.Image(color->image, prefix + " color", extent);
			if (bright && bright->image) graph.Image(bright->image, prefix + " bright", extent);
			if (normal && normal->image) graph.Image(normal->image, prefix + " normals", extent);
			if (depth && depth->image) graph.Image(depth->image, prefix + " depth", extent, VK_FORMAT_D32_SFLOAT);
		};
		portalImages("Portal A", aPortalColor, aPortalBright, aPortalNormal, aPortalDepth,
			aPortalResolution ? aPortalResolution->primary[0] : aImageExtent);
		portalImages("Portal A scratch", aPortalRecursiveColor, aPortalRecursiveBright, aPortalRecursiveNormal, aPortalRecursiveDepth,
			aPortalResolution ? aPortalResolution->nested[0] : aImageExtent);
		portalImages("Portal B", aPortal2Color, aPortal2Bright, aPortal2Normal, aPortal2Depth,
			aPortalResolution ? aPortalResolution->primary[1] : aImageExtent);
		portalImages("Portal B scratch", aPortal2RecursiveColor, aPortal2RecursiveBright, aPortal2RecursiveNormal, aPortal2RecursiveDepth,
			aPortalResolution ? aPortalResolution->nested[1] : aImageExtent);
		if (aAntiAliasing && aAntiAliasing->msaa && aAntiAliasing->msaa->samples > 1) {
			const auto& msaa = *aAntiAliasing->msaa;
			for (uint32_t i = 0; i < 3; ++i)
				graph.Image(msaa.colors[i].image, "MSAA scratch " + std::to_string(i), aImageExtent,
					VK_FORMAT_R16G16B16A16_SFLOAT, uint32_t(msaa.samples));
			graph.Image(msaa.depth.image, "MSAA scratch depth", aImageExtent, VK_FORMAT_D32_SFLOAT, uint32_t(msaa.samples));
		}
	}
	auto graphShadows = [&](const glsl::SceneUniform& uniform) {
		if (!graph) return;
		if (uniform.directionalShadow.raster.z >= 0.5f)
			for (uint32_t i = 0; i < kSpotShadowLayer; ++i)
				graph.Use(aShadowMap.image, GraphAccess::Sample, i);
		if (spotlightShadowEnabled)
			graph.Use(aShadowMap.image, GraphAccess::Sample, kSpotShadowLayer);
	};
	auto graphMrt = [&](const char* name, VkImage color, VkImage bright, VkImage normal, VkImage depth, VkExtent2D extent) {
		if (!graph) return;
		const auto* msaa = aAntiAliasing ? aAntiAliasing->msaa : nullptr;
		const bool multisampled = msaa && msaa->samples > 1;
		graph.Pass(name, multisampled ? "Graphics + MSAA resolve" : "Graphics MRT");
		graph.Viewport(extent);
		if (multisampled) {
			for (const auto& target : msaa->colors) graph.Use(target.image, GraphAccess::Color);
			graph.Use(msaa->depth.image, GraphAccess::Depth);
		}
		for (const auto target : {color, bright, normal})
			graph.Use(target, multisampled ? GraphAccess::Resolve : GraphAccess::Color);
		graph.Use(depth, multisampled ? GraphAccess::Resolve : GraphAccess::Depth);
	};

	auto uploadSceneUniform = [&](glsl::SceneUniform const& sceneUniform) {
		constexpr VkPipelineStageFlags kShaderStages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		lut::buffer_barrier(aCmdBuff, aSceneUBO, kShaderStages, VK_ACCESS_UNIFORM_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
		vkCmdUpdateBuffer(aCmdBuff, aSceneUBO, 0, sizeof(glsl::SceneUniform), &sceneUniform);
		lut::buffer_barrier(aCmdBuff, aSceneUBO, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kShaderStages, VK_ACCESS_UNIFORM_READ_BIT);
	};

	auto finishFrame = [&]() {
		graph.Pass("Editor / runtime UI", "UI");
		graph.Viewport(aSwapchainExtent);
		graph.Use(aFinalSceneColor.image, GraphAccess::Sample);
		graph.Use(aSwapchainAttach.image, GraphAccess::Color);
		const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		lut::image_barrier(aCmdBuff, aFinalSceneColor.image,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);

		// 鍑嗗鐗╃悊灞忓箷 (Swapchain) 鎺ユ敹 UI 娓叉煋
		lut::image_barrier(aCmdBuff, aSwapchainAttach.image,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);

		VkRenderingAttachmentInfo uiColorAttach{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
		uiColorAttach.imageView = aSwapchainAttach.view; // 鐪熸缁樺埗鍒板睆骞?
		uiColorAttach.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		uiColorAttach.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		uiColorAttach.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		uiColorAttach.clearValue.color = aUi ? aUi->clear : imguiRenderer.BackgroundClearColor(); // UI 鑳屾櫙鏉跨殑搴曡壊锛屽彲鏀?

		VkRenderingInfo uiRenderInfo{ VK_STRUCTURE_TYPE_RENDERING_INFO };
		uiRenderInfo.renderArea.offset = { 0, 0 };
		uiRenderInfo.renderArea.extent = aSwapchainExtent;
		uiRenderInfo.layerCount = 1;
		uiRenderInfo.colorAttachmentCount = 1;
		uiRenderInfo.pColorAttachments = &uiColorAttach;

		if (aUi) uiRenderInfo.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
		vkCmdBeginRendering(aCmdBuff, &uiRenderInfo);
		if (aUi) {
			const VkCommandBuffer commands = aUi->commands.get();
			vkCmdExecuteCommands(aCmdBuff, 1, &commands);
		} else {
			imguiRenderer.Render(aCmdBuff);
		}
		vkCmdEndRendering(aCmdBuff);

		// Transition swapchain for present
		lut::image_barrier(aCmdBuff, aSwapchainAttach.image,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, range);

		graph.Pass("Present", "Present");
		graph.Use(aSwapchainAttach.image, GraphAccess::Present);
		if (aFrameGraph && aPassTimer) aPassTimer->End();
		if (aGpuTimer) aGpuTimer->End(aCmdBuff, aGpuTimerSlot);
		if (aFrameGraph) aFrameGraph->Compile();
		if (auto const res = vkEndCommandBuffer(aCmdBuff); VK_SUCCESS != res)
		{
			throw lut::Error("Unable to end recording command buffer\n"
				"vkEndCommandBuffer() returned {}", lut::to_string(res)
			);
		}
	};

    // Display the actual intermediate buffer before scene post-processing.
    const bool reflectionDebug = aReflections && aReflections->Diagnostic();
    auto renderBufferView = [&]() {
        graph.Pass("Buffer diagnostic display", "Diagnostics");
        graph.Viewport(outputExtent);
        if (aSceneUniform.renderMode == engine::view_mode::Normals) graph.Use(aNormalImage.image, GraphAccess::Sample);
        if (reflectionDebug || aSceneUniform.renderMode == engine::view_mode::SSR) graph.Use(aSsrOutput.image, GraphAccess::Sample);
        if (aSceneUniform.renderMode == engine::view_mode::SSAO) graph.Use(aSsao.output.image, GraphAccess::Sample);
        graph.Use(aFinalSceneColor.image, GraphAccess::Color);
        const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        lut::image_barrier(aCmdBuff, aFinalSceneColor.image,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);
        VkRenderingAttachmentInfo color{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        color.imageView = aFinalSceneColor.view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo pass{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        pass.renderArea.extent = outputExtent;
        pass.layerCount = 1;
        pass.colorAttachmentCount = 1;
        pass.pColorAttachments = &color;
        vkCmdBeginRendering(aCmdBuff, &pass);
        const VkViewport viewport{ 0.0f, 0.0f, float(outputExtent.width), float(outputExtent.height), 0.0f, 1.0f };
        const VkRect2D scissor{ {0, 0}, outputExtent };
        vkCmdSetViewport(aCmdBuff, 0, 1, &viewport);
        vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);
        vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aBufferViewPipe);
        vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aBufferViewLayout, 0, 1, &aBufferViewDS, 0, nullptr);
        struct BufferViewPC { int32_t mode; int32_t padding[3]; };
        const BufferViewPC pc{ static_cast<int32_t>(reflectionDebug ? engine::view_mode::SSR : aSceneUniform.renderMode), {0, 0, 0} };
        static_assert(sizeof(BufferViewPC) == 16);
        vkCmdPushConstants(aCmdBuff, aBufferViewLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
        vkCmdEndRendering(aCmdBuff);
    };

    // Non-instanced draws (including diagnostics, portal surfaces, transparency and
    // scans) use mesh-local indices and must bind the corresponding page slices.
    const auto bindDirectMesh = [&](uint32_t mesh) {
        const VkBuffer buffers[]{aMeshPositions[mesh].buffer, aMeshTexCoords[mesh].buffer, aMeshNormals[mesh].buffer};
        const VkDeviceSize offsets[]{aMeshPositions[mesh].offset, aMeshTexCoords[mesh].offset, aMeshNormals[mesh].offset};
        vkCmdBindVertexBuffers(aCmdBuff, 0, 3, buffers, offsets);
        vkCmdBindIndexBuffer(aCmdBuff, aMeshIndices[mesh].buffer, aMeshIndices[mesh].offset, VK_INDEX_TYPE_UINT32);
    };
    auto drawGeometryBatches = [&](std::span<const RenderBatch> batches, bool skinned, VkPipeline pipeline, bool opaqueOnly) {
        const VkPipelineLayout layout = skinned ? aSkinnedPipeLayout : aGraphicsLayout;
        if (pipeline == VK_NULL_HANDLE) return;
        if (skinned && (!aMeshJoints || !aMeshWeights || aBoneDescriptorSet == VK_NULL_HANDLE)) return;
        vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &aSceneDescriptors, 0, nullptr);
        if (skinned) vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 2, 1, &aBoneDescriptorSet, 0, nullptr);
        const VkDeviceSize offset = 0;
        for (const auto& batch : batches) {
            const uint32_t mesh = batch.meshIndex, material = batch.materialIndex;
            if (opaqueOnly && (batch.mainViewOnly || engine::IsBlendMaterial(material, aMaterials))) continue;
            if (mesh >= aMeshInfos.size() || mesh >= aMeshPositions.size() || mesh >= aMeshTexCoords.size() ||
                mesh >= aMeshNormals.size() || mesh >= aMeshIndices.size() || material >= aMaterialDescriptors.size()) continue;
            if (skinned) {
                const auto joints = aMeshJoints->find(mesh), weights = aMeshWeights->find(mesh);
                if (joints == aMeshJoints->end() || weights == aMeshWeights->end()) continue;
                vkCmdBindVertexBuffers(aCmdBuff, 3, 1, &joints->second.buffer, &offset);
                vkCmdBindVertexBuffers(aCmdBuff, 4, 1, &weights->second.buffer, &offset);
            }
            ObjectPC pc{};
            pc.transform = batch.transform;
            pc.clipPlane = batch.clipPlane;
            pc.boneBaseIndex = skinned ? batch.boneBaseIndex : 0;
            pc.baseColorFactor = material < aMaterials.size() ? aMaterials[material].baseColorFactor : glm::vec4(1.0f);
            pc.emissiveFactor.a = batch.ditherFade;
            pc.alphaCutoff = material < aMaterials.size() ? aMaterials[material].alphaCutoff : 0.5f;
            vkCmdPushConstants(aCmdBuff, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &aMaterialDescriptors[material], 0, nullptr);
            bindDirectMesh(mesh);
            vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[mesh].indices.size()), 1, 0, 0, 0);
        }
    };

    // Diagnostic data must never pass through scene lighting, skybox, SSAO,
    // bloom, tone mapping or camera effects. Geometry modes share one target.
    // Shared images discard old contents, but still wait for prior frames to finish reading/writing.
    auto renderGeometryView = [&]() {
        graph.Pass("Geometry diagnostics", "Diagnostics");
        graph.Viewport(aImageExtent);
        graph.Use(aOffscreenColor.image, GraphAccess::Color);
        graph.Use(aDepthAttach.image, GraphAccess::Depth);
        if (aSceneUniform.renderMode == engine::view_mode::Shadow) graphShadows(aSceneUniform);
        const VkImageSubresourceRange colorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        const VkImageSubresourceRange depthRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
        lut::image_barrier(aCmdBuff, aOffscreenColor.image,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colorRange);
        lut::image_barrier(aCmdBuff, aDepthAttach.image,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, depthRange);

        VkRenderingAttachmentInfo color{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        color.imageView = aOffscreenColor.view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color = { 0.0f, 0.0f, 0.0f, 1.0f };
        VkRenderingAttachmentInfo depth{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        depth.imageView = aDepthAttach.view;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.clearValue.depthStencil = { 1.0f, 0 };
        VkRenderingInfo pass{ VK_STRUCTURE_TYPE_RENDERING_INFO };
        pass.renderArea.extent = aImageExtent;
        pass.layerCount = 1;
        pass.colorAttachmentCount = 1;
        pass.pColorAttachments = &color;
        pass.pDepthAttachment = &depth;
        vkCmdBeginRendering(aCmdBuff, &pass);
        const VkViewport viewport{ 0.0f, 0.0f, float(aImageExtent.width), float(aImageExtent.height), 0.0f, 1.0f };
        const VkRect2D scissor{ {0, 0}, aImageExtent };
        vkCmdSetViewport(aCmdBuff, 0, 1, &viewport);
        vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);

        // Each mesh contributes once, including alpha-tested and animated geometry.
        drawGeometryBatches(aBatches, false, aGraphicsPipe, false);
        if (aSkinnedBatches) drawGeometryBatches(*aSkinnedBatches, true, aSkinnedPipe, false);
        vkCmdEndRendering(aCmdBuff);
        lut::image_barrier(aCmdBuff, aOffscreenColor.image,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorRange);
        lut::image_barrier(aCmdBuff, aFinalSceneColor.image,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colorRange);
        color.imageView = aFinalSceneColor.view;
        graph.Pass("Diagnostic viewport output", "Diagnostics");
        graph.Viewport(outputExtent);
        graph.Use(aOffscreenColor.image, GraphAccess::Sample);
        graph.Use(aFinalSceneColor.image, GraphAccess::Color);
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        pass.pDepthAttachment = nullptr;
        pass.renderArea.extent = outputExtent;
        vkCmdBeginRendering(aCmdBuff, &pass);
        const VkViewport diagnosticViewport{0, 0, float(outputExtent.width), float(outputExtent.height), 0, 1};
        const VkRect2D diagnosticScissor{{}, outputExtent};
        vkCmdSetViewport(aCmdBuff, 0, 1, &diagnosticViewport);
        vkCmdSetScissor(aCmdBuff, 0, 1, &diagnosticScissor);
        vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPostProcPipe);
        vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPostProcLayout, 0, 1, &aPostProcDescriptors, 0, nullptr);
        vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
        vkCmdEndRendering(aCmdBuff);
    };
    if (engine::view_mode::IsGeometry(aSceneUniform.renderMode) &&
        aSceneUniform.renderMode != engine::view_mode::Shadow) {
        uploadSceneUniform(aSceneUniform);
        renderGeometryView();
        finishFrame();
        return;
    }
    if (aDrone && aDrone->refresh) {
        glsl::SceneUniform probe{};
        probe.camera = glm::inverse(aDrone->worldFromDrone);
        probe.cameraPos = aDrone->worldFromDrone[3];
        probe.projection = aDrone->projection;
        probe.projCam = probe.projection * probe.camera;
        uploadSceneUniform(probe);
        aDrone->terrain->Record(aCmdBuff, aFrameGraph, [&](VkPipeline rigid, VkPipeline) {
            drawGeometryBatches(aDrone->batches, false, rigid, true);
        }, nullptr, true);
    }
    const bool captureScan = aSceneScan && aSceneScan->captureRequested;
    const bool captureLitScan = captureScan && aSceneScan->gaussianCapture;
    if (captureScan && !captureLitScan) {
        auto probe = aSceneUniform;
        probe.projection = aSceneScan->projection;
        probe.projCam = probe.projection * probe.camera;
        uploadSceneUniform(probe);
        aSceneScan->capture.Record(aCmdBuff, glm::inverse(probe.projCam), glm::vec3(probe.cameraPos),
            aFrameGraph, [&](VkPipeline rigid, VkPipeline skinned) {
                drawGeometryBatches(aBatches, false, rigid, true);
                if (aSkinnedBatches) drawGeometryBatches(*aSkinnedBatches, true, skinned, true);
            });
    }
    uploadSceneUniform(aSceneUniform);
	VkImageLayout directionalShadowLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	std::string_view graphView = "Main";

	const auto copyWaveBackground = [&](VkImage source, VkImage sceneCopy, const std::string& name, VkExtent2D extent) {
		const VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		const bool separatePortalCopy = sceneCopy == portalSceneCopy && sceneCopy != aPortalWave.sceneCopy;
		graph.Image(sceneCopy, separatePortalCopy ? "Portal refraction background" : "Refraction background",
			separatePortalCopy ? aImageExtent : outputExtent);
		graph.Pass(name, "Transfer");
		graph.Use(source, GraphAccess::CopySource);
		graph.Use(sceneCopy, GraphAccess::CopyDestination);
		lut::image_barrier(aCmdBuff, source,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
			VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorRange);
		lut::image_barrier(aCmdBuff, sceneCopy,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, colorRange);
		VkImageCopy copy{};
		copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		copy.extent = {extent.width, extent.height, 1};
		vkCmdCopyImage(aCmdBuff, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			sceneCopy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		lut::image_barrier(aCmdBuff, sceneCopy,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorRange);
		lut::image_barrier(aCmdBuff, source,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colorRange);
	};
	const auto beginRefraction = [&](VkPipeline pipeline, VkImage background, VkDescriptorSet backgroundDescriptor,
		VkImage color, VkImage depth, std::string_view name) {
		graph.Pass(name, "Overlay");
		graph.Use(background, GraphAccess::Sample);
		graph.Use(color, GraphAccess::LoadColor);
		graph.Use(depth, GraphAccess::DepthRead);
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
		const VkDescriptorSet sets[] = {aSceneDescriptors, backgroundDescriptor};
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 2, sets, 0, nullptr);
	};
	const auto drawPortalFacets = [&](std::span<const PortalBackfacePC> backfaces, VkExtent2D viewport = {}) {
		for (auto pc : backfaces) {
			pc.viewport = {float(viewport.width), float(viewport.height), 0.0f, 0.0f};
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, sizeof(pc), &pc);
			// Each cell has two base triangles, each with room for a three-way split.
			vkCmdDraw(aCmdBuff, 18, kPortalFacetGridSide * kPortalFacetGridSide, 0, 0);
		}
	};
	const auto drawPortalBackfaces = [&](std::span<const PortalBackfacePC> backfaces,
		VkImage background, VkDescriptorSet backgroundDescriptor, VkImage color, VkImage depth, std::string_view name,
		VkExtent2D viewport) {
		beginRefraction(aPortalShards->backfacePipeline, background, backgroundDescriptor, color, depth, name);
		drawPortalFacets(backfaces, viewport);
	};
	const auto drawRefractiveShards = [&](std::span<const engine::PortalShardVisual> shards,
		const glsl::SceneUniform& camera, VkImage background, VkDescriptorSet backgroundDescriptor,
		VkImage color, VkImage depth, std::string_view name) {
		beginRefraction(aPortalShards->pipeline, background, backgroundDescriptor, color, depth, name);
		std::vector<const engine::PortalShardVisual*> sorted;
		sorted.reserve(shards.size());
		for (const auto& shard : shards) sorted.push_back(&shard);
		std::ranges::sort(sorted, {}, [&](const auto* shard) {
			return (camera.camera * shard->transform[3]).z;
		});
		for (const auto* shard : sorted) {
			const auto& material = shard->material;
			const auto& clearance = shard->riderClearance;
			const PortalShardPC pc{shard->transform,
				{material.opacity, material.ior, material.refraction, material.dispersion},
				{glm::mat3(camera.camera) * clearance.direction, clearance.sine},
				{clearance.cosine, clearance.weight, 0.0f, 0.0f}};
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, sizeof(pc), &pc);
			vkCmdDraw(aCmdBuff, 12, 1, 0, 0);
		}
	};
	const auto uploadVertexStorage = [&](VkBuffer buffer, std::span<const std::byte> data) {
		if (data.empty()) return;
		lut::buffer_barrier(aCmdBuff, buffer, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
		constexpr size_t maxBytes = 65536;
		for (size_t offset = 0; offset < data.size(); offset += maxBytes)
			vkCmdUpdateBuffer(aCmdBuff, buffer, offset, std::min(data.size() - offset, maxBytes), data.data() + offset);
		lut::buffer_barrier(aCmdBuff, buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
	};
	for (const auto* ground : {&aPortalWave.crossing, &aPortalWave.checkpoint}) {
		uploadVertexStorage(ground->groundBuffer, std::as_bytes(ground->groundUpload));
		uploadVertexStorage(ground->groundMaterialBuffer, std::as_bytes(ground->groundMaterialUpload));
	}
	if (aCheckpointSurface && aCheckpointSurface->upload)
		uploadVertexStorage(aCheckpointSurface->buffer, std::as_bytes(aCheckpointSurface->particles));

	const auto drawDisplacedGround = [&](const PortalGroundPass& ground, VkDescriptorSet descriptor, VkImage color, VkImage depth,
		const glm::mat4& viewProjection, float colorMode, float exposure, std::string_view name, VkImage background) {
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalWave.groundPipeline);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalWave.groundLayout, 0, 1,
			&descriptor, 0, nullptr);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalWave.groundLayout, 2, 1,
			&aSceneDescriptors, 0, nullptr);
		const auto& wave = ground.wave;
		using Slab = engine::PortalGroundSlab;
		constexpr uint32_t slabVertices = Slab::kMaxCorners * Slab::kVerticesPerCorner;
		constexpr uint32_t fissureVertices = Slab::kMaxCorners * Slab::kFissureVerticesPerCorner;
		const auto drawGround = [&](uint32_t vertexCount, uint32_t firstVertex) {
			graph.Use(aPortalWave.maskImage, GraphAccess::Sample);
			graph.Use(depth, GraphAccess::DepthRead);
			graph.Use(depth, GraphAccess::Sample);
			graph.Use(color, GraphAccess::LoadColor);
			for (const auto& draw : ground.groundDraws) {
				const auto material = draw.materialIndex;
				if (material >= aMaterialDescriptors.size() || material >= aMaterials.size() || !aMaterialDescriptors[material])
					continue;
				const auto& source = aMaterials[material];
				const glsl::PortalGroundParameters params{viewProjection, {wave.origin, wave.radius},
					{wave.width, wave.strength, wave.textureScale, wave.groundLift},
					{ground.groundSpacing, colorMode, wave.groundThickness, exposure},
					{glm::vec3(source.baseColorFactor), source.alphaCutoff / std::max(source.baseColorFactor.a, 0.00001f)}};
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalWave.groundLayout, 1, 1,
					&aMaterialDescriptors[material], 0, nullptr);
				vkCmdPushConstants(aCmdBuff, aPortalWave.groundLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
					0, sizeof(params), &params);
				vkCmdDraw(aCmdBuff, vertexCount, draw.slabCount, firstVertex, draw.firstSlab);
			}
		};
		// Shade the exposed ground first so plates can cover fissures across material groups.
		graph.Pass(std::string(name) + " ground fissures", "Overlay");
		drawGround(fissureVertices, slabVertices);
		graph.Pass(std::string(name) + " ground vertex displacement", "Overlay");
		graph.Use(background, GraphAccess::Sample);
		drawGround(slabVertices, 0);
	};

	auto graphPortalRead = [&](VkDescriptorSet descriptor) {
		if (!graph || !descriptor) return;
		const auto readView = [&](const ImageAndView* color, const ImageAndView* mask) {
			if (color) graph.Use(color->image, GraphAccess::Sample);
			if (mask) graph.Use(mask->image, GraphAccess::Sample);
		};
		if (descriptor == aPortalSurfaceDesc) readView(aPortalColor, aPortalBright);
		else if (descriptor == aPortalRecursiveSurfaceDesc) readView(aPortalRecursiveColor, aPortalRecursiveBright);
		else if (descriptor == aPortal2SurfaceDesc) readView(aPortal2Color, aPortal2Bright);
		else if (descriptor == aPortal2RecursiveSurfaceDesc) readView(aPortal2RecursiveColor, aPortal2RecursiveBright);
	};

	// ---------------------------
	// Shadow pass (淇濇寔鍘熷疄鐜?
	// ---------------------------
	// Only the light matrices vary by view. Never substitute camera-culled
	// geometry here, including for recursive portal views and the spotlight.
    auto depthRead = [&](const ImageAndView& depth, VkImageLayout before, VkImageLayout after) {
        lut::image_barrier(aCmdBuff, depth.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, before,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, after,
            {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1});
    };
    const bool deferred = aDeferred && aSceneUniform.renderMode == engine::view_mode::Default;
    // Overlap the main view's motion draws with shadows and G-buffer recording.
    // Keep graph events, depth transitions and execution at the original pass.
    auto* motion = aGi ? &aGi->motion : aDlssTemporal ? aDlssTemporal
        : aAntiAliasing ? aAntiAliasing->temporal : nullptr;
    auto motionRecording = deferred && aComposition && motion && aAntiAliasing && aAntiAliasing->geometry
        ? motion->QueueMotion(aAntiAliasing->slot, *aAntiAliasing->geometry,
            aInstancing && aInstancing->gpuStatic ? aInstancing->gpuStatic->Calls() : 0u)
        : engine::TemporalAntiAliasing::MotionRecording{};
    const bool directPreview = aEmitters && aEmitters->Only();
    const bool giDebugOnly = directPreview || (aGi && aGi->settings.DebugOnly()) || (aDdgi && aDdgi->IndirectOnly());
    auto drawTransparency = [&](const glsl::SceneUniform& camera, uint32_t view,
        const std::vector<RenderBatch>& rigid, const ImageAndView& depth, VkImageLayout before, VkExtent2D extent = {}) {
        if (!aComposition) return;
        depthRead(depth, before, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        const auto skin = aSkinnedBatches ? std::span<const RenderBatch>(*aSkinnedBatches) : std::span<const RenderBatch>{};
        const auto draws = engine::SortTransparency(rigid, skin, aMaterials, aMeshInfos, camera.camera, view != 0);
        const bool temporal = aAntiAliasing && (view == 0 ? aAntiAliasing->temporal != nullptr : aAntiAliasing->portals[view < 3 ? 0 : 1] != nullptr);
        if (!draws.empty() || temporal || (view == 0 && aDlss))
            aComposition->SeedReactive(aCmdBuff, view, view != 0 && aPortalWave.crossing.wave.strength > 0.f, aFrameGraph, extent);
        if (draws.empty() || (view == 0 && giDebugOnly)) return;
        const bool refractive = std::any_of(draws.begin(), draws.end(), [&](const auto& draw) {
            return aMaterials[draw.batch->materialIndex].refractive;
        });
        aComposition->BeginTransparency(aCmdBuff, view, depth, graph, extent, refractive, view == 0 && deferred);
        graphShadows(camera);
        const auto layout = aComposition->TransparencyLayout();
        for (const auto& draw : draws) {
            const auto& batch = *draw.batch;
            const auto mesh = batch.meshIndex, material = batch.materialIndex;
            if (material >= aMaterialDescriptors.size() || mesh >= aMeshPositions.size() || mesh >= aMeshIndices.size()) continue;
            if (draw.skinned && (!aMeshJoints || !aMeshWeights || !aMeshJoints->contains(mesh) || !aMeshWeights->contains(mesh) || !aBoneDescriptorSet)) continue;
            vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.skinned ? aComposition->SkinnedPipeline() : aComposition->RigidPipeline());
            const VkDescriptorSet sets[]{aSceneDescriptors, aMaterialDescriptors[material]};
            vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, nullptr);
            if (draw.skinned) vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 2, 1, &aBoneDescriptorSet, 0, nullptr);
            const auto& mat = aMaterials[material];
            ObjectPC pc{}; pc.transform = batch.transform; pc.baseColorFactor = mat.baseColorFactor;
            pc.emissiveFactor = glm::vec4(glm::vec3(mat.emissiveFactor), batch.ditherFade);
            pc.metallicFactor = mat.metallicFactor; pc.roughnessFactor = mat.roughnessFactor; pc.alphaCutoff = 0.f;
            pc.boneBaseIndex = draw.skinned ? batch.boneBaseIndex : 0; pc.clipPlane = batch.clipPlane;
            if (batch.mainViewOnly && aSceneUniform.checkpointWave.Active()) pc.boneBaseIndex |= glsl::kCheckpointWaveDrawBit;
            vkCmdPushConstants(aCmdBuff, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            const VkDeviceSize zero = 0;
            bindDirectMesh(mesh);
            if (draw.skinned) {
                vkCmdBindVertexBuffers(aCmdBuff, 3, 1, &aMeshJoints->at(mesh).buffer, &zero);
                vkCmdBindVertexBuffers(aCmdBuff, 4, 1, &aMeshWeights->at(mesh).buffer, &zero);
            }
            vkCmdDrawIndexed(aCmdBuff, uint32_t(aMeshInfos[mesh].indices.size()), 1, 0, 0, 0);
        }
        vkCmdEndRendering(aCmdBuff);
    };
	const VkImageSubresourceRange directionalShadowRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, kSpotShadowLayer };
	const VkImageSubresourceRange spotlightShadowRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, kSpotShadowLayer, 1 };
	constexpr VkPipelineStageFlags2 shadowAttachmentStages =
		VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	constexpr uint32_t kFarShadowLayer = kSpotShadowLayer - 1;
	const auto shadowResolutionFor = [&](const glsl::SceneUniform& uniform, uint32_t layer) {
		const float scale = uniform.directionalShadow.raster.w;
		return layer < kSpotShadowLayer && scale > 0.0f
			? static_cast<uint32_t>(float(layerResolution) * scale) : layerResolution;
	};
	const auto isShadowCaster = [&](const RenderBatch& batch) {
		if (!batch.castShadow || batch.isPortalClone || batch.meshIndex >= aMeshInfos.size() ||
			batch.materialIndex >= aMaterialDescriptors.size()) return false;
		if (batch.materialIndex >= aMaterials.size()) return true;
		// Shadow batches keep source indices for cache stability. Overrides can
		// turn refraction either on or off independently of the source material.
		const auto& source = aMaterials[batch.materialIndex];
		const bool glass = batch.materialInstance && batch.materialInstance->Valid()
			? batch.materialInstance->properties.transmissionFactor > 0.0f : source.refractive;
		return !glass && (!aComposition || !source.alphaBlend);
	};
	const auto shadowBounds = [&](const RenderBatch& batch) {
		const auto& mesh = aMeshInfos[batch.meshIndex];
		return batch.bounds.Valid() ? batch.bounds :
			engine::MakeRenderBounds(mesh.localAabbMin, mesh.localAabbMax, batch.transform);
	};
	const auto rigidIntersectsShadow = [&](const RenderBatch& batch, const engine::Frustum& frustum) {
		return isShadowCaster(batch) && engine::IntersectsBounds(frustum, shadowBounds(batch), 0.05f);
	};
	const auto rigidShadowDraw = [&](const RenderBatch& batch) {
		const auto mesh = batch.meshIndex;
		return ShadowLayerHistory::Caster{batch.transform, aMeshPositions[mesh].buffer,
			aMeshTexCoords[mesh].buffer, aMeshIndices[mesh].buffer, aMaterialDescriptors[batch.materialIndex],
			static_cast<uint32_t>(aMeshInfos[mesh].indices.size()), mesh, batch.materialIndex};
	};
	const bool skinnedShadowAvailable = aSkinnedShadowPipe && aSkinnedBatches && !aSkinnedBatches->empty() &&
		aSkinnedPipeLayout && aBoneDescriptorSet && aMeshJoints && aMeshWeights;
	const auto initializeUnusedShadowLayers = [&](VkImageSubresourceRange range) {
		// The descriptor spans the entire array, even when lighting skips some slots.
		lut::image_barrier(aCmdBuff, aShadowMap.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, range);
	};
	enum class ShadowPhase { Complete, Static, Overlay };
	auto renderShadowLayers = [&](const glsl::SceneUniform& shadowSceneUniform,
		VkImageSubresourceRange range, VkImageLayout previousLayout, std::span<const ShadowLayerHistory> layers = {},
		ShadowPhase phase = ShadowPhase::Complete) {
		const bool overlay = phase == ShadowPhase::Overlay;
		const VkPipelineStageFlags2 shadowOldStage =
			(overlay || previousLayout == VK_IMAGE_LAYOUT_UNDEFINED)
			? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
			: VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		const VkAccessFlags2 shadowOldAccess =
			(overlay || previousLayout == VK_IMAGE_LAYOUT_UNDEFINED)
			? VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT
			: VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;

		lut::image_barrier(aCmdBuff, aShadowMap.image,
			shadowOldStage,
			shadowOldAccess,
			previousLayout,
			shadowAttachmentStages,
			VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
			range
		);

		for (uint32_t i = range.baseArrayLayer; i < range.baseArrayLayer + range.layerCount; ++i)
		{
			const uint32_t shadowResolution = shadowResolutionFor(shadowSceneUniform, i);
			const VkExtent2D shadowExtent{ shadowResolution, shadowResolution };
			VkImageView currentLayerView = aShadows.layerViews[i].handle;
			if (graph) {
				graph.Pass(i == kSpotShadowLayer ? "Shared spotlight shadow"
					: std::string(graphView) + (overlay ? " dynamic shadow layer " : " shadow layer ") + std::to_string(i), "Shadow");
				graph.Viewport(shadowExtent);
				graph.Use(aShadowMap.image, GraphAccess::Depth, i);
			}

			VkRenderingAttachmentInfo shadowDepthInfo{};
			shadowDepthInfo.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
			shadowDepthInfo.imageView = currentLayerView;
			shadowDepthInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
			shadowDepthInfo.loadOp = overlay ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
			shadowDepthInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			shadowDepthInfo.clearValue.depthStencil = { 1.f, 0 };

			VkRenderingInfo shadowRenderInfo{};
			shadowRenderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
			shadowRenderInfo.renderArea.offset = { 0, 0 };
			shadowRenderInfo.renderArea.extent = shadowExtent;
			shadowRenderInfo.layerCount = 1;
			shadowRenderInfo.pDepthAttachment = &shadowDepthInfo;

			vkCmdBeginRendering(aCmdBuff, &shadowRenderInfo);
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aShadowPipe);

			VkViewport shadowVp{ 0.f, 0.f, float(shadowResolution), float(shadowResolution), 0.f, 1.f };
			vkCmdSetViewport(aCmdBuff, 0, 1, &shadowVp);
			const VkRect2D shadowScissor{ {0,0}, shadowExtent };
			vkCmdSetScissor(aCmdBuff, 0, 1, &shadowScissor);

			// 娣卞害鍋忕Щ锛堝彲璋冿級
			vkCmdSetDepthBias(aCmdBuff, i < 3 ? shadowSceneUniform.directionalShadow.raster.x : 1.5f,
                0.f, i < 3 ? shadowSceneUniform.directionalShadow.raster.y : 1.85f);

			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);

			VkDescriptorSet boundMaterial = VK_NULL_HANDLE;
			const auto drawRigid = [&](const ShadowLayerHistory::Caster& draw) {
				const auto lightModel = shadowSceneUniform.lightVP[i] * draw.transform;
				vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
					0, sizeof(glm::mat4), &lightModel);
				if (boundMaterial != draw.material) {
					boundMaterial = draw.material;
					vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 1, 1, &boundMaterial, 0, nullptr);
				}
				const VkBuffer buffers[]{draw.positions, draw.texCoords};
				const VkDeviceSize offsets[]{aMeshPositions[draw.meshIndex].offset, aMeshTexCoords[draw.meshIndex].offset};
				vkCmdBindVertexBuffers(aCmdBuff, 0, 2, buffers, offsets);
				vkCmdBindIndexBuffer(aCmdBuff, draw.indices, aMeshIndices[draw.meshIndex].offset, VK_INDEX_TYPE_UINT32);
				vkCmdDrawIndexed(aCmdBuff, draw.indexCount, 1, 0, 0, 0);
			};
			const auto* selected = layers.empty() ? nullptr : &layers[i - range.baseArrayLayer];
			const auto bindMaterial = [&](uint32_t material) {
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout,
					1, 1, &aMaterialDescriptors[material], 0, nullptr);
			};
			const auto drawList = [&](const auto& draws) {
				if (draws.empty()) return;
				if (aInstancing && aInstancing->shadow && aInstancing->stream.Fits(draws.size())) {
					aInstancing->stream.Draw<true>(aCmdBuff, aInstancing->shadow, geometry, draws,
						[&](const auto& draw) { return shadowSceneUniform.lightVP[i] * draw.transform; }, bindMaterial);
				} else {
					vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aShadowPipe);
					boundMaterial = VK_NULL_HANDLE;
					for (const auto& draw : draws) drawRigid(draw);
				}
			};
			if (selected) {
				if (!overlay) drawList(selected->casters);
				if (phase != ShadowPhase::Static) drawList(selected->moving);
			} else {
				const auto lightFrustum = engine::BuildFrustum(shadowSceneUniform.lightVP[i]);
				for (const auto& batch : aShadowBatches)
					if (rigidIntersectsShadow(batch, lightFrustum)) drawRigid(rigidShadowDraw(batch));
			}

			// Skinned preparation is unculled and reuses the uploaded bone slices.
			// Portal clones are visual duplicates and do not cast a second shadow.
			if (skinnedShadowAvailable && phase != ShadowPhase::Static)
			{
				const VkDeviceSize kZeroOffset = 0;
				struct ShadowSkinnedPC {
					glm::mat4 lightModel;    // = lightVP[cascade] * model (64 bytes)
					uint32_t  boneBaseIndex; // (4 bytes)
					uint32_t  _pad[3];       // (12 bytes padding)
				};

				vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedShadowPipe);
				// Re-bind set 0 and bind set 2 (bones) using the skinned pipeline layout
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 2, 1, &aBoneDescriptorSet, 0, nullptr);

				for (const auto& batch : *aSkinnedBatches)
				{
					if (!isShadowCaster(batch)) continue;
					uint32_t meshIdx = batch.meshIndex;
					uint32_t matIdx = batch.materialIndex;

					auto jIt = aMeshJoints->find(meshIdx);
					auto wIt = aMeshWeights->find(meshIdx);
					if (jIt == aMeshJoints->end() || wIt == aMeshWeights->end()) continue;

					ShadowSkinnedPC pc{};
					pc.lightModel = shadowSceneUniform.lightVP[i] * batch.transform;
					pc.boneBaseIndex = batch.boneBaseIndex;

					vkCmdPushConstants(aCmdBuff, aSkinnedPipeLayout,
						VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
						0, sizeof(ShadowSkinnedPC), &pc);

					vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout,
						1, 1, &aMaterialDescriptors[matIdx], 0, nullptr);

					bindDirectMesh(meshIdx);
					vkCmdBindVertexBuffers(aCmdBuff, 3, 1, &jIt->second.buffer, &kZeroOffset);
					vkCmdBindVertexBuffers(aCmdBuff, 4, 1, &wIt->second.buffer, &kZeroOffset);
					vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[meshIdx].indices.size()), 1, 0, 0, 0);
				}
			}

			vkCmdEndRendering(aCmdBuff);
			if (!overlay && selected && !selected->gpuMask.empty()) {
				// Build Hi-Z from this cascade's actual occluders. The camera's
				// depth and visibility masks cannot reject off-screen casters.
				if (graph) {
					graph.Pass("Sun Hi-Z + cluster culling " + std::to_string(i), "Compute");
					graph.Use(aShadowMap.image, GraphAccess::Sample, i);
				}
				const auto& lightVP = shadowSceneUniform.lightVP[i];
				aPortalShadows->gpu->Cull(aCmdBuff, i, lightVP, aShadowMap.image, selected->gpuMask);
				if (graph) {
					graph.Pass("Sun cluster depth " + std::to_string(i), "Shadow");
					graph.Viewport(shadowExtent);
					graph.Use(aShadowMap.image, GraphAccess::Depth, i);
				}
				shadowDepthInfo.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
				vkCmdBeginRendering(aCmdBuff, &shadowRenderInfo);
				vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalShadows->gpuPipeline);
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout,
					0, 1, &aSceneDescriptors, 0, nullptr);
				vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
					0, sizeof(lightVP), &lightVP);
				aPortalShadows->gpu->Draw(aCmdBuff, geometry, bindMaterial);
				vkCmdEndRendering(aCmdBuff);
			}
		}

		lut::image_barrier(aCmdBuff, aShadowMap.image,
			shadowAttachmentStages,
			VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
			VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
			range
		);
	};
	const auto farCasterFingerprint = [&](const ShadowLayerHistory& farLayer) {
		engine::ProfileHash hash;
		const auto addCaster = [&](const ShadowLayerHistory::Caster& draw) {
			hash.Add(draw.meshIndex);
			hash.Add(draw.positions);
			hash.Add(draw.texCoords);
			hash.Add(draw.indices);
			hash.Add(draw.indexCount);
			hash.Add(draw.material);
			hash.Add(draw.transform);
		};
		for (const auto& draw : farLayer.casters) addCaster(draw);
		hash.Add(skinnedShadowAvailable);
		if (skinnedShadowAvailable) for (const auto& batch : *aSkinnedBatches) {
			if (!isShadowCaster(batch) || !aMeshJoints->contains(batch.meshIndex) || !aMeshWeights->contains(batch.meshIndex)) continue;
			addCaster(rigidShadowDraw(batch));
			hash.Add(batch.boneBaseIndex);
			hash.Add(aMeshJoints->at(batch.meshIndex).buffer);
			hash.Add(aMeshWeights->at(batch.meshIndex).buffer);
		}
		return hash.value;
	};
	const auto copyShadowDepth = [&](VkImage cacheImage, bool& initialized, uint32_t layer, uint32_t resolution,
		bool store, bool portal) {
		const VkImageSubresourceRange sharedLayer{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, layer, 1};
		constexpr VkImageSubresourceRange cacheLayer{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
		constexpr auto allAccess = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
		constexpr auto copyStage = VK_PIPELINE_STAGE_2_COPY_BIT;
		const auto sharedCopyLayout = store ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		const auto sharedCopyAccess = store ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT;
		if (graph) {
			const auto extent = portal ? cacheResolution : resolution;
			const std::string label = portal ? "far shadow" : "static shadow " + std::to_string(layer);
			graph.Image(cacheImage, std::string(graphView) + " " + label + " cache",
				{extent, extent}, cfg::kShadowMapFormat, 1, !store);
			graph.Pass(std::string(graphView) + (store ? " store " : " restore ") + label, "Shadow");
			graph.Viewport({resolution, resolution});
			graph.Use(aShadowMap.image, store ? GraphAccess::CopySource : GraphAccess::CopyDestination, layer);
			graph.Use(cacheImage, store ? GraphAccess::CopyDestination : GraphAccess::CopySource);
		}
		lut::image_barrier(aCmdBuff, aShadowMap.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, allAccess,
			store ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : directionalShadowLayout,
			copyStage, sharedCopyAccess, sharedCopyLayout, sharedLayer);
		if (store)
			lut::image_barrier(aCmdBuff, cacheImage, copyStage, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
				initialized ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
				copyStage, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, cacheLayer);
		const VkImageSubresourceLayers mainSubresource{VK_IMAGE_ASPECT_DEPTH_BIT, 0, layer, 1};
		const VkImageSubresourceLayers cachedSubresource{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
		VkImageCopy copy{};
		copy.srcSubresource = store ? mainSubresource : cachedSubresource;
		copy.dstSubresource = store ? cachedSubresource : mainSubresource;
		copy.extent = {resolution, resolution, 1};
		vkCmdCopyImage(aCmdBuff, store ? aShadowMap.image : cacheImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			store ? cacheImage : aShadowMap.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		if (store) {
			lut::image_barrier(aCmdBuff, cacheImage, copyStage, VK_ACCESS_2_TRANSFER_WRITE_BIT,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copyStage, VK_ACCESS_2_TRANSFER_READ_BIT,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cacheLayer);
			initialized = true;
		}
		lut::image_barrier(aCmdBuff, aShadowMap.image, copyStage, sharedCopyAccess, sharedCopyLayout,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
			VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, sharedLayer);
	};
	// Reuse scratch lists across linked views. The main camera's cache remains independent.
	std::array<ShadowLayerHistory, kSpotShadowLayer> portalShadowLayers;
	auto renderDirectionalShadows = [&](const glsl::SceneUniform& uniform, VkExtent2D viewport,
		const PortalFarShadowTarget* cache = nullptr) {
		if (uniform.directionalShadow.raster.z < 0.5f) {
			if (directionalShadowLayout == VK_IMAGE_LAYOUT_UNDEFINED) initializeUnusedShadowLayers(directionalShadowRange);
		} else {
			const auto resolution = shadowResolutionFor(uniform, kFarShadowLayer);
			const bool trackFar = cache && cache->image && resolution <= cacheResolution &&
				cache->history->TrackCamera(uniform.camera);
			// A cached depth layer covers its whole light frustum, including
			// casters outside today's receiver slice. Moving views only need
			// the receiver slice swept toward the sun.
			const auto& shadow = uniform.directionalShadow;
			for (uint32_t i = 0; i < kSpotShadowLayer; ++i) {
				auto& casters = portalShadowLayers[i].casters;
				casters.clear();
				const auto volume = trackFar && i == kFarShadowLayer
					? engine::DirectionalCasterVolume{engine::BuildFrustum(uniform.lightVP[i])}
					: engine::BuildDirectionalCasterVolume(uniform.lightVP[i], uniform.camera,
					uniform.projection, i ? uniform.cascadeSplits[i - 1] : 0.0f, uniform.cascadeSplits[i],
					shadow.sampling.z, shadow.sampling.y, shadowResolutionFor(uniform, i), {viewport.width, viewport.height});
				for (const auto& batch : aShadowBatches) {
					if (isShadowCaster(batch) && volume.Intersects(shadowBounds(batch)))
						casters.push_back(rigidShadowDraw(batch));
				}
			}
			using ShadowAction = engine::PortalFarShadowAction;
			auto action = ShadowAction::Render;
			if (trackFar) {
				const engine::PortalShadowKey key{uniform.camera, uniform.lightVP[kFarShadowLayer], resolution,
					glm::vec2(uniform.directionalShadow.raster), farCasterFingerprint(portalShadowLayers[kFarShadowLayer]),
					aPortalShadows->resourceRevision, aPortalShadows->skinFingerprint, aPortalShadows->lightEntityId};
				action = cache->history->Update(key);
			}
			auto layers = directionalShadowRange;
			if (action == ShadowAction::Restore) layers.layerCount = kFarShadowLayer;
			renderShadowLayers(uniform, layers, directionalShadowLayout, portalShadowLayers);
			if (action != ShadowAction::Render)
				copyShadowDepth(cache->image, *cache->initialized, kFarShadowLayer, resolution, action == ShadowAction::Store, true);
		}
		directionalShadowLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
	};

	// Linked cameras share the main camera's spotlight matrix and caster input.
	// Leave its layer readable as the directional cascades are redrawn per view.
	if (spotlightShadowEnabled)
		renderShadowLayers(aSceneUniform, spotlightShadowRange, VK_IMAGE_LAYOUT_UNDEFINED);
	else
		initializeUnusedShadowLayers(spotlightShadowRange);

	auto portalReadyFor = [&](bool enabled,
		glsl::SceneUniform const* sceneUniform,
		ImageAndView const* color,
		ImageAndView const* bright,
		ImageAndView const* normal,
		ImageAndView const* depth,
		VkDescriptorSet surfaceDesc,
		glm::mat4 const* surfaceTransform) {
		return enabled &&
			sceneUniform != nullptr &&
			color != nullptr &&
			bright != nullptr &&
			normal != nullptr &&
			depth != nullptr &&
			aPortalSurfacePipe != VK_NULL_HANDLE &&
			surfaceDesc != VK_NULL_HANDLE &&
			surfaceTransform != nullptr &&
			aPortalMeshIndex < aMeshInfos.size();
	};

	const bool portalReady = portalReadyFor(
		aPortalEnabled,
		aPortalSceneUniform,
		aPortalColor,
		aPortalBright,
		aPortalNormal,
		aPortalDepth,
		aPortalSurfaceDesc,
		aPortalSurfaceTransform);
	const bool portal2Ready = portalReadyFor(
		aPortal2Enabled,
		aPortal2SceneUniform,
		aPortal2Color,
		aPortal2Bright,
		aPortal2Normal,
		aPortal2Depth,
		aPortal2SurfaceDesc,
		aPortal2SurfaceTransform);
	if (aFrameGraph) for (auto& branch : aFrameGraph->branches) {
		if (branch.state == engine::FrameGraph::BranchState::Active &&
			((branch.name == "Portal A" && !portalReady) || (branch.name == "Portal B" && !portal2Ready)))
			branch.state = engine::FrameGraph::BranchState::ResourcesUnavailable;
	}

	const bool portalScratchReady = portalReadyFor(
		true,
		&aSceneUniform,
		aPortalRecursiveColor,
		aPortalRecursiveBright,
		aPortalRecursiveNormal,
		aPortalRecursiveDepth,
		aPortalRecursiveSurfaceDesc,
		aPortalSurfaceTransform);
	const bool portal2ScratchReady = portalReadyFor(
		true,
		&aSceneUniform,
		aPortal2RecursiveColor,
		aPortal2RecursiveBright,
		aPortal2RecursiveNormal,
		aPortal2RecursiveDepth,
		aPortal2RecursiveSurfaceDesc,
		aPortal2SurfaceTransform);

	struct PortalTargetSet {
		ImageAndView const* color = nullptr;
		ImageAndView const* bright = nullptr;
		ImageAndView const* normal = nullptr;
		ImageAndView const* depth = nullptr;
		VkDescriptorSet surfaceDesc = VK_NULL_HANDLE;
		VkDescriptorSet waveDesc = VK_NULL_HANDLE;
		VkExtent2D extent{};
	};

	struct NestedPortalSurface {
		bool draw = false;
		VkDescriptorSet surfaceDesc = VK_NULL_HANDLE;
		glm::mat4 const* surfaceTransform = nullptr;
		float phase = 0.0f;
		VkExtent2D extent{};
	};

	const auto renderPortalWave = [&](const glsl::SceneUniform& camera,
		const ImageAndView& color, const ImageAndView& depth, VkDescriptorSet descriptor, VkExtent2D extent) {
		const auto& wave = aPortalWave.crossing.wave;
		if (wave.strength <= 0.0f) return;
		const float reach = wave.radius + 2.1f * wave.width + 12.0f * aPortalWave.crossing.groundSpacing + 2.0f * wave.groundLift;
		const glm::vec3 bounds(reach);
		if (glm::dot(camera.portalClipPlane, glm::vec4(wave.origin, 1.0f)) < -reach ||
			!engine::IntersectsAabb(engine::BuildFrustum(camera.projCam), wave.origin - bounds, wave.origin + bounds))
			return;

		const std::string prefix = std::string(graphView) + " / ";
		VkRenderingAttachmentInfo colorAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		colorAtt.imageView = color.view;
		colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
		info.renderArea.extent = extent;
		info.layerCount = 1;
		info.colorAttachmentCount = 1;
		info.pColorAttachments = &colorAtt;

		if (!aPortalWave.crossing.groundDraws.empty()) {
			copyWaveBackground(color.image, portalSceneCopy, prefix + "Copy refraction background", extent);
			VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
			depthAtt.imageView = depth.view;
			depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
			depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
			info.pDepthAttachment = &depthAtt;
			vkCmdBeginRendering(aCmdBuff, &info);
			drawDisplacedGround(aPortalWave.crossing, descriptor, color.image, depth.image, camera.projCam,
				2.0f, 1.0f, prefix + "Portal", portalSceneCopy);
			vkCmdEndRendering(aCmdBuff);
			info.pDepthAttachment = nullptr;
		}

		copyWaveBackground(color.image, portalSceneCopy, prefix + "Copy crossing wave background", extent);
		graph.Pass(prefix + "Crossing wave", "Overlay");
		graph.Use(portalSceneCopy, GraphAccess::Sample);
		graph.Use(aPortalWave.maskImage, GraphAccess::Sample);
		graph.Use(depth.image, GraphAccess::Sample);
		graph.Use(color.image, GraphAccess::LoadColor);
		const glsl::PortalWaveSurfaceParameters params{glm::inverse(camera.projCam),
			{wave.origin, wave.radius}, {wave.width, wave.strength, wave.textureScale, aExposure},
			camera.portalClipPlane, camera.portalViewport};
		vkCmdBeginRendering(aCmdBuff, &info);
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalWave.surfacePipeline);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalWave.groundLayout, 0, 1,
			&descriptor, 0, nullptr);
		vkCmdPushConstants(aCmdBuff, aPortalWave.groundLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
		vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
		vkCmdEndRendering(aCmdBuff);
	};

	// Portals use forward MRT even when the main camera uses deferred shading.
	// Both paths can batch the same rigid runs and keep per-object exceptions.
	const auto drawRigidOpaque = [&](const std::vector<RenderBatch>& batches,
		VkPipeline directPipe, VkPipeline instancePipe, bool portal) {
		// The lighting worker has joined. Only the independent emitter index knows
		// which individual meshes actually passed the size and material checks.
		const bool tagEmitters = !portal && deferred && aGi && !aGi->trace && aEmitters;
		const auto bindOpaqueMaterial = [&](uint32_t material, const RenderBatch* single, bool indexed = false) {
			ObjectPC pc{};
			if (single) {
				pc.transform = single->transform;
				pc.clipPlane = single->clipPlane;
				if (single->mainViewOnly && aSceneUniform.checkpointWave.Active())
					pc.boneBaseIndex = glsl::kCheckpointWaveDrawBit;
			}
			if (material < aMaterials.size()) {
				const auto& mat = aMaterials[material];
				pc.baseColorFactor = mat.baseColorFactor;
				pc.emissiveFactor = mat.emissiveFactor;
				pc.metallicFactor = mat.metallicFactor;
				pc.roughnessFactor = mat.roughnessFactor;
				pc.alphaCutoff = mat.alphaCutoff;
			} else {
				pc.baseColorFactor = glm::vec4(1.0f);
				pc.roughnessFactor = 0.8f;
				pc.alphaCutoff = 0.5f;
			}
			if (indexed) pc.boneBaseIndex |= 0x10000000u; // Matches pbr_fragment.glsl.
			pc.emissiveFactor.a = single ? single->ditherFade : 1.0f;
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 1, 1,
				&aMaterialDescriptors[material], 0, nullptr);
		};
		bool directBound = false;
		const auto drawSingle = [&](const RenderBatch& batch, bool indexed) {
			if (!directBound) vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, directPipe);
			directBound = true;
			bindOpaqueMaterial(batch.materialIndex, &batch, indexed);
			bindDirectMesh(batch.meshIndex);
			vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[batch.meshIndex].indices.size()), 1, 0, 0, 0);
		};
		// Keep draws with per-object fragment constants in their original place.
		// The material table has already assigned distinct slots to overrides.
		const auto drawOpaqueRun = [&](const auto& draws, bool indexed = false) {
			if (instancePipe && aInstancing->stream.Fits(draws.size())) {
				aInstancing->stream.Draw<false>(aCmdBuff, instancePipe, geometry, draws,
					[](const auto& draw) -> const glm::mat4& { return draw.transform; },
					[&](uint32_t material) { bindOpaqueMaterial(material, nullptr, indexed); });
				directBound = false;
			} else {
				for (const auto& draw : draws) drawSingle(draw, indexed);
			}
		};
		// Blended objects render in a separate sorted pass. They must not split
		// otherwise compatible opaque groups. Keep the all-opaque path zero-copy.
		size_t firstOpaque = 0;
		std::vector<const RenderBatch*> mixed, sampled;
		const auto appendOpaque = [&](size_t end) {
			for (; firstOpaque < end; ++firstOpaque) mixed.push_back(&batches[firstOpaque]);
		};
		const auto flushOpaque = [&](size_t end) {
			if (!mixed.empty()) {
				appendOpaque(end);
				drawOpaqueRun(mixed | std::views::transform([](const RenderBatch* draw) -> const RenderBatch& { return *draw; }));
				mixed.clear();
			} else if (end > firstOpaque) {
				drawOpaqueRun(std::span<const RenderBatch>(batches).subspan(firstOpaque, end - firstOpaque));
			}
			if (!sampled.empty()) {
				drawOpaqueRun(sampled | std::views::transform([](const RenderBatch* draw) -> const RenderBatch& { return *draw; }), true);
				sampled.clear();
			}
		};
		for (size_t i = 0; i < batches.size(); ++i) {
			const auto& batch = batches[i];
			if ((portal && (batch.mainViewOnly || batch.meshIndex >= aMeshInfos.size() ||
				batch.materialIndex >= aMaterialDescriptors.size())) ||
				(aComposition && engine::IsBlendMaterial(batch.materialIndex, aMaterials))) {
				appendOpaque(i);
				firstOpaque = i + 1;
				continue;
			}
			const bool indexed = tagEmitters && batch.isStatic && !batch.isPortalClone && aEmitters->Indexed(batch.entityId);
			if (batch.ditherFade != 1.0f || batch.clipPlane != glm::vec4(0.0f) || batch.mainViewOnly || batch.isPortalClone) {
				flushOpaque(i);
				drawSingle(batch, indexed);
				firstOpaque = i + 1;
			} else if (indexed) {
				// Keep indexed and ordinary instances sharing one material in distinct runs.
				appendOpaque(i);
				sampled.push_back(&batch);
				firstOpaque = i + 1;
			}
		}
		flushOpaque(batches.size());
		if (!portal && deferred && aInstancing && aInstancing->gpuStatic) {
			auto& gpu = *aInstancing->gpuStatic;
			vkCmdEndRendering(aCmdBuff);
			graph.Pass("Hi-Z + static culling", "Compute");
			graph.Use(aDepthAttach.image, GraphAccess::Sample);
			gpu.Cull(aCmdBuff, aSceneUniform.projCam, aSceneUniform.projection[1][1], aDepthAttach.image, aDepthAttach.view);
			aDeferred->BeginGeometry(aCmdBuff, aNormalImage, aDepthAttach, graph, true);
			if (graph && gpu.Layered()) graphShadows(aSceneUniform);
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, instancePipe);
			gpu.Draw<false>(aCmdBuff, geometry, [&](uint32_t material) { bindOpaqueMaterial(material, nullptr); });
		}
	};

	auto renderPortalView = [&](uint32_t endpoint, glsl::SceneUniform portalSceneUniform,
		const std::vector<RenderBatch>* portalBatches,
		ImageAndView const& portalColor,
		ImageAndView const& portalBright,
		ImageAndView const& portalNormal,
		ImageAndView const& portalDepth,
		VkDescriptorSet waveDescriptor,
		VkExtent2D portalExtent,
		glm::vec4 aperture,
		NestedPortalSurface const& nestedPortalA,
		NestedPortalSurface const& nestedPortalB, const engine::VolumetricLighting::PortalTarget* volumeTarget,
		float volumeWeight) {
		portalSceneUniform.portalViewport = {float(portalExtent.width), float(portalExtent.height), 0.0f, 0.0f};
		uploadSceneUniform(portalSceneUniform);
		graphMrt(graphView == "Portal A" ? "Portal A forward MRT" : "Portal B forward MRT",
			portalColor.image, portalBright.image, portalNormal.image, portalDepth.image, portalExtent);
		graphShadows(portalSceneUniform);

		VkImageSubresourceRange portalColorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		VkImageSubresourceRange portalDepthRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

		lut::image_barrier(aCmdBuff, portalColor.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, portalColorRange);
		lut::image_barrier(aCmdBuff, portalBright.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, portalColorRange);
		lut::image_barrier(aCmdBuff, portalNormal.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, portalColorRange);
		lut::image_barrier(aCmdBuff, portalDepth.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
			VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, portalDepthRange);

		VkRenderingAttachmentInfo portalDepthAtt{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
		portalDepthAtt.imageView = portalDepth.view;
		portalDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		portalDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		portalDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		portalDepthAtt.clearValue.depthStencil = { 1.f, 0 };

		VkRenderingAttachmentInfo portalColorAtts[3]{};
		portalColorAtts[0].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		portalColorAtts[0].imageView = portalColor.view;
		portalColorAtts[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		portalColorAtts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		portalColorAtts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		portalColorAtts[0].clearValue.color = { 0.02f, 0.03f, 0.05f, 1.0f };

		portalColorAtts[1] = portalColorAtts[0];
		portalColorAtts[1].imageView = portalBright.view;
		portalColorAtts[1].clearValue.color = { 0.f, 0.f, 0.f, 1.f };

		portalColorAtts[2] = portalColorAtts[0];
		portalColorAtts[2].imageView = portalNormal.view;
		portalColorAtts[2].clearValue.color = { 0.f, 0.f, 0.f, 0.f };

		VkRenderingInfo portalInfo{ VK_STRUCTURE_TYPE_RENDERING_INFO };
		portalInfo.renderArea.extent = portalExtent;
		portalInfo.layerCount = 1;
		portalInfo.colorAttachmentCount = 3;
		portalInfo.pColorAttachments = portalColorAtts;
		portalInfo.pDepthAttachment = &portalDepthAtt;

		if (aAntiAliasing && aAntiAliasing->msaa)
			aAntiAliasing->msaa->Attach(aCmdBuff, portalColorAtts, portalDepthAtt);
		vkCmdBeginRendering(aCmdBuff, &portalInfo);

		VkViewport portalVp{};
		portalVp.x = 0.f;
		portalVp.y = 0.f;
		portalVp.width = float(portalExtent.width);
		portalVp.height = float(portalExtent.height);
		portalVp.minDepth = 0.f;
		portalVp.maxDepth = 1.f;
		vkCmdSetViewport(aCmdBuff, 0, 1, &portalVp);
		// Clear the whole target and preserve the full projection. Restrict
		// rasterization to pixels reachable through this (possibly nested) gate.
		const glm::vec2 size(portalExtent.width, portalExtent.height);
		const auto lo = glm::ivec2(glm::floor(size * glm::max(glm::vec2(aperture) - kPortalGuardUV, glm::vec2(0))));
		const auto hi = glm::ivec2(glm::ceil(size * glm::min(glm::vec2(aperture.z, aperture.w) + kPortalGuardUV, glm::vec2(1))));
		const VkRect2D portalScissor{{lo.x, lo.y}, {uint32_t(hi.x - lo.x), uint32_t(hi.y - lo.y)}};
		vkCmdSetScissor(aCmdBuff, 0, 1, &portalScissor);

		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
		const std::vector<RenderBatch>& batchesForPortal = portalBatches ? *portalBatches : aBatches;
		const auto portalInstancePipe = aInstancing && portalSceneUniform.renderMode == engine::view_mode::Default
			? aInstancing->forward : VK_NULL_HANDLE;
		drawRigidOpaque(batchesForPortal, aGraphicsPipe, portalInstancePipe, true);

		if (aSkinnedPipe != VK_NULL_HANDLE && aSkinnedBatches && !aSkinnedBatches->empty() &&
			aMeshJoints && aMeshWeights && aBoneDescriptorSet != VK_NULL_HANDLE)
		{
			struct alignas(16) SkinnedPC {
				glm::mat4 transform;
				glm::vec4 baseColorFactor;
				glm::vec4 emissiveFactor;
				float metallicFactor;
				float roughnessFactor;
				float alphaCutoff;
				uint32_t boneBaseIndex;
				glm::vec4 clipPlane;
			};

			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipe);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 2, 1, &aBoneDescriptorSet, 0, nullptr);

			for (const auto& batch : *aSkinnedBatches) {
				if (batch.mainViewOnly) continue;
				uint32_t meshIdx = batch.meshIndex;
				uint32_t matIdx = batch.materialIndex;
				if (aComposition && engine::IsBlendMaterial(matIdx, aMaterials)) continue;
				if (meshIdx >= aMeshInfos.size() || matIdx >= aMaterialDescriptors.size()) {
					continue;
				}

				auto jIt = aMeshJoints->find(meshIdx);
				auto wIt = aMeshWeights->find(meshIdx);
				if (jIt == aMeshJoints->end() || wIt == aMeshWeights->end()) {
					continue;
				}

				SkinnedPC pc{};
				pc.transform = batch.transform;
				pc.boneBaseIndex = batch.boneBaseIndex;
				pc.clipPlane = batch.clipPlane;
				if (matIdx < aMaterials.size()) {
					pc.baseColorFactor = aMaterials[matIdx].baseColorFactor;
					pc.emissiveFactor = aMaterials[matIdx].emissiveFactor;
					pc.metallicFactor = aMaterials[matIdx].metallicFactor;
					pc.roughnessFactor = aMaterials[matIdx].roughnessFactor;
					pc.alphaCutoff = aMaterials[matIdx].alphaCutoff;
				}
				else {
					pc.baseColorFactor = glm::vec4(1.0f);
					pc.emissiveFactor = glm::vec4(0.0f);
					pc.metallicFactor = 0.0f;
					pc.roughnessFactor = 0.8f;
					pc.alphaCutoff = 0.5f;
				}
				pc.emissiveFactor.a = batch.ditherFade;

				vkCmdPushConstants(aCmdBuff, aSkinnedPipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SkinnedPC), &pc);
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 1, 1, &aMaterialDescriptors[matIdx], 0, nullptr);

				VkDeviceSize z = 0;
				bindDirectMesh(meshIdx);
				vkCmdBindVertexBuffers(aCmdBuff, 3, 1, &jIt->second.buffer, &z);
				vkCmdBindVertexBuffers(aCmdBuff, 4, 1, &wIt->second.buffer, &z);
				vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[meshIdx].indices.size()), 1, 0, 0, 0);
			}
		}

		auto drawNestedPortalSurface = [&](NestedPortalSurface const& nestedPortal) {
			if (!nestedPortal.draw ||
				aPortalSurfacePipe == VK_NULL_HANDLE ||
				nestedPortal.surfaceDesc == VK_NULL_HANDLE ||
				nestedPortal.surfaceTransform == nullptr ||
				aPortalMeshIndex >= aMeshInfos.size())
			{
				return;
			}

			const uint32_t meshIdx = aPortalMeshIndex;
			graphPortalRead(nestedPortal.surfaceDesc);
			const auto portalPc = PortalViewConstants(*nestedPortal.surfaceTransform, aPortalEffectTime,
				nestedPortal.phase, portalExtent, nestedPortal.extent);
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalSurfacePipe);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 1, 1, &nestedPortal.surfaceDesc, 0, nullptr);
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(portalPc), &portalPc);
			bindDirectMesh(meshIdx);
			vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[meshIdx].indices.size()), 1, 0, 0, 0);
		};
		drawNestedPortalSurface(nestedPortalA);
		drawNestedPortalSurface(nestedPortalB);

		if (skyboxPipe != VK_NULL_HANDLE && skyboxVBO != VK_NULL_HANDLE) {
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipe);
			vkCmdSetViewport(aCmdBuff, 0, 1, &portalVp);
			vkCmdSetScissor(aCmdBuff, 0, 1, &portalScissor);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipeLayout, 0, 1, &skyboxDescSet, 0, nullptr);
			vkCmdPushConstants(aCmdBuff, skyboxPipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(backgroundEv), &backgroundEv);
			VkDeviceSize offsets[1] = { 0 };
			vkCmdBindVertexBuffers(aCmdBuff, 0, 1, &skyboxVBO, offsets);
			vkCmdDraw(aCmdBuff, 36, 1, 0, 0);
		}

		vkCmdEndRendering(aCmdBuff);

		const uint32_t compositionView = portalColor.image == (aPortalColor ? aPortalColor->image : VK_NULL_HANDLE) ? 1u :
            portalColor.image == (aPortalRecursiveColor ? aPortalRecursiveColor->image : VK_NULL_HANDLE) ? 2u :
            portalColor.image == (aPortal2Color ? aPortal2Color->image : VK_NULL_HANDLE) ? 3u : 4u;
        if (volumeTarget)
            aVolumetric->renderer.RecordPortal(aCmdBuff, aSceneDescriptors, portalSceneUniform, aVolumetric->settings,
                *volumeTarget, portalColor, portalDepth, portalExtent, aShadowMap.image, volumeWeight,
                aFrameGraph, graphView == "Portal A" ? "Portal A" : "Portal B");
        drawTransparency(portalSceneUniform, compositionView, batchesForPortal, portalDepth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, portalExtent);
        if (!aComposition) depthRead(portalDepth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        renderPortalWave(portalSceneUniform, portalColor, portalDepth, waveDescriptor, portalExtent);
		if (aPortalShards && aPortalShards->portalSceneCopyDescriptor && portalSceneCopy) {
			// A linked camera looks out through the other surface. Its own exit glass
			// is coplanar with the rider cut and must never cover the entire preview.
			const auto* exit = portalSceneUniform.portalClipPlane != glm::vec4(0.0f)
				? aPortalShards->portalSurfaces[1u - endpoint] : nullptr;
			const auto backfaces = FindPortalBackfaces(*aPortalShards, portalSceneUniform, aPortalEffectTime, exit);
			if (!backfaces.empty()) {
				const std::string prefix = std::string(graphView) + " / ";
				copyWaveBackground(portalColor.image, portalSceneCopy, prefix + "Copy backface refraction background", portalExtent);
				VkRenderingAttachmentInfo colorAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
				colorAtt.imageView = portalColor.view;
				colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
				colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
				depthAtt.imageView = portalDepth.view;
				depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
				depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
				depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
				VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
				info.renderArea.extent = portalExtent;
				info.layerCount = 1;
				info.colorAttachmentCount = 1;
				info.pColorAttachments = &colorAtt;
				info.pDepthAttachment = &depthAtt;
				vkCmdBeginRendering(aCmdBuff, &info);
				vkCmdSetViewport(aCmdBuff, 0, 1, &portalVp);
				vkCmdSetScissor(aCmdBuff, 0, 1, &portalScissor);
				drawPortalBackfaces(backfaces, portalSceneCopy, aPortalShards->portalSceneCopyDescriptor,
					portalColor.image, portalDepth.image, prefix + "Portal backface refraction", portalExtent);
				vkCmdEndRendering(aCmdBuff);
			}
		}
		for (const auto image : {portalColor.image, portalBright.image}) {
			lut::image_barrier(aCmdBuff, image,
				VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, portalColorRange);
		}
	};

	const PortalTargetSet portalFinalTarget{
		aPortalColor,
		aPortalBright,
		aPortalNormal,
		aPortalDepth,
		aPortalSurfaceDesc,
		aPortalWave.portalDescriptors[0],
		aPortalResolution ? aPortalResolution->primary[0] : aImageExtent
	};
	const PortalTargetSet portalScratchTarget{
		aPortalRecursiveColor,
		aPortalRecursiveBright,
		aPortalRecursiveNormal,
		aPortalRecursiveDepth,
		aPortalRecursiveSurfaceDesc,
		aPortalWave.portalDescriptors[1],
		aPortalResolution ? aPortalResolution->nested[0] : aImageExtent
	};
	const PortalTargetSet portal2FinalTarget{
		aPortal2Color,
		aPortal2Bright,
		aPortal2Normal,
		aPortal2Depth,
		aPortal2SurfaceDesc,
		aPortalWave.portalDescriptors[2],
		aPortalResolution ? aPortalResolution->primary[1] : aImageExtent
	};
	const PortalTargetSet portal2ScratchTarget{
		aPortal2RecursiveColor,
		aPortal2RecursiveBright,
		aPortal2RecursiveNormal,
		aPortal2RecursiveDepth,
		aPortal2RecursiveSurfaceDesc,
		aPortalWave.portalDescriptors[3],
		aPortalResolution ? aPortalResolution->nested[1] : aImageExtent
	};

	auto renderPortalTarget = [&](uint32_t endpoint, PortalTargetSet const& target,
		glsl::SceneUniform const& sceneUniform,
		const std::vector<RenderBatch>* batches, glm::vec4 aperture,
		const std::array<NestedPortalSurface, 2>& nested, const PortalFarShadowTarget* cache = nullptr,
		const engine::VolumetricLighting::PortalTarget* volumeTarget = nullptr, float volumeWeight = 0.0f) {
		graphView = endpoint == 0 ? "Portal A" : "Portal B";
		renderDirectionalShadows(sceneUniform, target.extent, cache);
		renderPortalView(endpoint, sceneUniform, batches, *target.color, *target.bright, *target.normal, *target.depth,
			target.waveDesc, target.extent, aperture, nested[0], nested[1], volumeTarget, volumeWeight);
	};

	const PortalTargetSet scratchTargets[]{portalScratchTarget, portal2ScratchTarget};
	const bool scratchReady[]{portalScratchReady, portal2ScratchReady};
	const glm::mat4* surfaces[]{aPortalSurfaceTransform, aPortal2SurfaceTransform};
	const float phases[]{0.0f, kPortal2Phase};
	auto renderPortalRoot = [&](uint32_t endpoint, const PortalTargetSet& target,
		const glsl::SceneUniform& camera, const std::vector<RenderBatch>* batches, const PortalNestedViews* children) {
		std::array<NestedPortalSurface, 2> nested{};
		if (children) for (uint32_t i = 0; i < children->size(); ++i) {
			const auto& child = (*children)[i];
			if (!child || !scratchReady[i]) continue;
			const auto& scratch = scratchTargets[i];
			renderPortalTarget(i, scratch, child->camera, &child->batches, child->aperture, {});
			nested[i] = {true, scratch.surfaceDesc, surfaces[i], phases[i], scratch.extent};
		}
		const auto aperture = aPortalResolution ? aPortalResolution->aperture[endpoint] : glm::vec4(0, 0, 1, 1);
		renderPortalTarget(endpoint, target, camera, batches, aperture, nested,
			aPortalShadows ? &aPortalShadows->roots[endpoint] : nullptr,
			aVolumetric ? aVolumetric->portals[endpoint] : nullptr,
			aVolumetric ? aVolumetric->portalWeights[endpoint] : 0.0f);
	};
	if (portalReady)
		renderPortalRoot(0, portalFinalTarget, *aPortalSceneUniform, aPortalBatches, aPortalNestedViews);
	if (portal2Ready)
		renderPortalRoot(1, portal2FinalTarget, *aPortal2SceneUniform, aPortal2Batches, aPortal2NestedViews);
    // Final linked views have independent histories; recursive scratch views are current-frame inputs.
    if (aAntiAliasing && aAntiAliasing->geometry && aComposition) {
        const ImageAndView* colors[]{aPortalColor, aPortal2Color};
        const ImageAndView* depths[]{aPortalDepth, aPortal2Depth};
        const bool ready[]{portalReady, portal2Ready};
        for (uint32_t i = 0; i < 2; ++i) if (ready[i] && aAntiAliasing->portals[i]) {
            const auto& color = *colors[i];
            lut::image_barrier(aCmdBuff, color.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
            aAntiAliasing->portals[i]->Resolve(aCmdBuff, aAntiAliasing->slot, color.image, *aAntiAliasing->geometry,
                depths[i]->image, aFrameGraph, aComposition->Reactive(i == 0 ? 1 : 3).image, true, i == 0 ? "Portal A" : "Portal B");
            lut::image_barrier(aCmdBuff, color.image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
        }
    }
    graphView = "Main";
	const auto& shadow = aSceneUniform.directionalShadow;
	if (aPathTracer && !aVolumetric) {
		// Only the matched fog pass needs raster shadow maps in PT. Portal views may still
		// have populated the shared shadow array before the main view.
		for (auto& layer : aShadows.mainHistory) layer.valid = false;
		if (directionalShadowLayout == VK_IMAGE_LAYOUT_UNDEFINED)
			initializeUnusedShadowLayers(directionalShadowRange);
	} else if (shadow.raster.z < 0.5f) {
		for (auto& layer : aShadows.mainHistory) layer.valid = false;
		renderDirectionalShadows(aSceneUniform, aImageExtent);
	} else {
		// Portal cameras write to this same array. A prior main frame may only
		// be imported when no linked view has touched it in the meantime.
		const bool intact = directionalShadowLayout == VK_IMAGE_LAYOUT_UNDEFINED;
		const bool indexed = aPortalShadows && aPortalShadows->mainCasters;
		const bool separate = indexed && aPortalShadows->separateStatic;
		const bool cacheable = aPortalShadows && (separate || !skinnedShadowAvailable);
		for (uint32_t i = 0; i < kSpotShadowLayer; ++i) {
			auto& layer = aShadows.mainHistory[i];
			const bool gpu = indexed && aPortalShadows->gpu && aInstancing && aInstancing->gpuStatic &&
				(*aPortalShadows->mainCasters)[i].size() >= PortalDirectionalShadowPass::minGpuCasters;
			layer.moving.clear();
			uint32_t selectedGpu = 0;
			const auto& lightVP = aSceneUniform.lightVP[i];
			const auto volume = engine::BuildDirectionalCasterVolume(lightVP, aSceneUniform.camera,
				aSceneUniform.projection, i ? aSceneUniform.cascadeSplits[i - 1] : 0.0f, aSceneUniform.cascadeSplits[i],
				shadow.sampling.z, shadow.sampling.y, layerResolution, {aImageExtent.width, aImageExtent.height});
			const ShadowLayerHistory::Key key{lightVP, glm::vec2(shadow.raster),
				aPortalShadows ? aPortalShadows->resourceRevision : 0, aPortalShadows ? aPortalShadows->lightEntityId : 0,
				gpu ? aPortalShadows->gpuPixelError : 0.f, gpu, indexed ? aPortalShadows->staticRevision : 0};
			bool reuse = cacheable && layer.valid && layer.key == key;
			layer.valid = false;
			const auto selection = separate ? aPortalShadows->selections[i] : engine::SunCasterSelection{};
			const bool retained = reuse && selection.generation && selection.generation == layer.selectionGeneration;
			if (!retained) layer.nextMask.assign(gpu ? aInstancing->gpuStatic->ShadowSlotCount() : 0, 0);
			size_t count = 0;
			const auto appendCaster = [&](const RenderBatch& batch, bool transient) {
				if (!isShadowCaster(batch)) return;
				// Unknown source bounds pass the spatial index conservatively.
				// Recover their actual mesh bounds before adding a depth draw.
				if ((!indexed || !batch.bounds.Valid()) && !volume.Intersects(shadowBounds(batch))) return;
				if (transient) {
					layer.moving.push_back(rigidShadowDraw(batch));
					return;
				}
				if (gpu && batch.isStatic) {
					const auto slot = aInstancing->gpuStatic->ShadowSlot(batch);
					if (slot != UINT32_MAX) {
						layer.nextMask[slot] = 1;
						++selectedGpu;
						return;
					}
				}
				const auto draw = rigidShadowDraw(batch);
				if (count == layer.casters.size()) {
					layer.casters.push_back(draw);
					reuse = false;
				} else if (!reuse || layer.casters[count] != draw) {
					layer.casters[count] = draw;
					reuse = false;
				}
				++count;
			};
			if (indexed) {
				const auto& candidates = (*aPortalShadows->mainCasters)[i];
				if (retained) {
					count = layer.casters.size();
					selectedGpu = layer.gpuCount;
				}
				for (size_t j = retained ? selection.staticCount : 0; j < candidates.size(); ++j)
					appendCaster(*candidates[j], separate && j >= selection.staticCount);
			} else {
				for (const auto& batch : aShadowBatches) appendCaster(batch, false);
			}
			if (!retained && !selectedGpu) layer.nextMask.clear();
			const bool matches = retained || (reuse && count == layer.casters.size() && layer.gpuMask == layer.nextMask);
			layer.casters.resize(count);
			if (!retained) layer.gpuMask.swap(layer.nextMask);
			layer.selectionGeneration = selection.generation;
			layer.gpuCount = selectedGpu;
			const bool dynamic = skinnedShadowAvailable || !layer.moving.empty();
			using Action = engine::SunDepthAction;
			auto action = layer.depth.Plan(matches, intact, dynamic, separate && count + selectedGpu >= 128);
			const auto resolution = shadowResolutionFor(aSceneUniform, i);
			if ((action == Action::RenderAndSave || action == Action::SaveAtlas) &&
				!layer.EnsureStorage(aShadows.allocator, resolution)) action = Action::RenderAll;
			const VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1};
			if (action == Action::Import || action == Action::SaveAtlas) graph.ImportContents(aShadowMap.image, i);
			if (action == Action::RenderAll || action == Action::RenderAndSave) {
				renderShadowLayers(aSceneUniform, range, directionalShadowLayout, {&layer, 1},
					action == Action::RenderAll ? ShadowPhase::Complete : ShadowPhase::Static);
			}
			if (action == Action::Restore || action == Action::RenderAndSave || action == Action::SaveAtlas) {
				copyShadowDepth(layer.staticDepth.image, layer.initialized, i, resolution, action != Action::Restore, false);
				if (dynamic)
					renderShadowLayers(aSceneUniform, range, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
						{&layer, 1}, ShadowPhase::Overlay);
			}
			if (aPortalShadows && aPortalShadows->stats) {
				aPortalShadows->stats->gpuCandidates += selectedGpu;
				aPortalShadows->stats->cachedLayers += action == Action::Import || action == Action::Restore;
			}
			layer.depth.Recorded(action, dynamic);
			layer.key = key;
			layer.valid = cacheable;
		}
	}
	uploadSceneUniform(aSceneUniform);
    if (aSceneUniform.renderMode == engine::view_mode::Shadow) {
        renderGeometryView();
        finishFrame();
        return;
    }


	// ==========================================================
	// PASS 1: 鍦烘櫙娓叉煋 + 浜害鎻愬彇 (MRT -> Offscreen + Bright)
	// ==========================================================
	// Transition offscreen + bright targets to color attachment layouts
	lut::image_barrier(aCmdBuff, aOffscreenColor.image,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
		VK_IMAGE_LAYOUT_UNDEFINED,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VkImageSubresourceRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
	);
	// Before the main MRT discards the previous frame, preserve just its grade
	// coverage at quarter width and height. No per-frame history pass or readback.
	if (aCameraEffects.portalHistoryWeight > 0.0f) {
		const auto mask = aPortalWave.handoffMask;
		const auto extent = aPortalWave.handoffExtent;
		graph.Image(mask, "Portal grade history", extent, VK_FORMAT_R16G16B16A16_SFLOAT, 1, !aPortalWave.captureHandoff);
		if (aPortalWave.captureHandoff) {
			graph.Pass("Capture portal grade at handoff", "Transfer");
			graph.ImportContents(aBrightColor.image, 0);
			graph.Use(aBrightColor.image, GraphAccess::CopySource);
			graph.Use(mask, GraphAccess::CopyDestination);
			const VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			lut::image_barrier(aCmdBuff, aBrightColor.image,
				VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, colorRange);
			lut::image_barrier(aCmdBuff, mask,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
				VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, colorRange);
			const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			if (extent.width == aImageExtent.width && extent.height == aImageExtent.height) {
				// Some devices support sampling this HDR format but cannot scale it in a blit.
				const VkImageCopy copy{layer, {}, layer, {}, {extent.width, extent.height, 1}};
				vkCmdCopyImage(aCmdBuff, aBrightColor.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					mask, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			} else {
				VkImageBlit blit{};
				blit.srcSubresource = blit.dstSubresource = layer;
				blit.srcOffsets[1] = {int32_t(aImageExtent.width), int32_t(aImageExtent.height), 1};
				blit.dstOffsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
				vkCmdBlitImage(aCmdBuff, aBrightColor.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					mask, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
			}
			lut::image_barrier(aCmdBuff, mask,
				VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorRange);
		}
	}
	lut::image_barrier(aCmdBuff, aBrightColor.image,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
		VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
		VK_IMAGE_LAYOUT_UNDEFINED,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VkImageSubresourceRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
	);

	// 銆愭柊澧炶ˉ婕?1銆戯細灏嗘硶绾跨紦鍐查噸缃负鍙啓鍏ョ姸鎬?
	lut::image_barrier(aCmdBuff, aNormalImage.image,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VkImageSubresourceRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
	);

	// 銆愭柊澧炶ˉ婕?2銆戯細灏嗘繁搴︾紦鍐查噸缃负鍙鍐欑姸鎬侊紒(鏋佸叾鍏抽敭锛屽惁鍒欐繁搴︽祴璇曞叏宕?
	lut::image_barrier(aCmdBuff, aDepthAttach.image,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		VkImageSubresourceRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 }
	);


	VkRenderingAttachmentInfo depthAttachmentInfo{};
	depthAttachmentInfo.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	depthAttachmentInfo.imageView = aDepthAttach.view;
	depthAttachmentInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depthAttachmentInfo.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	depthAttachmentInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depthAttachmentInfo.clearValue.depthStencil = { 1.f, 0 };

	VkRenderingAttachmentInfo colorAtts[3]{};

	// 闄勪欢 0: Scene Color
	colorAtts[0].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	colorAtts[0].imageView = aOffscreenColor.view;
	colorAtts[0].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	colorAtts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAtts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAtts[0].clearValue.color = aEditorBackdrop ? VkClearColorValue{ 0.0f, 0.0f, 0.0f, 0.0f } : aClearColor;

	// 闄勪欢 1: Bright Color
	colorAtts[1] = colorAtts[0];
	colorAtts[1].imageView = aBrightColor.view;
	colorAtts[1].clearValue.color = { 0.f, 0.f, 0.f, 1.f };

	// 銆愭柊澧炪€戦檮浠?2: Normal Buffer
	colorAtts[2] = colorAtts[0];
	colorAtts[2].imageView = aNormalImage.view;
	colorAtts[2].clearValue.color = { 0.f, 0.f, 0.f, 0.f }; // 榛樿鑳屾櫙鏃犳硶绾夸笖缁濆鍏夋粦(0)

	VkRenderingInfo mrtInfo{ VK_STRUCTURE_TYPE_RENDERING_INFO };
	mrtInfo.renderArea.extent = aImageExtent;
	mrtInfo.layerCount = 1;
	mrtInfo.colorAttachmentCount = 3; // <-- 鏀逛负 3
	mrtInfo.pColorAttachments = colorAtts;
	mrtInfo.pDepthAttachment = &depthAttachmentInfo;

	if (aRayQuery) aRayQuery->RecordBuild(aCmdBuff, aFrameGraph);
	// Only standalone DDGI owns a composite. A cache is updated after the
	// shared TLAS build and consumed later by the RTGI trace in this frame.
	if (auto* probes = aDdgi ? aDdgi : aGi ? aGi->cache : nullptr)
		probes->RecordProbes(aCmdBuff, aSceneUniform.projCam, aFrameGraph);
	const VkViewport vp{0.f, 0.f, float(aImageExtent.width), float(aImageExtent.height), 0.f, 1.f};
	const VkRect2D scissor{{0,0}, aImageExtent};
	if (aPathTracer) {
		const float backgroundGain = !aEditorBackdrop && skyboxPipe ? std::exp2(backgroundEv) : 0.f;
		aPathTracer->Record(aCmdBuff, aSceneDescriptors, aSceneUniform, aOffscreenColor, aBrightColor,
			aDepthAttach, skyboxDescSet, backgroundGain, graph);
	} else {
	const VkPipeline mainOpaquePipeline = deferred ? aDeferred->GeometryPipeline() : aGraphicsPipe;
	const VkPipeline mainSkinnedPipeline = deferred ? aDeferred->SkinnedPipeline() : aSkinnedPipe;
	if (deferred) {
		aDeferred->BeginGeometry(aCmdBuff, aNormalImage, aDepthAttach, graph);
		// Opaque layered surfaces need their tangent frame to shade in the
		// geometry pass. Ordinary deferred pixels only read shadows in Light.
		const auto layered = [&](const RenderBatch& batch) {
			if (batch.materialIndex >= aMaterials.size()) return false;
			const auto& mat = aMaterials[batch.materialIndex];
			if (mat.RequiresBlending()) return false;
			return batch.materialInstance && batch.materialInstance->Valid()
				? batch.materialInstance->properties.UsesLayers()
				: mat.fromGltf && mat.imported.UsesLayers();
		};
		if (graph && (std::any_of(aBatches.begin(), aBatches.end(), layered) ||
			(aSkinnedBatches && std::any_of(aSkinnedBatches->begin(), aSkinnedBatches->end(), layered))))
			graphShadows(aSceneUniform);
	}
	else {
		if (aAntiAliasing && aAntiAliasing->msaa)
			aAntiAliasing->msaa->Attach(aCmdBuff, colorAtts, depthAttachmentInfo);
		graphMrt("Forward MRT (opaque / skinned / skybox)", aOffscreenColor.image,
			aBrightColor.image, aNormalImage.image, aDepthAttach.image, aImageExtent);
		graphShadows(aSceneUniform);
		vkCmdBeginRendering(aCmdBuff, &mrtInfo);
	}

	// Viewport / scissor
	vkCmdSetViewport(aCmdBuff, 0, 1, &vp);
	vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);

	vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
	const VkPipeline instancePipe = !aInstancing || aSceneUniform.renderMode != engine::view_mode::Default
		? VK_NULL_HANDLE : deferred ? aDeferred->InstancedGeometryPipeline() : aInstancing->forward;
	drawRigidOpaque(aBatches, mainOpaquePipeline, instancePipe, false);

	auto drawForwardSurfaces = [&]() {
		if (portalReady)
		{
			graphPortalRead(aPortalSurfaceDesc);
			uint32_t meshIdx = aPortalMeshIndex;
			const auto portalPc = PortalViewConstants(*aPortalSurfaceTransform, aPortalEffectTime,
				0.0f, aImageExtent, portalFinalTarget.extent);
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalSurfacePipe);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 1, 1, &aPortalSurfaceDesc, 0, nullptr);
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(portalPc), &portalPc);
			bindDirectMesh(meshIdx);
			vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[meshIdx].indices.size()), 1, 0, 0, 0);
		}
		if (portal2Ready)
		{
			graphPortalRead(aPortal2SurfaceDesc);
			uint32_t meshIdx = aPortalMeshIndex;
			const auto portalPc = PortalViewConstants(*aPortal2SurfaceTransform, aPortalEffectTime,
				kPortal2Phase, aImageExtent, portal2FinalTarget.extent);
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalSurfacePipe);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 1, 1, &aPortal2SurfaceDesc, 0, nullptr);
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(portalPc), &portalPc);
			bindDirectMesh(meshIdx);
			vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[meshIdx].indices.size()), 1, 0, 0, 0);
		}

		// =====================================================================
		// 闃舵 1.5锛氱敾銆愬ぉ绌虹洅銆?(姝ゆ椂鍒╃敤 Early-Z 鍓旈櫎琚缓绛戞尅浣忕殑澶╃┖鍍忕礌锛屾€ц兘鏋侀珮锛?
		// =====================================================================
		if (aSceneUniform.renderMode == engine::view_mode::Default && !aEditorBackdrop && skyboxPipe != VK_NULL_HANDLE && skyboxVBO != VK_NULL_HANDLE) {
			vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipe);

			// 鏄惧紡璁剧疆瑙嗗彛鍜岃鍓尯鍩?
			VkViewport viewport{};
			viewport.x = 0.0f;
			viewport.y = 0.0f;
			viewport.width = (float)aImageExtent.width;
			viewport.height = (float)aImageExtent.height;
			viewport.minDepth = 0.0f;
			viewport.maxDepth = 1.0f;
			vkCmdSetViewport(aCmdBuff, 0, 1, &viewport);

			VkRect2D scissor{};
			scissor.offset = { 0, 0 };
			scissor.extent = aImageExtent;
			vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);

			// 缁戝畾澶╃┖鐩掔殑绠＄嚎甯冨眬鍜屾弿杩扮锛屽崰鐢?Set 0
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipeLayout, 0, 1, &skyboxDescSet, 0, nullptr);
			vkCmdPushConstants(aCmdBuff, skyboxPipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(backgroundEv), &backgroundEv);
			VkDeviceSize offsets[1] = { 0 };
			vkCmdBindVertexBuffers(aCmdBuff, 0, 1, &skyboxVBO, offsets);

			vkCmdDraw(aCmdBuff, 36, 1, 0, 0);
		}
	};
	if (!deferred) drawForwardSurfaces();

	// =====================================================================
	// 銆愭柊澧炪€戯細鍦?MRT 缁撴潫鍓嶏紝琛ヤ笂涓嶉€忔槑鐨勯楠煎姩鐢伙紒
	// 杩欐牱瀹冧滑鎵嶈兘鎶婃繁搴﹀拰娉曠嚎鍐欏叆 G-Buffer锛屽弬涓?SSR 鍜?SSAO
	// =====================================================================
	if (mainSkinnedPipeline != VK_NULL_HANDLE && aSkinnedBatches && !aSkinnedBatches->empty() && aMeshJoints && aMeshWeights && aBoneDescriptorSet != VK_NULL_HANDLE)
	{
		struct alignas(16) SkinnedPC {
			glm::mat4 transform;        // offset 0
			glm::vec4 baseColorFactor;  // offset 64
			glm::vec4 emissiveFactor;   // offset 80 (matches default.frag)
			float metallicFactor;       // offset 96
			float roughnessFactor;      // offset 100
			float alphaCutoff;          // offset 104
			uint32_t boneBaseIndex;     // offset 108
			glm::vec4 clipPlane;        // offset 112
		};
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, mainSkinnedPipeline);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 2, 1, &aBoneDescriptorSet, 0, nullptr);

		for (const auto& batch : *aSkinnedBatches) {
			uint32_t meshIdx = batch.meshIndex; uint32_t matIdx = batch.materialIndex;
			if (aComposition && engine::IsBlendMaterial(matIdx, aMaterials)) continue;
			auto jIt = aMeshJoints->find(meshIdx); auto wIt = aMeshWeights->find(meshIdx);
			if (jIt == aMeshJoints->end() || wIt == aMeshWeights->end()) continue;

			SkinnedPC pc{};
			pc.transform = batch.transform; pc.boneBaseIndex = batch.boneBaseIndex;
			pc.clipPlane = batch.clipPlane;
			if (batch.mainViewOnly && aSceneUniform.checkpointWave.Active())
				pc.boneBaseIndex |= glsl::kCheckpointWaveDrawBit;
			if (matIdx < aMaterials.size()) {
				pc.baseColorFactor = aMaterials[matIdx].baseColorFactor;
				pc.emissiveFactor = aMaterials[matIdx].emissiveFactor;
				pc.metallicFactor = aMaterials[matIdx].metallicFactor;
				pc.roughnessFactor = aMaterials[matIdx].roughnessFactor;
				pc.alphaCutoff = aMaterials[matIdx].alphaCutoff;
			}
			else {
				pc.baseColorFactor = glm::vec4(1.0f); pc.emissiveFactor = glm::vec4(0.0f); pc.metallicFactor = 0.0f; pc.roughnessFactor = 0.8f; pc.alphaCutoff = 0.5f;
			}
			pc.emissiveFactor.a = batch.ditherFade;

			vkCmdPushConstants(aCmdBuff, aSkinnedPipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SkinnedPC), &pc);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSkinnedPipeLayout, 1, 1, &aMaterialDescriptors[matIdx], 0, nullptr);

			VkDeviceSize z = 0;
			bindDirectMesh(meshIdx); vkCmdBindVertexBuffers(aCmdBuff, 3, 1, &jIt->second.buffer, &z); vkCmdBindVertexBuffers(aCmdBuff, 4, 1, &wIt->second.buffer, &z);
			vkCmdDrawIndexed(aCmdBuff, static_cast<uint32_t>(aMeshInfos[meshIdx].indices.size()), 1, 0, 0, 0);
		}
	}

	// Pass both impact times to the filament and its outlined fragments so
	// the last sweep across the wheels and the first ground facet meet.
	constexpr auto checkpointStrike = CheckpointSurfacePass::strike;
	if (aCheckpointSurface) {
		const auto& pass = *aCheckpointSurface;
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, deferred ? aDeferred->CheckpointPipeline() : pass.pipeline);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout, 0, 1, &aSceneDescriptors, 0, nullptr);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout, 2, 1, &pass.descriptor, 0, nullptr);
		const bool placing = pass.crownAndHeight.w > 0.0f;
		if (placing && aSceneUniform.checkpointDust.timing.x < checkpointStrike.y + 0.14f) {
			// The falling filament lights the pose before the async particle buffer is ready.
			const auto material = std::ranges::find_if(aMaterialDescriptors, [](VkDescriptorSet s) { return s != VK_NULL_HANDLE; });
			if (material != aMaterialDescriptors.end()) {
				ObjectPC marker{};
				marker.transform[0] = pass.crownAndHeight;
				marker.transform[1] = glm::vec4(pass.groundOffset, pass.groundNormal.y);
				marker.transform[2] = checkpointStrike;
				marker.boneBaseIndex = glsl::kCheckpointMarkerDrawBit;
				vkCmdPushConstants(aCmdBuff, pass.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
					0, sizeof(marker), &marker);
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout, 1, 1, &*material, 0, nullptr);
				vkCmdDraw(aCmdBuff, 12, 1, 0, 0);
			}
		}
		for (size_t end = 0; end < pass.particles.size();) {
			const size_t first = end++;
			const auto materialIndex = pass.particles[first].materialIndex;
			while (end < pass.particles.size() && pass.particles[end].materialIndex == materialIndex) ++end;
			if (materialIndex >= aMaterials.size() || materialIndex >= aMaterialDescriptors.size()
				|| !aMaterialDescriptors[materialIndex]) continue;

			const auto& material = aMaterials[materialIndex];
			ObjectPC pc{};
			pc.baseColorFactor = material.baseColorFactor;
			pc.emissiveFactor = glm::vec4(glm::vec3(material.emissiveFactor), 1.0f);
			pc.metallicFactor = material.metallicFactor;
			pc.roughnessFactor = material.roughnessFactor;
			pc.alphaCutoff = material.alphaCutoff;
			pc.boneBaseIndex = glsl::kCheckpointParticleDrawBit;
			pc.transform[0] = pass.crownAndHeight;
			pc.transform[2] = checkpointStrike;
			vkCmdPushConstants(aCmdBuff, pass.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout, 1, 1,
				&aMaterialDescriptors[materialIndex], 0, nullptr);
			// checkpoint_surface.vert emits a small detached group and a denser
			// spray at active crests, sharing one projected pose and material.
			// Four extra chips per anchor scatter and return just once on placement.
			const uint32_t trianglesPerAnchor = placing ? 16u : 12u;
			vkCmdDraw(aCmdBuff, 3 * trianglesPerAnchor, static_cast<uint32_t>(end - first), 0, static_cast<uint32_t>(first));
		}
	}

	vkCmdEndRendering(aCmdBuff); // <---- 鐪熸鐨?MRT 闃舵缁撴潫锛?
	if (deferred) {
		aDeferred->Light(aCmdBuff, aSceneUniform, aSceneDescriptors, aOffscreenColor, aBrightColor,
			aNormalImage, aDepthAttach, aShadowMap.image, colorAtts[0].clearValue.color, aFrameGraph,
			aGi && !aGi->trace ? aGi->renderer.RadianceSource() : ImageAndView{});
		for (auto& attachment : colorAtts) attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		depthAttachmentInfo.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		graph.Pass("Forward surfaces (skybox / portals)", "Forward compatibility");
		for (const auto image : {aOffscreenColor.image, aBrightColor.image, aNormalImage.image})
			graph.Use(image, GraphAccess::LoadColor);
		graph.Use(aDepthAttach.image, GraphAccess::LoadDepth);
		vkCmdBeginRendering(aCmdBuff, &mrtInfo);
		vkCmdSetViewport(aCmdBuff, 0, 1, &vp); vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);
		drawForwardSurfaces();
		vkCmdEndRendering(aCmdBuff);
	}

	// ==========================================================
	// 鍑嗗杩涘叆 SSR 闃舵锛氬皢鍒氬垰鐢诲ソ鐨勬硶绾裤€佹繁搴︺€侀鑹茶浆涓哄彧璇婚噰鏍风姸鎬?
	// ==========================================================
    if (!deferred && aComposition) {
        drawTransparency(aSceneUniform, 0, aBatches, aDepthAttach, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        depthRead(aDepthAttach, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    }
	} // Raster scene
	VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImageSubresourceRange depthRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };

	// 1. 娉曠嚎 -> Read
	lut::image_barrier(aCmdBuff, aNormalImage.image,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);

	// 2. 鍦烘櫙棰滆壊 -> Read (鍥犱负 SSR 瑕侀噰鍘熸湰鐨勭敾闈㈤鑹插綋鍊掑奖)
	lut::image_barrier(aCmdBuff, aOffscreenColor.image,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);

	// 3. 娣卞害鍥?-> Read (鍥犱负 SSR 瑕侀潬娣卞害閲嶅缓 3D 鍧愭爣)
	// Fixed-function depth resolve writes at COLOR_ATTACHMENT_OUTPUT as well.
	lut::image_barrier(aCmdBuff, aDepthAttach.image,
		VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthRange);
    if (aSceneUniform.renderMode == engine::view_mode::Normals) {
        renderBufferView();
        finishFrame();
        return;
    }


	const bool hybrid = aReflections && aReflections->Hybrid();
	const bool runScreenPass = !aReflections || hybrid;
	const bool graphSsrDraw = aSceneUniform.renderMode == engine::view_mode::SSR ||
		(aSceneUniform.renderMode == engine::view_mode::Default && aSsrEnabled && runScreenPass);
	const bool traceCascades = aGi && !aGi->trace && aGi->settings.method == engine::ScreenSpaceGiMethod::RadianceCascades;
	if ((graphSsrDraw || traceCascades) && aSsrDepthHierarchy) aSsrDepthHierarchy->Record(aCmdBuff, graph);
	// Trace from the fully lit, non-reflective image. The depth pyramid
	// remains available to Radiance Cascades before the screen trace.
	const bool lightingSource = deferred && aComposition && (aGi || aDdgi || aSceneUniform.sampledDiffuseMask) &&
        !reflectionDebug && !giDebugOnly;
	const bool afterGi = lightingSource && graphSsrDraw;
	// Reuse an existing TAA, DLSS or screen-GI velocity pass. Reflections
	// alone never schedule another geometry draw just to produce velocity.
	const bool reflectionMotion = aReflections && aReflections->UsesMotion() &&
		deferred && aComposition && motion && aAntiAliasing && aAntiAliasing->geometry;
	const bool earlyMotion = reflectionMotion && !afterGi;
	if (earlyMotion) {
		depthRead(aDepthAttach, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
		motion->RecordMotion(aCmdBuff, aAntiAliasing->slot, *aAntiAliasing->geometry,
			aDepthAttach.image, aFrameGraph, "", &motionRecording);
		depthRead(aDepthAttach, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}
	const auto recordReflections = [&](VkImage source) {
		if (runScreenPass) {
			const auto screen = hybrid ? aReflections->ScreenTarget(graph) : aSsrOutput;
			lut::image_barrier(aCmdBuff, screen.image,
				VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
				VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);
			VkRenderingAttachmentInfo ssrAtt{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
			ssrAtt.imageView = screen.view;
			ssrAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			ssrAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			ssrAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			VkRenderingInfo ssrRenderInfo{ VK_STRUCTURE_TYPE_RENDERING_INFO };
			ssrRenderInfo.renderArea.extent = aImageExtent;
			ssrRenderInfo.layerCount = 1;
			ssrRenderInfo.colorAttachmentCount = 1;
			ssrRenderInfo.pColorAttachments = &ssrAtt;
			graph.Pass(graphSsrDraw ? "SSR" : "SSR clear (disabled)", "Post process");
			graph.Viewport(aImageExtent);
			graph.Use(screen.image, GraphAccess::Color);
			if (graphSsrDraw) {
				graph.Use(source, GraphAccess::Sample);
				graph.Use(aNormalImage.image, GraphAccess::Sample);
				graph.Use(aDepthAttach.image, GraphAccess::Sample);
				if (aSsrDepthHierarchy) aSsrDepthHierarchy->MarkSampled(graph);
			}
			vkCmdBeginRendering(aCmdBuff, &ssrRenderInfo);
			if (graphSsrDraw) {
				VkPipelineLayout reflectionLayout = aSsrLayout;
				if (deferred) {
					reflectionLayout = aDeferred->BindReflections(aCmdBuff, aSceneDescriptors, aSsrDS, graph);
				} else {
					vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSsrPipe);
					vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, reflectionLayout, 0, 1, &aSsrDS, 0, nullptr);
				}
				// Hybrid stores raw screen radiance and geometric confidence. Its
				// resolve applies the material response once after selecting the source.
				const auto ssrParams = hybrid ? aReflections->ScreenParameters()
					: std::array<float, 6>{0.05f, 128.f, 0.3f, 100.f, 0.45f, 1.f};
				vkCmdPushConstants(aCmdBuff, reflectionLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
					deferred ? sizeof(ssrParams) : 4 * sizeof(float), ssrParams.data());
				vkCmdSetViewport(aCmdBuff, 0, 1, &vp);
				vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);
				vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
			}
			vkCmdEndRendering(aCmdBuff);
			lut::image_barrier(aCmdBuff, screen.image,
				VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);
		}
		if (aReflections) {
			const ImageAndView velocity = reflectionMotion
				? ImageAndView{motion->Motion().image, motion->Motion().view} : ImageAndView{};
			aReflections->Record(aCmdBuff, aSceneDescriptors, aSceneUniform.projCam,
				glm::vec3(aSceneUniform.cameraPos), velocity, aSsrOutput, graph);
		}
	};
	if (!afterGi) recordReflections(aOffscreenColor.image);
    if (reflectionDebug || aSceneUniform.renderMode == engine::view_mode::SSR) {
        renderBufferView();
        finishFrame();
        return;
    }

	// A near-plane handoff can leave the eye just behind the exit.
	// Keep its glass out of both main-view color and AO until the eye clears it.
	const auto backfaces = aPortalShards ? FindPortalBackfaces(*aPortalShards, aSceneUniform, aPortalEffectTime, aPortalShards->skipMainExit)
		: std::vector<PortalBackfacePC>{};
	const bool drawSsao = aSsao.enabled || aSsao.restrictedOutput.image || aSceneUniform.renderMode == engine::view_mode::SSAO;
	const bool backfaceAo = drawSsao && !backfaces.empty();
	if (backfaceAo) {
		// Use separate occluder depth so the refractive surface still reads the scene behind it.
		const auto& occluders = aPortalShards->ssaoDepth;
		graph.Image(occluders.image, "SSAO occluder depth", aImageExtent, cfg::kDepthFormat);
		graph.Pass("Copy SSAO occluder depth", "Transfer");
		graph.Use(aDepthAttach.image, GraphAccess::CopySource);
		graph.Use(occluders.image, GraphAccess::CopyDestination);
		lut::image_barrier(aCmdBuff, aDepthAttach.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depthRange);
		lut::image_barrier(aCmdBuff, occluders.image,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, depthRange);
		VkImageCopy copy{};
		copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
		copy.extent = {aImageExtent.width, aImageExtent.height, 1};
		vkCmdCopyImage(aCmdBuff, aDepthAttach.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			occluders.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
		lut::image_barrier(aCmdBuff, aDepthAttach.image,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthRange);
		constexpr auto depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
		lut::image_barrier(aCmdBuff, occluders.image,
			VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, depthRange);

		graph.Pass("Portal backface AO depth", "SSAO");
		graph.Use(occluders.image, GraphAccess::LoadDepth);
		VkRenderingAttachmentInfo aoDepth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		aoDepth.imageView = occluders.view;
		aoDepth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		aoDepth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		aoDepth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
		info.renderArea.extent = aImageExtent;
		info.layerCount = 1;
		info.pDepthAttachment = &aoDepth;
		vkCmdBeginRendering(aCmdBuff, &info);
		vkCmdSetViewport(aCmdBuff, 0, 1, &vp);
		vkCmdSetScissor(aCmdBuff, 0, 1, &scissor);
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aPortalShards->backfaceDepthPipeline);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
		drawPortalFacets(backfaces);
		vkCmdEndRendering(aCmdBuff);
		lut::image_barrier(aCmdBuff, occluders.image,
			depthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthRange);
	}

	// The resolve uses receiver depth, while the trace can use Portal-only occluder depth.
	const bool halfSsao = drawSsao && aSsao.halfOutput.image;
	const auto& aoOutput = aSsao.RestrictedInput();
	const auto& traceTarget = halfSsao ? aSsao.halfOutput : aoOutput;
	const auto traceExtent = halfSsao ? aSsao.halfExtent : aImageExtent;
	if (halfSsao) {
		graph.Image(traceTarget.image, "SSAO half-resolution occlusion", traceExtent, VK_FORMAT_R8_UNORM);
	}
	const auto beginAoTarget = [&](const ImageAndView& target, VkExtent2D extent) {
		lut::image_barrier(aCmdBuff, target.image,
			VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
			VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);

		VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		color.imageView = target.view;
		color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		color.clearValue.color = {1.0f, 1.0f, 1.0f, 1.0f};

		VkRenderingInfo render{VK_STRUCTURE_TYPE_RENDERING_INFO};
		render.renderArea.extent = extent;
		render.layerCount = 1;
		render.colorAttachmentCount = 1;
		render.pColorAttachments = &color;
		vkCmdBeginRendering(aCmdBuff, &render);

		const VkViewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
		const VkRect2D clip{{0, 0}, extent};
		vkCmdSetViewport(aCmdBuff, 0, 1, &viewport);
		vkCmdSetScissor(aCmdBuff, 0, 1, &clip);
	};
	const auto endAoTarget = [&](VkImage image) {
		vkCmdEndRendering(aCmdBuff);
		lut::image_barrier(aCmdBuff, image,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
			VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);
	};
	if (aSsao.restrictedOutput.image) {
		// Keep the standard lighting neutral when AO is only needed by the restricted band.
		graph.Image(aoOutput.image, "Restricted view SSAO", aImageExtent, VK_FORMAT_R8_UNORM);
		graph.Pass("SSAO clear (disabled for scene lighting)", "Post process");
		graph.Viewport(aImageExtent);
		graph.Use(aSsao.output.image, GraphAccess::Color);
		beginAoTarget(aSsao.output, aImageExtent);
		endAoTarget(aSsao.output.image);
	}

	const char* traceName = halfSsao
		? (aSsao.gtao ? "GTAO (half resolution)" : "SSAO (half resolution)")
		: (aSsao.gtao ? "GTAO" : "SSAO");
	graph.Pass(drawSsao ? traceName : "SSAO clear (disabled)", "Post process");
	graph.Viewport(traceExtent);
	graph.Use(traceTarget.image, GraphAccess::Color);
	if (drawSsao) {
		graph.Use(aNormalImage.image, GraphAccess::Sample);
		graph.Use(aDepthAttach.image, GraphAccess::Sample);
		if (backfaceAo) graph.Use(aPortalShards->ssaoDepth.image, GraphAccess::Sample);
	}
	beginAoTarget(traceTarget, traceExtent);
	if (drawSsao) {
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSsao.tracePipeline);
		const VkDescriptorSet descriptor = backfaceAo ? aPortalShards->backfaceSsaoDescriptor : aSsao.traceDescriptor;
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSsao.layout, 0, 1, &descriptor, 0, nullptr);
		auto params = aSsao.parameters;
		params.halfResolution = halfSsao ? 1.0f : 0.0f;
		params.useOccluderDepth = backfaceAo ? 1.0f : 0.0f;
		vkCmdPushConstants(aCmdBuff, aSsao.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
		vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
	}
	endAoTarget(traceTarget.image);

	if (halfSsao) {
		graph.Pass(aSsao.gtao ? "GTAO depth-aware upsample" : "SSAO depth-aware upsample", "Post process");
		graph.Viewport(aImageExtent);
		graph.Use(traceTarget.image, GraphAccess::Sample);
		graph.Use(aDepthAttach.image, GraphAccess::Sample);
		graph.Use(aNormalImage.image, GraphAccess::Sample);
		graph.Use(aoOutput.image, GraphAccess::Color);
		beginAoTarget(aoOutput, aImageExtent);
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSsao.upsamplePipeline);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSsao.layout,
			0, 1, &aSsao.upsampleDescriptor, 0, nullptr);
		const uint32_t filterGtao = aSsao.gtao ? 1u : 0u;
		vkCmdPushConstants(aCmdBuff, aSsao.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(filterGtao), &filterGtao);
		vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
		endAoTarget(aoOutput.image);
	}
    if (aSceneUniform.renderMode == engine::view_mode::SSAO) {
        renderBufferView();
        finishFrame();
        return;
    }



    const bool temporalActive = aAntiAliasing && aAntiAliasing->temporal && aAntiAliasing->geometry;
    if (deferred && aComposition) {
        VkImageLayout depthLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if ((aGi || aDlssTemporal || reflectionMotion) && !earlyMotion) {
            depthRead(aDepthAttach, depthLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            depthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            motion->RecordMotion(aCmdBuff, aAntiAliasing->slot, *aAntiAliasing->geometry,
                aDepthAttach.image, aFrameGraph, "", &motionRecording);
        }
        if ((aDdgi || aGi || aEmitters || aDlssTemporal) && depthLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL) {
            depthRead(aDepthAttach, depthLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            depthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        }
        aComposition->ComposeLighting(aCmdBuff, aEditorBackdrop, aFrameGraph, aGi, aDdgi,
            !reflectionDebug ? aEmitters : nullptr, aSceneUniform.projCam);
        if (lightingSource && aSsrEnabled) {
            aComposition->PublishLighting(aCmdBuff);
            if (afterGi) {
                depthRead(aDepthAttach, depthLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                recordReflections(aComposition->HdrScratch().image);
                depthRead(aDepthAttach, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthLayout);
            }
            aComposition->AddReflections(aCmdBuff, aEditorBackdrop, aFrameGraph);
        }
        aComposition->FinishHdrEffects(aCmdBuff, aFrameGraph);
        if (aVolumetric && !aRestrictedView && !directPreview)
            aVolumetric->renderer.Record(aCmdBuff, aSceneDescriptors, aSceneUniform, aVolumetric->settings,
                aComposition->HdrScratch(), aShadowMap.image, depthLayout, aEditorBackdrop, aFrameGraph, aVolumetric->lights);
        drawTransparency(aSceneUniform, 0, aBatches, aDepthAttach, depthLayout);
        if (temporalActive)
            aAntiAliasing->temporal->Resolve(aCmdBuff, aAntiAliasing->slot, aOffscreenColor.image,
                *aAntiAliasing->geometry, aDepthAttach.image, aFrameGraph, aComposition->Reactive(0).image, true, "",
                aGi != nullptr || reflectionMotion, &motionRecording);
        lut::image_barrier(aCmdBuff, aOffscreenColor.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);
        depthRead(aDepthAttach, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (aDlss)
            aDlss->Record(aCmdBuff, aOffscreenColor, aDepthAttach, *aDlssTemporal, aFrameGraph);
    } else if (aPathTracer && aVolumetric && aComposition) {
        // Composite once on the displayed mean. Neither the linear history
        // nor the EXR snapshot includes the display-space fog treatment.
        aVolumetric->renderer.Record(aCmdBuff, aSceneDescriptors, aSceneUniform, aVolumetric->settings,
            aComposition->HdrScratch(), aShadowMap.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            aEditorBackdrop, aFrameGraph, aVolumetric->lights, true);
        lut::image_barrier(aCmdBuff, aOffscreenColor.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);
    }
    if (aRevealCapture) {
        const VkImage snapshot = aRevealCapture->target.image;
        graph.Image(snapshot, "Recorded frustum depth", aImageExtent, VK_FORMAT_D32_SFLOAT);
        graph.Pass("Capture free camera frustum depth", "Transfer");
        graph.Use(aDepthAttach.image, GraphAccess::CopySource);
        graph.Use(snapshot, GraphAccess::CopyDestination);

        constexpr auto copyStage = VK_PIPELINE_STAGE_2_COPY_BIT;
        constexpr auto fragmentStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        constexpr auto sceneLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr auto snapshotLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        lut::image_barrier(aCmdBuff, aDepthAttach.image,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, sceneLayout,
            copyStage, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depthRange);
        lut::image_barrier(aCmdBuff, snapshot,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED,
            copyStage, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, depthRange);

        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        copy.extent = {aImageExtent.width, aImageExtent.height, 1};
        vkCmdCopyImage(aCmdBuff, aDepthAttach.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            snapshot, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        lut::image_barrier(aCmdBuff, aDepthAttach.image,
            copyStage, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            sceneLayout, depthRange);
        lut::image_barrier(aCmdBuff, snapshot,
            copyStage, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            fragmentStage, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, snapshotLayout, depthRange);
    }
	// The camera grade also samples the Portal mask when Bloom is disabled.
	lut::image_barrier(aCmdBuff, aBrightColor.image,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
		VK_ACCESS_2_SHADER_READ_BIT,
		VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VkImageSubresourceRange{ VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1 }
	);
	const bool screenEffectsApplied = aPathTracer || (deferred && aComposition);
	if (aEyeMeter)
		aEyeMeter->Record(aCmdBuff, aGpuTimerSlot, aEditorBackdrop, !screenEffectsApplied, aFrameGraph);
	if (aBloomStrength > 0.0f) {
		engine::BloomTemporalFrame temporalBloom{};
		const engine::BloomTemporalFrame* bloomFrame = nullptr;
		if (aDlss && !aDlss->Failed()) {
			const auto& projection = aSceneUniform.projection;
			const float nearPlane = projection[3][2] / projection[2][2];
			const float farPlane = projection[3][2] / (projection[2][2] + 1.0f);
			if (nearPlane > 0.0f && farPlane > nearPlane && std::isfinite(farPlane)) {
				temporalBloom = {aDlssTemporal->Jitter(), nearPlane, farPlane, aDlssTemporal->HistoryValid()};
				bloomFrame = &temporalBloom;
			}
		}
		aBloom.Record(aCmdBuff, aBloomSettings, aEditorBackdrop, !screenEffectsApplied, aFrameGraph, bloomFrame);
	}

	// The shared composite can still be sampled by an earlier frame's scanner.
	lut::image_barrier(aCmdBuff, aCompositeOutput.image,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);

	// ==========================================================
	// 1. Composite Pass (缁堟瀬鍚堟垚闃舵: 鍦烘櫙搴曡壊 + Bloom + 鎵€鏈夊崐閫忔槑鐗╀綋)
	// ==========================================================

	// 銆愭牳蹇冧慨澶嶃€戯細灏嗘繁搴﹀浘杞负鈥滃彧璇绘繁搴︽祴璇曗€濈姸鎬侊紒
	if (!aDlss) lut::image_barrier(aCmdBuff, aDepthAttach.image,
		VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
		VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
		VkImageSubresourceRange{ VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 }
	);

	VkRenderingAttachmentInfo compDepthAtt{};
	compDepthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	compDepthAtt.imageView = overlayDepth.view;
	compDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
	compDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;   // 淇濈暀涓嶉€忔槑鐗╀綋鐨勬繁搴︼紒
	compDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_NONE; // 鍗婇€忔槑涓嶅啓娣卞害

	VkRenderingAttachmentInfo compAtt{};
	compAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	compAtt.imageView = aCompositeOutput.view; // 闃舵 1 鐢诲埌涓浆缂撳啿
	compAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	compAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	compAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

	VkRenderingInfo compInfo{};
	compInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	compInfo.renderArea.offset = { 0,0 };
	compInfo.renderArea.extent = outputExtent;
	compInfo.layerCount = 1;
	compInfo.colorAttachmentCount = 1;
	compInfo.pColorAttachments = &compAtt;
	compInfo.pDepthAttachment = &compDepthAtt; // 鎸傝浇娣卞害鐢绘澘锛?

    const VkViewport outputViewport{0, 0, float(outputExtent.width), float(outputExtent.height), 0, 1};
    const VkRect2D outputScissor{{}, outputExtent};
	graph.Pass("Composite / tone mapping", "Post process");
	graph.Viewport(outputExtent);
	for (const auto image : {resolvedScene.image, aSsrOutput.image, aSsao.output.image})
		graph.Use(image, GraphAccess::Sample);
	if (aBloomStrength > 0.0f) graph.Use(aBloom.Output().image, GraphAccess::Sample);
	graph.Use(overlayDepth.image, GraphAccess::Sample);
	graph.Use(aCompositeOutput.image, GraphAccess::Color);
	vkCmdBeginRendering(aCmdBuff, &compInfo);

	// --- 1. 鐢诲叏灞忚儗鏅悎鎴?(SSAO + SSR + 鍦烘櫙搴曡壊) ---
	vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aCompositePipe);
	vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aCompositeLayout, 0, 1, &aCompositeDS, 0, nullptr);
	const auto compositeParams = engine::MakeCompositeParameters(aExposure, aBloomStrength,
		aEditorBackdrop, aUi ? aUi->srgb : imguiRenderer.UsesSrgbOutput(), aToneMapping, screenEffectsApplied);
	vkCmdPushConstants(aCmdBuff, aCompositeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(compositeParams), &compositeParams);
	vkCmdSetViewport(aCmdBuff, 0, 1, &outputViewport);
	vkCmdSetScissor(aCmdBuff, 0, 1, &outputScissor);
	vkCmdDraw(aCmdBuff, 3, 1, 0, 0);

	const bool resolveTemporal = aAntiAliasing && aAntiAliasing->temporal && aAntiAliasing->geometry;
	glm::mat4 overlayViewProjection = aSceneUniform.projCam;
	const bool drawGroundWave = !aPortalWave.crossing.groundDraws.empty() || !aPortalWave.checkpoint.groundDraws.empty();
	const bool drawShards = aPortalShards && !aPortalShards->shards.empty();
	const bool copyScene = drawShards || !backfaces.empty() || drawGroundWave;
	const auto* overlayTemporal = aDlss ? aDlssTemporal : resolveTemporal ? aAntiAliasing->temporal : nullptr;
	if (overlayTemporal || copyScene) vkCmdEndRendering(aCmdBuff);
	if (resolveTemporal && !deferred)
		aAntiAliasing->temporal->Resolve(aCmdBuff, aAntiAliasing->slot, aCompositeOutput.image,
			*aAntiAliasing->geometry, aDepthAttach.image, aFrameGraph, aComposition ? aComposition->Reactive(0).image : VK_NULL_HANDLE);
	if (overlayTemporal) {
		glsl::SceneUniform overlayUniform = aSceneUniform;
		glm::mat4 unjitter(1.0f);
		unjitter[3][0] = -2.0f * overlayTemporal->Jitter().x / float(aImageExtent.width);
		unjitter[3][1] = -2.0f * overlayTemporal->Jitter().y / float(aImageExtent.height);
		overlayUniform.projection = unjitter * overlayUniform.projection;
		overlayUniform.projCam = overlayUniform.projection * overlayUniform.camera;
		overlayViewProjection = overlayUniform.projCam;
		uploadSceneUniform(overlayUniform);
	}
	if (copyScene)
		copyWaveBackground(aCompositeOutput.image,
			aPortalShards ? aPortalShards->sceneCopy : aPortalWave.sceneCopy, "Copy refraction background", outputExtent);
	if (overlayTemporal || copyScene) {
		compAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		vkCmdBeginRendering(aCmdBuff, &compInfo);
	}
	const glm::mat4& depthProjection = aDlss ? overlayViewProjection : aSceneUniform.projCam;
	const auto drawMainGround = [&](const PortalGroundPass& ground, std::string_view name) {
		if (!ground.groundDraws.empty())
			drawDisplacedGround(ground, ground.descriptor, aCompositeOutput.image, overlayDepth.image,
				overlayViewProjection, compositeParams.srgbOutput, compositeParams.exposure, name, aPortalWave.sceneCopy);
	};
	drawMainGround(aPortalWave.checkpoint, "Checkpoint");
	drawMainGround(aPortalWave.crossing, "Portal");
	if (!backfaces.empty())
		drawPortalBackfaces(backfaces, aPortalShards->sceneCopy, aPortalShards->sceneCopyDescriptor,
			aCompositeOutput.image, overlayDepth.image, "Portal backface refraction", outputExtent);
	if (drawShards)
		drawRefractiveShards(aPortalShards->shards, aSceneUniform, aPortalShards->sceneCopy, aPortalShards->sceneCopyDescriptor,
			aCompositeOutput.image, overlayDepth.image, "Portal shard refraction");
	graph.Pass("Particles / debug overlays", "Overlay");
	graph.Use(aCompositeOutput.image, GraphAccess::LoadColor);
	graph.Use(overlayDepth.image, GraphAccess::DepthRead);
	if (particlesEnabled) {
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, particlePipe);
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 0, 1, &aSceneDescriptors, 0, nullptr);
		struct ParticlePC { int useTexture; int debugMode; int _pad[2]; glm::mat4 transform; };
		for (const auto& ps : allParticles) {
			if (!ps->config.isVisible) continue;
			ParticlePC pc{};
			if (ps->config.textureDescriptor != VK_NULL_HANDLE) {
				vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aGraphicsLayout, 1, 1, &ps->config.textureDescriptor, 0, nullptr);
				pc.useTexture = ps->config.useTexture;
			}
			else { pc.useTexture = 0; }
			pc.debugMode = ps->config.particleDebug ? 1 : 0;
			vkCmdPushConstants(aCmdBuff, aGraphicsLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ParticlePC), &pc);
			ps->draw(aCmdBuff);
			ps->drawDebug(aCmdBuff, aGraphicsLayout);
		}
	}

	// --- 5. 鐢昏皟璇曠嚎 ---
	aDebugRenderer.Render(aCmdBuff, aDebugLinePipe, aGraphicsLayout, aSceneDescriptors);

	// 鏈€缁堝悎鎴愭覆鏌撻€氶亾缁撴潫锛?
	vkCmdEndRendering(aCmdBuff);

	// ==========================================================
	// 2. 銆愯В寮€娉ㄩ噴骞朵慨澶嶃€戯細Speed Post-Process Pass
	// ==========================================================
	// 灏?aCompositeOutput (涓婁竴灞傜殑鎴愬搧) 杞崲涓哄彧璇伙紝鍑嗗浣滀负绾圭悊琚噰鏍?
	const auto compositeReaders = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
		(captureLitScan ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE);
	lut::image_barrier(aCmdBuff, aCompositeOutput.image,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
		VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		compositeReaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);

	if (captureLitScan) {
		// Capture the shaded output before camera distortion and the scanner overlay.
		constexpr auto depthReadOnly = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		lut::image_barrier(aCmdBuff, overlayDepth.image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
			VK_ACCESS_2_MEMORY_WRITE_BIT, depthReadOnly, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, depthReadOnly, depthRange);
		aSceneScan->capture.RecordLit(aCmdBuff, glm::inverse(depthProjection), glm::vec3(aSceneUniform.cameraPos),
			aFrameGraph, aSceneScan->frameSlot, aCompositeOutput, overlayDepth,
			compositeParams.srgbOutput == 0u, aSceneScan->settings);
	}

	// 涓?aFinalSceneColor (缁堟瀬杞戒綋) 鍑嗗鍐欏叆鐘舵€?
	lut::image_barrier(aCmdBuff, aFinalSceneColor.image,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);

	VkRenderingAttachmentInfo speedAtt{};
	speedAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	speedAtt.imageView = aFinalSceneColor.view;
	speedAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	speedAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	speedAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

	VkRenderingInfo speedInfo{};
	speedInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	speedInfo.renderArea.offset = { 0,0 };
	speedInfo.renderArea.extent = outputExtent;
	speedInfo.layerCount = 1;
	speedInfo.colorAttachmentCount = 1;
	speedInfo.pColorAttachments = &speedAtt;

	if (aRestrictedView) {
		// Use the same projection as the depth sampled by the restricted composite.
		if (!aDlss && overlayTemporal) uploadSceneUniform(aSceneUniform);
		aRestrictedView->depth->Record(aCmdBuff, aFrameGraph, [&](VkPipeline rigid, VkPipeline skinned) {
			drawGeometryBatches(aRestrictedView->rigid, false, rigid, true);
			drawGeometryBatches(aRestrictedView->skinned, true, skinned, true);
		}, !deferred && aAntiAliasing ? aAntiAliasing->msaa : nullptr);
	}

	const bool headlightVolume = aRestrictedView && aVolumetric;
	if (headlightVolume) {
		// Integrate at native depth resolution, then add the light to the restricted image.
		aVolumetric->renderer.RecordRestricted(aCmdBuff, aSceneDescriptors, aSceneUniform, aVolumetric->settings,
			aShadowMap.image, aDlss ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
			aVolumetric->lights, aRestrictedView->playerPosition, aFrameGraph);
	}

	const bool hasSnapshotMask = aRestrictedView && !aRestrictedView->snapshots.empty();
	if (hasSnapshotMask) {
		const auto& mask = aRestrictedView->revealMask;
		graph.Image(mask.image, "Recorded frustum coverage", outputExtent, VK_FORMAT_R8_UNORM);
		graph.Pass("Reveal recorded frustums", "Post process");
		graph.Viewport(outputExtent);
		graph.Use(overlayDepth.image, GraphAccess::Sample);
		graph.Use(mask.image, GraphAccess::Color);
		for (const auto& snapshot : aRestrictedView->snapshots) {
			graph.Image(snapshot.depth.image, "Recorded frustum depth", snapshot.extent, VK_FORMAT_D32_SFLOAT, 1, true);
			graph.Use(snapshot.depth.image, GraphAccess::Sample);
		}

		// Discard old coverage after earlier frames have finished sampling it.
		lut::image_barrier(aCmdBuff, mask.image,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);
		VkRenderingAttachmentInfo maskAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		maskAttachment.imageView = mask.view;
		maskAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		maskAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		maskAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		VkRenderingInfo maskInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
		maskInfo.renderArea = outputScissor;
		maskInfo.layerCount = 1;
		maskInfo.colorAttachmentCount = 1;
		maskInfo.pColorAttachments = &maskAttachment;
		vkCmdBeginRendering(aCmdBuff, &maskInfo);
		vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aRestrictedView->revealMaskPipeline);
		vkCmdSetViewport(aCmdBuff, 0, 1, &outputViewport);
		vkCmdSetScissor(aCmdBuff, 0, 1, &outputScissor);
		const auto layout = aRestrictedView->layout;
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &aPortalWave.crossing.descriptor, 0, nullptr);
		const glm::vec2 nativeJitter = !aDlss && overlayTemporal
			? overlayTemporal->Jitter() / glm::vec2(aImageExtent.width, aImageExtent.height) : glm::vec2(0.0f);
		const glsl::RestrictedVisionParameters params{glm::inverse(overlayViewProjection),
			glm::vec4(glm::vec3(aSceneUniform.cameraPos), 0.0f),
			{0.0f, 0.0f, nativeJitter.x, nativeJitter.y},
			{-aSceneUniform.projection[2][2], aSceneUniform.projection[3][2], 0.0f, 0.0f}, {}};
		vkCmdPushConstants(aCmdBuff, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
		for (const auto& snapshot : aRestrictedView->snapshots) {
			vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 3, 1, &snapshot.descriptor, 0, nullptr);
			vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
		}
		vkCmdEndRendering(aCmdBuff);
		lut::image_barrier(aCmdBuff, mask.image,
			VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, range);
	}

	graph.Pass(aRestrictedView ? "Restricted player view" : aFocusVolume ? "Focus volume" : "Camera effects / viewport output", "Post process");
	graph.Viewport(outputExtent);
	graph.Use(aCompositeOutput.image, GraphAccess::Sample);
	graph.Use(aFinalSceneColor.image, GraphAccess::Color);
	auto cameraEffects = aCameraEffects;
	cameraEffects.srgbOutput = compositeParams.srgbOutput;
	if (aRestrictedView) {
		graph.Use(overlayDepth.image, GraphAccess::Sample);
		graph.Use(aRestrictedView->depth->Depth().image, GraphAccess::Sample);
		graph.Use(aoOutput.image, GraphAccess::Sample);
		if (hasSnapshotMask) graph.Use(aRestrictedView->revealMask.image, GraphAccess::Sample);
		if (headlightVolume) graph.Use(aVolumetric->renderer.Scattering().image, GraphAccess::Sample);
	} else if (aFocusVolume) {
		graph.Use(overlayDepth.image, GraphAccess::Sample);
	} else {
		if (cameraEffects.portalHistoryWeight > 0.0f) graph.Use(aPortalWave.handoffMask, GraphAccess::Sample);
		if (cameraEffects.portalStrength > 0.0f && cameraEffects.highSpeedPortalGrade == 0.0f &&
			cameraEffects.portalHistoryWeight < 1.0f &&
			(portalReady || portal2Ready)) {
			cameraEffects.portalSurfaceGrade = 1.0f;
			graph.Use(aBrightColor.image, GraphAccess::Sample);
		}
		const auto& wave = aPortalWave.crossing.wave;
		if (wave.strength > 0.0f) {
			graph.Use(aPortalWave.maskImage, GraphAccess::Sample);
			graph.Use(overlayDepth.image, GraphAccess::Sample);
			cameraEffects.waveWorldFromClip = glm::inverse(depthProjection);
			cameraEffects.waveOriginRadius = {wave.origin, wave.radius};
			cameraEffects.waveShape = {wave.width, wave.strength, wave.textureScale, 0.0f};
		}
	}
	vkCmdBeginRendering(aCmdBuff, &speedInfo);
	vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aRestrictedView ? aRestrictedView->pipeline : aSpeedPipe);
	vkCmdSetViewport(aCmdBuff, 0, 1, &outputViewport);
	vkCmdSetScissor(aCmdBuff, 0, 1, &outputScissor);
	if (aRestrictedView) {
		const VkDescriptorSet sets[]{aSpeedDesc, aPortalWave.crossing.descriptor, aRestrictedView->inputs};
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aRestrictedView->layout, 0, std::size(sets), sets, 0, nullptr);
		const glm::vec2 sourceJitter = overlayTemporal
			? overlayTemporal->Jitter() / glm::vec2(aImageExtent.width, aImageExtent.height) : glm::vec2(0.0f);
		glsl::RestrictedVisionParameters params{glm::inverse(depthProjection),
			glm::vec4(aRestrictedView->playerPosition, compositeParams.srgbOutput),
			glm::vec4(compositeParams.exposure, headlightVolume ? 1.0f : 0.0f, sourceJitter.x, sourceJitter.y),
			compositeParams.acesCurve, compositeParams.acesOptions};
		// The restricted pass uses only xy for ACES. Share the simulation clock
		// with other world effects and identify which depth projection is in use.
		params.acesOptions.z = aPortalEffectTime;
		params.acesOptions.w = float((hasSnapshotMask ? 1 : 0) | (aDlss ? 2 : 0));
		vkCmdPushConstants(aCmdBuff, aRestrictedView->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
	} else {
		const VkDescriptorSet sets[]{aSpeedDesc, aPortalWave.cameraDescriptor};
		vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aSpeedLayout, 0, 2, sets, 0, nullptr);
		if (aFocusVolume) {
			auto params = *aFocusVolume;
			params.worldFromClip = glm::inverse(depthProjection);
			params.coneVectorAndSrgb.w = compositeParams.srgbOutput;
			vkCmdPushConstants(aCmdBuff, aSpeedLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
		} else {
			vkCmdPushConstants(aCmdBuff, aSpeedLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(cameraEffects), &cameraEffects);
		}
	}
	vkCmdDraw(aCmdBuff, 3, 1, 0, 0);
	vkCmdEndRendering(aCmdBuff);

    const bool smoothGaussian = aSceneScan && aSceneScan->smoothing && aSceneScan->capture.HasGaussian();
    if (smoothGaussian) {
        const auto cloudDepth = aRestrictedView ? aRestrictedView->depth->Depth() : overlayDepth;
        const glm::vec2 depthMapping(-aSceneUniform.projection[2][2], aSceneUniform.projection[3][2]);
        aSceneScan->smoothing->Record(aCmdBuff, aFrameGraph, aSceneScan->frameSlot,
            aSceneScan->draw, aSceneScan->capture.Points(), aSceneScan->capture.Count(), depthProjection,
            aRestrictedView != nullptr, aSceneScan->settings.restrictedMinRadiusPixels,
            cloudDepth, aFinalSceneColor, depthMapping, compositeParams.srgbOutput != 0u,
            aCompositeOutput, overlayDepth, aSceneScan->capture.GaussianRevision());
    }

    if (aSceneScan && (!smoothGaussian || aSceneScan->capture.HasRound() || aSceneScan->emitting)) {
        const auto cloudDepth = aRestrictedView ? aRestrictedView->depth->Depth() : overlayDepth;
        auto cloudDepthAtt = compDepthAtt;
        cloudDepthAtt.imageView = cloudDepth.view;
        graph.Pass("Laser scanner / point cloud", "Scene scanner");
        graph.Viewport(outputExtent);
        graph.Use(aFinalSceneColor.image, GraphAccess::LoadColor);
        graph.Use(cloudDepth.image, GraphAccess::DepthRead);
        lut::image_barrier(aCmdBuff, aFinalSceneColor.image,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);
        speedAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        speedInfo.pDepthAttachment = &cloudDepthAtt;
        engine::ScanPointCloudBeam beam;
        if (aSceneScan->emitting) {
            const glm::mat4 cameraWorld = glm::inverse(aSceneUniform.camera);
            const auto& projection = aSceneScan->projection;
            const float nearPlane = projection[3][2] / projection[2][2];
            const float muzzleDistance = std::max(0.42f, 1.15f * nearPlane);
            const glm::vec3 muzzle = glm::vec3(0.48f, -0.36f, -1.0f) * muzzleDistance;
            beam = {glm::vec3(cameraWorld * glm::vec4(muzzle, 1.0f)),
                aSceneScan->capture.LatestFirst(), aSceneScan->capture.LatestBeamCount()};
        }
        vkCmdBeginRendering(aCmdBuff, &speedInfo);
        // Match the depth attachment projection, including DLSS output reconstruction.
        const auto pointStyle = aRestrictedView ? engine::ScanPointCloudStyle::CapturedRestricted
            : engine::ScanPointCloudStyle::Captured;
        auto subset = engine::ScanPointCloudSubset::All;
        if (smoothGaussian) subset = aSceneScan->capture.HasRound()
            ? engine::ScanPointCloudSubset::RoundOnly : engine::ScanPointCloudSubset::BeamOnly;
        aSceneScan->draw.Draw(aCmdBuff, aSceneScan->capture.Points(), aSceneScan->capture.Count(),
            depthProjection, outputExtent, compositeParams.srgbOutput != 0u, beam, !aRestrictedView && !smoothGaussian,
            engine::ScanPointCloudDepth::Scene, pointStyle, aSceneScan->settings.restrictedMinRadiusPixels, subset);
        vkCmdEndRendering(aCmdBuff);
    }

    // The post-tonemap drone is an overlay, not part of the GI signal.
    // Keep updating its terrain above for the return to normal gameplay.
    if (aDrone && !giDebugOnly) {
        const auto depth = aRestrictedView ? aRestrictedView->depth->Depth() : overlayDepth;
        auto droneDepth = compDepthAtt;
        droneDepth.imageView = depth.view;
        graph.Pass("Scanner drone and terrain links", "Scene scanner");
        graph.Viewport(outputExtent);
        graph.Use(aFinalSceneColor.image, GraphAccess::LoadColor);
        graph.Use(depth.image, GraphAccess::DepthRead);
        if (aDrone->terrain) {
            if (!aDrone->refresh)
                graph.Image(aDrone->terrain->Depth().image, "Scanner terrain depth", aDrone->terrain->Extent(),
                    cfg::kDepthFormat, 1, true);
            graph.Use(aDrone->terrain->Depth().image, GraphAccess::Sample);
            graph.Use(overlayDepth.image, GraphAccess::Sample);
        }
        lut::image_barrier(aCmdBuff, aFinalSceneColor.image,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, range);
        speedAtt.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        speedInfo.pDepthAttachment = &droneDepth;
        vkCmdBeginRendering(aCmdBuff, &speedInfo);
        vkCmdSetViewport(aCmdBuff, 0, 1, &outputViewport);
        vkCmdSetScissor(aCmdBuff, 0, 1, &outputScissor);
        vkCmdBindPipeline(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aDrone->pipeline);
        const VkDescriptorSet sets[]{aDrone->inputs, aPortalWave.crossing.descriptor};
        vkCmdBindDescriptorSets(aCmdBuff, VK_PIPELINE_BIND_POINT_GRAPHICS, aDrone->layout, 0, 2, sets, 0, nullptr);
        const auto local = glm::inverse(aDrone->worldFromDrone);
        const auto& projection = aDrone->projection;
        const auto clip = overlayViewProjection * aDrone->worldFromDrone;
        // Keep a distant aircraft identifiable without enlarging the terrain footprint.
        const float scale = aRestrictedView ? std::max(1.0f, 44.0f * clip[3].w /
            (std::abs(aSceneUniform.projection[1][1]) * float(outputExtent.height))) : 1.0f;
        // Dense manual scans can cover the procedural grid in the composite.
        // Keep the drone's sampled contacts over those clouds as well.
        const float scanMode = aRestrictedView ? (aSceneScan ? 2.0f : 1.0f) : 0.0f;
        const glsl::ScanDroneParameters params{
            clip, {glm::vec3(local * aSceneUniform.cameraPos), aPortalEffectTime},
            {float(outputExtent.width), float(outputExtent.height), scanMode, float(compositeParams.srgbOutput)},
            {1.0f / projection[0][0], -1.0f / projection[1][1], -projection[3][2], scale},
            {glm::vec3(local[1]), aSceneUniform.projection[3][2]}};
        vkCmdPushConstants(aCmdBuff, aDrone->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(params), &params);
        if (aRestrictedView) {
            // Instance zero is the aircraft. Eight pairs of beam / contact ring
            // follow, then a 64 x 36 fallback lattice for hidden terrain.
            vkCmdDraw(aCmdBuff, 6, 64 * 36, 0, 17);
            vkCmdDraw(aCmdBuff, 6, 16, 0, 1);
        }
        vkCmdDraw(aCmdBuff, 6, 1, 0, 0);
        vkCmdEndRendering(aCmdBuff);
    }

	// ==========================================================
	// 3. UI Render Pass: Render everything onto the actual Swapchain
	// ==========================================================

	// 杞崲 aFinalSceneColor 鐨勭姸鎬侊紝鍥犱负瀹冪幇鍦ㄦ槸 3D 鍦烘櫙鐨勮浇浣擄紝ImGui 闇€瑕佹妸瀹冨綋璐村浘璇?
	if (aRayQuery && aRayQuery->DebugView())
		aRayQuery->Record(aCmdBuff, aFinalSceneColor.image, aFinalSceneColor.view, aFrameGraph);
	else if (deferred)
		aDeferred->DisplayContacts(aCmdBuff, aFinalSceneColor, outputExtent, aFrameGraph);
	finishFrame();
}

void submit_commands(lut::VulkanContext const& aContext, VkCommandBuffer aCmdBuff, VkFence aFence, VkSemaphore aWaitSemaphore, VkSemaphore aSignalSemaphore)
{
	VkSemaphoreSubmitInfo wait[1]{};
	wait[0].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
	wait[0].semaphore = aWaitSemaphore;
	wait[0].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

	VkSemaphoreSubmitInfo signal[1]{};
	signal[0].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
	signal[0].semaphore = aSignalSemaphore;
	// Include the final layout transition in the presentation dependency.
	signal[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

	VkCommandBufferSubmitInfo submit[1]{};
	submit[0].sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
	submit[0].commandBuffer = aCmdBuff;

	VkSubmitInfo2 submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
	submitInfo.waitSemaphoreInfoCount = 1;
	submitInfo.pWaitSemaphoreInfos = wait;
	submitInfo.commandBufferInfoCount = 1;
	submitInfo.pCommandBufferInfos = submit;
	submitInfo.signalSemaphoreInfoCount = 1;
	submitInfo.pSignalSemaphoreInfos = signal;

	if (auto const res = vkQueueSubmit2(aContext.graphicsQueue, 1, &submitInfo, aFence); VK_SUCCESS != res)
	{
		throw lut::Error("Unable to submit command buffer to queue\n"
			"vkQueueSubmit2() returned {}", lut::to_string(res)
		);
	}
}

void present_results(VkQueue aPresentQueue, VkSwapchainKHR aSwapchain, std::uint32_t aImageIndex, VkSemaphore aRenderFinished, bool& aNeedToRecreateSwapchain)
{
	VkPresentInfoKHR presentInfo{};
	presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	presentInfo.waitSemaphoreCount = 1;
	presentInfo.pWaitSemaphores = &aRenderFinished;
	presentInfo.swapchainCount = 1;
	presentInfo.pSwapchains = &aSwapchain;
	presentInfo.pImageIndices = &aImageIndex;
	presentInfo.pResults = nullptr;

	auto const presentRes = vkQueuePresentKHR(aPresentQueue, &presentInfo);

	if (VK_SUBOPTIMAL_KHR == presentRes || VK_ERROR_OUT_OF_DATE_KHR == presentRes)
	{
		aNeedToRecreateSwapchain = true;
	}
	else if (VK_SUCCESS != presentRes)
	{
		throw lut::Error("Unable present swapchain image {}\n"
			"vkQueuePresentKHR() returned {}", aImageIndex, lut::to_string(presentRes)
		);
	}
}
