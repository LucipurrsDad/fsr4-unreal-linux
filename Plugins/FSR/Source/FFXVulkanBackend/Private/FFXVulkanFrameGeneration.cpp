// FSR frame generation on Vulkan (Linux): AMD's frame generation swapchain in place of Unreal's own.
//
// AMD's SDK does frame generation behind a replacement swapchain: the game renders and presents as usual, and the
// replacement's own threads generate a frame between two real ones and present both, paced. Unreal's VulkanRHI calls
// every Vulkan function through an exported pointer table (VulkanDynamicAPI), so this file swaps the five swapchain
// entry points for wrappers that route the game's swapchain to AMD's replacement, with no engine patch:
//
//   vkCreateSwapchainKHR    creates Unreal's swapchain, then hands it to a frame generation swapchain context
//   vkGetSwapchainImagesKHR, vkAcquireNextImageKHR, vkQueuePresentKHR    AMD's replacements for that swapchain
//   vkDestroySwapchainKHR   frame generation off, wait for queued presents, destroy contexts, then the swapchain
//
// Per frame, the FSR upscaler pass calls Prepare() with the depth and motion vectors it already has: that configures
// the frame (ffxConfigure) and records AMD's prepare work into the same command buffer.
//
// Queues: AMD's threads submit and present on queues nobody else may use. The device layer (libffx_fsr4_features.so)
// adds three queues of a compute family Unreal leaves out; the game queue is shared through a lock that Unreal's own
// vkQueueSubmit also takes (same pointer table).
//
// Version 1 limits, checked at run time and reported in r.FidelityFX.FG.Status: the standalone game only (not the
// editor), one swapchain, FSR upscaling active, and a view that fills the window. UI is interpolated with the scene.
#include "FFXVulkanFrameGeneration.h"

#if PLATFORM_LINUX
#include "Async/Async.h"
#include "FFXFSR.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IVulkanDynamicRHI.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"
#include "ffx_framegeneration.h"
#include "vk/ffx_api_framegeneration_vk.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogFSRFrameGeneration, Log, All);

// Unreal's Vulkan entry points (VulkanRHI/Private/VulkanLoader.h declares them the same way).
namespace VulkanDynamicAPI
{
	extern VULKANRHI_API PFN_vkCreateSwapchainKHR vkCreateSwapchainKHR;
	extern VULKANRHI_API PFN_vkDestroySwapchainKHR vkDestroySwapchainKHR;
	extern VULKANRHI_API PFN_vkGetSwapchainImagesKHR vkGetSwapchainImagesKHR;
	extern VULKANRHI_API PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR;
	extern VULKANRHI_API PFN_vkQueuePresentKHR vkQueuePresentKHR;
	extern VULKANRHI_API PFN_vkQueueSubmit vkQueueSubmit;
}

