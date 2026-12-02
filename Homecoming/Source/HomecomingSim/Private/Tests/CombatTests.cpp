// 戰鬥測試（第 3 步 3.2）：傷害規則、護盾回復、開火與擊毀、目標選擇、同時開火、彈藥、哪些武器會對船開火。
#include "Misc/AutomationTest.h"
#include "SimCombat.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags CombatTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	enum EWeapon : int32 { Laser = 0, Rail = 1, PointDefense = 2, Missile = 3, Torpedo = 4, SurePD = 5, Emp = 6 };

	/**
	 * 測試用規格表：雷射（能量、對護盾 0.5、對大型艦 1.5、兼任點防 0.4／0.75）、軌炮（實體）、
	 * 點防（0.6／0.9）、導彈（彈速 120）、魚雷（半徑 80、彈速 60）、必中點防（命中率 1，測試用）。
	 */
	FSimSpecTable MakeTable()
	{
		FSimSpecTable T;
		auto Add = [&T](const TCHAR* Id, ESimAmmoType Ammo, int32 Damage, int32 Range, int32 Cooldown)
		{
			FSimWeaponSpec W;
			W.Id = Id;
			W.AmmoType = Ammo;
			W.Damage = FFix::FromInt(Damage);
			W.Range = FFix::FromInt(Range);
			W.CooldownTicks = Cooldown;
			return &T.Weapons.Add_GetRef(W);
		};
		FSimWeaponSpec* L = Add(TEXT("Laser"), ESimAmmoType::Energy, 2, 1000, 10);
		L->ShieldMultiplier = FFix::FromRatio(1, 2);
		L->LargeShipMultiplier = FFix::FromRatio(3, 2);
		L->PDHitChanceVsMissile = FFix::FromRatio(4, 10);
		L->PDHitChanceVsTorpedo = FFix::FromRatio(75, 100);
		Add(TEXT("Rail"), ESimAmmoType::Kinetic, 120, 1500, 20);
		FSimWeaponSpec* PD = Add(TEXT("PD"), ESimAmmoType::Kinetic, 3, 800, 4);
		PD->Category = ESimWeaponCategory::PointDefense;
		PD->PDHitChanceVsMissile = FFix::FromRatio(6, 10);
		PD->PDHitChanceVsTorpedo = FFix::FromRatio(9, 10);
		FSimWeaponSpec* M = Add(TEXT("Missile"), ESimAmmoType::Kinetic, 5, 3000, 20);
		M->bInterceptable = true;
		M->Category = ESimWeaponCategory::HomingMissile;
		M->HitPoints = FFix::One();
		M->ProjectileSpeed = FFix::FromInt(120);
		M->DamageRadius = FFix::FromInt(4);
		FSimWeaponSpec* Tp = Add(TEXT("Torpedo"), ESimAmmoType::Kinetic, 50, 4000, 240);
		Tp->bInterceptable = true;
		Tp->Category = ESimWeaponCategory::Torpedo;
		Tp->HitPoints = FFix::FromInt(6);
		Tp->ProjectileSpeed = FFix::FromInt(60);
		Tp->DamageRadius = FFix::FromInt(80);
		FSimWeaponSpec* Sure = Add(TEXT("SurePD"), ESimAmmoType::Kinetic, 3, 800, 4);
		Sure->Category = ESimWeaponCategory::PointDefense;
		Sure->PDHitChanceVsMissile = FFix::One();
		Sure->PDHitChanceVsTorpedo = FFix::One();
		// 電磁脈衝炮：傷害 0、範圍 250、癱瘓 200 tick（大型艦 × 0.5）、解除後免疫 300 tick、冷卻 300 tick
		FSimWeaponSpec* E = Add(TEXT("EMP"), ESimAmmoType::Energy, 0, 2500, 300);
		E->DamageRadius = FFix::FromInt(250);
		E->Effect = ESimWeaponEffect::Disable;
		E->EffectDurationTicks = 200;
		E->LargeShipDurationMultiplier = FFix::FromRatio(1, 2);
		E->ImmunityAfterTicks = 300;
		return T;
	}

	/** 測試用船艦規格。 */
	FSimShipSpec MakeShip(int32 Armor, int32 Shield, TArray<FSimWeaponMount> Weapons = {}, bool bLarge = false)
	{
		FSimShipSpec S;
		S.MaxSpeed = FFix::FromInt(10);
		S.MaxAccel = FFix::FromInt(5);
		S.TurnRateDegPerSec = FFix::FromInt(90);
		S.Armor = FFix::FromInt(Armor);
		S.ShieldMax = FFix::FromInt(Shield);
		S.ShieldRegenPerSec = FFix::FromInt(4);
		S.ShieldRegenDelayTicks = 20;
		S.bLargeShip = bLarge;
		S.Weapons = MoveTemp(Weapons);
		return S;
	}

	/** 單獨測試傷害用的船（不放進世界）。 */
	FSimShip MakeTarget(int32 Armor, int32 Shield, bool bLarge = false)
	{
		FSimShip T;
		T.Armor = T.MaxArmor = FFix::FromInt(Armor);
		T.Shield = T.ShieldMax = FFix::FromInt(Shield);
		T.ShieldRegenDelayTicks = 20;
		T.bLargeShip = bLarge;
		return T;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatDamageRulesTest, "Homecoming.Sim.Combat.DamageRules", CombatTestFlags)
