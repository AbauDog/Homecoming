// 模擬核心自動化測試。執行方式（不需要顯示卡）：
//   UnrealEditor-Cmd.exe Homecoming.uproject -ExecCmds="Automation RunTests Homecoming.Sim;Quit" -nullrhi -unattended
#include "Misc/AutomationTest.h"
#include "SimAngle.h"
#include "SimWorld.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SimTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	/** 測試場景用的規格表（模擬模組不讀 JSON，直接在程式裡建立）：能量雷射＋實體軌炮。 */
	FSimSpecTable MakeScenarioTable()
	{
		FSimSpecTable T;
		FSimWeaponSpec Laser;
		Laser.Id = TEXT("Laser");
		Laser.AmmoType = ESimAmmoType::Energy;
		Laser.Damage = FFix::FromInt(2);
		Laser.Range = FFix::FromInt(600);
		Laser.CooldownTicks = 10;
		Laser.ShieldMultiplier = FFix::FromRatio(1, 2);
		Laser.LargeShipMultiplier = FFix::FromRatio(1, 2);
		T.Weapons.Add(Laser);
		FSimWeaponSpec Rail;
		Rail.Id = TEXT("Rail");
		Rail.AmmoType = ESimAmmoType::Kinetic;
		Rail.Damage = FFix::FromInt(30);
		Rail.Range = FFix::FromInt(900);
		Rail.CooldownTicks = 40;
		Rail.LargeShipMultiplier = FFix::FromRatio(3, 2);
		T.Weapons.Add(Rail);
		// 魚雷（類別欄位出現前以「半徑 ≥ 50」判定為魚雷；改讀類別後維持相同行為，GoldenChecksum 才能驗證沒有改變結果）
		FSimWeaponSpec Missile;
		Missile.Id = TEXT("Torpedo");
		Missile.Category = ESimWeaponCategory::Torpedo;
		Missile.HitPoints = FFix::FromInt(6);
		Missile.AmmoType = ESimAmmoType::Kinetic;
		Missile.Damage = FFix::FromInt(12);
		Missile.DamageRadius = FFix::FromInt(60); // 大於方陣間距 50：範圍傷害的距離衰減與誤傷友軍也納入跨電腦驗證
		Missile.Range = FFix::FromInt(1500);
		Missile.ProjectileSpeed = FFix::FromInt(120);
		Missile.CooldownTicks = 80;
		Missile.bInterceptable = true;
		T.Weapons.Add(Missile);
		FSimWeaponSpec PD;
		PD.Id = TEXT("PD");
		PD.Category = ESimWeaponCategory::PointDefense; // 半球射角（2026-12-02）
		PD.AmmoType = ESimAmmoType::Kinetic;
		PD.Damage = FFix::FromInt(3);
		PD.Range = FFix::FromInt(200); // 只保護附近的船：有攔截也有漏網的導彈，引爆與範圍傷害才會被驗證到
		PD.CooldownTicks = 4;
		PD.PDHitChanceVsMissile = FFix::FromRatio(6, 10);
		PD.PDHitChanceVsTorpedo = FFix::FromRatio(9, 10);
		T.Weapons.Add(PD);
		FSimWeaponSpec Emp;
		Emp.Id = TEXT("EMP");
		Emp.AmmoType = ESimAmmoType::Energy;
		Emp.DamageRadius = FFix::FromInt(120);
		Emp.Range = FFix::FromInt(800);
		Emp.CooldownTicks = 200;
		Emp.Effect = ESimWeaponEffect::Disable;
		Emp.EffectDurationTicks = 100;
		Emp.LargeShipDurationMultiplier = FFix::FromRatio(1, 2);
		Emp.ImmunityAfterTicks = 100;
		T.Weapons.Add(Emp);
		FSimWeaponSpec Homing; // 追蹤導彈：受干擾器影響、誘餌全效
		Homing.Id = TEXT("Homing");
		Homing.Category = ESimWeaponCategory::HomingMissile;
		Homing.HitPoints = FFix::One();
		Homing.AmmoType = ESimAmmoType::Kinetic;
		Homing.Damage = FFix::FromInt(8);
		Homing.DamageRadius = FFix::FromInt(10);
		Homing.Range = FFix::FromInt(1800);
		Homing.ProjectileSpeed = FFix::FromInt(150);
		Homing.CooldownTicks = 60;
		Homing.bInterceptable = true;
		T.Weapons.Add(Homing);

		// 裝備：誘餌（0.25、持續 200、冷卻 400 tick）、牽引光束（射程 400、可拖體積 40、充能 200）、干擾器（半徑 300、0.3）
		FSimEquipmentSpec Decoy;
		Decoy.Id = TEXT("Decoy");
		Decoy.Effect = ESimEquipmentEffect::Decoy;
		Decoy.EffectValue = FFix::FromRatio(1, 4);
		Decoy.EffectDurationTicks = 200;
		Decoy.CooldownTicks = 400;
		T.Equipment.Add(Decoy);
		FSimEquipmentSpec Tractor;
		Tractor.Id = TEXT("Tractor");
		Tractor.Effect = ESimEquipmentEffect::Tractor;
		Tractor.EffectRange = FFix::FromInt(400);
		Tractor.EffectValue = FFix::FromInt(40);
		Tractor.CooldownTicks = 200;
		T.Equipment.Add(Tractor);
		FSimEquipmentSpec Jammer;
		Jammer.Id = TEXT("Jammer");
		Jammer.Effect = ESimEquipmentEffect::Jammer;
		Jammer.EffectRange = FFix::FromInt(300);
		Jammer.EffectValue = FFix::FromRatio(3, 10);
		T.Equipment.Add(Jammer);
		T.TractorTowSpeedMultiplier = FFix::FromRatio(1, 2);
		T.TractorOverweightSpeedMultiplier = FFix::FromRatio(1, 2);
		return T;
	}

	/**
	 * 建立固定的測試場景：兩隊各 25 艘，排成方陣；轉向率 20～140 度/秒，兩隊船頭方向不同；
	 * 每艘有雷射（部分有軌炮、部分是大型艦），兩隊會在中途相遇交戰，讓跨電腦驗證也涵蓋戰鬥。
	 */
	void BuildScenario(FSimWorld& World)
	{
		World.SetSpecTable(MakeScenarioTable());
		for (int32 Team = 0; Team < 2; ++Team)
		{
			for (int32 i = 0; i < 25; ++i)
			{
				FSimShipSpec S;
				S.MaxSpeed = FFix::FromInt(30 + i);
				S.MaxAccel = FFix::FromRatio(15 + i, 2);
				S.TurnRateDegPerSec = FFix::FromInt(20 + i * 5);
				S.Armor = FFix::FromInt(300 + i * 10);
				S.ShieldMax = FFix::FromInt(60);
				S.ShieldRegenPerSec = FFix::FromInt(2);
				S.ShieldRegenDelayTicks = 40;
				S.bLargeShip = i % 5 == 0;
				S.Weapons.Add({ 0, 2, SimUnlimitedAmmo });
				if (i % 3 == 0) { S.Weapons.Add({ 1, 1, 20 }); }
				if (i % 4 == 1) { S.Weapons.Add({ 2, 2, 12 }); }                 // 導彈（會被點防攔截，用到種子亂數）
				if (i % 6 == 2) { S.Weapons.Add({ 3, 1, SimUnlimitedAmmo }); }   // 點防
				if (i == 12) { S.Weapons.Add({ 4, 1, SimUnlimitedAmmo }); }      // 電磁脈衝炮（癱瘓，敵我不分）
				if (i % 7 == 3) { S.Weapons.Add({ 5, 2, 16 }); }                 // 追蹤導彈（干擾器、誘餌）
				S.HullVolume = FFix::FromInt(20 + i * 5);                         // i ≤ 4 的船可被拖行（≤ 40）
				if (i % 4 == 3) { S.Equipment.Add({ 0, 1, false }); }            // 誘餌投放器
				if (i == 7 || i == 20) { S.Equipment.Add({ 1, 1, false }); }     // 牽引光束（腳本中自動鎖定最近的敵艦）
				if (i % 5 == 2) { S.Equipment.Add({ 2, 1, false }); }            // 干擾器
				const FFixVec3 Pos = FFixVec3::FromInt((i % 5) * 50, (i / 5) * 50, Team * 3000);
				const FFixVec3 Facing = Team == 0 ? FFixVec3::UnitZ() : FFixVec3::FromInt(-1, 1, -1);
				World.AddShip(Team, Pos, S, Facing);
			}
		}
	}

	/** 兩個單位向量的夾角正弦 |A × B|。 */
	FFix SinBetween(const FFixVec3& A, const FFixVec3& B) { return A.Cross(B).Length(); }

	/** 固定的指令腳本：第 t tick 要送出的指令（模擬兩位玩家的操作）。 */
	TArray<FSimCommand> ScriptedCommands(int64 Tick, int32 TargetNudgeRaw)
	{
		TArray<FSimCommand> Out;
		if (Tick == 0)
		{
			for (int32 Id = 1; Id <= 25; ++Id)
			{
				FFixVec3 T = FFixVec3::FromInt(1000 + Id * 10, -500, 1500);
				T.X.Raw += TargetNudgeRaw; // 敏感度測試用：只改 1 個 raw 單位
				Out.Add(FSimCommand::MoveTo(0, Id, T));
			}
		}
		if (Tick == 40)
		{
			for (int32 Id = 26; Id <= 50; ++Id)
			{
				Out.Add(FSimCommand::MoveTo(1, Id, FFixVec3::FromInt(1200, -400, 1600 + Id)));
			}
		}
		if (Tick == 100)
		{
			Out.Add(FSimCommand::Attack(0, 1, 26)); // 指定攻擊目標
			Out.Add(FSimCommand::Attack(1, 27, 2));
		}
		if (Tick == 300)
		{
			Out.Add(FSimCommand::Stop(0, 3));
			Out.Add(FSimCommand::MoveTo(1, 30, FFixVec3::FromInt(-800, 200, 0)));
		}
		return Out;
	}

	/** 跑完整腳本，回傳每個 tick 結束時的校驗碼。 */
	TArray<uint64> RunScript(int32 Ticks, int32 TargetNudgeRaw = 0, int32* OutSurvivors = nullptr, FSimCombatStats* OutStats = nullptr)
	{
		FSimWorld World;
		World.SetMatchSeed(0x484F4D45ull); // 固定的比賽種子，讓跨電腦驗證也涵蓋亂數狀態
		BuildScenario(World);
		TArray<uint64> Sums;
		Sums.Reserve(Ticks);
		for (int32 t = 0; t < Ticks; ++t)
		{
			TArray<FSimCommand> Cmds = ScriptedCommands(World.GetTick(), TargetNudgeRaw);
			if (t % 20 == 0) // 有牽引光束的船：可用時鎖定射程內最近的敵艦（依目前世界狀態決定，各端相同）
			{
				for (const FSimShip& S : World.GetShips())
				{
					if (S.TractorRange.Raw <= 0 || S.TractorTargetId != 0 || S.TractorCooldown > 0)
					{
						continue;
					}
					const FSimShip* Nearest = nullptr;
					FFix NearestDist;
					for (const FSimShip& O : World.GetShips())
					{
						const FFix D = (O.Position - S.Position).Length();
						if (O.Team != S.Team && D <= S.TractorRange && (!Nearest || D < NearestDist)) { Nearest = &O; NearestDist = D; }
					}
					if (Nearest) { Cmds.Add(FSimCommand::Tractor(S.Team, S.Id, Nearest->Id)); }
				}
			}
			World.Step(Cmds, SimRandom::Mix64(static_cast<uint64>(t) * 7919)); // 模擬主機每 tick 附帶的種子
			Sums.Add(World.Checksum());
		}
		if (OutSurvivors) { *OutSurvivors = World.GetShips().Num(); }
		if (OutStats) { *OutStats = World.GetCombatStats(); }
		return Sums;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFixedArithmeticTest, "Homecoming.Sim.Fixed.Arithmetic", SimTestFlags)
