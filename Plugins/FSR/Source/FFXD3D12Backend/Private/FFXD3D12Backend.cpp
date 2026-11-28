#include "FFXSharedBackend.h"
#include "Containers/Set.h"
#include "ID3D12DynamicRHI.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "RenderingThread.h"
#include "RHICommandList.h"

#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include "dx12/ffx_api_dx12.h"
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"

DEFINE_LOG_CATEGORY_STATIC(LogFSRD3D12, Log, All);

namespace
{
class FFXD3D12Backend final : public IFFXSharedBackend
{
public:
	using IFFXSharedBackend::ffxCreateContext;

	bool Init(FString& OutError) override
	{
		Device = GetID3D12DynamicRHI()->RHIGetDevice(0);
		if (!Device)
		{
			OutError = TEXT("No DirectX 12 device is available.");
			return false;
		}
		const FString Path = FPaths::ConvertRelativePathToFull(
			IPluginManager::Get().FindPlugin(TEXT("FSR"))->GetBaseDir() / TEXT("Binaries/ThirdParty/Win64"));
		return Api.BindWindowsSDK(Path, TEXT("dx12"), OutError)
			&& Api.Enumerate(Device, true, OutError);
	}

	const FFXUpscaleProviders& GetProviders() const override { return Api.Providers; }

	ffxReturnCode_t ffxCreateContext(ffxContext* Context, ffxCreateContextDescHeader* Header, uint64 ProviderId) override
	{
		FScopeLock Lock(&ApiMutex);
		ffxCreateBackendDX12Desc Backend{};
		Backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
		Backend.device = Device;
		const auto Result = Api.CreateUpscale(Context, Header, Backend.header, ProviderId);
		if (Result == FFX_API_RETURN_OK)
		{
			Contexts.Add(*Context);
		}
		return Result;
	}

	ffxReturnCode_t ffxDestroyContext(ffxContext* Context) override
	{
		FScopeLock Lock(&ApiMutex);
		if (!Contexts.Remove(*Context))
		{
			*Context = nullptr;
			return FFX_API_RETURN_OK;
		}
		return Api.Destroy(Context, nullptr);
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

	ffxReturnCode_t ffxDispatch(ffxContext* Context, const ffxDispatchDescHeader* Header, const FGPUFenceRHIRef&) override
	{
		FScopeLock Lock(&ApiMutex);
		if (!Contexts.Contains(*Context))
		{
			UE_LOG(LogFSRD3D12, Error, TEXT("FSR DirectX 12 dispatch has no live context."));
			return FFX_API_RETURN_ERROR_PARAMETER;
		}
		return Api.Dispatch(Context, Header);
	}

	FfxApiResource GetNativeResource(FRHITexture* Texture, FfxApiResourceState State) override
	{
		if (!Texture)
		{
			UE_LOG(LogFSRD3D12, Fatal, TEXT("FSR DirectX 12 received a null RHI texture."));
		}
		auto Resource = ffxApiGetResourceDX12(GetID3D12DynamicRHI()->RHIGetResource(Texture), State);
		if (!Resource.resource || Resource.description.format == FFX_API_SURFACE_FORMAT_UNKNOWN)
		{
			UE_LOG(LogFSRD3D12, Fatal, TEXT("Invalid or unsupported DirectX 12 FSR texture (UE format %d)."),
				int32(Texture->GetFormat()));
		}
		return Resource;
	}

	FfxCommandList GetNativeCommandBuffer(FRHICommandListImmediate& CmdList, FRHITexture* Texture) override
	{
		auto* RHI = GetID3D12DynamicRHI();
		const uint32 Index = RHI->RHIGetResourceDeviceIndex(Texture);
		if (RHI->RHIGetDevice(Index) != Device)
		{
			UE_LOG(LogFSRD3D12, Fatal, TEXT("FSR context and output texture belong to different DirectX 12 devices."));
		}
		RHI->RHIFlushResourceBarriers(CmdList, Index);
		return RHI->RHIGetGraphicsCommandList(CmdList, Index);
	}

	void Flush(FRHITexture* Texture, FRHICommandListImmediate& RHICmdList) override
	{
		RHICmdList.EnqueueLambda([Texture](FRHICommandListImmediate& CmdList)
		{
			auto* RHI = GetID3D12DynamicRHI();
			const uint32 Index = RHI->RHIGetResourceDeviceIndex(Texture);
			RHI->RHIFinishExternalComputeWork(CmdList, Index, RHI->RHIGetGraphicsCommandList(CmdList, Index));
		});
	}

	void Shutdown()
	{
		if (!Api.Destroy)
		{
			return;
		}
		ENQUEUE_RENDER_COMMAND(FFXD3D12Shutdown)([this](FRHICommandListImmediate& RHICmdList)
		{
			RHICmdList.SubmitAndBlockUntilGPUIdle();
			FScopeLock Lock(&ApiMutex);
			for (ffxContext Context : Contexts)
			{
				const auto Result = Api.Destroy(&Context, nullptr);
				UE_CLOG(Result != FFX_API_RETURN_OK, LogFSRD3D12, Error, TEXT("FSR context destruction failed: %u"), Result);
			}
			Contexts.Empty();
		});
		FlushRenderingCommands();
	}

private:
	FFXUpscaleApi Api;
	ID3D12Device* Device = nullptr;
	FCriticalSection ApiMutex;
	TSet<ffxContext> Contexts;
};

FFXD3D12Backend Backend;
}

class FFXD3D12BackendModule final : public IFFXSharedBackendModule
{
	void StartupModule() override { FCoreDelegates::OnEnginePreExit.AddRaw(&Backend, &FFXD3D12Backend::Shutdown); }
	void ShutdownModule() override { FCoreDelegates::OnEnginePreExit.RemoveAll(&Backend); }
	IFFXSharedBackend* GetBackend() override { return &Backend; }
};

IMPLEMENT_MODULE(FFXD3D12BackendModule, FFXD3D12Backend)
