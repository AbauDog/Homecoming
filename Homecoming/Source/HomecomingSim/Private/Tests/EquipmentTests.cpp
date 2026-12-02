// 裝備測試（第 3 步 3.4）：干擾器、誘餌投放器、牽引光束。規則見 SimCombat.h。
#include "Misc/AutomationTest.h"
#include "SimCombat.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags EquipTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	enum EWeapon : int32 { HomingMissile = 0, AntiShipMissile = 1, Torpedo = 2 };
	enum EEquip : int32 { Decoy = 0, Tractor = 1, Jammer = 2 };

	struct FEquipParams
	{
		FFix DecoyChance = FFix::One();
		int32 DecoyDuration = 200;
		int32 DecoyCooldown = 400;
		FFix JammerChance = FFix::One();
	};

	/** 測試用規格表：三種可攔截武器（彈速 120、射程 3000）＋誘餌、牽引光束（射程 400、可拖體積 40、充能 200 tick）、干擾器（半徑 1000）。 */
	FSimSpecTable MakeTable(const FEquipParams& P = FEquipParams())
	{
		FSimSpecTable T;
		auto AddWeapon = [&T](const TCHAR* Id, ESimWeaponCategory Category, int32 HitPoints)
		{
			FSimWeaponSpec W;
			W.Id = Id;
			W.Category = Category;
			W.HitPoints = FFix::FromInt(HitPoints);
			W.AmmoType = ESimAmmoType::Kinetic;
			W.Damage = FFix::FromInt(5);
			W.DamageRadius = FFix::FromInt(4);
			W.Range = FFix::FromInt(3000);
			W.ProjectileSpeed = FFix::FromInt(120);
			W.CooldownTicks = 20;
			W.bInterceptable = true;
			T.Weapons.Add(W);
		};
		AddWeapon(TEXT("LM"), ESimWeaponCategory::HomingMissile, 1);
		AddWeapon(TEXT("RF"), ESimWeaponCategory::AntiShipMissile, 1);
		AddWeapon(TEXT("HT"), ESimWeaponCategory::Torpedo, 6);

		FSimEquipmentSpec D;
		D.Id = TEXT("Decoy");
		D.Effect = ESimEquipmentEffect::Decoy;
		D.EffectValue = P.DecoyChance;
		D.EffectDurationTicks = P.DecoyDuration;
		D.CooldownTicks = P.DecoyCooldown;
		T.Equipment.Add(D);
		FSimEquipmentSpec Tr;
		Tr.Id = TEXT("Tractor");
		Tr.Effect = ESimEquipmentEffect::Tractor;
		Tr.EffectRange = FFix::FromInt(400);
		Tr.EffectValue = FFix::FromInt(40);
		Tr.CooldownTicks = 200;
		T.Equipment.Add(Tr);
		FSimEquipmentSpec J;
		J.Id = TEXT("Jammer");
		J.Effect = ESimEquipmentEffect::Jammer;
		J.EffectRange = FFix::FromInt(1000);
		J.EffectValue = P.JammerChance;
		T.Equipment.Add(J);

		T.TractorTowSpeedMultiplier = FFix::FromRatio(1, 2);
		T.TractorOverweightSpeedMultiplier = FFix::FromRatio(1, 2);
		return T;
	}

	FSimShipSpec MakeShip(int32 Armor, TArray<FSimWeaponMount> Weapons = {}, TArray<int32> Equipment = {}, int32 HullVolume = 100, int32 Speed = 10)
	{
		FSimShipSpec S;
		S.MaxSpeed = FFix::FromInt(Speed);
		S.MaxAccel = FFix::FromInt(5);
		S.TurnRateDegPerSec = FFix::FromInt(90);
		S.Armor = FFix::FromInt(Armor);
		S.HullVolume = FFix::FromInt(HullVolume);
		S.Weapons = MoveTemp(Weapons);
		for (const int32 E : Equipment)
		{
			S.Equipment.Add({ E, 1, false });
		}
		return S;
	}

	/** 失去鎖定／改追誘餌的比例 =（受影響）÷（受影響 + 引爆）。 */
	double Ratio(int64 Affected, int64 Detonated)
	{
		return Affected + Detonated > 0 ? double(Affected) / double(Affected + Detonated) : 0.0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEquipJammerTest, "Homecoming.Sim.Equipment.Jammer", EquipTestFlags)
