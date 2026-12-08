// Copyright (c) 2026. SPDX-License-Identifier: MIT
#include "FFXFSRDispatchAudit.h"

#include "FFXFSRInclude.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "LogFFXFSR.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "GlobalShader.h"
#include "RenderGraphUtils.h"
#include "RHIGPUReadback.h"
#include "ScenePrivate.h"
#include "ShaderParameterStruct.h"
#include "TranslucentPassResource.h"

#if PLATFORM_LINUX && !UE_BUILD_SHIPPING
class FFSRAuditTranslucencyCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FFSRAuditTranslucencyCS);
	SHADER_USE_PARAMETER_STRUCT(FFSRAuditTranslucencyCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FIntPoint, RectMin)
		SHADER_PARAMETER(FIntPoint, RectSize)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, OpaqueColor)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, SeparateColor)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputColor)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

IMPLEMENT_GLOBAL_SHADER(FFSRAuditTranslucencyCS, "/Plugin/FSR/Private/FFXFSRAuditTranslucency.usf", "ComposeAuditCS", SF_Compute);
#endif

namespace FFXFSRDispatchAudit
{
#if !UE_BUILD_SHIPPING
namespace
{
	TAutoConsoleVariable<int32> CaptureId(TEXT("r.FidelityFX.FSR.CaptureDispatch"), 0,
		TEXT("Set a new positive ID to capture one game view's dispatch inputs and output in Saved/FSRDispatchAudit."),
		ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> CaptureMask(TEXT("r.FidelityFX.FSR.CaptureDispatchMask"), 3,
		TEXT("Bit mask: 1 all FSR inputs, 2 output, 4 color, 8 depth, 16 motion, 32 exposure, 64 copy inputs after dispatch, ")
		TEXT("128 original scene color, 256 scene render target, 1024 separate translucency and its modulation."),
		ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> HandoffMode(TEXT("r.FidelityFX.FSR.VulkanAuditHandoff"), 0,
		TEXT("Diagnostic bits: 1 compute-only RDG pass, 2 dispatch hint, 4 color copy, 8 depth copy transition, ")
		TEXT("16 drain RHI before SDK, 32 drain RHI after SDK, 64 RHI translation fence after SDK, ")
		TEXT("128 inline FSR input preparation, 256 retain input textures and resolve VkImages during RHI execution, ")
		TEXT("512 keep the renderer's color input out of RDG texture reuse, ")
		TEXT("1024 copy the opaque color before the separate translucency composition, ")
		TEXT("2048 substitute a compute composition in the unmodulated, same-resolution diagnostic case, ")
		TEXT("4096 retain third-party post processing but do not submit any native upscaling commands, ")
		TEXT("8192 retain the native pass's dependencies but replace the SDK commands with an output clear."),
		ECVF_RenderThreadSafe);
	TAutoConsoleVariable<int32> TraceFrames(TEXT("r.FidelityFX.FSR.TraceDispatchHistory"), 0,
		TEXT("Log this many game-view dispatch reset decisions when the value changes."), ECVF_RenderThreadSafe);

	struct FTextureCapture
	{
		const TCHAR* Name;
		FString ResourceName;
		FRDGTextureDesc Desc;
		FRHIGPUTextureReadback Readback;

		FTextureCapture(const TCHAR* InName, FRDGTextureRef Texture)
			: Name(InName), ResourceName(Texture->Name), Desc(Texture->Desc), Readback(InName) {}
	};

	struct FDispatchCapture
	{
		FString Folder;
		FString Metadata;
		TArray<TUniquePtr<FTextureCapture>> Textures;
	};

	TUniquePtr<FDispatchCapture> Pending;
	int32 PreviousCaptureId = 0;
	int32 PreviousTraceFrames = 0;
	int32 TraceRemaining = 0;

	void SaveIfReady()
	{
		if (!Pending || Pending->Textures.IsEmpty()) return;
		for (const auto& Item : Pending->Textures)
		{
			if (!Item->Readback.IsReady()) return;
		}

		IFileManager::Get().MakeDirectory(*Pending->Folder, true);
		for (const auto& Item : Pending->Textures)
		{
			const FIntPoint Extent = Item->Desc.Extent;
			const int32 PixelBytes = GPixelFormats[Item->Desc.Format].BlockBytes;
			const int32 LineBytes = PixelBytes * Extent.X;
			int32 SourcePitch = 0;
			const uint8* Source = static_cast<const uint8*>(Item->Readback.Lock(SourcePitch));
			if (!Source) continue;
			TArray<uint8> Data;
			Data.SetNumUninitialized(LineBytes * Extent.Y);
			for (int32 Row = 0; Row < Extent.Y; ++Row)
			{
				FMemory::Memcpy(Data.GetData() + Row * LineBytes, Source + Row * SourcePitch * PixelBytes, LineBytes);
			}
			Item->Readback.Unlock();
			FFileHelper::SaveArrayToFile(Data, *(Pending->Folder / FString(Item->Name) + TEXT(".bin")));
			Pending->Metadata += FString::Printf(TEXT("%s %s %d %d flags=0x%llx resource=%s\n"), Item->Name,
				GetPixelFormatString(Item->Desc.Format), Extent.X, Extent.Y, uint64(Item->Desc.Flags), *Item->ResourceName);
		}
		FFileHelper::SaveStringToFile(Pending->Metadata, *(Pending->Folder / TEXT("Dispatch.txt")));
		UE_LOG(LogFSR, Display, TEXT("FSR dispatch audit saved: %s"), *Pending->Folder);
		Pending.Reset();
	}
}
#endif

bool Begin(const FViewInfo& View, const ffxDispatchDescUpscale& Dispatch, uint64 Provider)
{
#if !UE_BUILD_SHIPPING
	SaveIfReady();
	if (!View.bIsGameView) return false;
	const int32 RequestedTrace = TraceFrames.GetValueOnRenderThread();
	if (RequestedTrace != PreviousTraceFrames)
	{
		TraceRemaining = FMath::Clamp(RequestedTrace, 0, 240);
		PreviousTraceFrames = RequestedTrace;
	}
	const int32 Id = CaptureId.GetValueOnRenderThread();
	const bool bCapture = Id > 0 && Id != PreviousCaptureId && !Pending;
	if (!bCapture && TraceRemaining <= 0) return false;

	const FString Info = FString::Printf(
		TEXT("frame=%u view=%u provider=%016llx cut=%d reset=%d render=%ux%u output=%ux%u pre_exposure=%.9g jitter=(%.6f,%.6f) origin=%s rotation=%s family=%p view_ptr=%p rect=(%d,%d)-(%d,%d) sdk_dispatch=%d"),
		uint32(View.Family->FrameNumber), View.ViewState ? View.ViewState->UniqueID : 0, Provider,
		View.bCameraCut, Dispatch.reset, Dispatch.renderSize.width, Dispatch.renderSize.height,
		Dispatch.upscaleSize.width, Dispatch.upscaleSize.height, Dispatch.preExposure,
		Dispatch.jitterOffset.x, Dispatch.jitterOffset.y, *View.ViewMatrices.GetViewOrigin().ToCompactString(),
		*View.ViewRotation.ToCompactString(), View.Family, &View,
		View.ViewRect.Min.X, View.ViewRect.Min.Y, View.ViewRect.Max.X, View.ViewRect.Max.Y,
		(VulkanHandoffMode() & (4096 | 8192)) == 0);
	if (TraceRemaining > 0)
	{
		--TraceRemaining;
		UE_LOG(LogFSR, Display, TEXT("FSR history audit: %s"), *Info);
	}
	if (bCapture)
	{
		PreviousCaptureId = Id;
		Pending = MakeUnique<FDispatchCapture>();
		Pending->Folder = FPaths::ProjectSavedDir() / TEXT("FSRDispatchAudit") / FString::FromInt(Id);
		Pending->Metadata = Info + TEXT("\n");
		return true;
	}
#endif
	return false;
}

bool CopyInputsAfterDispatch()
{
#if !UE_BUILD_SHIPPING
	return (CaptureMask.GetValueOnRenderThread() & 64) != 0;
#else
	return false;
#endif
}

int32 VulkanHandoffMode()
{
#if !UE_BUILD_SHIPPING && PLATFORM_LINUX
	return HandoffMode.GetValueOnRenderThread();
#else
	return 0;
#endif
}

FRDGTextureRef Recompose(FRDGBuilder& GraphBuilder, const FViewInfo& View,
	const FTranslucencyViewResourcesMap& Resources, FRDGTextureRef Composed)
{
#if PLATFORM_LINUX && !UE_BUILD_SHIPPING
	if (!View.bIsGameView || !Resources.IsValid() || !Composed
		|| FCString::Strcmp(Composed->Name, TEXT("PostDOFTranslucency.SceneColor")) != 0
		|| Composed->Desc.Format != PF_FloatR11G11B10 || View.FinalPostProcessSettings.DepthOfFieldScale > 0.f
		|| !View.FinalPostProcessSettings.WeightedBlendables.Array.IsEmpty() || View.LensDistortionLUT.IsEnabled())
	{
		return Composed;
	}

	const auto& Layer = Resources.Get(ETranslucencyPass::TPT_TranslucencyAfterDOF);
	if (!Layer.IsValid() || Layer.ViewRect != View.ViewRect || !Layer.ColorTexture.IsValid()
		|| Layer.ColorModulateTexture.IsValid())
	{
		return Composed;
	}
	FRDGTextureRef Opaque = View.GetSceneTexturesChecked()->Color.Resolve;
	FRDGTextureRef Translucency = Layer.ColorTexture.Resolve;
	if (!Opaque || Opaque->Desc.Extent != Composed->Desc.Extent || Translucency->Desc.Extent != Opaque->Desc.Extent
		|| Opaque->Desc.NumSamples != 1 || Translucency->Desc.NumSamples != 1)
	{
		return Composed;
	}

	const FRDGTextureDesc Desc = FRDGTextureDesc::Create2D(Opaque->Desc.Extent, PF_FloatRGBA,
		FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV);
	FRDGTextureRef Output = GraphBuilder.CreateTexture(Desc, TEXT("FSRAudit.ComputeTranslucency"));
	auto* Parameters = GraphBuilder.AllocParameters<FFSRAuditTranslucencyCS::FParameters>();
	Parameters->RectMin = View.ViewRect.Min;
	Parameters->RectSize = View.ViewRect.Size();
	Parameters->OpaqueColor = Opaque;
	Parameters->SeparateColor = Translucency;
	Parameters->OutputColor = GraphBuilder.CreateUAV(Output);
	const TShaderMapRef<FFSRAuditTranslucencyCS> Shader(View.ShaderMap);
	FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("FSRAudit.ComputeTranslucency"), Shader, Parameters,
		FComputeShaderUtils::GetGroupCount(Parameters->RectSize, FIntPoint(8, 8)));
	return Output;
#else
	return Composed;
#endif
}

void Copy(FRDGBuilder& GraphBuilder, const TCHAR* Name, FRDGTextureRef Texture)
{
#if !UE_BUILD_SHIPPING
	if (!Texture) return;
	const int32 Mask = CaptureMask.GetValueOnRenderThread();
	const bool bOutput = FCString::Strcmp(Name, TEXT("output")) == 0;
	int32 SelectedBit = bOutput ? 2 : 1;
	if (FCString::Strcmp(Name, TEXT("scene_color")) == 0) SelectedBit = 128;
	if (FCString::Strcmp(Name, TEXT("scene_target")) == 0) SelectedBit = 256;
	if (FCString::Strncmp(Name, TEXT("translucency_"), 13) == 0) SelectedBit = 1024;
	if (FCString::Strcmp(Name, TEXT("color")) == 0) SelectedBit |= 4;
	if (FCString::Strcmp(Name, TEXT("depth")) == 0) SelectedBit |= 8;
	if (FCString::Strcmp(Name, TEXT("motion")) == 0) SelectedBit |= 16;
	if (FCString::Strcmp(Name, TEXT("exposure")) == 0) SelectedBit |= 32;
	if (!(Mask & SelectedBit)) return;
	auto& Item = Pending->Textures.Add_GetRef(MakeUnique<FTextureCapture>(Name, Texture));
	AddEnqueueCopyPass(GraphBuilder, &Item->Readback, Texture);
#endif
}
}
