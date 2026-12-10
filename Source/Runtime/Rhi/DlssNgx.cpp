#include "DlssNgx.hpp"
#include "vulkan_window.hpp"

#ifdef STEER_ENABLE_DLSS
#include "commands.hpp"
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <print>

namespace {
constexpr char kProjectId[] = "b28467e3-24b3-44c0-b08e-ee18511c3564";
constexpr char kEngineVersion[] = "1.0";

std::filesystem::path DlssDataDirectory() {
    std::error_code error;
    const auto temp = std::filesystem::temp_directory_path(error);
    if (error) return {};
    const auto data = temp / "SteerEngine-NGX";
    std::filesystem::create_directories(data, error);
    if (error) return {};
    return data;
}

NVSDK_NGX_FeatureDiscoveryInfo DlssDiscovery(const std::filesystem::path& data) {
    NVSDK_NGX_FeatureDiscoveryInfo info{};
    info.SDKVersion = NVSDK_NGX_Version_API;
    info.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    info.Identifier.v.ProjectDesc = {kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion};
    info.ApplicationDataPath = data.c_str();
    return info;
}

bool EnableExtensions(std::vector<const char*>& enabled, uint32_t count, VkExtensionProperties* required,
    const std::vector<VkExtensionProperties>& supported) {
    for (uint32_t i = 0; i < count; ++i) {
        if (std::ranges::none_of(supported, [&](const auto& ext) {
            return std::strcmp(ext.extensionName, required[i].extensionName) == 0;
        })) return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const auto* name = required[i].extensionName;
        if (std::ranges::none_of(enabled, [&](const char* ext) { return std::strcmp(ext, name) == 0; }))
            enabled.push_back(name);
    }
    return true;
}

// Link the NGX loader statically. The driver's NGX core and the feature DLL are
// loaded by the SDK, so native rendering can still start without either.
bool NgxSucceeded(NVSDK_NGX_Result result, const char* action) {
    if (NVSDK_NGX_SUCCEED(result)) return true;
    std::print(stderr, "[DLSS] {} failed (0x{:08x})\n", action, static_cast<unsigned>(result));
    return false;
}
}
#endif

namespace labut2 {
bool EnableDlssInstanceExtensions(std::vector<const char*>& enabled) {
#ifdef STEER_ENABLE_DLSS
    const auto data = DlssDataDirectory();
    if (data.empty()) return false;
    const auto discovery = DlssDiscovery(data);
    uint32_t count = 0;
    VkExtensionProperties* required = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&discovery, &count, &required))) return false;
    uint32_t availableCount = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &availableCount, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> supported(availableCount);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &availableCount, supported.data()) != VK_SUCCESS) return false;
    return EnableExtensions(enabled, count, required, supported);
#else
    return false;
#endif
}

bool EnableDlssDeviceExtensions(VkInstance instance, VkPhysicalDevice physical, std::vector<const char*>& enabled) {
#ifdef STEER_ENABLE_DLSS
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical, &props);
    if (props.vendorID != 0x10de) return false;
    const auto data = DlssDataDirectory();
    if (data.empty()) return false;
    const auto discovery = DlssDiscovery(data);
    uint32_t count = 0;
    VkExtensionProperties* required = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(
        instance, physical, &discovery, &count, &required))) return false;
    uint32_t availableCount = 0;
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &availableCount, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> supported(availableCount);
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &availableCount, supported.data()) != VK_SUCCESS) return false;
    return EnableExtensions(enabled, count, required, supported);
#else
    return false;
#endif
}

DlssNgx::~DlssNgx() { Shutdown(); }

void DlssNgx::Initialize(const VulkanWindow& window) {
#ifdef STEER_ENABLE_DLSS
    mStatus = "DLSS unavailable on the active GPU or driver";
    if (!window.dlssExtensionsEnabled) return;
    // Use a per-user writable log directory with an absolute path.
    const auto data = DlssDataDirectory();
    if (data.empty()) return;
    if (!NgxSucceeded(NVSDK_NGX_VULKAN_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM,
        kEngineVersion, data.c_str(), window.instance, window.physicalDevice, window.device,
        vkGetInstanceProcAddr, vkGetDeviceProcAddr), "Initialize NGX")) return;
    mDevice = window.device;
    NVSDK_NGX_Parameter* parameters = nullptr;
    if (!NgxSucceeded(NVSDK_NGX_VULKAN_GetCapabilityParameters(&parameters), "Query DLSS capabilities")) return;
    int supported = 0;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSampling_Available, &supported)) || !supported) {
        NVSDK_NGX_VULKAN_DestroyParameters(parameters);
        mStatus = "DLSS unavailable on the active GPU, driver or runtime";
        return;
    }
    mParameters = parameters;
    mStatus = "DLSS Quality and DLAA available";
#endif
}

