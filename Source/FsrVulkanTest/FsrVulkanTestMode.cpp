#include "FsrVulkanTestMode.h"
#include "VulkanSecondaryStateRepro.h"
#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/GameViewportClient.h"
#include "Engine/PointLight.h"
#include "Engine/StaticMeshActor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Particles/ParticleSystem.h"
#include "UObject/ConstructorHelpers.h"

AFsrVulkanTestMode::AFsrVulkanTestMode()
{
	PrimaryActorTick.bCanEverTick = true;
	DefaultPawnClass = nullptr;
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeAsset(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereAsset(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> EmissiveAsset(TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> TranslucentAsset(TEXT("/Engine/EngineDebugMaterials/M_SimpleUnlitTranslucent.M_SimpleUnlitTranslucent"));
	static ConstructorHelpers::FObjectFinder<UParticleSystem> ParticleAsset(TEXT("/Engine/Tutorial/SubEditors/TutorialAssets/TutorialParticleSystem.TutorialParticleSystem"));
	Cube = CubeAsset.Object;
	Sphere = SphereAsset.Object;
	Emissive = EmissiveAsset.Object;
	Translucent = TranslucentAsset.Object;
	Particles = ParticleAsset.Object;
}

AStaticMeshActor* AFsrVulkanTestMode::AddMesh(UStaticMesh* Mesh, FVector Location, FVector Scale, UMaterialInterface* Material)
{
	AStaticMeshActor* Actor = GetWorld()->SpawnActor<AStaticMeshActor>(Location, FRotator::ZeroRotator);
	auto* MeshComponent = Actor->GetStaticMeshComponent();
	MeshComponent->SetMobility(EComponentMobility::Movable);
	MeshComponent->SetStaticMesh(Mesh);
	if (Material)
	{
		MeshComponent->SetMaterial(0, Material);
	}
	Actor->SetActorScale3D(Scale);
	return Actor;
}

void AFsrVulkanTestMode::StartPlay()
{
	Super::StartPlay();
	if (FParse::Param(FCommandLine::Get(), TEXT("VulkanSecondaryStateRepro")))
	{
		RunVulkanSecondaryStateRepro();
		return;
	}
	AddMesh(Cube, {0, 0, -20}, {12, 12, 0.3});
	for (int32 Index = -7; Index <= 7; ++Index)
	{
		AddMesh(Cube, {240, Index * 50.0, 110}, {0.2, 0.05, 2.4});
	}
	MovingCube = AddMesh(Cube, {0, 0, 80}, {0.7, 0.7, 1.4});
	AddMesh(Sphere, {0, -160, 80}, {1, 1, 1}, Emissive);
	AddMesh(Sphere, {-60, 135, 90}, {1.25, 1.25, 1.25}, Translucent);
	if (Particles)
	{
		UGameplayStatics::SpawnEmitterAtLocation(this, Particles, {30, 185, 55});
	}
	auto* Light = GetWorld()->SpawnActor<ADirectionalLight>({0, 0, 300}, {-40, -35, 0});
	Light->GetLightComponent()->SetIntensity(4.0f);
	MovingLight = GetWorld()->SpawnActor<APointLight>({-100, 0, 150}, FRotator::ZeroRotator);
	MovingLight->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	MovingLight->GetLightComponent()->SetLightColor(FLinearColor(1.0, 0.1, 0.03));
	MovingLight->GetLightComponent()->SetIntensity(900.0f);
	Camera = GetWorld()->SpawnActor<ACameraActor>({-520, 0, 220}, {-15, 0, 0});
	if (APlayerController* Player = GetWorld()->GetFirstPlayerController())
	{
		Player->SetViewTarget(Camera);
	}
	FParse::Value(FCommandLine::Get(), TEXT("FsrCapture="), CapturePath);
	bExercise = FParse::Param(FCommandLine::Get(), TEXT("FsrExercise"));
	bProviderExercise = FParse::Param(FCommandLine::Get(), TEXT("FsrProviderExercise"));
}

void AFsrVulkanTestMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!MovingCube || !Camera)
	{
		return;
	}
	++Frame;
	Time += CapturePath.IsEmpty() ? DeltaSeconds : 1.0f / 60.0f;
	MovingCube->SetActorLocationAndRotation({0, 105.0 * FMath::Sin(Time * 1.5f), 80}, {0, Time * 68.0f, 0});
	MovingLight->SetActorLocation({-100, 220.0 * FMath::Sin(Time), 150});
	const FVector CameraLocation(-520, 65.0 * FMath::Sin(Time * 0.75f) + (bExercise && Frame >= 45 ? 65.0 : 0.0), 220);
	Camera->SetActorLocationAndRotation(CameraLocation, (FVector(55, 0, 85) - CameraLocation).Rotation());
	if (bExercise)
	{
		const auto SetQuality = [](int32 Mode)
		{
			IConsoleManager::Get().FindConsoleVariable(TEXT("r.FidelityFX.FSR.QualityMode"))->Set(Mode, ECVF_SetByConsole);
		};
		switch (Frame)
		{
		case 16: SetQuality(2); break;
		case 30: SetQuality(3); break;
		case 45: GetWorld()->GetFirstPlayerController()->PlayerCameraManager->SetGameCameraCutThisFrame(); break;
		case 51: SetQuality(4); break;
		case 60: SetQuality(0); break;
		case 75:
			SetQuality(1);
			IConsoleManager::Get().FindConsoleVariable(TEXT("r.FidelityFX.FSR.Sharpness"))->Set(0.4f, ECVF_SetByConsole);
			GetWorld()->GetFirstPlayerController()->ConsoleCommand(TEXT("r.SetRes 1600x900w"));
			break;
		default: break;
		}
	}
	if (bProviderExercise)
	{
		static constexpr int32 Modes[] = {0, 3, 4, 1, 0};
		const int32 Step = (Frame - 1) / 24;
		if (Step < UE_ARRAY_COUNT(Modes))
		{
			auto& Console = IConsoleManager::Get();
			const int32 Mode = Modes[Step];
			if (Frame % 24 == 1)
			{
				Console.FindConsoleVariable(TEXT("r.FidelityFX.FSR.RequestProvider"))->Set(Mode, ECVF_SetByConsole);
			}
			if (Frame % 24 == 0)
			{
				const int32 ML = Console.FindConsoleVariable(TEXT("r.FidelityFX.FSR.SupportsFSR412"))->GetInt();
				const int32 Compute = Console.FindConsoleVariable(TEXT("r.FidelityFX.FSR.SupportsFSR31"))->GetInt();
				const FString Active = Console.FindConsoleVariable(TEXT("r.FidelityFX.FSR.ActiveVersion"))->GetString();
				const FString Backend = Console.FindConsoleVariable(TEXT("r.FidelityFX.FSR.ActiveBackend"))->GetString();
				const bool bExpectML = (Mode == 0 || Mode == 4) && ML == 1;
				const bool bExpectCompute = !bExpectML && (Mode == 0 || Mode == 3) && Compute == 1;
				const bool bMatches = bExpectML ? Active == TEXT("4.1.2")
					: bExpectCompute ? Active.StartsWith(TEXT("3.1.")) : Active == TEXT("None");
				UE_LOG(LogTemp, Display, TEXT("FSR exercise: request=%d active=%s backend=%s ML=%d compute=%d matched=%d"),
					Mode, *Active, *Backend, ML, Compute, bMatches);
				if (ML < 0 || Compute < 0 || !bMatches)
				{
					FPlatformMisc::RequestExitWithStatus(false, 1);
				}
			}
		}
	}
	if (!CapturePath.IsEmpty() && Frame == (bProviderExercise ? 115 : 90))
	{
		FScreenshotRequest::RequestScreenshot(CapturePath, false, false);
	}
	if ((!CapturePath.IsEmpty() || bProviderExercise) && Frame >= 120)
	{
		FPlatformMisc::RequestExit(false);
	}
}
