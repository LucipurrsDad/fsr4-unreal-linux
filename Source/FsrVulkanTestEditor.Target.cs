using UnrealBuildTool;

public class FsrVulkanTestEditorTarget : TargetRules
{
	public FsrVulkanTestEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V5;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_6;
		ExtraModuleNames.Add("FsrVulkanTest");
	}
}
