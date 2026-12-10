#pragma once

#include <volk/volk.h>
#include <vector>

namespace labut2 {
class VulkanWindow;
enum class DlssMode { Quality, Dlaa };

bool EnableDlssInstanceExtensions(std::vector<const char*>& enabled);
bool EnableDlssDeviceExtensions(VkInstance, VkPhysicalDevice, std::vector<const char*>& enabled);

class DlssNgx {
public:
    struct Image {
        VkImage image;
        VkImageView view;
    };

    DlssNgx() = default;
    ~DlssNgx();
    DlssNgx(const DlssNgx&) = delete;
    DlssNgx& operator=(const DlssNgx&) = delete;

    void Initialize(const VulkanWindow&);
    bool Configure(const VulkanWindow&, DlssMode, VkExtent2D output, VkExtent2D& input);
    bool Evaluate(VkCommandBuffer, Image color, Image depth, Image motion, Image output,
        VkExtent2D inputExtent, VkExtent2D outputExtent, float jitterX, float jitterY, bool reset);
    void ReleaseFeature(); // The caller waits for outstanding graphics work.
    void Shutdown();
    bool Available() const { return mParameters != nullptr; }
    const char* Status() const { return mStatus; }

private:
    VkDevice mDevice = VK_NULL_HANDLE;
    void* mParameters = nullptr;
    void* mFeature = nullptr;
    const char* mStatus = "DLSS SDK not included in this build";
};
}
