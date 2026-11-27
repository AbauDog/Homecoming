using UnrealBuildTool;

public class HomecomingEditorTarget : TargetRules
{
	public HomecomingEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.AddRange(new string[] { "HomecomingSim", "Homecoming" });
	}
}