bool FCombatDamageRulesTest::RunTest(const FString& Parameters)
{
	const FSimSpecTable T = MakeTable();
	const FSimWeaponSpec& L = T.Weapons[Laser];
	const FSimWeaponSpec& R = T.Weapons[Rail];

	{ // 能量武器被護盾吸收：10 發 × 2 × 對護盾 0.5 = 10
		FSimShip S = MakeTarget(100, 500);
		SimCombat::ApplyHit(S, L, 10);
		TestEqual(TEXT("護盾 500 → 490"), S.Shield.Raw, FFix::FromInt(490).Raw);
		TestEqual(TEXT("裝甲不變"), S.Armor.Raw, FFix::FromInt(100).Raw);
		TestEqual(TEXT("受擊後護盾停止回復 20 tick"), S.ShieldRegenCooldown, 20);
	}
	{ // 能量武器打穿護盾：基礎 20，護盾 5 → 擊穿需原始傷害 5 ÷ 0.5 = 10 → 剩 10 打裝甲
		FSimShip S = MakeTarget(100, 5);
		SimCombat::ApplyHit(S, L, 10);
		TestEqual(TEXT("打穿後護盾 0"), S.Shield.Raw, int64(0));
		TestEqual(TEXT("剩餘原始傷害 10 扣裝甲 → 90"), S.Armor.Raw, FFix::FromInt(90).Raw);
	}
	{ // 實體武器不受護盾影響
		FSimShip S = MakeTarget(1000, 500);
		SimCombat::ApplyHit(S, R, 1);
		TestEqual(TEXT("實體武器：護盾不變"), S.Shield.Raw, FFix::FromInt(500).Raw);
		TestEqual(TEXT("實體武器：裝甲 1000 − 120"), S.Armor.Raw, FFix::FromInt(880).Raw);
		TestEqual(TEXT("實體武器命中也會讓護盾停止回復"), S.ShieldRegenCooldown, 20);
	}
	{ // 對大型艦倍率：雷射 2 × 1.5 = 3（沒有護盾，直接打裝甲）
		FSimShip S = MakeTarget(100, 0, true);
		SimCombat::ApplyHit(S, L, 1);
		TestEqual(TEXT("大型艦：裝甲 100 − 3"), S.Armor.Raw, FFix::FromInt(97).Raw);
	}
	{ // 對護盾倍率 0 的能量武器：護盾還在時完全擋下
		FSimWeaponSpec Zero = L;
		Zero.ShieldMultiplier = FFix::Zero();
		FSimShip S = MakeTarget(100, 50);
		SimCombat::ApplyHit(S, Zero, 10);
		TestTrue(TEXT("對護盾倍率 0：護盾、裝甲都不變"), S.Shield == FFix::FromInt(50) && S.Armor == FFix::FromInt(100));
	}
	TestEqual(TEXT("裝甲輔助減免目前為 0（保留位置）"), SimCombat::ArmorAssistReduction(MakeTarget(1, 0), R).Raw, int64(0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatWeaponRolesTest, "Homecoming.Sim.Combat.WeaponRoles", CombatTestFlags)
bool FCombatWeaponRolesTest::RunTest(const FString& Parameters)
{
	const FSimSpecTable T = MakeTable();
	TestTrue(TEXT("雷射會對船開火"), SimCombat::IsDirectFireAntiShip(T.Weapons[Laser]));
	TestTrue(TEXT("軌炮會對船開火"), SimCombat::IsDirectFireAntiShip(T.Weapons[Rail]));
	TestFalse(TEXT("點防不對船開火（只打導彈／魚雷）"), SimCombat::IsDirectFireAntiShip(T.Weapons[PointDefense]));
	TestFalse(TEXT("導彈不是直射武器"), SimCombat::IsDirectFireAntiShip(T.Weapons[Missile]));
	TestTrue(TEXT("導彈、魚雷是發射器"), SimCombat::IsLauncher(T.Weapons[Missile]) && SimCombat::IsLauncher(T.Weapons[Torpedo]));
	TestTrue(TEXT("點防、雷射可兼任點防"), SimCombat::IsPointDefenseCapable(T.Weapons[PointDefense]) && SimCombat::IsPointDefenseCapable(T.Weapons[Laser]));
	TestTrue(TEXT("類別：魚雷是魚雷、導彈是導彈"), SimCombat::IsTorpedo(T.Weapons[Torpedo]) && !SimCombat::IsTorpedo(T.Weapons[Missile])
		&& SimCombat::IsMissile(T.Weapons[Missile]) && !SimCombat::IsMissile(T.Weapons[Torpedo]));

	// 只有點防的船，敵艦在射程內也不開火
	FSimWorld World;
	World.SetSpecTable(T);
	World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { PointDefense, 4, SimUnlimitedAmmo } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(300, 0, 0), MakeShip(100, 0));
	for (int32 t = 0; t < 100; ++t) { World.Step({}); }
	TestEqual(TEXT("點防不打船：敵艦裝甲不變"), World.FindShip(B)->Armor.Raw, FFix::FromInt(100).Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatShieldRegenTest, "Homecoming.Sim.Combat.ShieldRegen", CombatTestFlags)
bool FCombatShieldRegenTest::RunTest(const FString& Parameters)
{
	// 護盾 100、回復 4／秒、受擊後停 20 tick。打一次後：前 20 tick 不回復，之後每 tick +0.2，回到 100 為止
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 100));
	FSimShip& Ship = const_cast<FSimShip&>(*World.FindShip(Id)); // 測試直接設定受擊後的狀態
	Ship.Shield = FFix::FromInt(90);
	Ship.ShieldRegenCooldown = 20;

	for (int32 t = 0; t < 20; ++t) { World.Step({}); }
	TestEqual(TEXT("20 tick 內不回復"), World.FindShip(Id)->Shield.Raw, FFix::FromInt(90).Raw);
	for (int32 t = 0; t < 20; ++t) { World.Step({}); }
	TestTrue(FString::Printf(TEXT("之後 1 秒回復約 4（%.3f）"), World.FindShip(Id)->Shield.ToDoubleForDisplay()),
		(World.FindShip(Id)->Shield - FFix::FromInt(94)).Abs() <= FFix::FromRatio(1, 100));
	for (int32 t = 0; t < 200; ++t) { World.Step({}); }
	TestEqual(TEXT("回復到上限為止"), World.FindShip(Id)->Shield.Raw, FFix::FromInt(100).Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatFireAndDestroyTest, "Homecoming.Sim.Combat.FireAndDestroy", CombatTestFlags)
bool FCombatFireAndDestroyTest::RunTest(const FString& Parameters)
{
	// A：雷射 ×2（每 10 tick 一次齊射，2 × 2 = 4 傷害）；B：裝甲 40、無護盾、無武器 → 第 10 次齊射擊毀
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Laser, 2, SimUnlimitedAmmo } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(500, 0, 0), MakeShip(40, 0));

	int64 DestroyedAtTick = -1;
	for (int32 t = 0; t < 200 && DestroyedAtTick < 0; ++t)
	{
		World.Step({});
		if (World.GetDestroyedLastTick().Contains(B)) { DestroyedAtTick = World.GetTick() - 1; }
	}
	TestEqual(TEXT("第 10 次齊射（tick 90）擊毀"), DestroyedAtTick, int64(90));
	TestNull(TEXT("被擊毀的船已移除"), World.FindShip(B));
	TestNotNull(TEXT("攻擊方還在"), World.FindShip(A));
	World.Step({});
	TestEqual(TEXT("擊毀清單只保留上一個 tick"), World.GetDestroyedLastTick().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatTargetingTest, "Homecoming.Sim.Combat.TargetSelection", CombatTestFlags)
