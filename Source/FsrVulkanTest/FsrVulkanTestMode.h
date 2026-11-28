#pragma once

#include "GameFramework/GameModeBase.h"
#include "FsrVulkanTestMode.generated.h"

class ACameraActor;
class APointLight;
class AStaticMeshActor;
class UMaterialInterface;
class UParticleSystem;
class UStaticMesh;

UCLASS()
class AFsrVulkanTestMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AFsrVulkanTestMode();
	void StartPlay() override;
	void Tick(float DeltaSeconds) override;

private:
	AStaticMeshActor* AddMesh(UStaticMesh* Mesh, FVector Location, FVector Scale, UMaterialInterface* Material = nullptr);

	UPROPERTY() TObjectPtr<UStaticMesh> Cube;
	UPROPERTY() TObjectPtr<UStaticMesh> Sphere;
	UPROPERTY() TObjectPtr<UMaterialInterface> Emissive;
	UPROPERTY() TObjectPtr<UMaterialInterface> Translucent;
	UPROPERTY() TObjectPtr<UParticleSystem> Particles;
	UPROPERTY() TObjectPtr<AStaticMeshActor> MovingCube;
	UPROPERTY() TObjectPtr<APointLight> MovingLight;
	UPROPERTY() TObjectPtr<ACameraActor> Camera;
	FString CapturePath;
	bool bExercise = false;
	bool bProviderExercise = false;
	int32 Frame = 0;
	float Time = 0.0f;
};
