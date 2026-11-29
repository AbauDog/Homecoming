#include "HomecomingBattleSimCommandlet.h"

#include "Battle/BattleSim.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Spec/SpecLoader.h"

DEFINE_LOG_CATEGORY_STATIC(LogBattleSim, Log, All);

UHomecomingBattleSimCommandlet::UHomecomingBattleSimCommandlet()
{
	IsClient = false;
	IsServer = false;
	LogToConsole = true;
}

int32 UHomecomingBattleSimCommandlet::Main(const FString& Params)
{
	FString FleetAText, FleetBText, OutPath;
	FParse::Value(*Params, TEXT("A="), FleetAText, false);
	FParse::Value(*Params, TEXT("B="), FleetBText, false);
	FParse::Value(*Params, TEXT("Out="), OutPath);
	int32 Runs = 50;
	int64 Seed = 1;
	HomecomingBattle::FBattleSetup Setup;
	FParse::Value(*Params, TEXT("Runs="), Runs);
	FParse::Value(*Params, TEXT("Seed="), Seed);
	FParse::Value(*Params, TEXT("Distance="), Setup.DistanceM);
	FParse::Value(*Params, TEXT("Spacing="), Setup.SpacingM);
	FParse::Value(*Params, TEXT("Jitter="), Setup.JitterM);
	FParse::Value(*Params, TEXT("MaxSec="), Setup.MaxSeconds);
	FString Standoff;
	FParse::Value(*Params, TEXT("Standoff="), Standoff);
	Setup.bCloseToMinRange = !Standoff.Equals(TEXT("Max"), ESearchCase::IgnoreCase);
	Runs = FMath::Clamp(Runs, 1, 100000);

	FSimSpecTable Table;
	TArray<FString> Errors;
	const FString SpecDir = HomecomingSpec::DefaultSpecDir();
	if (!HomecomingSpec::LoadSpecTable(SpecDir, Table, Errors))
	{
		for (const FString& E : Errors) { UE_LOG(LogBattleSim, Error, TEXT("%s"), *E); }
		return 1;
	}
	TMap<FString, double> Costs;
	if (!HomecomingBattle::LoadBuildCosts(SpecDir, Table, Costs, Errors))
	{
		for (const FString& E : Errors) { UE_LOG(LogBattleSim, Error, TEXT("%s"), *E); }
		return 1;
	}
	FString Error;
	if (!HomecomingBattle::ParseFleet(FleetAText, Table, Setup.FleetA, Error) || !HomecomingBattle::ParseFleet(FleetBText, Table, Setup.FleetB, Error))
	{
		UE_LOG(LogBattleSim, Error, TEXT("%s"), *Error);
		UE_LOG(LogBattleSim, Error, TEXT("用法：-run=HomecomingBattleSim -A=\"Destroyer:2\" -B=\"Escort:4\" -Runs=100"));
		return 1;
	}

	UE_LOG(LogBattleSim, Display, TEXT("批次對戰：A = %s，B = %s，%d 場"), *HomecomingBattle::FleetToString(Setup.FleetA), *HomecomingBattle::FleetToString(Setup.FleetB), Runs);
	TArray<HomecomingBattle::FBattleResult> Results;
	Results.Reserve(Runs);
	const double StartTime = FPlatformTime::Seconds();
	for (int32 i = 0; i < Runs; ++i)
	{
		Setup.Seed = static_cast<uint64>(Seed) + static_cast<uint64>(i);
		Results.Add(HomecomingBattle::RunBattle(Table, Costs, Setup));
	}
	const double Elapsed = FPlatformTime::Seconds() - StartTime;

	if (OutPath.IsEmpty())
	{
		OutPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("BattleSim"), FString::Printf(TEXT("BattleSim_%s.csv"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"))));
	}
	OutPath = FPaths::ConvertRelativePathToFull(OutPath);
	// 含 BOM 的 UTF-8：Excel 直接開啟中文不會亂碼
	if (!FFileHelper::SaveStringToFile(HomecomingBattle::ResultsToCsv(Results), *OutPath, FFileHelper::EEncodingOptions::ForceUTF8))
	{
		UE_LOG(LogBattleSim, Error, TEXT("無法寫入 %s"), *OutPath);
		return 1;
	}

	TArray<FString> Lines;
	HomecomingBattle::Summarize(Setup, Results).ParseIntoArrayLines(Lines);
	for (const FString& L : Lines) { UE_LOG(LogBattleSim, Display, TEXT("[摘要] %s"), *L); }
	UE_LOG(LogBattleSim, Display, TEXT("[摘要] 耗時 %.1f 秒；CSV：%s"), Elapsed, *OutPath);
	return 0;
}
