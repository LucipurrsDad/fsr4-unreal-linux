#include "FFXFSRRuntimeLibrary.h"

namespace
{
FFFXFSRRuntimeInfo RuntimeInfo;
uint64 RuntimeGeneration = 0;

TAutoConsoleVariable<FString> ActiveVersion(TEXT("r.FidelityFX.FSR.ActiveVersion"), TEXT("None"),
	TEXT("Verified FSR provider that dispatched for the current request."), ECVF_ReadOnly);
TAutoConsoleVariable<FString> ActiveBackend(TEXT("r.FidelityFX.FSR.ActiveBackend"), TEXT("None"),
	TEXT("Rendering backend used for the FSR capability check."), ECVF_ReadOnly);
TAutoConsoleVariable<FString> CapabilityStatus(TEXT("r.FidelityFX.FSR.CapabilityStatus"), TEXT("Waiting for the rendering backend."),
	TEXT("Result of the most recent FSR provider selection."), ECVF_ReadOnly);
TAutoConsoleVariable<int32> SupportsML(TEXT("r.FidelityFX.FSR.SupportsFSR412"), -1,
	TEXT("FSR 4.1.2 capability: -1 unknown, 0 unavailable, 1 available."), ECVF_ReadOnly);
TAutoConsoleVariable<int32> SupportsCompute(TEXT("r.FidelityFX.FSR.SupportsFSR31"), -1,
	TEXT("FSR 3.1 capability: -1 unknown, 0 unavailable, 1 available."), ECVF_ReadOnly);
}

FFFXFSRRuntimeInfo UFFXFSRRuntimeLibrary::GetFSRRuntimeInfo()
{
	check(IsInGameThread());
	return RuntimeInfo;
}

void UFFXFSRRuntimeLibrary::SetFSRProviderMode(EFFXFSRProviderMode Provider)
{
	check(IsInGameThread());
	// Respect command-line, console and other higher-priority overrides.
	CVarFSRRequestProvider->Set(static_cast<int32>(Provider), ECVF_SetByGameOverride);
}

uint64 PublishFFXFSRSelection(FFFXFSRRuntimeInfo Info)
{
	check(IsInGameThread());
	RuntimeInfo = MoveTemp(Info);
	ActiveVersion->Set(TEXT("None"), ECVF_SetByCode);
	ActiveBackend->Set(RuntimeInfo.Backend.IsEmpty() ? TEXT("None") : *RuntimeInfo.Backend, ECVF_SetByCode);
	CapabilityStatus->Set(*RuntimeInfo.Status, ECVF_SetByCode);
	SupportsML->Set(RuntimeInfo.bCapabilitiesKnown ? int32(RuntimeInfo.bSupportsFSR412) : -1, ECVF_SetByCode);
	SupportsCompute->Set(RuntimeInfo.bCapabilitiesKnown ? int32(RuntimeInfo.bSupportsFSR31) : -1, ECVF_SetByCode);
	return ++RuntimeGeneration;
}

void ReportFFXFSRDispatch(uint64 Generation, FString Version)
{
	check(IsInGameThread());
	if (Generation == RuntimeGeneration && RuntimeInfo.ActiveVersion.IsEmpty())
	{
		RuntimeInfo.ActiveVersion = MoveTemp(Version);
		ActiveVersion->Set(*RuntimeInfo.ActiveVersion, ECVF_SetByCode);
	}
}
