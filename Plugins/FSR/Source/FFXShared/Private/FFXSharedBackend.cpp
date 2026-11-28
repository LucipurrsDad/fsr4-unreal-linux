// This file is part of the FSR Upscaling Unreal Engine Plugin.
//
// Copyright (c) 2023-2025 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "FFXSharedBackend.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "PixelFormat.h"
#include "RHI.h"
#include "../../fidelityfx-sdk/Kits/FidelityFX/upscalers/include/ffx_upscale.h"
#if UE_VERSION_OLDER_THAN(5, 0, 0)
#include "RenderGraphBuilder.h"

FRDGBuilder* IFFXSharedBackend::GraphBuilder;
#endif

DEFINE_LOG_CATEGORY_STATIC(LogFSRProviders, Log, All);

bool FFXUpscaleApi::Bind(const FString& Path, FString& OutError)
{
	// Keep the SDK resident while deferred RHI deletion can still destroy contexts.
	Library = FPlatformProcess::GetDllHandle(*Path);
	if (!Library)
	{
		OutError = FString::Printf(TEXT("Cannot load FSR runtime %s or one of its dependencies."), *Path);
		return false;
	}
	Create = reinterpret_cast<decltype(Create)>(FPlatformProcess::GetDllExport(Library, TEXT("ffxCreateContext")));
	Destroy = reinterpret_cast<decltype(Destroy)>(FPlatformProcess::GetDllExport(Library, TEXT("ffxDestroyContext")));
	Configure = reinterpret_cast<decltype(Configure)>(FPlatformProcess::GetDllExport(Library, TEXT("ffxConfigure")));
	Query = reinterpret_cast<decltype(Query)>(FPlatformProcess::GetDllExport(Library, TEXT("ffxQuery")));
	Dispatch = reinterpret_cast<decltype(Dispatch)>(FPlatformProcess::GetDllExport(Library, TEXT("ffxDispatch")));
	if (!Create || !Destroy || !Configure || !Query || !Dispatch)
	{
		OutError = FString::Printf(TEXT("FSR runtime %s is missing required FidelityFX API exports."), *Path);
		return false;
	}
	return true;
}

#if PLATFORM_WINDOWS
bool FFXUpscaleApi::BindWindowsSDK(const FString& Directory, const TCHAR* Backend, FString& OutError)
{
	// Load the verified local SDK binary first rather than allowing a DLL
	// search to find a differently versioned upscaler elsewhere.
	const FString Upscaler = Directory / FString::Printf(TEXT("amd_fidelityfx_upscaler_%s.dll"), Backend);
	if (!FPlatformProcess::GetDllHandle(*Upscaler))
	{
		OutError = FString::Printf(TEXT("Cannot load the Windows FSR SDK upscaler %s or one of its dependencies."), *Upscaler);
		return false;
	}
	return Bind(Directory / FString::Printf(TEXT("amd_fidelityfx_loader_%s.dll"), Backend), OutError);
}
#endif

