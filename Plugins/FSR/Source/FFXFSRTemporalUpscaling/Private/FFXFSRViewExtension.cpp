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

#include "FFXFSRViewExtension.h"
#include "LogFFXFSR.h"
#include "FFXFSRTemporalUpscaler.h"
#include "FFXFSRTemporalUpscalerProxy.h"
#include "FFXFSRTemporalUpscaling.h"
#include "FFXFSRSettings.h"
#include "PostProcess/PostProcessing.h"
#include "Materials/Material.h"

#include "ScenePrivate.h"
#include "EngineUtils.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "LandscapeProxy.h"
#include "Misc/ScopeExit.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"

#if PLATFORM_LINUX && !UE_BUILD_SHIPPING && UE_VERSION_AT_LEAST(5, 5, 0)
#include "FFXFSRDispatchAudit.h"
#include "FFXFSRTemporalUpscalerHistory.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "RenderGraphUtils.h"
#endif

#if WITH_EDITOR
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "LevelEditorViewport.h"
#endif

static TAutoConsoleVariable<int32> CVarTraceFSRViewportFamilies(
	TEXT("r.FidelityFX.FSR.TraceViewportFamilies"), 0,
	TEXT("Development trace: a changed positive value logs up to 300 submitted view families and their camera poses."), ECVF_Default);

#if WITH_EDITOR
static const FLevelEditorViewportClient* FindLevelEditorViewport(const FSceneViewFamily& Family, const UWorld* World)
{
	if (World && World->WorldType == EWorldType::Editor && GEditor)
	{
		for (const FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			if (Client && Client->Viewport == Family.RenderTarget && Client->GetWorld() == World)
			{
				return Client;
			}
		}
	}
	return nullptr;
}
#endif

static bool IsFSRViewportEligible(const FSceneViewFamily& Family)
{
	const UWorld* World = Family.Scene ? Family.Scene->GetWorld() : nullptr;
	if (!World || !Family.RenderTarget)
	{
		return false;
	}

	if (World->IsGameWorld())
	{
		const UGameViewportClient* GameViewport = World->GetGameViewport();
		return GameViewport && GameViewport->Viewport == Family.RenderTarget;
	}

#if WITH_EDITOR
	return CVarEnableFSRInEditor.GetValueOnGameThread() != 0 && FindLevelEditorViewport(Family, World);
#else
	return false;
#endif
}

static void TraceFSRViewportFamily(const FSceneViewFamily& Family, bool bEligible)
{
	static int32 LastRequest = 0;
	static int32 Remaining = 0;
	const int32 Request = CVarTraceFSRViewportFamilies.GetValueOnGameThread();
	if (Request != LastRequest)
	{
		LastRequest = Request;
		Remaining = FMath::Clamp(Request, 0, 300);
	}
	if (Remaining == 0)
	{
		return;
	}
	--Remaining;
	const UWorld* World = Family.Scene ? Family.Scene->GetWorld() : nullptr;
	FString EditorCamera;
#if WITH_EDITOR
	if (const auto* Client = FindLevelEditorViewport(Family, World))
	{
		EditorCamera = FString::Printf(TEXT(" editor_origin=%s editor_rotation=%s"),
			*Client->GetViewLocation().ToCompactString(), *Client->GetViewRotation().ToCompactString());
	}
#endif
	for (const FSceneView* View : Family.Views)
	{
		if (View)
		{
			UE_LOG(LogFSR, Display, TEXT("FSR viewport: frame=%u family=%p target=%p world=%s type=%d eligible=%d fsr=%d aa=%d state=%p capture=%d origin=%s rotation=%s%s"),
				Family.FrameNumber, &Family, Family.RenderTarget, *GetNameSafe(World), World ? int32(World->WorldType) : -1,
				bEligible, FFXFSRTemporalUpscaler::IsInstalledForFamily(&Family), int32(View->AntiAliasingMethod),
				View->State, View->bIsSceneCapture, *View->ViewMatrices.GetViewOrigin().ToCompactString(),
				*View->ViewRotation.ToCompactString(), *EditorCamera);
		}
	}
}

