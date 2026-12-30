#define GLM_ENABLE_EXPERIMENTAL
#include "PbrGpuHarness.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <span>
#include "Runtime/Renderer/RenderUtilities/AoTraceParameters.hpp"
#include "Runtime/Renderer/RenderUtilities/Transparency.hpp"

namespace {
struct Image { VkImage image; VkImageView view; };
struct Scene {
    glm::mat4 camera{1}, projection{1}, projCam{1}; glm::vec4 cameraPos{0,0,3,1}, lights[64]{}, lightPos{}, lightColor{};
    uint32_t lightCount{}, renderMode{}, iblEnabled{};
    float deferredSky{};
    glm::mat4 lightVP[4]{glm::mat4(1),glm::mat4(1),glm::mat4(1),glm::mat4(1)};
    glm::vec4 cascadeSplits{10,20,40,0}, clip{};
    glsl::EnvironmentParameters environment;
    glm::vec4 shadowSampling{.00005f,2.5f,.12f,1}, shadowRaster{1.5f,1.85f,1,0};
    glsl::CheckpointWaveParameters checkpointWave;
    glsl::CheckpointDustMotion checkpointDust;
    glm::vec4 portalViewport{0.0f};
    glm::vec4 occlusionTargetAndRadius{0.0f};
    glm::vec4 atmosphere[4]{};
    glm::vec4 sunDisk{}, sunLens{};
    glm::uvec4 directLighting{};
};
struct Object {
    glm::mat4 transform{1}; glm::vec4 base{.8f,.9f,.7f,1}, emissive{.2f,.5f,.7f,1};
    float metallic=.5f, roughness=.8f, cutoff=.5f; uint32_t flags=0; glm::vec4 clip{};
};
static_assert(offsetof(Scene, occlusionTargetAndRadius) == 2208 && offsetof(Scene, atmosphere) == 2224 &&
    offsetof(Scene, sunDisk) == 2288 && offsetof(Scene, sunLens) == 2304 && offsetof(Scene, directLighting) == 2320 && sizeof(Scene) == 2336 && sizeof(Object) == 128);

labut2::DescriptorSetLayout TestSetLayout(VkDevice device, std::initializer_list<uint32_t> images, bool uniform = false) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    if (uniform) bindings.push_back({0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
    for (auto binding : images)
        bindings.push_back({binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    VkDescriptorSetLayout handle{};
    VK_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &handle));
    return labut2::DescriptorSetLayout(device, handle);
}

void DrawFullscreen(Gpu& gpu, VkPipeline pipeline, uint32_t extent, std::initializer_list<Image> targets,
    VkPipelineLayout layout, std::span<const VkDescriptorSet> sets, const void* pushData, uint32_t pushBytes) {
    gpu.Begin();
    std::array<VkRenderingAttachmentInfo, 2> attachments{};
    size_t i = 0;
    for (const auto& target : targets) {
        gpu.Barrier(target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        attachments[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        attachments[i].imageView = target.view;
        attachments[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[i++].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    pass.renderArea.extent = {extent, extent};
    pass.layerCount = 1;
    pass.colorAttachmentCount = uint32_t(targets.size());
    pass.pColorAttachments = attachments.data();
    const VkViewport viewport{0,0,float(extent),float(extent),0,1};
    const VkRect2D scissor{{0,0},{extent,extent}};
    vkCmdBeginRendering(gpu.command, &pass);
    vkCmdSetViewport(gpu.command, 0, 1, &viewport);
    vkCmdSetScissor(gpu.command, 0, 1, &scissor);
    vkCmdBindPipeline(gpu.command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(gpu.command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, uint32_t(sets.size()), sets.data(), 0, nullptr);
    if (pushBytes) vkCmdPushConstants(gpu.command, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, pushBytes, pushData);
    vkCmdDraw(gpu.command, 3, 1, 0, 0);
    vkCmdEndRendering(gpu.command);
    for (const auto& target : targets)
        gpu.Barrier(target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    gpu.Submit();
}

void TestAmbientOcclusion(Gpu& gpu) {
    constexpr uint32_t fullSize = 9, halfSize = (fullSize + 1) / 2;
    const auto device = gpu.context.device;
    const auto makeTarget = [&](uint32_t size, VkFormat format) {
        const auto& target = gpu.Image(size, format);
        return Image{target.image, target.view};
    };
    const auto depth = makeTarget(fullSize, VK_FORMAT_D32_SFLOAT);
    const auto occluderDepth = makeTarget(fullSize, VK_FORMAT_D32_SFLOAT);
    const auto normals = makeTarget(fullSize, VK_FORMAT_R32G32B32A32_SFLOAT);
    const auto halfAo = makeTarget(halfSize, VK_FORMAT_R8_UNORM);
    const auto fullAo = makeTarget(fullSize, VK_FORMAT_R8_UNORM);

    const std::array camera{glm::mat4(1), glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 50.0f)};
    const auto deviceDepth = [&](float distance) {
        const auto clip = camera[1] * glm::vec4(0, 0, -distance, 1);
        return clip.z / clip.w;
    };
    const auto pixelIndex = [](uint32_t x, uint32_t y) { return y * fullSize + x; };
    std::array<float, fullSize * fullSize> depths{};
    std::array<Pixel, fullSize * fullSize> worldNormals{};
    for (uint32_t y = 0; y < fullSize; ++y) {
        for (uint32_t x = 0; x < fullSize; ++x) {
            depths[pixelIndex(x, y)] = x == 8 ? 1.f : deviceDepth(x < 3 ? 2.f : 10.f);
            worldNormals[pixelIndex(x, y)] = x == 8 ? Pixel{0, 0, 0, 0}
                : x == 7 ? Pixel{0, 1, 0, 0} : Pixel{0, 0, 1, 0};
        }
    }
    depths[pixelIndex(6, 4)] = deviceDepth(1.f);
    const std::array<uint8_t, halfSize> row{51, 204, 230, 25, 0};
    std::array<uint8_t, halfSize * halfSize> occlusion{};
    for (uint32_t y = 0; y < halfSize; ++y)
        std::copy(row.begin(), row.end(), occlusion.begin() + y * halfSize);
    occlusion[halfSize * (halfSize - 1)] = 90;
    gpu.Upload(depth.image, fullSize, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Upload(normals.image, fullSize, 1, worldNormals.data(), sizeof(worldNormals));
    gpu.Upload(halfAo.image, halfSize, 1, occlusion.data(), sizeof(occlusion));

    const VkDescriptorSetLayoutBinding bindings[]{
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = uint32_t(std::size(bindings));
    setInfo.pBindings = bindings;
    VkDescriptorSetLayout setLayout{};
    VK_CHECK(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout));
    labut2::DescriptorSetLayout setOwner(device, setLayout);
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    const VkPushConstantRange tracePush{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(engine::AoTraceParameters)};
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &tracePush;
    VkPipelineLayout layout{};
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout));
    labut2::PipelineLayout layoutOwner(device, layout);
    const auto pipeline = gpu.Pipeline(layout, false, false, false, false, false, false, false,
        "ssao_upsample.frag.spv", nullptr, VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);

    const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = uint32_t(std::size(sizes));
    poolInfo.pPoolSizes = sizes;
    VkDescriptorPool pool{};
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
    labut2::DescriptorPool poolOwner(device, pool);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &setLayout;
    VkDescriptorSet set{};
    VK_CHECK(vkAllocateDescriptorSets(device, &allocate, &set));

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler{};
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &sampler));
    labut2::Sampler samplerOwner(device, sampler);
    const VkDescriptorImageInfo images[]{
        {sampler, depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {sampler, normals.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {sampler, halfAo.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
    };
    const auto cameraBuffer = gpu.Buffer(sizeof(camera), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, camera.data()).buffer;
    const VkDescriptorBufferInfo buffer{cameraBuffer, 0, sizeof(camera)};
    std::array<VkWriteDescriptorSet, 4> writes{};
    for (uint32_t i = 0; i < writes.size(); ++i) {
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorType = bindings[i].descriptorType;
        writes[i].descriptorCount = 1;
    }
    for (uint32_t i = 0; i < std::size(images); ++i) writes[i].pImageInfo = &images[i];
    writes.back().pBufferInfo = &buffer;
    vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);

    const auto readAo = [&](Image target, uint32_t size) {
        std::vector<uint8_t> actual(size * size);
        const auto& readback = gpu.Buffer(actual.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        gpu.Begin();
        gpu.Barrier(target.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {size, size, 1};
        vkCmdCopyImageToBuffer(gpu.command, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        gpu.Submit();
        void* mapped{};
        VK_CHECK(vmaMapMemory(gpu.allocator.allocator, readback.allocation, &mapped));
        VK_CHECK(vmaInvalidateAllocation(gpu.allocator.allocator, readback.allocation, 0, VK_WHOLE_SIZE));
        std::memcpy(actual.data(), mapped, actual.size());
        vmaUnmapMemory(gpu.allocator.allocator, readback.allocation);
        return actual;
    };
    const auto resolveAo = [&](uint32_t filterGtao) {
        DrawFullscreen(gpu, pipeline.handle, fullSize, {fullAo}, layout, std::span(&set, 1), &filterGtao, sizeof(filterGtao));
        return readAo(fullAo, fullSize);
    };
    const auto actual = resolveAo(0);
    const auto sample = [&](uint32_t x, uint32_t y) { return actual[pixelIndex(x, y)]; };
    Require(sample(2, 3) == 51 && sample(3, 3) == 204, "SSAO upsample bled across a depth edge");
    Require(std::abs(int(sample(4, 3)) - 217) <= 1, "SSAO upsample lost same-surface bilinear interpolation");
    Require(sample(6, 3) == 230 && sample(7, 3) == 25, "SSAO upsample bled across a normal edge");
    Require(sample(6, 4) == 255 && sample(8, 3) == 255, "SSAO fallback shaded unmatched geometry or the sky");
    Require(sample(1, 7) == 51 && sample(1, 8) == 90, "SSAO upsample misaligned the odd final row");
    std::puts("PASS production SSAO upsample: depth/normal edges, interpolation, neutral fallback and odd extents");

    // Impose alternating trace values on a sloped surface, with two sharp geometry seams.
    constexpr float depthSlope = 0.25f;
    for (uint32_t y = 0; y < halfSize; ++y) {
        const std::array<uint8_t, halfSize> stripedRow{uint8_t(y % 2 == 0 ? 30 : 110), 174, 174, 28, 0};
        std::copy(stripedRow.begin(), stripedRow.end(), occlusion.begin() + y * halfSize);
    }
    for (uint32_t y = 0; y < fullSize; ++y) {
        const float rayY = ((float(y) + 0.5f) * 2.f / float(fullSize) - 1.f) / camera[1][1][1];
        const float planeDepth = deviceDepth(2.f / (1.f - depthSlope * rayY));
        for (uint32_t x = 0; x < 3; ++x) {
            depths[pixelIndex(x, y)] = planeDepth;
            worldNormals[pixelIndex(x, y)] = Pixel{0, depthSlope, 1, 0};
        }
    }
    const auto oddCorner = pixelIndex(fullSize - 1, fullSize - 1);
    depths[oddCorner] = deviceDepth(1.25f);
    worldNormals[oddCorner] = Pixel{0, 0, 1, 0};
    occlusion.back() = 93;
    worldNormals[pixelIndex(8, 1)] = Pixel{0, 0, 1, 0}; // Clear sky with a valid normal.
    depths[pixelIndex(8, 3)] = deviceDepth(10.f);      // Geometry with no valid normal.
    gpu.Upload(depth.image, fullSize, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Upload(normals.image, fullSize, 1, worldNormals.data(), sizeof(worldNormals));
    gpu.Upload(halfAo.image, halfSize, 1, occlusion.data(), sizeof(occlusion));
    const auto unfiltered = resolveAo(0);
    const auto filtered = resolveAo(1);
    const auto variation = [&](const std::vector<uint8_t>& result) {
        return std::abs(int(result[pixelIndex(1, 3)]) - int(result[pixelIndex(1, 5)]));
    };
    Require(variation(unfiltered) == 80 && variation(filtered) < 40,
        "GTAO resolve did not suppress alternating half-resolution trace noise");
    Require(filtered[pixelIndex(3, 3)] == 174 && filtered[pixelIndex(6, 3)] == 174 && filtered[pixelIndex(7, 3)] == 28,
        "GTAO filter bled across a depth or normal edge");
    Require(filtered[pixelIndex(6, 4)] == 255 && filtered[pixelIndex(8, 1)] == 255 && filtered[pixelIndex(8, 3)] == 255,
        "GTAO filter shaded unmatched geometry, sky, or an invalid normal");
    Require(filtered[oddCorner] == 93, "GTAO filter dropped the odd final row or column");
    std::cout << "PASS GTAO guided resolve: stripe contrast " << variation(unfiltered) << " -> " << variation(filtered)
              << ", sharp depth/normal edges, neutral fallback and odd extents\n";

    // A flat receiver and a closer blocker supplied only through the Portal-style occluder input.
    depths.fill(deviceDepth(2.f));
    worldNormals.fill(Pixel{0, 0, 1, 0});
    const auto skyPixel = pixelIndex(fullSize - 1, fullSize - 1);
    depths[skyPixel] = 1.f;
    auto blockers = depths;
    for (uint32_t y = 0; y < fullSize; ++y)
        for (uint32_t x = 0; x < fullSize / 2; ++x)
            blockers[pixelIndex(x, y)] = deviceDepth(1.65f);
    blockers[skyPixel] = deviceDepth(1.65f);
    gpu.Upload(depth.image, fullSize, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Upload(normals.image, fullSize, 1, worldNormals.data(), sizeof(worldNormals));
    gpu.Upload(occluderDepth.image, fullSize, 1, blockers.data(), sizeof(blockers), VK_IMAGE_ASPECT_DEPTH_BIT);
    const VkDescriptorImageInfo occluder{sampler, occluderDepth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    writes[2].pImageInfo = &occluder;
    vkUpdateDescriptorSets(device, 1, &writes[2], 0, nullptr);

    const auto createTracePipeline = [&](const char* shader) {
        return gpu.Pipeline(layout, false, false, false, false, false, false, false,
            shader, nullptr, VK_FORMAT_R8_UNORM, VK_COLOR_COMPONENT_R_BIT);
    };
    const auto drawTrace = [&](VkPipeline trace, const engine::AoTraceParameters& params) {
        const bool halfResolution = params.halfResolution > 0.5f;
        const auto target = halfResolution ? halfAo : fullAo;
        const auto size = halfResolution ? halfSize : fullSize;
        DrawFullscreen(gpu, trace, size, {target}, layout, std::span(&set, 1), &params, sizeof(params));
        return readAo(target, size);
    };
    const auto contact = pixelIndex(fullSize / 2, fullSize / 2);
    const auto checkControls = [&](VkPipeline trace, const engine::AoTraceParameters& defaults,
        const std::vector<uint8_t>& blocked, const char* mode) {
        const auto check = [&](bool condition, const char* detail) {
            Require(condition, (std::string(mode) + ": " + detail).c_str());
        };
        auto adjusted = defaults;
        adjusted.strength = 0.5f;
        const auto lighter = drawTrace(trace, adjusted)[contact];
        check(lighter > blocked[contact] && lighter < 255, "strength did not reduce contact shading");
        adjusted.strength = 0.f;
        const auto neutral = drawTrace(trace, adjusted);
        check(std::all_of(neutral.begin(), neutral.end(), [](uint8_t ao) { return ao == 255; }),
            "zero strength did not leave the receiver neutral");
        adjusted = defaults;
        adjusted.radius = 0.1f;
        check(drawTrace(trace, adjusted)[contact] > lighter, "smaller radius did not exclude the blocker");
        adjusted = defaults;
        adjusted.bias = 0.25f;
        check(drawTrace(trace, adjusted)[contact] > blocked[contact], "higher bias did not reduce contact shading");
    };

    const auto ssao = createTracePipeline("ssao.frag.spv");
    const engine::AoTraceParameters ssaoDefaults{0.f, 1.f, 1.5f, 1.f, 0.05f, 7.f, 0.35f, 96.f};
    const auto ssaoBlocker = drawTrace(ssao.handle, ssaoDefaults);
    checkControls(ssao.handle, ssaoDefaults, ssaoBlocker, "SSAO");
    auto ssaoLinear = ssaoDefaults;
    ssaoLinear.ssaoPower = 1.f;
    Require(drawTrace(ssao.handle, ssaoLinear)[contact] > ssaoBlocker[contact],
        "Lower SSAO power did not reduce contact shading");

    const auto gtao = createTracePipeline("gtao.frag.spv");
    auto gtaoDefaults = ssaoDefaults;
    gtaoDefaults.bias = 0.015f;
    auto gtaoFlat = gtaoDefaults;
    gtaoFlat.useOccluderDepth = 0.f;
    const auto flat = drawTrace(gtao.handle, gtaoFlat);
    const auto withBlocker = drawTrace(gtao.handle, gtaoDefaults);
    Require(flat[contact] >= 254, "GTAO added visible self-occlusion to a flat receiver");
    Require(withBlocker[contact] + 5 < flat[contact], "GTAO did not shade the receiver using the separate occluder depth");
    Require(withBlocker[skyPixel] == 255, "GTAO reconstructed an empty receiver from the occluder depth");
    checkControls(gtao.handle, gtaoDefaults, withBlocker, "GTAO");
    auto gtaoThin = gtaoDefaults;
    gtaoThin.gtaoThickness = 0.05f;
    Require(drawTrace(gtao.handle, gtaoThin)[contact] > withBlocker[contact],
        "Lower GTAO thickness did not attenuate the depth discontinuity");

    auto gtaoHalf = gtaoDefaults;
    gtaoHalf.halfResolution = 1.f;
    const auto half = drawTrace(gtao.handle, gtaoHalf);
    for (uint32_t y = 0; y < halfSize; ++y) {
        for (uint32_t x = 0; x < halfSize; ++x) {
            const auto fullX = std::min(2 * x + 1, fullSize - 1);
            const auto fullY = std::min(2 * y + 1, fullSize - 1);
            Require(half[y * halfSize + x] == withBlocker[pixelIndex(fullX, fullY)],
                "Half-resolution GTAO did not sample the matching full-resolution receiver");
        }
    }

    // Put the blocker at the far edge so the minimum pixel cap excludes it from every receiver in the opposite strip.
    auto distantBlockers = depths;
    for (uint32_t y = 0; y < fullSize; ++y) distantBlockers[pixelIndex(0, y)] = deviceDepth(1.f);
    gpu.Upload(occluderDepth.image, fullSize, 1, distantBlockers.data(), sizeof(distantBlockers), VK_IMAGE_ASPECT_DEPTH_BIT);
    auto gtaoWide = gtaoDefaults;
    gtaoWide.radius = 3.f;
    gtaoWide.strength = 2.f;
    gtaoWide.gtaoMaxRadiusPixels = 256.f;
    const auto wideOcclusion = drawTrace(gtao.handle, gtaoWide);
    gtaoWide.gtaoMaxRadiusPixels = 8.f;
    const auto cappedOcclusion = drawTrace(gtao.handle, gtaoWide);
    bool reachedDistantBlocker = false;
    for (uint32_t y = 0; y < fullSize - 1; ++y) {
        const auto receiver = pixelIndex(fullSize - 1, y);
        Require(cappedOcclusion[receiver] == 255, "Minimum GTAO screen radius cap reached the distant blocker");
        reachedDistantBlocker |= wideOcclusion[receiver] < 250;
    }
    Require(reachedDistantBlocker, "Higher GTAO screen radius cap did not reach the distant blocker");
    std::puts("PASS production SSAO/GTAO parameter controls, screen radius cap, flat receiver, separate occluder depth and odd half extent");
}

Pixel TestParity(Gpu& gpu) {
    constexpr uint32_t size=16;
    const auto device = gpu.context.device;
    auto image = [&](VkFormat format) { auto& i=gpu.Image(size,format); return Image{i.image,i.view}; };
    auto texture = [&](Pixel color) { auto& i=gpu.Image(1,VK_FORMAT_R32G32B32A32_SFLOAT); const auto view=i.view; gpu.Upload(i.image,1,1,&color,sizeof(color)); return view; };
    const auto base=texture({.65f,.4f,.2f,1}), orm=texture({1,.45f,.7f,1}), normal=texture({.5f,.5f,1,1}),
        bumped=texture({.6f,.4f,.9f,1}), ao=texture({.7f,.7f,.7f,1}), emission=texture({.1f,.05f,.02f,1}), cutout=texture({1,1,1,.1f});
    auto& cubeImage=gpu.Image(4,VK_FORMAT_R32G32B32A32_SFLOAT,6,true); const auto cubeView=cubeImage.view;
    std::vector<Pixel> cube(4*4*6,Pixel{.4f,.6f,.9f,1}); gpu.Upload(cubeImage.image,4,6,cube.data(),cube.size()*sizeof(Pixel));
    IblBakeSettings bake; bake.prefilterSize=4; bake.irradianceSize=4; bake.brdfSize=16; bake.environmentSamples=64; bake.brdfSamples=64;
    auto ibl=create_ibl_resources(gpu.context,gpu.allocator,gpu.pool,cubeView,gpu.shaders.c_str(),bake);
    auto& shadowImage=gpu.Image(1,VK_FORMAT_D32_SFLOAT,4); const auto shadow=Image{shadowImage.image,shadowImage.view};
    const float shadowDepth[]{1,1,1,1}; gpu.Upload(shadow.image,1,4,shadowDepth,sizeof(shadowDepth),VK_IMAGE_ASPECT_DEPTH_BIT);
    auto layout = [&](uint32_t count, bool scene) {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for(uint32_t i=0;i<count;++i) bindings.push_back({i, scene&&i==0?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            1, VkShaderStageFlags(scene&&i==0?VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_FRAGMENT_BIT),nullptr});
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; info.bindingCount=count; info.pBindings=bindings.data();
        VkDescriptorSetLayout result{}; VK_CHECK(vkCreateDescriptorSetLayout(device,&info,nullptr,&result)); return labut2::DescriptorSetLayout(device,result);
    };
    auto sceneLayout=layout(5,true), materialLayout=gpu.MaterialLayout(), gbufferLayout=layout(5,false);
    auto pipelineLayout = [&](VkDescriptorSetLayout second,uint32_t bytes,VkShaderStageFlags stages) {
        const VkDescriptorSetLayout sets[]{sceneLayout.handle,second}; const VkPushConstantRange push{stages,0,bytes};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; info.setLayoutCount=2;info.pSetLayouts=sets;info.pushConstantRangeCount=1;info.pPushConstantRanges=&push;
        VkPipelineLayout result{};VK_CHECK(vkCreatePipelineLayout(device,&info,nullptr,&result));return labut2::PipelineLayout(device,result);
    };
    auto geometryLayout=pipelineLayout(materialLayout.handle,128,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
    auto lightingLayout=pipelineLayout(gbufferLayout.handle,80,VK_SHADER_STAGE_FRAGMENT_BIT);
    // Four scene maps, five G-buffer inputs and the transparent background.
    VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,2},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,engine::kMaterialTextureCount + 10}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};poolInfo.maxSets=4;poolInfo.poolSizeCount=2;poolInfo.pPoolSizes=sizes;
    VkDescriptorPool rawPool{};VK_CHECK(vkCreateDescriptorPool(device,&poolInfo,nullptr,&rawPool));labut2::DescriptorPool pool(device,rawPool);
    auto allocate=[&](VkDescriptorSetLayout layout){VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};info.descriptorPool=rawPool;info.descriptorSetCount=1;info.pSetLayouts=&layout;VkDescriptorSet set{};VK_CHECK(vkAllocateDescriptorSets(device,&info,&set));return set;};
    const auto sceneSet=allocate(sceneLayout.handle),materialSet=allocate(materialLayout.handle),gbufferSet=allocate(gbufferLayout.handle);
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};samplerInfo.magFilter=samplerInfo.minFilter=VK_FILTER_NEAREST;samplerInfo.addressModeU=samplerInfo.addressModeV=samplerInfo.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler{};VK_CHECK(vkCreateSampler(device,&samplerInfo,nullptr,&sampler));labut2::Sampler samplerOwner(device,sampler);
    samplerInfo.compareEnable=VK_TRUE;samplerInfo.compareOp=VK_COMPARE_OP_LESS;
    VkSampler comparison{};VK_CHECK(vkCreateSampler(device,&samplerInfo,nullptr,&comparison));labut2::Sampler comparisonOwner(device,comparison);
    auto bind=[&](VkDescriptorSet set,uint32_t binding,VkImageView view,VkSampler sampler){VkDescriptorImageInfo image{sampler,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=binding;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&image;vkUpdateDescriptorSets(device,1,&write,0,nullptr);};
    const auto ubo=gpu.Buffer(sizeof(Scene),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT).buffer;
    VkDescriptorBufferInfo bufferInfo{ubo,0,sizeof(Scene)};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=sceneSet;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;write.pBufferInfo=&bufferInfo;vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    bind(sceneSet,1,shadow.view,comparison);bind(sceneSet,2,ibl.prefilteredEnvMap.view,ibl.sampler.handle);bind(sceneSet,3,ibl.irradianceMap.view,ibl.sampler.handle);bind(sceneSet,4,ibl.brdfLut.view,ibl.sampler.handle);
    bind(materialSet,0,base,sampler);bind(materialSet,1,orm,sampler);bind(materialSet,2,orm,sampler);bind(materialSet,3,emission,sampler);bind(materialSet,4,normal,sampler);bind(materialSet,5,ao,sampler);
    const auto white = texture({1,1,1,1});
    for (uint32_t i = 6; i < engine::kMaterialTextureCount; ++i)
        bind(materialSet,i,white,sampler);
    gpu.BindMaterialProperties(materialSet);
    const float vertices[]{-1,-1,.5f,0,0,0,0,1, -1,3,.5f,0,2,0,0,1, 3,-1,.5f,2,0,0,0,1};
    const auto vbo=gpu.Buffer(sizeof(vertices),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,vertices).buffer;
    auto forwardPipeline=gpu.Pipeline(geometryLayout.handle,true,false,false,false,false,false,true);
    auto geometryPipeline=gpu.Pipeline(geometryLayout.handle,true,false,false,false,true);
    auto lightingPipeline=gpu.Pipeline(lightingLayout.handle,false,false,false,false,false,true);
    auto giPipeline = gpu.Pipeline(lightingLayout.handle, false, false, false, false, false, true, false,
        "deferred_gi_lighting.frag.spv", nullptr, VK_FORMAT_UNDEFINED, 15, 3);
    std::array<Image,3> forward;std::array<Image,4> gbuffer;std::array<Image,2> lit;
    for(auto& target:forward)target=image(VK_FORMAT_R16G16B16A16_SFLOAT);
    for(auto& target:gbuffer)target=image(VK_FORMAT_R16G16B16A16_SFLOAT);
    for(auto& target:lit)target=image(VK_FORMAT_R16G16B16A16_SFLOAT);
    const std::array<Image, 3> giLit{lit[0], lit[1], image(VK_FORMAT_R16G16B16A16_SFLOAT)};
    const auto forwardDepth=image(VK_FORMAT_D32_SFLOAT),deferredDepth=image(VK_FORMAT_D32_SFLOAT);
    for(uint32_t i=0;i<4;++i)bind(gbufferSet,i,gbuffer[i].view,sampler);bind(gbufferSet,4,deferredDepth.view,sampler);
    const VkViewport viewport{0,0,float(size),float(size),0,1};const VkRect2D scissor{{0,0},{size,size}};
    auto begin=[&](auto& colors,const Image* depth,VkClearColorValue clear,VkClearColorValue secondaryClear={}){
        std::vector<VkRenderingAttachmentInfo> attachments;
        for(size_t i=0;i<colors.size();++i){gpu.Barrier(colors[i].image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};a.imageView=colors[i].view;a.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;a.clearValue.color=i==0?clear:i==1?secondaryClear:VkClearColorValue{};attachments.push_back(a);}
        VkRenderingAttachmentInfo d{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if(depth){gpu.Barrier(depth->image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);d.imageView=depth->view;d.imageLayout=VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;d.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;d.storeOp=VK_ATTACHMENT_STORE_OP_STORE;d.clearValue.depthStencil={1,0};}
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};info.renderArea.extent={size,size};info.layerCount=1;info.colorAttachmentCount=uint32_t(attachments.size());info.pColorAttachments=attachments.data();info.pDepthAttachment=depth?&d:nullptr;
        vkCmdBeginRendering(gpu.command,&info);vkCmdSetViewport(gpu.command,0,1,&viewport);vkCmdSetScissor(gpu.command,0,1,&scissor);
    };
    auto drawGeometry=[&](VkPipeline pipeline,const Object& object,bool draw){
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);const VkDescriptorSet sets[]{sceneSet,materialSet};vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,geometryLayout.handle,0,2,sets,0,nullptr);
        const VkDeviceSize zero=0;vkCmdBindVertexBuffers(gpu.command,0,1,&vbo,&zero);vkCmdPushConstants(gpu.command,geometryLayout.handle,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(object),&object);
        if(draw)vkCmdDraw(gpu.command,3,1,0,0);vkCmdEndRendering(gpu.command);
    };
    auto readDepth=[&](const Image& image,VkImageLayout layout){
        auto& staging=gpu.Buffer(size*size*sizeof(float),VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        gpu.Begin();gpu.Barrier(image.image,layout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};copy.imageExtent={size,size,1};
        vkCmdCopyImageToBuffer(gpu.command,image.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,staging.buffer,1,&copy);
        gpu.Barrier(image.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,layout,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);gpu.Submit();
        void* mapped{};VK_CHECK(vmaMapMemory(gpu.allocator.allocator,staging.allocation,&mapped));
        vmaInvalidateAllocation(gpu.allocator.allocator,staging.allocation,0,VK_WHOLE_SIZE);
        std::vector<float> result(size*size);std::memcpy(result.data(),mapped,result.size()*sizeof(float));
        vmaUnmapMemory(gpu.allocator.allocator,staging.allocation);return result;
    };
    float maximumError=0;
    Pixel skyLitWall{};
    Pixel fullCoverageSource{};
    constexpr int localizedCutout = 9;
    constexpr int disabledCutout = 16;
    constexpr int behindTarget = 17;
    constexpr int partialCutout = 18;
    constexpr int weightedMaterial = 19;
    constexpr int tintedWall = 20;
    constexpr int layeredPaint = 21, brushed = 22, thinFilm = 23, wax = 24;
    for(int test=0;test<=wax;++test){
        Scene scene;Object object;scene.cameraPos={.1f,-.15f,3,1};scene.camera=glm::lookAt(glm::vec3(scene.cameraPos),glm::vec3(.2f,.1f,0),glm::vec3(0,1,0));
        const bool occlusionTest = test == localizedCutout || (test >= disabledCutout && test <= partialCutout);
        if (occlusionTest) {
            scene.cameraPos = {0, 0, 18, 1};
            scene.camera = glm::lookAt(glm::vec3(scene.cameraPos), glm::vec3(0), glm::vec3(0, 1, 0));
            scene.occlusionTargetAndRadius = {3.0f, 0, test == behindTarget ? 4.0f : 0.0f,
                test == disabledCutout ? 0.0f : 8.0f};
            // One draw spans the viewport, so any holes far from the target are erroneous.
            object.transform = glm::scale(glm::mat4(1), glm::vec3(30, 30, 1));
            object.emissive.w = test == partialCutout ? 0.5f : 0.0f;
        }
        scene.projection=glm::perspectiveRH_ZO(glm::radians(occlusionTest ? 50.f : 60.f),1.f,.1f,50.f);scene.projection[1][1]*=-1;scene.projCam=scene.projection*scene.camera;
        scene.iblEnabled=test==1?0:1;scene.lightCount=3;
        scene.lights[0]={0,0,1,0};scene.lights[1]={1,.7f,.4f,.8f};scene.lights[3]={0,0,1,1};
        scene.lights[4]={1,1,2,1};scene.lights[5]={.2f,.5f,1,.7f};scene.lights[6]={0,0,-1,10};scene.lights[7]={0,0,.8f,0};
        scene.lights[8]={0,0,3,2};scene.lights[9]={.4f,1,.4f,.5f};scene.lights[10]={0,0,-1,10};scene.lights[11]={.95f,.5f,.7f,2};
        if(test==2)object.metallic=0;
        if(test==3)object.metallic=1;
        if(test==4)object.roughness=.05f;
        if(test==5)object.roughness=1;
        if(test==6)object.emissive={10,8,6,1};
        if(test==7)object.base.a=.75f;
        if(test==10)object.clip={-1,0,0,0};
        if(test==11){scene.environment.scalesRotation={.4f,.2f,.7f,1.1f};scene.environment.tintSaturation={.7f,1,.6f,.3f};}
        if(test==12){const float dark[]{0,0,0,0};gpu.Upload(shadow.image,1,4,dark,sizeof(dark),VK_IMAGE_ASPECT_DEPTH_BIT);}
        const bool wallTest = test == 14 || test == 15 || test == tintedWall;
        if (wallTest) {
            scene.lightCount = 0;
            scene.iblEnabled = test != 15;
            object.base = {1, .12f, .1f, 1};
            object.emissive = glm::vec4(0.f, 0.f, 0.f, 1.f);
            object.metallic = 0;
        }
        bind(materialSet,0,test==8?cutout:base,sampler);
        bind(materialSet,4,test==5||test==weightedMaterial?bumped:normal,sampler);
        if (test == weightedMaterial) {
            MaterialProperties properties;
            properties.normalScale = 0;
            properties.occlusionStrength = .25f;
            properties.emissiveStrength = .5f;
            properties.ior = 2;
            properties.specularFactor = .63f;
            properties.specularColorFactor = {1,.25f,.64f};
            gpu.BindMaterialProperties(materialSet, properties);
            bind(materialSet,6,texture({0,0,0,.5f}),sampler);
            bind(materialSet,7,texture({.36f,.16f,1,1}),sampler);
            object.metallic = 0;
        }
        if (test == tintedWall) {
            auto properties = MaterialProperties::Legacy();
            properties.ior = 2.5f;
            properties.specularColorFactor = {1,0,.5f};
            gpu.BindMaterialProperties(materialSet, properties);
            bind(materialSet,6,white,sampler);
            bind(materialSet,7,white,sampler);
        }
        if (test >= layeredPaint) {
            MaterialProperties p;
            scene.lights[3].w = 0;
            if (test == layeredPaint) {
                p.clearcoatFactor = .85f;
                p.clearcoatRoughness = .28f;
                p.sheenColor = {.7f,.2f,.9f};
                p.sheenRoughness = .5f;
            } else if (test == brushed) {
                p.anisotropyStrength = .92f;
                p.anisotropyRotation = .7f;
                p.diffuseTransmissionFactor = .7f;
                scene.lights[0].z = -1;
            } else if (test == thinFilm) {
                p.iridescenceFactor = 1;
                p.iridescenceThicknessMax = 340;
            } else {
                // A localized light on flat wax. The deferred diffusion pass
                // should lower the peak and spread light to darker neighbors.
                scene.lightCount = 1;
                scene.iblEnabled = 0;
                scene.lights[0] = {0,0,.35f,1};
                scene.lights[1] = {1,1,1,1};
                scene.lights[2] = {0,0,-1,1.5f};
                object.metallic = 0;
                object.base = {1,1,1,1};
                object.emissive = {0,0,0,1};
                bind(materialSet,0,white,sampler);
                p.specularFactor = 0;
                p.subsurfaceFactor = 1;
                p.subsurfaceRadius = 1;
            }
            gpu.BindMaterialProperties(materialSet,p);
        }
        auto buffer=std::find_if(gpu.buffers.begin(),gpu.buffers.end(),[&](const auto& value){return value.buffer==ubo;});void* mapped{};VK_CHECK(vmaMapMemory(gpu.allocator.allocator,buffer->allocation,&mapped));std::memcpy(mapped,&scene,sizeof(scene));vmaFlushAllocation(gpu.allocator.allocator,buffer->allocation,0,sizeof(scene));vmaUnmapMemory(gpu.allocator.allocator,buffer->allocation);
        const VkClearColorValue clear=test==13?VkClearColorValue{.12f,.22f,.32f,0}:VkClearColorValue{};
        gpu.Begin();begin(forward,&forwardDepth,clear,{0,0,0,1});drawGeometry(forwardPipeline.handle,object,test!=13);
        begin(gbuffer,&deferredDepth,{});drawGeometry(geometryPipeline.handle,object,test!=13);
        for(const auto& target:gbuffer)gpu.Barrier(target.image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        gpu.Barrier(deferredDepth.image,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,1,1,VK_IMAGE_ASPECT_DEPTH_BIT);
        const bool writeGiSource = wallTest || test == 0 || test == 7;
        if (writeGiSource) begin(giLit, nullptr, {});
        else begin(lit, nullptr, {});
        vkCmdBindPipeline(gpu.command, VK_PIPELINE_BIND_POINT_GRAPHICS, writeGiSource ? giPipeline.handle : lightingPipeline.handle);
        const VkDescriptorSet sets[]{sceneSet,gbufferSet};
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,lightingLayout.handle,0,2,sets,0,nullptr);
        struct Parameters{glm::mat4 inverse;VkClearColorValue clear;};const Parameters parameters{glm::inverse(scene.projCam),clear};vkCmdPushConstants(gpu.command,lightingLayout.handle,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(parameters),&parameters);vkCmdDraw(gpu.command,3,1,0,0);vkCmdEndRendering(gpu.command);gpu.Submit();
        const auto a=gpu.Read(forward[0].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),b=gpu.Read(lit[0].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const auto an=gpu.Read(forward[2].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),bn=gpu.Read(gbuffer[1].image,size);
        const auto ab=gpu.Read(forward[1].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),bb=gpu.Read(lit[1].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const auto ad=readDepth(forwardDepth,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL),bd=readDepth(deferredDepth,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        for (size_t i = 0; i < ad.size(); ++i) {
            Require(std::isfinite(bd[i]) && std::abs(ad[i] - bd[i]) < 1e-7f, "Forward / G-buffer depth mismatch");
            const Pixel expectedMask{ad[i] < 1.0f ? 1.0f : 0.0f, 0.0f, 0.0f, 1.0f};
            Require(ab[i] == expectedMask && bb[i] == expectedMask,
                "Forward / Deferred scene masks must classify the same visible geometry and background");
        }
        if (test >= layeredPaint) {
            const auto data = gpu.Read(gbuffer[3].image,size);
            const float tag = data[size / 2 * size + size / 2][0];
            Require(test == wax ? tag < 0 && tag > -1 : tag <= -1, "Lost layered material G-buffer tag");
        }
        float gained = 0, lost = 0;
        for(size_t i=0;i<a.size();++i)for(int c=0;c<4;++c){
            if (test == wax && c < 3) {
                Require(std::isfinite(b[i][c]) && b[i][c] >= 0, "Invalid diffused HDR");
                gained = std::max(gained,b[i][c]-a[i][c]);
                lost = std::max(lost,a[i][c]-b[i][c]);
                continue;
            }
            const float error=std::abs(a[i][c]-b[i][c]);maximumError=std::max(maximumError,error);
            if(!std::isfinite(b[i][c])||error>.02f*std::max(1.f,std::abs(a[i][c]))){std::cerr<<"Case "<<test<<", pixel "<<i<<", channel "<<c<<": "<<a[i][c]<<" vs "<<b[i][c]<<'\n';throw std::runtime_error("Forward / Deferred HDR mismatch");}
            if (!(std::abs(an[i][c]-bn[i][c])<.002f)) {
                std::cerr<<"Normal case "<<test<<", pixel "<<i<<", channel "<<c<<": "<<an[i][c]<<" vs "<<bn[i][c]<<'\n';
                throw std::runtime_error("Forward / G-buffer normals or roughness mismatch");
            }
        }
        if(test==0)Require(std::count_if(b.begin(),b.end(),[](const auto& pixel){return pixel[3]>.5f;})>size,
            "Parity fixture did not render visible geometry");
        if(test==6)Require(std::any_of(b.begin(),b.end(),[](const auto& pixel){return pixel[0]>1 && pixel[3]>.5f;}),
            "Deferred lighting lost HDR emission");
        if(test==8)for(const auto& pixel:b)Require(pixel[3]==0,"G-buffer alpha cutout did not discard");
        if (test == localizedCutout || test == partialCutout) {
            struct Samples { unsigned total = 0, discarded = 0; };
            Samples core, innerTransition, annulus, outerFade, exterior;
            std::array<float, 16> nearestRetained;
            nearestRetained.fill(8.0f);
            std::array<float, 16> farthestDiscarded{};
            const float opening = 1.0f - object.emissive.w;
            const glm::vec3 toTarget = glm::vec3(scene.occlusionTargetAndRadius - scene.cameraPos);
            for (unsigned y = 0; y < size; ++y) {
                for (unsigned x = 0; x < size; ++x) {
                    const unsigned pixel = y * size + x;
                    // Intersect the pixel's view ray with the plane through the off-center target.
                    const glm::vec2 ndc = 2.0f * (glm::vec2(x, y) + 0.5f) / float(size) - 1.0f;
                    const glm::vec3 ray(ndc.x / scene.projection[0][0], ndc.y / scene.projection[1][1], -1.0f);
                    const glm::vec3 targetPlanePoint = ray * (glm::dot(toTarget, toTarget) / glm::dot(ray, toTarget));
                    const float radius = glm::length(targetPlanePoint - toTarget) / opening;
                    const bool discarded = ad[pixel] == 1.0f;
                    Require(a[pixel][3] == (discarded ? 0.0f : 1.0f), "Camera cutout color and depth coverage disagree");
                    auto record = [&](Samples& samples) {
                        ++samples.total;
                        samples.discarded += discarded;
                    };
                    if (radius < 2.45f) record(core);
                    else if (radius > 2.9f && radius < 3.7f) record(innerTransition);
                    else if (radius > 3.8f && radius < 4.8f) record(annulus);
                    else if (radius > 6.05f && radius < 7.6f) record(outerFade);
                    else if (radius > 8.05f) record(exterior);
                    if (radius > 3.75f && radius < 8.0f) {
                        const unsigned phase = (y % 4) * 4 + x % 4;
                        if (discarded) farthestDiscarded[phase] = std::max(farthestDiscarded[phase], radius);
                        else nearestRetained[phase] = std::min(nearestRetained[phase], radius);
                    }
                }
            }
            Require(core.total > 0 && core.discarded == core.total, "Camera cutout core must discard every fragment");
            Require(exterior.total > 0 && exterior.discarded == 0, "Camera cutout removed geometry outside its outer radius");
            const auto mixed = [](Samples samples) { return samples.discarded > 0 && samples.discarded < samples.total; };
            Require(mixed(innerTransition), "The transition inside 3.75 m must have mixed dither coverage");
            Require(mixed(annulus), "The 3.75 to 6 m ring must have mixed dither coverage");
            if (test == localizedCutout) {
                Require(mixed(outerFade), "The 6 to 8 m fade must keep partial dither coverage");
                Require(innerTransition.discarded * annulus.total > annulus.discarded * innerTransition.total &&
                    annulus.discarded * outerFade.total > outerFade.discarded * annulus.total,
                    "Camera dither must become less transparent farther from the center");
                // At a fixed Bayer threshold, a radial-only mask can never discard farther than it retains.
                bool unevenContour = false;
                for (unsigned phase = 0; phase < farthestDiscarded.size(); ++phase) {
                    unevenContour |= farthestDiscarded[phase] > nearestRetained[phase] + 0.1f;
                }
                Require(unevenContour, "Camera dither contour must vary with direction");
            }
        }
        if (test == disabledCutout || test == behindTarget) {
            Require(std::all_of(ad.begin(), ad.end(), [](float depth) { return depth < 1.0f; }),
                test == disabledCutout ? "Disabled camera cutout removed geometry" : "Camera cutout removed geometry behind the target");
        }
        if (test == weightedMaterial) {
            const auto data = gpu.Read(gbuffer[3].image,size);
            const auto emission = gpu.Read(gbuffer[2].image,size);
            const auto i = size / 2 * size + size / 2;
            Require(std::abs(data[i][0] - .925f) < .001f && std::abs(emission[i][0] - .01f) < .0001f,
                "Deferred material AO or emissive strength differs from the imported value");
            Require(bn[i][0] == 0 && bn[i][1] == 0 && bn[i][2] == 1,
                "Zero normal scale did not recover the geometric normal");
            // sqrt(F0) * 255 = (51,17,68), weight = round(.63*.5*511) = 161 (octal 241).
            Require(data[i][1] == -308 && data[i][2] == -1042 && data[i][3] == -581,
                "RGBA16F did not retain all three weight chunks and the dielectric tint");
        }
        if (writeGiSource) {
            const auto source = gpu.Read(giLit[2].image, size, 0, 1, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            const auto wall = std::find_if(source.begin(), source.end(), [](const auto& pixel) { return pixel[3] > .5f; });
            Require(wall != source.end(), "GI source fixture did not rasterize");
            const auto sample = *wall;
            if (test == 0) {
                fullCoverageSource = sample;
                Require(sample[0] > .01f, "Fully covered emitter produced no GI radiance");
            } else if (test == 7) {
                // These draws differ only in base alpha. Scale both reflected
                // and emissive radiance by coverage exactly once at the source.
                for (int c = 0; c < 3; ++c)
                    Require(std::abs(sample[c] - fullCoverageSource[c] * .75f) < .001f,
                        "Partial emitter coverage did not scale the GI source");
                std::cout << "PASS GI source red at full and 75% coverage "
                          << fullCoverageSource[0] << '/' << sample[0] << '\n';
            } else if (test == tintedWall) {
                Require(std::abs(sample[0] - skyLitWall[0] * (1.f - 9.f / 49.f) / .96f) < .001f &&
                    std::abs(sample[1] - skyLitWall[1] / .96f) < .0001f,
                    "GI source did not subtract the tinted dielectric energy from diffuse IBL");
            } else if (scene.iblEnabled) {
                Require(sample[0] > .10f && sample[0] > 4.f * sample[1], "Sky-lit red wall lost its diffuse bounce radiance");
                skyLitWall = sample;
                std::cout << "PASS sky-only red wall supplies SSGI radiance " << sample[0] << ", " << sample[1] << ", " << sample[2] << '\n';
            } else {
                Require(sample[0] == 0.f && sample[1] == 0.f && sample[2] == 0.f, "Unlit wall supplied false bounce radiance");
            }
        }
        if (test == wax) {
            Require(gained > .001f && lost > .001f, "SSS did not redistribute local diffuse radiance");
            std::cout << "PASS spatial diffusion, largest gain " << gained << ", loss " << lost << '\n';
        } else std::cout<<"PASS Forward / Deferred pixel parity case "<<test<<'\n';
    }
    std::cout<<"PASS G-buffer material/normal packing and depth, PBR/IBL/CSM/spot lighting, alpha and camera cutouts, clipping, HDR and classification; max absolute HDR error="<<maximumError<<'\n';
    gpu.BindMaterialProperties(materialSet);
    Scene transparentScene;
    auto buffer=std::find_if(gpu.buffers.begin(),gpu.buffers.end(),[&](const auto& value){return value.buffer==ubo;});
    void* mapped{};VK_CHECK(vmaMapMemory(gpu.allocator.allocator,buffer->allocation,&mapped));std::memcpy(mapped,&transparentScene,sizeof(transparentScene));
    vmaFlushAllocation(gpu.allocator.allocator,buffer->allocation,0,sizeof(transparentScene));vmaUnmapMemory(gpu.allocator.allocator,buffer->allocation);
    bind(materialSet,0,base,sampler);bind(materialSet,1,orm,sampler);bind(materialSet,2,orm,sampler);
    bind(materialSet,3,emission,sampler);bind(materialSet,4,normal,sampler);bind(materialSet,5,ao,sampler);
    for (uint32_t i = 6; i < engine::kMaterialTextureCount; ++i)
        bind(materialSet,i,white,sampler);
    const TransparencyAttachments alphaContract;
    auto skinLayout = TestSetLayout(device, {});
    auto backgroundLayout = TestSetLayout(device, {0});
    const VkDescriptorSetLayout transparentSets[]{sceneLayout.handle, materialLayout.handle, skinLayout.handle, backgroundLayout.handle};
    const VkPushConstantRange transparentPush{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Object)};
    VkPipelineLayoutCreateInfo transparentInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    transparentInfo.setLayoutCount = uint32_t(std::size(transparentSets));
    transparentInfo.pSetLayouts = transparentSets;
    transparentInfo.pushConstantRangeCount = 1;
    transparentInfo.pPushConstantRanges = &transparentPush;
    VkPipelineLayout alphaLayout{};
    VK_CHECK(vkCreatePipelineLayout(device, &transparentInfo, nullptr, &alphaLayout));
    labut2::PipelineLayout alphaLayoutOwner(device, alphaLayout);
    const auto backgroundSet = allocate(backgroundLayout.handle);
    bind(backgroundSet, 0, white, sampler);
    auto alphaPipe=gpu.Pipeline(alphaLayout,true,false,false,false,false,false,true,"transparent.frag.spv",&alphaContract);
    const std::array<Image,3> alphaTargets{image(VK_FORMAT_R16G16B16A16_SFLOAT),image(VK_FORMAT_R16G16B16A16_SFLOAT),image(VK_FORMAT_R8_UNORM)};
    auto targets=alphaTargets;
    auto drawAlpha=[&](const Object& object){
        vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,alphaPipe.handle);
        const VkDescriptorSet sets[]{sceneSet,materialSet};vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,alphaLayout,0,2,sets,0,nullptr);
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,alphaLayout,3,1,&backgroundSet,0,nullptr);
        const VkDeviceSize zero=0;vkCmdBindVertexBuffers(gpu.command,0,1,&vbo,&zero);
        vkCmdPushConstants(gpu.command,alphaLayout,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(object),&object);
        vkCmdDraw(gpu.command,3,1,0,0);
    };
    const size_t center=8*size+8;
    struct AlphaCase { float depth; Pixel expected; float coverage; MaterialProperties properties; };
    const AlphaCase cases[]{
        {.75f, {.625f,.375f,1.375f,1}, .625f, MaterialProperties::Legacy()},
        {.55f, {.5f,.5f,1.5f,1}, .5f, MaterialProperties::Legacy()},
        {.25f, {1,1,1,1}, 0.f, MaterialProperties::Legacy()},
        {.75f, {.425f,.375f,.575f,1}, .625f, MaterialProperties{}},
    };
    for (const auto& [depth, expected, coverage, properties] : cases) {
        gpu.BindMaterialProperties(materialSet, properties);
        gpu.Begin();begin(targets,&forwardDepth,{1,1,1,1},{0,0,0,1});
        VkClearAttachment depthClear{};depthClear.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;depthClear.clearValue.depthStencil={depth,0};
        VkClearRect rect{{{0,0},{size,size}},0,1};vkCmdClearAttachments(gpu.command,1,&depthClear,1,&rect);
        Object far,near;far.cutoff=near.cutoff=0;far.transform[3][2]=.1f;far.base.a=.25f;near.base.a=.5f;
        far.emissive={4,0,0,1};near.emissive={0,0,20,1};
        drawAlpha(far);drawAlpha(near);vkCmdEndRendering(gpu.command);gpu.Submit();
        const auto pixels=gpu.Read(targets[0].image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        for(int c=0;c<4;++c)Require(std::abs(pixels[center][c]-expected[c])<.004f,"Premultiplied HDR transparency or opaque occlusion is incorrect");
        const auto sceneMask = gpu.Read(targets[1].image, size, 0, 1, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const Pixel expectedMask{coverage, 0.0f, 0.0f, 1.0f};
        Require(sceneMask[center] == expectedMask, "Transparent geometry did not accumulate Bloom coverage and preserve neutral portal alpha");
        const auto depths=readDepth(forwardDepth,VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        Require(std::abs(depths[center]-depthClear.clearValue.depthStencil.depth)<1e-7f,"Transparent draws changed opaque depth");
        auto& readback=gpu.Buffer(size*size,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        gpu.Begin();gpu.Barrier(targets[2].image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={size,size,1};
        vkCmdCopyImageToBuffer(gpu.command,targets[2].image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.buffer,1,&copy);gpu.Submit();
        VK_CHECK(vmaMapMemory(gpu.allocator.allocator,readback.allocation,&mapped));vmaInvalidateAllocation(gpu.allocator.allocator,readback.allocation,0,VK_WHOLE_SIZE);
        Require(static_cast<uint8_t*>(mapped)[center]==(coverage > 0 ? 255 : 0),"Transparent reactivity does not match visible depth coverage");
        vmaUnmapMemory(gpu.allocator.allocator,readback.allocation);
    }
    {
        // No lights or IBL. An opaque white dielectric with full transmission
        // should return only the through-ray after Fresnel and Beer absorption.
        Object glass;
        glass.base = glm::vec4(1);
        glass.emissive = {0, 0, 0, 1};
        glass.metallic = glass.cutoff = 0;
        glass.roughness = .02f;
        bind(materialSet, 0, white, sampler);
        bind(materialSet, 5, white, sampler);
        MaterialProperties volume;
        volume.transmissionFactor = 1.0f;
        const auto drawGlass = [&]() {
            gpu.BindMaterialProperties(materialSet, volume);
            gpu.Begin();
            begin(targets, &forwardDepth, {0,0,0,1});
            drawAlpha(glass);
            vkCmdEndRendering(gpu.command);
            gpu.Submit();
            return gpu.Read(targets[0].image, size, 0, 1, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)[center];
        };
        const auto clear = drawGlass();
        for (int channel = 0; channel < 3; ++channel)
            Require(std::abs(clear[channel] - .96f) < .006f,
                "Unlit glass should transmit 96 percent at IOR 1.5 and normal incidence");
        volume.attenuationColor = {.25f,.5f,1.f};
        volume.attenuationDistance = 1.f;
        volume.thickness = 1.f;
        const auto filtered = drawGlass();
        volume.thickness = 2.f;
        const auto twice = drawGlass();
        for (int channel = 0; channel < 3; ++channel) {
            const float absorption = volume.attenuationColor[channel];
            Require(std::abs(filtered[channel] - absorption * clear[channel]) < .006f &&
                std::abs(twice[channel] - absorption * absorption * clear[channel]) < .006f,
                "Colored glass did not apply the expected per-channel Beer attenuation");
        }

        // A tilted normal directs a finite-thickness slab to the red half.
        // A thin sheet, even with the same tint, reads the blue center pixel.
        std::array<Pixel,size*size> stripes{};
        for (size_t i = 0; i < stripes.size(); ++i)
            stripes[i] = i % size < size / 2 ? Pixel{1,0,0,1} : Pixel{0,0,1,1};
        const auto background = image(VK_FORMAT_R32G32B32A32_SFLOAT);
        gpu.Upload(background.image, size, 1, stripes.data(), sizeof(stripes));
        bind(backgroundSet, 0, background.view, sampler);
        bind(materialSet, 4, texture({.9f,.5f,.8f,1}), sampler);
        volume.thickness = 0;
        const auto sheet = drawGlass();
        volume.thickness = 1;
        volume.attenuationDistance = 0;
        const auto slab = drawGlass();
        Require(sheet[2] > .85f && sheet[0] < .02f && slab[0] > .85f && slab[2] < .02f,
            "Thin sheet should preserve background UV while the tilted slab refracts");
        std::cout << "PASS glass Fresnel transmission " << clear[0] << ", red through 1x and 2x medium "
            << filtered[0] << " and " << twice[0] << ", thin sheet and volume refraction\n";
    }
    std::vector<EngineMaterial> materials(2);materials[0].alphaBlend=true;
    std::vector<EngineMesh> meshes(1);meshes[0].localAabbMin={-1,-1,1};meshes[0].localAabbMax={1,1,3};
    RenderBatch near{},far{},opaque{};near.meshIndex=far.meshIndex=opaque.meshIndex=0;near.materialIndex=far.materialIndex=0;opaque.materialIndex=1;
    near.transform=glm::translate(glm::mat4(1),glm::vec3(0,0,-3));far.transform=glm::translate(glm::mat4(1),glm::vec3(0,0,-7));opaque.transform=glm::mat4(1);
    const std::vector<RenderBatch> rigid{near,opaque},skinned{far};
    const auto sorted=engine::SortTransparency(rigid,skinned,materials,meshes,glm::mat4(1));
    Require(sorted.size()==2&&sorted[0].skinned&&sorted[0].batch==&skinned[0]&&sorted[1].batch==&rigid[0],"Rigid and skinned transparency were not sorted together");
    std::cout<<"PASS HDR premultiplied transparency, Bloom classification, opaque occlusion, unchanged depth, reactive coverage and mixed rigid/skinned sorting\n";
    return skyLitWall;
}
void TestHdrEffects(Gpu& gpu) {
    const auto device=gpu.context.device;
    constexpr uint32_t size=4;
    auto texture=[&](Pixel color){auto& i=gpu.Image(1,VK_FORMAT_R32G32B32A32_SFLOAT);Image image{i.image,i.view};gpu.Upload(i.image,1,1,&color,sizeof(color));return image;};
    const auto scene=texture({4,2,1,.5f}),reflection=texture({.5f,-.25f,.25f,.9f}),ao=texture({.5f,0,0,0}),sceneMask=texture({1,0,0,1});
    auto& target=gpu.Image(size,VK_FORMAT_R16G16B16A16_SFLOAT);const Image output{target.image,target.view};
    VkDescriptorSetLayoutBinding bindings[4]{};
    for(uint32_t i=0;i<4;++i)bindings[i]={i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setInfo.bindingCount=4;setInfo.pBindings=bindings;
    VkDescriptorSetLayout rawSetLayout{};VK_CHECK(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&rawSetLayout));labut2::DescriptorSetLayout setLayout(device,rawSetLayout);
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(float)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layoutInfo.setLayoutCount=1;layoutInfo.pSetLayouts=&rawSetLayout;layoutInfo.pushConstantRangeCount=1;layoutInfo.pPushConstantRanges=&push;
    VkPipelineLayout rawLayout{};VK_CHECK(vkCreatePipelineLayout(device,&layoutInfo,nullptr,&rawLayout));labut2::PipelineLayout layout(device,rawLayout);
    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,4};VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};poolInfo.maxSets=1;poolInfo.poolSizeCount=1;poolInfo.pPoolSizes=&poolSize;
    VkDescriptorPool rawPool{};VK_CHECK(vkCreateDescriptorPool(device,&poolInfo,nullptr,&rawPool));labut2::DescriptorPool pool(device,rawPool);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=rawPool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&rawSetLayout;
    VkDescriptorSet set{};VK_CHECK(vkAllocateDescriptorSets(device,&allocate,&set));
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};samplerInfo.minFilter=samplerInfo.magFilter=VK_FILTER_NEAREST;
    samplerInfo.addressModeU=samplerInfo.addressModeV=samplerInfo.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler rawSampler{};VK_CHECK(vkCreateSampler(device,&samplerInfo,nullptr,&rawSampler));labut2::Sampler sampler(device,rawSampler);
    const Image images[]{scene,reflection,ao,sceneMask};
    for(uint32_t i=0;i<4;++i){VkDescriptorImageInfo image{rawSampler,images[i].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=set;write.dstBinding=i;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&image;vkUpdateDescriptorSets(device,1,&write,0,nullptr);}
    auto effects=gpu.Pipeline(rawLayout,false,false,false,false,false,false,false,"scene_effects.frag.spv");
    auto seed=gpu.Pipeline(rawLayout,false,false,false,false,false,false,false,"temporal_reactive.frag.spv");
    auto draw=[&](VkPipeline pipeline,float parameter){
        gpu.Begin();gpu.Barrier(output.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};attachment.imageView=output.view;attachment.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;attachment.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};info.renderArea.extent={size,size};info.layerCount=info.colorAttachmentCount=1;info.pColorAttachments=&attachment;
        vkCmdBeginRendering(gpu.command,&info);const VkViewport viewport{0,0,float(size),float(size),0,1};const VkRect2D scissor{{0,0},{size,size}};
        vkCmdSetViewport(gpu.command,0,1,&viewport);vkCmdSetScissor(gpu.command,0,1,&scissor);vkCmdBindPipeline(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        vkCmdBindDescriptorSets(gpu.command,VK_PIPELINE_BIND_POINT_GRAPHICS,rawLayout,0,1,&set,0,nullptr);vkCmdPushConstants(gpu.command,rawLayout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(float),&parameter);
        vkCmdDraw(gpu.command,3,1,0,0);vkCmdEndRendering(gpu.command);gpu.Submit();
        return gpu.Read(output.image,size,0,1,1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)[0];
    };
    auto check=[&](Pixel actual,Pixel expected,const char* what){for(int c=0;c<4;++c)Require(std::abs(actual[c]-expected[c])<.004f,what);};
    check(draw(effects.handle,1),{2.25f,.875f,.625f,.5f},"SSR correction changed diffuse coverage or lost the signed specular term");
    const Pixel portalMask{0,0,0,2};gpu.Upload(sceneMask.image,1,1,&portalMask,sizeof(portalMask));
    check(draw(effects.handle,1),{4,2,1,.5f},"Main-camera SSR/SSAO contaminated Portal radiance");
    Require(draw(seed.handle,0)[0]==1,"Portal coverage did not seed the reactive mask");
    const Pixel opaqueMask{1,0,0,1};gpu.Upload(sceneMask.image,1,1,&opaqueMask,sizeof(opaqueMask));
    Require(draw(seed.handle,0)[0]==0&&draw(seed.handle,1)[0]==1,"Reactive seed did not distinguish normal coverage and forced invalidation");
    std::cout<<"PASS HDR SSR/SSAO composition, Portal exclusion and reactive seed from scene-mask alpha\n";
}

void TestVolumetricLighting(Gpu& gpu) {
    constexpr float directionalMask = float(1u << 23u);
    constexpr uint32_t size = 7, half = (size + 1) / 2;
    constexpr size_t center = 3 * size + 3, centerRay = half + 1;
    constexpr VkFormat hdr = VK_FORMAT_R16G16B16A16_SFLOAT;
    const auto device = gpu.context.device;
    struct Parameters {
        glm::mat4 inverseViewProjection{1.0f};
        glm::vec4 cameraPosition{0, 0, 0, 1};
        glm::vec4 medium{.1f, 1.25f, 0, 6};
        glm::vec4 controls{16, 0, directionalMask, 0};
        glm::vec4 restrictionCenterAndRadius{};
    } parameters;
    static_assert(sizeof(Parameters) == 128);
    parameters.inverseViewProjection[2][2] = -8.0f;

    auto image = [&](uint32_t extent, VkFormat format, uint32_t layers = 1u) {
        const auto& target = gpu.Image(extent, format, layers);
        return Image{target.image, target.view};
    };
    const auto depth = image(size, VK_FORMAT_D32_SFLOAT);
    const auto shadow = image(1, VK_FORMAT_D32_SFLOAT, 4);
    const auto sceneColor = image(size, VK_FORMAT_R32G32B32A32_SFLOAT);
    const auto volume = image(half, hdr);
    const auto composed = image(size, hdr);
    std::array<float, size * size> depths;
    depths.fill(.5f);
    depths.back() = 1.0f;
    gpu.Upload(depth.image, size, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    const std::array litDepths{1.0f, 1.0f, 1.0f, 1.0f};
    gpu.Upload(shadow.image, 1, 4, litDepths.data(), sizeof(litDepths), VK_IMAGE_ASPECT_DEPTH_BIT);
    const Pixel surface{2, 1, .5f, .25f};
    std::array<Pixel, size * size> colors;
    colors.fill(surface);
    gpu.Upload(sceneColor.image, size, 1, colors.data(), sizeof(colors));

    Scene scene;
    scene.cameraPos = parameters.cameraPosition;
    scene.projCam = glm::inverse(parameters.inverseViewProjection);
    scene.lightPos = {0, 0, -1, 0};
    scene.lightColor = {2, 1, .5f, 3};
    scene.cascadeSplits = {2, 4, 8, 0};
    for (auto& cascade : scene.lightVP) cascade[2][2] = -.125f;
    const auto& uniform = gpu.Buffer(sizeof(scene), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &scene);
    const auto ubo = uniform.buffer;
    const auto uniformAllocation = uniform.allocation;
    const auto updateScene = [&] {
        void* mapped{};
        VK_CHECK(vmaMapMemory(gpu.allocator.allocator, uniformAllocation, &mapped));
        std::memcpy(mapped, &scene, sizeof(scene));
        VK_CHECK(vmaFlushAllocation(gpu.allocator.allocator, uniformAllocation, 0, sizeof(scene)));
        vmaUnmapMemory(gpu.allocator.allocator, uniformAllocation);
    };
    const auto sceneLayout = TestSetLayout(device, {1}, true);
    const auto inputLayout = TestSetLayout(device, {0, 1, 2});
    const std::array setLayouts{sceneLayout.handle, inputLayout.handle};
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(parameters)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = uint32_t(setLayouts.size()); layoutInfo.pSetLayouts = setLayouts.data();
    layoutInfo.pushConstantRangeCount = 1; layoutInfo.pPushConstantRanges = &push;
    VkPipelineLayout rawLayout{};
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rawLayout));
    labut2::PipelineLayout layout(device, rawLayout);
    const VkDescriptorPoolSize poolSizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = poolInfo.poolSizeCount = 2; poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool rawPool{};
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &rawPool));
    labut2::DescriptorPool pool(device, rawPool);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = rawPool;
    allocate.descriptorSetCount = uint32_t(setLayouts.size());
    allocate.pSetLayouts = setLayouts.data();
    std::array<VkDescriptorSet, 2> sets{};
    VK_CHECK(vkAllocateDescriptorSets(device, &allocate, sets.data()));
    const VkDescriptorBufferInfo sceneInfo{ubo, 0, sizeof(scene)};
    VkWriteDescriptorSet sceneWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    sceneWrite.dstSet = sets[0]; sceneWrite.descriptorCount = 1;
    sceneWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; sceneWrite.pBufferInfo = &sceneInfo;
    vkUpdateDescriptorSets(device, 1, &sceneWrite, 0, nullptr);

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler rawSampler{};
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawSampler));
    labut2::Sampler sampler(device, rawSampler);
    samplerInfo.compareEnable = VK_TRUE; samplerInfo.compareOp = VK_COMPARE_OP_LESS;
    VkSampler rawComparison{};
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawComparison));
    labut2::Sampler comparison(device, rawComparison);
    auto bind = [&](VkDescriptorSet set, uint32_t binding, Image texture, VkSampler textureSampler) {
        const VkDescriptorImageInfo imageInfo{textureSampler, texture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set; write.dstBinding = binding; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    };
    bind(sets[0], 1, shadow, rawComparison);
    bind(sets[1], 0, depth, rawSampler);
    bind(sets[1], 1, sceneColor, rawSampler);
    bind(sets[1], 2, volume, rawSampler);
    const auto integral = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false, "volumetric_integrate.frag.spv");
    const auto composite = gpu.Pipeline(rawLayout, false, false, false, false, false, false, false, "volumetric_composite.frag.spv");
    auto integrate = [&]() {
        DrawFullscreen(gpu, integral.handle, half, {volume}, rawLayout, sets, &parameters, sizeof(parameters));
        return gpu.Read(volume.image, half);
    };
    auto compose = [&]() {
        DrawFullscreen(gpu, composite.handle, size, {composed}, rawLayout, sets, &parameters, sizeof(parameters));
        return gpu.Read(composed.image, size);
    };
    const auto checkPixel = [](const Pixel& actual, const Pixel& expected, const char* message) {
        for (uint32_t c = 0; c < 4; ++c)
            Require(std::abs(actual[c] - expected[c]) < .003f, message);
    };
    constexpr float isotropicPhase = 1.0f / 12.56637061f;
    const float surfaceT = std::exp(-parameters.medium.x * 4.0f);
    const float skyT = std::exp(-parameters.medium.x * parameters.medium.w);
    const float redLight = scene.lightColor.r * scene.lightColor.a * parameters.medium.y * isotropicPhase;
    const float surfaceS = (1.0f - surfaceT) * redLight;
    const float skyS = (1.0f - skyT) * redLight;
    const auto litVolume = integrate();
    checkPixel(litVolume[centerRay], {surfaceS, surfaceS * .5f, surfaceS * .25f, 4},
        "Volumetric resolve lost exact segment integration or the surface ray distance");
    checkPixel(litVolume.back(), {skyS, skyS * .5f, skyS * .25f, parameters.medium.w},
        "Volumetric sky ray exceeded its maximum distance at the odd render edge");
    const auto coveredColor = [&](float transmittance, float scattering, float coverage) -> Pixel {
        return {surface[0] * transmittance + scattering * coverage,
            surface[1] * transmittance + scattering * .5f * coverage,
            surface[2] * transmittance + scattering * .25f * coverage, surface[3]};
    };
    const auto game = compose();
    checkPixel(game[center], coveredColor(surfaceT, surfaceS, 1), "Volumetric HDR composition needs exact scene*T+S and original alpha");
    checkPixel(game.back(), coveredColor(skyT, skyS, 1), "Volumetric sky composition does not respect the ray limit");

    parameters.controls.y = 1;
    colors[center - 1][3] = 0;
    gpu.Upload(sceneColor.image, size, 1, colors.data(), sizeof(colors));
    const auto editor = compose();
    checkPixel(editor[center], coveredColor(surfaceT, surfaceS, surface[3]), "Fog scattering must respect premultiplied editor coverage");
    checkPixel(editor[center - 1], colors[center - 1], "Volumetric composition overwrote blank editor paper");

    const std::array darkDepths{0.0f, 0.0f, 0.0f, 0.0f};
    gpu.Upload(shadow.image, 1, 4, darkDepths.data(), sizeof(darkDepths), VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto occluded = integrate();
    checkPixel(occluded[centerRay], {0, 0, 0, 4}, "Fully shadowed CSM should remove scattering while keeping the ray distance");
    checkPixel(compose()[center], coveredColor(surfaceT, 0, surface[3]), "Volumetric shadows should retain Beer-Lambert extinction");

    gpu.Upload(shadow.image, 1, 4, litDepths.data(), sizeof(litDepths), VK_IMAGE_ASPECT_DEPTH_BIT);
    depths.fill(1.0f);
    depths[center - 1] = .5f;
    gpu.Upload(depth.image, size, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    colors[center - 1] = surface;
    gpu.Upload(sceneColor.image, size, 1, colors.data(), sizeof(colors));
    parameters.controls.y = 0;
    integrate();
    const auto edge = compose();
    const float edgeDistance = glm::length(glm::vec2(2.0f / float(size), 4.0f));
    checkPixel(edge[center - 1], coveredColor(std::exp(-parameters.medium.x * edgeDistance), 0, 1),
        "Depth-aware fog resolve borrowed distant scattering across a thin foreground surface");
    checkPixel(edge[center], coveredColor(skyT, skyS, 1), "Depth-aware fog resolve lost the adjacent lit sky");
    std::cout << "PASS volumetric Beer-Lambert extinction, directional CSM scattering, capped sky, editor coverage and depth-aware resolve\n";

    depths.fill(.5f);
    gpu.Upload(depth.image, size, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    parameters.controls = {8, 0, directionalMask, 4};
    scene.clip = {0, 0, -1, -2};
    updateScene();
    // The first quarter-resolution sample lands at full pixel (2,2).
    // The opaque hit is at z=-4 and only the part beyond z=-2 belongs to this view.
    const float portalDistance = .5f * glm::length(glm::vec3(2.0f / float(size), 2.0f / float(size), 4));
    const float portalScatter = (1.0f - std::exp(-parameters.medium.x * portalDistance)) * redLight;
    checkPixel(integrate().front(), {portalScatter, portalScatter * .5f, portalScatter * .25f, portalDistance},
        "Portal fog integrated through the virtual camera-to-exit segment");
    scene.clip.w = -5;
    updateScene();
    checkPixel(integrate().front(), {0, 0, 0, 0}, "Portal fog leaked through depth on the clipped side of the plane");
    scene.clip = {};
    parameters.controls = {16, 0, 0, 0};
    updateScene();
    std::cout << "PASS quarter-resolution portal volume starts at the exit plane and respects opaque depth\n";

    depths.fill(.5f);
    gpu.Upload(depth.image, size, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto sunDirection = scene.lightPos, sunColor = scene.lightColor;
    scene.lightPos = scene.lightColor = glm::vec4(0);
    scene.lightCount = 2;
    // Spotlight at scene light index 1 to exercise routing through the mask.
    auto* const spot = &scene.lights[4];
    spot[0] = {0, 0, 1, 2};
    spot[1] = {.25f, .5f, 1, 20};
    spot[2] = {0, 0, -1, 6};
    spot[3] = {glm::cos(glm::radians(15.f)), glm::cos(glm::radians(25.f)), 1, 2};
    updateScene();
    checkPixel(integrate()[centerRay], {0, 0, 0, 4}, "A spotlight outside the active mask should not scatter");
    parameters.controls.z = 2;
    const auto spotOnly = integrate()[centerRay];
    Require(spotOnly[2] > .05f, "A spotlight-only scene must produce in-cone scattering");
    checkPixel(spotOnly, {spotOnly[2] * .25f, spotOnly[2] * .5f, spotOnly[2], 4},
        "Spotlight scattering must retain the light color and the surface ray guide");
    checkPixel(compose()[center], {surface[0] * surfaceT + spotOnly[0], surface[1] * surfaceT + spotOnly[1],
        surface[2] * surfaceT + spotOnly[2], surface[3]}, "Volumetric composite lost the spotlight contribution");

    std::copy_n(spot, 4, &scene.lights[8]);
    scene.lights[11].w = 0;
    scene.lightCount = 3;
    updateScene();
    parameters.controls.z = 6;
    checkPixel(integrate()[centerRay], {2 * spotOnly[0], 2 * spotOnly[1], 2 * spotOnly[2], 4},
        "Multiple masked spotlights must accumulate");
    parameters.controls.z = 2;
    scene.lightCount = 2;
    spot[2] = {1, 0, 0, 6};
    updateScene();
    checkPixel(integrate()[centerRay], {0, 0, 0, 4}, "Spotlight scattered outside its cone");
    spot[2] = {0, 0, -1, .5f};
    updateScene();
    checkPixel(integrate()[centerRay], {0, 0, 0, 4}, "Spotlight scattered beyond its range");
    spot[2].w = 6;
    updateScene();
    const std::array blockedSpotDepths{1.0f, 1.0f, 1.0f, 0.0f};
    gpu.Upload(shadow.image, 1, 4, blockedSpotDepths.data(), sizeof(blockedSpotDepths), VK_IMAGE_ASPECT_DEPTH_BIT);
    checkPixel(integrate()[centerRay], {0, 0, 0, 4}, "Spotlight shadow owner ignored depth-array layer 3");
    spot[3].w = 0;
    updateScene();
    checkPixel(integrate()[centerRay], spotOnly, "A spotlight sampled another light's shadow layer");
    scene.lightPos = sunDirection;
    scene.lightColor = sunColor;
    parameters.controls.z = directionalMask + 2;
    updateScene();
    checkPixel(integrate()[centerRay], {spotOnly[0] + surfaceS, spotOnly[1] + surfaceS * .5f,
        spotOnly[2] + surfaceS * .25f, 4}, "Spotlight and directional scattering must accumulate");

    // The far ray crosses this narrow cone in only .035 world units. It must
    // survive even when ordinary full-ray step intervals are much larger.
    parameters.controls.z = 2;
    scene.lightPos = scene.lightColor = glm::vec4(0);
    spot[0] = {1, 0, -2.17f, 2};
    spot[1].w = 150;
    spot[2] = {-1, 0, 0, 3};
    spot[3] = {glm::cos(glm::radians(.5f)), glm::cos(glm::radians(1.f)), 1, 0};
    updateScene();
    parameters.medium.w = 40;
    depths[center] = 1;
    gpu.Upload(depth.image, size, 1, depths.data(), sizeof(depths), VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto narrow = integrate()[centerRay];
    Require(std::isfinite(narrow[2]) && narrow[2] > .004f && narrow[3] == 40,
        "A narrow spotlight crossing was missed along a long view ray");
    std::cout << "PASS volumetric spot-only light, cone and range clipping, narrow beams, layer 3 shadows and additive sunlight\n";
}
}
void TestSsgi(Gpu& gpu, const Pixel& skyLitWall) {
    constexpr uint32_t size = 64, half = size / 2;
    const auto device = gpu.context.device;
    const auto projection = glm::orthoRH_ZO(-2.f, 2.f, -2.f, 2.f, .1f, 15.f);
    struct alignas(16) Parameters {
        glm::mat4 projection;
        glm::vec4 axes[3];
        float radius, strength;
        uint32_t frame, flags;
    } parameters{projection, {{1,0,0,0}, {0,1,0,0}, {0,0,1,0}}, 3.f, 1.f, 7, 4};
    static_assert(sizeof(Parameters) == 128);

    auto image = [&](uint32_t extent, VkFormat format) {
        auto& value = gpu.Image(extent, format);
        return Image{value.image, value.view};
    };
    const auto format = VK_FORMAT_R16G16B16A16_SFLOAT;
    const auto depth = image(size, VK_FORMAT_D32_SFLOAT);
    auto texture = [&](Pixel clear) {
        const auto target = image(size, VK_FORMAT_R32G32B32A32_SFLOAT);
        const std::vector<Pixel> pixels(size * size, clear);
        gpu.Upload(target.image, size, 1, pixels.data(), pixels.size() * sizeof(Pixel));
        return target;
    };
    const auto normal = texture({0,0,1,1});
    const auto bright = texture({0,0,0,1});
    const auto source = texture({0,0,0,1});
    const auto motion = texture({0,0,4,1});
    const auto albedo = texture({.8f,.8f,.8f,1});
    const auto metal = texture({0,0,0,0});
    const auto scene = texture({1.5f,1.5f,1.5f,1});
    const auto ssr = texture({0,0,0,0});
    const auto ao = texture({.5f,0,0,0});
    const auto material = texture({.75f,1,1,1});
    const auto raw = image(half, format);
    const auto history = image(half, format);
    const auto guide = image(half, format);
    const auto filtered = image(half, format);
    const auto output = image(size, format);

    std::vector<float> depths(size * size);
    std::vector<Pixel> normals(size * size), emission(size * size), portal(size * size, Pixel{0,0,0,1});
    for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 0; x < size; ++x) {
        const bool emitter = x >= half;
        const float positionX = (float(x) + .5f) * 4.f / size - 2.f;
        const float z = emitter ? 4.f - 1.5f * positionX : 4.f;
        const auto clip = projection * glm::vec4(0,0,-z,1);
        const uint32_t pixel = y * size + x;
        depths[pixel] = clip.z / clip.w;
        normals[pixel] = emitter ? Pixel{-.83205f,0,.55470f,1} : Pixel{0,0,1,1};
        emission[pixel] = emitter ? Pixel{6,.2f,0,1} : Pixel{0,0,0,1};
        if (emitter) portal[pixel][3] = 2.f;
    }
    const auto flatDepths = depths;
    const auto flatNormals = normals;
    const auto flatEmission = emission;
    gpu.Upload(depth.image, size, 1, depths.data(), depths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Upload(normal.image, size, 1, normals.data(), normals.size() * sizeof(Pixel));
    gpu.Upload(source.image, size, 1, emission.data(), emission.size() * sizeof(Pixel));

    std::array<VkDescriptorSetLayoutBinding, 15> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = uint32_t(bindings.size());
    setInfo.pBindings = bindings.data();
    VkDescriptorSetLayout rawSetLayout{};
    VK_CHECK(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &rawSetLayout));
    labut2::DescriptorSetLayout setLayout(device, rawSetLayout);

    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(parameters)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &rawSetLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    VkPipelineLayout rawLayout{};
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rawLayout));
    labut2::PipelineLayout layout(device, rawLayout);

    const VkDescriptorPoolSize poolSizes[]{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(bindings.size()) + 1},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 2;
    poolInfo.poolSizeCount = uint32_t(std::size(poolSizes));
    poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool rawPool{};
    VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &rawPool));
    labut2::DescriptorPool pool(device, rawPool);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = rawPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &rawSetLayout;
    VkDescriptorSet set{};
    VK_CHECK(vkAllocateDescriptorSets(device, &allocate, &set));
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler rawSampler{};
    VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &rawSampler));
    labut2::Sampler sampler(device, rawSampler);

    auto bindImage = [&](VkDescriptorSet descriptor, uint32_t binding, const Image& input) {
        const VkDescriptorImageInfo info{rawSampler, input.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = descriptor;
        write.dstBinding = binding;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    };
    auto bind = [&](uint32_t binding, const Image& input) { bindImage(set, binding, input); };
    const auto previousSignal = image(half, VK_FORMAT_R32G32B32A32_SFLOAT);
    const auto previousGuide = image(half, VK_FORMAT_R32G32B32A32_SFLOAT);
    const std::vector<Pixel> prior(half * half, Pixel{1,.05f,0,.6f});
    std::vector<Pixel> priorGeometry(half * half, Pixel{0,0,1,8});
    gpu.Upload(previousSignal.image, half, 1, prior.data(), prior.size() * sizeof(Pixel));
    gpu.Upload(previousGuide.image, half, 1, priorGeometry.data(), priorGeometry.size() * sizeof(Pixel));

    const std::array images{depth, normal, bright, source, raw, motion, previousSignal, previousGuide,
        filtered, albedo, metal, scene, ssr, ao, material};
    for (uint32_t i = 0; i < images.size(); ++i) bind(i, images[i]);
    auto pipeline = [&](const char* shader, uint32_t outputs = 1) {
        return gpu.Pipeline(rawLayout, false, false, false, false, false, false, false,
            shader, nullptr, VK_FORMAT_UNDEFINED, 15, outputs);
    };
    auto trace = pipeline("ssgi_trace.frag.spv");
    auto temporal = pipeline("ssgi_temporal.frag.spv", 2);
    auto spatial = pipeline("ssgi_spatial.frag.spv");
    // The SSGI composite samples the same diffuse cube as the PBR scene.
    auto giSceneLayout = TestSetLayout(device, {3}, true);
    const VkDescriptorSetLayout giLayouts[]{giSceneLayout.handle, rawSetLayout};
    layoutInfo.setLayoutCount = 2;
    layoutInfo.pSetLayouts = giLayouts;
    VkPipelineLayout giLayout{};
    VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &giLayout));
    labut2::PipelineLayout giLayoutOwner(device, giLayout);
    VkDescriptorSet giScene{};
    allocate.pSetLayouts = giLayouts;
    VK_CHECK(vkAllocateDescriptorSets(device, &allocate, &giScene));
    Scene giUniform;
    giUniform.iblEnabled = 1;
    auto setSkyWeight = [&](float weight) {
        giUniform.deferredSky = weight;
        const auto& buffer = gpu.Buffer(sizeof(giUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &giUniform);
        const VkDescriptorBufferInfo info{buffer.buffer, 0, sizeof(giUniform)};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = giScene;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    };
    setSkyWeight(1.f);
    auto& giCube = gpu.Image(1, VK_FORMAT_R32G32B32A32_SFLOAT, 6, true);
    std::array<Pixel, 6> giFaces;
    giFaces.fill(Pixel{1,.5f,.25f,1});
    gpu.Upload(giCube.image, 1, 6, giFaces.data(), sizeof(giFaces));
    bindImage(giScene, 3, {giCube.image, giCube.view});
    auto compose = gpu.Pipeline(giLayout, false, false, false, false, false, false, false,
        "ssgi_composite.frag.spv");
    const VkDescriptorSet giSets[]{giScene, set};

    auto draw = [&](VkPipeline pipe, uint32_t extent, std::initializer_list<Image> targets,
        VkPipelineLayout layout = VK_NULL_HANDLE, std::span<const VkDescriptorSet> sets = {},
        const void* pushData = nullptr, uint32_t pushBytes = 0) {
        if (!layout) {
            layout = pipe == compose.handle ? giLayout : rawLayout;
            if (pipe == compose.handle) sets = giSets;
            else sets = {&set, 1};
            pushData = &parameters;
            pushBytes = sizeof(parameters);
        }
        DrawFullscreen(gpu, pipe, extent, targets, layout, sets, pushData, pushBytes);
    };
    draw(trace.handle, half, {raw});
    const auto hits = gpu.Read(raw.image, half);
    Require(std::any_of(hits.begin(), hits.end(), [](const auto& pixel) { return pixel[0] > .5f && pixel[3] > .05f; }),
        "SSGI rays did not see the emissive surface");

    parameters.flags = 5;
    draw(temporal.handle, half, {history, guide});
    const auto rejected = gpu.Read(history.image, half);
    Require(hits == rejected, "SSGI accepted a mismatching previous depth");
    std::fill(priorGeometry.begin(), priorGeometry.end(), Pixel{0,0,1,4});
    gpu.Upload(previousGuide.image, half, 1, priorGeometry.data(), priorGeometry.size() * sizeof(Pixel));
    draw(temporal.handle, half, {history, guide});
    const auto accumulated = gpu.Read(history.image, half);
    Require(accumulated != hits, "SSGI did not accumulate valid history");

    auto finish = [&]() {
        bind(6, history);
        bind(7, guide);
        draw(spatial.handle, half, {filtered});
        draw(compose.handle, size, {output});
        return gpu.Read(output.image, size);
    };
    auto result = finish();
    float peak = 0.f;
    for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 0; x < half; ++x) {
        const auto& pixel = result[y * size + x];
        Require(std::isfinite(pixel[0]) && pixel[3] == 1.f && pixel[2] == 0.f,
            "SSGI lost HDR signal, source chroma or surface alpha");
        peak = std::max(peak, pixel[0]);
    }
    Require(peak > .5f, "SSGI did not transfer emissive light to the receiver");
    // Hold the sky constant and vary only the angular coverage stored in
    // history. Confidence must not darken the sky once adaptive tracing starts.
    {
        const auto saved = parameters;
        parameters.flags = (1u << 31) | 16u | 4u;
        parameters.frame = 2;
        parameters.axes[0].w = 1.f;
        const auto skyAt = [&](float alpha) {
            const std::vector<Pixel> signal(half * half, Pixel{2, 1, 0, alpha});
            gpu.Upload(previousSignal.image, half, 1, signal.data(), signal.size() * sizeof(Pixel));
            bind(6, previousSignal);
            draw(spatial.handle, half, {filtered});
            draw(compose.handle, size, {output});
            return gpu.Read(output.image, size)[size + 1];
        };
        const auto open = skyAt(0.f);
        const auto partial = skyAt(8.5f); // Full trust, half the hemisphere blocked.
        const auto closed = skyAt(1.f);
        Require(std::abs(open[0] - 0.8f * .96f * .75f) < .002f &&
            std::abs(partial[0] - open[0] * 0.5f) < .002f && std::abs(partial[1] - partial[0] * 0.5f) < .002f &&
            closed[0] == 0.f, "SSGI sky did not preserve diffuse response, irradiance color and angular coverage");
        setSkyWeight(.5f);
        const auto skyOnly = skyAt(8.5f);
        parameters.flags &= ~4u;
        parameters.frame = 0;
        parameters.strength = 0.f;
        const auto mixed = skyAt(8.5f);
        parameters.axes[0].w = 0.f;
        const auto legacyShare = skyAt(8.5f);
        // Half legacy plus half of the half-visible sky, followed by 0.5 SSAO.
        Require(std::abs(skyOnly[0] - .25f * open[0]) < .002f &&
            std::abs(mixed[0] - (1.5f + .75f * open[0]) * .5f) < .002f &&
            std::abs(legacyShare[0] - (1.5f + .5f * open[0]) * .5f) < .002f,
            "SSGI sky blend double-counted diffuse IBL or scaled the legacy share");
        setSkyWeight(1.f);
        gpu.Upload(previousSignal.image, half, 1, prior.data(), prior.size() * sizeof(Pixel));
        parameters = saved;
        finish();
        std::cout << "PASS SSGI sky visibility independent of adaptive confidence, partial takeover and SSAO\n";
    }
    // Red F0 = .25 (6.25 times the legacy .04), with the same incident light.
    bind(14, texture({.75f,6.25f,0,0}));
    draw(compose.handle, size, {output});
    const auto tintedReceiver = gpu.Read(output.image, size);
    for (size_t i = 0; i < result.size(); ++i)
        Require(std::abs(tintedReceiver[i][0] - result[i][0] * .75f / .96f) < .002f,
            "GI composite ignored the receiver dielectric tint");
    bind(14, material);
    const std::vector<Pixel> metalPixels(size * size, Pixel{0,0,0,1});
    gpu.Upload(metal.image, size, 1, metalPixels.data(), metalPixels.size() * sizeof(Pixel));
    draw(compose.handle, size, {output});
    const auto metalResult = gpu.Read(output.image, size);
    Require(std::all_of(metalResult.begin(), metalResult.end(), [](const auto& pixel) { return pixel[0] == 0.f; }),
        "SSGI added a diffuse bounce to a fully metallic receiver");

