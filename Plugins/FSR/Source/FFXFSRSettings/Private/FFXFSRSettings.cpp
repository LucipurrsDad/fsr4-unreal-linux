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

#include "FFXFSRSettings.h"

#include "Misc/EngineVersionComparison.h"
// Variant of UE_VERSION_NEWER_THAN that is true if the engine version is at or later than the specified, used to better handle version differences in the codebase.
#define UE_VERSION_AT_LEAST(MajorVersion, MinorVersion, PatchVersion)	\
	UE_GREATER_SORT(ENGINE_MAJOR_VERSION, MajorVersion, UE_GREATER_SORT(ENGINE_MINOR_VERSION, MinorVersion, UE_GREATER_SORT(ENGINE_PATCH_VERSION, PatchVersion, true)))

#include "CoreMinimal.h"
#include "Interfaces/IPluginManager.h"
#if UE_VERSION_AT_LEAST(5, 0, 0)
#include "Misc/ConfigCacheIni.h"
#endif
#if UE_VERSION_AT_LEAST(5, 1, 0)
#include "Misc/ConfigUtilities.h"
#endif

#define LOCTEXT_NAMESPACE "FFXFSRModule"

IMPLEMENT_MODULE(FFXFSRSettingsModule, FFXFSRSettings)

//------------------------------------------------------------------------------------------------------
// Console variables that control how FSR operates.
//------------------------------------------------------------------------------------------------------
TAutoConsoleVariable<int32> CVarEnableFSR(
	TEXT("r.FidelityFX.FSR.Enabled"),
	1,
	TEXT("Enable FSR Upscaling"),
	ECVF_RenderThreadSafe);

TAutoConsoleVariable<int32> CVarEnableFSRInEditor(
	TEXT("r.FidelityFX.FSR.ExperimentalEditorViewport"),
	0,
	TEXT("Experimental FSR in ordinary level editor viewports. Does not control PIE or other gameplay viewports."),
	ECVF_RenderThreadSafe);

TAutoConsoleVariable<int32> CVarFSRAdjustMipBias(
	TEXT("r.FidelityFX.FSR.AdjustMipBias"),
	1,
	TEXT("Allow FSR Upscaling to adjust the minimum global texture mip bias (r.ViewTextureMipBias.Min & r.ViewTextureMipBias.Offset)"),
	ECVF_ReadOnly);

TAutoConsoleVariable<int32> CVarFSRForceVertexDeformationOutputsVelocity(
	TEXT("r.FidelityFX.FSR.ForceVertexDeformationOutputsVelocity"),
	1,
	TEXT("Allow FSR Upscaling to enable r.Velocity.EnableVertexDeformation to ensure that materials that use World-Position-Offset render valid velocities."),
	ECVF_ReadOnly);

TAutoConsoleVariable<int32> CVarFSRForceLandscapeHISMMobility(
	TEXT("r.FidelityFX.FSR.ForceLandscapeHISMMobility"),
	0,
	TEXT("Allow FSR Upscaling to force the mobility of Landscape actors Hierarchical Instance Static Mesh components that use World-Position-Offset materials so they render valid velocities.\nSetting 1/'All Instances' is faster on the CPU, 2/'Instances with World-Position-Offset' is faster on the GPU."),
	ECVF_ReadOnly);

