#include "PathTracer.hpp"
#include "RayHitMaterials.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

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
};
static_assert(sizeof(Push) == 112 && offsetof(Push,cutouts) == 96);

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
        std::weak_ptr<RayHitMaterials> bound;
    };
    lut::DescriptorSetLayout setLayout;
    lut::PipelineLayout layout;
    lut::Pipeline pipelines[2];
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    VkDeviceSize limit{};
    uint32_t textureBudget{};
    std::shared_ptr<History> history;
    std::shared_ptr<RayHitMaterials> materials;
    std::shared_ptr<LightTable> lights;
    VkDescriptorSet set{};
    VkDeviceAddress cutouts{};
    PathTracingSettings settings;
    glsl::SceneUniform previous{};
    float previousBackground{};
    uint32_t samples{}, writeIndex{}, pending{};
    static constexpr auto accel = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    static constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    static constexpr auto image = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

    Impl(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, uint32_t count) {
        const auto device = window.device;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
        const auto& limits = props.limits;
        limit = limits.maxStorageBufferRange;
        VkFormatProperties format{};
        vkGetPhysicalDeviceFormatProperties(window.physicalDevice, historyFormat, &format);
        constexpr auto required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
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
            {17, VK_DESCRIPTOR_TYPE_SAMPLER, 1, frag}, {18, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textureBudget, frag}};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = textureBudget ? 8 : 6;
        info.pBindings = bindings;
        VkDescriptorSetLayout ds{};
        CheckPt(vkCreateDescriptorSetLayout(device, &info, nullptr, &ds), "set layout");
        setLayout = lut::DescriptorSetLayout(device, ds);
        const VkDescriptorSetLayout sets[]{sceneLayout, ds};
        const VkPushConstantRange range{frag, 0, sizeof(Push)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 2;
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
        const VkDescriptorPoolSize sizes[]{{accel, count}, {storage, count * 4}, {image, count},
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
            {lights->buffer.buffer, 0, VK_WHOLE_SIZE}};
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
            {write, nullptr, set, 17, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &textureSampler},
            {write, nullptr, set, 18, 0, textureBudget, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, materials->textures.data()}};
        const bool bindTextures = Textured() && frame.bound.lock() != materials;
        vkUpdateDescriptorSets(device, bindTextures ? 8 : 6, writes, 0, nullptr);
        if (bindTextures) frame.bound = materials;
    }

    bool Changed(const glsl::SceneUniform& u) const {
        return previous.projCam != u.projCam || previous.cameraPos != u.cameraPos ||
            previous.lightCount != u.lightCount || previous.iblEnabled != u.iblEnabled ||
            std::memcmp(previous.lights, u.lights, sizeof(u.lights[0]) * std::min(16u, u.lightCount)) ||
            std::memcmp(&previous.environment, &u.environment, sizeof(u.environment)) ||
            ((previous.atmosphere.sun.w || u.atmosphere.sun.w) &&
                std::memcmp(&previous.atmosphere, &u.atmosphere, sizeof(u.atmosphere)));
    }
};

PathTracer::PathTracer() = default;
PathTracer::~PathTracer() = default;
void PathTracer::Shutdown() { mImpl.reset(); }
void PathTracer::ResetHistory() {
    if (mImpl) mImpl->samples = mImpl->pending = 0;
}
void PathTracer::Invalidate() {
    ResetHistory();
    if (!mImpl) return;
    mImpl->history.reset();
    mImpl->lights.reset();
    mImpl->materials.reset();
}

bool PathTracer::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator, size_t slot,
    size_t frameCount, const RayQueryScene* scene, const PathTracingSettings& settings,
    VkDescriptorSetLayout sceneLayout, VkExtent2D size, const RayReflections::Inputs& inputs,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, PathTracingStatus& status) {
    status = {};
    // Only recycle the slot whose fence has retired. The other frames may
    // still reference old history or materials after resizing or editing.
    if (mImpl) {
        auto& frame = mImpl->slots.at(slot);
        frame.history.reset();
        frame.materials.reset();
        frame.lights.reset();
    }
    if (!scene || !size.width || !size.height) {
        Invalidate();
        return false;
    }
    try {
        const auto rays = scene->SurfaceInputs();
        if (rays.batches.empty()) throw lut::Error("Path tracing needs ray-visible geometry");
        if (!mImpl) mImpl = std::make_unique<Impl>(window, sceneLayout, uint32_t(frameCount));
        auto& state = *mImpl;
        auto& frame = state.slots.at(slot);
        const bool refresh = !state.materials || rays.layoutChanged || rays.materialsChanged;
        if (refresh || rays.changedPoses || !rays.moved.empty() || rays.rigidCutoutsChanged ||
            bool(state.cutouts) != bool(rays.cutouts) || state.settings != settings)
            ResetHistory();
        if (refresh) {
            ReflectionSettings quality;
            quality.technique = ReflectionTechnique::Ggx;
            quality.material = ReflectionMaterial::Native;
            quality.normalMaps = true;
            state.materials = BuildRayHitMaterials(allocator, state.limit, rays, geometry, model,
                textures, inputs, quality, state.textureBudget);
        }
        if (refresh || !state.lights || !rays.moved.empty())
            state.lights = BuildLights(allocator, rays, model);
        if (!state.history || state.history->size.width != size.width || state.history->size.height != size.height) {
            ResetHistory();
            auto next = std::make_shared<Impl::History>();
            next->size = size;
            for (auto& image : next->images)
                image = create_offscreen_buffer(window, allocator, size, 0, historyFormat);
            state.history = std::move(next);
        }
        auto& pipe = state.pipelines[state.Textured()];
        if (!pipe.handle)
            pipe = CreateFullscreenEffectPipeline(window, state.layout.handle, state.Textured() ?
                "Assets/Shaders/spirv/path_trace_textured.frag.spv" : "Assets/Shaders/spirv/path_trace.frag.spv",
                colorFormat, 15, 3, cfg::kDepthFormat, nullptr, historyFormat);
        state.cutouts = rays.cutouts;
        state.settings = settings;
        state.Bind(window.device, rays, inputs, frame);
        frame.history = state.history;
        frame.materials = state.materials;
        frame.lights = state.lights;
        status.active = true;
        status.samples = state.samples;
        if (!state.materials->indexing) status.message = "Using packed ray materials.";
        return true;
    } catch (const std::exception& e) {
        Invalidate();
        status.message = e.what();
        return false;
    }
}

void PathTracer::Record(VkCommandBuffer cmd, VkDescriptorSet scene, const glsl::SceneUniform& u,
    ImageAndView color, ImageAndView coverage, ImageAndView depth, float backgroundGain, FrameGraphCapture& graph) {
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
        target - state.samples);
    const Push pc{glm::inverse(u.projCam), {float(extent.width), float(extent.height), backgroundGain, 65536.f},
        {state.samples, fresh, uint32_t(std::clamp(s.maxBounces, 0, s.kMaxBounces)), uint32_t(s.debugView)},
        state.cutouts, state.lights->count, 0u};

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
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines[state.Textured()].handle);
    const VkDescriptorSet sets[]{scene, state.set};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, state.layout.handle, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, state.layout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
    lut::image_barrier(cmd, dst.image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, colorRange);
    state.pending = state.samples + fresh;
}

void PathTracer::Submitted(PathTracingStatus& status) {
    if (!mImpl || !mImpl->pending) return;
    mImpl->writeIndex ^= 1u;
    status.samples = mImpl->samples = mImpl->pending;
    mImpl->pending = 0;
}
} // namespace engine
