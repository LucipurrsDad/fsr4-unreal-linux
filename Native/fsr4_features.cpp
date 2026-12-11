#include <vulkan/vk_layer.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

struct InstanceDispatch {
    VkInstance instance;
    PFN_vkGetInstanceProcAddr next;
    PFN_GetPhysicalDeviceProcAddr nextPhysical;
    uint32_t apiVersion;
    bool fsrProject;
};

struct DeviceDispatch {
    PFN_vkGetDeviceProcAddr next;
    bool fp8;
    // Queues created for AMD's frame generation swapchain and used by nothing else (count 0: none).
    uint32_t frameGenFamily = 0;
    uint32_t frameGenFirst = 0;
    uint32_t frameGenCount = 0;
};

std::mutex dispatchMutex;
std::unordered_map<const void*, InstanceDispatch> instances;
std::unordered_map<VkDevice, DeviceDispatch> devices;

// Vulkan's loader puts the same dispatch-table pointer at the head of an
// instance and its physical-device handles.
template <typename Handle>
const void* dispatchKey(Handle handle) {
    return *reinterpret_cast<void* const*>(handle);
}

template <typename Handle>
InstanceDispatch getInstance(Handle handle) {
    std::lock_guard lock(dispatchMutex);
    const auto it = instances.find(dispatchKey(handle));
    return it == instances.end() ? InstanceDispatch{} : it->second;
}

DeviceDispatch getDevice(VkDevice device) {
    std::lock_guard lock(dispatchMutex);
    const auto it = devices.find(device);
    return it == devices.end() ? DeviceDispatch{} : it->second;
}

template <typename T>
const T* find(const void* chain, VkStructureType type) {
    for (auto item = static_cast<const VkBaseInStructure*>(chain); item; item = item->pNext) {
        if (item->sType == type) return reinterpret_cast<const T*>(item);
    }
    return nullptr;
}

template <typename T>
T* linkInfo(const void* chain, VkStructureType type) {
    for (auto item = static_cast<const VkBaseInStructure*>(chain); item; item = item->pNext) {
        if (item->sType != type) continue;
        auto info = reinterpret_cast<const T*>(item);
        if (info->function == VK_LAYER_LINK_INFO) return const_cast<T*>(info);
    }
    return nullptr;
}

VkResult VKAPI_CALL createInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator,
                                  VkInstance* instance) {
    auto link = linkInfo<VkLayerInstanceCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!link || !link->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    auto next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    auto nextPhysical = link->u.pLayerInfo->pfnNextGetPhysicalDeviceProcAddr;
    auto create = reinterpret_cast<PFN_vkCreateInstance>(next(nullptr, "vkCreateInstance"));
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult result = create(info, allocator, instance);
    if (result == VK_SUCCESS) {
        const auto* app = info->pApplicationInfo;
        const char* project = std::getenv("UE_FSR4_VULKAN_LAYER_PROJECT");
        const bool fsrProject = project && app && app->pApplicationName && app->pEngineName &&
            std::strcmp(project, app->pApplicationName) == 0 &&
            std::strncmp(app->pEngineName, "UnrealEngine", sizeof("UnrealEngine") - 1) == 0;
        const auto apiVersion = app ? app->apiVersion : VK_API_VERSION_1_0;
        std::lock_guard lock(dispatchMutex);
        instances.emplace(dispatchKey(*instance), InstanceDispatch{*instance, next, nextPhysical, apiVersion, fsrProject});
    }
    return result;
}

void VKAPI_CALL destroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
    const auto dispatch = getInstance(instance);
    {
        std::lock_guard lock(dispatchMutex);
        instances.erase(dispatchKey(instance));
    }
    reinterpret_cast<PFN_vkDestroyInstance>(dispatch.next(instance, "vkDestroyInstance"))(instance, allocator);
}

struct FeatureChain {
    VkDeviceCreateInfo createInfo;
    std::vector<const char*> extensions;
    std::vector<VkExtensionProperties> available;
    VkPhysicalDevice physical;
    PFN_vkGetPhysicalDeviceFeatures2 query;
    bool ready = true;