bool FCombatTargetingTest::RunTest(const FString& Parameters)
{
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Laser, 1, SimUnlimitedAmmo } }));
	const int32 Friend = World.AddShip(0, FFixVec3::FromInt(100, 0, 0), MakeShip(100, 0));
	const int32 Far = World.AddShip(1, FFixVec3::FromInt(0, 700, 0), MakeShip(100, 0));
	const int32 Near = World.AddShip(1, FFixVec3::FromInt(0, 0, 400), MakeShip(100, 0));
	const int32 OutOfRange = World.AddShip(1, FFixVec3::FromInt(0, -1500, 0), MakeShip(100, 0));
	auto Armor = [&World](int32 Id) { return World.FindShip(Id)->Armor; };

	World.Step({});
	TestTrue(TEXT("自動選擇最近的敵艦（不打友艦）"), Armor(Near) < FFix::FromInt(100) && Armor(Far) == FFix::FromInt(100) && Armor(Friend) == FFix::FromInt(100));

	World.Step({ FSimCommand::Attack(0, A, Far) });
	for (int32 t = 0; t < 10; ++t) { World.Step({}); }
	TestTrue(TEXT("指定目標後改打指定的敵艦"), Armor(Far) < FFix::FromInt(100));

	const FFix NearBefore = Armor(Near);
	World.Step({ FSimCommand::Attack(0, A, OutOfRange) });
	for (int32 t = 0; t < 10; ++t) { World.Step({}); }
	TestEqual(TEXT("指定目標超出射程：改打射程內最近的敵艦"), Armor(OutOfRange).Raw, FFix::FromInt(100).Raw);
	TestTrue(TEXT("（最近的敵艦再次受損）"), Armor(Near) < NearBefore);

	World.Step({ FSimCommand::Attack(0, A, Friend) });
	TestEqual(TEXT("不能指定友艦（指令被忽略）"), World.FindShip(A)->AttackTargetId, OutOfRange);
	World.Step({ FSimCommand::Attack(0, A, 0) });
	TestEqual(TEXT("目標 0 = 取消指定"), World.FindShip(A)->AttackTargetId, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatLaserArcTest, "Homecoming.Sim.Combat.LaserHemisphereArc", CombatTestFlags)