bool DlssNgx::Configure(const VulkanWindow& window, DlssMode mode, VkExtent2D output, VkExtent2D& input) {
#ifdef STEER_ENABLE_DLSS
    auto* parameters = static_cast<NVSDK_NGX_Parameter*>(mParameters);
    if (!parameters) return false;
    const bool nativeAa = mode == DlssMode::Dlaa;
    const auto quality = nativeAa ? NVSDK_NGX_PerfQuality_Value_DLAA : NVSDK_NGX_PerfQuality_Value_MaxQuality;
    input = output;
    if (!nativeAa) {
        mStatus = "DLSS Quality is unavailable at this output size";
        uint32_t maxWidth{}, maxHeight{}, minWidth{}, minHeight{};
        float sharpness{};
        if (!NgxSucceeded(NGX_DLSS_GET_OPTIMAL_SETTINGS(parameters, output.width, output.height, quality,
            &input.width, &input.height, &maxWidth, &maxHeight, &minWidth, &minHeight, &sharpness), "Query Quality resolution")
            || !input.width || !input.height || input.width > output.width || input.height > output.height
            || (input.width == output.width && input.height == output.height)) return false;
    }

    mStatus = nativeAa ? "DLAA could not start" : "DLSS Quality could not start";
    const auto pool = create_command_pool(window, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT);
    const auto cmd = alloc_command_buffer(window, pool.handle);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &begin) != VK_SUCCESS) return false;
    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature = {input.width, input.height, output.width, output.height, quality};
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure
        | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_MVJittered;
    NVSDK_NGX_Handle* feature = nullptr;
    if (!NgxSucceeded(NGX_VULKAN_CREATE_DLSS_EXT1(window.device, cmd, 1, 1, &feature, parameters, &create),
        nativeAa ? "Create DLAA" : "Create DLSS Quality"))
        return false;
    mFeature = feature;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS || vkQueueSubmit(window.graphicsQueue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS
        || vkQueueWaitIdle(window.graphicsQueue) != VK_SUCCESS) {
        ReleaseFeature();
        return false;
    }
    mStatus = nativeAa ? "DLAA active" : "DLSS Quality active";
    return true;
#else
    return false;
#endif
}

bool DlssNgx::Evaluate(VkCommandBuffer cmd, Image color, Image depth, Image motion, Image output,
    VkExtent2D inputExtent, VkExtent2D outputExtent, float jitterX, float jitterY, bool reset) {
#ifdef STEER_ENABLE_DLSS
    const VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const VkImageSubresourceRange depthRange{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    constexpr auto hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    auto colorInput = NVSDK_NGX_Create_ImageView_Resource_VK(color.view, color.image, colorRange, hdrFormat,
        inputExtent.width, inputExtent.height, false);
    auto depthInput = NVSDK_NGX_Create_ImageView_Resource_VK(depth.view, depth.image, depthRange, VK_FORMAT_D32_SFLOAT,
        inputExtent.width, inputExtent.height, false);
    auto motionInput = NVSDK_NGX_Create_ImageView_Resource_VK(motion.view, motion.image, colorRange, VK_FORMAT_R16G16_SFLOAT,
        inputExtent.width, inputExtent.height, false);
    auto colorOutput = NVSDK_NGX_Create_ImageView_Resource_VK(output.view, output.image, colorRange, hdrFormat,
        outputExtent.width, outputExtent.height, true);
    NVSDK_NGX_VK_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = &colorInput;
    eval.Feature.pInOutput = &colorOutput;
    eval.pInDepth = &depthInput;
    eval.pInMotionVectors = &motionInput;
    eval.InRenderSubrectDimensions = {inputExtent.width, inputExtent.height};
    eval.InJitterOffsetX = jitterX;
    eval.InJitterOffsetY = jitterY;
    // Motion is in input pixels, including projection jitter.
    eval.InMVScaleX = eval.InMVScaleY = 1.f;
    eval.InPreExposure = eval.InExposureScale = 1.f;
    eval.InReset = reset;
    if (NgxSucceeded(NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, static_cast<NVSDK_NGX_Handle*>(mFeature),
        static_cast<NVSDK_NGX_Parameter*>(mParameters), &eval), "Evaluate DLSS/DLAA")) return true;
    mStatus = "DLSS/DLAA evaluation failed. Using native rendering";
#endif
    return false;
}

void DlssNgx::ReleaseFeature() {
#ifdef STEER_ENABLE_DLSS
    if (mFeature) NVSDK_NGX_VULKAN_ReleaseFeature(static_cast<NVSDK_NGX_Handle*>(mFeature));
    mFeature = nullptr;
#endif
}

void DlssNgx::Shutdown() {
#ifdef STEER_ENABLE_DLSS
    ReleaseFeature();
    if (mParameters) NVSDK_NGX_VULKAN_DestroyParameters(static_cast<NVSDK_NGX_Parameter*>(mParameters));
    if (mDevice) NVSDK_NGX_VULKAN_Shutdown1(mDevice);
    mParameters = nullptr;
    mDevice = VK_NULL_HANDLE;
#endif
}
}
