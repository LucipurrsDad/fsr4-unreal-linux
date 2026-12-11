using UnrealBuildTool;

// Loads after the RHI exists and before the game's first swapchain (LoadingPhase PostSplashScreen), which is the one
// moment the frame generation swapchain can take the place of Unreal's own. The work is in FFXVulkanBackend.
public class FFXFrameGeneration : ModuleRules
{
	public FFXFrameGeneration(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrecompileForTargets = PrecompileTargetsType.Any;
		PrivateDependencyModuleNames.AddRange(new[] { "Core", "RHI", "FFXShared", "FFXFSRApi" });
	}
}