bool FFXUpscaleApi::Enumerate(void* Device, bool bAllowML, FString& OutError)
{
	uint64_t Count = 0;
	ffxQueryDescGetVersions Versions{};
	Versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
	Versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	Versions.device = Device;
	Versions.outputCount = &Count;
	auto Result = Query(nullptr, &Versions.header);
	if (Result != FFX_API_RETURN_OK || Count > 256)
	{
		OutError = FString::Printf(TEXT("FSR provider enumeration failed (FFX result %u, count %llu)."), Result,
			static_cast<unsigned long long>(Count));
		return false;
	}
	if (Count)
	{
		TArray<uint64_t> Ids;
		TArray<const char*> Names;
		Ids.SetNumZeroed(static_cast<int32>(Count));
		Names.SetNumZeroed(static_cast<int32>(Count));
		Versions.versionIds = Ids.GetData();
		Versions.versionNames = Names.GetData();
		Result = Query(nullptr, &Versions.header);
		if (Result != FFX_API_RETURN_OK || Count > uint64(Ids.Num()))
		{
			OutError = FString::Printf(TEXT("FSR provider list query failed (FFX result %u)."), Result);
			return false;
		}
		int32 ComputePatch = -1;
		for (int32 Index = 0; Index < static_cast<int32>(Count); ++Index)
		{
			const FString Version = Names[Index] ? UTF8_TO_TCHAR(Names[Index]) : TEXT("");
			const uint64 Id = Ids[Index];
			if (!Id || Version.IsEmpty())
			{
				OutError = FString::Printf(TEXT("The SDK returned an invalid FSR provider at index %d."), Index);
				return false;
			}
			UE_LOG(LogFSRProviders, Display, TEXT("SDK upscale provider: %s (0x%016llx)"),
				*Version, static_cast<unsigned long long>(Id));
			if (bAllowML && Id == 0xf5a5ca1e01001002ull && Version == TEXT("4.1.2"))
			{
				Providers.ML = {Id, Version};
			}
			const FString Patch = Version.Mid(4);
			int32 ParsedPatch = 0;
			if (Version.StartsWith(TEXT("3.1.")) && LexTryParseString(ParsedPatch, *Patch)
				&& ParsedPatch >= 0 && Patch == FString::FromInt(ParsedPatch) && ParsedPatch > ComputePatch)
			{
				ComputePatch = ParsedPatch;
				Providers.Compute = {Id, Version};
			}
		}
	}
	if (Providers.MLStatus.IsEmpty() && !Providers.ML.Id)
	{
		Providers.MLStatus = TEXT("The SDK did not enumerate FSR 4.1.2 for this device and driver.");
	}
	if (Providers.ML.Id)
	{
		Providers.MLStatus = TEXT("FSR 4.1.2 is supported.");
	}
	return true;
}

ffxReturnCode_t FFXUpscaleApi::CreateUpscale(ffxContext* Context, const ffxCreateContextDescHeader* Header,
	ffxCreateContextDescHeader& Backend, uint64 ProviderId) const
{
	const auto& Expected = Providers.Find(ProviderId);
	if (!ProviderId || Expected.Id != ProviderId)
	{
		return FFX_API_RETURN_NO_PROVIDER;
	}
	ffxOverrideVersion Override{};
	Override.header = {FFX_API_DESC_TYPE_OVERRIDE_VERSION, Header->pNext};
	Override.versionId = ProviderId;
	Backend.pNext = &Override.header;
	auto Params = *reinterpret_cast<const ffxCreateContextDescUpscale*>(Header);
	Params.header.pNext = &Backend;
	const auto Result = Create(Context, &Params.header, nullptr);
	UE_LOG(LogFSRProviders, Display, TEXT("Requested AMD FSR %s; context result=%u for %ux%u -> %ux%u"),
		*Expected.Version, Result, Params.maxRenderSize.width, Params.maxRenderSize.height,
		Params.maxUpscaleSize.width, Params.maxUpscaleSize.height);
	if (Result != FFX_API_RETURN_OK)
	{
		return Result;
	}
	ffxQueryGetProviderVersion Active{};
	Active.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	const auto Verify = Query(Context, &Active.header);
	if (Verify != FFX_API_RETURN_OK || Active.versionId != ProviderId ||
		!Active.versionName || Expected.Version != UTF8_TO_TCHAR(Active.versionName))
	{
		const auto Cleanup = Destroy(Context, nullptr);
		UE_LOG(LogFSRProviders, Error, TEXT("FSR %s context verification failed (query=%u, id=0x%016llx, destroy=%u)."),
			*Expected.Version, Verify, static_cast<unsigned long long>(Active.versionId), Cleanup);
		return FFX_API_RETURN_NO_PROVIDER;
	}
	UE_LOG(LogFSRProviders, Display, TEXT("Active provider: AMD FSR %s (0x%016llx)"),
		*Expected.Version, static_cast<unsigned long long>(ProviderId));
	return Result;
}

