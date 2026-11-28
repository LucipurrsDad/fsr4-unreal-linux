#include "FFXSharedBackend.h"
#include "FFXFSR.h"
#include "HAL/PlatformProcess.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "IVulkanDynamicRHI.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "vk/ffx_api_vk.h"

DEFINE_LOG_CATEGORY_STATIC(LogFSRVulkan, Log, All);

namespace
{
constexpr uint64 Fsr412Id = 0xf5a5ca1e01001002;

FString GetRuntimePath()
{
	return FPaths::ConvertRelativePathToFull(
		IPluginManager::Get().FindPlugin(TEXT("FSR"))->GetBaseDir() / TEXT("Binaries/ThirdParty/Linux"));
}

class FFXVulkanBackend final : public IFFXSharedBackend
{
public:
	bool Init(FString& OutError) override
	{
		if (Bridge)
		{
			return true;
		}

		IVulkanDynamicRHI& RHI = *GetIVulkanDynamicRHI();
		const FString Path = GetRuntimePath();

		void* Layer = FPlatformProcess::GetDllHandle(*(Path / TEXT("libffx_fsr4_features.so")));
		auto FeaturesEnabled = Layer ? reinterpret_cast<bool (*)(VkDevice)>(
			FPlatformProcess::GetDllExport(Layer, TEXT("ffxvkFp8Enabled"))) : nullptr;
		const bool bHasFeatures = FeaturesEnabled && FeaturesEnabled(RHI.RHIGetVkDevice());
		if (Layer)
		{
			FPlatformProcess::FreeDllHandle(Layer);
		}
		if (!bHasFeatures)
		{
			OutError = FString::Printf(TEXT("FP8 features were not enabled at Vulkan device creation. Check the layer manifest and library in %s, Vulkan loader support, and the GPU feature log."), *Path);
			return false;
		}

		Device = {RHI.RHIGetVkDevice(), RHI.RHIGetVkPhysicalDevice(),
			reinterpret_cast<PFN_vkGetDeviceProcAddr>(RHI.RHIGetVkInstanceProcAddr("vkGetDeviceProcAddr"))};
		auto Properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(RHI.RHIGetVkInstanceProcAddr("vkGetPhysicalDeviceProperties2"));
		VkPhysicalDeviceDriverProperties Driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
		VkPhysicalDeviceProperties2 GPU{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &Driver};
		Properties(Device.vkPhysicalDevice, &GPU);
		UE_LOG(LogFSRVulkan, Display, TEXT("GPU %hs (0x%04x:0x%04x), Vulkan driver %hs (%hs)"),
			GPU.properties.deviceName, GPU.properties.vendorID, GPU.properties.deviceID, Driver.driverName, Driver.driverInfo);
		TimestampPeriod = GPU.properties.limits.timestampPeriod;
		auto QueueProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
			RHI.RHIGetVkInstanceProcAddr("vkGetPhysicalDeviceQueueFamilyProperties"));
		uint32 QueueCount = 0;
		QueueProperties(Device.vkPhysicalDevice, &QueueCount, nullptr);
		TArray<VkQueueFamilyProperties> Queues;
		Queues.SetNum(QueueCount);
		QueueProperties(Device.vkPhysicalDevice, &QueueCount, Queues.GetData());
		TimestampBits = Queues[RHI.RHIGetGraphicsQueueFamilyIndex()].timestampValidBits;
		CreatePool = VulkanProc<PFN_vkCreateQueryPool>("vkCreateQueryPool");
		DestroyPool = VulkanProc<PFN_vkDestroyQueryPool>("vkDestroyQueryPool");
		GetTimestamps = VulkanProc<PFN_vkGetQueryPoolResults>("vkGetQueryPoolResults");
		ResetTimestamps = VulkanProc<PFN_vkCmdResetQueryPool>("vkCmdResetQueryPool");
		WriteTimestamp = VulkanProc<PFN_vkCmdWriteTimestamp>("vkCmdWriteTimestamp");