static void ForceLandscapeHISMMobility(FSceneViewFamily& InViewFamily, ALandscapeProxy* Landscape)
{
	for (FCachedLandscapeFoliage::TGrassSet::TIterator Iter(Landscape->FoliageCache.CachedGrassComps); Iter; ++Iter)
	{
		ULandscapeComponent* Component = (*Iter).Key.BasedOn.Get();
		if (Component)
		{
			UHierarchicalInstancedStaticMeshComponent* Used = (*Iter).Foliage.Get();
			if (Used && Used->Mobility == EComponentMobility::Static)
			{
				if (CVarFSRForceLandscapeHISMMobility.GetValueOnGameThread() == 2)
				{
#if UE_VERSION_AT_LEAST(4, 27, 0)
					TArray<FStaticMaterial> const& Materials = Used->GetStaticMesh()->GetStaticMaterials();
#else
					TArray<FStaticMaterial> const& Materials = Used->GetStaticMesh()->StaticMaterials;
#endif
					for (auto MaterialInfo : Materials)
					{
						const UMaterial* Material = MaterialInfo.MaterialInterface->GetMaterial_Concurrent();
#if UE_VERSION_AT_LEAST(5, 7, 0)
						if (const FMaterialResource* MaterialResource = Material->GetMaterialResource(InViewFamily.GetShaderPlatform()))
#else
						if (const FMaterialResource* MaterialResource = Material->GetMaterialResource(InViewFamily.GetFeatureLevel()))
#endif
						{
							check(IsInGameThread());
							bool bAlwaysHasVelocity = MaterialResource->MaterialModifiesMeshPosition_GameThread();
							if (bAlwaysHasVelocity)
							{
								Used->Mobility = EComponentMobility::Stationary;
								break;
							}
						}
					}
				}
				else
				{
					Used->Mobility = EComponentMobility::Stationary;
				}
			}
		}
	}
}

FFXFSRViewExtension::FFXFSRViewExtension(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister)
, bFSRSupported(false)
{
	static IConsoleVariable* CVarMinAutomaticViewMipBiasMin = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewTextureMipBias.Min"));
	static IConsoleVariable* CVarMinAutomaticViewMipBiasOffset = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewTextureMipBias.Offset"));
	static IConsoleVariable* CVarVertexDeformationOutputsVelocity = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Velocity.EnableVertexDeformation"));
	static IConsoleVariable* CVarVelocityEnableLandscapeGrass = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Velocity.EnableLandscapeGrass"));
	static IConsoleVariable* CVarSeparateTranslucency = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SeparateTranslucency"));
	static IConsoleVariable* CVarSSRExperimentalDenoiser = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SSR.ExperimentalDenoiser"));

	bFSRSupported = GDynamicRHI && GDynamicRHI->GetInterfaceType() == ERHIInterfaceType::Vulkan;
#if PLATFORM_WINDOWS
	bFSRSupported |= GDynamicRHI && GDynamicRHI->GetInterfaceType() == ERHIInterfaceType::D3D12;
#endif

	VertexDeformationOutputsVelocity = CVarVertexDeformationOutputsVelocity ? CVarVertexDeformationOutputsVelocity->GetInt() : 0;
	VelocityEnableLandscapeGrass = CVarVelocityEnableLandscapeGrass ? CVarVelocityEnableLandscapeGrass->GetInt() : 0;
	MinAutomaticViewMipBiasMin = CVarMinAutomaticViewMipBiasMin ? CVarMinAutomaticViewMipBiasMin->GetFloat() : 0;
	MinAutomaticViewMipBiasOffset = CVarMinAutomaticViewMipBiasOffset ? CVarMinAutomaticViewMipBiasOffset->GetFloat() : 0;
	SeparateTranslucency = CVarSeparateTranslucency ? CVarSeparateTranslucency->GetInt() : 0;
	SSRExperimentalDenoiser = CVarSSRExperimentalDenoiser ? CVarSSRExperimentalDenoiser->GetInt() : 0;

	IFFXFSRTemporalUpscalingModule& FSRModuleInterface = FModuleManager::GetModuleChecked<IFFXFSRTemporalUpscalingModule>(TEXT("FFXFSRTemporalUpscaling"));
	if (FSRModuleInterface.GetTemporalUpscaler() == nullptr)
	{
		FFXFSRTemporalUpscalingModule& FSRModule = (FFXFSRTemporalUpscalingModule&)FSRModuleInterface;
		TSharedPtr<FFXFSRTemporalUpscaler, ESPMode::ThreadSafe> FSRTemporalUpscaler = MakeShared<FFXFSRTemporalUpscaler, ESPMode::ThreadSafe>();
		FSRModule.SetTemporalUpscaler(FSRTemporalUpscaler);
	}
}

