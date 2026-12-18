#include "PbrGpuHarness.hpp"
#include "Runtime/Renderer/RenderUtilities/OcclusionPyramid.hpp"
#include "Runtime/Renderer/RenderUtilities/SunGpuDraw.hpp"
#include <span>

namespace {
constexpr uint32_t kFrames = 3;
constexpr auto kReadable = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

// Both test passes have storage buffers followed by one sampled pyramid.
struct ComputePass {
    labut2::DescriptorSetLayout setLayout;
    labut2::PipelineLayout layout;
    labut2::Pipeline pipeline;
    labut2::DescriptorPool pool;
    VkDescriptorSet set{};

    ComputePass(Gpu& gpu, const char* path, uint32_t pushBytes, const engine::OcclusionPyramid& pyramid,
                std::initializer_list<VkBuffer> buffers) {
        auto device = gpu.context.device;
        const uint32_t count = uint32_t(buffers.size());
        std::vector<VkDescriptorSetLayoutBinding> bindings(count + 1);
        for (uint32_t i = 0; i < count; ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        bindings[count] = {count, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = count + 1;
        setInfo.pBindings = bindings.data();
        VkDescriptorSetLayout raw{};
        VK_CHECK(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &raw));
        setLayout = labut2::DescriptorSetLayout(device, raw);
        pool = labut2::create_descriptor_pool(gpu.context, count, 1);
        set = labut2::alloc_desc_set(gpu.context, pool.handle, raw);
        for (uint32_t i = 0; i < count; ++i) {
            const VkDescriptorBufferInfo info{buffers.begin()[i], 0, VK_WHOLE_SIZE};
            const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info};
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        const VkDescriptorImageInfo image{pyramid.Sampler(), pyramid.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, count, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &raw;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout handle{};
        VK_CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &handle));
        layout = labut2::PipelineLayout(device, handle);
        auto code = labut2::load_file_u32(path);
        VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shader.codeSize = code.size() * 4;
        shader.pCode = code.data();
        VkShaderModule module{};
        VK_CHECK(vkCreateShaderModule(device, &shader, nullptr, &module));
        const labut2::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> owner(device, module);
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.layout = handle;
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main"};
        VkPipeline result{};
        VK_CHECK(vkCreateComputePipelines(device, {}, 1, &info, nullptr, &result));
        pipeline = labut2::Pipeline(device, result);
    }

    void Dispatch(VkCommandBuffer cmd, const auto& push, uint32_t x = 1, uint32_t y = 1) const {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout.handle, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, layout.handle, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, x, y, 1);
    }
};

void Read(Gpu& gpu, VmaAllocation allocation, void* destination, size_t bytes) {
    void* mapped{};
    VK_CHECK(vmaMapMemory(gpu.allocator.allocator, allocation, &mapped));
    VK_CHECK(vmaInvalidateAllocation(gpu.allocator.allocator, allocation, 0, VK_WHOLE_SIZE));
    std::memcpy(destination, mapped, bytes);
    vmaUnmapMemory(gpu.allocator.allocator, allocation);
}