		UE_LOG(LogFSRVulkan, Display, TEXT("Vulkan device has enabled FP8, cooperative matrix conversions and required shader features"));

		Bridge = FPlatformProcess::GetDllHandle(*(Path / TEXT("libffx_vk_linux.so")));
		if (!Bridge)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("Cannot load %s/libffx_vk_linux.so or one of its dependencies"), *Path);
		}

		// Keep the bridge loaded for the process lifetime: deferred RHI deletion can
		// destroy FSR contexts after the temporal upscaler has shut down.
		auto Load = Export<int (*)(const char*)>(TEXT("ffxvkLoad"));
		auto Error = Export<const char* (*)()>(TEXT("ffxvkError"));
		auto SetModel = Export<int (*)(const char*)>(TEXT("ffxvkFsr4Model"));
		Create = Export<decltype(&::ffxCreateContext)>(TEXT("ffxCreateContext"));
		Destroy = Export<decltype(&::ffxDestroyContext)>(TEXT("ffxDestroyContext"));
		Query = Export<decltype(&::ffxQuery)>(TEXT("ffxQuery"));
		Dispatch = Export<decltype(&::ffxDispatch)>(TEXT("ffxDispatch"));
		Configure = Export<decltype(&::ffxConfigure)>(TEXT("ffxConfigure"));
		if (Load(TCHAR_TO_UTF8(*Path)) != 0 || SetModel(nullptr) != 0)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("Cannot load AMD SDK 2.4.0 Vulkan provider from %s: %hs"), *Path, Error());
		}

		uint64_t Count = 0;
		ffxQueryDescGetVersions Versions{};
		Versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
		Versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
		Versions.device = &Device;
		Versions.outputCount = &Count;
		const auto Result = Query(nullptr, &Versions.header);
		if (Result != FFX_API_RETURN_OK || Count == 0 || Count > 256)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("FSR 4.1.2 provider enumeration failed: result=%u, count=%llu"), Result, static_cast<unsigned long long>(Count));
		}
		TArray<uint64_t> Ids;
		TArray<const char*> Names;
		Ids.SetNumZeroed(static_cast<int32>(Count));
		Names.SetNumZeroed(static_cast<int32>(Count));
		Versions.versionIds = Ids.GetData();
		Versions.versionNames = Names.GetData();
		if (Query(nullptr, &Versions.header) != FFX_API_RETURN_OK || Count > uint64(Ids.Num()) ||
			!Ids.Contains(Fsr412Id))
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("AMD FSR 4.1.2 (provider f5a5ca1e01001002) was requested but is unavailable"));
		}
		return true;
	}

	ffxReturnCode_t ffxCreateContext(ffxContext* Context, ffxCreateContextDescHeader* Header) override
	{
		FScopeLock Lock(&ApiMutex);
		ffxOverrideVersion Override{};
		Override.header = {FFX_API_DESC_TYPE_OVERRIDE_VERSION, Header->pNext};
		Override.versionId = Fsr412Id;
		ffxCreateBackendVKDesc Backend{};
		Backend.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK, &Override.header};
		Backend.deviceContext = Device;
		auto Upscale = *reinterpret_cast<ffxCreateContextDescUpscale*>(Header);
		Upscale.header.pNext = &Backend.header;

		const auto Result = Create(Context, &Upscale.header, nullptr);
		UE_LOG(LogFSRVulkan, Display, TEXT("Requested AMD FSR 4.1.2; context result=%u for %ux%u -> %ux%u"),
			Result, Upscale.maxRenderSize.width, Upscale.maxRenderSize.height,
			Upscale.maxUpscaleSize.width, Upscale.maxUpscaleSize.height);
		if (Result != FFX_API_RETURN_OK)
		{
			return Result;
		}
		ffxQueryGetProviderVersion Active{};
		Active.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
		const auto QueryResult = Query(Context, &Active.header);
		if (QueryResult != FFX_API_RETURN_OK || Active.versionId != Fsr412Id)
		{
			Destroy(Context, nullptr);
			UE_LOG(LogFSRVulkan, Error, TEXT("FSR 4.1.2 provider verification failed: query=%u id=%016llx"),
				QueryResult, static_cast<unsigned long long>(Active.versionId));
			return FFX_API_RETURN_NO_PROVIDER;
		}
		UE_LOG(LogFSRVulkan, Display, TEXT("Active provider: AMD FSR %hs (0x%016llx)"), Active.versionName,
			static_cast<unsigned long long>(Active.versionId));
		auto& Timer = Timers.Add(*Context);
		if (TimestampBits)
		{
			VkQueryPoolCreateInfo Info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
			Info.queryType = VK_QUERY_TYPE_TIMESTAMP;
			Info.queryCount = 2;
			VkQueryPool Pool = VK_NULL_HANDLE;
			if (CreatePool(Device.vkDevice, &Info, nullptr, &Pool) == VK_SUCCESS)
			{
				Timer.Pool = Pool;
			}
		}
		return Result;
	}

	ffxReturnCode_t ffxDestroyContext(ffxContext* Context) override
	{
		FScopeLock Lock(&ApiMutex);
		FDispatchTimer Timer;
		if (!Timers.RemoveAndCopyValue(*Context, Timer))
		{
			*Context = nullptr;
			return FFX_API_RETURN_OK;
		}
		if (Timer.Pool)
		{
			DestroyPool(Device.vkDevice, Timer.Pool, nullptr);
		}
		const auto Result = Destroy(Context, nullptr);
		UE_LOG(LogFSRVulkan, Verbose, TEXT("FSR 4.1.2 context destruction result=%u"), Result);
		return Result;
	}

	ffxReturnCode_t ffxConfigure(ffxContext* Context, const ffxConfigureDescHeader* Header) override
	{
		FScopeLock Lock(&ApiMutex);
		return Configure(Context, Header);
	}

	ffxReturnCode_t ffxQuery(ffxContext* Context, ffxQueryDescHeader* Header) override
	{
		FScopeLock Lock(&ApiMutex);
		return Query(Context, Header);
	}

	ffxReturnCode_t ffxDispatch(ffxContext* Context, const ffxDispatchDescHeader* Header, const FGPUFenceRHIRef& CompletionFence) override
	{
		FScopeLock Lock(&ApiMutex);
		const auto& Params = *reinterpret_cast<const ffxDispatchDescUpscale*>(Header);
		const auto Cmd = reinterpret_cast<VkCommandBuffer>(Params.commandList);
		FDispatchTimer* Timer = Timers.Find(*Context);
		if (Timer && Timer->Fence && Timer->Fence->Poll())
		{
			uint64 Ticks[2]{};
			if (GetTimestamps(Device.vkDevice, Timer->Pool, 0, 2, sizeof(Ticks), Ticks,
				sizeof(uint64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
			{
				const uint64 Mask = MAX_uint64 >> (64 - TimestampBits);
				const double Ms = double((Ticks[1] - Ticks[0]) & Mask) * TimestampPeriod / 1e6;
				UE_LOG(LogFSRVulkan, Display, TEXT("FSR 4.1.2 GPU dispatch: %.3f ms"), Ms);
				Timer->Fence.SafeRelease();
			}
		}
		// Sample once after the context has warmed up. The pool stays alive until
		// the context's GPU fences have completed.
		const bool Sample = Timer && Timer->Pool && Timer->Frame++ == 7;
		if (Sample)
		{
			ResetTimestamps(Cmd, Timer->Pool, 0, 2);
			WriteTimestamp(Cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, Timer->Pool, 0);
		}
		const auto Result = Dispatch(Context, Header);
		if (Sample)
		{
			WriteTimestamp(Cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, Timer->Pool, 1);
			Timer->Fence = CompletionFence;
		}
		if (Result || Params.reset)
		{
			UE_LOG(LogFSRVulkan, Display, TEXT("FSR 4.1.2 dispatch=%u reset=%d, %ux%u -> %ux%u"), Result, Params.reset,
				Params.renderSize.width, Params.renderSize.height, Params.upscaleSize.width, Params.upscaleSize.height);
		}
		return Result;
	}

	FfxApiResource GetNativeResource(FRHITexture* Texture, FfxApiResourceState State) override
	{
		const auto& Desc = Texture->GetDesc();
		auto* RHI = GetIVulkanDynamicRHI();
		const VkImage Image = RHI->RHIGetVkImage(Texture);
		VkImageCreateInfo Info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		Info.imageType = VK_IMAGE_TYPE_2D;
		Info.format = RHI->RHIGetViewVkFormat(Texture);
		Info.extent = {uint32(Desc.Extent.X), uint32(Desc.Extent.Y), 1};
		Info.mipLevels = Desc.NumMips;
		Info.arrayLayers = Desc.ArraySize;
		Info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
		if (EnumHasAnyFlags(Desc.Flags, TexCreate_UAV))
		{
			Info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
		}
		const auto Resource = ffxApiGetImageResourceDescriptionVK(Image, Info, 0);
		if (Resource.format == FFX_API_SURFACE_FORMAT_UNKNOWN)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("FSR input has unsupported VkFormat %d"), Info.format);
		}
		return ffxApiGetResourceVK(reinterpret_cast<void*>(Image), Resource, State);
	}

	FfxCommandList GetNativeCommandBuffer(FRHICommandListImmediate&, FRHITexture*) override
	{
		return GetIVulkanDynamicRHI()->RHIGetActiveVkCommandBuffer();
	}

	void Flush(FRHITexture*, FRHICommandListImmediate& RHICmdList) override
	{
		RHICmdList.EnqueueLambda([](FRHICommandListImmediate&)
		{
			auto* RHI = GetIVulkanDynamicRHI();
			RHI->RHIFinishExternalComputeWork(RHI->RHIGetActiveVkCommandBuffer());
		});
	}

	void Shutdown()
	{
		if (!Bridge)
		{
			return;
		}
		ENQUEUE_RENDER_COMMAND(FFXVulkanShutdown)([this](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			FScopeLock Lock(&ApiMutex);
			for (const auto& Pair : Timers)
			{
				if (Pair.Value.Pool)
				{
					DestroyPool(Device.vkDevice, Pair.Value.Pool, nullptr);
				}
				ffxContext Context = Pair.Key;
				const auto Result = Destroy(&Context, nullptr);
				UE_LOG(LogFSRVulkan, Display, TEXT("FSR 4.1.2 context destruction at shutdown: %u"), Result);
			}
			Timers.Empty();
		});
		FlushRenderingCommands();
	}

private:
	struct FDispatchTimer
	{
		VkQueryPool Pool = VK_NULL_HANDLE;
		uint32 Frame = 0;
		FGPUFenceRHIRef Fence;
	};

	template <typename T>
	T VulkanProc(const char* Name) const
	{
		return reinterpret_cast<T>(Device.vkDeviceProcAddr(Device.vkDevice, Name));
	}

	template <typename T>
	T Export(const TCHAR* Name)
	{
		void* Symbol = FPlatformProcess::GetDllExport(Bridge, Name);
		if (!Symbol)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("The Linux FSR bridge does not export %s"), Name);
		}
		return reinterpret_cast<T>(Symbol);
	}

	void* Bridge = nullptr;
	VkDeviceContext Device{};
	FCriticalSection ApiMutex;
	TMap<ffxContext, FDispatchTimer> Timers;
	float TimestampPeriod = 0.0f;
	uint32 TimestampBits = 0;
	PFN_vkCreateQueryPool CreatePool = nullptr;
	PFN_vkDestroyQueryPool DestroyPool = nullptr;
	PFN_vkGetQueryPoolResults GetTimestamps = nullptr;
	PFN_vkCmdResetQueryPool ResetTimestamps = nullptr;
	PFN_vkCmdWriteTimestamp WriteTimestamp = nullptr;
	decltype(&::ffxCreateContext) Create = nullptr;
	decltype(&::ffxDestroyContext) Destroy = nullptr;
	decltype(&::ffxConfigure) Configure = nullptr;
	decltype(&::ffxQuery) Query = nullptr;
	decltype(&::ffxDispatch) Dispatch = nullptr;
};

