using UnrealBuildTool;

public class HomecomingTarget : TargetRules
{
	public HomecomingTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.AddRange(new string[] { "HomecomingSim", "Homecoming" });
	}
}