bool FSimFixedArithmeticTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("3 × 4"), (FFix::FromInt(3) * FFix::FromInt(4)).Raw, FFix::FromInt(12).Raw);
	TestEqual(TEXT("-1.5 × 2"), (FFix::FromRatio(-3, 2) * FFix::FromInt(2)).Raw, FFix::FromInt(-3).Raw);
	TestEqual(TEXT("7 ÷ 2"), (FFix::FromInt(7) / FFix::FromInt(2)).Raw, FFix::FromRatio(7, 2).Raw);
	TestEqual(TEXT("1/20 秒（向零取整）"), FFix::FromRatio(1, 20).Raw, int64(3276));
	TestEqual(TEXT("-7 ÷ 2 向零取整"), FFix::FromRatio(-7, 2).Raw, int64(-229376));
	TestEqual(TEXT("√16"), FFix::FromInt(16).Sqrt().Raw, FFix::FromInt(4).Raw);
	TestEqual(TEXT("√2（floor）"), FFix::FromInt(2).Sqrt().Raw, int64(92681));
	TestEqual(TEXT("√負數 = 0"), FFix::FromInt(-4).Sqrt().Raw, int64(0));
	TestEqual(TEXT("|(3,4,0)| = 5"), FFixVec3::FromInt(3, 4, 0).Length().Raw, FFix::FromInt(5).Raw);
	TestEqual(TEXT("|(-3,0,-4)| = 5"), FFixVec3::FromInt(-3, 0, -4).Length().Raw, FFix::FromInt(5).Raw);
	// 大座標不溢位：|(1e6, 1e6, 1e6)| = 1,732,050.807...
	TestEqual(TEXT("大座標長度"), FFixVec3::FromInt(1000000, 1000000, 1000000).Length().Raw / FFix::OneRaw, int64(1732050));
	TestEqual(TEXT("大數乘法 100000 × 50000"), (FFix::FromInt(100000) * FFix::FromInt(50000)).Raw, FFix::FromInt(5000000000).Raw);
	TestEqual(TEXT("載入轉換 0.7"), FFix::FromDoubleAtLoad(0.7).Raw, int64(45875));
	TestEqual(TEXT("ClampLength"), FFixVec3::FromInt(30, 40, 0).ClampLength(FFix::FromInt(5)).Length().Raw, FFix::FromInt(5).Raw);
	TestEqual(TEXT("內積 (1,2,3)·(4,-5,6) = 12"), FFixVec3::FromInt(1, 2, 3).Dot(FFixVec3::FromInt(4, -5, 6)).Raw, FFix::FromInt(12).Raw);
	TestTrue(TEXT("外積 X × Y = Z"), FFixVec3::UnitX().Cross(FFixVec3::UnitY()) == FFixVec3::UnitZ());
	TestEqual(TEXT("正規化長度 = 1（容許 2 raw）"), FMath::Abs(FFixVec3::FromInt(3, -7, 11).Normalized().Length().Raw - FFix::OneRaw) <= 2, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFixedAngleTest, "Homecoming.Sim.Fixed.SinCos", SimTestFlags)
