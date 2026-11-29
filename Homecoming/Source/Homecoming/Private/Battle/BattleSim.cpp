#include "Battle/BattleSim.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimCombat.h"

namespace
{
	/** 這艘船「能攻擊船」的武器中最短（bMin）或最遠的射程（點防專用不算）；0 = 沒有攻擊武器。 */
	FFix AttackRange(const FSimShipSpec& Ship, const FSimSpecTable& Table, bool bMin)
	{
		FFix Best = FFix::Zero();
		for (const FSimWeaponMount& M : Ship.Weapons)
		{
			const FSimWeaponSpec& W = Table.Weapons[M.WeaponIndex];
			if (SimCombat::IsDirectFireAntiShip(W) || SimCombat::IsLauncher(W) || SimCombat::IsDisableWeapon(W))
			{
				Best = Best.Raw == 0 ? W.Range : (bMin ? FFix::Min(Best, W.Range) : FFix::Max(Best, W.Range));
			}
		}
		return Best;
	}

	int32 TotalCount(const TArray<HomecomingBattle::FFleetEntry>& Fleet)
	{
		int32 N = 0;
		for (const HomecomingBattle::FFleetEntry& E : Fleet) { N += E.Count; }
		return N;
	}
}

FString HomecomingBattle::FleetToString(const TArray<FFleetEntry>& Fleet)
{
	TArray<FString> Parts;
	for (const FFleetEntry& E : Fleet) { Parts.Add(FString::Printf(TEXT("%s×%d"), *E.ShipId, E.Count)); }
	return FString::Join(Parts, TEXT(" + "));
}

bool HomecomingBattle::ParseFleet(const FString& Text, const FSimSpecTable& Table, TArray<FFleetEntry>& Out, FString& OutError)
{
	Out.Reset();
	FString Normalized = Text.Replace(TEXT("+"), TEXT(",")).Replace(TEXT(";"), TEXT(","));
	TArray<FString> Parts;
	Normalized.ParseIntoArray(Parts, TEXT(","), true);
	for (FString Part : Parts)
	{
		Part.TrimStartAndEndInline();
		if (Part.IsEmpty()) { continue; }
		FString Id = Part, CountText = TEXT("1");
		Part.Split(TEXT(":"), &Id, &CountText);
		Id.TrimStartAndEndInline();
		CountText.TrimStartAndEndInline();
		if (!Table.FindShip(Id))
		{
			OutError = FString::Printf(TEXT("艦隊「%s」：規格表沒有船艦「%s」"), *Text, *Id);
			return false;
		}
		const int32 Count = CountText.IsNumeric() ? FCString::Atoi(*CountText) : 0;
		if (Count <= 0)
		{
			OutError = FString::Printf(TEXT("艦隊「%s」：%s 的數量「%s」應為正整數"), *Text, *Id, *CountText);
			return false;
		}
		Out.Add({ Id, Count });
	}
	if (Out.Num() == 0)
	{
		OutError = FString::Printf(TEXT("艦隊「%s」是空的（格式：Destroyer:2,Escort:4）"), *Text);
		return false;
	}
	return true;
}

bool HomecomingBattle::LoadGoldenValues(const FString& SpecDir, const FSimSpecTable& Table, const TCHAR* Field, TMap<FString, double>& OutValues, TArray<FString>& OutErrors)
{
	OutValues.Reset();
	const FString Path = FPaths::Combine(SpecDir, TEXT("Golden.json"));
	FString Text;
	TSharedPtr<FJsonObject> Root;
	const TSharedPtr<FJsonObject>* Ships = nullptr;
	if (!FFileHelper::LoadFileToString(Text, *Path) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root)
		|| !Root.IsValid() || !Root->TryGetObjectField(TEXT("Ships"), Ships))
	{
		OutErrors.Add(FString::Printf(TEXT("讀不到 %s 的 Ships（請先執行 spec_export.py 匯出）"), *Path));
		return false;
	}
	const int32 ErrorsBefore = OutErrors.Num();
	for (const FSimShipSpec& Spec : Table.Ships)
	{
		const TSharedPtr<FJsonObject>* Ship = nullptr;
		double Value = 0;
		if ((*Ships)->TryGetObjectField(Spec.Id, Ship) && (*Ship)->TryGetNumberField(Field, Value))
		{
			OutValues.Add(Spec.Id, Value);
		}
		else
		{
			OutErrors.Add(FString::Printf(TEXT("Golden.json 沒有 %s 的 %s"), *Spec.Id, Field));
		}
	}
	return OutErrors.Num() == ErrorsBefore;
}

