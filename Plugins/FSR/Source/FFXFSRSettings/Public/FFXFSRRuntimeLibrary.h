#pragma once

#include "FFXFSRSettings.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "FFXFSRRuntimeLibrary.generated.h"

USTRUCT(BlueprintType)
struct FFXFSRSETTINGS_API FFFXFSRRuntimeInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	EFFXFSRProviderMode RequestedProvider = EFFXFSRProviderMode::Automatic;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	FString ActiveVersion;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	FString Backend;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	bool bCapabilitiesKnown = false;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	bool bSupportsFSR412 = false;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	bool bSupportsFSR31 = false;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	FString MLStatus;

	UPROPERTY(BlueprintReadOnly, Category = "FSR")
	FString Status = TEXT("Waiting for the rendering backend.");
};

UCLASS()
class FFXFSRSETTINGS_API UFFXFSRRuntimeLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
public:
	// ActiveVersion is empty until this selection records a successful dispatch.
	UFUNCTION(BlueprintPure, Category = "Rendering|FSR")
	static FFFXFSRRuntimeInfo GetFSRRuntimeInfo();

	// Changes the requested provider for this session. Does not change the Enabled master switch.
	UFUNCTION(BlueprintCallable, Category = "Rendering|FSR")
	static void SetFSRProviderMode(EFFXFSRProviderMode Provider);
};

// Used by the temporal module on the game thread.
FFXFSRSETTINGS_API uint64 PublishFFXFSRSelection(FFFXFSRRuntimeInfo Info);
FFXFSRSETTINGS_API void ReportFFXFSRDispatch(uint64 Generation, FString Version);