FFXVulkanBackend Backend;
}

class FFXVulkanBackendModule final : public IFFXSharedBackendModule
{
	void StartupModule() override
	{
		FCoreDelegates::OnEnginePreExit.AddRaw(&Backend, &FFXVulkanBackend::Shutdown);
		if (IsRunningDedicatedServer() || IsRunningCommandlet() ||
			FParse::Param(FCommandLine::Get(), TEXT("nullrhi")))
		{
			return;
		}

		const FString Runtime = GetRuntimePath();
		if (!IFileManager::Get().FileExists(*(Runtime / TEXT("VkLayer_FFX_fsr4_features.json"))) ||
			!IFileManager::Get().FileExists(*(Runtime / TEXT("libffx_fsr4_features.so"))))
		{
			UE_LOG(LogFSRVulkan, Error, TEXT("FSR 4.1.2 Vulkan layer manifest or library is missing from %s."), *Runtime);
			return;
		}

		// PostConfigInit runs before Vulkan instance/device creation. Use implicit
		// layer discovery because UE sets VK_LAYER_PATH for its explicit layers.
		static constexpr TCHAR Override[] = TEXT("VK_IMPLICIT_LAYER_PATH");
		SearchVariable = FPlatformMisc::GetEnvironmentVariable(Override).IsEmpty()
			? TEXT("VK_ADD_IMPLICIT_LAYER_PATH") : Override;
		PreviousSearchPath = FPlatformMisc::GetEnvironmentVariable(SearchVariable);
		PreviousEnable = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_FSR4_VULKAN_LAYER"));
		PreviousProject = FPlatformMisc::GetEnvironmentVariable(TEXT("UE_FSR4_VULKAN_LAYER_PROJECT"));
		const FString SearchPath = PreviousSearchPath.IsEmpty() ? Runtime : Runtime + TEXT(":") + PreviousSearchPath;
		FPlatformMisc::SetEnvironmentVar(SearchVariable, *SearchPath);
		FPlatformMisc::SetEnvironmentVar(TEXT("UE_FSR4_VULKAN_LAYER_PROJECT"), FApp::GetProjectName());
		FPlatformMisc::SetEnvironmentVar(TEXT("UE_FSR4_VULKAN_LAYER"), TEXT("1"));
		FCoreDelegates::OnPostEngineInit.AddRaw(this, &FFXVulkanBackendModule::RestoreLayerEnvironment);
	}

	void ShutdownModule() override
	{
		FCoreDelegates::OnPostEngineInit.RemoveAll(this);
		RestoreLayerEnvironment();
		FCoreDelegates::OnEnginePreExit.RemoveAll(&Backend);
	}

	void RestoreLayerEnvironment()
	{
		if (SearchVariable)
		{
			FPlatformMisc::SetEnvironmentVar(SearchVariable, *PreviousSearchPath);
			FPlatformMisc::SetEnvironmentVar(TEXT("UE_FSR4_VULKAN_LAYER"), *PreviousEnable);
			FPlatformMisc::SetEnvironmentVar(TEXT("UE_FSR4_VULKAN_LAYER_PROJECT"), *PreviousProject);
			SearchVariable = nullptr;
		}
	}

	IFFXSharedBackend* GetBackend() override { return &Backend; }

	const TCHAR* SearchVariable = nullptr;
	FString PreviousSearchPath;
	FString PreviousEnable;
	FString PreviousProject;
};

IMPLEMENT_MODULE(FFXVulkanBackendModule, FFXVulkanBackend)
