using UnrealBuildTool;

// 遊戲與表現層：讀取規格資料表、顯示模擬結果、接收玩家輸入。
// 只讀取 HomecomingSim 的狀態，不直接修改模擬（一律透過指令）。
public class Homecoming : ModuleRules
{
	public Homecoming(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "HomecomingSim" });
		PrivateDependencyModuleNames.AddRange(new string[] {
			"Json",       // 讀取 Data/Spec/*.json（Spec/SpecLoader）
			"InputCore",  // 按鍵（Game/HomecomingPlayerController）
			"Slate",      // 畫面文字（Game/HomecomingHUD，Slate 文字元件含中文字型）
			"SlateCore",
			"ProceduralMeshComponent", // 暫代模型（Art/ShipMeshBuilder：依外觀資料組成的船與砲塔）
		});
	}
}