    // In both extended formats albedo already includes the diffuse energy
    // budget. Emissive.a is a packed response/profile, not metalness.
    for (const float tag : {-1.25f, -.05f}) {
        bind(14, texture({tag,.2f,.3f,.1f}));
        draw(compose.handle, size, {output});
        const auto layered = gpu.Read(output.image, size);
        for (size_t i = 0; i < result.size(); ++i)
            Require(std::abs(layered[i][0] * .96f - result[i][0]) < .002f,
                "Layered GI receiver lost its precomputed diffuse response");
    }
    bind(14, material);
    std::cout << "PASS layered and subsurface receivers use the precomputed GI response\n";

    gpu.Upload(bright.image, size, 1, portal.data(), portal.size() * sizeof(Pixel));
    parameters.flags = 0;
    draw(trace.handle, half, {raw});
    const auto portalHits = gpu.Read(raw.image, half);
    Require(std::all_of(portalHits.begin(), portalHits.end(), [](const auto& pixel) { return pixel[0] == 0.f; }),
        "SSGI used Portal radiance as an emitter");
    bind(6, previousSignal);
    bind(7, previousGuide);
    draw(temporal.handle, half, {history, guide});
    result = finish();
    Require(result[0][0] == .75f && result[half][0] == 1.5f,
        "SSGI miss changed legacy SSAO or Portal color");
    std::cout << "PASS SSGI emissive bounce, chroma, temporal depth rejection, accumulation, metal, Portal isolation and SSAO on a miss; peak red="
              << peak << '\n';

