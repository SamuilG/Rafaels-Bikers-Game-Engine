#include "vkbuffer.hpp"

// SOLUTION_TAGS: vulkan-(ex-[^123]|cw-.)

#include <utility>

#include <cassert>

#include "error.hpp"
#include "to_string.hpp"


namespace labut2
{
	Buffer::Buffer() noexcept = default;

	Buffer::~Buffer()
	{
		if( VK_NULL_HANDLE != allocation )
		{
			assert( VK_NULL_HANDLE != mAllocator );
			assert( VK_NULL_HANDLE != buffer );
			vmaDestroyBuffer( mAllocator, buffer, allocation );
		}
	}

	Buffer Buffer::BorrowSlice(VkDeviceSize byteOffset) const noexcept
	{
		assert(buffer && allocation && offset == 0);
		Buffer view;
		view.buffer = buffer;
		view.offset = byteOffset;
		return view;
	}

	Buffer::Buffer( VmaAllocator aAllocator, VkBuffer aBuffer, VmaAllocation aAllocation ) noexcept
		: buffer( aBuffer )
		, allocation( aAllocation )
		, mAllocator( aAllocator )
	{}

	Buffer::Buffer( Buffer&& aOther ) noexcept
		: buffer( std::exchange( aOther.buffer, VK_NULL_HANDLE ) )
		, allocation( std::exchange( aOther.allocation, VK_NULL_HANDLE ) )
		, offset( std::exchange( aOther.offset, 0 ) )
		, mAllocator( std::exchange( aOther.mAllocator, VK_NULL_HANDLE ) )
	{}
	Buffer& Buffer::operator=( Buffer&& aOther ) noexcept
	{
		std::swap( buffer, aOther.buffer );
		std::swap( allocation, aOther.allocation );
		std::swap( offset, aOther.offset );
		std::swap( mAllocator, aOther.mAllocator );
		return *this;
	}
}

namespace labut2
{
	Buffer create_buffer( Allocator const& aAllocator, VkDeviceSize aSize, VkBufferUsageFlags aBufferUsage, VmaAllocationCreateFlags aMemoryFlags, VmaMemoryUsage aMemoryUsage )
	{
		// set buffer create info
		VkBufferCreateInfo bufferInfo{};
		bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bufferInfo.size = aSize;
		bufferInfo.usage = aBufferUsage;

        // set allocation info
		VmaAllocationCreateInfo allocInfo{};
		allocInfo.flags = aMemoryFlags;
		allocInfo.usage = aMemoryUsage;

        // create buffer and allocation
		VkBuffer buffer = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;

		if( auto const res = vmaCreateBuffer( aAllocator.allocator, &bufferInfo, &allocInfo, &buffer, &allocation, nullptr ); VK_SUCCESS != res )
		{
			throw Error( "Unable to allocate buffer.\n"
				"vmaCreateBuffer() returned {}", to_string(res)
			);
		}

        // return wrapped buffer
		return Buffer( aAllocator.allocator, buffer, allocation );
		
	}
}
