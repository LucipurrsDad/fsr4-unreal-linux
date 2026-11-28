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
		RuntimeDependencies.Add(Path.Combine(PluginDirectory, "LICENSE.txt"), StagedFileType.NonUFS);
		RuntimeDependencies.Add(Path.Combine(PluginDirectory, "ffx-vk-linux.LICENSE"), StagedFileType.NonUFS);
		RuntimeDependencies.Add(Path.Combine(PluginDirectory, "Source", "fidelityfx-sdk", "Kits", "FidelityFX", "docs", "license.md"),
			StagedFileType.NonUFS);

		foreach (string Name in new[]
		{
			"libffx_vk_linux.so", "libffx_fsr4_features.so", "VkLayer_FFX_fsr4_features.json",
			"amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll"
		})
		{
			string PathInPlugin = Path.Combine(PluginDirectory, "Binaries", "ThirdParty", "Linux", Name);
			if (File.Exists(PathInPlugin))
			{
				RuntimeDependencies.Add(PathInPlugin, StagedFileType.NonUFS);
			}
		}
	}
}