FFXSHARED_API FfxApiSurfaceFormat GetFFXApiFormat(EPixelFormat UEFormat, bool bSRGB)
{
	FfxApiSurfaceFormat Format = FFX_API_SURFACE_FORMAT_UNKNOWN;
	switch (UEFormat)
	{
	case PF_R32G32B32A32_UINT:
		Format = FFX_API_SURFACE_FORMAT_R32G32B32A32_UINT;
		break;
	case PF_A32B32G32R32F:
		Format = FFX_API_SURFACE_FORMAT_R32G32B32A32_FLOAT;
		break;
	case PF_FloatRGBA:
		Format = FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
		break;
	case PF_A2B10G10R10:
		Format = FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
		break;
	case PF_G32R32F:
		Format = FFX_API_SURFACE_FORMAT_R32G32_FLOAT;
		break;
	case PF_R32_UINT:
		Format = FFX_API_SURFACE_FORMAT_R32_UINT;
		break;
	case PF_R8G8B8A8_UINT:
		Format = FFX_API_SURFACE_FORMAT_R8G8B8A8_TYPELESS;
		break;
	case PF_R8G8B8A8:
		if (bSRGB)
		{
			Format = FFX_API_SURFACE_FORMAT_R8G8B8A8_SRGB;
			break;
		}
	case PF_B8G8R8A8:
		Format = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
		break;
	case PF_FloatR11G11B10:
	case PF_FloatRGB:
		Format = FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT;
		break;
	case PF_G16R16F:
		Format = FFX_API_SURFACE_FORMAT_R16G16_FLOAT;
		break;
	case PF_R16G16_UINT:
		Format = FFX_API_SURFACE_FORMAT_R16G16_UINT;
		break;
	case PF_R16F:
		Format = FFX_API_SURFACE_FORMAT_R16_FLOAT;
		break;
	case PF_R16_UINT:
		Format = FFX_API_SURFACE_FORMAT_R16_UINT;
		break;
	case PF_G16:
		Format = FFX_API_SURFACE_FORMAT_R16_UNORM;
		break;
	case PF_R16G16B16A16_SNORM:
		Format = FFX_API_SURFACE_FORMAT_R16_SNORM;
		break;
	case PF_R8:
		Format = FFX_API_SURFACE_FORMAT_R8_UNORM;
		break;
	case PF_R32_FLOAT:
		Format = FFX_API_SURFACE_FORMAT_R32_FLOAT;
		break;
	case PF_DepthStencil:
		Format = FFX_API_SURFACE_FORMAT_R32_FLOAT;
		break;
	case PF_R8G8:
		Format = FFX_API_SURFACE_FORMAT_R8G8_UNORM;
		break;
	case PF_R8_UINT:
		Format = FFX_API_SURFACE_FORMAT_R8_UINT;
		break;
	case PF_R16G16B16A16_SINT:
		Format = FFX_API_SURFACE_FORMAT_R16G16_SINT;
		break;
	case PF_A16B16G16R16:
		Format = FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
		break;
	default:
		check(false);
		break;
	}
	return Format;
}

FFXSHARED_API ERHIAccess GetUEAccessState(FfxApiResourceState State)
{
	ERHIAccess Access = ERHIAccess::Unknown;

	switch (State)
	{
	case FFX_API_RESOURCE_STATE_UNORDERED_ACCESS:
		Access = ERHIAccess::UAVMask;
		break;
	case FFX_API_RESOURCE_STATE_PIXEL_READ:
		Access = ERHIAccess::SRVGraphics;
		break;
	case FFX_API_RESOURCE_STATE_COMPUTE_READ:
		Access = ERHIAccess::SRVCompute;
		break;
	case FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ:
		Access = ERHIAccess::SRVMask;
		break;
	case FFX_API_RESOURCE_STATE_COPY_SRC:
		Access = ERHIAccess::CopySrc;
		break;
	case FFX_API_RESOURCE_STATE_COPY_DEST:
		Access = ERHIAccess::CopyDest;
		break;
	case FFX_API_RESOURCE_STATE_PRESENT:
		Access = ERHIAccess::Present;
		break;
	case FFX_API_RESOURCE_STATE_COMMON:
		Access = ERHIAccess::SRVMask;
		break;
	case FFX_API_RESOURCE_STATE_GENERIC_READ:
#if UE_VERSION_AT_LEAST(5, 1, 0)
		Access = ERHIAccess::ReadOnlyExclusiveComputeMask;
#else
		Access = ERHIAccess::ReadOnlyExclusiveMask;
#endif
		break;
	case FFX_API_RESOURCE_STATE_INDIRECT_ARGUMENT:
		Access = ERHIAccess::IndirectArgs;
		break;
	default:
		Access = ERHIAccess::Unknown;
		break;
	}

	return Access;
}