    void require(bool enabled, const char* feature) {
        if (enabled) return;
        std::fprintf(stderr, "FSR 4.1.2 Vulkan device feature unavailable or disabled: %s\n", feature);
        ready = false;
    }

    template <typename T, typename... Fields>
    void enable(T& feature, const char* extension, Fields... fields) {
        const auto* existing = find<T>(createInfo.pNext, feature.sType);
        const char* name = extension ? extension : "promoted core feature";
        if (existing) {
            require(((existing->*fields == VK_TRUE) && ...), name);
            return;
        }
        const bool supported = !extension || std::any_of(available.begin(), available.end(), [&](const auto& item) {
            return std::strcmp(item.extensionName, extension) == 0;
        });
        if (!supported) {
            require(false, extension);
            return;
        }
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &feature};
        query(physical, &features);
        const bool enabled = ((feature.*fields == VK_TRUE) && ...);
        require(enabled, name);
        if (!enabled) return;

        // Only request the bits the FP8 shaders and bridge use.
        feature = T{feature.sType, const_cast<void*>(createInfo.pNext)};
        ((feature.*fields = VK_TRUE), ...);
        createInfo.pNext = &feature;
        if (extension && std::none_of(extensions.begin(), extensions.end(), [&](const char* name) {
                return std::strcmp(name, extension) == 0;
            })) {
            extensions.push_back(extension);
        }
    }
};

