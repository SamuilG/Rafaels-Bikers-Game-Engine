#pragma once
#include "Runtime/Renderer/RenderUtilities/TransparencyAttachments.hpp"
// Headless tests execute the production IBL baker and PBR/composite shaders.
#include "Runtime/Renderer/RenderUtilities/Ibl.hpp"
#include "Runtime/Renderer/RenderUtilities/MaterialUniform.hpp"
#include "Runtime/Renderer/RenderUtilities/SkyboxAttachments.hpp"
#include "Runtime/Renderer/RenderUtilities/CompositeAttachments.hpp"
#include "Runtime/Renderer/RenderUtilities/RenderParameters.hpp"
#include "Runtime/Rhi/vkbuffer.hpp"
#include "Runtime/Rhi/load.hpp"
#include <glm/glm.hpp>
#include <stb_image.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Own the headless instance/device without the application's window setup.
namespace labut2 {
VulkanContext::VulkanContext() = default;
VulkanContext::~VulkanContext() = default;
}
namespace {
using Pixel = std::array<float, 4>;
void Require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
}
#define VK_CHECK(expression) Check((expression), #expression)
float Half(uint16_t bits) {
    const float sign = bits & 0x8000 ? -1.f : 1.f;
    const unsigned exponent = (bits >> 10) & 31, mantissa = bits & 1023;
    if (exponent == 31) return mantissa ? NAN : sign * INFINITY;
    return sign * (exponent ? std::ldexp(1.f + mantissa / 1024.f, int(exponent) - 15)
                           : std::ldexp(mantissa / 1024.f, -14));
}
class Gpu {
public:
    labut2::VulkanContext context;
    labut2::Allocator allocator;
    VkCommandPool pool{};
    VkCommandBuffer command{};
    std::string shaders;
    std::vector<labut2::Buffer> buffers;
    std::vector<labut2::ImageWithView> images;
    static inline uint32_t validationErrors = 0;
    VkDebugUtilsMessengerEXT messenger{};
    static VKAPI_ATTR VkBool32 VKAPI_CALL Debug(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
        if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
            ++validationErrors; std::cerr << "Validation: " << data->pMessage << '\n';
        }
        return VK_FALSE;
    }
    explicit Gpu(const char* directory, bool synchronization2 = false) : shaders(directory) {
        VK_CHECK(volkInitialize());
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Steer PBR GPU regression"; app.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; instance.pApplicationInfo = &app;
        uint32_t count{}; VK_CHECK(vkEnumerateInstanceLayerProperties(&count, nullptr));
        std::vector<VkLayerProperties> layers(count); VK_CHECK(vkEnumerateInstanceLayerProperties(&count, layers.data()));
        bool validation = std::any_of(layers.begin(), layers.end(), [](auto& l) { return std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0; });
        const char* layer = "VK_LAYER_KHRONOS_validation"; const char* extension = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        if (validation) { instance.enabledLayerCount = instance.enabledExtensionCount = 1; instance.ppEnabledLayerNames = &layer; instance.ppEnabledExtensionNames = &extension; }
        VK_CHECK(vkCreateInstance(&instance, nullptr, &context.instance)); volkLoadInstance(context.instance);
        if (validation) {
            VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
            debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
            debug.pfnUserCallback = Debug;
            VK_CHECK(vkCreateDebugUtilsMessengerEXT(context.instance, &debug, nullptr, &messenger));
        }
        VK_CHECK(vkEnumeratePhysicalDevices(context.instance, &count, nullptr));
        std::vector<VkPhysicalDevice> devices(count); VK_CHECK(vkEnumeratePhysicalDevices(context.instance, &count, devices.data()));
        Require(count > 0, "Vulkan device is available"); context.physicalDevice = devices.front();
        VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(context.physicalDevice, &props);
        std::cout << "GPU: " << props.deviceName << "; validation " << (validation ? "enabled" : "unavailable") << '\n';
        vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count); vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice, &count, families.data());
        while (context.graphicsFamilyIndex < count && !(families[context.graphicsFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++context.graphicsFamilyIndex;
        Require(context.graphicsFamilyIndex < count, "Graphics queue is available");
        VkPhysicalDeviceScalarBlockLayoutFeatures scalar{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES}; scalar.scalarBlockLayout = VK_TRUE;
        VkPhysicalDeviceVulkan13Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        features.synchronization2 = synchronization2;
        features.dynamicRendering = VK_TRUE; features.pNext = &scalar;
        float priority = 1;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = context.graphicsFamilyIndex; queue.queueCount = 1; queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; device.pNext = &features;
        VkPhysicalDeviceFeatures supported{}; vkGetPhysicalDeviceFeatures(context.physicalDevice, &supported);
        Require(supported.independentBlend, "Per-attachment skybox write masks are supported");
        VkPhysicalDeviceFeatures enabled{}; enabled.independentBlend = VK_TRUE; device.pEnabledFeatures = &enabled;
        device.queueCreateInfoCount = 1; device.pQueueCreateInfos = &queue;
        VK_CHECK(vkCreateDevice(context.physicalDevice, &device, nullptr, &context.device)); volkLoadDevice(context.device);
        vkGetDeviceQueue(context.device, context.graphicsFamilyIndex, 0, &context.graphicsQueue);
        allocator = labut2::create_allocator(context);
        VkCommandPoolCreateInfo p{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; p.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; p.queueFamilyIndex = context.graphicsFamilyIndex;
        VK_CHECK(vkCreateCommandPool(context.device, &p, nullptr, &pool));
        VkCommandBufferAllocateInfo c{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; c.commandPool = pool; c.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; c.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(context.device, &c, &command));
    }
    ~Gpu() {
        vkDeviceWaitIdle(context.device);
        images.clear(); buffers.clear(); allocator = {};
        vkDestroyCommandPool(context.device, pool, nullptr); vkDestroyDevice(context.device, nullptr);
        if (messenger) vkDestroyDebugUtilsMessengerEXT(context.instance, messenger, nullptr);
        vkDestroyInstance(context.instance, nullptr);
    }
    void Begin() {
        VK_CHECK(vkResetCommandBuffer(command, 0));
        VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; b.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(command, &b));
    }
    void Submit() {
        VK_CHECK(vkEndCommandBuffer(command));
        VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount = 1; s.pCommandBuffers = &command;
        VK_CHECK(vkQueueSubmit(context.graphicsQueue, 1, &s, VK_NULL_HANDLE)); VK_CHECK(vkQueueWaitIdle(context.graphicsQueue));
    }
    void Barrier(VkImage image, VkImageLayout from, VkImageLayout to, uint32_t levels = 1, uint32_t layers = 1,
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.oldLayout = from; b.newLayout = to;
        b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image; b.subresourceRange = {aspect, 0, levels, 0, layers};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    labut2::Buffer& Buffer(size_t size, VkBufferUsageFlags usage, const void* data = nullptr) {
        buffers.push_back(labut2::create_buffer(allocator, size, usage, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, VMA_MEMORY_USAGE_AUTO));
        auto& b = buffers.back();
        if (data) { void* mapped{}; VK_CHECK(vmaMapMemory(allocator.allocator, b.allocation, &mapped)); std::memcpy(mapped, data, size); vmaFlushAllocation(allocator.allocator, b.allocation, 0, size); vmaUnmapMemory(allocator.allocator, b.allocation); }
        return b;
    }
    labut2::DescriptorSetLayout CompositeLayout() {
        constexpr auto bindings = CompositeDescriptorBindings();
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = uint32_t(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout raw{};
        VK_CHECK(vkCreateDescriptorSetLayout(context.device, &info, nullptr, &raw));
        return labut2::DescriptorSetLayout(context.device, raw);
    }
    labut2::DescriptorSetLayout MaterialLayout() {
        std::array<VkDescriptorSetLayoutBinding, engine::kMaterialTextureCount + 1> bindings{};
        for (uint32_t i = 0; i < engine::kMaterialTextureCount; ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        bindings.back() = {engine::kMaterialTextureCount, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = uint32_t(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout raw{};
        VK_CHECK(vkCreateDescriptorSetLayout(context.device, &info, nullptr, &raw));
        return labut2::DescriptorSetLayout(context.device, raw);
    }
    void BindMaterialProperties(VkDescriptorSet set, const MaterialProperties& properties = MaterialProperties::Legacy()) {
        const engine::MaterialUniform uniform(properties);
        const auto buffer = Buffer(sizeof(uniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &uniform).buffer;
        const VkDescriptorBufferInfo info{buffer, 0, sizeof(uniform)};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = engine::kMaterialTextureCount;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
    }
    labut2::ImageWithView& Image(uint32_t size, VkFormat format, uint32_t layers = 1, bool cube = false) {
        return Image(VkExtent2D{size, size}, format, layers, cube);
    }
    labut2::ImageWithView& Image(VkExtent2D size, VkFormat format, uint32_t layers = 1, bool cube = false) {
        VkImageCreateInfo i{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; i.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        i.imageType = VK_IMAGE_TYPE_2D; i.format = format; i.extent = {size.width, size.height, 1}; i.mipLevels = 1; i.arrayLayers = layers;
        i.samples = VK_SAMPLE_COUNT_1_BIT; i.tiling = VK_IMAGE_TILING_OPTIMAL;
        i.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (format != VK_FORMAT_D32_SFLOAT) i.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        else i.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        VmaAllocationCreateInfo a{}; a.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkImage image{}; VmaAllocation allocation{}; VK_CHECK(vmaCreateImage(allocator.allocator, &i, &a, &image, &allocation, nullptr));
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; v.image = image; v.format = format;
        v.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        v.subresourceRange = {VkImageAspectFlags(format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, layers};
        VkImageView view{}; VK_CHECK(vkCreateImageView(context.device, &v, nullptr, &view));
        images.emplace_back(allocator.allocator, image, allocation, view); return images.back();
    }
    void Upload(VkImage image, uint32_t size, uint32_t layers, const void* pixels, size_t bytes, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
        VkBuffer staging = Buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, pixels).buffer;
        Begin(); Barrier(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, layers, aspect);
        VkBufferImageCopy copy{}; copy.imageSubresource = {aspect, 0, 0, layers}; copy.imageExtent = {size, size, 1};
        vkCmdCopyBufferToImage(command, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        Barrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, layers, aspect); Submit();
    }
    std::vector<Pixel> Read(VkImage image, uint32_t size, uint32_t mip = 0, uint32_t layers = 1, uint32_t levels = 1,
        VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, bool unorm = false) {
        auto& b = Buffer(size_t(size) * size * layers * (unorm ? 4 : 8), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        Begin(); Barrier(image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, levels, layers);
        VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, layers}; copy.imageExtent = {size, size, 1};
        vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b.buffer, 1, &copy);
        Barrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout, levels, layers); Submit();
        void* mapped{}; VK_CHECK(vmaMapMemory(allocator.allocator, b.allocation, &mapped));
        vmaInvalidateAllocation(allocator.allocator, b.allocation, 0, VK_WHOLE_SIZE);
        auto* halves = static_cast<uint16_t*>(mapped); std::vector<Pixel> pixels(size_t(size) * size * layers);
        for (size_t i = 0; i < pixels.size(); ++i) for (size_t c = 0; c < 4; ++c)
            pixels[i][c] = unorm ? static_cast<uint8_t*>(mapped)[i * 4 + c] / 255.f : Half(halves[i * 4 + c]);
        vmaUnmapMemory(allocator.allocator, b.allocation); return pixels;
    }
    labut2::Pipeline Pipeline(VkPipelineLayout layout, bool pbr, bool ldr = false, bool portal = false, bool skybox = false, bool gbuffer = false, bool lighting = false, bool geometryDepth = false,
        const char* fragment = nullptr, const TransparencyAttachments* transparency = nullptr, VkFormat outputFormat = VK_FORMAT_UNDEFINED,
        VkColorComponentFlags writeMask = 15, uint32_t colorCount = 0) {
        using Shader = labut2::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule>;
        std::array<Shader, 2> modules;
        VkPipelineShaderStageCreateInfo stages[2]{};
        const char* names[2] = {lighting ? "fullscreen.vert.spv" : skybox ? "skybox.vert.spv" : portal ? "portal.vert.spv" : pbr ? "default.vert.spv" : "fullscreen.vert.spv",
            fragment ? fragment : lighting ? "deferred_lighting.frag.spv" : gbuffer ? "gbuffer.frag.spv" : skybox ? "skybox.frag.spv" : portal ? "portal.frag.spv" : pbr ? "default.frag.spv" : "composite.frag.spv"};
        if (std::strcmp(names[1], "composite.frag.spv") == 0) names[0] = "composite.vert.spv";
        for (int i = 0; i < 2; ++i) {
            auto code = labut2::load_file_u32((shaders + "/" + names[i]).c_str());
            VkShaderModuleCreateInfo m{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; m.codeSize = code.size() * 4; m.pCode = code.data();
            VkShaderModule raw{}; VK_CHECK(vkCreateShaderModule(context.device, &m, nullptr, &raw)); modules[i] = Shader(context.device, raw);
            stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            stages[i].module = raw; stages[i].pName = "main";
        }
        VkBool32 ldrValue = ldr;
        VkSpecializationMapEntry entry{0, 0, sizeof(ldrValue)};
        VkSpecializationInfo specialization{1, &entry, sizeof(ldrValue), &ldrValue};
        if (pbr && !portal && !skybox && !gbuffer && !fragment) stages[1].pSpecializationInfo = &specialization;
        VkVertexInputBindingDescription binding{0, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attributes[] = {{0,0,VK_FORMAT_R32G32B32_SFLOAT,0}, {1,0,VK_FORMAT_R32G32_SFLOAT,12}, {2,0,VK_FORMAT_R32G32B32_SFLOAT,20}};
        VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        if (pbr) { vertex.vertexBindingDescriptionCount = 1; vertex.pVertexBindingDescriptions = &binding; vertex.vertexAttributeDescriptionCount = skybox ? 1 : 3; vertex.pVertexAttributeDescriptions = attributes; }
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.polygonMode = VK_POLYGON_MODE_FILL; raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState attachments[4]{}; for (auto& a : attachments) a.colorWriteMask = 15;
        const SkyboxAttachments skyboxAttachments(VK_FORMAT_R16G16B16A16_SFLOAT);
        if (skybox) std::copy(skyboxAttachments.blends.begin(),skyboxAttachments.blends.end(),attachments);
        attachments[0].colorWriteMask = writeMask;
        if (transparency) std::copy(transparency->blends.begin(),transparency->blends.end(),attachments);
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount = lighting ? 2 : gbuffer ? 4 : pbr && !ldr ? 3 : 1; blend.pAttachments = attachments;
        if (colorCount) blend.attachmentCount = colorCount;
        VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = states;
        VkFormat formats[4] = {ldr ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT};
        formats[3] = VK_FORMAT_R16G16B16A16_SFLOAT; if (skybox) std::copy(skyboxAttachments.formats.begin(),skyboxAttachments.formats.end(),formats);
        if (transparency) std::copy(transparency->formats.begin(),transparency->formats.end(),formats);
        if (outputFormat != VK_FORMAT_UNDEFINED) formats[0] = outputFormat;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; rendering.colorAttachmentCount = blend.attachmentCount; rendering.pColorAttachmentFormats = formats;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        if (skybox || gbuffer || geometryDepth) { depth.depthWriteEnable = skybox || transparency ? VK_FALSE : VK_TRUE; rendering.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT; depth.depthTestEnable = VK_TRUE; depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL; }
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.pNext = &rendering; info.layout = layout; info.stageCount = 2; info.pStages = stages;
        info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly; info.pViewportState = &viewport; info.pRasterizationState = &raster;
        info.pMultisampleState = &samples; info.pColorBlendState = &blend; info.pDynamicState = &dynamic;
        if (skybox || gbuffer || geometryDepth) info.pDepthStencilState = &depth;
        VkPipeline pipeline{}; VK_CHECK(vkCreateGraphicsPipelines(context.device, {}, 1, &info, nullptr, &pipeline)); return labut2::Pipeline(context.device, pipeline);
    }
};

} // namespace
