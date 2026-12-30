#include "context_helpers.hxx"

#include <algorithm>
#include <cstdlib>
#include <print>
#include <string_view>

#include "error.hpp"
#include "to_string.hpp"
//namespace lut = labut2;

// SOLUTION_TAGS: vulkan-(ex-[^1]|cw-.)

namespace labut2::detail
{
	// Buffer device addresses and descriptor indexing are core on Vulkan 1.4.
	// Ray queries require acceleration structures, but no ray tracing pipeline.
	static constexpr char const* rayExtensions[] = {
		VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
		VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
		VK_KHR_RAY_QUERY_EXTENSION_NAME,
	};

	bool supports_ray_queries(VkPhysicalDevice physical, std::unordered_set<std::string> const& extensions)
	{
		if (const char* value = std::getenv("STEER_DISABLE_RAY_QUERY"); value && std::string_view(value) == "1")
			return false;
		for (auto name : rayExtensions)
			if (!extensions.contains(name)) return false;

		// Volk loads the instance dispatch table before physical device selection.
		if (!vkGetBufferDeviceAddress || !vkCreateAccelerationStructureKHR || !vkDestroyAccelerationStructureKHR ||
			!vkGetAccelerationStructureBuildSizesKHR || !vkCmdBuildAccelerationStructuresKHR ||
			!vkGetAccelerationStructureDeviceAddressKHR) return false;
		VkFormatProperties positions{};
		vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R32G32B32_SFLOAT, &positions);
		if (!(positions.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR)) return false;

		VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
		VkPhysicalDeviceAccelerationStructureFeaturesKHR as{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
		VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &as};
		VkPhysicalDeviceVulkan13Features vk13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &vk12};
		VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &vk13};
		vkGetPhysicalDeviceFeatures2(physical, &supported);
		return vk13.maintenance4 && vk12.bufferDeviceAddress && as.accelerationStructure && query.rayQuery;
	}

	VkDevice create_device(VkPhysicalDevice physical, std::vector<std::uint32_t> const& queueFamilies,
		std::vector<char const*> extensions, VkPhysicalDeviceFeatures const& features, bool dlss, bool& rayQueries)
	{
		if (queueFamilies.empty()) throw Error("create_device(): no queues requested");

		const float priority = 1.f;
		std::vector<VkDeviceQueueCreateInfo> queues;
		for (auto family : queueFamilies)
			queues.push_back({VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority});

		const auto baseCount = extensions.size();
		if (rayQueries) {
			for (auto name : rayExtensions)
				if (std::ranges::find(extensions, std::string_view(name)) == extensions.end()) extensions.push_back(name);
		}

		VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
		query.rayQuery = VK_TRUE;
		VkPhysicalDeviceAccelerationStructureFeaturesKHR as{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
		as.accelerationStructure = VK_TRUE;
		VkPhysicalDeviceVulkan12Features supported12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
		VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &supported12};
		vkGetPhysicalDeviceFeatures2(physical, &supported);
		const VkBool32 dlssBufferDeviceAddress = dlss && supported12.bufferDeviceAddress;
		VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
		vk12.bufferDeviceAddress = dlssBufferDeviceAddress;
		vk12.drawIndirectCount = supported12.drawIndirectCount;
		VkPhysicalDeviceVulkan13Features vk13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &vk12};
		vk13.synchronization2 = VK_TRUE;
		vk13.dynamicRendering = VK_TRUE;
		VkPhysicalDeviceVulkan14Features vk14{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES, &vk13};
		vk14.maintenance5 = VK_TRUE;
		vk14.pushDescriptor = std::ranges::find(extensions, std::string_view(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) != extensions.end();

		VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &vk14};
		info.queueCreateInfoCount = std::uint32_t(queues.size());
		info.pQueueCreateInfos = queues.data();
		auto enabled = features;
		info.pEnabledFeatures = &enabled;
		info.ppEnabledExtensionNames = extensions.data();
		VkDevice device = VK_NULL_HANDLE;
		if (rayQueries) {
			// The optional ReSTIR GI fragment pass writes a reservoir per pixel.
			// Leave the other ray-query techniques available without this feature.
			enabled.fragmentStoresAndAtomics = supported.features.fragmentStoresAndAtomics;
			vk12.pNext = &as;
			vk12.bufferDeviceAddress = VK_TRUE;
			// Optional reflected-hit sampling reuses the raster material images.
			// Ray queries and the 16x16 fallback work without descriptor indexing.
			if (supported12.shaderSampledImageArrayNonUniformIndexing && supported12.runtimeDescriptorArray) {
				vk12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
				vk12.runtimeDescriptorArray = VK_TRUE;
			}
			vk13.maintenance4 = VK_TRUE; // LocalSizeId in SPIR-V 1.6 compute shaders.
			info.enabledExtensionCount = std::uint32_t(extensions.size());
			const auto result = vkCreateDevice(physical, &info, nullptr, &device);
			if (result == VK_SUCCESS) {
				std::print(stderr, "[Vulkan] Ray queries enabled\n");
				return device;
			}
			std::print(stderr, "[Vulkan] Ray query device failed ({}). Retrying without ray queries.\n", to_string(result));
			rayQueries = false;
			enabled = features;
			vk12.pNext = nullptr;
			vk12.shaderSampledImageArrayNonUniformIndexing = VK_FALSE;
			vk12.runtimeDescriptorArray = VK_FALSE;
			vk12.bufferDeviceAddress = dlssBufferDeviceAddress;
			vk13.maintenance4 = VK_FALSE;
		}
		info.enabledExtensionCount = std::uint32_t(baseCount);
		if (const auto result = vkCreateDevice(physical, &info, nullptr, &device); result != VK_SUCCESS)
			throw Error("Unable to create logical device\nvkCreateDevice() returned {}", to_string(result));
		return device;
	}

	std::unordered_set<std::string> get_instance_layers()
	{
		std::uint32_t numLayers = 0;
		if( auto const res = vkEnumerateInstanceLayerProperties( &numLayers, nullptr ); VK_SUCCESS != res )
		{
			throw Error( "Unable to enumerate layers\n"
				"vkEnumerateInstanceLayerProperties() returned {}\n", to_string(res)
			);
		}

		std::vector<VkLayerProperties> layers( numLayers );
		if( auto const res = vkEnumerateInstanceLayerProperties( &numLayers, layers.data() ); VK_SUCCESS != res )
		{
			throw Error( "Unable to get layer properties\n"
				"vkEnumerateInstanceLayerProperties() returned {}", to_string(res)
			);
		}

		std::unordered_set<std::string> res;
		for( auto const& layer : layers )
			res.insert( layer.layerName );

		return res;
	}
	std::unordered_set<std::string> get_instance_extensions()
	{
		std::uint32_t numExtensions = 0;
		if( auto const res = vkEnumerateInstanceExtensionProperties( nullptr, &numExtensions, nullptr ); VK_SUCCESS != res )
		{	
			throw Error( "Unable to enumerate extensions\n"
				"vkEnumerateInstanceExtensionProperties() returned {}", to_string(res)
			);
		}

		std::vector<VkExtensionProperties> extensions( numExtensions );
		if( auto const res = vkEnumerateInstanceExtensionProperties( nullptr, &numExtensions, extensions.data() ); VK_SUCCESS != res )
		{	
			throw Error( "Unable to get extension properties\n" 
				"vkEnumerateInstanceExtensionProperties() returned {}", to_string(res)
			);
		}

		std::unordered_set<std::string> res;
		for( auto const& extension : extensions )
			res.insert( extension.extensionName );

		return res;
	}

	VkInstance create_instance( std::vector<char const*> const& aEnabledLayers, std::vector<char const*> const& aEnabledExtensions, bool aEnableDebugUtils )
	{
		// Prepare debug messenger info
		VkDebugUtilsMessengerCreateInfoEXT debugInfo{};

		if( aEnableDebugUtils )
		{
			debugInfo.sType  = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
			debugInfo.messageSeverity  = /*VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT | */VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
			debugInfo.messageType      = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
			debugInfo.pfnUserCallback  = &debug_util_callback;
			debugInfo.pUserData        = nullptr;
		}

		// Prepare application info
		// The `apiVersion` is the *highest* version of Vulkan than the
		// application can use. We can therefore safely set it to 1.3, even if
		// we are not intending to use any 1.3 features (and want to run on
		// pre-1.3 implementations).
		VkApplicationInfo appInfo{};
		appInfo.sType  = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		appInfo.pApplicationName    = "COMP5892M-application";
		appInfo.applicationVersion  = 2025; // academic year of 2025/26
		appInfo.apiVersion          = VK_MAKE_API_VERSION( 0, 1, 4, 0 ); // Version 1.4

		// Create instance
		VkInstanceCreateInfo instanceInfo{};
		instanceInfo.sType  = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;

		instanceInfo.enabledLayerCount        = std::uint32_t(aEnabledLayers.size());
		instanceInfo.ppEnabledLayerNames      = aEnabledLayers.data();

		instanceInfo.enabledExtensionCount    = std::uint32_t(aEnabledExtensions.size());
		instanceInfo.ppEnabledExtensionNames  = aEnabledExtensions.data();

		instanceInfo.pApplicationInfo = &appInfo;

		if( aEnableDebugUtils )
		{
			debugInfo.pNext = instanceInfo.pNext;
			instanceInfo.pNext = &debugInfo; 
		}

		VkInstance instance;
		if( auto const res = vkCreateInstance( &instanceInfo, nullptr, &instance ); VK_SUCCESS != res )
		{
			throw Error( "Unable to create Vulkan instance\n"
				"vkCreateInstance() returned {}", to_string(res)
			);
		}

		return instance;
	}
}