void FFXFSRViewExtension::SetupViewFamily(FSceneViewFamily& InViewFamily)
{
	if (!IsFSRViewportEligible(InViewFamily))
	{
		return;
	}

	if (InViewFamily.GetFeatureLevel() > ERHIFeatureLevel::SM5 || (bFSRSupported && InViewFamily.GetFeatureLevel() == ERHIFeatureLevel::SM5))
	{
		static IConsoleVariable* CVarMinAutomaticViewMipBiasMin = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewTextureMipBias.Min"));
		static IConsoleVariable* CVarMinAutomaticViewMipBiasOffset = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ViewTextureMipBias.Offset"));
		static IConsoleVariable* CVarVertexDeformationOutputsVelocity = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Velocity.EnableVertexDeformation"));
		static IConsoleVariable* CVarVelocityEnableLandscapeGrass = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Velocity.EnableLandscapeGrass"));
		static IConsoleVariable* CVarSeparateTranslucency = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SeparateTranslucency"));
		static IConsoleVariable* CVarSSRExperimentalDenoiser = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SSR.ExperimentalDenoiser"));
		IFFXFSRTemporalUpscalingModule& FSRModuleInterface = FModuleManager::GetModuleChecked<IFFXFSRTemporalUpscalingModule>(TEXT("FFXFSRTemporalUpscaling"));
		FFXFSRTemporalUpscaler* Upscaler = FSRModuleInterface.GetFSRUpscaler();
		check(Upscaler);
		Upscaler->UpdateProvider();

		// PIE and editor viewports run in the same process. Keep project-wide overrides
		// out of that process; eligibility and the upscaler itself are still per family.
		if (GIsEditor)
		{
			return;
		}

		const bool EnableFSR = Upscaler->IsApiSupported() && CVarEnableFSR.GetValueOnGameThread() != 0;

		if (EnableFSR)
		{
			if (CVarFSRForceVertexDeformationOutputsVelocity.GetValueOnGameThread() && CVarVertexDeformationOutputsVelocity != nullptr && VertexDeformationOutputsVelocity == 0 && CVarVertexDeformationOutputsVelocity->GetInt() == 0)
			{
				VertexDeformationOutputsVelocity = CVarVertexDeformationOutputsVelocity->GetInt();
				CVarVertexDeformationOutputsVelocity->Set(1, EConsoleVariableFlags::ECVF_SetByCode);
			}

			if (CVarFSRForceVertexDeformationOutputsVelocity.GetValueOnGameThread() && CVarVelocityEnableLandscapeGrass != nullptr && VelocityEnableLandscapeGrass == 0 && CVarVelocityEnableLandscapeGrass->GetInt() == 0)
			{
				VelocityEnableLandscapeGrass = CVarVelocityEnableLandscapeGrass->GetInt();
				CVarVelocityEnableLandscapeGrass->Set(1, EConsoleVariableFlags::ECVF_SetByCode);
			}

			if (CVarFSRForceLandscapeHISMMobility.GetValueOnGameThread())
			{
				// Landscape Hierarchical Instanced Static Mesh components are usually foliage and thus might use WPO.
				// To make it generate motion vectors it can't be Static which is hard-coded into the Engine.
#if UE_VERSION_AT_LEAST(5, 0, 0)
				for (ALandscapeProxy* Landscape : TObjectRange<ALandscapeProxy>(RF_ClassDefaultObject | RF_ArchetypeObject, true, EInternalObjectFlags::Garbage))
#else
				for (ALandscapeProxy* Landscape : TObjectRange<ALandscapeProxy>(RF_ClassDefaultObject | RF_ArchetypeObject, true, EInternalObjectFlags::PendingKill))
#endif
				{
					ForceLandscapeHISMMobility(InViewFamily, Landscape);
				}
			}
		}

		if (PreviousFSRState != EnableFSR)
		{
			// Update tracking of the FSR state when it is changed
			PreviousFSRState = EnableFSR;

			if (EnableFSR)
			{
				// When toggling reapply the settings that FSR wants to override
				if (CVarFSRAdjustMipBias.GetValueOnGameThread())
				{
					if (CVarMinAutomaticViewMipBiasMin != nullptr)
					{
						MinAutomaticViewMipBiasMin = CVarMinAutomaticViewMipBiasMin->GetFloat();
						CVarMinAutomaticViewMipBiasMin->Set(float(0.f + log2(1.f / 3.0f) - 1.0f + FLT_EPSILON), EConsoleVariableFlags::ECVF_SetByCode);
					}
					if (CVarMinAutomaticViewMipBiasOffset != nullptr)
					{
						MinAutomaticViewMipBiasOffset = CVarMinAutomaticViewMipBiasOffset->GetFloat();
						CVarMinAutomaticViewMipBiasOffset->Set(float(-1.0f + FLT_EPSILON), EConsoleVariableFlags::ECVF_SetByCode);
					}
				}

				if (CVarFSRForceVertexDeformationOutputsVelocity.GetValueOnGameThread())
				{
					if (CVarVertexDeformationOutputsVelocity != nullptr)
					{
						CVarVertexDeformationOutputsVelocity->Set(1, EConsoleVariableFlags::ECVF_SetByCode);
					}
					if (CVarVelocityEnableLandscapeGrass != nullptr)
					{
						CVarVelocityEnableLandscapeGrass->Set(1, EConsoleVariableFlags::ECVF_SetByCode);
					}
				}

				if (CVarFSRCreateReactiveMask->GetInt())
				{
					if (CVarSeparateTranslucency != nullptr)
					{
						SeparateTranslucency = CVarSeparateTranslucency->GetInt();
						CVarSeparateTranslucency->Set(1, EConsoleVariableFlags::ECVF_SetByCode);
					}
					if (CVarSSRExperimentalDenoiser != nullptr)
					{
						SSRExperimentalDenoiser = CVarSSRExperimentalDenoiser->GetInt();
						CVarFSRUseExperimentalSSRDenoiser->Set(SSRExperimentalDenoiser, EConsoleVariableFlags::ECVF_SetByCode);
						CVarSSRExperimentalDenoiser->Set(1, EConsoleVariableFlags::ECVF_SetByCode);
					}
				}
			}
			// Put the variables FSR modifies back to the way they were when FSR was toggled on.
			else
			{
				if (CVarFSRAdjustMipBias.GetValueOnGameThread())
				{
					if (CVarMinAutomaticViewMipBiasMin != nullptr)
					{
						CVarMinAutomaticViewMipBiasMin->Set(MinAutomaticViewMipBiasMin, EConsoleVariableFlags::ECVF_SetByCode);
					}
					if (CVarMinAutomaticViewMipBiasOffset != nullptr)
					{
						CVarMinAutomaticViewMipBiasOffset->Set(MinAutomaticViewMipBiasOffset, EConsoleVariableFlags::ECVF_SetByCode);
					}
				}

				if (CVarFSRForceVertexDeformationOutputsVelocity.GetValueOnGameThread())
				{
					if (CVarVertexDeformationOutputsVelocity != nullptr)
					{
						CVarVertexDeformationOutputsVelocity->Set(VertexDeformationOutputsVelocity, EConsoleVariableFlags::ECVF_SetByCode);
					}
					if (CVarVelocityEnableLandscapeGrass != nullptr)
					{
						CVarVelocityEnableLandscapeGrass->Set(VelocityEnableLandscapeGrass, EConsoleVariableFlags::ECVF_SetByCode);
					}
				}

				if (CVarFSRCreateReactiveMask->GetInt())
				{
					if (CVarSeparateTranslucency != nullptr)
					{
						CVarSeparateTranslucency->Set(SeparateTranslucency, EConsoleVariableFlags::ECVF_SetByCode);
					}
					if (CVarSSRExperimentalDenoiser != nullptr)
					{
						CVarSSRExperimentalDenoiser->Set(SSRExperimentalDenoiser, EConsoleVariableFlags::ECVF_SetByCode);
					}
				}
			}
		}
	}
}

