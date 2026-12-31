#include "PathTracer.hpp"
#include "RayHitMaterials.hpp"
#include "PathTraceLayers.hpp"
#include "ReferenceExr.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/commands.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace engine {
namespace {
constexpr auto historyFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
constexpr auto colorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
struct Push {
    glm::mat4 inverseVP;
    glm::vec4 filterParams;
    glm::uvec4 mode;
    VkDeviceAddress cutouts;
    uint32_t emitterCount, seed;
    glm::vec4 gains;
};
static_assert(sizeof(Push) == 128 && offsetof(Push,cutouts) == 96 && offsetof(Push,gains) == 112);

// Resolve the authored controls independently of the active render path.
// Unified sky gain replaces the IBL diffuse scale. Legacy solvers can
// instead take over just part of that channel.
glm::vec4 SceneGains(const RenderSettings& render) {
    const auto gi = ResolveGiLighting(render);
    const bool probes = !render.rtgi.enabled && gi.ddgi.enabled;
    const bool active = render.giEnabled && (render.rtgi.enabled || probes || gi.ssgi.enabled);
    const float bounce = active ? (probes ? gi.ddgi.intensity : gi.ssgi.intensity) : 0.f;
    float sky = render.environment.diffuseIntensity;
    if (active && gi.ssgi.unifiedLighting) sky = gi.ssgi.skyIntensity;
    else if (active && probes && gi.ddgi.skyMode == DdgiSkyMode::Ddgi && gi.ddgi.skyContribution > 0.f)
        sky *= gi.ddgi.skyIntensity * gi.ddgi.skyContribution;
    else if (active && !probes && gi.ssgi.SkyActive())
        sky *= std::lerp(1.f, gi.ssgi.skyIntensity, std::clamp(gi.ssgi.skyContribution, 0.f, 1.f));
    return {bounce, sky, render.environment.specularIntensity,
        render.independentEmitters ? render.emitterIntensity : 1.f};
}

void CheckPt(VkResult result, const char* step) {
    if (result != VK_SUCCESS) throw lut::Error("Path tracing {} failed ({})",step,int(result));
}

struct LightTriangle { glm::vec4 a, b, c; glm::uvec4 meta; };
static_assert(sizeof(LightTriangle) == 64);
struct LightTable {
    lut::Buffer buffer;
    uint32_t count{};
};

// Keep TLAS/primitive order for the reverse PDF lookup on BSDF hits.
// Unlisted emitters remain visible to ordinary path segments.
std::shared_ptr<LightTable> BuildLights(const lut::Allocator& allocator, const RayQueryScene::Inputs& rays,
                                        const EngineModel& model) {
    constexpr size_t maxLights = 4096;
    std::vector<LightTriangle> triangles;
    double total = 0.;
    for (uint32_t id=0; id<rays.batches.size() && triangles.size()<maxLights; ++id) {
        const auto& batch = *rays.batches[id];
        if (batch.isSkinned || batch.meshIndex>=model.meshes.size() || batch.materialIndex>=model.materials.size()) continue;
        const auto& edit = batch.materialInstance;
        const auto m = edit && edit->Valid() ? *edit : MakeMaterialInstance(model.materials[batch.materialIndex]);
        const glm::vec3 radiance = m.emissiveFactor * m.properties.emissiveStrength;
        const float power = glm::dot(radiance,glm::vec3(.2126f,.7152f,.0722f));
        if (!(power>0.f)) continue;
        const auto& mesh = model.meshes[batch.meshIndex];
        const auto& v = mesh.positions;
        const auto point = [&](uint32_t i) { return glm::vec3(batch.transform * glm::vec4(v[i],1.f)); };
        for (uint32_t i=0; i+2<mesh.indices.size() && triangles.size()<maxLights; i+=3) {
            const auto ia=mesh.indices[i], ib=mesh.indices[i+1], ic=mesh.indices[i+2];
            if (std::max({ia,ib,ic})>=v.size()) continue;
            const auto a=point(ia), b=point(ib), c=point(ic);
            const float area=.5f*glm::length(glm::cross(b-a,c-a));
            const float weight=area*power;
            if (!(area>1e-9f && weight>0.f && std::isfinite(weight))) continue;
            total += weight;
            triangles.push_back({{a,area},{b,0.f},{c,weight},{id,i/3,0,0}});
        }
    }
    // Match the 24-bit sampler grid exactly. Reserve one value per light
    // so even dim, tiny triangles have a nonzero forward and reverse PDF.
    constexpr uint32_t bins = 1u << 24;
    const uint32_t freeBins = bins - uint32_t(triangles.size());
    double sum = 0.;
    float last = 0.f;
    uint32_t reserved = 0;
    for (auto& tri : triangles) {
        sum += tri.c.w;
        tri.b.w = float(++reserved + uint32_t((sum / total) * freeBins)) / float(bins);
        tri.c.w = tri.b.w - last;
        last = tri.b.w;
    }
    auto lights=std::make_shared<LightTable>();
    lights->count=uint32_t(triangles.size());
    if (triangles.empty()) triangles.emplace_back();
    const size_t bytes=triangles.size()*sizeof(LightTriangle);
    lights->buffer=lut::create_buffer(allocator,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    CheckPt(vmaCopyMemoryToAllocation(allocator.allocator,triangles.data(),lights->buffer.allocation,0,bytes),"light upload");
    return lights;
}
} // namespace

struct PathTracer::Impl {
    struct History {
        VkExtent2D size{};
        lut::ImageWithView images[2];
    };
    struct Slot {
        VkDescriptorSet set{};
        std::shared_ptr<History> history;
        std::shared_ptr<RayHitMaterials> materials;
        std::shared_ptr<LightTable> lights;
        std::shared_ptr<lut::Buffer> layers;
        std::weak_ptr<RayHitMaterials> bound;
    };
    lut::DescriptorSetLayout setLayout;
    lut::PipelineLayout layout;
    // Specialize away the layered BSDF in ordinary metallic/roughness
    // scenes. An inactive branch alone still costs registers on every ray.
    lut::Pipeline pipelines[3][2]; // reference / match / layered match, indexed textures
    unsigned variant{};
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    VkDeviceSize limit{};
    uint32_t textureBudget{};
    std::shared_ptr<History> history;
    std::shared_ptr<RayHitMaterials> materials;
    std::shared_ptr<LightTable> lights;
    std::shared_ptr<lut::Buffer> layers;
    glm::vec4 gains{1.f};
    VkDescriptorSet set{};
    VkDeviceAddress cutouts{};
    PathTracingSettings settings;
    glsl::SceneUniform previous{};
    float previousBackground{};
    uint32_t samples{}, writeIndex{}, pending{};
    static constexpr auto accel = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    static constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    static constexpr auto image = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