bool HomecomingBattle::LoadBuildCosts(const FString& SpecDir, const FSimSpecTable& Table, TMap<FString, double>& OutCosts, TArray<FString>& OutErrors)
{
	return LoadGoldenValues(SpecDir, Table, TEXT("BuildCost"), OutCosts, OutErrors);
}

TArray<HomecomingBattle::FPlacedShip> HomecomingBattle::PlaceFleets(FSimWorld& World, const FSimSpecTable& Table, const FBattleSetup& Setup)
{
	TArray<FPlacedShip> Placed;
	// 佈陣用的亂數（遊戲層的開局設定，與模擬內的亂數分開；同一個種子得到同樣的位置）
	FSimRandom Placement;
	Placement.State = SimRandom::Mix64(Setup.Seed ^ 0x504C414345ull);

	auto PlaceFleet = [&](int32 Team, const TArray<FFleetEntry>& Fleet)
	{
		const int32 Total = TotalCount(Fleet);
		int32 Cols = 1;
		while (Cols * Cols < Total) { ++Cols; }
		const int32 Rows = (Total + Cols - 1) / Cols;
		const int32 CenterX = Team == 0 ? 0 : Setup.DistanceM;
		const FFixVec3 Facing = Team == 0 ? FFixVec3::UnitX() : FFixVec3::FromInt(-1, 0, 0);
		int32 K = 0;
		for (const FFleetEntry& E : Fleet)
		{
			const FSimShipSpec& Spec = *Table.FindShip(E.ShipId);
			for (int32 i = 0; i < E.Count; ++i, ++K)
			{
				auto Jitter = [&](int32 Axis)
				{
					return Placement.Range(SimRandom::MakeKey(100 + Team, K, Axis), Setup.JitterM * 2 + 1) - Setup.JitterM;
				};
				// 方陣置中：座標 ×2 再除以 2，避免奇偶數列數時的半格誤差
				const FFix Y = FFix::FromRatio((K % Cols) * Setup.SpacingM * 2 - (Cols - 1) * Setup.SpacingM, 2) + FFix::FromInt(Jitter(1));
				const FFix Z = FFix::FromRatio((K / Cols) * Setup.SpacingM * 2 - (Rows - 1) * Setup.SpacingM, 2) + FFix::FromInt(Jitter(2));
				const FFixVec3 Pos = FFixVec3::Make(FFix::FromInt(CenterX + Jitter(0)), Y, Z);
				Placed.Add({ World.AddShip(Team, Pos, Spec, Facing), Team, E.ShipId });
			}
		}
	};
	PlaceFleet(0, Setup.FleetA);
	PlaceFleet(1, Setup.FleetB);
	return Placed;
}

FFix HomecomingBattle::PlaceholderStandoff(const FSimShipSpec& Spec, const FSimSpecTable& Table, bool bCloseToMinRange)
{
	return AttackRange(Spec, Table, bCloseToMinRange) * FFix::FromRatio(4, 5);
}

void HomecomingBattle::PlaceholderAICommands(const FSimWorld& World, const TMap<int32, FFix>& Standoff, int32 OnlyTeam, TArray<FSimCommand>& Out)
{
	for (const FSimShip& S : World.GetShips())
	{
		if (OnlyTeam >= 0 && S.Team != OnlyTeam)
		{
			continue;
		}
		const FSimShip* Nearest = nullptr;
		FFix NearestDist;
		for (const FSimShip& O : World.GetShips())
		{
			if (O.Team == S.Team) { continue; }
			const FFix D = (O.Position - S.Position).Length();
			if (!Nearest || D < NearestDist) { Nearest = &O; NearestDist = D; }
		}
		if (!Nearest) { continue; }
		// 牽引光束：充能完畢且最近的敵艦在射程內就鎖定（拖得動就拖走，拖不動就減速）
		if (S.TractorRange.Raw > 0 && S.TractorTargetId == 0 && S.TractorCooldown == 0 && !S.IsDisabled() && NearestDist <= S.TractorRange)
		{
			Out.Add(FSimCommand::Tractor(S.Team, S.Id, Nearest->Id));
		}
		const FFix Stop = Standoff.FindRef(S.Id);
		if (S.MaxAccel.Raw <= 0 || Stop.Raw <= 0)
		{
			continue; // 不能移動或沒有攻擊武器：原地不動
		}
		if (NearestDist > Stop)
		{
			Out.Add(FSimCommand::MoveTo(S.Team, S.Id, Nearest->Position));
		}
		else if (S.bHasMoveTarget)
		{
			Out.Add(FSimCommand::Stop(S.Team, S.Id));
		}
	}
}