bool FCombatLaserArcTest::RunTest(const FString& Parameters)
{
	const FSimSpecTable T = MakeTable();
	TestTrue(TEXT("雷射、點防有半球射角"), SimCombat::HasHemisphereArc(T.Weapons[Laser]) && SimCombat::HasHemisphereArc(T.Weapons[PointDefense]));
	TestFalse(TEXT("軌炮、導彈、魚雷、電磁脈衝沒有射角限制"), SimCombat::HasHemisphereArc(T.Weapons[Rail]) || SimCombat::HasHemisphereArc(T.Weapons[Missile])
		|| SimCombat::HasHemisphereArc(T.Weapons[Torpedo]) || SimCombat::HasHemisphereArc(T.Weapons[Emp]));
	int32 Split[FSimHullFrame::NumFaces];
	SimCombat::SplitAcrossFaces(6, Split);
	TestTrue(TEXT("6 門依序分到上、下、右、左：2、2、1、1"), Split[0] == 2 && Split[1] == 2 && Split[2] == 1 && Split[3] == 1);

	// A 船頭朝 +X（右舷 = +Y、上 = +Z），雷射 4 門：上、下、右、左各 1 門（每門 2 傷害）。
	// 一次齊射後回傳各敵艦受到的傷害
	auto Volley = [&T](TArray<FFixVec3> Enemies, int32 AssignIndex = INDEX_NONE)
	{
		FSimWorld World;
		World.SetSpecTable(T);
		const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Laser, 4, SimUnlimitedAmmo } }));
		TArray<int32> Ids;
		for (const FFixVec3& P : Enemies) { Ids.Add(World.AddShip(1, P, MakeShip(100, 0))); }
		TArray<FSimCommand> Cmds;
		if (AssignIndex != INDEX_NONE) { Cmds.Add(FSimCommand::Attack(0, A, Ids[AssignIndex])); }
		World.Step(Cmds);
		TArray<int32> Damage;
		for (const int32 Id : Ids) { Damage.Add(static_cast<int32>((FFix::FromInt(100) - World.FindShip(Id)->Armor).Raw >> FFix::FracBits)); }
		return Damage;
	};
	TestEqual(TEXT("正前方：四面都看得到 → 4 門"), Volley({ FFixVec3::FromInt(500, 0, 0) })[0], 8);
	TestEqual(TEXT("正後方：四面都看得到 → 4 門"), Volley({ FFixVec3::FromInt(-500, 0, 0) })[0], 8);
	TestEqual(TEXT("右舷（同一平面）：上、下、右 → 3 門"), Volley({ FFixVec3::FromInt(0, 500, 0) })[0], 6);
	TestEqual(TEXT("正上方：上、右、左 → 3 門"), Volley({ FFixVec3::FromInt(0, 0, 500) })[0], 6);
	TestEqual(TEXT("右上方：上、右 → 2 門"), Volley({ FFixVec3::FromInt(0, 300, 400) })[0], 4);
	TestEqual(TEXT("右下後方：下、右 → 2 門"), Volley({ FFixVec3::FromInt(-100, 300, -400) })[0], 4);

	// 左右各一艘（左邊較近）：上、下、左打左邊最近的，右舷那一門只看得到右邊 → 兩邊同時開火
	TArray<int32> D = Volley({ FFixVec3::FromInt(0, 500, 0), FFixVec3::FromInt(0, -400, 0) });
	TestTrue(FString::Printf(TEXT("各面打自己看得到的最近敵艦：右 %d、左 %d"), D[0], D[1]), D[0] == 2 && D[1] == 6);
	// 指定右邊那艘：看得到它的上、下、右都打它，左舷那一門打左邊的
	D = Volley({ FFixVec3::FromInt(0, 500, 0), FFixVec3::FromInt(0, -400, 0) }, 0);
	TestTrue(FString::Printf(TEXT("指定目標：右 %d、左 %d"), D[0], D[1]), D[0] == 6 && D[1] == 2);

	// 點防也受射角限制：必中點防 1 門（只在上面）。導彈從正上方來 → 全部攔截；從正下方來 → 看不到，全部命中
	auto Intercepted = [&T](int32 LauncherZ, FFix* OutArmor)
	{
		FSimWorld World;
		World.SetSpecTable(T);
		World.AddShip(0, FFixVec3::FromInt(0, 0, LauncherZ), MakeShip(100, 0, { { Missile, 2, 10 } }));
		const int32 B = World.AddShip(1, FFixVec3::Zero(), MakeShip(100, 0, { { SurePD, 1, SimUnlimitedAmmo } }));
		for (int32 t = 0; t < 1200; ++t) { World.Step({}); }
		*OutArmor = World.FindShip(B)->Armor;
		return World.GetCombatStats().ProjectilesIntercepted;
	};
	FFix Armor;
	TestEqual(TEXT("點防在上面：正上方來的 10 枚全部攔截"), Intercepted(2000, &Armor), int64(10));
	TestEqual(TEXT("（目標毫髮無傷）"), Armor.Raw, FFix::FromInt(100).Raw);
	TestEqual(TEXT("點防在上面：正下方來的看不到，一枚都沒攔截"), Intercepted(-2000, &Armor), int64(0));
	TestTrue(FString::Printf(TEXT("（目標被命中，裝甲 %.1f）"), Armor.ToDoubleForDisplay()), Armor < FFix::FromInt(100));

	// 點防專用武器不會用剩下的面打船
	{
		FSimWorld World;
		World.SetSpecTable(T);
		World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { PointDefense, 4, SimUnlimitedAmmo } }));
		const int32 E = World.AddShip(1, FFixVec3::FromInt(300, 0, 0), MakeShip(100, 0));
		for (int32 t = 0; t < 50; ++t) { World.Step({}); }
		TestEqual(TEXT("點防不打船"), World.FindShip(E)->Armor.Raw, FFix::FromInt(100).Raw);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatSimultaneousTest, "Homecoming.Sim.Combat.SimultaneousFire", CombatTestFlags)