    // Camera looking along a wall from slightly above the floor, as in the
    // Game viewport. Seed a nonzero SSR image to catch feedback into the GI source.
    parameters.projection = glm::perspectiveRH_ZO(glm::radians(65.f), 1.f, .1f, 50.f);
    parameters.projection[1][1] *= -1;
    parameters.radius = 4.7f;
    const glm::vec3 eye(-2.2f, 1.4f, 4.5f);
    const auto view = glm::lookAt(eye, glm::vec3(-.7f, .45f, 0), glm::vec3(0,1,0));
    for (int i = 0; i < 3; ++i) parameters.axes[i] = view[i];
    std::vector<Pixel> clearMask(size * size, Pixel{0,0,0,1});
    std::vector<Pixel> surfaceMetal(size * size, Pixel{0,0,0,0});
    std::vector<Pixel> reflectance(size * size, Pixel{.125f,.0625f,.03125f,.25f});
    std::vector<float> wallDistance(size * size, -1.f);
    auto uploadWallAndFloor = [&](float roughness) {
        const auto viewProjection = parameters.projection * view;
        const auto inverse = glm::inverse(viewProjection);
        for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 0; x < size; ++x) {
            const uint32_t pixel = y * size + x;
            const glm::vec2 uv = (glm::vec2(x, y) + .5f) / float(size);
            const glm::vec4 far = inverse * glm::vec4(uv * 2.f - 1.f, 1, 1);
            const glm::vec3 direction = glm::vec3(far) / far.w - eye;
            const float toFloor = direction.y < 0 ? -eye.y / direction.y : 100.f;
            const float toWall = direction.x > 0 ? -eye.x / direction.x : 100.f;
            const bool wall = toWall < toFloor;
            const float hit = std::min(toWall, toFloor);
            const glm::vec3 world = eye + hit * direction;
            const auto clip = viewProjection * glm::vec4(world, 1);
            depths[pixel] = hit < 1.f ? clip.z / clip.w : 1.f;
            normals[pixel] = wall ? Pixel{-1,0,0,roughness} : Pixel{0,1,0,roughness};
            emission[pixel] = wall ? skyLitWall : Pixel{0,0,0,1};
            wallDistance[pixel] = !wall && hit < 1.f ? -world.x : -1.f;
        }
        gpu.Upload(depth.image, size, 1, depths.data(), depths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
        gpu.Upload(normal.image, size, 1, normals.data(), normals.size() * sizeof(Pixel));
    };
    uploadWallAndFloor(1.f);
    gpu.Upload(bright.image, size, 1, clearMask.data(), clearMask.size() * sizeof(Pixel));
    gpu.Upload(metal.image, size, 1, surfaceMetal.data(), surfaceMetal.size() * sizeof(Pixel));
    gpu.Upload(ssr.image, size, 1, reflectance.data(), reflectance.size() * sizeof(Pixel));
    gpu.Upload(source.image, size, 1, emission.data(), emission.size() * sizeof(Pixel));
    bind(6, previousSignal);
    bind(7, previousGuide);
    draw(trace.handle, half, {raw});
    draw(temporal.handle, half, {history, guide});
    const auto active = finish();
    parameters.strength = 0;
    draw(compose.handle, size, {output});
    const auto baseline = gpu.Read(output.image, size);
    parameters.strength = 1;
    parameters.flags = 4;
    draw(compose.handle, size, {output});
    const auto bounce = gpu.Read(output.image, size);
    double near = 0, far = 0;
    size_t nearCount = 0, farCount = 0;
    for (size_t i = 0; i < active.size(); ++i) {
        Require(baseline[i][0] == .75f, "The GI source must include SSAO but exclude the reflection it will seed");
        for (int c = 0; c < 3; ++c)
            Require(std::abs(active[i][c] - baseline[i][c] - bounce[i][c]) < .0015f,
                "The SSGI-only view differs from the contribution added to HDR");
        const float chroma = bounce[i][0] - bounce[i][1];
        if (wallDistance[i] > .15f && wallDistance[i] < .85f) { near += chroma; ++nearCount; }
        if (wallDistance[i] > 2.0f) { far += chroma; ++farCount; }
    }
    Require(nearCount > 20 && farCount > 20, "Perspective fixture needs visible near and far floor bands");
    near /= nearCount;
    far /= farCount;
    std::cout << "Perspective floor chroma, near " << near << ", far " << far << '\n';
    Require(near > .012 && near > far * 2.5, "Sky-lit red wall did not produce a local diffuse color gradient");

