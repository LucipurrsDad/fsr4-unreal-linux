using System.IO;
using UnrealBuildTool;

public class FFXVulkanBackend : ModuleRules
{
	public FFXVulkanBackend(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrecompileForTargets = PrecompileTargetsType.Any;
		PrivateDependencyModuleNames.AddRange(new[]
		{
			"Core", "Projects", "RenderCore", "RHI", "VulkanRHI", "FFXShared", "FFXFSRApi"
		});
		AddEngineThirdPartyPrivateStaticDependencies(Target, "Vulkan");
		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "../fidelityfx-sdk/Kits/FidelityFX/framegeneration/include"));
		foreach (string Notice in new[] { "LICENSE.txt", "ffx-vk-linux.LICENSE", "THIRD-PARTY-NOTICES.md", "AMD-SDK-3RDPARTY.md", "SDK-SHA256SUMS" })
		{
			RuntimeDependencies.Add(Path.Combine(PluginDirectory, Notice), StagedFileType.NonUFS);
		}
		RuntimeDependencies.Add(Path.Combine(PluginDirectory, "Source", "fidelityfx-sdk", "Kits", "FidelityFX", "docs", "license.md"),
			StagedFileType.NonUFS);

		if (Target.Platform == UnrealTargetPlatform.Linux)
		{
			RuntimeDependencies.Add(Path.Combine(PluginDirectory, "Tools", "run-with-fsr4.sh"), StagedFileType.NonUFS);
			foreach (string Name in new[]
			{
				"libffx_vk_linux.so", "libffx_fsr4_features.so", "VkLayer_FFX_fsr4_features.json",
				"amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll", "amd_fidelityfx_framegeneration_vk.dll"
			})
			{
				string PathInPlugin = Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "Linux", Name);
				if (File.Exists(PathInPlugin))
				{
					RuntimeDependencies.Add(PathInPlugin, StagedFileType.NonUFS);
				}
			}
		}
		else if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			foreach (string Name in new[] { "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll" })
			{
				// The signed Vulkan PE files are identical for the Windows SDK and the Linux bridge.
				RuntimeDependencies.Add(Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "Win64", Name),
					Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "Linux", Name), StagedFileType.NonUFS);
			}
		}
	}
}