VkResult VKAPI_CALL createDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                               const VkAllocationCallbacks* allocator, VkDevice* device) {
    auto link = linkInfo<VkLayerDeviceCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    const auto dispatch = getInstance(physical);
    if (!link || !link->u.pLayerInfo || !dispatch.instance) return VK_ERROR_INITIALIZATION_FAILED;
    auto next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    auto nextDevice = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    auto create = reinterpret_cast<PFN_vkCreateDevice>(next(dispatch.instance, "vkCreateDevice"));
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    if (!dispatch.fsrProject) {
        const VkResult result = create(physical, info, allocator, device);
        if (result == VK_SUCCESS) {
            std::lock_guard lock(dispatchMutex);
            devices.emplace(*device, DeviceDispatch{nextDevice, false});
        }
        return result;
    }
    // Frame generation: AMD's swapchain presents, composes and acquires from its own threads, on queues the engine
    // does not use. Unreal only creates the queue families it uses itself (on RADV: the one graphics queue), so
    // UE_FSR_FRAME_GENERATION_QUEUES=1 adds three queues of a compute family the engine left out.
    VkDeviceCreateInfo withQueues = *info;
    std::vector<VkDeviceQueueCreateInfo> queueInfos;
    static const float queuePriorities[3] = {1.f, 1.f, 1.f};
    DeviceDispatch frameGen{};
    const char* wantQueues = std::getenv("UE_FSR_FRAME_GENERATION_QUEUES");
    if (wantQueues && wantQueues[0] == '1') {
        auto familyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
            next(dispatch.instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
        uint32_t familyCount = 0;
        familyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        familyProperties(physical, &familyCount, families.data());
        queueInfos.assign(info->pQueueCreateInfos, info->pQueueCreateInfos + info->queueCreateInfoCount);
        for (uint32_t family = 0; family < familyCount && !frameGen.frameGenCount; ++family) {
            const bool used = std::any_of(queueInfos.begin(), queueInfos.end(), [&](const auto& q) { return q.queueFamilyIndex == family; });
            if (used || !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) || families[family].queueCount < 3) continue;
            VkDeviceQueueCreateInfo extra{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
            extra.queueFamilyIndex = family;
            extra.queueCount = 3;
            extra.pQueuePriorities = queuePriorities;
            queueInfos.push_back(extra);
            frameGen.frameGenFamily = family;
            frameGen.frameGenCount = 3;
        }
        if (frameGen.frameGenCount) {
            withQueues.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
            withQueues.pQueueCreateInfos = queueInfos.data();
            info = &withQueues;
        }
        std::fprintf(stderr, "FSR frame generation queues: %s\n", frameGen.frameGenCount ? "3 queues of an unused compute family added"
            : "no unused compute family with 3 queues on this GPU");
    }
    auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(next(dispatch.instance, "vkGetPhysicalDeviceProperties"));
    VkPhysicalDeviceProperties gpu{};
    properties(physical, &gpu);

    FeatureChain chain{*info, {}, {}, physical,
        reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(next(dispatch.instance, "vkGetPhysicalDeviceFeatures2"))};
    chain.ready = gpu.vendorID == 0x1002 && dispatch.apiVersion >= VK_API_VERSION_1_3 &&
        gpu.apiVersion >= VK_API_VERSION_1_3 && chain.query;

    VkPhysicalDeviceCooperativeMatrixFeaturesKHR matrix{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
    VkPhysicalDeviceCooperativeMatrixMaintenance1FeaturesEXT conversions{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_MAINTENANCE_1_FEATURES_EXT};
    VkPhysicalDeviceShaderFloat8FeaturesEXT float8{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT};
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR derivatives{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR};
    VkPhysicalDeviceVulkanMemoryModelFeatures memoryModel{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES};
    VkPhysicalDeviceVariablePointersFeatures pointers{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES};
    VkPhysicalDevice16BitStorageFeatures storage16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    VkPhysicalDeviceShaderFloat16Int8Features arithmetic{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
    VkPhysicalDeviceSubgroupSizeControlFeatures subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES};
    if (chain.ready) {
        if (info->enabledExtensionCount) {
            chain.extensions.assign(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
        }
        auto enumerate = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
            next(dispatch.instance, "vkEnumerateDeviceExtensionProperties"));
        uint32_t count = 0;
        if (enumerate(physical, nullptr, &count, nullptr) == VK_SUCCESS) {
            chain.available.resize(count);
            const auto result = enumerate(physical, nullptr, &count, chain.available.data());
            if (result == VK_SUCCESS) chain.available.resize(count);
            else chain.available.clear();
        }

        const auto* core = info->pEnabledFeatures;
        if (auto features = find<VkPhysicalDeviceFeatures2>(info->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)) {
            core = &features->features;
        }
        chain.require(core && core->shaderInt16 && core->shaderStorageImageExtendedFormats &&
            core->shaderStorageImageReadWithoutFormat && core->shaderStorageImageWriteWithoutFormat,
            "shaderInt16/storage image extended formats and formatless reads/writes");
        chain.enable(matrix, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME, &decltype(matrix)::cooperativeMatrix);
        chain.enable(conversions, VK_EXT_COOPERATIVE_MATRIX_MAINTENANCE_1_EXTENSION_NAME, &decltype(conversions)::cooperativeMatrixConversions);
        chain.enable(float8, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME, &decltype(float8)::shaderFloat8, &decltype(float8)::shaderFloat8CooperativeMatrix);
        chain.enable(derivatives, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME, &decltype(derivatives)::computeDerivativeGroupLinear);

        if (auto core11 = find<VkPhysicalDeviceVulkan11Features>(info->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)) {
            chain.require(core11->variablePointers && core11->variablePointersStorageBuffer && core11->storageBuffer16BitAccess,
                "variable pointers/16-bit storage buffer access");
        } else {
            chain.enable(pointers, nullptr, &decltype(pointers)::variablePointers, &decltype(pointers)::variablePointersStorageBuffer);
            chain.enable(storage16, nullptr, &decltype(storage16)::storageBuffer16BitAccess);
        }
        if (auto core12 = find<VkPhysicalDeviceVulkan12Features>(info->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)) {
            chain.require(core12->vulkanMemoryModel && core12->vulkanMemoryModelDeviceScope &&
                core12->shaderInt8 && core12->shaderFloat16, "Vulkan memory model with device scope/INT8/FP16");
        } else {
            chain.enable(memoryModel, nullptr, &decltype(memoryModel)::vulkanMemoryModel, &decltype(memoryModel)::vulkanMemoryModelDeviceScope);
            chain.enable(arithmetic, nullptr, &decltype(arithmetic)::shaderInt8, &decltype(arithmetic)::shaderFloat16);
        }
        if (auto core13 = find<VkPhysicalDeviceVulkan13Features>(info->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)) {
            chain.require(core13->subgroupSizeControl, "subgroup size control");
        } else {
            chain.enable(subgroup, nullptr, &decltype(subgroup)::subgroupSizeControl);
        }
    }

    chain.createInfo.enabledExtensionCount = static_cast<uint32_t>(chain.extensions.size());
    chain.createInfo.ppEnabledExtensionNames = chain.extensions.data();
    VkResult result = create(physical, chain.ready ? &chain.createInfo : info, allocator, device);
    if (result != VK_SUCCESS && frameGen.frameGenCount) {
        // never let the extra queues cost the game its device
        std::fprintf(stderr, "FSR frame generation queues: device creation failed with them (%d), retrying without\n", result);
        frameGen = DeviceDispatch{};
        chain.createInfo.queueCreateInfoCount = withQueues.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size() - 1);
        result = create(physical, chain.ready ? &chain.createInfo : &withQueues, allocator, device);
    }
    std::fprintf(stderr, "FSR 4.1.2 Vulkan features %s for %s (vkCreateDevice=%d)\n",
        chain.ready && result == VK_SUCCESS ? "enabled" : "not enabled", gpu.deviceName, result);
    if (result == VK_SUCCESS) {
        std::lock_guard lock(dispatchMutex);
        frameGen.next = nextDevice;
        frameGen.fp8 = chain.ready;
        devices.emplace(*device, frameGen);
    }
    return result;
}

void VKAPI_CALL destroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    const auto dispatch = getDevice(device);
    {
        std::lock_guard lock(dispatchMutex);
        devices.erase(device);
    }
    reinterpret_cast<PFN_vkDestroyDevice>(dispatch.next(device, "vkDestroyDevice"))(device, allocator);
}