bool FCombatSimultaneousTest::RunTest(const FString& Parameters)
{
	// 兩艘完全相同的船互打：必須在同一個 tick 同歸於盡（Id 小的沒有先手優勢）
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(40, 0, { { Laser, 2, SimUnlimitedAmmo } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(500, 0, 0), MakeShip(40, 0, { { Laser, 2, SimUnlimitedAmmo } }));
	for (int32 t = 0; t < 200 && World.GetShips().Num() == 2; ++t) { World.Step({}); }
	TestTrue(TEXT("同一個 tick 同歸於盡"), World.GetShips().Num() == 0 && World.GetDestroyedLastTick() == TArray<int32>({ A, B }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatAmmoTest, "Homecoming.Sim.Combat.AmmoLimit", CombatTestFlags)
bool FCombatAmmoTest::RunTest(const FString& Parameters)
{
	// 軌炮 2 門、彈藥 5 發：齊射 2、2、1 之後停火
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Rail, 2, 5 } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(500, 0, 0), MakeShip(100000, 0));
	for (int32 t = 0; t < 200; ++t) { World.Step({}); }
	TestEqual(TEXT("彈藥用完"), World.FindShip(A)->Weapons[0].Ammo, 0);
	TestEqual(TEXT("總共命中 5 發 × 120"), World.FindShip(B)->Armor.Raw, FFix::FromInt(100000 - 600).Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatMissileTest, "Homecoming.Sim.Combat.MissileFlightAndHit", CombatTestFlags)
bool FCombatMissileTest::RunTest(const FString& Parameters)
{
	// 導彈彈速 120、目標 600 公尺外：約 5 秒（100 tick）後命中，傷害 5（實體，無視護盾）
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Missile, 1, 1 } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(600, 0, 0), MakeShip(100, 50));

	World.Step({});
	TestEqual(TEXT("發射後有 1 枚導彈在飛"), World.GetProjectiles().Num(), 1);
	TestEqual(TEXT("彈藥 1 → 0"), World.FindShip(A)->Weapons[0].Ammo, 0);
	int64 HitTick = -1;
	for (int32 t = 0; t < 300 && HitTick < 0; ++t)
	{
		World.Step({});
		if (World.FindShip(B)->Armor < FFix::FromInt(100)) { HitTick = World.GetTick() - 1; }
	}
	TestTrue(FString::Printf(TEXT("約 100 tick 後命中（實際 tick %lld）"), HitTick), HitTick >= 99 && HitTick <= 102);
	TestEqual(TEXT("裝甲 100 − 5"), World.FindShip(B)->Armor.Raw, FFix::FromInt(95).Raw);
	TestEqual(TEXT("實體武器：護盾不變"), World.FindShip(B)->Shield.Raw, FFix::FromInt(50).Raw);
	TestEqual(TEXT("引爆後導彈消失"), World.GetProjectiles().Num(), 0);
	TestTrue(TEXT("統計：發射 1、引爆 1"), World.GetCombatStats().ProjectilesLaunched == 1 && World.GetCombatStats().ProjectilesDetonated == 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatSalvoReleaseTest, "Homecoming.Sim.Combat.LauncherSalvoOneByOne", CombatTestFlags)
bool FCombatSalvoReleaseTest::RunTest(const FString& Parameters)
{
	// 發射單元 3、彈藥 6、冷卻 20 tick：一次齊射每 0.4 秒（8 tick）射出一枚，彈藥逐枚扣除；冷卻從齊射開始起算
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Missile, 3, 6 } }));
	World.AddShip(1, FFixVec3::FromInt(2500, 0, 0), MakeShip(100000, 0));
	TArray<int64> Launched; // 第 n 次 Step 之後的累計發射數
	for (int32 t = 0; t < 24; ++t)
	{
		World.Step({});
		Launched.Add(World.GetCombatStats().ProjectilesLaunched);
		if (t == 0)
		{
			TestEqual(TEXT("齊射開始：彈藥只扣第一枚（6 → 5）"), World.FindShip(A)->Weapons[0].Ammo, 5);
		}
	}
	TestEqual(TEXT("第 1 tick：第一枚立刻射出"), Launched[0], int64(1));
	TestEqual(TEXT("第 8 tick：還是 1 枚"), Launched[7], int64(1));
	TestEqual(TEXT("第 9 tick（0.4 秒後）：第二枚"), Launched[8], int64(2));
	TestEqual(TEXT("第 16 tick：還是 2 枚"), Launched[15], int64(2));
	TestEqual(TEXT("第 17 tick（0.8 秒後）：第三枚"), Launched[16], int64(3));
	TestEqual(TEXT("第 20 tick：冷卻中"), Launched[19], int64(3));
	TestEqual(TEXT("第 21 tick：冷卻 20 tick 結束，下一次齊射的第一枚"), Launched[20], int64(4));
	TestEqual(TEXT("彈藥 6 − 4 = 2"), World.FindShip(A)->Weapons[0].Ammo, 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatPDInterceptTest, "Homecoming.Sim.Combat.PointDefenseIntercepts", CombatTestFlags)