HomecomingBattle::FBattleResult HomecomingBattle::RunBattle(const FSimSpecTable& Table, const TMap<FString, double>& Costs, const FBattleSetup& Setup)
{
	FBattleResult R;
	R.Seed = Setup.Seed;

	FSimWorld World;
	World.SetSpecTable(Table);
	World.SetMatchSeed(Setup.Seed);

	TMap<int32, double> ShipCost;
	TMap<int32, FFix> ShipStandoff; // 暫定 AI：停在攻擊射程（最短或最遠）的 80%
	FFix ArmorStart[2] = { FFix::Zero(), FFix::Zero() };
	for (const FPlacedShip& P : PlaceFleets(World, Table, Setup))
	{
		const FSimShipSpec& Spec = *Table.FindShip(P.ShipId);
		const double* Cost = Costs.Find(P.ShipId);
		ShipCost.Add(P.Id, Cost ? *Cost : 0.0);
		ShipStandoff.Add(P.Id, PlaceholderStandoff(Spec, Table, Setup.bCloseToMinRange));
		FSideResult& Side = P.Team == 0 ? R.A : R.B;
		Side.Ships += 1;
		Side.CostStart += Cost ? *Cost : 0.0;
		ArmorStart[P.Team] += Spec.Armor;
	}

	auto CountAlive = [&World](int32 Team)
	{
		int32 N = 0;
		for (const FSimShip& S : World.GetShips()) { N += S.Team == Team ? 1 : 0; }
		return N;
	};

	const int32 MaxTicks = Setup.MaxSeconds * FSimWorld::TicksPerSecond;
	TArray<FSimCommand> Cmds;
	for (int32 t = 0; t < MaxTicks; ++t)
	{
		if (CountAlive(0) == 0 || CountAlive(1) == 0)
		{
			break;
		}
		Cmds.Reset();
		if (t % 10 == 0) // 暫定戰術 AI：每 0.5 秒
		{
			PlaceholderAICommands(World, ShipStandoff, -1, Cmds);
		}
		World.Step(Cmds, SimRandom::Mix64(Setup.Seed ^ static_cast<uint64>(t)));
	}

	const int32 Alive0 = CountAlive(0), Alive1 = CountAlive(1);
	R.Winner = (Alive0 > 0 && Alive1 == 0) ? 0 : (Alive1 > 0 && Alive0 == 0) ? 1 : -1;
	R.DurationSec = static_cast<double>(World.GetTick()) / FSimWorld::TicksPerSecond;
	FFix ArmorLeft[2] = { FFix::Zero(), FFix::Zero() };
	for (const FSimShip& S : World.GetShips())
	{
		FSideResult& Side = S.Team == 0 ? R.A : R.B;
		Side.Survivors += 1;
		Side.CostRemaining += ShipCost.FindRef(S.Id);
		ArmorLeft[S.Team] += FFix::Max(FFix::Zero(), S.Armor);
	}
	R.A.ArmorRemaining = ArmorStart[0].Raw > 0 ? ArmorLeft[0].ToDoubleForDisplay() / ArmorStart[0].ToDoubleForDisplay() : 0;
	R.B.ArmorRemaining = ArmorStart[1].Raw > 0 ? ArmorLeft[1].ToDoubleForDisplay() / ArmorStart[1].ToDoubleForDisplay() : 0;
	R.Stats = World.GetCombatStats();
	R.FinalChecksum = World.Checksum();
	return R;
}