namespace
{
TAutoConsoleVariable<int32> CVarMode(TEXT("r.FidelityFX.FG.Mode"), 0,
	TEXT("FSR frame generation: 0 Off, 1 Automatic (FSR 4 ML where the GPU and driver support it, otherwise FSR 3), ")
	TEXT("3 FSR 3.1 frame generation, 4 FSR 4 ML frame generation. Needs the frame generation swapchain (r.FidelityFX.FG.Swapchain)."),
	ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarSwapchain(TEXT("r.FidelityFX.FG.Swapchain"), -1,
	TEXT("Create the game's swapchain through AMD's frame generation swapchain. Read at startup: -1 when r.FidelityFX.FG.Mode ")
	TEXT("is not 0 at startup (default), 0 never, 1 always (frame generation can then be switched on while the game runs)."),
	ECVF_ReadOnly);
TAutoConsoleVariable<int32> CVarAsync(TEXT("r.FidelityFX.FG.AllowAsync"), 1,
	TEXT("Let frame generation run on its own compute queue."), ECVF_RenderThreadSafe);
TAutoConsoleVariable<int32> CVarDebug(TEXT("r.FidelityFX.FG.Debug"), 0,
	TEXT("Bit 1: tear lines on generated frames, bit 2: reset indicators, bit 4: only present generated frames."), ECVF_RenderThreadSafe);
TAutoConsoleVariable<FString> CVarStatus(TEXT("r.FidelityFX.FG.Status"), TEXT("Frame generation swapchain not requested."),
	TEXT("What frame generation is doing and why."), ECVF_ReadOnly);
TAutoConsoleVariable<float> CVarRenderedFps(TEXT("r.FidelityFX.FG.RenderedFPS"), 0.f,
	TEXT("Frames per second the engine rendered over the last second while the frame generation swapchain is in place."), ECVF_ReadOnly);
TAutoConsoleVariable<float> CVarPresentedFps(TEXT("r.FidelityFX.FG.PresentedFPS"), 0.f,
	TEXT("Frames per second that reached the real swapchain (rendered + generated) over the last second: what the display is given."), ECVF_ReadOnly);
TAutoConsoleVariable<FString> CVarActive(TEXT("r.FidelityFX.FG.ActiveVersion"), TEXT("None"),
	TEXT("The frame generation provider that is generating frames now."), ECVF_ReadOnly);

struct FBridgeStats
{
	uint64 RealPresents, RealPresentErrors, CpuWaits, CpuWaitTimeouts, CpuWaitMaxNs, Refusals;
};

struct FProvider
{
	uint64 Id = 0;
	FString Name;
};

struct FState
{
	const FFXUpscaleApi* Api = nullptr;
	VkDeviceContext Device{};
	bool bInstalled = false;
	bool bML = false;                       // the device has the FSR 4 feature set enabled

	// Unreal's originals
	PFN_vkCreateSwapchainKHR CreateSwapchain = nullptr;
	PFN_vkDestroySwapchainKHR DestroySwapchain = nullptr;
	PFN_vkGetSwapchainImagesKHR GetImages = nullptr;
	PFN_vkAcquireNextImageKHR Acquire = nullptr;
	PFN_vkQueuePresentKHR Present = nullptr;
	PFN_vkQueueSubmit Submit = nullptr;
	PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;

	// queues: [0] game (Unreal's graphics queue), [1] async compute, [2] present, [3] image acquire
	VkQueue Queues[4]{};
	uint32 Families[4]{};
	FCriticalSection QueueLocks[4];

	// the one frame generation swapchain
	FCriticalSection Lock;                  // contexts and configuration
	VkSwapchainKHR Swapchain = VK_NULL_HANDLE;
	VkSwapchainKHR Retired = VK_NULL_HANDLE; // a handle Unreal still holds whose swapchain is already gone
	VkSwapchainCreateInfoKHR CreateInfo{};
	ffxContext SwapchainContext = nullptr;
	ffxQueryDescSwapchainReplacementFunctionsVK Fns{};

	// the frame generation context
	ffxContext Context = nullptr;
	FProvider Active;
	uint32 ContextFlags = 0;
	FIntPoint ContextRenderSize = FIntPoint::ZeroValue;
	bool bGenerating = false;               // the last configure enabled generation
	bool bResetNext = true;
	uint64 FrameID = 0;
	std::atomic<bool> bPreparedSincePresent{false};
	std::atomic<uint32> PresentsWithoutPrepare{0};

	TArray<FProvider> Providers;
	bool bProvidersListed = false;

	// statistics
	std::atomic<uint64> Generated{0};
	uint64 Prepared = 0;
	double LastReport = 0.0;
	uint64 LastPrepared = 0, LastPresents = 0, LastGenerated = 0;
	void (*GetStats)(FBridgeStats*) = nullptr;
	FString LastStatus;
};
FState State;

void SetStatus(const FString& Text)
{
	if (State.LastStatus == Text)
	{
		return;
	}
	State.LastStatus = Text;
	UE_LOG(LogFSRFrameGeneration, Display, TEXT("%s"), *Text);
	// console variables are set from the game thread
	AsyncTask(ENamedThreads::GameThread, [Text]
	{
		CVarStatus.AsVariable()->Set(*Text, ECVF_SetByCode);
	});
}

void SetActive(const FString& Version)
{
	AsyncTask(ENamedThreads::GameThread, [Version]
	{
		CVarActive.AsVariable()->Set(*Version, ECVF_SetByCode);
	});
}

template <typename T>
T Proc(const char* Name)
{
	return reinterpret_cast<T>(State.Device.vkDeviceProcAddr(State.Device.vkDevice, Name));
}

// ---- queue access: AMD's threads submit through these, Unreal's submissions take the same lock for its queue
template <int Role>
VkResult SubmitFor(uint32_t Count, const VkSubmitInfo* Submits, VkFence Fence)
{
	FScopeLock Lock(&State.QueueLocks[Role]);
	return State.Submit(State.Queues[Role], Count, Submits, Fence);
}

VkResult VKAPI_CALL HookQueueSubmit(VkQueue Queue, uint32_t Count, const VkSubmitInfo* Submits, VkFence Fence)
{
	if (Queue == State.Queues[0])
	{
		FScopeLock Lock(&State.QueueLocks[0]);
		return State.Submit(Queue, Count, Submits, Fence);
	}
	return State.Submit(Queue, Count, Submits, Fence);
}

// ---- AMD's callback for each generated frame, on one of its own threads
ffxReturnCode_t GenerateFrame(ffxDispatchDescFrameGeneration* Params, void* Context)
{
	++State.Generated;
	return State.Api->Dispatch(static_cast<ffxContext*>(Context), &Params->header);
}

void ConfigureOff()
{
	if (!State.Context || !State.bGenerating)
	{
		return;
	}
	ffxConfigureDescFrameGeneration Off{};
	Off.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
	Off.swapChain = reinterpret_cast<void*>(State.Swapchain);
	Off.frameGenerationEnabled = false;
	Off.frameID = ++State.FrameID;
	State.Api->Configure(&State.Context, &Off.header);
	State.bGenerating = false;
	State.bResetNext = true;
}

void WaitForPresents()
{
	if (State.SwapchainContext)
	{
		ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK Wait{};
		Wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
		State.Api->Dispatch(&State.SwapchainContext, &Wait.header);
	}
}

void DestroyContext()
{
	if (!State.Context)
	{
		return;
	}
	ConfigureOff();
	WaitForPresents();
	{
		FScopeLock Game(&State.QueueLocks[0]);
		State.DeviceWaitIdle(State.Device.vkDevice);
	}
	const auto Result = State.Api->Destroy(&State.Context, nullptr);
	UE_LOG(LogFSRFrameGeneration, Display, TEXT("FSR frame generation %s context destroyed (result %u)."), *State.Active.Name, Result);
	State.Context = nullptr;
	State.Active = FProvider();
	SetActive(TEXT("None"));
}

// Frame generation off, queued presents done, contexts destroyed, then the swapchain itself. Caller holds State.Lock.
void TearDownSwapchain()
{
	if (State.Swapchain == VK_NULL_HANDLE)
	{
		return;
	}
	DestroyContext();
	WaitForPresents();
	if (State.SwapchainContext)
	{
		const auto Result = State.Api->Destroy(&State.SwapchainContext, nullptr);
		UE_LOG(LogFSRFrameGeneration, Display, TEXT("Frame generation swapchain context destroyed (result %u)."), Result);
		State.SwapchainContext = nullptr;
	}
	if (State.Fns.pOutDestroySwapchainFFXAPI)
	{
		State.Fns.pOutDestroySwapchainFFXAPI(State.Device.vkDevice, State.Swapchain, nullptr, nullptr);
	}
	State.Swapchain = VK_NULL_HANDLE;
	State.Fns = {};
}

// ---- the replaced Vulkan entry points
VkResult VKAPI_CALL HookCreateSwapchain(VkDevice Device, const VkSwapchainCreateInfoKHR* Info, const VkAllocationCallbacks* Allocator, VkSwapchainKHR* Out)
{
	FScopeLock Lock(&State.Lock);
	// One frame generation swapchain: the first one made, and the ones that replace it (resize, mode change).
	if (State.Swapchain != VK_NULL_HANDLE && Info->oldSwapchain != State.Swapchain)
	{
		return State.CreateSwapchain(Device, Info, Allocator, Out);
	}
	VkSwapchainCreateInfoKHR Wanted = *Info;
	if (State.Swapchain != VK_NULL_HANDLE)
	{
		// Unreal recreates in place (oldSwapchain) and destroys the old handle afterwards. AMD's swapchain owns the
		// real one, so it goes first and the later destroy of the old handle is a no-op.
		State.Retired = State.Swapchain;
		TearDownSwapchain();
		Wanted.oldSwapchain = VK_NULL_HANDLE;
	}
	VkSwapchainKHR Real = VK_NULL_HANDLE;
	const VkResult Result = State.CreateSwapchain(Device, &Wanted, Allocator, &Real);
	if (Result != VK_SUCCESS)
	{
		return Result;
	}

	ffxCreateContextDescFrameGenerationSwapChainVersionVK Version{};
	Version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
	Version.version = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
	ffxCreateContextDescFrameGenerationSwapChainVK Desc{};
	Desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
	Desc.header.pNext = &Version.header;
	Desc.physicalDevice = State.Device.vkPhysicalDevice;
	Desc.device = Device;
	Desc.swapchain = &Real;
	Desc.createInfo = Wanted;
	Desc.gameQueue = {State.Queues[0], State.Families[0], &SubmitFor<0>};
	Desc.asyncComputeQueue = {State.Queues[1], State.Families[1], &SubmitFor<1>};
	Desc.presentQueue = {State.Queues[2], State.Families[2], &SubmitFor<2>};
	Desc.imageAcquireQueue = {State.Queues[3], State.Families[3], &SubmitFor<3>};
	ffxContext Context = nullptr;
	const ffxReturnCode_t Code = State.Api->Create(&Context, &Desc.header, nullptr);
	ffxQueryDescSwapchainReplacementFunctionsVK Fns{};
	Fns.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
	if (Code != FFX_API_RETURN_OK || State.Api->Query(&Context, &Fns.header) != FFX_API_RETURN_OK ||
		!Fns.pOutAcquireNextImageKHR || !Fns.pOutQueuePresentKHR || !Fns.pOutGetSwapchainImagesKHR)
	{
		// Unreal keeps its own swapchain; no frame generation for it.
		SetStatus(FString::Printf(TEXT("AMD's frame generation swapchain could not be created (FFX result %u); the game presents without it."), Code));
		if (Context)
		{
			State.Api->Destroy(&Context, nullptr);
		}
		*Out = Real;
		return Result;
	}
	ffxQueryGetProviderVersion Provider{};
	Provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	State.Api->Query(&Context, &Provider.header);
	State.SwapchainContext = Context;
	State.Fns = Fns;
	State.Swapchain = Real;
	State.CreateInfo = Wanted;
	State.bResetNext = true;
	State.bPreparedSincePresent = false;
	*Out = Real;
	SetStatus(FString::Printf(TEXT("Frame generation swapchain %hs ready: %ux%u, VkFormat %d, present mode %d. Frame generation is off until r.FidelityFX.FG.Mode asks for it."),
		Provider.versionName ? Provider.versionName : "?", Wanted.imageExtent.width, Wanted.imageExtent.height, int32(Wanted.imageFormat), int32(Wanted.presentMode)));
	return Result;
}

void VKAPI_CALL HookDestroySwapchain(VkDevice Device, VkSwapchainKHR Swapchain, const VkAllocationCallbacks* Allocator)
{
	FScopeLock Lock(&State.Lock);
	if (Swapchain != VK_NULL_HANDLE && Swapchain == State.Retired)
	{
		State.Retired = VK_NULL_HANDLE;
		return;
	}
	if (Swapchain != VK_NULL_HANDLE && Swapchain == State.Swapchain)
	{
		TearDownSwapchain();
		return;
	}
	State.DestroySwapchain(Device, Swapchain, Allocator);
}

VkResult VKAPI_CALL HookGetImages(VkDevice Device, VkSwapchainKHR Swapchain, uint32_t* Count, VkImage* Images)
{
	if (Swapchain == State.Swapchain && State.Fns.pOutGetSwapchainImagesKHR)
	{
		return State.Fns.pOutGetSwapchainImagesKHR(Device, Swapchain, Count, Images);
	}
	return State.GetImages(Device, Swapchain, Count, Images);
}

VkResult VKAPI_CALL HookAcquire(VkDevice Device, VkSwapchainKHR Swapchain, uint64_t Timeout, VkSemaphore Semaphore, VkFence Fence, uint32_t* Index)
{
	if (Swapchain == State.Swapchain && State.Fns.pOutAcquireNextImageKHR)
	{
		return State.Fns.pOutAcquireNextImageKHR(Device, Swapchain, Timeout, Semaphore, Fence, Index);
	}
	return State.Acquire(Device, Swapchain, Timeout, Semaphore, Fence, Index);
}

VkResult VKAPI_CALL HookPresent(VkQueue Queue, const VkPresentInfoKHR* Info)
{
	if (Info->swapchainCount == 1 && Info->pSwapchains[0] == State.Swapchain && State.Fns.pOutQueuePresentKHR)
	{
		// A frame presented without the upscaler pass (loading screen, menu, no 3D view) has no motion vectors or
		// depth for this frame: generation stops until the scene renders again.
		if (!State.bPreparedSincePresent.exchange(false))
		{
			if (State.bGenerating && ++State.PresentsWithoutPrepare >= 2)
			{
				FScopeLock Lock(&State.Lock);
				ConfigureOff();
				SetActive(TEXT("None"));
				SetStatus(TEXT("Frame generation paused: the last frames were presented without the FSR upscaler pass (no scene view)."));
			}
		}
		else
		{
			State.PresentsWithoutPrepare = 0;
		}
		return State.Fns.pOutQueuePresentKHR(Queue, Info);
	}
	return State.Present(Queue, Info);
}

void ListProviders()
{
	if (State.bProvidersListed)
	{
		return;
	}
	State.bProvidersListed = true;
	uint64_t Count = 0;
	ffxQueryDescGetVersions Versions{};
	Versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
	Versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
	Versions.device = &State.Device;
	Versions.outputCount = &Count;
	State.Api->Query(nullptr, &Versions.header);
	TArray<uint64_t> Ids;
	TArray<const char*> Names;
	Ids.SetNumZeroed(Count);
	Names.SetNumZeroed(Count);
	Versions.versionIds = Ids.GetData();
	Versions.versionNames = Names.GetData();
	State.Api->Query(nullptr, &Versions.header);
	for (int32 Index = 0; Index < int32(Count); ++Index)
	{
		State.Providers.Add({uint64(Ids[Index]), Names[Index] ? FString(UTF8_TO_TCHAR(Names[Index])) : FString()});
		UE_LOG(LogFSRFrameGeneration, Display, TEXT("SDK frame generation provider: %s (0x%016llx)"), *State.Providers.Last().Name, uint64(Ids[Index]));
	}
}

// The provider for a mode, or an empty one with the reason. An explicit request never falls back.
FProvider ChooseProvider(int32 Mode, FString& OutReason)
{
	ListProviders();
	const FProvider* ML = State.Providers.FindByPredicate([](const FProvider& P) { return P.Name.StartsWith(TEXT("4")); });
	const FProvider* Compute = State.Providers.FindByPredicate([](const FProvider& P) { return P.Name.StartsWith(TEXT("3")); });
	if (Mode == 4 || (Mode == 1 && ML && State.bML))
	{
		if (!ML)
		{
			OutReason = TEXT("FSR 4 ML frame generation was requested, but the SDK offers no version 4 provider on this GPU and driver.");
			return {};
		}
		if (!State.bML)
		{
			OutReason = TEXT("FSR 4 ML frame generation was requested, but the Vulkan device was created without the FSR 4 feature set (FP8, cooperative matrices).");
			return {};
		}
		return *ML;
	}
	if (!Compute)
	{
		OutReason = TEXT("The SDK offers no FSR 3 frame generation provider.");
		return {};
	}
	return *Compute;
}

bool CreateContext(const FProvider& Provider, uint32 Flags, FIntPoint RenderSize)
{
	ffxCreateContextDescFrameGenerationVersion Version{};
	Version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
	Version.version = FFX_FRAMEGENERATION_VERSION;
	ffxOverrideVersion Override{};
	Override.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	Override.header.pNext = &Version.header;
	Override.versionId = Provider.Id;
	ffxCreateBackendVKDesc Backend{};
	Backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
	Backend.header.pNext = &Override.header;
	Backend.deviceContext = State.Device;
	ffxCreateContextDescFrameGeneration Desc{};
	Desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
	Desc.header.pNext = &Backend.header;
	Desc.flags = Flags;
	Desc.displaySize = {State.CreateInfo.imageExtent.width, State.CreateInfo.imageExtent.height};
	Desc.maxRenderSize = Desc.displaySize;
	Desc.backBufferFormat = ffxApiGetSurfaceFormatVK(State.CreateInfo.imageFormat);
	const double Begin = FPlatformTime::Seconds();
	const ffxReturnCode_t Code = State.Api->Create(&State.Context, &Desc.header, nullptr);
	if (Code != FFX_API_RETURN_OK)
	{
		State.Context = nullptr;
		SetStatus(FString::Printf(TEXT("FSR frame generation %s context could not be created (FFX result %u). Frame generation is off."), *Provider.Name, Code));
		return false;
	}
	ffxQueryGetProviderVersion Actual{};
	Actual.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	State.Api->Query(&State.Context, &Actual.header);
	if (Actual.versionId != Provider.Id)
	{
		SetStatus(FString::Printf(TEXT("Requested frame generation %s, but the SDK created %hs. Frame generation is off."), *Provider.Name,
			Actual.versionName ? Actual.versionName : "?"));
		State.Api->Destroy(&State.Context, nullptr);
		State.Context = nullptr;
		return false;
	}
	State.Active = Provider;
	State.ContextFlags = Flags;
	State.ContextRenderSize = RenderSize;
	State.bResetNext = true;
	SetActive(Provider.Name);
	SetStatus(FString::Printf(TEXT("FSR frame generation %s is generating: display %ux%u, render %dx%d, context created in %.0f ms."), *Provider.Name,
		Desc.displaySize.width, Desc.displaySize.height, RenderSize.X, RenderSize.Y, (FPlatformTime::Seconds() - Begin) * 1000.0));
	return true;
}

// A one-second meter for the game's own display: an engine frame counter cannot see generated frames.
void Meter()
{
	static double Last = 0.0;
	static uint64 LastPrepared = 0, LastShown = 0;
	const double Now = FPlatformTime::Seconds();
	if (Now - Last < 1.0)
	{
		return;
	}
	// Presents that reached the real swapchain, counted by the bridge; the SDK's own count when the bridge has none.
	FBridgeStats Stats{};
	uint64 Shown = 0;
	if (State.GetStats)
	{
		State.GetStats(&Stats);
		Shown = Stats.RealPresents;
	}
	else if (State.Fns.pOutGetLastPresentCountFFXAPI)
	{
		Shown = State.Fns.pOutGetLastPresentCountFFXAPI(State.Swapchain);
	}
	if (Last > 0.0 && Shown >= LastShown && State.Prepared >= LastPrepared)
	{
		const double Seconds = Now - Last;
		// This runs on the rendering side; console variables of this kind may only be set on the game thread.
		const float Rendered = float((State.Prepared - LastPrepared) / Seconds);
		const float Presented = float((Shown - LastShown) / Seconds);
		AsyncTask(ENamedThreads::GameThread, [Rendered, Presented]
		{
			CVarRenderedFps.AsVariable()->Set(Rendered, ECVF_SetByCode);
			CVarPresentedFps.AsVariable()->Set(Presented, ECVF_SetByCode);
		});
	}
	Last = Now;
	LastPrepared = State.Prepared;
	LastShown = Shown;
}

void Report()
{
	Meter();
	const double Now = FPlatformTime::Seconds();
	if (Now - State.LastReport < 5.0)
	{
		return;
	}
	const uint64 Presents = State.Fns.pOutGetLastPresentCountFFXAPI ? State.Fns.pOutGetLastPresentCountFFXAPI(State.Swapchain) : 0;
	const uint64 Generated = State.Generated.load();
	if (State.LastReport > 0.0 && State.Prepared > State.LastPrepared)
	{
		const double Seconds = Now - State.LastReport;
		const uint64 Frames = State.Prepared - State.LastPrepared;
		FBridgeStats Stats{};
		if (State.GetStats)
		{
			State.GetStats(&Stats);
		}
		const double PerFrame = double(Presents - State.LastPresents) / double(Frames);
		UE_LOG(LogFSRFrameGeneration, Display,
			TEXT("FG health %s: rendered %.1f fps, presented %.1f fps (%.2f presents per frame), generated %llu, bridge present errors %llu, refusals %llu, longest wait %.1f ms%s"),
			*State.Active.Name, Frames / Seconds, (Presents - State.LastPresents) / Seconds, PerFrame, Generated - State.LastGenerated,
			Stats.RealPresentErrors, Stats.Refusals, Stats.CpuWaitMaxNs / 1e6,
			State.bGenerating && (PerFrame < 1.8 || PerFrame > 2.2) ? TEXT(" - UNHEALTHY") : TEXT(""));
	}
	State.LastReport = Now;
	State.LastPrepared = State.Prepared;
	State.LastPresents = Presents;
	State.LastGenerated = Generated;
}
}

bool FFXVulkanFrameGeneration::IsRequested()
{
	static const bool bRequested = [] {
		if (GIsEditor || IsRunningCommandlet() || IsRunningDedicatedServer())
		{
			return false;
		}
		// This is asked before the Vulkan device exists, when [ConsoleVariables] has not reached the console
		// variables yet: read the configuration itself.
		const auto Startup = [](const TCHAR* Name, int32 Default)
		{
			int32 Value = Default;
			for (const TCHAR* Section : {TEXT("SystemSettings"), TEXT("ConsoleVariables")})
			{
				if (GConfig)
				{
					GConfig->GetInt(Section, Name, Value, GEngineIni);
				}
			}
			return Value;
		};
		const int32 Swapchain = Startup(TEXT("r.FidelityFX.FG.Swapchain"), CVarSwapchain.GetValueOnAnyThread());
		const int32 Mode = Startup(TEXT("r.FidelityFX.FG.Mode"), CVarMode.GetValueOnAnyThread());
		// A game's settings menu keeps the player's choice in the user settings file ([FidelityFX.FrameGeneration]
		// Mode, same values as r.FidelityFX.FG.Mode) and sets the console variable itself once the game runs.
		int32 PlayerMode = 0;
		if (GConfig)
		{
			GConfig->GetInt(TEXT("FidelityFX.FrameGeneration"), TEXT("Mode"), PlayerMode, GGameUserSettingsIni);
		}
		return FParse::Param(FCommandLine::Get(), TEXT("FSRFrameGeneration")) || Swapchain == 1 || (Swapchain < 0 && (Mode != 0 || PlayerMode != 0));
	}();
	return bRequested;
}

void FFXVulkanFrameGeneration::Install(const FFXUpscaleApi& Api, const VkDeviceContext& Device, void* BridgeLibrary, void* LayerLibrary, bool bMLFeatures)
{
	if (State.bInstalled || !IsRequested())
	{
		if (GIsEditor)
		{
			SetStatus(TEXT("Frame generation runs in the standalone game only in this version, not in the editor."));
		}
		return;
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("RenderOffscreen")))
	{
		SetStatus(TEXT("Frame generation needs a swapchain; -RenderOffscreen has none."));
		return;
	}
	State.Api = &Api;
	State.Device = Device;
	State.bML = bMLFeatures;
	auto QueuesExport = LayerLibrary ? reinterpret_cast<uint32 (*)(VkDevice, uint32*, uint32*)>(
		FPlatformProcess::GetDllExport(LayerLibrary, TEXT("ffxvkFrameGenerationQueues"))) : nullptr;
	uint32 Family = 0, First = 0;
	const uint32 Count = QueuesExport ? QueuesExport(Device.vkDevice, &Family, &First) : 0;
	if (Count < 3)
	{
		SetStatus(TEXT("Frame generation is unavailable: the Vulkan device has no spare compute queues for AMD's swapchain (device layer missing, or no unused compute family with 3 queues)."));
		return;
	}
	auto* RHI = GetIVulkanDynamicRHI();
	const auto GetQueue = Proc<PFN_vkGetDeviceQueue>("vkGetDeviceQueue");
	State.Queues[0] = RHI->RHIGetGraphicsVkQueue();
	State.Families[0] = RHI->RHIGetGraphicsQueueFamilyIndex();
	for (int32 Role = 1; Role < 4; ++Role)
	{
		GetQueue(Device.vkDevice, Family, First + Role - 1, &State.Queues[Role]);
		State.Families[Role] = Family;
	}
	State.DeviceWaitIdle = Proc<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle");
	State.GetStats = BridgeLibrary ? reinterpret_cast<void (*)(FBridgeStats*)>(FPlatformProcess::GetDllExport(BridgeLibrary, TEXT("ffxvkGetStats"))) : nullptr;
	if (!State.Queues[1] || !State.Queues[2] || !State.Queues[3] || !VulkanDynamicAPI::vkCreateSwapchainKHR || !VulkanDynamicAPI::vkQueueSubmit)
	{
		SetStatus(TEXT("Frame generation is unavailable: the spare queues or Unreal's Vulkan entry points could not be resolved."));
		return;
	}

