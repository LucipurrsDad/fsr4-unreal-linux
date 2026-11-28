using System.IO;
using UnrealBuildTool;

public class FFXD3D12Backend : ModuleRules
{
	public FFXD3D12Backend(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrecompileForTargets = PrecompileTargetsType.Any;
		PrivateDependencyModuleNames.AddRange(new[] { "Core", "Projects", "RenderCore", "RHI", "D3D12RHI", "FFXShared" });
		AddEngineThirdPartyPrivateStaticDependencies(Target, "DX12");

		foreach (string Name in new[] { "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll" })
		{
			RuntimeDependencies.Add(Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "Win64", Name), StagedFileType.NonUFS);
		}
	}
}