PFN_vkVoidFunction VKAPI_CALL getDeviceProcAddr(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(getDeviceProcAddr);
    if (std::strcmp(name, "vkDestroyDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(destroyDevice);
    if (!device) return nullptr;
    const auto dispatch = getDevice(device);
    return dispatch.next ? dispatch.next(device, name) : nullptr;
}

PFN_vkVoidFunction VKAPI_CALL getInstanceProcAddr(VkInstance instance, const char* name) {
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(getInstanceProcAddr);
    if (std::strcmp(name, "vkCreateInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(createInstance);
    if (!instance) return nullptr;
    if (std::strcmp(name, "vkDestroyInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(destroyInstance);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(getDeviceProcAddr);
    if (std::strcmp(name, "vkCreateDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(createDevice);
    if (std::strcmp(name, "vkDestroyDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(destroyDevice);
    const auto dispatch = getInstance(instance);
    return dispatch.next ? dispatch.next(instance, name) : nullptr;
}

PFN_vkVoidFunction VKAPI_CALL getPhysicalDeviceProcAddr(VkInstance instance, const char* name) {
    const auto dispatch = getInstance(instance);
    return dispatch.nextPhysical ? dispatch.nextPhysical(instance, name) : nullptr;
}

} // namespace

extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* info) {
    if (!info || info->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT || info->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;
    info->loaderLayerInterfaceVersion = 2;
    info->pfnGetInstanceProcAddr = getInstanceProcAddr;
    info->pfnGetDeviceProcAddr = getDeviceProcAddr;
    info->pfnGetPhysicalDeviceProcAddr = getPhysicalDeviceProcAddr;
    return VK_SUCCESS;
}

// The queues added for frame generation: family, first index, count (0 when none were added). Returns count.
extern "C" __attribute__((visibility("default"))) uint32_t ffxvkFrameGenerationQueues(VkDevice device, uint32_t* family, uint32_t* first) {
    const auto dispatch = getDevice(device);
    if (family) *family = dispatch.frameGenFamily;
    if (first) *first = dispatch.frameGenFirst;
    return dispatch.frameGenCount;
}
extern "C" __attribute__((visibility("default"))) bool ffxvkFp8Enabled(VkDevice device) {
    return getDevice(device).fp8;
}