bool FCombatPDInterceptTest::RunTest(const FString& Parameters)
{
	{ // 必中點防：每枚導彈都在進入射程後被打下，目標毫髮無傷
		FSimWorld World;
		World.SetSpecTable(MakeTable());
		World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Missile, 2, 10 } }));
		const int32 B = World.AddShip(1, FFixVec3::FromInt(2000, 0, 0), MakeShip(100, 0, { { SurePD, 1, SimUnlimitedAmmo } }));
		for (int32 t = 0; t < 1200; ++t) { World.Step({}); }
		const FSimCombatStats& S = World.GetCombatStats();
		TestEqual(TEXT("必中點防：10 枚全部被攔截"), S.ProjectilesIntercepted, int64(10));
		TestEqual(TEXT("必中點防：目標裝甲不變"), World.FindShip(B)->Armor.Raw, FFix::FromInt(100).Raw);
	}
	{ // 機率點防（命中率 0.6）：大量射擊下，導彈（1 發即毀）的攔截數 ÷ 點防射擊數 ≈ 0.6
		FSimWorld World;
		World.SetSpecTable(MakeTable());
		World.SetMatchSeed(99);
		World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Missile, 4, SimUnlimitedAmmo } }));
		World.AddShip(1, FFixVec3::FromInt(2500, 0, 0), MakeShip(1000000, 0, { { PointDefense, 1, SimUnlimitedAmmo } }));
		for (int32 t = 0; t < 4000; ++t) { World.Step({}, static_cast<uint64>(t)); }
		const FSimCombatStats& S = World.GetCombatStats();
		const double Rate = S.PointDefenseShots > 0 ? double(S.ProjectilesIntercepted) / double(S.PointDefenseShots) : 0;
		TestTrue(FString::Printf(TEXT("點防 %lld 發、攔截 %lld 枚，命中率 %.3f ≈ 0.6"), S.PointDefenseShots, S.ProjectilesIntercepted, Rate),
			S.PointDefenseShots >= 300 && FMath::Abs(Rate - 0.6) < 0.08);
		AddInfo(FString::Printf(TEXT("機率點防：射擊 %lld、攔截 %lld（%.3f）；導彈發射 %lld、命中 %lld"),
			S.PointDefenseShots, S.ProjectilesIntercepted, Rate, S.ProjectilesLaunched, S.ProjectilesDetonated));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatTorpedoTest, "Homecoming.Sim.Combat.TorpedoHitPoints", CombatTestFlags)
bool FCombatTorpedoTest::RunTest(const FString& Parameters)
{
	// 魚雷耐久 6（取自規格「耐久」）：必中點防（傷害 3）要 2 發；必中雷射（傷害 2）要 3 發；耐久改 9 → 傷害 3 要 3 發
	auto ShotsToKill = [](int32 Damage, int32 HitPoints = 6)
	{
		FSimSpecTable T = MakeTable();
		T.Weapons[SurePD].Damage = FFix::FromInt(Damage);
		T.Weapons[Torpedo].HitPoints = FFix::FromInt(HitPoints);
		FSimWorld World;
		World.SetSpecTable(T);
		World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Torpedo, 1, 1 } }));
		World.AddShip(1, FFixVec3::FromInt(1500, 0, 0), MakeShip(100, 0, { { SurePD, 1, SimUnlimitedAmmo } }));
		for (int32 t = 0; t < 1000 && World.GetCombatStats().ProjectilesIntercepted == 0; ++t) { World.Step({}); }
		return World.GetCombatStats().PointDefenseShots;
	};
	TestEqual(TEXT("傷害 3：2 發擊毀魚雷"), ShotsToKill(3), int64(2));
	TestEqual(TEXT("傷害 2：3 發擊毀魚雷"), ShotsToKill(2), int64(3));
	TestEqual(TEXT("耐久 9、傷害 3：3 發擊毀魚雷"), ShotsToKill(3, 9), int64(3));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatTorpedoSplashTest, "Homecoming.Sim.Combat.TorpedoSplash", CombatTestFlags)