bool FSimFixedAngleTest::RunTest(const FString& Parameters)
{
	// 定點數 sin／cos（泰勒級數）對照已知值；容許 4 raw（約 6e-5）
	auto Near = [this](const TCHAR* What, FFix Actual, int64 ExpectedRaw)
	{
		const bool bOk = FMath::Abs(Actual.Raw - ExpectedRaw) <= 4;
		if (!bOk) { AddError(FString::Printf(TEXT("%s：%lld，預期 %lld"), What, Actual.Raw, ExpectedRaw)); }
	};
	FFix S, C;
	SimAngle::SinCosSmall(FFix::Zero(), S, C);
	TestEqual(TEXT("sin 0 = 0"), S.Raw, int64(0));
	TestEqual(TEXT("cos 0 = 1"), C.Raw, FFix::OneRaw);
	SimAngle::SinCosSmall(SimAngle::Pi() / FFix::FromInt(6), S, C);
	Near(TEXT("sin 30°"), S, 32768);   // 0.5
	Near(TEXT("cos 30°"), C, 56756);   // 0.8660254
	SimAngle::SinCosSmall(SimAngle::QuarterPi(), S, C);
	Near(TEXT("sin 45°"), S, 46341);   // 0.7071068
	Near(TEXT("cos 45°"), C, 46341);
	SimAngle::SinCosSmall(SimAngle::DegToRad(FFix::FromRatio(3, 20)), S, C); // 母艦每 tick 0.15°
	Near(TEXT("sin 0.15°"), S, 172);   // 0.002618
	Near(TEXT("DegToRad(180) = π"), SimAngle::DegToRad(FFix::FromInt(180)), SimAngle::Pi().Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeterminismSameInputTest, "Homecoming.Sim.Determinism.SameInputSameChecksum", SimTestFlags)
bool FSimDeterminismSameInputTest::RunTest(const FString& Parameters)
{
	int32 Survivors = 0;
	FSimCombatStats Stats;
	const TArray<uint64> A = RunScript(1200, 0, &Survivors, &Stats); // 60 秒
	AddInfo(FString::Printf(TEXT("場景戰鬥統計：導彈發射 %lld、攔截 %lld、干擾 %lld、重新鎖定 %lld、改追誘餌 %lld、引爆 %lld、消失 %lld；點防射擊 %lld；誘餌釋放 %lld；牽引鎖定 %lld"),
		Stats.ProjectilesLaunched, Stats.ProjectilesIntercepted, Stats.ProjectilesJammed, Stats.ProjectilesRelocked, Stats.ProjectilesDecoyed, Stats.ProjectilesDetonated,
		Stats.ProjectilesExpired, Stats.PointDefenseShots, Stats.DecoysDeployed, Stats.TractorLocks));
	TestTrue(TEXT("場景同時涵蓋攔截與引爆（跨電腦驗證才會檢查到這兩部分）"), Stats.ProjectilesIntercepted > 0 && Stats.ProjectilesDetonated > 0);
	TestTrue(TEXT("場景涵蓋干擾、重新鎖定、誘餌、牽引"), Stats.ProjectilesJammed > 0 && Stats.ProjectilesRelocked > 0 && Stats.ProjectilesDecoyed > 0 && Stats.TractorLocks > 0);
	const TArray<uint64> B = RunScript(1200);
	TestTrue(FString::Printf(TEXT("場景中有交戰：50 艘剩 %d 艘"), Survivors), Survivors < 50);
	for (int32 t = 0; t < A.Num(); ++t)
	{
		if (A[t] != B[t])
		{
			AddError(FString::Printf(TEXT("第 %d tick 校驗碼不同：%016llx vs %016llx"), t, A[t], B[t]));
			return false;
		}
	}
	AddInfo(FString::Printf(TEXT("1200 tick 全部一致；最終校驗碼 %016llx；50 艘剩 %d 艘"), A.Last(), Survivors));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeterminismGoldenTest, "Homecoming.Sim.Determinism.GoldenChecksum", SimTestFlags)
bool FSimDeterminismGoldenTest::RunTest(const FString& Parameters)
{
	// 跨電腦／跨編譯器的確定性驗證：任何機器跑同一腳本 1200 tick，都必須得到這個值。
	// 值不同 = 這台機器的模擬結果和第一台不一致（連線會 desync）。
	// 只有「刻意修改模擬規則或測試腳本」時才能更新此值，並在提交說明中註明原因。
	// 2026-11-27 第一台（i5-8500、MSVC 14.50.35740）產生 0xcebd0cfcecbb4e37。
	// 2026-11-29 第二台（i5-7400、MSVC 14.50.35740）因加入轉向率限制、種子亂數、戰鬥（直射、導彈、點防）
	//            （移動模型、亂數與戰鬥狀態納入校驗碼、測試場景加入交戰）而更新為 0xe60b046f91479b42（提交 154ab6d）；
	//            同日再因加入電磁脈衝炮癱瘓（狀態納入校驗碼、場景加入電磁脈衝炮）更新為 0xa28204f16bed1699（提交 3db9d4e）；
	//            同日再因加入干擾器、誘餌、牽引光束（裝備狀態與導彈失去鎖定納入校驗碼、場景加入追蹤導彈與三種裝備）更新為 0x39fd666f5990c34a。
	// 2026-12-02 第二台因雷射、點防改為半球射角（船身四面各自選目標；場景的點防設為點防類別）、導彈被干擾 10 秒後重新鎖定最近的敵艦
	//            （LockLostTicks、LockCount 納入校驗碼）而更新為 0x60966a3c3b33888e（提交 7408006）；
	//            同日再因「漂飛不消耗飛行時間、最多重新鎖定 10 次」更新為 0x0d288adfcd5f141c；
	//            同日再因「發射器一次齊射改為每 0.4 秒射出一枚」（SalvoLeft／SalvoTimer／SalvoTargetId 納入校驗碼）更新。
	//            第一台 pull 後必須跑出相同的值，才算完成跨電腦驗證。
	constexpr uint64 Golden = 0x637d537f0a313b4full;
	const uint64 Actual = RunScript(1200).Last();
	if (Actual != Golden)
	{
		AddError(FString::Printf(TEXT("校驗碼 %016llx ≠ 標準答案 %016llx：本機模擬結果與基準機器不一致"), Actual, Golden));
		return false;
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeterminismSensitivityTest, "Homecoming.Sim.Determinism.ChecksumDetectsChange", SimTestFlags)
bool FSimDeterminismSensitivityTest::RunTest(const FString& Parameters)
{
	// 只把一個目標座標改 1 個 raw 單位（約 0.000015 公尺），校驗碼必須不同：
	// 證明校驗碼真的會抓到 desync，而不是永遠相同。
	const TArray<uint64> A = RunScript(200);
	const TArray<uint64> B = RunScript(200, 1);
	TestNotEqual(TEXT("第 1 tick 起校驗碼不同"), A[0], B[0]);
	TestNotEqual(TEXT("最終校驗碼不同"), A.Last(), B.Last());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementArriveTest, "Homecoming.Sim.Movement.ArrivesAndStops", SimTestFlags)
bool FSimMovementArriveTest::RunTest(const FString& Parameters)
{
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(30), FFix::FromInt(15), FFix::FromInt(90));
	const FFixVec3 Target = FFixVec3::FromInt(1000, 200, -300);
	World.Step({ FSimCommand::MoveTo(0, Id, Target) });

	FFix MaxSeenSpeed;
	for (int32 t = 0; t < 20 * 120 && World.FindShip(Id)->bHasMoveTarget; ++t)
	{
		World.Step({});
		MaxSeenSpeed = FFix::Max(MaxSeenSpeed, World.FindShip(Id)->Velocity.Length());
	}
	const FSimShip* Ship = World.FindShip(Id);
	TestFalse(TEXT("120 秒內到達"), Ship->bHasMoveTarget);
	TestTrue(TEXT("精確停在目標點"), Ship->Position == Target);
	TestTrue(TEXT("停止後速度為 0"), Ship->Velocity.IsZero());
	TestTrue(TEXT("速度不超過上限（容許 1/1000）"), MaxSeenSpeed <= FFix::FromInt(30) + FFix::FromRatio(1, 1000));
	AddInfo(FString::Printf(TEXT("到達 tick=%lld（%.2f 秒），最高速度 %.3f"), World.GetTick(), World.GetTick() / 20.0, MaxSeenSpeed.ToDoubleForDisplay()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementStopTest, "Homecoming.Sim.Movement.StopCommandDecelerates", SimTestFlags)
bool FSimMovementStopTest::RunTest(const FString& Parameters)
{
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(30), FFix::FromInt(15), FFix::FromInt(90));
	World.Step({ FSimCommand::MoveTo(0, Id, FFixVec3::FromInt(100000, 0, 0)) });
	for (int32 t = 0; t < 60; ++t) { World.Step({}); }
	World.Step({ FSimCommand::Stop(0, Id) });
	for (int32 t = 0; t < 60; ++t) { World.Step({}); } // 30÷15 = 2 秒可停下，給 3 秒
	TestTrue(TEXT("Stop 後 3 秒內停下"), World.FindShip(Id)->Velocity.IsZero());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementImmobileTest, "Homecoming.Sim.Movement.ImmobileIgnoresMoveTo", SimTestFlags)
bool FSimMovementImmobileTest::RunTest(const FString& Parameters)
{
	// 加速度 0 的船（防禦衛星、貨櫃）無法自行移動：MoveTo 必須被忽略，不能永遠停在「有目標」狀態
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::FromInt(10, 20, 30), FFix::FromInt(1), FFix::Zero(), FFix::FromInt(60));
	World.Step({ FSimCommand::MoveTo(0, Id, FFixVec3::FromInt(500, 0, 0)) });
	for (int32 t = 0; t < 40; ++t) { World.Step({}); }
	const FSimShip* Ship = World.FindShip(Id);
	TestFalse(TEXT("沒有移動目標"), Ship->bHasMoveTarget);
	TestTrue(TEXT("留在原地"), Ship->Position == FFixVec3::FromInt(10, 20, 30));
	TestTrue(TEXT("速度為 0"), Ship->Velocity.IsZero());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementTurnRateTest, "Homecoming.Sim.Movement.TurnRateLimited", SimTestFlags)
bool FSimMovementTurnRateTest::RunTest(const FString& Parameters)
{
	// 轉向率 30 度/秒 = 每 tick 1.5°。船頭朝 +X，目標在正左方（+Y，偏差 90°）。
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(10), FFix::FromInt(5), FFix::FromInt(30));
	World.Step({ FSimCommand::MoveTo(0, Id, FFixVec3::FromInt(0, 1000, 0)) });

	const FFix MaxStepSin = FFix::FromRaw(1716 + 8); // sin 1.5° = 0.026177 → 1716 raw，容許 8 raw
	FFixVec3 Prev = World.FindShip(Id)->Forward;
	bool bStepWithinLimit = SinBetween(FFixVec3::UnitX(), Prev) <= MaxStepSin;
	bool bNoThrustWhileMisaligned = true;
	for (int32 t = 0; t < 19; ++t) // 加上第一個 tick 共 20 tick = 1 秒
	{
		World.Step({});
		const FSimShip* Ship = World.FindShip(Id);
		bStepWithinLimit &= SinBetween(Prev, Ship->Forward) <= MaxStepSin;
		if (t < 17 && Ship->Speed.Raw != 0) { bNoThrustWhileMisaligned = false; } // 偏差仍大於 60°
		Prev = Ship->Forward;
	}
	TestTrue(TEXT("每 tick 轉動不超過 1.5°"), bStepWithinLimit);
	TestTrue(TEXT("偏差超過 60° 時不推進（先轉向）"), bNoThrustWhileMisaligned);
	const FFix CosTurned = World.FindShip(Id)->Forward.Dot(FFixVec3::UnitX());
	TestTrue(FString::Printf(TEXT("1 秒後轉了約 30°（cos = %.4f，預期 0.8660）"), CosTurned.ToDoubleForDisplay()),
		(CosTurned - FFix::FromRaw(56756)).Abs() <= FFix::FromRatio(1, 200));

	for (int32 t = 0; t < 20 * 300 && World.FindShip(Id)->bHasMoveTarget; ++t) { World.Step({}); }
	const FSimShip* Ship = World.FindShip(Id);
	TestFalse(TEXT("最後到達"), Ship->bHasMoveTarget);
	TestTrue(TEXT("精確停在目標點"), Ship->Position == FFixVec3::FromInt(0, 1000, 0));
	AddInfo(FString::Printf(TEXT("轉 90° 後到達 1000 公尺外：tick=%lld（%.2f 秒）"), World.GetTick(), World.GetTick() / 20.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementTurnAroundTest, "Homecoming.Sim.Movement.TurnAround", SimTestFlags)
bool FSimMovementTurnAroundTest::RunTest(const FString& Parameters)
{
	// 目標在正後方（偏差 180°）：轉向計算會退化，必須用決定性的垂直方向開始轉，不能卡住
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(10), FFix::FromInt(5), FFix::FromInt(45));
	const FFixVec3 Target = FFixVec3::FromInt(-500, 0, 0);
	World.Step({ FSimCommand::MoveTo(0, Id, Target) });
	TestTrue(TEXT("第一個 tick 就開始轉向"), World.FindShip(Id)->Forward != FFixVec3::UnitX());

	for (int32 t = 0; t < 20 * 300 && World.FindShip(Id)->bHasMoveTarget; ++t) { World.Step({}); }
	const FSimShip* Ship = World.FindShip(Id);
	TestFalse(TEXT("掉頭後到達"), Ship->bHasMoveTarget);
	TestTrue(TEXT("精確停在目標點"), Ship->Position == Target);
	TestTrue(TEXT("船頭朝 -X（容許 0.01）"), (Ship->Forward.Dot(FFixVec3::UnitX()) + FFix::One()).Abs() <= FFix::FromRatio(1, 100));
	AddInfo(FString::Printf(TEXT("掉頭（180°）後到達 500 公尺外：tick=%lld（%.2f 秒），船頭 (%.5f, %.5f, %.5f)"), World.GetTick(), World.GetTick() / 20.0,
		Ship->Forward.X.ToDoubleForDisplay(), Ship->Forward.Y.ToDoubleForDisplay(), Ship->Forward.Z.ToDoubleForDisplay()));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
