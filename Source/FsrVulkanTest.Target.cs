using UnrealBuildTool;

public class FsrVulkanTestTarget : TargetRules
{
	public FsrVulkanTestTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V5;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_6;
		ExtraModuleNames.Add("FsrVulkanTest");
	}
}