void FFXFSRViewExtension::BeginRenderViewFamily(FSceneViewFamily& InViewFamily)
{
	const bool bEligible = IsFSRViewportEligible(InViewFamily);
	ON_SCOPE_EXIT { TraceFSRViewportFamily(InViewFamily, bEligible); };
	if (!bEligible)
	{
		return;
	}

	if (InViewFamily.GetFeatureLevel() > ERHIFeatureLevel::SM5 || (bFSRSupported && InViewFamily.GetFeatureLevel() == ERHIFeatureLevel::SM5))
	{
		IFFXFSRTemporalUpscalingModule& FSRModuleInterface = FModuleManager::GetModuleChecked<IFFXFSRTemporalUpscalingModule>(TEXT("FFXFSRTemporalUpscaling"));
		FFXFSRTemporalUpscaler* Upscaler = FSRModuleInterface.GetFSRUpscaler();
		if (InViewFamily.Views.IsEmpty())
		{
			return;
		}
		for (const FSceneView* View : InViewFamily.Views)
		{
			if (!View || !View->State || View->bIsSceneCapture || View->bIsReflectionCapture || View->bIsPlanarReflection
				|| View->PrimaryScreenPercentageMethod != EPrimaryScreenPercentageMethod::TemporalUpscale)
			{
				return;
			}
		}

		if (!GIsEditor)
		{
			Upscaler->SetSSRShader(GetGlobalShaderMap(InViewFamily.GetFeatureLevel()));
		}
#if WITH_EDITOR
		if (GIsEditor && !Upscaler->IsEnabledInEditor())
		{
			return;
		}
#endif

		if (Upscaler->IsApiSupported() && CVarEnableFSR.GetValueOnGameThread() && !InViewFamily.GetTemporalUpscalerInterface())
		{
			Upscaler->UpdateDynamicResolutionState();
#if UE_VERSION_AT_LEAST(5, 1, 0)
			InViewFamily.SetTemporalUpscalerInterface(new FFXFSRTemporalUpscalerProxy(Upscaler));
#else
			InViewFamily.SetTemporalUpscalerInterface(Upscaler);
#endif
		}
	}
}