void Reduce(Gpu& gpu, engine::OcclusionPyramid& pyramid, const labut2::ImageWithView& depth,
            VkBuffer upload, VkExtent2D size, uint32_t frame, VkImageLayout previous) {
    gpu.Barrier(depth.image, previous, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_DEPTH_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = frame * size.width * size.height * sizeof(float);
    copy.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    copy.imageExtent = {size.width, size.height, 1};
    vkCmdCopyBufferToImage(gpu.command, upload, depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    gpu.Barrier(depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kReadable, 1, 1, VK_IMAGE_ASPECT_DEPTH_BIT);
    pyramid.Record(gpu.command, depth.view);
}

struct Camera {
    glm::mat4 matrix;
    float width, height, padding;
    uint32_t count;
    float focalPixels, pixelError;
    uint32_t leafCount, pages;
};
struct Task {
    glm::vec3 center;
    uint32_t first;
    glm::vec3 extent;
    uint32_t count, base, slot, run, output, parent;
    float error;
    uint32_t page, reserved;
};
struct Counters {
    uint32_t outside, occluded, draws, triangles;
    uint32_t lodDraws, lodTriangles, lodRejected, pageMisses;
    uint32_t values[6]; // up to four pages, then two runs
};
static_assert(sizeof(Camera) == 96 && sizeof(Task) == 64 && offsetof(Task, parent) == 48);
static_assert(offsetof(Task, page) == 56 && offsetof(Camera, pages) == 92);
static_assert(offsetof(Counters, values) == 32 && sizeof(VkDrawIndexedIndirectCommand) == 20);

struct CullPass {
    static constexpr auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    Gpu& gpu;
    VkBuffer input, mask, output;
    VmaAllocation drawAllocation;
    VkBuffer stats;
    VmaAllocation statsAllocation;
    ComputePass cull;
    std::vector<VkDrawIndexedIndirectCommand> draws;
    Counters counts{};

    template<size_t N, size_t M>
    CullPass(Gpu& g, const engine::OcclusionPyramid& pyramid, const Task (&tasks)[N], const uint32_t (&selection)[M])
        : gpu(g), input(gpu.Buffer(sizeof(tasks), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, tasks).buffer),
          mask(gpu.Buffer(sizeof(selection), usage, selection).buffer),
          output(gpu.Buffer(N * sizeof(VkDrawIndexedIndirectCommand), usage).buffer),
          drawAllocation(gpu.buffers.back().allocation), stats(gpu.Buffer(sizeof(Counters), usage).buffer),
          statsAllocation(gpu.buffers.back().allocation),
          cull(gpu, "Assets/Shaders/spirv/static_stream_cull.comp.spv", sizeof(Camera), pyramid, {input, mask, output, stats}),
          draws(N) {}

    // The caller has already recorded the depth reduction into this submission.
    void Submit(const Camera& camera, std::span<const uint32_t> selection = {}) {
        if (!selection.empty()) {
            vkCmdUpdateBuffer(gpu.command, mask, 0, selection.size_bytes(), selection.data());
            labut2::buffer_barrier(gpu.command, mask, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        for (auto buffer : {output, stats}) {
            vkCmdFillBuffer(gpu.command, buffer, 0, VK_WHOLE_SIZE, 0);
            labut2::buffer_barrier(gpu.command, buffer, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        cull.Dispatch(gpu.command, camera, (camera.count + 63) / 64);
        for (auto buffer : {output, stats})
            labut2::buffer_barrier(gpu.command, buffer, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        gpu.Submit();
        Read(gpu, statsAllocation, &counts, sizeof(counts));
        Read(gpu, drawAllocation, draws.data(), draws.size() * sizeof(draws[0]));
    }
};

void TestDraws(Gpu& gpu, engine::OcclusionPyramid& pyramid, const labut2::ImageWithView& depth,
               VkBuffer upload, VkExtent2D size) {
    const glm::vec3 half(.01f);
    const Task tasks[]{
        // Same instance. The first two pieces are occluded only in frame zero.
        {{0, 0, .8f}, 0, half, 9, 123, 0, 0, 0},
        {{0, 0, .8f}, 9, half, 12, 123, 0, 0, 0},
        {{0, 0, .1f}, 21, half, 3, 123, 0, 0, 0},
        {{0, 0, .1f}, 24, half, 3, 123, 0, 0, 0},
        {{2, 0, .1f}, 27, half, 3, 321, 1, 0, 0}, // Outside.
        {{.5f, -.4f, .8f}, 30, half, 6, 456, 2, 0, 0},
        {{0, 0, .1f}, 36, half, 12, 567, 3, 1, 6}, // Disabled.
        {{0, 0, .1f}, 48, half, 6, 789, 4, 1, 6},
        {{0, 0, .005f}, 54, half, 9, 789, 4, 1, 6}
    };
    constexpr auto n = uint32_t(std::size(tasks));
    const Camera camera{glm::mat4(1), float(size.width), float(size.height), 0, n, 8, 1, n, 0};
    const uint32_t disabled[]{0x01000000u, 0};
    CullPass pass(gpu, pyramid, tasks, disabled);
    auto& draws = pass.draws;
    for (uint32_t f = 0; f < kFrames; ++f) {
        gpu.Begin();
        Reduce(gpu, pyramid, depth, upload, size, f, kReadable);
        pass.Submit(camera);
        const auto& counts = pass.counts;
        Require(counts.outside == 1 && counts.occluded == (f == 0 ? 3 : f == 1 ? 1 : 0) &&
            counts.draws == (f == 2 ? 3 : 2) && counts.triangles == (f == 0 ? 7 : f == 1 ? 14 : 16) &&
            counts.values[0] == (f == 2 ? 2 : 1) && counts.values[1] == 1, "Culling and per-run counters");
        Require(!counts.lodDraws && !counts.lodTriangles && !counts.lodRejected, "Ordinary draws have no hierarchy");
        // Atomic append within a run has no fixed order.
        if (counts.values[0] == 2 && draws[0].firstInstance != 0) std::swap(draws[0], draws[1]);
        const auto matches = [&](int i, uint32_t slot, uint32_t first, int base, uint32_t count) {
            const auto& d = draws[i];
            return d.firstInstance == slot && d.instanceCount == 1 && d.firstIndex == first &&
                d.vertexOffset == base && d.indexCount == count;
        };
        Require(matches(0, 0, f ? 0 : 21, 123, f ? 27 : 6), "Merge adjacent surviving pieces");
        if (f == 2) Require(matches(1, 2, 30, 456, 6), "Uncovered second instance");
        Require(matches(6, 4, 48, 789, 15), "Second run and disabled slot");
    }
}

void TestClusterLod(Gpu& gpu, engine::OcclusionPyramid& pyramid, const labut2::ImageWithView& depth,
                    VkBuffer upload, VkExtent2D size) {
    // Indices 63 and 64 are siblings in different workgroups. The first
    // branch has a gap in its index data, whereas index ranges 64 and 65
    // touch but belong to different LODs. Neither pair may be coalesced.
    Task tasks[68]{};
    const uint32_t disabled[]{0x00000100u};
    for (uint32_t i = 0; i < 61; ++i) tasks[i].slot = 1;
    const glm::vec3 back(0, 0, .8f), front(0, 0, .1f), half(.01f);
    tasks[61] = {back,  0, half,  6, 123, 0, 0, 0, 66};
    tasks[62] = {back, 12, half,  6, 123, 0, 0, 0, 66};
    tasks[63] = {front,18, half, 12, 123, 0, 0, 0, 67};
    tasks[64] = {front,30, half,  9, 123, 0, 0, 0, 67};
    tasks[65] = {back, 39, half,  9, 123, 0, 0, 0, 68, .125f};
    tasks[66] = {front,48, half, 12, 123, 0, 0, 0, 68, .25f};
    tasks[67] = {{0,0,.45f}, 60, {.5f,.5f,.4f}, 12, 123, 0, 0, 0, 0, .5f};
    CullPass pass(gpu, pyramid, tasks, disabled);
    Camera camera{glm::mat4(1), float(size.width), float(size.height), 0, 68, 8, 0, 65, 0};
    struct Range { uint32_t first, count; };
    const auto check = [&](float budget, uint32_t rejected, uint32_t lodDraws, uint32_t lodTriangles,
                           std::initializer_list<Range> ranges, bool occluder = false) {
        camera.pixelError = budget;
        gpu.Begin();
        Reduce(gpu, pyramid, depth, upload, size, occluder ? 0 : 2, kReadable);
        pass.Submit(camera);
        const auto& c = pass.counts;
        Require(!c.outside && c.occluded == uint32_t(occluder) && c.lodRejected == rejected &&
            c.lodDraws == lodDraws && c.lodTriangles == lodTriangles, "Cluster LOD visibility and triangle counters");
        Require(c.draws == ranges.size() && c.values[0] == c.draws && !c.values[1] && !c.pageMisses,
            "Cluster LOD indirect count");
        auto& draws = pass.draws;
        std::sort(draws.begin(), draws.begin() + c.draws,
            [](const auto& a, const auto& b) { return a.firstIndex < b.firstIndex; });
        uint32_t i = 0, indices = 0;
        for (auto range : ranges) {
            const auto& d = draws[i++];
            Require(d.firstIndex == range.first && d.indexCount == range.count && d.vertexOffset == 123 &&
                d.firstInstance == 0 && d.instanceCount == 1, "Wrong cut, missing indices or overlapping LOD draws");
            indices += d.indexCount;
        }
        Require(c.triangles == indices / 3, "Cluster LOD total triangles");
    };
    // At W=1, focal=8 the three parents qualify at precisely 1, 2 and 4 pixels.
    check(0, 3, 0, 0, {{0,6}, {12,18}, {30,9}});
    check(.99f, 3, 0, 0, {{0,6}, {12,18}, {30,9}});
    check(1, 4, 1, 3, {{18,12}, {30,9}, {39,9}});
    check(2, 5, 1, 7, {{39,21}});
    check(4, 6, 1, 4, {{60,12}});
    // Root spans W=[0,2]. The nearest corner must prevent its selection.
    camera.matrix[0][3] = 2;
    check(4, 5, 1, 7, {{39,21}});
    camera.matrix = glm::mat4(1);
    camera.focalPixels = 16;
    check(1, 3, 0, 0, {{0,6}, {12,18}, {30,9}});
    // Hide the selected back parent. Its leaves must stay suppressed.
    check(2, 4, 0, 0, {{18,12}, {30,9}}, true);
}

void TestStreaming(Gpu& gpu, engine::OcclusionPyramid& pyramid, const labut2::ImageWithView& depth,
                   VkBuffer upload, VkExtent2D size) {
    // Four leaves (siblings 63/64 straddle workgroups), then three levels
    // of simplification. The two first-level groups occupy different pages.
    Task tasks[71]{};
    const glm::vec3 back(0, 0, .8f), front(0, 0, .1f), half(.01f);
    tasks[61] = {back,   0, half, 12, 123, 0, 0, 0, 66};
    tasks[62] = {back,  24, half, 12, 123, 0, 0, 0, 66};
    tasks[63] = {front, 36, half, 12, 123, 0, 0, 0, 67};
    tasks[64] = {front, 48, half, 12, 123, 0, 0, 0, 67};
    tasks[65] = {back,  12, half, 12, 123, 0, 0, 0, 68, .125f, 1};
    tasks[66] = {front,  0, half, 12, 123, 0, 0, 0, 68, .125f, 2};
    tasks[67] = {{0,0,.45f}, 6, {.5f,.5f,.4f}, 15, 123, 0, 0, 0, 69, .25f, 3};
    tasks[68] = {{0,0,.45f}, 9, {.5f,.5f,.4f},  9, 123, 0, 0, 0,  0, .5f, 4};

    // A masked instance and an off-screen instance share the last page.
    // Run one also contains a permanent leaf, which must always survive.
    for (uint32_t i = 3; i < 61; ++i) tasks[i].slot = 1;
    const glm::vec3 outside(2, 0, .1f);
    tasks[0]  = {front,   60, half, 6, 456, 5, 1, 8, 70};
    tasks[1]  = {outside, 66, half, 6, 456, 4, 1, 8, 71};
    tasks[2]  = {front,   72, half, 3, 456, 6, 1, 8};
    tasks[69] = {front,    0, half, 3, 456, 5, 1, 8, 0, .125f, 4};
    tasks[70] = {outside,  3, half, 3, 456, 4, 1, 8, 0, .125f, 4};
    uint32_t selection[]{0, 0, 0, 0, 0x00000100u, 0x00000100u};
    CullPass pass(gpu, pyramid, tasks, selection);
    Camera camera{glm::mat4(1), float(size.width), float(size.height), 0, 71, 8, 0, 65, 4};
    using Pages = std::array<uint32_t, 4>;
    struct Range { uint32_t first, count; bool coarse = true; };
    const auto check = [&](float budget, Pages table, Pages demand, uint32_t misses,
                           std::initializer_list<Range> ranges, uint32_t occluded = 0) {
        camera.pixelError = budget;
        camera.count = budget > 0 ? 71 : camera.leafCount;
        gpu.Begin();
        Reduce(gpu, pyramid, depth, upload, size, occluded ? 0 : 2, kReadable);
        pass.Submit(camera, table); // update only the page table, preserving the two mask words
        const auto& c = pass.counts;
        Require(c.outside == 1 && c.occluded == occluded && c.pageMisses == misses &&
            std::equal(demand.begin(), demand.end(), c.values), "Wrong page demand or fallback visibility");
        Require(c.draws == ranges.size() + 1 && c.values[4] == ranges.size() && c.values[5] == 1,
            "Feedback overwrote the indirect run counters");
        auto& draws = pass.draws;
        Require(draws[8].firstInstance == 6 && draws[8].firstIndex == 72 && draws[8].indexCount == 3,
            "Page table displaced the source mask or permanent index range");
        std::sort(draws.begin(), draws.begin() + ranges.size(),
            [](const auto& a, const auto& b) { return a.firstIndex < b.firstIndex; });
        uint32_t i = 0, triangles = 1, lodDraws = 0, lodTriangles = 0;
        for (auto range : ranges) {
            const auto& d = draws[i++];
            Require(d.firstIndex == range.first && d.indexCount == range.count && d.vertexOffset == 123 &&
                d.firstInstance == 0 && d.instanceCount == 1, "Streaming cut or physical page offset mismatch");
            triangles += d.indexCount / 3;
            if (range.coarse) { ++lodDraws; lodTriangles += d.indexCount / 3; }
        }
        Require(c.triangles == triangles && c.lodDraws == lodDraws && c.lodTriangles == lodTriangles,
            "Streaming counted unavailable geometry");
    };
    // Table entries are one plus a physical index offset. Only the desired
    // level may request data, even through two consecutive missing levels.
    const Pages full{97,121,145,169};
    const std::initializer_list<Range> leaves{{0,12,false}, {24,24,false}, {48,12,false}};
    check(0, full, {}, 0, leaves);
    check(4, {}, {0,0,0,3}, 1, leaves);
    check(4, {97,0,0,0}, {0,0,0,3}, 1, {{36,12,false}, {48,12,false}, {108,12}});
    check(4, {97,121,0,0}, {0,0,0,3}, 1, {{108,24}});
    check(4, {0,0,145,0}, {0,0,0,3}, 1, {{150,15}});
    check(4, {0,0,0,169}, {0,0,0,3}, 0, {{177,9}});
    check(4, {97,121,145,1}, {0,0,0,3}, 0, {{9,9}});
    check(2, {97,121,0,169}, {0,0,5,0}, 1, {{108,24}});
    // The same two virtual pages can be adjacent or far apart physically.
    check(1, full, {4,4,0,0}, 0, {{108,24}});
    check(1, {193,121,145,169}, {4,4,0,0}, 0, {{120,12}, {204,12}});
    check(1, {0,0,145,169}, {4,4,0,0}, 2, leaves);
    check(1, {}, {0,4,0,0}, 1, {{36,12,false}, {48,12,false}}, 2);
    check(1, full, {0,4,0,0}, 0, {{120,12}}, 1);

    // Unmask a second instance requesting the same missing page.
    selection[5] = 0;
    camera.pixelError = 4;
    gpu.Begin();
    Reduce(gpu, pyramid, depth, upload, size, 2, kReadable);
    pass.Submit(camera, selection);
    const auto& c = pass.counts;
    Require(c.values[3] == 4 && c.pageMisses == 2 && c.values[4] == 3 && c.values[5] == 2,
        "Multiple visible groups must accumulate weighted demand for one page");
}

void TestSunCascades(Gpu& gpu) {
    VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &vk12;
    vkGetPhysicalDeviceFeatures2(gpu.context.physicalDevice, &features);
    if (!vk12.drawIndirectCount || !vkCmdDrawIndexedIndirectCount) {
        std::cout << "SKIP production sun culling (no indirect count support)\n";
        return;
    }
    // Exercise production GPU task construction, immutable per-layer
    // descriptors, statistics and camera scratch reuse in one submission.
    constexpr uint32_t n = 2048, resolution = 128;
    const VkExtent2D extent{resolution, resolution};
    const auto image = gpu.Image(extent, VK_FORMAT_D32_SFLOAT, 3).image;
    auto& cameraDepth = gpu.Image(extent, VK_FORMAT_D32_SFLOAT);
    std::array<labut2::ImageView, 3> owners;
    std::array<VkImageView, 3> views;
    for (uint32_t i = 0; i < 3; ++i) {
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = image;
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = VK_FORMAT_D32_SFLOAT;
        v.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, i, 1};
        VK_CHECK(vkCreateImageView(gpu.context.device, &v, nullptr, &views[i]));
        owners[i] = labut2::ImageView(gpu.context.device, views[i]);
    }
    EngineMesh mesh;
    for (uint32_t y = 0; y <= 16; ++y) for (uint32_t x = 0; x <= 16; ++x) {
        mesh.positions.emplace_back(x / 8.f - 1, y / 8.f - 1, .6f);
        mesh.normals.emplace_back(0, 0, 1);
        mesh.texcoords.emplace_back(x / 16.f, y / 16.f);
        if (x && y) {
            uint32_t a = uint32_t(mesh.positions.size()) - 19, b = a + 17;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    }
    const EngineMaterial material{};
    auto& buffer = gpu.Buffer(8192, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const std::span page(&buffer, 1);
    const engine::RigidGeometry geometry{page, page, page, page, {&mesh, 1}};
    std::vector<RenderBatch> candidates(n);
    for (uint32_t i = 0; i < n; ++i) {
        auto& batch = candidates[i];
        batch.entityId = i ? i : 0x1234f0000000ull;
        batch.isStatic = true;
        batch.transform = glm::mat4(1);
        batch.bounds = {{0, 0, .6f}, {1, 1, 0}};
    }
    std::vector<uint8_t> slots(n, 1), mask(n, 1);
    mask[5] = 0; // Camera sees exactly one slot, different from the sun.
    engine::GpuStaticDraw camera;
    engine::SunGpuDraw sun;
    engine::RenderStatistics stats;
    auto prepare = [&](uint64_t revision) {
        Require(camera.Prepare(gpu.context, gpu.allocator, gpu.pool, 0, 1, extent, cameraDepth.view, geometry,
            {&material, 1}, candidates, slots, mask, {}, revision, 0, 65535, stats, .25f, 0), "Camera preparation");
        Require(sun.Prepare(gpu.context, gpu.allocator, camera, resolution, views), "Sun preparation");
    };
    prepare(1);
    Require(camera.ShadowSlotCount() == n && camera.ShadowSlot(candidates[0]) == 0, "Sparse sun source slot");
    auto changed = candidates[0];
    changed.entityId += 1ull << 32;
    Require(camera.ShadowSlot(changed) == UINT32_MAX, "Recycled sun source slot");
    changed = candidates[1];
    changed.transform[3].x = 5;
    Require(camera.ShadowSlot(changed) == UINT32_MAX, "Edited sun transform");
    changed = candidates[1];
    changed.isStatic = false;
    Require(camera.ShadowSlot(changed) == UINT32_MAX, "Dynamic caster cannot borrow a static slot");
    const auto clear = [&](VkImageView view, float z) {
        VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        attachment.imageView = view;
        attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.clearValue.depthStencil = {z, 0};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent = extent;
        rendering.layerCount = 1;
        rendering.pDepthAttachment = &attachment;
        vkCmdBeginRendering(gpu.command, &rendering);
        vkCmdEndRendering(gpu.command);
    };
    gpu.Begin();
    gpu.Barrier(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, 1, 3, VK_IMAGE_ASPECT_DEPTH_BIT);
    gpu.Barrier(cameraDepth.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, 1, 1, VK_IMAGE_ASPECT_DEPTH_BIT);
    std::vector<uint8_t> selected(n);
    for (uint32_t i = 0; i < 3; ++i) {
        clear(views[i], i == 1 ? .25f : 1.f);
        glm::mat4 matrix(1);
        // Rotate 90 degrees so diagonal-only LOD estimates fail.
        const float scale = i == 0 ? 16.f : .05f;
        matrix[0] = {0, scale, 0, 0};
        matrix[1] = {-scale, 0, 0, 0};
        selected[i] = 1;
        sun.Cull(gpu.command, i, matrix, image, selected);
    }
    clear(cameraDepth.view, 1.f);
    camera.Cull(gpu.command, glm::mat4(1), 16.f, cameraDepth.image, cameraDepth.view);
    gpu.Submit();
    std::swap(candidates[0], candidates[2]);
    prepare(2);
    Require(camera.ShadowSlot(candidates[2]) == 0 && camera.ShadowSlot(candidates[0]) == 2, "Remapped source slots");
    Require(sun.LastStats(0).draws == 1 && sun.LastStats(0).triangles == 512, "Near cascade retains detail");
    Require(sun.LastStats(1).occluded == 2 && !sun.LastStats(1).draws, "Only middle cascade is occluded");
    Require(sun.LastStats(2).draws == 3 && sun.LastStats(2).lodDraws == 3 &&
        sun.LastStats(2).triangles < 3 * 512, "Far cascade orthographic cluster cut");
    Require(stats.gpuDraws == 1 && stats.gpuTriangles == 512, "Camera feedback independent of all cascades");
    std::cout << "PASS sun cascade masks, light-space Hi-Z, orthographic LOD and camera scratch reuse\n";
}

void TestSize(Gpu& gpu, engine::OcclusionPyramid& pyramid, VkExtent2D size, bool bindDepth = false) {
    const auto [w, h] = size;
    auto& depth = gpu.Image(size, VK_FORMAT_D32_SFLOAT);
    Require(pyramid.Configure(gpu.context, gpu.allocator, size, bindDepth ? depth.view : VK_NULL_HANDLE), "Configure");
    Require(pyramid.Levels() == 6 && pyramid.View() && pyramid.Sampler(), "Pyramid ready");
    const uint32_t bx = ((w + 127) / 128) * 32, by = ((h + 127) / 128) * 32;
    uint32_t count = 0;
    for (uint32_t i = 0; i < 6; ++i) count += (bx >> i) * (by >> i);
    const uint32_t slice = count + 13; // Levels and twelve visibility probes.
    std::vector<float> input(w * h * kFrames);
    for (uint32_t f = 0; f < kFrames; ++f) {
        auto* data = &input[f * w * h];
        for (uint32_t i = 0; i < w * h; ++i) data[i] = (4096 + (i * 127 + 13 * f + 1) * 257u % 2431) / 16384.f;
        data[w * h - 1] = .625f; // Preserve the very last texel of odd inputs.
        if (f == 1) data[w * (h / 2) + w / 2] = 1.f; // One hole in the occluder.
        if (f == 2) std::fill(data, data + w * h, 1.f); // Empty prepass.
    }
    const auto upload = gpu.Buffer(input.size() * sizeof(float), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, input.data()).buffer;
    std::vector<float> output(kFrames * slice);
    const size_t bytes = output.size() * sizeof(float);
    auto& results = gpu.Buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct Probe { VkExtent2D native; uint32_t offset; };
    const ComputePass probe(gpu, "Assets/Shaders/spirv/occlusion_probe.comp.spv", sizeof(Probe), pyramid, {results.buffer});
    // Three consecutive reductions and reads without any intervening host wait.
    gpu.Begin();
    for (uint32_t f = 0; f < kFrames; ++f) {
        Reduce(gpu, pyramid, depth, upload, size, f, f ? kReadable : VK_IMAGE_LAYOUT_UNDEFINED);
        probe.Dispatch(gpu.command, Probe{size, slice * f}, bx / 8, by / 8);
        labut2::buffer_barrier(gpu.command, results.buffer, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT);
        Require(pyramid.Configure(gpu.context, gpu.allocator, size, depth.view), "No descriptor updates on repeated Configure");
    }
    gpu.Submit();
    Read(gpu, results.allocation, output.data(), bytes);
    for (uint32_t f = 0; f < kFrames; ++f) {
        auto* data = &input[f * w * h];
        auto* at = &output[f * slice];
        for (uint32_t level = 0; level < 6; ++level) {
            const uint32_t tile = 4u << level;
            for (uint32_t y = 0; y < (by >> level); ++y) for (uint32_t x = 0; x < (bx >> level); ++x) {
                float maximum = 0;
                for (uint32_t py = y * tile; py < (y + 1) * tile; ++py)
                    for (uint32_t px = x * tile; px < (x + 1) * tile; ++px)
                        maximum = std::max(maximum, data[std::min(h - 1, py) * w + std::min(w - 1, px)]);
                if (*at++ != maximum)
                    throw std::runtime_error(std::format("Depth mismatch at frame {}, mip {}, tile ({}, {})", f, level, x, y));
            }
        }
        Require(at[0] == 6, "All levels exposed in the culling descriptor");
        if (w >= 512) {
            const float expected[]{6, float(f == 0), 0, 0, 0, 0, 0, 0, float(f != 2), float(f == 0), 0, 0, 0};
            Require(std::equal(std::begin(expected), std::end(expected), at), "Conservative visibility and clipping");
        }
    }
    if (w >= 512) {
        TestDraws(gpu, pyramid, depth, upload, size);
        TestClusterLod(gpu, pyramid, depth, upload, size);
        TestStreaming(gpu, pyramid, depth, upload, size);
    }
    std::cout << "PASS " << w << 'x' << h << ", " << count * kFrames << " depth values";
    if (w >= 512) std::cout << ", 36 visibility probes, 27 culling tasks, 8 cross-workgroup LOD cuts, 14 streaming cuts";
    std::cout << '\n';
}
}

int main(int argc, char** argv) {
    try {
        Require(argc == 2, "Usage: OcclusionGpuTests <test asset directory>");
        labut2::set_engine_asset_directory(argv[1]);
        {
            Gpu gpu(argv[1], true);
            engine::OcclusionPyramid pyramid;
            Require(!pyramid.Configure(gpu.context, gpu.allocator, {0, 0}), "Reject empty extents");
            TestSize(gpu, pyramid, {1, 1});
            TestSize(gpu, pyramid, {7, 9}, true);
            TestSize(gpu, pyramid, {257, 193});
            TestSize(gpu, pyramid, {257, 193}, true); // Replace depth view at unchanged size.
            TestSize(gpu, pyramid, {1023, 513}, true);
            TestSize(gpu, pyramid, {1920, 1080});
            TestSize(gpu, pyramid, {2560, 1440});
            TestSunCascades(gpu);
        }
        Require(!Gpu::validationErrors, "Vulkan validation errors");
    } catch (const std::exception& error) {
        std::cerr << "FAILED " << error.what() << '\n';
        return 1;
    }
}