namespace labut2::detail
{
	VkDebugUtilsMessengerEXT create_debug_messenger( VkInstance aInstance )
	{
		// Set up the debug messaging for the rest of the application
		VkDebugUtilsMessengerCreateInfoEXT debugInfo{};
		debugInfo.sType            = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		debugInfo.messageSeverity  = /*VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT | */ VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		debugInfo.messageType      = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		debugInfo.pfnUserCallback  = &debug_util_callback;
		debugInfo.pUserData        = nullptr;

		VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
		if( auto const res = vkCreateDebugUtilsMessengerEXT( aInstance, &debugInfo, nullptr, &messenger ); VK_SUCCESS != res )
		{
			throw Error( "Unable to set up debug messenger\n" 
				"vkCreateDebugUtilsMessengerEXT() returned {}", to_string(res)
			);
		}

		return messenger;
	}

	VKAPI_ATTR VkBool32 VKAPI_CALL debug_util_callback( VkDebugUtilsMessageSeverityFlagBitsEXT aSeverity, VkDebugUtilsMessageTypeFlagsEXT aType, VkDebugUtilsMessengerCallbackDataEXT const* aData, void* /*aUserPtr*/ )
	{
		std::print( stderr, "{} ({}): {} ({})\n{}\n--\n", to_string(aSeverity), message_type_flags(aType), aData->pMessageIdName, aData->messageIdNumber, aData->pMessage );

		return VK_FALSE;
	}
}

namespace labut2::detail
{
	std::unordered_set<std::string> get_device_extensions( VkPhysicalDevice aPhysicalDev )
	{
		std::uint32_t extensionCount = 0;
		if( auto const res = vkEnumerateDeviceExtensionProperties( aPhysicalDev, nullptr, &extensionCount, nullptr ); VK_SUCCESS != res )
		{
			throw Error( "Unable to get device extension count\n"
				"vkEnumerateDeviceExtensionProperties() returned {}", to_string(res)
			);
		}

		std::vector<VkExtensionProperties> extensions( extensionCount );
		if( auto const res = vkEnumerateDeviceExtensionProperties( aPhysicalDev, nullptr, &extensionCount, extensions.data() ); VK_SUCCESS != res )
		{
			throw Error( "Unable to get device extensions\n"
				"vkEnumerateDeviceExtensionProperties() returned {}", to_string(res)
			);
		}

		std::unordered_set<std::string> ret;
		for( auto const& ext : extensions )
			ret.emplace( ext.extensionName );

		return ret;
	}

	std::vector<char const*> check_required_device_features( VkPhysicalDevice aPhysicalDev )
	{
		VkPhysicalDeviceVulkan13Features vk13{};
		vk13.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
		
		VkPhysicalDeviceVulkan14Features vk14{};
		vk14.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
		vk14.pNext  = &vk13;

		VkPhysicalDeviceFeatures2 feat{};
		feat.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		feat.pNext  = &vk14;

		vkGetPhysicalDeviceFeatures2( aPhysicalDev, &feat );

		std::vector<char const*> missingFeat;
		if( !vk13.synchronization2 )
		{
			missingFeat.emplace_back( "synchronization2" );
		}
		if( !vk13.dynamicRendering )
		{
			missingFeat.emplace_back( "dynamicRendering" );
		}
		if( !vk14.maintenance5 )
		{
			missingFeat.emplace_back( "maintenance5" );
		}

		return missingFeat;
	}
}