TAutoConsoleVariable<float> CVarFSRSharpness(
	TEXT("r.FidelityFX.FSR.Sharpness"),
	0.0f,
	TEXT("Range from 0.0 to 1.0, when greater than 0 this enables Robust Contrast Adaptive Sharpening Filter to sharpen the output image. Default is 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRAutoExposure(
	TEXT("r.FidelityFX.FSR.AutoExposure"),
	0,
	TEXT("True to use FSR Upscaling's own auto-exposure, otherwise the engine's auto-exposure value is used."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRHistoryFormat(
	TEXT("r.FidelityFX.FSR.HistoryFormat"),
	0,
	TEXT("Selects the bit-depth for the FS32 history texture format, defaults to PF_FloatRGBA but can be set to PF_FloatR11G11B10 to reduce bandwidth at the expense of quality.\n")
	TEXT(" 0 - PF_FloatRGBA\n")
	TEXT(" 1 - PF_FloatR11G11B10\n"),
	ECVF_RenderThreadSafe);

TAutoConsoleVariable<int32> CVarFSRCreateReactiveMask(
	TEXT("r.FidelityFX.FSR.CreateReactiveMask"),
	1,
	TEXT("Enable to generate a mask from the SceneColor, GBuffer & ScreenspaceReflections that determines how reactive each pixel should be. Defaults to 1 (Enabled)."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskReflectionScale(
	TEXT("r.FidelityFX.FSR.ReactiveMaskReflectionScale"),
	0.4f,
	TEXT("Range from 0.0 to 1.0 (Default 0.4), scales the Unreal engine reflection contribution to the reactive mask, which can be used to control the amount of aliasing on reflective surfaces."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskRoughnessScale(
	TEXT("r.FidelityFX.FSR.ReactiveMaskRoughnessScale"),
	0.15f,
	TEXT("Range from 0.0 to 1.0 (Default 0.15), scales the GBuffer roughness to provide a fallback value for the reactive mask when screenspace & planar reflections are disabled or don't affect a pixel."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskRoughnessBias(
	TEXT("r.FidelityFX.FSR.ReactiveMaskRoughnessBias"),
	0.25f,
	TEXT("Range from 0.0 to 1.0 (Default 0.25), biases the reactive mask value when screenspace/planar reflections are weak with the GBuffer roughness to account for reflection environment captures."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskRoughnessMaxDistance(
	TEXT("r.FidelityFX.FSR.ReactiveMaskRoughnessMaxDistance"),
	6000.0f,
	TEXT("Maximum distance in world units for using material roughness to contribute to the reactive mask, the maximum of this value and View.FurthestReflectionCaptureDistance will be used. Default is 6000.0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRReactiveMaskRoughnessForceMaxDistance(
	TEXT("r.FidelityFX.FSR.ReactiveMaskRoughnessForceMaxDistance"),
	0,
	TEXT("Enable to force the maximum distance in world units for using material roughness to contribute to the reactive mask rather than using View.FurthestReflectionCaptureDistance. Defaults to 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskReflectionLumaBias(
	TEXT("r.FidelityFX.FSR.ReactiveMaskReflectionLumaBias"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default: 0.0), biases the reactive mask by the luminance of the reflection. Use to balance aliasing against ghosting on brightly lit reflective surfaces."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveHistoryTranslucencyBias(
	TEXT("r.FidelityFX.FSR.ReactiveHistoryTranslucencyBias"),
	0.5f,
	TEXT("Range from 0.0 to 1.0 (Default: 1.0), scales how much translucency suppresses history via the reactive mask. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveHistoryTranslucencyLumaBias(
	TEXT("r.FidelityFX.FSR.ReactiveHistoryTranslucencyLumaBias"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), biases how much the translucency suppresses history via the reactive mask by the luminance of the transparency. Higher values will make bright translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskTranslucencyBias(
	TEXT("r.FidelityFX.FSR.ReactiveMaskTranslucencyBias"),
	1.0f,
	TEXT("Range from 0.0 to 1.0 (Default: 1.0), scales how much contribution translucency makes to the reactive mask. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskTranslucencyLumaBias(
	TEXT("r.FidelityFX.FSR.ReactiveMaskTranslucencyLumaBias"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), biases the translucency contribution to the reactive mask by the luminance of the transparency. Higher values will make bright translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskTranslucencyMaxDistance(
	TEXT("r.FidelityFX.FSR.ReactiveMaskTranslucencyMaxDistance"),
	500000.0f,
	TEXT("Maximum distance in world units for using translucency to contribute to the reactive mask. This is a way to remove sky-boxes and other back-planes from the reactive mask, at the expense of nearer translucency not being reactive. Default is 500000.0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskForceReactiveMaterialValue(
	TEXT("r.FidelityFX.FSR.ReactiveMaskForceReactiveMaterialValue"),
	0.0f,
	TEXT("Force the reactive mask value for Reactive Shading Model materials, when > 0 this value can be used to override the value supplied in the Material Graph. Default is 0 (Off)."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRReactiveMaskReactiveShadingModelID(
	TEXT("r.FidelityFX.FSR.ReactiveMaskReactiveShadingModelID"),
	MSM_NUM,
	TEXT("Treat the specified shading model as reactive, taking the CustomData0.x value as the reactive value to write into the mask. Default is MSM_NUM (Off)."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRUseExperimentalSSRDenoiser(
	TEXT("r.FidelityFX.FSR.UseSSRExperimentalDenoiser"),
	0,
	TEXT("Set to 1 to use r.SSR.ExperimentalDenoiser when FSR Upscaling is enabled. This is required when r.FidelityFX.FSR.CreateReactiveMask is enabled as the FSR plugin sets r.SSR.ExperimentalDenoiser to 1 in order to capture reflection data to generate the reactive mask. Default is 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRDeDitherMode(
	TEXT("r.FidelityFX.FSR.DeDither"),
	2,
	TEXT("Adds an extra pass to de-dither and avoid dithered/thin appearance. Default is 2 - Hair only. \n")
	TEXT(" 0 - Off. \n")
	TEXT(" 1 - Full. Attempts to de-dither the whole scene. \n")
	TEXT(" 2 - Hair only. Will only de-dither around Hair shading model pixels - requires the Deferred Renderer. \n"),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRQualityMode(
	TEXT("r.FidelityFX.FSR.QualityMode"),
	1,
	TEXT("FSR Upscaling Mode [0-4].  Lower values yield superior images.  Higher values yield improved performance.  Default is 1 - Quality.\n")
	TEXT(" 0 - Native AA			1.0x \n")
	TEXT(" 1 - Quality				1.5x \n")
	TEXT(" 2 - Balanced				1.7x \n")
	TEXT(" 3 - Performance			2.0x \n")
	TEXT(" 4 - Ultra Performance	3.0x \n"),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRQuantizeInternalTextures(
	TEXT("r.FidelityFX.FSR.QuantizeInternalTextures"),
	0,
	TEXT("Setting this to 1 will round up the size of some internal texture to ensure a specific divisibility. Default is 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskPreDOFTranslucencyScale(
	TEXT("r.FidelityFX.FSR.ReactiveMaskPreDOFTranslucencyScale"),
	0.8f,
	TEXT("Range from 0.0 to 1.0 (Default 0.8), scales how much contribution pre-Depth-of-Field translucency color makes to the reactive mask. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRReactiveMaskPreDOFTranslucencyMax(
	TEXT("r.FidelityFX.FSR.ReactiveMaskPreDOFTranslucencyMax"),
	0,
	TEXT("Toggle to determine whether to use the max(SceneColorPostDepthOfField - SceneColorPreDepthOfField) or length(SceneColorPostDepthOfField - SceneColorPreDepthOfField) to determine the contribution of Pre-Depth-of-Field translucency. Default is 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskCustomStencilScale(
	TEXT("r.FidelityFX.FSR.ReactiveMaskCustomStencilScale"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), scales how much customm stencil values contribute to the reactive mask. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveHistoryCustomStencilScale(
	TEXT("r.FidelityFX.FSR.ReactiveHistoryCustomStencilScale"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), scales how much customm stencil values contribute to supressing hitory. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskDeferredDecalScale(
	TEXT("r.FidelityFX.FSR.ReactiveMaskDeferredDecalScale"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), scales how much deferred decal values contribute to the reactive mask. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveHistoryDeferredDecalScale(
	TEXT("r.FidelityFX.FSR.ReactiveHistoryDeferredDecalScale"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), scales how much deferred decal values contribute to supressing hitory. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRCustomStencilMask(
	TEXT("r.FidelityFX.FSR.CustomStencilMask"),
	0,
	TEXT("A bitmask 0-255 (0-0xff) used when accessing the custom stencil to read reactive mask values. Setting to 0 will disable use of the custom-depth/stencil buffer. Default is 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRCustomStencilShift(
	TEXT("r.FidelityFX.FSR.CustomStencilShift"),
	0,
	TEXT("Bitshift to apply to the value read from the custom stencil when using it to provide reactive mask values. Default is 0."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveMaskTAAResponsiveValue(
	TEXT("r.FidelityFX.FSR.ReactiveMaskTAAResponsiveValue"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), value to write to reactive mask when pixels are marked in the stencil buffer as TAA Responsive. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactiveHistoryTAAResponsiveValue(
	TEXT("r.FidelityFX.FSR.ReactiveHistoryTAAResponsiveValue"),
	0.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.0), value to write to reactive history when pixels are marked in the stencil buffer as TAA Responsive. Higher values will make translucent materials more reactive which can reduce smearing."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRVelocityFactor(
	TEXT("r.FidelityFX.FSR.VelocityFactor"),
	1.0f,
	TEXT("Range from 0.0 to 1.0 (Default 1.0), value of 0.0f can improve temporal stability of bright pixels."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRReactivenessScale(
	TEXT("r.FidelityFX.FSR.ReactivenessScale"),
	1.0f,
	TEXT("Range from 0.0 to infinity (Default 1.0), meant for development purpose to test if writing a larger value to reactive mask reduces ghosting."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRShadingChangeScale(
	TEXT("r.FidelityFX.FSR.ShadingChangeScale"),
	1.0f,
	TEXT("Range from 0.0 to infinity (Default 1.0). Increasing this scales FSR Upscaling computed shading change value at read to have higher reactiveness"),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRAccumulationAddedPerFrame(
	TEXT("r.FidelityFX.FSR.AccumulationAddedPerFrame"),
	1.0f / 3.0f,
	TEXT("Range from 0.0 to 1.0 (Default 0.333). Corresponds to amount of accumulation added per frame at pixel coordinate where disocclusion occurred or when reactive mask value is > 0.0f. Decreasing this and drawing the ghosting object (IE no mv) to reactive mask with value close to 1.0f can decrease temporal ghosting. Decreasing this value could result in more thin feature pixels flickering."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<float> CVarFSRMinDisocclutionAccumulation(
	TEXT("r.FidelityFX.FSR.MinDisocclutionAccumulation"),
	-1.0f / 3.0f,
	TEXT("Range from -1.0 to 1.0 (Default -0.333). Increasing this value may reduce white pixel temporal flickering around swaying thin objects that are disoccluding one another often. Too high value may increase ghosting. A sufficiently negative value means for pixel coordinate at frame N that is disoccluded, add accumulation starting at frame N+2 based on r.FidelityFX.FSR.AccumulationAddedPerFrame."),
	ECVF_RenderThreadSafe
);

TAutoConsoleVariable<int32> CVarFSRRequestProvider(
	TEXT("r.FidelityFX.FSR.RequestProvider"),
	0,
	TEXT("FSR provider: 0 Automatic, 1 Disabled, 3 FSR 3.1 compute, 4 FSR 4.1.2 ML."),
	ECVF_RenderThreadSafe
);

//-------------------------------------------------------------------------------------
// Console variables for older builds
//-------------------------------------------------------------------------------------
#if UE_VERSION_OLDER_THAN(5, 1, 0)
TAutoConsoleVariable<float> CVarHDRMinLuminanceLog10(
	TEXT("r.HDR.Display.MinLuminanceLog10"),
	0,
	TEXT("Min luminance in nits log10."),
	ECVF_RenderThreadSafe);

TAutoConsoleVariable<int32> CVarHDRMaxLuminance(
	TEXT("r.HDR.Display.MaxLuminance"),
	0,
	TEXT("Max luminance in nits."),
	ECVF_RenderThreadSafe);
#endif

//-------------------------------------------------------------------------------------
// FFXFSRSettingsModule
//-------------------------------------------------------------------------------------
void FFXFSRSettingsModule::StartupModule()
{
	// Apply only registered upscaling settings. Older configs can still
	// contain FI/DX12 keys, which must not create placeholder CVars.
	UE::ConfigUtilities::ForEachCVarInSectionFromIni(TEXT("/Script/FFXFSRSettings.FFXFSRSettings"), *GEngineIni,
		[](IConsoleVariable* CVar, const FString& Name, const FString& Value)
		{
			if (Name.StartsWith(TEXT("r.FidelityFX.FSR.")))
			{
				CVar->Set(*Value, ECVF_SetByProjectSetting);
			}
		});
}

void FFXFSRSettingsModule::ShutdownModule()
{
}

//-------------------------------------------------------------------------------------
// UFFXFSRSettings
//-------------------------------------------------------------------------------------
UFFXFSRSettings::UFFXFSRSettings(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
}

FName UFFXFSRSettings::GetContainerName() const
{
	static const FName ContainerName("Project");
	return ContainerName;
}

FName UFFXFSRSettings::GetCategoryName() const
{
	static const FName EditorCategoryName("Plugins");
	return EditorCategoryName;
}

FName UFFXFSRSettings::GetSectionName() const
{
	static const FName EditorSectionName("FSR");
	return EditorSectionName;
}

void UFFXFSRSettings::PostInitProperties()
{
	Super::PostInitProperties(); 

#if WITH_EDITOR
	if(IsTemplate())
	{
		ImportConsoleVariableValues();
	}
#endif
}

#if WITH_EDITOR


void UFFXFSRSettings::PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);

	if(PropertyChangedEvent.Property)
	{
		ExportValuesToConsoleVariables(PropertyChangedEvent.Property);
	}
}

#endif

#undef LOCTEXT_NAMESPACE