    Impl(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, VkDescriptorSetLayout skyLayout, uint32_t count) {
        const auto device = window.device;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
        const auto& limits = props.limits;
        limit = limits.maxStorageBufferRange;
        VkFormatProperties format{};
        vkGetPhysicalDeviceFormatProperties(window.physicalDevice, historyFormat, &format);
        constexpr auto required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        if ((format.optimalTilingFeatures & required) != required)
            throw lut::Error("Path tracing requires RGBA32F color attachments and sampling");
        VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &vk12};
        vkGetPhysicalDeviceFeatures2(window.physicalDevice, &supported);
        const auto available = std::min({limits.maxPerStageDescriptorSampledImages,
            limits.maxDescriptorSetSampledImages, limits.maxPerStageResources});
        if (vk12.shaderSampledImageArrayNonUniformIndexing && vk12.runtimeDescriptorArray && available > 32)
            textureBudget = std::min(available - 32u, 1024u);
        constexpr auto frag = VK_SHADER_STAGE_FRAGMENT_BIT;
        const VkDescriptorSetLayoutBinding bindings[]{
            {0, accel, 1, frag}, {1, storage, 1, frag}, {2, image, 1, frag},
            {4, storage, 1, frag}, {5, storage, 1, frag}, {6, storage, 1, frag},
            {7, storage, 1, frag},
            {17, VK_DESCRIPTOR_TYPE_SAMPLER, 1, frag}, {18, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textureBudget, frag}};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = textureBudget ? 9 : 7;
        info.pBindings = bindings;
        VkDescriptorSetLayout ds{};
        CheckPt(vkCreateDescriptorSetLayout(device, &info, nullptr, &ds), "set layout");
        setLayout = lut::DescriptorSetLayout(device, ds);
        const VkDescriptorSetLayout sets[]{sceneLayout, ds, skyLayout};
        const VkPushConstantRange range{frag, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 3;
        pl.pSetLayouts = sets;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &range;
        VkPipelineLayout handle{};
        CheckPt(vkCreatePipelineLayout(device, &pl, nullptr, &handle), "layout");
        layout = lut::PipelineLayout(device, handle);
        VkSamplerCreateInfo sm{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sm.addressModeU = sm.addressModeV = sm.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler nearest{};
        CheckPt(vkCreateSampler(device, &sm, nullptr, &nearest), "sampler");
        sampler = lut::Sampler(device, nearest);
        const VkDescriptorPoolSize sizes[]{{accel, count}, {storage, count * 5}, {image, count},
            {VK_DESCRIPTOR_TYPE_SAMPLER, count}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count * textureBudget}};
        VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        create.maxSets = count;
        create.poolSizeCount = textureBudget ? 5 : 3;
        create.pPoolSizes = sizes;
        VkDescriptorPool raw{};
        CheckPt(vkCreateDescriptorPool(device, &create, nullptr, &raw), "pool");
        pool = lut::DescriptorPool(device, raw);
        slots.resize(count);
        for (auto& frame : slots) frame.set = lut::alloc_desc_set(window, raw, ds);
    }

