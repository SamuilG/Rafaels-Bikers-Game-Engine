#ifndef COMMANDS_HPP_DBB0D0EE_AC4E_44A8_800B_DE17E07E1536
#define COMMANDS_HPP_DBB0D0EE_AC4E_44A8_800B_DE17E07E1536
// SOLUTION_TAGS: vulkan-(ex-[^1]|cw-.)

#include <volk/volk.h>
#include <cstddef>
#include <span>
#include <vector>

#include "vkbuffer.hpp"
#include "vkobject.hpp"
#include "vulkan_context.hpp"

namespace labut2
{
	CommandPool create_command_pool( VulkanContext const&, VkCommandPoolCreateFlags = 0 );
	VkCommandBuffer alloc_command_buffer( VulkanContext const&, VkCommandPool );

	class Image;

	// Records uploads on the graphics queue. Destination resources must outlive
	// Finish(), including when a staging limit triggers a submission mid-batch.
	class UploadBatch {
	public:
		UploadBatch(const VulkanContext&, VkCommandPool, const Allocator&,
			VkDeviceSize stagingBudget = 64 * 1024 * 1024);
		~UploadBatch();
		UploadBatch(const UploadBatch&) = delete;
		UploadBatch& operator=(const UploadBatch&) = delete;

		// Optionally reserve a device-only tail for subsequent streamed copies.
		Buffer UploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceSize tailBytes = 0);
		// Concatenate disjoint CPU arrays directly into one mapped staging
		// slice. A geometry stream then needs one copy and one barrier.
		using Segment = std::span<const std::byte>;
		Buffer UploadBuffer(std::span<const Segment> segments, VkBufferUsageFlags usage, VkDeviceSize tailBytes = 0);
		// Tightly packed R8, RG8 or RGBA8. The format determines the source stride.
		Image UploadImage8(const void* pixels, uint32_t width, uint32_t height, VkFormat format);
		// A later upload can flush this command buffer. Call after all uploads
		// when appending rendering or readback commands to the final submission.
		VkCommandBuffer Commands();
		void Finish();

	private:
		struct Page {
			Buffer buffer;
			unsigned char* mapped;
			VkDeviceSize capacity, used;
		};
		struct Slice {
			VkBuffer buffer;
			VkDeviceSize offset;
			unsigned char* mapped;
		};
		Slice ReserveStage(VkDeviceSize size);
		Slice Stage(const void* data, VkDeviceSize size);

		const VulkanContext& mContext;
		VkCommandPool mPool;
		const Allocator& mAllocator;
		VkDeviceSize mBudget;
		VkDeviceSize mReserved = 0;
		std::vector<Page> mPages;
		Fence mFence;
		VkCommandBuffer mCommands = VK_NULL_HANDLE;
		bool mInFlight = false;
	};
}

#endif // COMMANDS_HPP_DBB0D0EE_AC4E_44A8_800B_DE17E07E1536