    // Preserve the projected geometry while widening the room by scaling its
    // view-space positions. The measured floor band is beyond the old radius.
    constexpr float roomScale = 6.f;
    const auto inverseProjection = glm::inverse(parameters.projection);
    std::vector<float> widerDepths(depths.size(), 1.f);
    for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 0; x < size; ++x) {
        const auto i = y * size + x;
        if (depths[i] >= 1.f) continue;
        const glm::vec2 ndc = (glm::vec2(x, y) + .5f) / float(size) * 2.f - 1.f;
        const glm::vec4 viewPosition = inverseProjection * glm::vec4(ndc, depths[i], 1.f);
        const glm::vec4 projected = parameters.projection *
            glm::vec4(glm::vec3(viewPosition) * (roomScale / viewPosition.w), 1.f);
        widerDepths[i] = std::min(projected.z / projected.w, 1.f);
    }
    gpu.Upload(depth.image, size, 1, widerDepths.data(), widerDepths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
    parameters.flags = 16u << 8;
    auto meanAcrossFloor = [&](float radius) {
        parameters.radius = radius;
        draw(trace.handle, half, {raw});
        const auto signal = gpu.Read(raw.image, half);
        double red = 0.0;
        size_t count = 0;
        for (uint32_t y = 0; y < half; ++y) for (uint32_t x = 0; x < half; ++x) {
            const auto fullPixel = (y * 2 + 1) * size + x * 2 + 1;
            const float distance = roomScale * wallDistance[fullPixel];
            if (distance < 12.5f || distance > 20.f || widerDepths[fullPixel] >= 1.f) continue;
            red += signal[y * half + x][0];
            ++count;
        }
        Require(count > 20, "Wide SSGI fixture lost its measured floor band");
        return red / count;
    };
    const auto oldRadius = meanAcrossFloor(12.f);
    const auto extendedRadius = meanAcrossFloor(32.f);
    Require(oldRadius < .0001f && extendedRadius > .001f,
        "SSGI failed to reach a visible wall beyond the old radius");
    std::cout << "PASS SSGI long-radius floor coverage, radius 12 red=" << oldRadius
              << ", radius 32 red=" << extendedRadius << '\n';
    // Visibility slices should reach the same lit wall in the widened fixture.
    const uint32_t sliceFlags = 8u | (2u << 8u) | (12u << 16u) | (30u << 24u);
    parameters.flags = sliceFlags;
    const double shortSliceRadius = meanAcrossFloor(12.f);
    const double longSliceRadius = meanAcrossFloor(32.f);
    Require(shortSliceRadius < .0001 && longSliceRadius > .001,
        "SSGI visibility slices failed to reach the lit wall within range");

    auto backFacing = normals;
    for (size_t i = 0; i < normals.size(); ++i) {
        if (wallDistance[i] >= 0.f || widerDepths[i] >= 1.f) continue;
        backFacing[i] = {1,0,0,1};
        clearMask[i][3] = 2.f;
    }
    gpu.Upload(normal.image, size, 1, backFacing.data(), backFacing.size() * sizeof(Pixel));
    Require(meanAcrossFloor(32.f) < .0001, "SSGI visibility slices bounced from a backface");
    gpu.Upload(normal.image, size, 1, normals.data(), normals.size() * sizeof(Pixel));
    gpu.Upload(bright.image, size, 1, clearMask.data(), clearMask.size() * sizeof(Pixel));
    Require(meanAcrossFloor(32.f) < .0001, "SSGI visibility slices bounced from a portal");
    std::fill(clearMask.begin(), clearMask.end(), Pixel{0,0,0,1});
    gpu.Upload(bright.image, size, 1, clearMask.data(), clearMask.size() * sizeof(Pixel));
    gpu.Upload(depth.image, size, 1, depths.data(), depths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
    std::cout << "PASS SSGI visibility slices, long-range red=" << longSliceRadius
              << ", backfaces and portals rejected" << '\n';

    // Use the orthographic floor and a sloping emitter. At fixture resolution
    // the perspective floor changes by several percent even across one texel.
    // A flat guide isolates the adaptive history gate from that depth slope.
    constexpr uint32_t adaptiveFlag = 16u;
    const auto perspective = parameters.projection;
    parameters.projection = projection;
    for (int i = 0; i < 3; ++i) parameters.axes[i] = glm::mat4(1)[i];
    parameters.radius = 3.f;
    const auto flatInverse = glm::inverse(projection);
    gpu.Upload(normal.image, size, 1, flatNormals.data(), flatNormals.size() * sizeof(Pixel));
    gpu.Upload(source.image, size, 1, flatEmission.data(), flatEmission.size() * sizeof(Pixel));
    bind(6, previousSignal);
    bind(7, previousGuide);
    auto tracePixels = [&]() {
        draw(trace.handle, half, {raw});
        return gpu.Read(raw.image, half);
    };
    std::vector<Pixel> motionPixels(size * size);
    for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 0; x < size; ++x) {
        const uint32_t index = y * size + x;
        const auto viewPoint = flatInverse * glm::vec4(0, 0, flatDepths[index], 1);
        motionPixels[index] = {0, 0, std::abs(viewPoint.z / viewPoint.w), 1};
    }
    for (uint32_t y = 0; y < half; ++y) for (uint32_t x = 0; x < half; ++x) {
        const uint32_t fullIndex = (2 * y + 1) * size + 2 * x + 1;
        auto& geometry = priorGeometry[y * half + x];
        geometry = flatNormals[fullIndex];
        geometry[3] = motionPixels[fullIndex][2];
    }
    gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));
    gpu.Upload(previousGuide.image, half, 1, priorGeometry.data(), priorGeometry.size() * sizeof(Pixel));
    std::vector<Pixel> confident;
    for (uint32_t method : {16u << 8, sliceFlags}) {
        gpu.Upload(depth.image, size, 1, flatDepths.data(), flatDepths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
        parameters.flags = method;
        const auto fullBudget = tracePixels();
        confident = fullBudget;
        for (auto& pixel : confident) pixel[3] = 1.f;
        gpu.Upload(previousSignal.image, half, 1, confident.data(), confident.size() * sizeof(Pixel));
        parameters.flags = method | adaptiveFlag;
        Require(tracePixels() == fullBudget, "SSGI reduced samples with no valid history");
        parameters.flags |= 1u;
        const auto adaptiveBudget = tracePixels();
        std::vector<size_t> adaptiveReceivers;
        double fullEnergy = 0, adaptiveEnergy = 0;
        for (size_t i = 0; i < fullBudget.size(); ++i) {
            if (i % half < half - 1 && adaptiveBudget[i] != fullBudget[i])
                adaptiveReceivers.push_back(i);
            fullEnergy += fullBudget[i][0];
            adaptiveEnergy += adaptiveBudget[i][0];
        }
        std::cout << (method == sliceFlags ? "Adaptive slice" : "Adaptive ray") << " receivers " << adaptiveReceivers.size() << ", diffuse energy "
                  << fullEnergy << " to " << adaptiveEnergy << '\n';
        Require(!adaptiveReceivers.empty(), "SSGI kept all samples on the flat surface with trusted history");
        Require(fullEnergy > 0 && adaptiveEnergy > fullEnergy * .70 && adaptiveEnergy < fullEnergy * 1.30,
            "SSGI adaptive sampling changed too much of the diffuse contribution");

        auto lowConfidence = confident;
        for (auto& pixel : lowConfidence) pixel[3] = .5f;
        gpu.Upload(previousSignal.image, half, 1, lowConfidence.data(), lowConfidence.size() * sizeof(Pixel));
        Require(tracePixels() == fullBudget, "SSGI reduced samples before its history became confident");
        draw(temporal.handle, half, {history, guide});
        const auto converged = gpu.Read(history.image, half);
        Require(std::any_of(converged.begin(), converged.end(), [](const auto& pixel) { return pixel[3] == .75f; }),
            "SSGI did not accumulate confidence for reprojected lighting");
        gpu.Upload(previousSignal.image, half, 1, confident.data(), confident.size() * sizeof(Pixel));
        for (auto& pixel : motionPixels) pixel[0] = 2.0f / size;
        gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));
        Require(tracePixels() == fullBudget, "SSGI reduced samples on moving geometry");
        for (auto& pixel : motionPixels) { pixel[0] = 0; pixel[2] *= 2; }
        gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));
        Require(tracePixels() == fullBudget, "SSGI reduced samples on a disocclusion");
        draw(temporal.handle, half, {history, guide});
        const auto disoccluded = gpu.Read(history.image, half);
        Require(std::all_of(disoccluded.begin(), disoccluded.end(), [](const auto& pixel) { return pixel[3] == 0.f; }),
            "SSGI retained confidence after a disocclusion");
        for (auto& pixel : motionPixels) pixel[2] *= .5f;
        gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));

        // Punch out an adjacent depth texel between half-resolution receivers.
        // The local edge guard must detect it even when quad derivatives cannot.
        auto edgeDepths = flatDepths;
        for (const auto receiver : adaptiveReceivers) {
            const size_t x = receiver % half, y = receiver / half;
            edgeDepths[(2 * y + 1) * size + 2 * x + 2] = 1.f;
        }
        gpu.Upload(depth.image, size, 1, edgeDepths.data(), edgeDepths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
        const auto adaptiveEdges = tracePixels();
        parameters.flags = method;
        const auto fullEdges = tracePixels();
        for (const auto receiver : adaptiveReceivers)
            Require(adaptiveEdges[receiver] == fullEdges[receiver], "SSGI reduced samples at a depth edge");
    }
    parameters.projection = perspective;
    for (int i = 0; i < 3; ++i) parameters.axes[i] = view[i];
    gpu.Upload(depth.image, size, 1, depths.data(), depths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Upload(source.image, size, 1, emission.data(), emission.size() * sizeof(Pixel));
    std::cout << "PASS adaptive SSGI rays and slice steps, full budget on reset, motion, disocclusion and edges\n";

    const auto makeHierarchy = [&](std::span<const float> sceneDepths, uint32_t extent) {
        constexpr uint32_t levels = 4;
        const uint32_t baseSize = ((extent + 31) / 32) * 8;
        constexpr auto boundsFormat = VK_FORMAT_R32G32_SFLOAT;
        auto image = labut2::create_image_texture2d(gpu.allocator, baseSize, baseSize, boundsFormat);
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image.image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = boundsFormat;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
        VkImageView view{};
        VK_CHECK(vkCreateImageView(device, &viewInfo, nullptr, &view));
        labut2::ImageWithView hierarchy(std::move(image), view);

        // Build a CPU reference for the padded 4, 8, 16 and 32 pixel tiles.
        using Range = std::array<float, 2>;
        std::vector<Range> packed;
        std::array<VkBufferImageCopy, levels> copies{};
        for (uint32_t lod = 0; lod < levels; ++lod) {
            const uint32_t tile = 4u << lod;
            const uint32_t mipSize = baseSize >> lod;
            copies[lod].bufferOffset = packed.size() * sizeof(Range);
            copies[lod].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, lod, 0, 1};
            copies[lod].imageExtent = {mipSize, mipSize, 1};
            for (uint32_t y = 0; y < mipSize; ++y) for (uint32_t x = 0; x < mipSize; ++x) {
                Range range{1, 0};
                for (uint32_t py = 0; py < tile; ++py) for (uint32_t px = 0; px < tile; ++px) {
                    float sample = sceneDepths[std::min(y * tile + py, extent - 1) * extent +
                        std::min(x * tile + px, extent - 1)];
                    range = {std::min(sample, range[0]), std::max(sample, range[1])};
                }
                packed.push_back(range);
            }
        }
        const auto staging = gpu.Buffer(packed.size() * sizeof(Range),
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT, packed.data()).buffer;
        gpu.Begin();
        gpu.Barrier(hierarchy.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels);
        vkCmdCopyBufferToImage(gpu.command, staging, hierarchy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            uint32_t(copies.size()), copies.data());
        gpu.Barrier(hierarchy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, levels);
        gpu.Submit();
        return hierarchy;
    };
    const auto hierarchy = makeHierarchy(depths, size);
    gpu.Upload(normal.image, size, 1, normals.data(), normals.size() * sizeof(Pixel));

    // Exercise the production RC shaders using the same source, receivers and
    // min/max hierarchy as the SSGI and SSR fixtures. The harness uses square
    // images, so pad each 8-direction atlas to its longer (azimuth) dimension.
    const auto rcTrace = pipeline("rc_trace.frag.spv");
    const auto rcResolve = pipeline("rc_resolve.frag.spv");
    constexpr uint32_t rcLevels = 4;
    std::array<Image, rcLevels> atlases{};
    std::array<uint32_t, rcLevels> atlasSize{};
    for (uint32_t level = 0; level < rcLevels; ++level) {
        const uint32_t spacing = 4u << level;
        atlasSize[level] = ((size + spacing - 1) / spacing) * (4u << ((level + 1) / 2));
        atlases[level] = image(atlasSize[level], format);
    }
    auto rc = parameters;
    rc.radius = 4.7f;
    rc.axes[0].w = .5f;
    rc.axes[1].w = .85f;
    rc.axes[2].w = 2.f;
    constexpr uint32_t rcFlags = 32u | (rcLevels << 12) | (8u << 16);
    const auto traceInterval = [&](uint32_t level, const Image& upper) {
        bind(4, upper);
        rc.flags = rcFlags | (level << 8);
        DrawFullscreen(gpu, rcTrace.handle, atlasSize[level], {atlases[level]},
            rawLayout, std::span(&set, 1), &rc, sizeof(rc));
    };
    const auto resolveRc = [&](uint32_t debug, uint32_t level) {
        bind(4, atlases[level]);
        rc.flags = rcFlags | (level << 8) | (debug << 24);
        DrawFullscreen(gpu, rcResolve.handle, half, {raw}, rawLayout, std::span(&set, 1), &rc, sizeof(rc));
        auto signal = gpu.Read(raw.image, half);
        for (const auto& pixel : signal) {
            for (const auto channel : pixel) Require(std::isfinite(channel), "Non-finite RC output");
            Require(pixel[3] >= 0.f && pixel[3] <= 1.f, "RC resolve returned invalid confidence");
        }
        return signal;
    };
    const auto runRc = [&](const Image& ranges) {
        bind(5, ranges); // Single-mip source disables hierarchy skipping.
        for (uint32_t i = rcLevels; i > 0; --i)
            traceInterval(i - 1, i == rcLevels ? source : atlases[i]);
        return resolveRc(0, 0);
    };
    const auto perspectiveRc = runRc(source);
    Require(perspectiveRc == runRc({hierarchy.image, hierarchy.view}),
        "RC hierarchy skipping changed a visible hit or miss");
    const auto firstFrame = rc.frame;
    for (const auto frame : {1u, 2u, 255u, 256u}) {
        rc.frame = frame;
        Require(runRc(source) == perspectiveRc,
            "Stationary RC rays changed with the frame number at the default history weight");
    }
    rc.frame = firstFrame;
    float rcChroma = 0;
    for (uint32_t y = 0; y < half; ++y) for (uint32_t x = 0; x < half; ++x) {
        if (wallDistance[(y * 2 + 1) * size + x * 2 + 1] <= 0.f) continue;
        const auto& radiance = perspectiveRc[y * half + x];
        rcChroma = std::max(rcChroma, radiance[0] - radiance[1]);
    }
    Require(rcChroma > .0001f, "Perspective RC missed the sky-lit red wall");

    rc.projection = projection;
    for (int i = 0; i < 3; ++i) rc.axes[i] = glm::vec4(glm::vec3(glm::mat4(1)[i]), rc.axes[i].w);
    rc.radius = 3.f;
    gpu.Upload(depth.image, size, 1, flatDepths.data(), flatDepths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Upload(normal.image, size, 1, flatNormals.data(), flatNormals.size() * sizeof(Pixel));
    gpu.Upload(source.image, size, 1, flatEmission.data(), flatEmission.size() * sizeof(Pixel));
    const auto receiverPeak = [](const std::vector<Pixel>& signal) {
        float red = 0;
        for (uint32_t y = 0; y < half; ++y) for (uint32_t x = 0; x < half / 2; ++x)
            red = std::max(red, signal[y * half + x][0]);
        return red;
    };
    const auto singleFrame = runRc(source);
    const float rcPeak = receiverPeak(singleFrame);
    Require(rcPeak > .001f, "Orthographic RC missed the sloping emitter");
    rc.axes[1].w = 0.f;
    ++rc.frame;
    Require(runRc(source) == singleFrame, "RC changed its angular samples when history was disabled");
    --rc.frame;
    bind(4, raw);
    bind(5, motion);
    bind(6, previousSignal);
    bind(7, previousGuide);
    rc.flags = rcFlags | 1u;
    const auto temporalRc = [&]() {
        DrawFullscreen(gpu, temporal.handle, half, {history, guide}, rawLayout, std::span(&set, 1), &rc, sizeof(rc));
        return gpu.Read(history.image, half);
    };
    Require(temporalRc() == singleFrame, "RC blended history with zero weight");
    rc.axes[1].w = .85f;
    Require(temporalRc() != singleFrame, "RC failed to blend a valid history");

    // The receiver is flat and the source has no blue. A blue impulse in
    // history should contribute equally under opposite subpixel jitter.
    constexpr size_t impulse = (half / 2) * half + half / 4;
    std::vector<Pixel> blueImpulse(half * half, Pixel{});
    blueImpulse[impulse][2] = 1.f;
    gpu.Upload(previousSignal.image, half, 1, blueImpulse.data(), blueImpulse.size() * sizeof(Pixel));
    auto jitteredRc = [&](float pixels) {
        for (auto& m : motionPixels) m[0] = pixels / size;
        gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));
        return temporalRc();
    };
    const auto positive = jitteredRc(.75f);
    const auto negative = jitteredRc(-.75f);
    Require(positive[impulse][2] > .4f && positive[impulse][2] < .5f &&
        positive[impulse][2] == negative[impulse][2] &&
        positive[impulse - 1][2] > .2f && positive[impulse - 1][2] == negative[impulse + 1][2],
        "RC history failed to interpolate symmetrically around the receiver");
    auto disjoint = priorGeometry;
    disjoint[impulse][3] *= 2.f;
    gpu.Upload(previousGuide.image, half, 1, disjoint.data(), disjoint.size() * sizeof(Pixel));
    Require(jitteredRc(.75f)[impulse - 1][2] == 0.f, "RC history crossed a depth discontinuity");
    disjoint[impulse] = priorGeometry[impulse];
    disjoint[impulse][2] = -1.f;
    gpu.Upload(previousGuide.image, half, 1, disjoint.data(), disjoint.size() * sizeof(Pixel));
    Require(jitteredRc(-.75f)[impulse + 1][2] == 0.f, "RC history crossed a reversed normal");
    gpu.Upload(previousGuide.image, half, 1, priorGeometry.data(), priorGeometry.size() * sizeof(Pixel));

    // Keep depth and normals constant. One bright neighbor spans the entire
    // min/max range but should not preserve a moving orange trail at full
    // weight. Clip the RGB vector together so its hue survives attenuation.
    const auto syntheticSignal = image(half, VK_FORMAT_R32G32B32A32_SFLOAT);
    bind(4, syntheticSignal);
    std::vector<Pixel> localLight(half * half, Pixel{0,0,0,.5f});
    std::vector<Pixel> oldLight(half * half, Pixel{1,.5f,0,.5f});
    localLight[impulse + 2] = {1,1,0,.5f};
    const auto compareHistory = [&](float offset) {
        gpu.Upload(syntheticSignal.image, half, 1, localLight.data(), localLight.size() * sizeof(Pixel));
        gpu.Upload(previousSignal.image, half, 1, oldLight.data(), oldLight.size() * sizeof(Pixel));
        return jitteredRc(offset)[impulse];
    };
    const auto movingColor = compareHistory(4.f);
    std::fill(localLight.begin(), localLight.end(), Pixel{});
    std::fill(oldLight.begin(), oldLight.end(), Pixel{0,1,0,1});
    const auto lostHit = compareHistory(0.f);
    std::cout << "RC moving history red/green " << movingColor[0] << '/' << movingColor[1]
              << ", lost-hit green " << lostHit[1] << '\n';
    Require(movingColor[0] > .2f && movingColor[0] < .5f &&
        std::abs(movingColor[0] - 2.f * movingColor[1]) < .002f,
        "RC motion clamp retained an outlier or shifted the history hue");
    Require(lostHit[1] < .05f, "RC retained a disappearing hit on a stationary receiver");
    bind(4, raw);
    for (auto& m : motionPixels) m[0] = 0.f;
    gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));
    gpu.Upload(previousSignal.image, half, 1, confident.data(), confident.size() * sizeof(Pixel));
    std::cout << "PASS stationary RC rays and subpixel history with depth and normal rejection\n";
    runRc(source);
    const auto probes = resolveRc(1, 1);
    const auto radiance = resolveRc(2, 1);
    const auto transmittance = resolveRc(3, 1);
    const auto confidenceView = resolveRc(4, 0);
    Require(probes != radiance && radiance != transmittance && confidenceView != transmittance,
        "RC diagnostics did not select distinct probe, radiance, transmittance and confidence outputs");

    // The local source has no blue. Inject a blue opaque far interval and
    // verify that open directions inherit it while opaque hits keep their red.
    const auto farBlue = texture({0,0,1,0});
    rc.radius = 16.f; // Extend C0 far enough to cross the gap between probes.
    traceInterval(0, farBlue);
    rc.radius = 3.f;
    const auto merged = gpu.Read(atlases[0].image, atlasSize[0]);
    Require(std::any_of(merged.begin(), merged.end(), [](const Pixel& p) {
        return p[2] > .9f && p[3] < .01f;
    }), "RC did not propagate distant radiance and transmittance through an open direction");
    Require(std::any_of(merged.begin(), merged.end(), [](const Pixel& p) {
        return p[0] > .01f && p[2] < .01f && p[3] < .01f;
    }), "RC did not block the far interval at an opaque near hit");

    // With C0 spanning the width of the orthographic fixture, both leftward
    // upper-hemisphere bins at the leftmost probe exit the screen over empty
    // space. They stay open but cannot borrow the injected far field.
    rc.radius = 32.f;
    traceInterval(0, farBlue);
    rc.radius = 3.f;
    const auto clipped = gpu.Read(atlases[0].image, atlasSize[0]);
    for (uint32_t x : {1u, 2u}) {
        const auto& ray = clipped[atlasSize[0] + x];
        Require(ray[2] < .001f && ray[3] > .99f, "Off-screen RC ray inherited a neighboring interval");
    }

    auto reversed = flatNormals;
    for (size_t i = 0; i < reversed.size(); ++i)
        if (flatEmission[i][0] > 0.f) reversed[i] = {1,0,0,1};
    gpu.Upload(normal.image, size, 1, reversed.data(), reversed.size() * sizeof(Pixel));
    Require(receiverPeak(runRc(source)) == 0.f, "RC emitted through a backface");
    gpu.Upload(normal.image, size, 1, flatNormals.data(), flatNormals.size() * sizeof(Pixel));
    gpu.Upload(bright.image, size, 1, portal.data(), portal.size() * sizeof(Pixel));
    const auto isolated = runRc(source);
    Require(std::all_of(isolated.begin(), isolated.end(), [](const Pixel& p) {
        return p[0] == 0.f && p[1] == 0.f && p[2] == 0.f;
    }), "RC used a Portal as an emitter");
    auto receiverMask = portal;
    for (auto& value : receiverMask) value[3] = value[3] == 2.f ? 1.f : 2.f;
    gpu.Upload(bright.image, size, 1, receiverMask.data(), receiverMask.size() * sizeof(Pixel));
    Require(receiverPeak(runRc(source)) == 0.f, "RC lit the Portal surface");

    // Two coplanar receivers with identical endpoint guides. Feed C1 blue
    // radiance only at probe x=20. C0 x=14 normally gets 25% from x=20
    // and 75% from x=12. Neither probe lies on the two-pixel divider.
    // A one-pixel C0 ray cannot hit the divider from x=14, so any blue
    // arriving there must have crossed it during inter-probe interpolation.
    const auto blueC1 = texture({0,0,0,1});
    std::vector<Pixel> intervals(size * size, Pixel{0,0,0,1});
    for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 16; x < 24; ++x)
        intervals[y * size + x] = {0,0,4,0}; // 8 azimuth bins for C1 probe 2.
    gpu.Upload(blueC1.image, size, 1, intervals.data(), intervals.size() * sizeof(Pixel));
    auto dividedDepths = flatDepths;
    auto dividedMask = clearMask;
    const auto front = projection * glm::vec4(0, 0, -2, 1);
    for (uint32_t y = 0; y < size; ++y) for (uint32_t x = 16; x <= 17; ++x) {
        dividedDepths[y * size + x] = front.z / front.w;
        dividedMask[y * size + x][3] = 2.f;
    }
    struct Seam { float merged, resolved, filtered, litSide; };
    const auto measureSeam = [&](const std::vector<float>& z, const std::vector<Pixel>& mask) {
        gpu.Upload(depth.image, size, 1, z.data(), z.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
        gpu.Upload(bright.image, size, 1, mask.data(), mask.size() * sizeof(Pixel));
        rc.radius = .5f;
        bind(5, source);
        traceInterval(0, blueC1);
        const auto c0 = gpu.Read(atlases[0].image, atlasSize[0]);
        float blue = 0;
        for (uint32_t y = 6; y < 8; ++y) for (uint32_t x = 12; x < 16; ++x)
            blue = std::max(blue, c0[y * atlasSize[0] + x][2]); // C0 (14,14), all 4x2 bins.
        const auto resolved = resolveRc(0, 0);
        bind(4, raw);
        bind(5, motion);
        bind(6, previousSignal);
        bind(7, previousGuide);
        // No history. Let the temporal pass produce the real half-resolution
        // guide, including the wall or invalid Portal sample at native x=17.
        DrawFullscreen(gpu, temporal.handle, half, {history, guide}, rawLayout, std::span(&set, 1), &rc, sizeof(rc));
        bind(6, history);
        bind(7, guide);
        DrawFullscreen(gpu, spatial.handle, half, {filtered}, rawLayout, std::span(&set, 1), &rc, sizeof(rc));
        const auto denoised = gpu.Read(filtered.image, half);
        constexpr size_t left = 7 * half + 7; // Native x=15, right sample x=19.
        return Seam{blue, resolved[left][2], denoised[left][2], denoised[left + 2][2]};
    };
    const auto open = measureSeam(flatDepths, clearMask);
    const auto wall = measureSeam(dividedDepths, clearMask);
    const auto aperture = measureSeam(flatDepths, dividedMask);
    std::cout << "RC blue across seam (merge/resolve/filter), open " << open.merged << '/' << open.resolved
              << '/' << open.filtered << ", wall " << wall.merged << '/' << wall.resolved << '/' << wall.filtered
              << ", Portal " << aperture.merged << '/' << aperture.resolved << '/' << aperture.filtered << '\n';
    Require(open.merged > .5f && open.resolved > .5f && open.filtered > .5f,
        "RC seam fixture did not transport the injected radiance on a continuous plane");
    for (const auto& result : {wall, aperture}) {
        Require(result.litSide > .5f, "RC divider removed radiance on the illuminated side");
        Require(result.merged < .001f, "RC cross-cascade interpolation bridged a divider");
        Require(result.resolved < .001f, "RC probe resolve bridged a divider");
        Require(result.filtered < .001f, "RC spatial filter bridged a divider");
    }
    // Alternating patches of red and blue on an uninterrupted surface should
    // converge toward their mean without attenuating uniform green irradiance.
    std::vector<Pixel> patches(half * half);
    for (uint32_t y = 0; y < half; ++y) for (uint32_t x = 0; x < half; ++x) {
        const float r = float(((x / 4) ^ (y / 4)) & 1u);
        patches[y * half + x] = {r, .25f, 1.f - r, .5f};
    }
    gpu.Upload(syntheticSignal.image, half, 1, patches.data(), patches.size() * sizeof(Pixel));
    std::fill(priorGeometry.begin(), priorGeometry.end(), Pixel{0,0,1,4});
    gpu.Upload(previousGuide.image, half, 1, priorGeometry.data(), priorGeometry.size() * sizeof(Pixel));
    bind(6, syntheticSignal);
    bind(7, previousGuide);
    DrawFullscreen(gpu, spatial.handle, half, {filtered}, rawLayout, std::span(&set, 1), &rc, sizeof(rc));
    const auto smoothed = gpu.Read(filtered.image, half);
    float peakChroma = 0.f;
    for (uint32_t y = 8; y < half - 8; ++y) for (uint32_t x = 8; x < half - 8; ++x) {
        const auto& p = smoothed[y * half + x];
        Require(std::abs(p[0] + p[2] - 1.f) < .002f && std::abs(p[1] - .25f) < .001f,
            "RC filter lost energy on a flat surface");
        peakChroma = std::max(peakChroma, std::abs(p[0] - p[2]));
    }
    std::cout << "RC patch peak red-blue contrast 1 -> " << peakChroma << '\n';
    Require(peakChroma < .10f, "RC filter reinforced alternating probe colors");
    std::cout << "PASS four-level RC, interval occlusion, hierarchy parity, diagnostics, backfaces and Portal isolation"
              << ", floor chroma=" << rcChroma << ", sloped emitter peak=" << rcPeak << '\n';

    // Non-RC history has a tighter neighborhood clamp. Light the rows above
    // and below the measured row to put the entire impulse in the valid range.
    gpu.Upload(bright.image, size, 1, clearMask.data(), clearMask.size() * sizeof(Pixel));
    const auto uploadHalf = [&](Image target, const std::vector<Pixel>& pixels) {
        gpu.Upload(target.image, half, 1, pixels.data(), pixels.size() * sizeof(Pixel));
    };
    std::vector<Pixel> rows(half * half, Pixel{0,0,0,.5f});
    for (uint32_t x = 0; x < half; ++x)
        rows[(half / 2 - 1) * half + x][2] = rows[(half / 2 + 1) * half + x][2] = 1.f;
    for (auto& p : blueImpulse) p[3] = .5f;
    uploadHalf(syntheticSignal, rows);
    bind(4, syntheticSignal);
    bind(5, motion);
    bind(6, previousSignal);
    bind(7, previousGuide);
    for (uint32_t method : {4u << 8, sliceFlags | adaptiveFlag}) {
        auto ssgi = rc;
        ssgi.flags = method | 1u;
        const auto jittered = [&](float shift) {
            for (auto& m : motionPixels) m[0] = shift / size;
            gpu.Upload(motion.image, size, 1, motionPixels.data(), motionPixels.size() * sizeof(Pixel));
            DrawFullscreen(gpu, temporal.handle, half, {history, guide}, rawLayout, std::span(&set, 1), &ssgi, sizeof(ssgi));
            return gpu.Read(history.image, half);
        };
        uploadHalf(previousSignal, blueImpulse);
        uploadHalf(previousGuide, priorGeometry);
        const auto leftShift = jittered(.75f);
        const auto rightShift = jittered(-.75f);
        const auto center = leftShift[impulse][2];
        const auto shoulder = leftShift[impulse - 1][2];
        auto invalid = priorGeometry;
        invalid[impulse][3] *= 2.f;
        uploadHalf(previousGuide, invalid);
        Require(jittered(.75f)[impulse - 1][2] == 0.f, "SSGI history crossed a depth edge");
        invalid[impulse] = {0,0,-1,4};
        uploadHalf(previousGuide, invalid);
        Require(jittered(-.75f)[impulse + 1][2] == 0.f, "SSGI history crossed an opposing normal");

        // The outer tap at native x=19 can reach x=15 only across x=17.
        // The strip has the same normal and depth at both endpoints.
        const auto filteredSignal = [&](const std::vector<Pixel>& geometry) {
            uploadHalf(previousGuide, geometry);
            DrawFullscreen(gpu, spatial.handle, half, {filtered}, rawLayout, std::span(&set, 1), &ssgi, sizeof(ssgi));
            return gpu.Read(filtered.image, half);
        };
        constexpr Pixel hdr{.25f,.75f,2.f,.5f};
        std::vector<Pixel> strip(half * half, hdr);
        uploadHalf(previousSignal, strip);
        for (const auto& p : filteredSignal(priorGeometry)) for (int c = 0; c < 3; ++c)
            Require(std::abs(p[c] - hdr[c]) < .002f, "SSGI filter lost constant HDR radiance");
        auto divider = priorGeometry;
        for (uint32_t y = 0; y < half; ++y) {
            std::fill_n(strip.begin() + y * half, 9, Pixel{0,0,0,.5f});
            divider[y * half + 8][3] = 2.f;
        }
        uploadHalf(previousSignal, strip);
        const auto connected = filteredSignal(priorGeometry);
        const auto blocked = filteredSignal(divider);
        for (uint32_t y = 0; y < half; ++y) divider[y * half + 8] = {};
        const auto masked = filteredSignal(divider);
        std::cout << ((method & 8u) ? "Visibility slices" : "Ray march") << " jitter center +/- "
                  << center << '/' << rightShift[impulse][2] << ", shoulders " << shoulder << '/'
                  << rightShift[impulse + 1][2] << ", neighbor blue (open/wall/Portal) "
                  << connected[impulse - 1][2] << '/' << blocked[impulse - 1][2] << '/' << masked[impulse - 1][2] << '\n';
        // A 0.75 native-pixel shift divides a half-resolution impulse 5:3.
        Require(center > .3f && shoulder > .15f && std::abs(3.f * center - 5.f * shoulder) < .01f &&
            center == rightShift[impulse][2] && shoulder == rightShift[impulse + 1][2],
            "SSGI history shifted asymmetrically under subpixel motion");
        Require(connected[impulse - 1][2] > .01f, "SSGI filter dropped its outer ring on a connected surface");
        for (const auto* field : {&blocked, &masked}) {
            Require((*field)[impulse - 1][2] < .001f, "SSGI filter crossed a foreground or Portal strip");
            Require((*field)[impulse + 1][2] > 1.f, "SSGI filter erased the lit side of a strip");
        }
    }

    // Trace the same floor/wall geometry with the production Deferred SSR
    // shader. A bright, constant hit and a known environment make the specular
    // correction predictable independently of which wall pixel is hit.
    gpu.Upload(depth.image, size, 1, depths.data(), depths.size() * sizeof(float), VK_IMAGE_ASPECT_DEPTH_BIT);
    for (auto& normal : normals) normal[3] = .10f;
    gpu.Upload(normal.image, size, 1, normals.data(), normals.size() * sizeof(Pixel));
    const auto hitScene = texture({6,4,2,1});
    const auto brdf = texture({.92f,.02f,0,1});
    const auto reflectionTarget = image(size, format);
    auto& cube = gpu.Image(1, VK_FORMAT_R32G32B32A32_SFLOAT, 6, true);
    const Image environment{cube.image, cube.view};
    std::array<Pixel, 6> environmentPixels;
    environmentPixels.fill(Pixel{.5f,.5f,.5f,1});
    gpu.Upload(environment.image, 1, 6, environmentPixels.data(), sizeof(environmentPixels));

    auto sceneLayout = TestSetLayout(device, {2, 4}, true);
    auto materialLayout = TestSetLayout(device, {0, 2, 3});
    auto traceLayout = TestSetLayout(device, {0, 1, 2, 4});
    const VkDescriptorSetLayout traceLayouts[]{sceneLayout.handle, materialLayout.handle, traceLayout.handle};
    const VkPushConstantRange reflectionPush{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 6 * sizeof(float)};
    VkPipelineLayoutCreateInfo reflectionLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    reflectionLayoutInfo.setLayoutCount = 3;
    reflectionLayoutInfo.pSetLayouts = traceLayouts;
    reflectionLayoutInfo.pushConstantRangeCount = 1;
    reflectionLayoutInfo.pPushConstantRanges = &reflectionPush;
    VkPipelineLayout reflectionLayout{};
    VK_CHECK(vkCreatePipelineLayout(device, &reflectionLayoutInfo, nullptr, &reflectionLayout));
    labut2::PipelineLayout reflectionLayoutOwner(device, reflectionLayout);
    const VkDescriptorPoolSize reflectionPoolSizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,9}};
    VkDescriptorPoolCreateInfo reflectionPoolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    reflectionPoolInfo.maxSets = 3;
    reflectionPoolInfo.poolSizeCount = 2;
    reflectionPoolInfo.pPoolSizes = reflectionPoolSizes;
    VkDescriptorPool reflectionPool{};
    VK_CHECK(vkCreateDescriptorPool(device, &reflectionPoolInfo, nullptr, &reflectionPool));
    labut2::DescriptorPool reflectionPoolOwner(device, reflectionPool);
    std::array<VkDescriptorSet, 3> reflectionSets{};
    VkDescriptorSetAllocateInfo reflectionAllocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    reflectionAllocation.descriptorPool = reflectionPool;
    reflectionAllocation.descriptorSetCount = uint32_t(reflectionSets.size());
    reflectionAllocation.pSetLayouts = traceLayouts;
    VK_CHECK(vkAllocateDescriptorSets(device, &reflectionAllocation, reflectionSets.data()));
    bindImage(reflectionSets[0], 2, environment);
    bindImage(reflectionSets[0], 4, brdf);
    bindImage(reflectionSets[1], 0, albedo);
    bindImage(reflectionSets[1], 2, metal);
    bindImage(reflectionSets[1], 3, material);
    bindImage(reflectionSets[2], 0, hitScene);
    bindImage(reflectionSets[2], 1, depth);
    bindImage(reflectionSets[2], 2, normal);
    auto reflections = gpu.Pipeline(reflectionLayout, false, false, false, false, false, false, false,
        "ssr_deferred.frag.spv");
    std::array<float, 6> traceParameters{.05f, 128.f, .3f, 100.f, .45f, 1.f};
    const auto renderReflectionsAt = [&](bool useIbl, const Image& hierarchy, uint32_t extent, const Image& output) {
        bindImage(reflectionSets[2], 4, hierarchy);
        Scene uniform;
        uniform.camera = view;
        uniform.projection = parameters.projection;
        uniform.projCam = uniform.projection * view;
        uniform.cameraPos = glm::vec4(eye, 1);
        uniform.iblEnabled = useIbl;
        uniform.environment.scalesRotation = {1, 1, 1, 0};
        uniform.environment.tintSaturation = {1, 1, 1, 1};
        const auto& buffer = gpu.Buffer(sizeof(uniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &uniform);
        const VkDescriptorBufferInfo info{buffer.buffer, 0, sizeof(uniform)};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = reflectionSets[0];
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        draw(reflections.handle, extent, {output}, reflectionLayout, reflectionSets,
            traceParameters.data(), sizeof(traceParameters));
        return gpu.Read(output.image, extent);
    };
    const auto renderReflections = [&](bool useIbl) {
        return renderReflectionsAt(useIbl, depth, size, reflectionTarget);
    };
    const float response = (.04f * .92f + .02f) * (1.f + .04f * (1.f / .94f - 1.f));
    const auto checkDielectric = [&](const std::vector<Pixel>& reflection) {
        size_t hit = reflection.size();
        for (size_t i = 0; i < reflection.size(); ++i)
            if (wallDistance[i] > 0.0f && (hit == reflection.size() || reflection[i][3] > reflection[hit][3])) hit = i;
        Require(hit != reflection.size() && reflection[hit][3] > .25f, "Deferred SSR fixture needs a visible reflection hit on the floor");
        const float confidence = reflection[hit][3];
        Require(std::abs(reflection[hit][0] - confidence * .75f * response * 6.f) < .001f,
            "Deferred SSR did not apply the receiver specular response");
        return hit;
    };
    const auto dielectric = renderReflections(false);
    Require(dielectric == renderReflectionsAt(false, {hierarchy.image, hierarchy.view}, size, reflectionTarget),
        "Hierarchical SSR changed a fine trace hit or miss");
    const auto withEnvironment = renderReflections(true);
    const auto hitPixel = checkDielectric(dielectric);
    const float confidence = dielectric[hitPixel][3];
    Require(std::abs(dielectric[hitPixel][0] - withEnvironment[hitPixel][0] - confidence * .75f * response * .5f) < .001f,
        "Deferred SSR applied a second specular environment instead of replacing the existing one");
    Require(std::any_of(withEnvironment.begin(), withEnvironment.end(), [](const auto& pixel) {
        return pixel == Pixel{0,0,0,0};
    }), "No-hit pixels did not retain the environment");
    gpu.Upload(metal.image, size, 1, metalPixels.data(), metalPixels.size() * sizeof(Pixel));
    const auto metallic = renderReflections(true);
    Require(metallic[hitPixel][0] > dielectric[hitPixel][0] * 6.f, "SSR lost the stronger reflection of a metallic receiver");
    // All weight chunks zero, RGB sqrt(.04) * 255 = 51.
    bindImage(reflectionSets[1], 3, texture({.75f,-52,-52,-52}));
    Require(renderReflections(true) == metallic, "Dielectric controls changed the SSR response of a pure conductor");
    gpu.Upload(metal.image, size, 1, surfaceMetal.data(), surfaceMetal.size() * sizeof(Pixel));
    const auto suppressed = renderReflections(true);
    Require(suppressed[hitPixel] == Pixel{0,0,0,confidence},
        "Zero dielectric weight must remove the entire DFG response but keep hit confidence");
    // Signed RGB4 code for a red-only 10/15 amplitude. The response already
    // includes material AO, so the correction is confidence * (10/15)^2 * 6.
    bindImage(reflectionSets[1], 2, texture({0,0,0,-2038}));
    bindImage(reflectionSets[1], 3, texture({-1.1f,0,0,0}));
    const auto layerHit = renderReflections(false)[hitPixel];
    Require(layerHit[3] > .1f && std::abs(layerHit[0] - layerHit[3] * (4.f/9.f) * 6.f) < .003f &&
            layerHit[1] == 0 && layerHit[2] == 0, "Layered SSR lost packed response or applied AO twice");
    bindImage(reflectionSets[1], 3, texture({-.05f,0,0,0}));
    Require(renderReflections(true)[hitPixel] == Pixel{0,0,0,0}, "SSR treated a diffusion profile as reflectance");
    bindImage(reflectionSets[1], 2, metal);
    bindImage(reflectionSets[1], 3, material);
    std::cout << "PASS layered SSR response and diffusion-profile isolation\n";

    std::cout << "PASS actual Deferred SSR hit, Fresnel/DFG response, IBL replacement, no-hit fallback and metallic reflection; dielectric red correction="
              << withEnvironment[hitPixel][0] << ", metal=" << metallic[hitPixel][0] << '\n';

    parameters.projection = glm::perspectiveRH_ZO(glm::radians(65.f), 1.f, .25f, 800.f);
    parameters.projection[1][1] *= -1;
    glm::mat4 jitter(1.f);
    jitter[3].x = .55f / float(size);
    jitter[3].y = -.35f / float(size);
    parameters.projection = jitter * parameters.projection;
    uploadWallAndFloor(.10f);
    gpu.Upload(metal.image, size, 1, surfaceMetal.data(), surfaceMetal.size() * sizeof(Pixel));
    checkDielectric(renderReflections(false));
    std::cout << "PASS Deferred SSR reflection with subpixel projection jitter and 0.25/800 clip planes\n";

    constexpr uint32_t oddSize = size - 1;
    std::vector<float> oddDepths(oddSize * oddSize);
    std::vector<Pixel> oddNormals(oddSize * oddSize), oddColor(oddSize * oddSize);
    for (uint32_t y = 0; y < oddSize; ++y) {
        std::copy_n(depths.data() + y * size, oddSize, oddDepths.data() + y * oddSize);
        std::copy_n(normals.data() + y * size, oddSize, oddNormals.data() + y * oddSize);
        // Encode the hit coordinates so a later hit on the same wall is detectable.
        for (uint32_t x = 0; x < oddSize; ++x)
            oddColor[y * oddSize + x] = {x * .125f, y * .125f, float((x ^ y) & 1), 1.f};
    }
    const auto oddDepth = image(oddSize, VK_FORMAT_R32_SFLOAT);
    const auto oddNormal = image(oddSize, VK_FORMAT_R32G32B32A32_SFLOAT);
    const auto oddSource = image(oddSize, VK_FORMAT_R32G32B32A32_SFLOAT);
    const auto oddOutput = image(oddSize, format);
    gpu.Upload(oddDepth.image, oddSize, 1, oddDepths.data(), oddDepths.size() * sizeof(float));
    gpu.Upload(oddNormal.image, oddSize, 1, oddNormals.data(), oddNormals.size() * sizeof(Pixel));
    gpu.Upload(oddSource.image, oddSize, 1, oddColor.data(), oddColor.size() * sizeof(Pixel));
    bindImage(reflectionSets[2], 0, oddSource);
    bindImage(reflectionSets[2], 2, oddNormal);
    VkFormatProperties depthFeatures{};
    vkGetPhysicalDeviceFormatProperties(gpu.context.physicalDevice, VK_FORMAT_R32_SFLOAT, &depthFeatures);
    VkSamplerCreateInfo depthSamplerInfo = samplerInfo;
    if (depthFeatures.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
        depthSamplerInfo.magFilter = depthSamplerInfo.minFilter = VK_FILTER_LINEAR;
    VkSampler depthSampler{};
    VK_CHECK(vkCreateSampler(device, &depthSamplerInfo, nullptr, &depthSampler));
    labut2::Sampler depthSamplerOwner(device, depthSampler);
    const VkDescriptorImageInfo oddDepthInfo{depthSampler, oddDepth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet depthWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    depthWrite.dstSet = reflectionSets[2];
    depthWrite.dstBinding = 1;
    depthWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    depthWrite.descriptorCount = 1;
    depthWrite.pImageInfo = &oddDepthInfo;
    vkUpdateDescriptorSets(device, 1, &depthWrite, 0, nullptr);
    const auto oddFine = renderReflectionsAt(false, oddDepth, oddSize, oddOutput);
    Require(std::any_of(oddFine.begin(), oddFine.end(), [](const auto& pixel) { return pixel[3] > .25f; }),
        "Odd-sized SSR fixture has no visible reflection to compare");
    const auto oddHierarchy = makeHierarchy(oddDepths, oddSize);
    Require(oddFine == renderReflectionsAt(false, {oddHierarchy.image, oddHierarchy.view}, oddSize, oddOutput),
        "Hierarchical SSR changed a hit or miss on an odd, jittered depth extent");
    // Exercise all three partial group lengths. Extending a ray may add
    // reflections, but it must preserve every earlier first hit exactly.
    std::vector<Pixel> previous(oddFine.size());
    for (int steps : {1, 13, 30, 47, 65, 94, 127}) {
        traceParameters[1] = float(steps);
        auto fine = renderReflectionsAt(false, oddDepth, oddSize, oddOutput);
        Require(fine == renderReflectionsAt(false, {oddHierarchy.image, oddHierarchy.view}, oddSize, oddOutput),
            "SSR hierarchy changed the first hit for a partial step group");
        for (size_t i = 0; i < fine.size(); ++i) {
            if (previous[i][3] > 0.f) Require(fine[i] == previous[i], "SSR lost an earlier hit");
            if (fine[i][3] > 0.f) Require(fine[i] == oddFine[i], "SSR did not choose the first hit");
        }
        previous = std::move(fine);
    }
    Require(std::any_of(previous.begin(), previous.end(), [](const auto& pixel) { return pixel[3] > .25f; }),
        "SSR partial groups did not exercise a visible hit");
    std::cout << "PASS Deferred SSR min/max hierarchy matches all fine hits on even and odd jittered extents\n";

    // Hybrid SSR must leave a gap in depth for the world-space trace. A ray
    // from pixel (53,31) on the right wall (view X=2) passes behind a red
    // strip and stops before the back wall (view depth 7). The strip and
    // back wall have the same normal, so only depth reveals the gap.
    if (depthSamplerInfo.minFilter == VK_FILTER_LINEAR) {
        traceParameters = {.05f, 30.f, .3f, -100.f, .45f, 1.f};
        const glm::mat3 toWorld = glm::transpose(glm::mat3(view));
        const auto sideNormal = toWorld * glm::vec3(-1,0,0);
        const auto frontNormal = toWorld * glm::vec3(0,0,1);
        const auto traceStrip = [&](float jitterPixels, float stripDepth, bool backFacing = false) {
            parameters.projection = glm::perspectiveRH_ZO(glm::radians(60.f), 1.f, .1f, 1000.f);
            parameters.projection[1][1] *= -1.f;
            parameters.projection[2][0] = -2.f * jitterPixels / oddSize;
            const float focal = .5f * oddSize * parameters.projection[0][0];
            for (uint32_t x = 0; x < oddSize; ++x) {
                const float slope = (x + .5f - .5f * oddSize - jitterPixels) / focal;
                const bool strip = x >= 43 && x <= 45;
                const bool side = slope * 7.f > 2.f;
                const float z = strip ? stripDepth : side ? 2.f / slope : 7.f;
                const auto clip = parameters.projection * glm::vec4(0,0,-z,1);
                const auto n = side ? sideNormal : (strip && backFacing ? -frontNormal : frontNormal);
                for (uint32_t y = 0; y < oddSize; ++y) {
                    const auto i = y * oddSize + x;
                    oddDepths[i] = clip.z / clip.w;
                    oddNormals[i] = {n.x,n.y,n.z,.1f};
                    oddColor[i] = strip ? Pixel{1,0,0,1} : Pixel{0,0,1,1};
                }
            }
            gpu.Upload(oddDepth.image, oddSize, 1, oddDepths.data(), oddDepths.size() * sizeof(float));
            gpu.Upload(oddNormal.image, oddSize, 1, oddNormals.data(), oddNormals.size() * sizeof(Pixel));
            gpu.Upload(oddSource.image, oddSize, 1, oddColor.data(), oddColor.size() * sizeof(Pixel));
            return renderReflectionsAt(false, oddDepth, oddSize, oddOutput)[31 * oddSize + 53];
        };
        int falseHits = 0;
        for (float phase : {-.125f, 0.f, .1875f, .25f}) {
            // At depth 6.15 the ray really crosses the strip's interior.
            const auto hit = traceStrip(phase, 6.15f);
            Require(hit[3] > .9f && hit[0] > .9f && hit[2] < .1f, "Hybrid SSR lost a real strip reflection");
            Require(traceStrip(phase, 6.15f, true)[3] == 0.f, "Hybrid SSR accepted a back-facing hit");
            // At 4 the nearest texel at a false hit is on the back wall.
            // At 5.35 it is on the strip. Neither is at the ray's depth.
            for (float z : {4.f, 5.35f})
                if (traceStrip(phase, z)[3] != 0.f) ++falseHits;
        }
        std::cout << "Hybrid SSR reported " << falseHits << "/8 false hits across jittered depth discontinuities\n";
        Require(falseHits == 0, "Hybrid SSR accepted interpolated depth between the strip and back wall");
        std::cout << "PASS Hybrid SSR preserves real strip reflections and rejects depth gaps\n";
    } else {
        std::cout << "SKIP Hybrid SSR depth gap test, R32_SFLOAT linear filtering unavailable\n";
    }
}
int main(int argc,char** argv)try{
    Require(argc==3,"Usage: DeferredGpuTests shaders project-skybox");
    {Gpu gpu(argv[1]);TestAmbientOcclusion(gpu);TestVolumetricLighting(gpu);const auto skyLitWall=TestParity(gpu);TestHdrEffects(gpu);TestSsgi(gpu,skyLitWall);}
    Require(Gpu::validationErrors==0,"Deferred rendering has Vulkan validation errors");
    return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
