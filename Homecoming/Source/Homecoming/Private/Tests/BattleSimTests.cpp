// 批次對戰模擬器測試（第 3 步 3.5）：艦隊字串解析、同設定同結果、不同種子不同結果、CSV 與摘要。
#include "Misc/AutomationTest.h"
#include "Battle/BattleSim.h"
#include "Spec/SpecLoader.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags BattleTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	bool LoadAll(FAutomationTestBase& Test, FSimSpecTable& Table, TMap<FString, double>& Costs)
	{
		TArray<FString> Errors;
		const FString Dir = HomecomingSpec::DefaultSpecDir();
		const bool bOk = HomecomingSpec::LoadSpecTable(Dir, Table, Errors) && HomecomingBattle::LoadBuildCosts(Dir, Table, Costs, Errors);
		for (const FString& E : Errors) { Test.AddError(E); }
		return bOk;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBattleParseFleetTest, "Homecoming.Sim.Battle.ParseFleet", BattleTestFlags)
bool FBattleParseFleetTest::RunTest(const FString& Parameters)
{
	FSimSpecTable Table;
	TMap<FString, double> Costs;
	if (!LoadAll(*this, Table, Costs))
	{
		return false;
	}
	TArray<HomecomingBattle::FFleetEntry> Fleet;
	FString Error;
	TestTrue(TEXT("「Destroyer:2, Escort:4」"), HomecomingBattle::ParseFleet(TEXT("Destroyer:2, Escort:4"), Table, Fleet, Error));
	TestTrue(TEXT("解析出兩種船、數量正確"), Fleet.Num() == 2 && Fleet[0].ShipId == TEXT("Destroyer") && Fleet[0].Count == 2 && Fleet[1].Count == 4);
	TestTrue(TEXT("省略數量 = 1，也接受 + 分隔"), HomecomingBattle::ParseFleet(TEXT("Cruiser+Escort:3"), Table, Fleet, Error) && Fleet[0].Count == 1 && Fleet[1].Count == 3);
	TestFalse(TEXT("不存在的船 → 錯誤"), HomecomingBattle::ParseFleet(TEXT("Battlestar:1"), Table, Fleet, Error));
	TestFalse(TEXT("數量 0 → 錯誤"), HomecomingBattle::ParseFleet(TEXT("Escort:0"), Table, Fleet, Error));
	TestFalse(TEXT("空字串 → 錯誤"), HomecomingBattle::ParseFleet(TEXT(""), Table, Fleet, Error));
	TestTrue(TEXT("Golden.json 有各船的製造資源"), Costs.Contains(TEXT("Destroyer")) && Costs[TEXT("Destroyer")] > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBattleDeterministicTest, "Homecoming.Sim.Battle.Deterministic", BattleTestFlags)
bool FBattleDeterministicTest::RunTest(const FString& Parameters)
{
	FSimSpecTable Table;
	TMap<FString, double> Costs;
	if (!LoadAll(*this, Table, Costs))
	{
		return false;
	}
	HomecomingBattle::FBattleSetup Setup;
	FString Error;
	HomecomingBattle::ParseFleet(TEXT("Destroyer:1"), Table, Setup.FleetA, Error);
	HomecomingBattle::ParseFleet(TEXT("Escort:2"), Table, Setup.FleetB, Error);
	Setup.MaxSeconds = 300;

	Setup.Seed = 3;
	const HomecomingBattle::FBattleResult A = HomecomingBattle::RunBattle(Table, Costs, Setup);
	const HomecomingBattle::FBattleResult B = HomecomingBattle::RunBattle(Table, Costs, Setup);
	Setup.Seed = 4;
	const HomecomingBattle::FBattleResult C = HomecomingBattle::RunBattle(Table, Costs, Setup);

	TestTrue(TEXT("同設定同種子 → 結果完全相同"), A.FinalChecksum == B.FinalChecksum && A.Winner == B.Winner && A.DurationSec == B.DurationSec);
	TestNotEqual(TEXT("不同種子 → 佈陣與亂數不同，結果不同"), A.FinalChecksum, C.FinalChecksum);
	TestTrue(TEXT("雙方艘數與製造資源正確"), A.A.Ships == 1 && A.B.Ships == 2 && A.A.CostStart == Costs[TEXT("Destroyer")] && A.B.CostStart == 2 * Costs[TEXT("Escort")]);
	TestTrue(TEXT("有交戰（雙方都有損傷或有一方全滅）"), A.A.ArmorRemaining < 1.0 || A.B.ArmorRemaining < 1.0);

	const TArray<HomecomingBattle::FBattleResult> Results = { A, C };
	TArray<FString> CsvLines;
	HomecomingBattle::ResultsToCsv(Results).ParseIntoArrayLines(CsvLines);
	TestEqual(TEXT("CSV：標題 + 2 列"), CsvLines.Num(), 3);
	TestTrue(TEXT("CSV 標題含勝方欄"), CsvLines.Num() > 0 && CsvLines[0].Contains(TEXT("勝方")));
	const FString Summary = HomecomingBattle::Summarize(Setup, Results);
	TestTrue(TEXT("摘要含勝率與交換比"), Summary.Contains(TEXT("A 勝")) && Summary.Contains(TEXT("交換比")));
	AddInfo(Summary.Replace(TEXT("\n"), TEXT(" ／ ")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