    bool Textured() const { return !materials->textures.empty(); }
    void Bind(VkDevice device, const RayQueryScene::Inputs& rays, const RayReflections::Inputs& inputs, Slot& frame) {
        set = frame.set;
        VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        top.accelerationStructureCount = 1;
        top.pAccelerationStructures = &rays.world;
        const VkDescriptorBufferInfo buffers[]{{rays.meshes, 0, VK_WHOLE_SIZE},
            {materials->entries.buffer, 0, VK_WHOLE_SIZE}, {materials->texels.buffer, 0, VK_WHOLE_SIZE},
            {lights->buffer.buffer, 0, VK_WHOLE_SIZE},
            {layers ? layers->buffer : materials->entries.buffer, 0, VK_WHOLE_SIZE}};
        const VkDescriptorImageInfo prev{sampler.handle, samples ? history->images[writeIndex ^ 1u].view :
            inputs.dummyTexture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkDescriptorImageInfo textureSampler{inputs.textureSampler};
        constexpr auto write = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        const VkWriteDescriptorSet writes[]{
            {write, &top, set, 0, 0, 1, accel},
            {write, nullptr, set, 1, 0, 1, storage, nullptr, &buffers[0]},
            {write, nullptr, set, 2, 0, 1, image, &prev},
            {write, nullptr, set, 4, 0, 1, storage, nullptr, &buffers[1]},
            {write, nullptr, set, 5, 0, 1, storage, nullptr, &buffers[2]},
            {write, nullptr, set, 6, 0, 1, storage, nullptr, &buffers[3]},
            {write, nullptr, set, 7, 0, 1, storage, nullptr, &buffers[4]},
            {write, nullptr, set, 17, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &textureSampler},
            {write, nullptr, set, 18, 0, textureBudget, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, materials->textures.data()}};
        const bool bindTextures = Textured() && frame.bound.lock() != materials;
        vkUpdateDescriptorSets(device, bindTextures ? 9 : 7, writes, 0, nullptr);
        if (bindTextures) frame.bound = materials;
    }

    bool Changed(const glsl::SceneUniform& u) const {
        return previous.projCam != u.projCam || previous.cameraPos != u.cameraPos ||
            (settings.mode == PathTracingMode::SceneMatch && (previous.sunDisk != u.sunDisk ||
                previous.lightPos != u.lightPos || previous.lightColor != u.lightColor)) ||
            previous.lightCount != u.lightCount || previous.iblEnabled != u.iblEnabled ||
            std::memcmp(previous.lights, u.lights, sizeof(u.lights[0]) * std::min(16u, u.lightCount)) ||
            std::memcmp(&previous.environment, &u.environment, sizeof(u.environment)) ||
            ((previous.atmosphere.sun.w || u.atmosphere.sun.w) &&
                std::memcmp(&previous.atmosphere, &u.atmosphere, sizeof(u.atmosphere)));
    }
};

PathTracer::PathTracer() = default;
PathTracer::~PathTracer() = default;
void PathTracer::Shutdown() {
    mImpl.reset();
    mExportPath.clear();
}
void PathTracer::ResetHistory() {
    if (mImpl) mImpl->samples = mImpl->pending = 0;
}
void PathTracer::Invalidate() {
    ResetHistory();
    if (!mImpl) return;
    mImpl->history.reset();
    mImpl->lights.reset();
    mImpl->materials.reset();
    mImpl->layers.reset();
}

bool PathTracer::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator, size_t slot,
    size_t frameCount, const RayQueryScene* scene, const RenderSettings& render,
    VkDescriptorSetLayout sceneLayout, VkDescriptorSetLayout skyLayout, VkExtent2D size, const RayReflections::Inputs& inputs,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, PathTracingStatus& status) {
    const auto& settings = render.pathTracing;
    const bool match = settings.mode == PathTracingMode::SceneMatch;
    status.active = false;
    status.samples = status.width = status.height = 0;
    status.message.clear();
    if (!scene || !size.width || !size.height || settings.maxBounces != mExportBounces ||
        settings.debugView != mExportView || settings.mode != mExportMode)
        CancelReference(status);
    // Only recycle the slot whose fence has retired. The other frames may
    // still reference old history or materials after resizing or editing.
    if (mImpl) {
        auto& frame = mImpl->slots.at(slot);
        frame.history.reset();
        frame.materials.reset();
        frame.lights.reset();
        frame.layers.reset();
    }
    if (!scene || !size.width || !size.height) {
        Invalidate();
        return false;
    }
    try {
        const auto rays = scene->SurfaceInputs();
        if (rays.batches.empty()) throw lut::Error("Path tracing needs ray-visible geometry");
        if (!mImpl) mImpl = std::make_unique<Impl>(window, sceneLayout, skyLayout, uint32_t(frameCount));
        auto& state = *mImpl;
        auto& frame = state.slots.at(slot);
        const auto gains = match ? SceneGains(render) : glm::vec4(1.f);
        const bool refresh = !state.materials || rays.layoutChanged || rays.materialsChanged ||
            state.settings.mode != settings.mode;
        // The shader indexes samples absolutely. A different batch size or
        // stopping point does not invalidate any of the preceding samples.
        if (refresh || state.gains != gains || rays.changedPoses || !rays.moved.empty() || rays.rigidCutoutsChanged ||
            bool(state.cutouts) != bool(rays.cutouts) || state.settings.maxBounces != settings.maxBounces ||
            state.settings.debugView != settings.debugView || state.settings.resetSequence != settings.resetSequence)
            ResetHistory();
        if (refresh) {
            ReflectionSettings quality;
            quality.technique = ReflectionTechnique::Ggx;
            quality.material = ReflectionMaterial::Native;
            quality.normalMaps = true;
            state.materials = BuildRayHitMaterials(allocator, state.limit, rays, geometry, model,
                textures, inputs, quality, state.textureBudget);
            state.layers.reset();
            state.variant = match ? 1 : 0;
            if (match) {
                const auto table = BuildPathTraceLayers(rays.batches, model, *state.materials, inputs, state.textureBudget);
                if (std::any_of(table.begin(), table.end(), [](const PathTraceLayer& m) {
                    return m.factors.x > 0.f || m.factors.z > 0.f || glm::vec3(m.sheen) != glm::vec3(0.f);
                })) state.variant = 2;
                const auto bytes = table.size() * sizeof(PathTraceLayer);
                if (bytes > state.limit) throw lut::Error("Path material layers exceed the storage buffer limit");
                state.layers = std::make_shared<lut::Buffer>(lut::create_buffer(allocator, bytes,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT));
                CheckPt(vmaCopyMemoryToAllocation(allocator.allocator, table.data(), state.layers->allocation, 0, bytes),
                    "material layer upload");
            }
        }
        if (refresh || !state.lights || !rays.moved.empty())
            state.lights = BuildLights(allocator, rays, model);
        if (!state.history || state.history->size.width != size.width || state.history->size.height != size.height) {
            ResetHistory();
            auto next = std::make_shared<Impl::History>();
            next->size = size;
            for (auto& image : next->images)
                image = create_offscreen_buffer(window, allocator, size, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, historyFormat);
            state.history = std::move(next);
        }
        static constexpr const char* shaders[2][2]{
            {"Assets/Shaders/spirv/path_trace.frag.spv", "Assets/Shaders/spirv/path_trace_textured.frag.spv"},
            {"Assets/Shaders/spirv/path_trace_match.frag.spv", "Assets/Shaders/spirv/path_trace_match_textured.frag.spv"}};
        auto& pipe = state.pipelines[state.variant][state.Textured()];
        if (!pipe.handle) {
            const VkBool32 layered = state.variant == 2;
            const VkSpecializationMapEntry entry{0, 0, sizeof(layered)};
            const VkSpecializationInfo constants{1, &entry, sizeof(layered), &layered};
            pipe = CreateFullscreenEffectPipeline(window, state.layout.handle, shaders[match][state.Textured()],
                colorFormat, 15, 3, cfg::kDepthFormat, nullptr, historyFormat,
                "Assets/Shaders/spirv/fullscreen.vert.spv", match ? &constants : nullptr);
        }
        state.gains = gains;
        state.cutouts = rays.cutouts;
        state.settings = settings;
        state.Bind(window.device, rays, inputs, frame);
        frame.history = state.history;
        frame.materials = state.materials;
        frame.lights = state.lights;
        frame.layers = state.layers;
        status.active = true;
        status.width = size.width;
        status.height = size.height;
        status.samples = state.samples;
        if (!state.materials->indexing) status.message = "Using packed ray materials.";
        return true;
    } catch (const std::exception& e) {
        CancelReference(status);
        Invalidate();
        status.message = e.what();
        return false;
    }
}

void PathTracer::Record(VkCommandBuffer cmd, VkDescriptorSet scene, const glsl::SceneUniform& u,
    ImageAndView color, ImageAndView coverage, ImageAndView depth, VkDescriptorSet sky, float backgroundGain,
    FrameGraphCapture& graph) {
    auto& state = *mImpl;
    if (state.samples && (state.Changed(u) || state.previousBackground != backgroundGain)) ResetHistory();
    state.previousBackground = backgroundGain;
    state.previous = u;
    const auto& s = state.settings;
    const auto extent = state.history->size;
    const auto& prev = state.history->images[state.writeIndex ^ 1u];
    const auto& dst = state.history->images[state.writeIndex];
    const uint32_t target = std::clamp(s.targetSamples, 1, s.kMaxTargetSamples);
    const uint32_t fresh = std::min<uint32_t>(std::clamp(s.samplesPerFrame, 1, s.kMaxSamplesPerFrame),
        target - std::min(target, state.samples));
    const Push pc{glm::inverse(u.projCam), {float(extent.width), float(extent.height), backgroundGain, 65536.f},
        {state.samples, fresh, uint32_t(std::clamp(s.maxBounces, 0, s.kMaxBounces)), uint32_t(s.debugView)},
        state.cutouts, state.lights->count, 0u, state.gains};

    using Access = FrameGraph::Access;
    graph.Pass(fresh ? "Path integration" : "Path display", "Path tracing");
    graph.Viewport(extent);
    if (state.samples) {
        graph.Image(prev.image, "Previous path mean", extent, historyFormat, 1, true);
        graph.Use(prev.image, Access::Sample);
    }
    graph.Image(dst.image, "Path mean and depth", extent, historyFormat);
    graph.Use(dst.image, Access::Color);
    graph.Use(color.image, Access::Color);
    graph.Use(coverage.image, Access::Color);
    graph.Use(depth.image, Access::Depth);
    // A previous submission may still be reading the old contents of dst.
    lut::image_barrier(cmd, dst.image, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, colorRange);
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo colors[]{attachment, attachment, attachment};
    colors[0].imageView = color.view;
    colors[1].imageView = dst.view;
    colors[2].imageView = coverage.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachment.imageView = depth.view;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea.extent = extent;
    info.layerCount = 1;
    info.colorAttachmentCount = 3;
    info.pColorAttachments = colors;
    info.pDepthAttachment = &attachment;
    vkCmdBeginRendering(cmd, &info);
    const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
    const VkRect2D rect{{0,0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &rect);
    const bool match = s.mode == PathTracingMode::SceneMatch;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines[state.variant][state.Textured()].handle);
    const VkDescriptorSet sets[]{scene, state.set, sky};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state.layout.handle, 0, match ? 3 : 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, state.layout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
    lut::image_barrier(cmd, dst.image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorRange);
    state.pending = state.samples + fresh;
}

bool PathTracer::RequestReference(const std::filesystem::path& file, const PathTracingSettings& settings,
                                  PathTracingStatus& status) {
    if (!status.active || !mImpl || !mExportPath.empty()) return false;
    status.exportPath.clear();
    std::error_code ec;
    const auto ext = file.extension();
    if (ext != ".exr" && ext != ".EXR") {
        status.exportMessage = "Choose a new .exr file.";
        return false;
    }
    const auto path = std::filesystem::absolute(file, ec);
    if (ec || std::filesystem::exists(path, ec) || ec) {
        status.exportMessage = "Choose an unused, writable EXR path.";
        return false;
    }
    const auto name = path.u8string();
    status.exportPath.assign(reinterpret_cast<const char*>(name.data()), name.size());
    mExportPath = path;
    mExportBounces = settings.maxBounces;
    mExportView = settings.debugView;
    mExportMode = settings.mode;
    status.exportPending = true;
    status.exportMessage = "EXR queued until the sample target is reached.";
    return true;
}

void PathTracer::CancelReference(PathTracingStatus& status) {
    if (mExportPath.empty() && !status.exportPending) return;
    mExportPath.clear();
    status.exportPending = false;
    status.exportMessage = "Reference export canceled.";
    status.exportPath.clear();
}

void PathTracer::SaveReference(const lut::VulkanWindow& window, const lut::Allocator& allocator) const {
    // Read exactly the submitted linear mean, before exposure, overlays and
    // tone mapping. No readback allocation or extra queue sync on preview frames.
    const auto& state = *mImpl;
    const auto size = state.history->size;
    const auto image = state.history->images[state.writeIndex ^ 1u].image;
    const size_t count = size_t(size.width) * size.height * 4;
    const size_t bytes = count * sizeof(float);
    auto dst = lut::create_buffer(allocator, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
    auto pool = lut::create_command_pool(window);
    lut::UploadBatch copy(window, pool.handle, allocator);
    const auto cmd = copy.Commands();
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, sampled, VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_READ_BIT, source, colorRange);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {size.width, size.height, 1};
    vkCmdCopyImageToBuffer(cmd, image, source, dst.buffer, 1, &region);
    lut::buffer_barrier(cmd, dst.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        source, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, sampled, colorRange);
    copy.Finish();
    std::vector<float> rgba(count);
    CheckPt(vmaCopyAllocationToMemory(allocator.allocator, dst.allocation, 0, rgba.data(), bytes), "readback");

    // A different file may have appeared while this capture was queued.
    std::ofstream out(mExportPath, std::ios::binary | std::ios::noreplace);
    if (!out) throw lut::Error("Could not create reference EXR");
    try {
        WriteReferenceExr(out, size.width, size.height, rgba, state.samples,
            uint32_t(state.settings.maxBounces), uint32_t(state.settings.debugView),
            state.settings.mode == PathTracingMode::SceneMatch);
        out.close();
        if (!out) throw lut::Error("Could not finish reference EXR");
    } catch (...) {
        if (out.is_open()) out.close();
        std::error_code ignored;
        std::filesystem::remove(mExportPath, ignored);
        throw;
    }
}

void PathTracer::Submitted(const lut::VulkanWindow& window, const lut::Allocator& allocator,
                           PathTracingStatus& status) {
    if (!mImpl || !mImpl->pending) return;
    mImpl->writeIndex ^= 1u;
    status.samples = mImpl->samples = mImpl->pending;
    mImpl->pending = 0;
    const auto& s = mImpl->settings;
    const uint32_t target = std::clamp(s.targetSamples, 1, s.kMaxTargetSamples);
    if (mExportPath.empty() || status.samples < target) return;
    try {
        SaveReference(window, allocator);
        status.exportMessage = "Linear RGB reference saved.";
    } catch (const std::exception& e) {
        status.exportMessage = std::string("EXR export failed. ") + e.what();
    }
    mExportPath.clear();
    status.exportPending = false;
}
} // namespace engine