bool FCombatTorpedoSplashTest::RunTest(const FString& Parameters)
{
	// 魚雷範圍半徑 80、傷害 50，隨距離線性減弱、會誤傷友軍：
	// 目標（0 公尺）50；50 公尺的敵艦 50 × (1 − 50/80) = 18.75；30 公尺的友艦 50 × (1 − 30/80) = 31.25；200 公尺外不受傷
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Torpedo, 1, 1 } }));
	const int32 Target = World.AddShip(1, FFixVec3::FromInt(1000, 0, 0), MakeShip(100, 0));
	const int32 Near = World.AddShip(1, FFixVec3::FromInt(1000, 50, 0), MakeShip(100, 0));
	const int32 Far = World.AddShip(1, FFixVec3::FromInt(1000, 200, 0), MakeShip(100, 0));
	const int32 Friend = World.AddShip(0, FFixVec3::FromInt(1000, 0, 30), MakeShip(100, 0));
	World.Step({ FSimCommand::Attack(0, 1, Target) });
	for (int32 t = 0; t < 600 && World.GetCombatStats().ProjectilesDetonated == 0; ++t) { World.Step({}); }
	auto Armor = [&World](int32 Id) { return World.FindShip(Id) ? World.FindShip(Id)->Armor.ToDoubleForDisplay() : -1.0; };
	TestEqual(TEXT("目標（中心）受到全額 50 傷害"), Armor(Target), 50.0);
	TestEqual(TEXT("50 公尺的敵艦受到 18.75 傷害"), Armor(Near), 81.25);
	TestEqual(TEXT("200 公尺外（半徑外）的敵艦不受傷"), Armor(Far), 100.0);
	TestEqual(TEXT("30 公尺的友艦被誤傷 31.25"), Armor(Friend), 68.75);

	// 衰減公式
	TestEqual(TEXT("BlastFalloff(0, 80) = 1"), SimCombat::BlastFalloff(FFix::Zero(), FFix::FromInt(80)).Raw, FFix::OneRaw);
	TestEqual(TEXT("BlastFalloff(80, 80) = 0"), SimCombat::BlastFalloff(FFix::FromInt(80), FFix::FromInt(80)).Raw, int64(0));
	TestEqual(TEXT("BlastFalloff(100, 80) = 0（半徑外）"), SimCombat::BlastFalloff(FFix::FromInt(100), FFix::FromInt(80)).Raw, int64(0));
	TestEqual(TEXT("BlastFalloff(0, 0) = 1（半徑 0 只有正中心）"), SimCombat::BlastFalloff(FFix::Zero(), FFix::Zero()).Raw, FFix::OneRaw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatTargetLostTest, "Homecoming.Sim.Combat.TargetLostDetonatesAtLastPosition", CombatTestFlags)