bool FEquipJammerTest::RunTest(const FString& Parameters)
{
	// B 的友艦 J 帶干擾器（半徑 1000），B 在半徑內 → 射向 B 的導彈在飛行中擲失去鎖定
	auto Run = [](int32 Weapon, FFix Chance, bool bJammerDisabled, int32 Ammo, int32 Ticks, FFix* OutArmor = nullptr)
	{
		FEquipParams P;
		P.JammerChance = Chance;
		FSimWorld World;
		World.SetSpecTable(MakeTable(P));
		World.SetMatchSeed(17);
		World.AddShip(0, FFixVec3::Zero(), MakeShip(100, { { Weapon, Ammo > 0 ? 1 : 4, Ammo > 0 ? Ammo : SimUnlimitedAmmo } }));
		const int32 B = World.AddShip(1, FFixVec3::FromInt(2000, 0, 0), MakeShip(1000000));
		const int32 J = World.AddShip(1, FFixVec3::FromInt(2000, 500, 0), MakeShip(1000000, {}, { Jammer }));
		if (bJammerDisabled)
		{
			const_cast<FSimShip*>(World.FindShip(J))->DisabledTicks = 100000; // 模擬被電磁脈衝癱瘓（能量設備失效）
		}
		for (int32 t = 0; t < Ticks; ++t) { World.Step({}, static_cast<uint64>(t)); }
		if (OutArmor) { *OutArmor = World.FindShip(B)->Armor; }
		return World.GetCombatStats();
	};

	// 必定干擾：每次鎖定（發射時、每 10 秒重新鎖定時）都失去鎖定；漂飛不耗飛行時間，
	// 重新鎖定滿 MaxJammedRelocks 次後再被干擾就自毀 → 每枚干擾 11 次、重新鎖定 10 次
	const int64 Locks = SimCombat::MaxJammedRelocks + 1;
	FFix Armor;
	FSimCombatStats S = Run(HomingMissile, FFix::One(), false, 10, 2600, &Armor);
	TestTrue(FString::Printf(TEXT("必定干擾：10 枚追蹤導彈每次鎖定都失去鎖定，最後自毀（干擾 %lld、重新鎖定 %lld、引爆 %lld、消失 %lld）"),
		S.ProjectilesJammed, S.ProjectilesRelocked, S.ProjectilesDetonated, S.ProjectilesExpired),
		S.ProjectilesLaunched == 10 && S.ProjectilesJammed == 10 * Locks && S.ProjectilesRelocked == 10 * (Locks - 1)
		&& S.ProjectilesDetonated == 0 && S.ProjectilesExpired == 10);
	TestEqual(TEXT("失去鎖定的導彈不引爆：B 毫髮無傷"), Armor.Raw, FFix::FromInt(1000000).Raw);

	S = Run(AntiShipMissile, FFix::One(), false, 10, 2600);
	TestTrue(TEXT("反艦導彈也受干擾"), S.ProjectilesLaunched == 10 && S.ProjectilesJammed == 10 * Locks && S.ProjectilesExpired == 10);

	S = Run(Torpedo, FFix::One(), false, 5, 1500);
	TestTrue(TEXT("魚雷不受干擾器影響"), S.ProjectilesJammed == 0 && S.ProjectilesDetonated == 5);

	S = Run(HomingMissile, FFix::One(), true, 10, 1200);
	TestTrue(TEXT("干擾器被癱瘓時無效"), S.ProjectilesJammed == 0 && S.ProjectilesDetonated == 10);

	// 機率 0.3：每次鎖定擲一次，失去鎖定比例 ≈ 0.3；重新鎖定後多數還是會命中
	S = Run(HomingMissile, FFix::FromRatio(3, 10), false, 0, 4000);
	const double Rate = Ratio(S.ProjectilesJammed, S.ProjectilesDetonated);
	TestTrue(FString::Printf(TEXT("機率 0.3：干擾 %lld、重新鎖定 %lld、引爆 %lld，比例 %.3f ≈ 0.3"), S.ProjectilesJammed, S.ProjectilesRelocked, S.ProjectilesDetonated, Rate),
		S.ProjectilesJammed + S.ProjectilesDetonated >= 500 && FMath::Abs(Rate - 0.3) < 0.06 && S.ProjectilesRelocked > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEquipJammedRelockTest, "Homecoming.Sim.Equipment.JammedMissileRelocks", EquipTestFlags)
bool FEquipJammedRelockTest::RunTest(const FString& Parameters)
{
	// A 指定攻擊 B；B 在 J 的干擾半徑內（必定干擾）→ 導彈失去鎖定，朝 B 的方向（+X）漂飛。
	// 干擾後把 J 癱瘓（干擾失效），10 秒後導彈在約 (1200, 0, 0) 重新鎖定：最近的敵艦是 C（約 316 公尺），不是原目標 B（約 800 公尺）
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, { { HomingMissile, 1, 1 } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(2000, 0, 0), MakeShip(100));
	const int32 J = World.AddShip(1, FFixVec3::FromInt(2000, 500, 0), MakeShip(100, {}, { Jammer }));
	const int32 C = World.AddShip(1, FFixVec3::FromInt(1300, -300, 0), MakeShip(100));
	World.Step({ FSimCommand::Attack(0, A, B) });
	for (int32 t = 0; t < 50 && World.GetCombatStats().ProjectilesJammed == 0; ++t) { World.Step({}); }
	if (!TestEqual(TEXT("導彈失去鎖定"), World.GetCombatStats().ProjectilesJammed, int64(1)) || World.GetProjectiles().Num() != 1)
	{
		return false;
	}
	const FSimProjectile& P0 = World.GetProjectiles()[0];
	TestTrue(TEXT("失去鎖定：漂飛，倒數 10 秒（本 tick 已過 1）"), P0.bLockLost && P0.LockLostTicks == SimCombat::JammedRelockDelayTicks - 1);
	const int32 TicksLeftAtJam = P0.TicksLeft;
	const_cast<FSimShip*>(World.FindShip(J))->DisabledTicks = 100000; // 干擾器被癱瘓：重新鎖定後不會再被干擾

	for (int32 t = 0; t < SimCombat::JammedRelockDelayTicks - 2; ++t) { World.Step({}); }
	TestTrue(TEXT("10 秒內仍失去鎖定"), World.GetProjectiles().Num() == 1 && World.GetProjectiles()[0].bLockLost);
	World.Step({});
	if (!TestEqual(TEXT("導彈還在"), World.GetProjectiles().Num(), 1))
	{
		return false;
	}
	const FSimProjectile& P1 = World.GetProjectiles()[0];
	TestTrue(TEXT("10 秒後重新鎖定"), !P1.bLockLost && P1.LockCount == 1 && World.GetCombatStats().ProjectilesRelocked == 1);
	TestEqual(TEXT("改鎖定離導彈最近的敵艦 C（不是原目標 B）"), P1.TargetShipId, C);
	TestEqual(TEXT("漂飛的 10 秒不消耗飛行時間"), P1.TicksLeft, TicksLeftAtJam);

	for (int32 t = 0; t < 600 && World.GetCombatStats().ProjectilesDetonated == 0; ++t) { World.Step({}); }
	TestEqual(TEXT("重新鎖定後追上並引爆"), World.GetCombatStats().ProjectilesDetonated, int64(1));
	TestTrue(TEXT("C 受到傷害、B 毫髮無傷"), World.FindShip(C)->Armor < FFix::FromInt(100) && World.FindShip(B)->Armor == FFix::FromInt(100));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEquipDecoyTest, "Homecoming.Sim.Equipment.Decoy", EquipTestFlags)
bool FEquipDecoyTest::RunTest(const FString& Parameters)
{
	auto Run = [](int32 Weapon, const FEquipParams& P, int32 Distance, int32 Ammo, int32 Ticks, FFix* OutArmor = nullptr)
	{
		FSimWorld World;
		World.SetSpecTable(MakeTable(P));
		World.SetMatchSeed(23);
		World.AddShip(0, FFixVec3::Zero(), MakeShip(100, { { Weapon, Ammo > 0 ? 1 : 4, Ammo > 0 ? Ammo : SimUnlimitedAmmo } }));
		const int32 B = World.AddShip(1, FFixVec3::FromInt(Distance, 0, 0), MakeShip(1000000, {}, { Decoy }));
		for (int32 t = 0; t < Ticks; ++t) { World.Step({}, static_cast<uint64>(t)); }
		if (OutArmor) { *OutArmor = World.FindShip(B)->Armor; }
		return World.GetCombatStats();
	};

	// 機率 1：第一枚導彈來襲時自動釋放，追蹤導彈全部改追誘餌
	FEquipParams Sure;
	FFix Armor;
	FSimCombatStats S = Run(HomingMissile, Sure, 2000, 1, 600, &Armor);
	TestTrue(FString::Printf(TEXT("來襲時自動釋放 1 次、導彈改追誘餌（釋放 %lld、改追 %lld）"), S.DecoysDeployed, S.ProjectilesDecoyed),
		S.DecoysDeployed == 1 && S.ProjectilesDecoyed == 1 && S.ProjectilesDetonated == 0);
	TestEqual(TEXT("改追誘餌：B 毫髮無傷"), Armor.Raw, FFix::FromInt(1000000).Raw);

	// 反艦導彈、魚雷效果減半：機率 1 → 0.5（持續 = 冷卻，誘餌一直作用中）
	FEquipParams Always;
	Always.DecoyDuration = 400;
	Always.DecoyCooldown = 400;
	for (const int32 Weapon : { AntiShipMissile, Torpedo })
	{
		S = Run(Weapon, Always, 2000, 0, 4000);
		const double Rate = Ratio(S.ProjectilesDecoyed, S.ProjectilesDetonated);
		TestTrue(FString::Printf(TEXT("武器 %d：改追 %lld、引爆 %lld，比例 %.3f ≈ 0.5"), Weapon, S.ProjectilesDecoyed, S.ProjectilesDetonated, Rate),
			S.ProjectilesDecoyed + S.ProjectilesDetonated >= 400 && FMath::Abs(Rate - 0.5) < 0.07);
	}
	TestEqual(TEXT("DecoyChanceAgainst：追蹤導彈全效"), SimCombat::DecoyChanceAgainst(MakeTable().Weapons[HomingMissile], FFix::FromRatio(1, 4)).Raw, FFix::FromRatio(1, 4).Raw);
	TestEqual(TEXT("DecoyChanceAgainst：魚雷減半"), SimCombat::DecoyChanceAgainst(MakeTable().Weapons[Torpedo], FFix::FromRatio(1, 4)).Raw, FFix::FromRatio(1, 8).Raw);

	// 冷卻空窗：持續 100、冷卻 400、飛行約 100 tick → 空窗期間來襲的導彈會命中
	FEquipParams Gap;
	Gap.DecoyDuration = 100;
	Gap.DecoyCooldown = 400;
	S = Run(HomingMissile, Gap, 600, 0, 4000);
	TestTrue(FString::Printf(TEXT("冷卻空窗：改追 %lld、命中 %lld、釋放 %lld 次（每 400 tick 一次）"), S.ProjectilesDecoyed, S.ProjectilesDetonated, S.DecoysDeployed),
		S.ProjectilesDecoyed > 0 && S.ProjectilesDetonated > 0 && S.DecoysDeployed >= 9 && S.DecoysDeployed <= 11);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEquipTractorTowTest, "Homecoming.Sim.Equipment.TractorTow", EquipTestFlags)
bool FEquipTractorTowTest::RunTest(const FString& Parameters)
{
	// 船體體積 10 ≤ 40：拖行。目標不自行移動、跟著拖行者位移；拖行者最高速度 × 0.5
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 T = World.AddShip(0, FFixVec3::Zero(), MakeShip(1000, {}, { Tractor }, 300));
	const int32 E = World.AddShip(1, FFixVec3::FromInt(300, 0, 0), MakeShip(1000, {}, {}, 10, 30));
	auto Ship = [&World](int32 Id) { return World.FindShip(Id); };

	World.Step({ FSimCommand::Tractor(0, T, E) });
	TestEqual(TEXT("鎖定目標"), Ship(T)->TractorTargetId, E);
	TestEqual(TEXT("鎖定次數 1"), World.GetCombatStats().TractorLocks, int64(1));

	World.Step({ FSimCommand::MoveTo(0, T, FFixVec3::FromInt(-2000, 0, 0)), FSimCommand::MoveTo(1, E, FFixVec3::FromInt(3000, 0, 0)) });
	FFix TowerTopSpeed;
	bool bOffsetKept = true;
	for (int32 t = 0; t < 400; ++t)
	{
		World.Step({});
		TowerTopSpeed = FFix::Max(TowerTopSpeed, Ship(T)->Speed);
		bOffsetKept &= Ship(E)->Position - Ship(T)->Position == FFixVec3::FromInt(300, 0, 0);
	}
	TestEqual(TEXT("目標被拖行"), Ship(E)->TowedById, T);
	TestTrue(TEXT("被拖行的目標保持相對位置（自己的移動指令無效）"), bOffsetKept);
	TestTrue(FString::Printf(TEXT("拖行者最高速度 %.3f ≤ 10 × 0.5"), TowerTopSpeed.ToDoubleForDisplay()), TowerTopSpeed <= FFix::FromInt(5) && TowerTopSpeed > FFix::FromInt(4));
	TestTrue(FString::Printf(TEXT("拖行者確實在移動（x = %.1f）"), Ship(T)->Position.X.ToDoubleForDisplay()), Ship(T)->Position.X < FFix::FromInt(-50));

	// 放開：目標恢復自行移動；拖行者進入充能，充能期間的鎖定指令無效
	World.Step({ FSimCommand::Tractor(0, T, 0) });
	TestEqual(TEXT("放開後沒有目標"), Ship(T)->TractorTargetId, 0);
	TestEqual(TEXT("放開後充能 200 tick（本 tick 已過 1）"), Ship(T)->TractorCooldown, 199);
	World.Step({ FSimCommand::Tractor(0, T, E) });
	TestEqual(TEXT("充能中鎖定無效"), Ship(T)->TractorTargetId, 0);
	for (int32 t = 0; t < 40; ++t) { World.Step({}); }
	TestEqual(TEXT("放開後目標不再被拖行"), Ship(E)->TowedById, 0);
	TestTrue(TEXT("放開後目標開始朝自己的目的地移動"), Ship(E)->Speed.Raw > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEquipTractorSlowTest, "Homecoming.Sim.Equipment.TractorOverweightAndBreak", EquipTestFlags)
bool FEquipTractorSlowTest::RunTest(const FString& Parameters)
{
	// 船體體積 100 > 40：拖不動 → 目標速度與轉向 × 0.5；目標離開射程 400 就中斷
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 T = World.AddShip(0, FFixVec3::Zero(), MakeShip(1000, {}, { Tractor }, 300));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(380, 0, 0), MakeShip(1000, {}, {}, 100));
	const int32 Friend = World.AddShip(0, FFixVec3::FromInt(0, 200, 0), MakeShip(1000, {}, {}, 10));
	const int32 Far = World.AddShip(1, FFixVec3::FromInt(0, 0, 900), MakeShip(1000));
	const int32 NoTractor = World.AddShip(0, FFixVec3::FromInt(0, -100, 0), MakeShip(1000));
	auto Ship = [&World](int32 Id) { return World.FindShip(Id); };

	// 指令檢查：射程外、自己、沒有牽引光束 → 忽略
	World.Step({ FSimCommand::Tractor(0, T, Far), FSimCommand::Tractor(0, T, T), FSimCommand::Tractor(0, NoTractor, B) });
	TestTrue(TEXT("射程外、自己、沒有牽引光束的指令都被忽略"), Ship(T)->TractorTargetId == 0 && Ship(NoTractor)->TractorTargetId == 0);

	World.Step({ FSimCommand::Tractor(0, T, B), FSimCommand::MoveTo(1, B, FFixVec3::FromInt(5000, 0, 0)) });
	TestEqual(TEXT("鎖定敵艦"), Ship(T)->TractorTargetId, B);
	FFix TopSpeedLocked;
	int32 BreakTick = -1;
	for (int32 t = 0; t < 400 && BreakTick < 0; ++t)
	{
		World.Step({});
		if (Ship(T)->TractorTargetId == 0) { BreakTick = t; break; }
		TopSpeedLocked = FFix::Max(TopSpeedLocked, Ship(B)->Speed);
		TestTrue(TEXT("拖不動：目標沒有被拖行、轉向倍率 0.5"), Ship(B)->TowedById == 0 && Ship(B)->TurnMultiplier == FFix::FromRatio(1, 2));
	}
	TestTrue(FString::Printf(TEXT("牽引中目標最高速度 %.3f ≤ 10 × 0.5"), TopSpeedLocked.ToDoubleForDisplay()), TopSpeedLocked <= FFix::FromInt(5) && TopSpeedLocked.Raw > 0);
	TestTrue(FString::Printf(TEXT("目標超出射程 400 後中斷（第 %d tick）"), BreakTick), BreakTick > 0 && Ship(B)->Position.X > FFix::FromInt(400));
	TestTrue(TEXT("中斷後進入充能"), Ship(T)->TractorCooldown > 0);
	for (int32 t = 0; t < 100; ++t) { World.Step({}); }
	TestTrue(FString::Printf(TEXT("中斷後目標恢復全速（%.3f）"), Ship(B)->Speed.ToDoubleForDisplay()), Ship(B)->Speed > FFix::FromInt(9) && Ship(B)->TurnMultiplier == FFix::One());

	// 友艦也能牽引；拖行者被癱瘓（能量設備）→ 中斷
	for (int32 t = 0; t < 200; ++t) { World.Step({}); }
	World.Step({ FSimCommand::Tractor(0, T, Friend) });
	TestEqual(TEXT("可以牽引友艦"), Ship(T)->TractorTargetId, Friend);
	const_cast<FSimShip*>(Ship(T))->DisabledTicks = 10; // 模擬被電磁脈衝癱瘓
	World.Step({});
	TestTrue(TEXT("拖行者被癱瘓 → 光束中斷、友艦不再被拖行"), Ship(T)->TractorTargetId == 0 && Ship(Friend)->TowedById == 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
