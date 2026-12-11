// FSR frame generation on Vulkan (Linux). See FFXVulkanFrameGeneration.cpp.
#pragma once

#include "FFXSharedBackend.h"
#include "vk/ffx_api_vk.h"

namespace FFXVulkanFrameGeneration
{
	// Whether this run asked for the frame generation swapchain (startup setting; standalone game only).
	bool IsRequested();
	// After the Vulkan device exists and before the game's swapchain: replaces Unreal's swapchain entry points.
	void Install(const FFXUpscaleApi& Api, const VkDeviceContext& Device, void* BridgeLibrary, void* LayerLibrary, bool bMLFeatures);
	// From the FSR upscaler pass, on the RHI thread, after the upscale dispatch of the frame.
	void Prepare(const ffxDispatchDescUpscale& Upscale, const FFXFrameGenerationView& View);
	// Engine exit: frame generation off and its context destroyed (the swapchain goes with Unreal's viewport).
	void Shutdown();
}