	State.CreateSwapchain = VulkanDynamicAPI::vkCreateSwapchainKHR;
	State.DestroySwapchain = VulkanDynamicAPI::vkDestroySwapchainKHR;
	State.GetImages = VulkanDynamicAPI::vkGetSwapchainImagesKHR;
	State.Acquire = VulkanDynamicAPI::vkAcquireNextImageKHR;
	State.Present = VulkanDynamicAPI::vkQueuePresentKHR;
	State.Submit = VulkanDynamicAPI::vkQueueSubmit;
	VulkanDynamicAPI::vkQueueSubmit = &HookQueueSubmit;
	VulkanDynamicAPI::vkCreateSwapchainKHR = &HookCreateSwapchain;
	VulkanDynamicAPI::vkDestroySwapchainKHR = &HookDestroySwapchain;
	VulkanDynamicAPI::vkGetSwapchainImagesKHR = &HookGetImages;
	VulkanDynamicAPI::vkAcquireNextImageKHR = &HookAcquire;
	VulkanDynamicAPI::vkQueuePresentKHR = &HookPresent;
	State.bInstalled = true;
	SetStatus(FString::Printf(TEXT("Frame generation swapchain hooks installed: game queue family %u, AMD's queues %u/%u..%u. Waiting for the game's swapchain."),
		State.Families[0], Family, First, First + 2));
}