FString HomecomingBattle::ResultsToCsv(const TArray<FBattleResult>& Results)
{
	FString Csv = TEXT("場次,種子,勝方,戰鬥秒數,A艘數,A剩餘艘數,A製造資源,A剩餘製造資源,A剩餘裝甲%,")
		TEXT("B艘數,B剩餘艘數,B製造資源,B剩餘製造資源,B剩餘裝甲%,導彈發射,導彈被攔截,導彈被干擾,導彈改追誘餌,導彈引爆,點防射擊,誘餌釋放,牽引鎖定,校驗碼\n");
	for (int32 i = 0; i < Results.Num(); ++i)
	{
		const FBattleResult& R = Results[i];
		const TCHAR* Winner = R.Winner == 0 ? TEXT("A") : R.Winner == 1 ? TEXT("B") : TEXT("平手");
		Csv += FString::Printf(TEXT("%d,%llu,%s,%.2f,%d,%d,%.0f,%.0f,%.1f,%d,%d,%.0f,%.0f,%.1f,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%016llx\n"),
			i + 1, R.Seed, Winner, R.DurationSec,
			R.A.Ships, R.A.Survivors, R.A.CostStart, R.A.CostRemaining, R.A.ArmorRemaining * 100.0,
			R.B.Ships, R.B.Survivors, R.B.CostStart, R.B.CostRemaining, R.B.ArmorRemaining * 100.0,
			R.Stats.ProjectilesLaunched, R.Stats.ProjectilesIntercepted, R.Stats.ProjectilesJammed, R.Stats.ProjectilesDecoyed,
			R.Stats.ProjectilesDetonated, R.Stats.PointDefenseShots, R.Stats.DecoysDeployed, R.Stats.TractorLocks, R.FinalChecksum);
	}
	return Csv;
}

FString HomecomingBattle::Summarize(const FBattleSetup& Setup, const TArray<FBattleResult>& Results)
{
	const int32 N = Results.Num();
	if (N == 0)
	{
		return TEXT("沒有對戰結果");
	}
	int32 WinA = 0, WinB = 0, Draw = 0;
	double Duration = 0, CostA = 0, CostB = 0, LeftA = 0, LeftB = 0;
	double Launched = 0, Intercepted = 0, Jammed = 0, Decoyed = 0, Detonated = 0, TractorLocks = 0;
	for (const FBattleResult& R : Results)
	{
		Launched += R.Stats.ProjectilesLaunched;
		Intercepted += R.Stats.ProjectilesIntercepted;
		Jammed += R.Stats.ProjectilesJammed;
		Decoyed += R.Stats.ProjectilesDecoyed;
		Detonated += R.Stats.ProjectilesDetonated;
		TractorLocks += R.Stats.TractorLocks;
		WinA += R.Winner == 0 ? 1 : 0;
		WinB += R.Winner == 1 ? 1 : 0;
		Draw += R.Winner == -1 ? 1 : 0;
		Duration += R.DurationSec;
		CostA += R.A.CostStart;
		CostB += R.B.CostStart;
		LeftA += R.A.CostRemaining;
		LeftB += R.B.CostRemaining;
	}
	const double LostA = (CostA - LeftA) / N, LostB = (CostB - LeftB) / N;
	FString S;
	S += FString::Printf(TEXT("A：%s（製造資源 %.0f）\n"), *FleetToString(Setup.FleetA), CostA / N);
	S += FString::Printf(TEXT("B：%s（製造資源 %.0f）\n"), *FleetToString(Setup.FleetB), CostB / N);
	S += FString::Printf(TEXT("距離 %d m、停止距離＝%s射程 80%%，%d 場：A 勝 %d（%.1f%%）、B 勝 %d（%.1f%%）、平手 %d（%.1f%%）\n"),
		Setup.DistanceM, Setup.bCloseToMinRange ? TEXT("最短") : TEXT("最遠"), N, WinA, 100.0 * WinA / N, WinB, 100.0 * WinB / N, Draw, 100.0 * Draw / N);
	S += FString::Printf(TEXT("平均戰鬥 %.1f 秒；平均剩餘製造資源 A %.1f%%、B %.1f%%\n"),
		Duration / N, CostA > 0 ? 100.0 * LeftA / CostA : 0.0, CostB > 0 ? 100.0 * LeftB / CostB : 0.0);
	if (Launched > 0)
	{
		S += FString::Printf(TEXT("每場平均導彈／魚雷：發射 %.1f、被攔截 %.1f、被干擾 %.1f、改追誘餌 %.1f、引爆 %.1f\n"),
			Launched / N, Intercepted / N, Jammed / N, Decoyed / N, Detonated / N);
	}
	if (TractorLocks > 0)
	{
		S += FString::Printf(TEXT("每場平均牽引鎖定 %.1f 次\n"), TractorLocks / N);
	}
	if (LostA > 0)
	{
		S += FString::Printf(TEXT("交換比：A 每損失 1 製造資源，摧毀 B %.2f"), LostB / LostA);
	}
	else
	{
		S += TEXT("交換比：A 沒有損失");
	}
	return S;
}
