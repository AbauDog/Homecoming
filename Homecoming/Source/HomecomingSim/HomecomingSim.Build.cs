using UnrealBuildTool;

// 確定性模擬核心（GDD §15.1 lockstep(確定性鎖步)）。
// 規則：只依賴 Core；不得加入 CoreUObject / Engine / 物理相關模組，
// 模擬中不得使用浮點、引擎時間、FMath::Rand 等非決定性來源。
public class HomecomingSim : ModuleRules
{
	public HomecomingSim(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core" });
	}
}