void FFXVulkanFrameGeneration::Prepare(const ffxDispatchDescUpscale& Upscale, const FFXFrameGenerationView& View)
{
	if (!State.bInstalled || State.Swapchain == VK_NULL_HANDLE)
	{
		return;
	}
	FScopeLock Lock(&State.Lock);
	if (State.Swapchain == VK_NULL_HANDLE)
	{
		return;
	}
	const int32 Mode = CVarMode.GetValueOnAnyThread();
	const VkExtent2D Display = State.CreateInfo.imageExtent;
	if (Mode == 0)
	{
		if (State.Context)
		{
			DestroyContext();
			SetStatus(TEXT("Frame generation is off (r.FidelityFX.FG.Mode 0). The frame generation swapchain stays in place."));
		}
		return;
	}
	// The view has to fill the window: frame generation interpolates the window's whole image. What counts is the
	// view's size in the window, not the upscaler's output: with the finished picture stretched afterwards
	// (output resolution below the window's) the upscaler's output is smaller and the view still fills the window.
	const uint32 ViewWidth = View.FinalWidth ? View.FinalWidth : Upscale.upscaleSize.width;
	const uint32 ViewHeight = View.FinalHeight ? View.FinalHeight : Upscale.upscaleSize.height;
	if (ViewWidth != Display.width || ViewHeight != Display.height)
	{
		if (State.Context)
		{
			DestroyContext();
		}
		SetStatus(FString::Printf(TEXT("Frame generation is off: the view is %ux%u and does not fill the %ux%u window."),
			ViewWidth, ViewHeight, Display.width, Display.height));
		return;
	}

	FString Reason;
	const FProvider Wanted = ChooseProvider(Mode, Reason);
	if (!Wanted.Id)
	{
		if (State.Context)
		{
			DestroyContext();
		}
		SetStatus(Reason);
		return;
	}
	uint32 Flags = 0;
	Flags |= (View.UpscaleFlags & FFX_UPSCALE_ENABLE_DEPTH_INVERTED) ? FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED : 0;
	Flags |= (View.UpscaleFlags & FFX_UPSCALE_ENABLE_DEPTH_INFINITE) ? FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE : 0;
	Flags |= (View.UpscaleFlags & FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS) ? FFX_FRAMEGENERATION_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS : 0;
	Flags |= (View.UpscaleFlags & FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION) ? FFX_FRAMEGENERATION_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION : 0;
	if (State.CreateInfo.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT || State.CreateInfo.imageColorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT)
	{
		Flags |= FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE;
	}
	const FIntPoint RenderSize(Upscale.renderSize.width, Upscale.renderSize.height);
	if (State.Context && (State.Active.Id != Wanted.Id || State.ContextFlags != Flags))
	{
		DestroyContext();
	}
	if (!State.Context)
	{
		// A context that failed is not retried every frame: only when the request changes.
		static uint64 FailedId = 0;
		static uint32 FailedFlags = 0;
		if (FailedId == Wanted.Id && FailedFlags == Flags)
		{
			return;
		}
		if (!CreateContext(Wanted, Flags, RenderSize))
		{
			FailedId = Wanted.Id;
			FailedFlags = Flags;
			return;
		}
		FailedId = 0;
	}

	const int32 Debug = CVarDebug.GetValueOnAnyThread();
	ffxConfigureDescFrameGeneration Config{};
	Config.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
	Config.swapChain = reinterpret_cast<void*>(State.Swapchain);
	Config.frameGenerationCallback = &GenerateFrame;
	Config.frameGenerationCallbackUserContext = &State.Context;
	Config.frameGenerationEnabled = true;
	Config.allowAsyncWorkloads = CVarAsync.GetValueOnAnyThread() != 0;
	Config.flags = ((Debug & 1) ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES : 0) | ((Debug & 2) ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_RESET_INDICATORS : 0);
	Config.onlyPresentGenerated = (Debug & 4) != 0;
	Config.generationRect = {0, 0, int32(Display.width), int32(Display.height)};
	Config.frameID = ++State.FrameID;
	ffxReturnCode_t Code = State.Api->Configure(&State.Context, &Config.header);
	if (Code != FFX_API_RETURN_OK)
	{
		SetStatus(FString::Printf(TEXT("FSR frame generation %s configure failed (FFX result %u). Frame generation is off."), *State.Active.Name, Code));
		DestroyContext();
		return;
	}
	if (!State.bGenerating)
	{
		// Starting, or resuming after a pause (frames presented without a scene view): say so again. The pause
		// reported "None" as the active version and nothing put it back, so a game asking whether frame generation
		// runs was told no while it was generating.
		SetActive(State.Active.Name);
		SetStatus(FString::Printf(TEXT("FSR frame generation %s is generating: display %ux%u, render %ux%u."), *State.Active.Name,
			Display.width, Display.height, Upscale.renderSize.width, Upscale.renderSize.height));
	}
	State.bGenerating = true;

	ffxDispatchDescFrameGenerationPrepareV2 PrepareDesc{};
	PrepareDesc.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
	PrepareDesc.frameID = Config.frameID;
	PrepareDesc.commandList = Upscale.commandList;
	PrepareDesc.renderSize = Upscale.renderSize;
	PrepareDesc.jitterOffset = Upscale.jitterOffset;
	PrepareDesc.motionVectorScale = Upscale.motionVectorScale;
	PrepareDesc.frameTimeDelta = Upscale.frameTimeDelta;
	PrepareDesc.reset = Upscale.reset || State.bResetNext;
	PrepareDesc.cameraNear = Upscale.cameraNear;
	PrepareDesc.cameraFar = Upscale.cameraFar;
	PrepareDesc.cameraFovAngleVertical = Upscale.cameraFovAngleVertical;
	PrepareDesc.viewSpaceToMetersFactor = Upscale.viewSpaceToMetersFactor;
	PrepareDesc.depth = Upscale.depth;
	PrepareDesc.motionVectors = Upscale.motionVectors;
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		PrepareDesc.cameraPosition[Axis] = View.CameraPosition[Axis];
		PrepareDesc.cameraUp[Axis] = View.CameraUp[Axis];
		PrepareDesc.cameraRight[Axis] = View.CameraRight[Axis];
		PrepareDesc.cameraForward[Axis] = View.CameraForward[Axis];
	}
	Code = State.Api->Dispatch(&State.Context, &PrepareDesc.header);
	if (Code != FFX_API_RETURN_OK)
	{
		SetStatus(FString::Printf(TEXT("FSR frame generation %s prepare failed (FFX result %u). Frame generation is off."), *State.Active.Name, Code));
		DestroyContext();
		return;
	}
	State.bResetNext = false;
	State.bPreparedSincePresent = true;
	++State.Prepared;
	Report();
}

void FFXVulkanFrameGeneration::Shutdown()
{
	if (!State.bInstalled)
	{
		return;
	}
	FScopeLock Lock(&State.Lock);
	DestroyContext();
}
#else
bool FFXVulkanFrameGeneration::IsRequested() { return false; }
void FFXVulkanFrameGeneration::Install(const FFXUpscaleApi&, const VkDeviceContext&, void*, void*, bool) {}
void FFXVulkanFrameGeneration::Prepare(const ffxDispatchDescUpscale&, const FFXFrameGenerationView&) {}
void FFXVulkanFrameGeneration::Shutdown() {}
#endif
