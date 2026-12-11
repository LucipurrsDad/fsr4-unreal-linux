#include "FFXSharedBackend.h"
#include "FFXVulkanFrameGeneration.h"
#include "FFXFSR.h"
#include "HAL/PlatformProcess.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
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
TAutoConsoleVariable<int32> DispatchTimerInterval(TEXT("r.FidelityFX.FSR.DispatchTimerInterval"), 0,
	TEXT("Measure the GPU duration of the FSR dispatch with Vulkan timestamps every N dispatches and log it. ")
	TEXT("0 measures once per context, after warm-up. Used by the benchmark suite."),
	ECVF_RenderThreadSafe);
#if !UE_BUILD_SHIPPING
TAutoConsoleVariable<int32> VulkanAuditBarrier(TEXT("r.FidelityFX.FSR.VulkanAuditBarrier"), 0,
	TEXT("Diagnostic: add an all-writes-to-compute memory dependency immediately before the native FSR dispatch."),
	ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> VulkanAuditSecondary(TEXT("r.FidelityFX.FSR.VulkanAuditSecondary"), 0,
	TEXT("Diagnostic: record SDK work in a Vulkan secondary command buffer."),
	ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> VulkanAuditSkipStateReset(TEXT("r.FidelityFX.FSR.VulkanAuditSkipStateReset"), 0,
	TEXT("Diagnostic: omit the engine's external compute state reset."),
	ECVF_RenderThreadSafe);
#endif

FString GetRuntimePath()
{
	return FPaths::ConvertRelativePathToFull(
		IPluginManager::Get().FindPlugin(TEXT("FSR"))->GetBaseDir() /
#if PLATFORM_LINUX
		TEXT("Binaries/ThirdParty/Linux"));
#else
		TEXT("Binaries/ThirdParty/Win64"));
#endif
}

class FFXVulkanBackend final : public IFFXSharedBackend
{
public:
	using IFFXSharedBackend::ffxCreateContext;

	// The upscaler and frame generation both ask for the backend; it is set up once.
	bool Init(FString& OutError) override
	{
		if (InitState == 0)
		{
			InitState = InitOnce(InitError) ? 1 : 2;
		}
		OutError = InitError;
		return InitState == 1;
	}

	void InstallFrameGeneration() override
	{
#if PLATFORM_LINUX
		if (!FFXVulkanFrameGeneration::IsRequested() || !GDynamicRHI || GDynamicRHI->GetInterfaceType() != ERHIInterfaceType::Vulkan)
		{
			return;
		}
		FString Error;
		if (!Init(Error))
		{
			UE_LOG(LogFSRVulkan, Error, TEXT("Frame generation is unavailable: %s"), *Error);
			return;
		}
		// kept loaded: the device layer answers which queues it added for frame generation
		void* Layer = FPlatformProcess::GetDllHandle(*(GetRuntimePath() / TEXT("libffx_fsr4_features.so")));
		FFXVulkanFrameGeneration::Install(Api, Device, Api.Library, Layer, bMLFeatures);
#endif
	}

	void PrepareFrameGeneration(const ffxDispatchDescUpscale& Upscale, const FFXFrameGenerationView& View) override
	{
		FFXVulkanFrameGeneration::Prepare(Upscale, View);
	}

	bool InitOnce(FString& OutError)
	{
		IVulkanDynamicRHI& RHI = *GetIVulkanDynamicRHI();
		const FString Path = GetRuntimePath();

#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("FsrAuditNoParallelRenderPasses")))
		{
			UE_LOG(LogFSRVulkan, Display, TEXT("Vulkan parallel-render-pass probe: render passes=%d, parallel RHI execution=%d"),
				int32(GRHISupportsParallelRenderPasses), int32(GRHISupportsParallelRHIExecute));
			GRHISupportsParallelRenderPasses = false;
		}
#endif

		bool bHasFeatures = false;
#if PLATFORM_LINUX
		void* Layer = FPlatformProcess::GetDllHandle(*(Path / TEXT("libffx_fsr4_features.so")));
		auto FeaturesEnabled = Layer ? reinterpret_cast<bool (*)(VkDevice)>(
			FPlatformProcess::GetDllExport(Layer, TEXT("ffxvkFp8Enabled"))) : nullptr;
		bHasFeatures = FeaturesEnabled && FeaturesEnabled(RHI.RHIGetVkDevice());
		if (!FeaturesEnabled || !IFileManager::Get().FileExists(*(Path / TEXT("VkLayer_FFX_fsr4_features.json"))))
		{
			Api.Providers.bMLRuntimeError = true;
			Api.Providers.MLStatus = FString::Printf(TEXT("The FSR 4.1.2 Vulkan layer manifest, library, or feature export is missing or broken in %s."), *Path);
		}
		else if (!bHasFeatures)
		{
			Api.Providers.MLStatus = TEXT("FSR 4.1.2 requires FP8 and cooperative matrix features enabled at Vulkan device creation.");
		}
		if (Layer)
		{
			FPlatformProcess::FreeDllHandle(Layer);
		}
#else
		Api.Providers.MLStatus = TEXT("The Windows Vulkan backend does not enable and verify the FSR 4.1.2 device feature chain. Use DirectX 12 for ML upscaling.");
#endif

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
		const uint32 GraphicsFamily = RHI.RHIGetGraphicsQueueFamilyIndex();
#if !UE_BUILD_SHIPPING
		GraphicsQueueFamily = GraphicsFamily;
#endif
		TimestampBits = Queues.IsValidIndex(GraphicsFamily) ? Queues[GraphicsFamily].timestampValidBits : 0;
		CreatePool = VulkanProc<PFN_vkCreateQueryPool>("vkCreateQueryPool");
		DestroyPool = VulkanProc<PFN_vkDestroyQueryPool>("vkDestroyQueryPool");
		GetTimestamps = VulkanProc<PFN_vkGetQueryPoolResults>("vkGetQueryPoolResults");
		ResetTimestamps = VulkanProc<PFN_vkCmdResetQueryPool>("vkCmdResetQueryPool");
		WriteTimestamp = VulkanProc<PFN_vkCmdWriteTimestamp>("vkCmdWriteTimestamp");
#if !UE_BUILD_SHIPPING
		PipelineBarrier = VulkanProc<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
#endif

		if (bHasFeatures)
		{
			UE_LOG(LogFSRVulkan, Display, TEXT("Vulkan device has enabled FP8, cooperative matrix conversions and required shader features"));
		}
		else
		{
			UE_LOG(LogFSRVulkan, Display, TEXT("%s"), *Api.Providers.MLStatus);
		}

#if PLATFORM_LINUX
		if (!Api.Bind(Path / TEXT("libffx_vk_linux.so"), OutError))
		{
			return false;
		}
		auto Load = Export<int (*)(const char*)>(TEXT("ffxvkLoad"));
		auto Error = Export<const char* (*)()>(TEXT("ffxvkError"));
		auto SetModel = Export<int (*)(const char*)>(TEXT("ffxvkFsr4Model"));
		if (!Load || !Error || !SetModel)
		{
			OutError = TEXT("The native Vulkan bridge is missing its loader or model exports.");
			return false;
		}
		if (Load(TCHAR_TO_UTF8(*Path)) != 0)
		{
			OutError = FString::Printf(TEXT("Cannot initialize AMD SDK Vulkan providers from %s: %hs"), *Path, Error());
			return false;
		}
		if (bHasFeatures && SetModel(nullptr) != 0)
		{
			Api.Providers.bMLRuntimeError = true;
			Api.Providers.MLStatus = FString::Printf(TEXT("The native bridge could not select its FSR 4.1.2 model: %hs"), Error());
			bHasFeatures = false;
		}
#else
		if (!Api.BindWindowsSDK(Path, TEXT("vk"), OutError))
		{
			return false;
		}
#endif
		bMLFeatures = bHasFeatures;
		return Api.Enumerate(&Device, bHasFeatures, OutError);
	}

	const FFXUpscaleProviders& GetProviders() const override { return Api.Providers; }

	ffxReturnCode_t ffxCreateContext(ffxContext* Context, ffxCreateContextDescHeader* Header, uint64 ProviderId) override
	{
		FScopeLock Lock(&ApiMutex);
		ffxCreateBackendVKDesc Backend{};
		Backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
		Backend.deviceContext = Device;
		const auto Result = Api.CreateUpscale(Context, Header, Backend.header, ProviderId);
		if (Result != FFX_API_RETURN_OK)
		{
			return Result;
		}
		auto& Timer = Timers.Add(*Context);
		Timer.ProviderId = ProviderId;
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
#if !UE_BUILD_SHIPPING
		DestroyCommandPool(Timer);
#endif
		const auto Result = Api.Destroy(Context, nullptr);
		UE_LOG(LogFSRVulkan, Verbose, TEXT("FSR %s context destruction result=%u"), *Api.Providers.Find(Timer.ProviderId).Version, Result);
		return Result;
	}

	ffxReturnCode_t ffxConfigure(ffxContext* Context, const ffxConfigureDescHeader* Header) override
	{
		FScopeLock Lock(&ApiMutex);
		return Api.Configure(Context, Header);
	}

	ffxReturnCode_t ffxQuery(ffxContext* Context, ffxQueryDescHeader* Header) override
	{
		FScopeLock Lock(&ApiMutex);
		return Api.Query(Context, Header);
	}

	ffxReturnCode_t ffxDispatch(ffxContext* Context, const ffxDispatchDescHeader* Header, const FGPUFenceRHIRef& CompletionFence) override
	{
		FScopeLock Lock(&ApiMutex);
		const auto& Params = *reinterpret_cast<const ffxDispatchDescUpscale*>(Header);
		const auto Cmd = reinterpret_cast<VkCommandBuffer>(Params.commandList);
		FDispatchTimer* Timer = Timers.Find(*Context);
		if (!Timer || !Cmd)
		{
			UE_LOG(LogFSRVulkan, Error, TEXT("FSR Vulkan dispatch has no live context or command buffer."));
			return FFX_API_RETURN_ERROR_PARAMETER;
		}
		const FString& Version = Api.Providers.Find(Timer->ProviderId).Version;
		if (Timer->Fence && Timer->Fence->Poll())
		{
			uint64 Ticks[2]{};
			if (GetTimestamps(Device.vkDevice, Timer->Pool, 0, 2, sizeof(Ticks), Ticks,
				sizeof(uint64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
			{
				const uint64 Mask = MAX_uint64 >> (64 - TimestampBits);
				const double Ms = double((Ticks[1] - Ticks[0]) & Mask) * TimestampPeriod / 1e6;
				UE_LOG(LogFSRVulkan, Display, TEXT("FSR %s GPU dispatch: %.3f ms"), *Version, Ms);
				Timer->Fence.SafeRelease();
			}
		}
		// Sample once after the context has warmed up. The pool stays alive until
		// the context's GPU fences have completed.
		// With r.FidelityFX.FSR.DispatchTimerInterval it repeats every N dispatches, once the previous sample was read.
		const int32 TimerInterval = DispatchTimerInterval.GetValueOnAnyThread();
		const uint32 TimerFrame = Timer->Frame++;
		const bool Sample = Timer->Pool && !Timer->Fence
			&& (TimerFrame == 7 || (TimerInterval > 0 && TimerFrame > 7 && TimerFrame % uint32(TimerInterval) == 0));
		if (Sample)
		{
			ResetTimestamps(Cmd, Timer->Pool, 0, 2);
			WriteTimestamp(Cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, Timer->Pool, 0);
		}
#if !UE_BUILD_SHIPPING
		if (VulkanAuditBarrier.GetValueOnAnyThread() && PipelineBarrier)
		{
			VkMemoryBarrier Barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
			Barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
			Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			PipelineBarrier(Cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				0, 1, &Barrier, 0, nullptr, 0, nullptr);
		}
#endif
		const auto Result =
#if !UE_BUILD_SHIPPING
			VulkanAuditSecondary.GetValueOnAnyThread() ? DispatchSecondary(Context, Params, Cmd, *Timer, CompletionFence) :
#endif
			Api.Dispatch(Context, Header);
		if (Sample)
		{
			WriteTimestamp(Cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, Timer->Pool, 1);
			Timer->Fence = CompletionFence;
		}
		if (Result || Params.reset)
		{
			UE_LOG(LogFSRVulkan, Display, TEXT("FSR %s dispatch=%u reset=%d, %ux%u -> %ux%u"), *Version, Result, Params.reset,
				Params.renderSize.width, Params.renderSize.height, Params.upscaleSize.width, Params.upscaleSize.height);
		}
		return Result;
	}

	FfxApiResource GetNativeResource(FRHITexture* Texture, FfxApiResourceState State) override
	{
		if (!Texture)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("FSR Vulkan received a null RHI texture."));
		}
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
		if (!Image || Resource.format == FFX_API_SURFACE_FORMAT_UNKNOWN)
		{
			UE_LOG(LogFSRVulkan, Fatal, TEXT("FSR Vulkan received an invalid image or unsupported VkFormat %d."), Info.format);
		}
		return ffxApiGetResourceVK(reinterpret_cast<void*>(Image), Resource, State);
	}

	FfxCommandList GetNativeCommandBuffer(FRHICommandListImmediate& RHICmdList, FRHITexture*) override
	{
		checkf(&RHICmdList.GetContext().GetLowestLevelContext() == GDynamicRHI->RHIGetDefaultContext(),
			TEXT("FSR Vulkan must dispatch on the RHI context that recorded its RDG resource transitions."));
		return GetIVulkanDynamicRHI()->RHIGetActiveVkCommandBuffer();
	}

	void Flush(FRHITexture*, FRHICommandListImmediate& RHICmdList) override
	{
		RHICmdList.EnqueueLambda([](FRHICommandListImmediate&)
		{
#if !UE_BUILD_SHIPPING
			if (VulkanAuditSkipStateReset.GetValueOnAnyThread())
			{
				return;
			}
#endif
			auto* RHI = GetIVulkanDynamicRHI();
			RHI->RHIFinishExternalComputeWork(RHI->RHIGetActiveVkCommandBuffer());
		});
	}

	void Shutdown()
	{
		if (!Api.Destroy)
		{
			return;
		}
		FFXVulkanFrameGeneration::Shutdown();
		ENQUEUE_RENDER_COMMAND(FFXVulkanShutdown)([this](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			FScopeLock Lock(&ApiMutex);
			for (auto& Pair : Timers)
			{
				if (Pair.Value.Pool)
				{
					DestroyPool(Device.vkDevice, Pair.Value.Pool, nullptr);
				}
#if !UE_BUILD_SHIPPING
				DestroyCommandPool(Pair.Value);
#endif
				ffxContext Context = Pair.Key;
				const auto Result = Api.Destroy(&Context, nullptr);
				UE_LOG(LogFSRVulkan, Display, TEXT("FSR %s context destruction at shutdown: %u"),
					*Api.Providers.Find(Pair.Value.ProviderId).Version, Result);
			}
			Timers.Empty();
		});
		FlushRenderingCommands();
	}

private:
	struct FDispatchTimer
	{
		uint64 ProviderId = 0;
		VkQueryPool Pool = VK_NULL_HANDLE;
		uint32 Frame = 0;
		FGPUFenceRHIRef Fence;
#if !UE_BUILD_SHIPPING
		VkCommandPool Commands = VK_NULL_HANDLE;
		struct FCommandSlot
		{
			VkCommandBuffer Buffer = VK_NULL_HANDLE;
			FGPUFenceRHIRef Fence;
		};
		TArray<FCommandSlot> Slots;
#endif
	};

#if !UE_BUILD_SHIPPING
	void DestroyCommandPool(FDispatchTimer& Timer)
	{
		if (Timer.Commands)
		{
			VulkanProc<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(Device.vkDevice, Timer.Commands, nullptr);
		}
	}

	ffxReturnCode_t DispatchSecondary(ffxContext* Context, ffxDispatchDescUpscale Params,
		VkCommandBuffer Primary, FDispatchTimer& Timer, const FGPUFenceRHIRef& CompletionFence)
	{
		check(CompletionFence);
		if (!Timer.Commands)
		{
			VkCommandPoolCreateInfo Info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
			Info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			Info.queueFamilyIndex = GraphicsQueueFamily;
			const VkResult Result = VulkanProc<PFN_vkCreateCommandPool>("vkCreateCommandPool")(
				Device.vkDevice, &Info, nullptr, &Timer.Commands);
			if (Result != VK_SUCCESS)
			{
				UE_LOG(LogFSRVulkan, Error, TEXT("Could not create FSR secondary command pool: VkResult %d."), Result);
				return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
			}
			UE_LOG(LogFSRVulkan, Display, TEXT("FSR native Vulkan secondary command recording active."));
		}

		auto* Slot = Timer.Slots.FindByPredicate([](const FDispatchTimer::FCommandSlot& Entry)
		{
			return !Entry.Fence || Entry.Fence->Poll();
		});
		if (!Slot)
		{
			Slot = &Timer.Slots.AddDefaulted_GetRef();
			VkCommandBufferAllocateInfo Info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
			Info.commandPool = Timer.Commands;
			Info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
			Info.commandBufferCount = 1;
			const VkResult Result = VulkanProc<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(
				Device.vkDevice, &Info, &Slot->Buffer);
			if (Result != VK_SUCCESS)
			{
				Timer.Slots.Pop();
				return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
			}
		}
		VkCommandBufferInheritanceInfo Inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
		VkCommandBufferBeginInfo Begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		Begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		Begin.pInheritanceInfo = &Inheritance;
		if (VulkanProc<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(Slot->Buffer, &Begin) != VK_SUCCESS)
		{
			return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
		}
		Params.commandList = reinterpret_cast<FfxCommandList>(Slot->Buffer);
		const auto Result = Api.Dispatch(Context, &Params.header);
		if (VulkanProc<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(Slot->Buffer) != VK_SUCCESS)
		{
			return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
		}
		if (Result == FFX_API_RETURN_OK)
		{
			VulkanProc<PFN_vkCmdExecuteCommands>("vkCmdExecuteCommands")(Primary, 1, &Slot->Buffer);
			Slot->Fence = CompletionFence;
		}
		return Result;
	}
#endif

	template <typename T>
	T VulkanProc(const char* Name) const
	{
		return reinterpret_cast<T>(Device.vkDeviceProcAddr(Device.vkDevice, Name));
	}

	template <typename T>
	T Export(const TCHAR* Name)
	{
		return reinterpret_cast<T>(FPlatformProcess::GetDllExport(Api.Library, Name));
	}

	FFXUpscaleApi Api;
	VkDeviceContext Device{};
	int32 InitState = 0;	// 0 not yet, 1 ready, 2 failed
	FString InitError;
	bool bMLFeatures = false;
	FCriticalSection ApiMutex;
	TMap<ffxContext, FDispatchTimer> Timers;
	float TimestampPeriod = 0.0f;
	uint32 TimestampBits = 0;
	PFN_vkCreateQueryPool CreatePool = nullptr;
	PFN_vkDestroyQueryPool DestroyPool = nullptr;
	PFN_vkGetQueryPoolResults GetTimestamps = nullptr;
	PFN_vkCmdResetQueryPool ResetTimestamps = nullptr;
	PFN_vkCmdWriteTimestamp WriteTimestamp = nullptr;
#if !UE_BUILD_SHIPPING
	uint32 GraphicsQueueFamily = 0;
	PFN_vkCmdPipelineBarrier PipelineBarrier = nullptr;
#endif
};

FFXVulkanBackend Backend;
}

class FFXVulkanBackendModule final : public IFFXSharedBackendModule
{
	void StartupModule() override
	{
		FCoreDelegates::OnEnginePreExit.AddRaw(&Backend, &FFXVulkanBackend::Shutdown);
#if PLATFORM_LINUX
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
		// Frame generation needs queues of its own, which only exist if the device is created with them.
		if (FFXVulkanFrameGeneration::IsRequested())
		{
			FPlatformMisc::SetEnvironmentVar(TEXT("UE_FSR_FRAME_GENERATION_QUEUES"), TEXT("1"));
			UE_LOG(LogFSRVulkan, Display, TEXT("Frame generation swapchain requested: asking the device layer for three spare compute queues."));
		}
		FCoreDelegates::OnPostEngineInit.AddRaw(this, &FFXVulkanBackendModule::RestoreLayerEnvironment);
#endif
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
