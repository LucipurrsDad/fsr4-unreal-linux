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

#pragma once

#include "FFXShared.h"

#include "Modules/ModuleManager.h"
#if UE_VERSION_AT_LEAST(5, 2, 0)
#include "RHIFwd.h"
#else
#include "RHI.h"
#endif

class FRDGTexture;
#if UE_VERSION_AT_LEAST(5, 1, 0)
enum EPixelFormat : uint8;
#else
enum EPixelFormat;
#endif
#if UE_VERSION_AT_LEAST(5, 2, 0)
enum class ERHIAccess : uint32;
#endif
typedef struct FfxCreateResourceDescription FfxCreateResourceDescription;

struct FFXSharedAllocCallbacks
{
	static void* ffxAlloc(void* pUserData, uint64_t size)
	{
		return FMemory::Malloc(size);
	}

	static void ffxDealloc(void* pUserData, void* pMem)
	{
		return FMemory::Free(pMem);
	}

	ffxAllocationCallbacks Cbs;

	FFXSharedAllocCallbacks()
	{
		Cbs.pUserData = nullptr;
		Cbs.alloc = &ffxAlloc;
		Cbs.dealloc = &ffxDealloc;
	}
};

class FRDGBuilder;

struct FFXUpscaleProvider
{
	uint64 Id = 0;
	FString Version;
};

struct FFXUpscaleProviders
{
	FFXUpscaleProvider ML;
	FFXUpscaleProvider Compute;
	FString MLStatus;
	bool bMLRuntimeError = false; // Missing/broken runtime is not hardware incompatibility.

	const FFXUpscaleProvider& Find(uint64 Id) const { return ML.Id == Id ? ML : Compute; }
};

// A backend supplies the native device descriptor and resource/command-list
// mapping. All backends enumerate, pin and verify providers the same way.
struct FFXSHARED_API FFXUpscaleApi
{
	bool Bind(const FString& Path, FString& OutError);
#if PLATFORM_WINDOWS
	bool BindWindowsSDK(const FString& Directory, const TCHAR* Backend, FString& OutError);
#endif
	bool Enumerate(void* Device, bool bAllowML, FString& OutError);
	ffxReturnCode_t CreateUpscale(ffxContext* Context, const ffxCreateContextDescHeader* Header,
		ffxCreateContextDescHeader& Backend, uint64 ProviderId) const;

	void* Library = nullptr;
	FFXUpscaleProviders Providers;
	decltype(&::ffxCreateContext) Create = nullptr;
	decltype(&::ffxDestroyContext) Destroy = nullptr;
	decltype(&::ffxConfigure) Configure = nullptr;
	decltype(&::ffxQuery) Query = nullptr;
	decltype(&::ffxDispatch) Dispatch = nullptr;
};

class IFFXSharedBackend
{
public:
	virtual ffxReturnCode_t ffxCreateContext(ffxContext* context, ffxCreateContextDescHeader* desc)
	{
		// Preserve the original explicit ML request for low-level C++ callers.
		return ffxCreateContext(context, desc, GetProviders().ML.Id);
	}
	virtual ffxReturnCode_t ffxDestroyContext(ffxContext* context) = 0;
	virtual ffxReturnCode_t ffxConfigure(ffxContext* context, const ffxConfigureDescHeader* desc) = 0;
	virtual ffxReturnCode_t ffxQuery(ffxContext* context, ffxQueryDescHeader* desc) = 0;
	virtual ffxReturnCode_t ffxDispatch(ffxContext* context, const ffxDispatchDescHeader* desc, const FGPUFenceRHIRef& CompletionFence) = 0;

	virtual bool Init(FString& OutError) = 0;
	virtual FfxApiResource GetNativeResource(FRHITexture* Texture, FfxApiResourceState State) = 0;
	virtual FfxCommandList GetNativeCommandBuffer(FRHICommandListImmediate& RHICmdList, FRHITexture* Texture) = 0;
	virtual void Flush(FRHITexture* Tex, FRHICommandListImmediate& RHICmdList) = 0;

	virtual const FFXUpscaleProviders& GetProviders() const = 0;
	virtual ffxReturnCode_t ffxCreateContext(ffxContext* context, ffxCreateContextDescHeader* desc, uint64 ProviderId) = 0;

#if UE_VERSION_OLDER_THAN(5, 0, 0)
	static FRDGBuilder* GetGraphBuilder() { return GraphBuilder; }
	static void SetGraphBuilder(FRDGBuilder* InGraphBuilder) { GraphBuilder = InGraphBuilder; }
private:
	static FFXSHARED_API FRDGBuilder* GraphBuilder;
#endif
};

extern FFXSHARED_API FfxApiSurfaceFormat GetFFXApiFormat(EPixelFormat UEFormat, bool bSRGB);
extern FFXSHARED_API ERHIAccess GetUEAccessState(FfxApiResourceState State);

class IFFXSharedBackendModule : public IModuleInterface
{
public:
	virtual IFFXSharedBackend* GetBackend() = 0;
};