bool FCombatTargetLostTest::RunTest(const FString& Parameters)
{
	// 魚雷飛行中目標被擊毀：飛到目標最後的位置引爆，旁邊的敵艦仍會受到範圍傷害
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	World.AddShip(0, FFixVec3::Zero(), MakeShip(100, 0, { { Torpedo, 1, 1 } }));
	const int32 Target = World.AddShip(1, FFixVec3::FromInt(1200, 0, 0), MakeShip(100, 0));
	const int32 Bystander = World.AddShip(1, FFixVec3::FromInt(1200, 60, 0), MakeShip(100, 0));
	World.Step({ FSimCommand::Attack(0, 1, Target) });
	for (int32 t = 0; t < 100; ++t) { World.Step({}); }
	const_cast<FSimShip*>(World.FindShip(Target))->Armor = FFix::Zero(); // 模擬目標被其他武器擊毀
	World.Step({});
	TestNull(TEXT("目標已被移除"), World.FindShip(Target));
	TestEqual(TEXT("魚雷仍在飛"), World.GetProjectiles().Num(), 1);
	for (int32 t = 0; t < 600 && World.GetProjectiles().Num() > 0; ++t) { World.Step({}); }
	TestEqual(TEXT("在最後位置引爆"), World.GetCombatStats().ProjectilesDetonated, int64(1));
	TestEqual(TEXT("60 公尺外的敵艦受到範圍傷害 50 × (1 − 60/80) = 12.5"), World.FindShip(Bystander)->Armor.Raw, FFix::FromRatio(175, 2).Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatLaserPDTest, "Homecoming.Sim.Combat.LaserDoublesAsPointDefense", CombatTestFlags)
bool FCombatLaserPDTest::RunTest(const FString& Parameters)
{
	// 雷射兼任點防：射程內有敵方導彈時優先攔截導彈，沒有時才打船
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	World.SetMatchSeed(5);
	const int32 Launcher = World.AddShip(0, FFixVec3::Zero(), MakeShip(100000, 0, { { Missile, 4, SimUnlimitedAmmo } }));
	World.AddShip(1, FFixVec3::FromInt(2500, 0, 0), MakeShip(100000, 0, { { Laser, 4, SimUnlimitedAmmo } }));
	for (int32 t = 0; t < 600; ++t) { World.Step({}, static_cast<uint64>(t)); }
	TestTrue(FString::Printf(TEXT("雷射攔截了導彈（射擊 %lld、攔截 %lld）"), World.GetCombatStats().PointDefenseShots, World.GetCombatStats().ProjectilesIntercepted),
		World.GetCombatStats().ProjectilesIntercepted > 0);
	TestEqual(TEXT("發射艦在雷射射程外：沒有被雷射打到"), World.FindShip(Launcher)->Armor.Raw, FFix::FromInt(100000).Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatEmpTest, "Homecoming.Sim.Combat.EmpDisables", CombatTestFlags)
bool FCombatEmpTest::RunTest(const FString& Parameters)
{
	FSimWorld World;
	World.SetSpecTable(MakeTable());
	const int32 A = World.AddShip(0, FFixVec3::Zero(), MakeShip(100000, 0, { { Emp, 1, SimUnlimitedAmmo } }));
	const int32 B = World.AddShip(1, FFixVec3::FromInt(1000, 0, 0), MakeShip(1000, 100, { { Laser, 1, SimUnlimitedAmmo }, { Rail, 1, SimUnlimitedAmmo } }));
	const int32 Friend = World.AddShip(0, FFixVec3::FromInt(1000, 100, 0), MakeShip(1000, 100));        // A 的友艦，在 B 旁邊 100 公尺
	const int32 Large = World.AddShip(1, FFixVec3::FromInt(1000, -100, 0), MakeShip(1000, 100, {}, true)); // 大型艦
	const int32 Outside = World.AddShip(1, FFixVec3::FromInt(1000, 400, 0), MakeShip(1000, 100));       // 範圍外
	auto Ship = [&World](int32 Id) { return World.FindShip(Id); };

	World.Step({ FSimCommand::Attack(1, B, A) }); // B 指定攻擊 A（否則會打旁邊的友艦）
	TestTrue(TEXT("最近的敵艦 B 被癱瘓、護盾歸零"), Ship(B)->IsDisabled() && Ship(B)->Shield.Raw == 0);
	TestTrue(TEXT("範圍內的友艦也被癱瘓（敵我不分）"), Ship(Friend)->IsDisabled() && Ship(Friend)->Shield.Raw == 0);
	TestEqual(TEXT("大型艦癱瘓時間減半：200 × 0.5 = 100（本 tick 已過 1）"), Ship(Large)->DisabledTicks, 99);
	TestEqual(TEXT("一般船癱瘓 200（本 tick 已過 1）"), Ship(B)->DisabledTicks, 199);
	TestTrue(TEXT("範圍外的船不受影響"), !Ship(Outside)->IsDisabled() && Ship(Outside)->Shield == FFix::FromInt(100));

	// 癱瘓期間：能量武器（雷射）停火，實體武器（軌炮）照常 → 100 tick 內 A 只受到軌炮 5 發 × 120
	const FFix ArmorBefore = Ship(A)->Armor;
	for (int32 t = 0; t < 100; ++t) { World.Step({}); }
	TestEqual(TEXT("癱瘓中只有實體武器開火（裝甲只少 600）"), (ArmorBefore - Ship(A)->Armor).Raw, FFix::FromInt(600).Raw);
	TestEqual(TEXT("癱瘓中護盾維持 0"), Ship(B)->Shield.Raw, int64(0));

	// 第 200 tick 解除 → 免疫 300 tick，護盾開始回復
	for (int32 t = 0; t < 120; ++t) { World.Step({}); }
	TestFalse(TEXT("200 tick 後解除癱瘓"), Ship(B)->IsDisabled());
	TestTrue(TEXT("解除後進入免疫"), Ship(B)->DisableImmuneTicks > 0);
	TestTrue(TEXT("解除後護盾開始回復"), Ship(B)->Shield.Raw > 0);

	// 第 300 tick 電磁脈衝炮再次開火：B 仍在免疫中 → 不受影響
	for (int32 t = 0; t < 90; ++t) { World.Step({}); }
	TestTrue(FString::Printf(TEXT("免疫中再次被打不會癱瘓（tick %lld）"), World.GetTick()), !Ship(B)->IsDisabled());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
