#include "commands.hpp"

#include "error.hpp"
#include "synch.hpp"
#include "to_string.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

// SOLUTION_TAGS: vulkan-(ex-[^1]|cw-.)

namespace labut2
{
	CommandPool create_command_pool( VulkanContext const& aContext, VkCommandPoolCreateFlags aFlags )
	{   // create command pool

		VkCommandPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
       		poolInfo.queueFamilyIndex = aContext.graphicsFamilyIndex;
		poolInfo.flags = aFlags;

		VkCommandPool cpool = VK_NULL_HANDLE;
		// create pool
		if( auto const res = vkCreateCommandPool( aContext.device, &poolInfo, nullptr, &cpool ); VK_SUCCESS != res )
		{
			throw Error( "Unable to create command pool\n"
				"vkCreateCommandPool() returned {}", to_string(res)
			);
		}

		return CommandPool( aContext.device, cpool );
	}

	VkCommandBuffer alloc_command_buffer( VulkanContext const& aContext, VkCommandPool aCmdPool )
	{   // allocate command buffer
		
		VkCommandBufferAllocateInfo cbufInfo{};
		cbufInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		cbufInfo.commandPool = aCmdPool;
		cbufInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cbufInfo.commandBufferCount = 1;

		VkCommandBuffer cbuff = VK_NULL_HANDLE;
		// allocate buffer
		if( auto const res = vkAllocateCommandBuffers( aContext.device, &cbufInfo, &cbuff ); VK_SUCCESS != res )
		{
			throw Error( "Unable to allocate command buffer\n"
				"vkAllocateCommandBuffers() returned {}", to_string(res)
			);
		}

		return cbuff;
	}

	namespace {
		void check_upload(VkResult result, const char* action) {
			if (result != VK_SUCCESS) throw Error("Upload batch: {} returned {}", action, to_string(result));
		}
	}

	UploadBatch::UploadBatch(const VulkanContext& context, VkCommandPool pool, const Allocator& allocator,
		VkDeviceSize stagingBudget)
		: mContext(context), mPool(pool), mAllocator(allocator), mBudget(std::max<VkDeviceSize>(4, stagingBudget)) {}

	UploadBatch::~UploadBatch() {
		if (mInFlight) vkQueueWaitIdle(mContext.graphicsQueue);
		if (mCommands) vkFreeCommandBuffers(mContext.device, mPool, 1, &mCommands);
	}

	VkCommandBuffer UploadBatch::Commands() {
		if (!mCommands) {
			mCommands = alloc_command_buffer(mContext, mPool);
			VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			check_upload(vkBeginCommandBuffer(mCommands, &begin), "vkBeginCommandBuffer");
		}
		return mCommands;
	}

	UploadBatch::Slice UploadBatch::ReserveStage(VkDeviceSize size) {
		if (!size || size > std::numeric_limits<std::size_t>::max() - 3)
			throw Error("Invalid upload data size {}", size);
		const VkDeviceSize aligned = (size + 3) & ~VkDeviceSize{3};
		if (mPages.empty() || aligned > mPages.back().capacity - mPages.back().used) {
			constexpr VkDeviceSize pageSize = 4 * 1024 * 1024;
			auto remaining = [&] { return mBudget - std::min(mBudget, mReserved); };
			// One oversized resource can use a dedicated page on its own.
			if (mReserved && aligned > remaining()) Finish();
			const auto capacity = std::max(aligned, std::min(pageSize, remaining()));
			auto buffer = create_buffer(mAllocator, capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
				VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
			VmaAllocationInfo info{};
			vmaGetAllocationInfo(mAllocator.allocator, buffer.allocation, &info);
			mPages.push_back({std::move(buffer), static_cast<unsigned char*>(info.pMappedData), capacity, 0});
			mReserved += capacity;
		}
		auto& page = mPages.back();
		const auto offset = page.used;
		page.used += aligned;
		return {page.buffer.buffer, offset, page.mapped + offset};
	}

	UploadBatch::Slice UploadBatch::Stage(const void* data, VkDeviceSize size) {
		if (!data) throw Error("Missing upload data");
		const auto slice = ReserveStage(size);
		std::memcpy(slice.mapped, data, static_cast<std::size_t>(size));
		return slice;
	}

	Buffer UploadBatch::UploadBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceSize tailBytes) {
		if (!data || size > std::numeric_limits<std::size_t>::max()) throw Error("Invalid buffer upload");
		const Segment segment{static_cast<const std::byte*>(data), static_cast<std::size_t>(size)};
		return UploadBuffer(std::span{&segment, 1}, usage, tailBytes);
	}

	Buffer UploadBatch::UploadBuffer(std::span<const Segment> segments, VkBufferUsageFlags usage, VkDeviceSize tailBytes) {
		VkDeviceSize size = 0;
		for (auto segment : segments) {
			if (segment.size() > std::numeric_limits<VkDeviceSize>::max() - size)
				throw Error("Buffer upload size overflow");
			size += segment.size();
		}
		if (tailBytes > std::numeric_limits<VkDeviceSize>::max() - size)
			throw Error("Streamed buffer size overflow");
		const auto source = ReserveStage(size);
		auto* dst = source.mapped;
		for (auto segment : segments) {
			if (segment.empty()) continue;
			std::memcpy(dst, segment.data(), segment.size());
			dst += segment.size();
		}
		auto buffer = create_buffer(mAllocator, size + tailBytes, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0,
			VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
		const auto command = Commands();
		const VkBufferCopy region{source.offset, 0, size};
		vkCmdCopyBuffer(command, source.buffer, buffer.buffer, 1, &region);
		VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
		VkAccessFlags2 reads = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
		if (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) {
			stages |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			reads |= VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
		}
		if (usage & VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR) {
			// Device-address vertex streams feed BLAS, probe and reflection hits.
			stages |= VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
				VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			reads |= VK_ACCESS_2_SHADER_READ_BIT;
		}
		buffer_barrier(command, buffer.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
			stages, reads);
		return buffer;
	}

	void UploadBatch::Finish() {
		if (!mCommands) return;
		for (const auto& page : mPages) {
			check_upload(vmaFlushAllocation(mAllocator.allocator, page.buffer.allocation, 0, page.used), "vmaFlushAllocation");
		}
		check_upload(vkEndCommandBuffer(mCommands), "vkEndCommandBuffer");
		if (!mFence.handle) mFence = create_fence(mContext.device);
		else check_upload(vkResetFences(mContext.device, 1, &mFence.handle), "vkResetFences");

		VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
		command.commandBuffer = mCommands;
		VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
		submit.commandBufferInfoCount = 1;
		submit.pCommandBufferInfos = &command;
		check_upload(vkQueueSubmit2(mContext.graphicsQueue, 1, &submit, mFence.handle), "vkQueueSubmit2");
		mInFlight = true;
		check_upload(vkWaitForFences(mContext.device, 1, &mFence.handle, VK_TRUE,
			std::numeric_limits<uint64_t>::max()), "vkWaitForFences");
		mInFlight = false;
		vkFreeCommandBuffers(mContext.device, mPool, 1, &mCommands);
		mCommands = VK_NULL_HANDLE;
		mPages.clear();
		mReserved = 0;
	}
}