#if UE_VERSION_AT_LEAST(5, 0, 0)
void FFXFSRViewExtension::PreRenderView_RenderThread(FRenderGraphType& GraphBuilder, FSceneView& InView)
#else
void FFXFSRViewExtension::PreRenderView_RenderThread(FRHICommandListImmediate& RHICmdList, FSceneView& InView)
#endif
{
#if UE_VERSION_AT_LEAST(5, 0, 0)
	// FSR can access the previous frame of Lumen data at this point, but not later where it will be replaced with the current frame's which won't be accessible when FSR runs.
	if (InView.GetFeatureLevel() > ERHIFeatureLevel::SM5 || (bFSRSupported && InView.GetFeatureLevel() == ERHIFeatureLevel::SM5))
	{
		if (FFXFSRTemporalUpscaler::IsInstalledForFamily(InView.Family))
		{
			IFFXFSRTemporalUpscalingModule& FSRModuleInterface = FModuleManager::GetModuleChecked<IFFXFSRTemporalUpscalingModule>(TEXT("FFXFSRTemporalUpscaling"));
			FSRModuleInterface.GetFSRUpscaler()->SetLumenReflections(InView);
		}
	}
#endif
}

void FFXFSRViewExtension::PrePostProcessPass_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessingInputs& Inputs)
{
	// FSR requires the separate translucency data which is only available through the post-inputs so bind them to the upscaler now.
	if (View.GetFeatureLevel() > ERHIFeatureLevel::SM5 || (bFSRSupported && View.GetFeatureLevel() == ERHIFeatureLevel::SM5))
	{
		if (FFXFSRTemporalUpscaler::IsInstalledForFamily(View.Family))
		{
			IFFXFSRTemporalUpscalingModule& FSRModuleInterface = FModuleManager::GetModuleChecked<IFFXFSRTemporalUpscalingModule>(TEXT("FFXFSRTemporalUpscaling"));
			FSRModuleInterface.GetFSRUpscaler()->SetPostProcessingInputs(View, Inputs);
		}
	}
}

