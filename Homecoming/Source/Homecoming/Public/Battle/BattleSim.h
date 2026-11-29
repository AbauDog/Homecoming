// 批次對戰模擬器（第 3 步 3.5）：無畫面跑 N 場「A 艦隊 vs B 艦隊」，用來校準 Excel 數值。
//
// 每場：兩隊相距 DistanceM 公尺、各自排成方陣（每場依種子隨機偏移 ±JitterM），
// 由暫定的戰術 AI 下指令（每 0.5 秒：朝最近的敵艦前進，進入停止距離就停下開火；
// 停止距離預設為最短攻擊射程的 80%，可改為最遠射程的 80%；正式 AI 在第 5 步）。
// 所有指令都走指令流（確定性），同樣的設定與種子必定得到同樣的結果。
#pragma once

#include "CoreMinimal.h"
#include "SimWorld.h"

namespace HomecomingBattle
{
	struct FFleetEntry
	{
		FString ShipId;  // 程式ID（例：Destroyer）
		int32 Count = 0;
	};

	struct FBattleSetup
	{
		TArray<FFleetEntry> FleetA;
		TArray<FFleetEntry> FleetB;
		int32 DistanceM = 2500;   // 兩隊方陣中心的距離
		int32 SpacingM = 80;      // 方陣中船與船的間距
		int32 JitterM = 20;       // 每艘船的隨機偏移（依種子；讓每場不同）
		int32 MaxSeconds = 600;   // 超過就判平手
		uint64 Seed = 1;
		/**
		 * 暫定 AI 的停止距離：true = 接近到「最短」攻擊射程的 80%（所有武器都能開火；預設），
		 * false = 停在「最遠」攻擊射程的 80%（遠距放風箏）。
		 */
		bool bCloseToMinRange = true;
	};

	struct FSideResult
	{
		int32 Ships = 0;
		int32 Survivors = 0;
		double CostStart = 0;      // 製造資源（Golden.json 的 BuildCost）
		double CostRemaining = 0;
		double ArmorRemaining = 0; // 剩餘裝甲 ÷ 開局裝甲（0～1）
	};

	struct FBattleResult
	{
		uint64 Seed = 0;
		int32 Winner = -1;         // 0 = A、1 = B、-1 = 平手（時間到或同歸於盡）
		double DurationSec = 0;
		FSideResult A;
		FSideResult B;
		FSimCombatStats Stats;
		uint64 FinalChecksum = 0;
	};

	/** 解析艦隊字串「Destroyer:2,Escort:4」（也接受 + 或 ; 分隔）；船艦必須存在於規格表。 */
	HOMECOMING_API bool ParseFleet(const FString& Text, const FSimSpecTable& Table, TArray<FFleetEntry>& Out, FString& OutError);

	/** 讀取 Golden.json 每艘船的某個欄位（例：BuildCost、VisualLength）：程式ID → 數值；規格表的每艘船都必須有。 */
	HOMECOMING_API bool LoadGoldenValues(const FString& SpecDir, const FSimSpecTable& Table, const TCHAR* Field, TMap<FString, double>& OutValues, TArray<FString>& OutErrors);

	/** 讀取 Golden.json 的 BuildCost（匯出工具算出、已與 Excel 比對）：程式ID → 製造資源；規格表的每艘船都必須有。 */
	HOMECOMING_API bool LoadBuildCosts(const FString& SpecDir, const FSimSpecTable& Table, TMap<FString, double>& OutCosts, TArray<FString>& OutErrors);

	/** 佈陣後的一艘船。 */
	struct FPlacedShip
	{
		int32 Id = 0;      // 模擬中的船艦 Id
		int32 Team = 0;    // 0 = A、1 = B
		FString ShipId;    // 程式ID
	};

	/**
	 * 依設定把兩隊排成方陣加入世界（A 在 x = 0 朝 +X、B 在 x = DistanceM 朝 −X；每艘依種子隨機偏移）。
	 * World 必須已 SetSpecTable。批次模擬器與畫面版（第 4 步）共用，同設定同種子的位置完全相同。
	 */
	HOMECOMING_API TArray<FPlacedShip> PlaceFleets(FSimWorld& World, const FSimSpecTable& Table, const FBattleSetup& Setup);

	/** 暫定 AI 的停止距離：攻擊武器中最短（bCloseToMinRange）或最遠射程的 80%；0 = 沒有攻擊武器（不移動）。 */
	HOMECOMING_API FFix PlaceholderStandoff(const FSimShipSpec& Spec, const FSimSpecTable& Table, bool bCloseToMinRange);

	/**
	 * 暫定戰術 AI（正式 AI 在第 5 步）：朝最近的敵艦前進、進入停止距離就停下；牽引光束可用時鎖定射程內最近的敵艦。
	 * OnlyTeam = 只替這一隊下指令（−1 = 兩隊都下）。Standoff = 船艦 Id → 停止距離。
	 */
	HOMECOMING_API void PlaceholderAICommands(const FSimWorld& World, const TMap<int32, FFix>& Standoff, int32 OnlyTeam, TArray<FSimCommand>& Out);

	/** 跑一場。 */
	HOMECOMING_API FBattleResult RunBattle(const FSimSpecTable& Table, const TMap<FString, double>& Costs, const FBattleSetup& Setup);

	/** 每場一列的 CSV（含標題列）。 */
	HOMECOMING_API FString ResultsToCsv(const TArray<FBattleResult>& Results);

	/** 多場的摘要文字（勝率、平均時間、剩餘製造資源、交換比）。 */
	HOMECOMING_API FString Summarize(const FBattleSetup& Setup, const TArray<FBattleResult>& Results);

	/** 艦隊的文字表示（例：Destroyer×2 + Escort×4）。 */
	HOMECOMING_API FString FleetToString(const TArray<FFleetEntry>& Fleet);
}
