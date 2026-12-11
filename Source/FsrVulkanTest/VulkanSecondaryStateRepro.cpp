#include "VulkanSecondaryStateRepro.h"

#include "Async/Async.h"
#include "ClearQuad.h"
#include "HAL/PlatformMisc.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "RHI.h"
#include "RHICommandList.h"

namespace
{
	constexpr int32 Width = 64;
	constexpr int32 Height = 64;

	BEGIN_SHADER_PARAMETER_STRUCT(FReproRasterParameters, )
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	void Draw(FRHICommandList& RHICmdList, int32 ViewWidth, int32 ViewHeight, const FLinearColor& Color)
	{
		RHICmdList.SetViewport(0.f, 0.f, 0.f, float(ViewWidth), float(ViewHeight), 1.f);
		RHICmdList.SetScissorRect(false, 0, 0, 0, 0);
		DrawClearQuad(RHICmdList, Color);
	}
}

void RunVulkanSecondaryStateRepro()
{
	if (!GDynamicRHI || GDynamicRHI->GetInterfaceType() != ERHIInterfaceType::Vulkan || !GRHISupportsParallelRenderPasses)
	{
		UE_LOG(LogTemp, Error, TEXT("Secondary-state repro requires Vulkan with native parallel render passes."));
		FPlatformMisc::RequestExitWithStatus(false, 2, TEXT("VulkanSecondaryStateRepro"));
		return;
	}

	ENQUEUE_RENDER_COMMAND(VulkanSecondaryStateRepro)([](FRHICommandListImmediate& RHICmdList)
	{
		FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("Vulkan secondary state repro"), ERDGBuilderFlags::ParallelExecute);
		const FRDGTextureDesc Desc = FRDGTextureDesc::Create2D(FIntPoint(Width, Height), PF_B8G8R8A8,
			FClearValueBinding::Black, TexCreate_RenderTargetable | TexCreate_ShaderResource);
		const auto MakePass = [&GraphBuilder, &Desc](const TCHAR* Name)
		{
			FReproRasterParameters* Parameters = GraphBuilder.AllocParameters<FReproRasterParameters>();
			Parameters->RenderTargets[0] = FRenderTargetBinding(GraphBuilder.CreateTexture(Desc, Name), ERenderTargetLoadAction::EClear);
			return Parameters;
		};
		constexpr ERDGPassFlags PrimaryRaster = ERDGPassFlags::Raster | ERDGPassFlags::NeverCull
			| ERDGPassFlags::NeverMerge | ERDGPassFlags::NeverParallel;

		GraphBuilder.AddPass(RDG_EVENT_NAME("Prime primary graphics state"), MakePass(TEXT("Repro.Prime")), PrimaryRaster,
			[](FRHICommandListImmediate& Cmd) { Draw(Cmd, Width, Height, FLinearColor::Red); });
		GraphBuilder.AddDispatchPass(RDG_EVENT_NAME("Execute native secondary raster commands"), MakePass(TEXT("Repro.Secondary")),
			ERDGPassFlags::Raster | ERDGPassFlags::NeverCull,
			[](FRDGDispatchPassBuilder& Builder)
			{
				FRHICommandList* Secondary = Builder.CreateCommandList();
				checkf(Secondary->IsSubCommandList(), TEXT("The probe did not record a native secondary command list."));
				Draw(*Secondary, Width / 2, Height / 2, FLinearColor::Blue);
				Secondary->FinishRecording();
			});

		auto* FinalPass = MakePass(TEXT("Repro.Readback"));
		GraphBuilder.AddPass(RDG_EVENT_NAME("Reuse primary logical viewport and scissor"), FinalPass, PrimaryRaster,
			[](FRHICommandListImmediate& Cmd) { Draw(Cmd, Width, Height, FLinearColor::Green); });

		TRefCountPtr<IPooledRenderTarget> Result;
		GraphBuilder.QueueTextureExtraction(FinalPass->RenderTargets[0].GetTexture(), &Result);
		GraphBuilder.Execute();

		TArray<FColor> Pixels;
		RHICmdList.ReadSurfaceData(Result->GetRHI(), FIntRect(0, 0, Width, Height), Pixels, FReadSurfaceDataFlags());
		const int32 GreenPixels = Pixels.FilterByPredicate([](const FColor& Pixel) { return Pixel == FColor::Green; }).Num();
		const bool bPassed = GreenPixels == Width * Height;
		UE_LOG(LogTemp, Display, TEXT("Secondary-state repro: green=%d expected=%d parallel_raster=%d pass=%d"),
			GreenPixels, Width * Height, int32(GRHISupportsParallelRenderPasses), int32(bPassed));
		AsyncTask(ENamedThreads::GameThread, [bPassed]()
		{
			FPlatformMisc::RequestExitWithStatus(false, bPassed ? 0 : 1, TEXT("VulkanSecondaryStateRepro"));
		});
	});
}