#if PLATFORM_LINUX && !UE_BUILD_SHIPPING && UE_VERSION_AT_LEAST(5, 5, 0)
void FFXFSRViewExtension::SubscribeToPostProcessingPass(EPostProcessingPass Pass, const FSceneView& View,
	FPostProcessingPassDelegateArray& Callbacks, bool bIsPassEnabled)
{
	if (Pass != EPostProcessingPass::AfterDOF || !(FFXFSRDispatchAudit::VulkanHandoffMode() & 1024))
	{
		return;
	}
	const auto* Upscaler = View.Family->GetTemporalUpscalerInterface();
	if (!Upscaler || Upscaler->GetDebugName() != FFXFSRTemporalUpscalerHistory::GetUpscalerName())
	{
		return;
	}
	Callbacks.Add(FPostProcessingPassDelegate::CreateLambda(
		[](FRDGBuilder& GraphBuilder, const FSceneView&, const FPostProcessMaterialInputs& Inputs)
		{
			const FScreenPassTexture Source = Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
			FRDGTextureRef Copy = GraphBuilder.CreateTexture(Source.Texture->Desc, TEXT("FSRAudit.PreTranslucencyColor"));
			AddCopyTexturePass(GraphBuilder, Source.Texture, Copy);
			return FScreenPassTexture(Copy, Source.ViewRect);
		}));
}
#endif

#if UE_VERSION_AT_LEAST(5, 0, 0)
void FFXFSRViewExtension::PostRenderViewFamily_RenderThread(FRenderGraphType& GraphBuilder, FSceneViewFamily& InViewFamily)
#else
void FFXFSRViewExtension::PostRenderViewFamily_RenderThread(FRHICommandListImmediate& RHICmdList, FSceneViewFamily& InViewFamily)
#endif
{
	// As FSR retains pointers/references to objects the engine is not expecting, clear them out now to prevent leaks or accessing stale pointers.
	if (InViewFamily.GetFeatureLevel() > ERHIFeatureLevel::SM5 || (bFSRSupported && InViewFamily.GetFeatureLevel() == ERHIFeatureLevel::SM5))
	{
		IFFXFSRTemporalUpscalingModule& FSRModuleInterface = FModuleManager::GetModuleChecked<IFFXFSRTemporalUpscalingModule>(TEXT("FFXFSRTemporalUpscaling"));
		// We have to call this every frame, regardless of the value of r.FidelityFX.FSR.Enabled, to prevent the upscaler from potentially using stale transient resources.
		FSRModuleInterface.GetFSRUpscaler()->EndOfFrame(InViewFamily);
	}
}
