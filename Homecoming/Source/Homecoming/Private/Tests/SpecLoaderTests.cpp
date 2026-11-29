// 規格資料載入測試（Data/Spec/*.json → FSimSpecTable → 模擬）。
// 名稱放在 Homecoming.Sim.Spec 底下，RunSimTests.ps1（預設篩選 Homecoming.Sim）會一起執行，不需要顯示卡。
#include "Misc/AutomationTest.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimWorld.h"
#include "Spec/SpecLoader.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SpecTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	TSharedPtr<FJsonObject> LoadJsonObject(const FString& Path)
	{
		FString Text;
		TSharedPtr<FJsonObject> Obj;
		if (FFileHelper::LoadFileToString(Text, *Path))
		{
			FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Obj);
		}
		return Obj;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecParseValuesTest, "Homecoming.Sim.Spec.ParseValues", SpecTestFlags)
bool FSpecParseValuesTest::RunTest(const FString& Parameters)
{
	const FString Json = TEXT(R"JSON([
		{ "Name": "A", "DisplayName": "甲", "Speed": 42, "Acceleration": 0.7, "TurnRateDegPerSec": 180, "Space": 1, "HullVolume": 10, "Armor": 115 },
		{ "Name": "B", "Speed": 12.5, "Acceleration": 0, "TurnRateDegPerSec": 0, "Space": 60, "HullVolume": 10, "Armor": 212.5 }
	])JSON");

	TArray<FSimShipSpec> Ships;
	TArray<FString> Errors;
	TestTrue(TEXT("解析成功"), HomecomingSpec::ParseShipSpecs(Json, Ships, Errors));
	for (const FString& E : Errors) { AddError(E); }
	if (!TestEqual(TEXT("筆數"), Ships.Num(), 2))
	{
		return false;
	}
	TestEqual(TEXT("保持 JSON 順序"), Ships[0].Id, FString(TEXT("A")));
	TestEqual(TEXT("整數速度 42"), Ships[0].MaxSpeed.Raw, FFix::FromInt(42).Raw);
	TestEqual(TEXT("小數加速度 0.7 → 45875（與 FromDoubleAtLoad 一致）"), Ships[0].MaxAccel.Raw, int64(45875));
	TestEqual(TEXT("轉向率 180"), Ships[0].TurnRateDegPerSec.Raw, FFix::FromInt(180).Raw);
	TestEqual(TEXT("速度 12.5"), Ships[1].MaxSpeed.Raw, FFix::FromRatio(25, 2).Raw);
	TestTrue(TEXT("加速度 0 的船可以移動嗎 = 否"), !Ships[1].CanMove());
	TestEqual(TEXT("裝甲 212.5"), Ships[1].Armor.Raw, FFix::FromRatio(425, 2).Raw);
	TestEqual(TEXT("可用空間 60"), Ships[1].Space.Raw, FFix::FromInt(60).Raw);

	FSimSpecTable Table;
	Table.Ships = Ships;
	TestNotNull(TEXT("FindShip(\"A\")"), Table.FindShip(TEXT("A")));
	TestNull(TEXT("FindShip 區分大小寫：\"a\" 找不到"), Table.FindShip(TEXT("a")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecParseErrorsTest, "Homecoming.Sim.Spec.ParseErrors", SpecTestFlags)
bool FSpecParseErrorsTest::RunTest(const FString& Parameters)
{
	// 五個問題：程式ID重複、缺少 Name、缺少 Speed、加速度為負、不是物件 → 必須一次全部列出
	const FString Json = TEXT(R"JSON([
		{ "Name": "A", "Speed": 10, "Acceleration": 1, "TurnRateDegPerSec": 10, "Space": 1, "HullVolume": 10, "Armor": 1 },
		{ "Name": "A", "Speed": 10, "Acceleration": 1, "TurnRateDegPerSec": 10, "Space": 1, "HullVolume": 10, "Armor": 1 },
		{ "Speed": 10, "Acceleration": 1, "TurnRateDegPerSec": 10, "Space": 1, "HullVolume": 10, "Armor": 1 },
		{ "Name": "C", "Acceleration": -1, "TurnRateDegPerSec": 10, "Space": 1, "HullVolume": 10, "Armor": 1 },
		5
	])JSON");

	TArray<FSimShipSpec> Ships;
	TArray<FString> Errors;
	TestFalse(TEXT("有錯誤時回傳 false"), HomecomingSpec::ParseShipSpecs(Json, Ships, Errors));
	TestEqual(TEXT("五個問題全部列出"), Errors.Num(), 5);
	TestEqual(TEXT("有錯誤時不交出部分資料"), Ships.Num(), 0);
	for (const FString& E : Errors) { AddInfo(E); }

	TArray<FString> Errors2;
	TestFalse(TEXT("不是 JSON 陣列"), HomecomingSpec::ParseShipSpecs(TEXT("{ not json"), Ships, Errors2));
	TestEqual(TEXT("不是 JSON 陣列：1 個錯誤"), Errors2.Num(), 1);
	return true;
}

namespace
{
	/**
	 * 測試用的武器 JSON 列（只填會變動的欄位，其餘給預設值）。
	 * 類別與耐久依參數推定：可攔截 → 追蹤導彈（耐久 1）；有特殊效果 → 範圍控制；實體且有點防命中率 → 點防；其他 → 直射。
	 */
	FString WeaponRow(const TCHAR* Name, const TCHAR* Ammo, double Damage, double Cooldown, bool bInterceptable, double PdMissile = 0, double PdTorpedo = 0,
		const TCHAR* Effect = TEXT(""), double EffectSec = 0, double LargeDurationMul = 1, double ImmunitySec = 0)
	{
		const TCHAR* Category = bInterceptable ? TEXT("HomingMissile")
			: FCString::Strlen(Effect) > 0 ? TEXT("AreaControl")
			: (FCString::Strcmp(Ammo, TEXT("Kinetic")) == 0 && PdMissile > 0) ? TEXT("PointDefense") : TEXT("DirectFire");
		return FString::Printf(TEXT(R"({ "Name": "%s", "Category": "%s", "HitPoints": %d, "AmmoType": "%s", "Damage": %g, "DamageRadius": 1, "Range": 1000, "ProjectileSpeed": 100,)")
			TEXT(R"( "CooldownSec": %g, "bInterceptable": %s, "LargeShipMultiplier": 1.5, "ShieldMultiplier": 0.5, "ArmorMultiplier": 1,)")
			TEXT(R"( "PDHitChanceVsMissile": %g, "PDHitChanceVsTorpedo": %g, "SpecialEffect": "%s", "EffectDurationSec": %g,)")
			TEXT(R"( "LargeShipDurationMultiplier": %g, "ImmunityAfterSec": %g })"),
			Name, Category, bInterceptable ? 1 : 0, Ammo, Damage, Cooldown, bInterceptable ? TEXT("true") : TEXT("false"), PdMissile, PdTorpedo, Effect, EffectSec, LargeDurationMul, ImmunitySec);
	}

	/** 測試用的配置項目 JSON。 */
	FString EntryRow(const TCHAR* Type, const TCHAR* Id, int32 Count, int32 Stock, bool bOptional = false, bool bExternal = false, bool bProducible = false)
	{
		auto B = [](bool V) { return V ? TEXT("true") : TEXT("false"); };
		return FString::Printf(TEXT(R"({ "ItemType": "%s", "ItemId": "%s", "Count": %d, "Stock": %d, "bOptional": %s, "bExternal": %s, "bProducible": %s, "bPerParent": false })"),
			Type, Id, Count, Stock, B(bOptional), B(bExternal), B(bProducible));
	}

	/** 小型測試資料：兩艘船（大型艦 Big、小船 Small）、三種武器、一種護盾。 */
	HomecomingSpec::FSpecJsonTexts MakeSmallTexts()
	{
		HomecomingSpec::FSpecJsonTexts T;
		T.Ships = TEXT(R"([
			{ "Name": "Big", "Speed": 8, "Acceleration": 1, "TurnRateDegPerSec": 12, "Space": 72, "HullVolume": 10, "Armor": 1220 },
			{ "Name": "Small", "Speed": 30, "Acceleration": 15, "TurnRateDegPerSec": 150, "Space": 4, "HullVolume": 10, "Armor": 312 }
		])");
		T.Weapons = TEXT("[") + WeaponRow(TEXT("LL"), TEXT("Energy"), 2, 0.5, false, 0.4, 0.75) + TEXT(",")
			+ WeaponRow(TEXT("LM"), TEXT("Kinetic"), 5, 4, true) + TEXT(",")
			+ WeaponRow(TEXT("DD"), TEXT("Kinetic"), 3, 0.2, false, 0.6, 0.9) + TEXT("]");
		T.Equipment = TEXT(R"([
			{ "Name": "ShieldM", "ShieldCapacity": 500, "ShieldRegenPerSec": 3, "ShieldRegenDelaySec": 3, "EffectType": "護盾", "EffectValue": 500, "EffectRange": 0, "CooldownSec": 0, "EffectDurationSec": 0 },
			{ "Name": "CargoBay", "ShieldCapacity": 0, "ShieldRegenPerSec": 0, "ShieldRegenDelaySec": 0, "EffectType": "貨物容量", "EffectValue": 50, "EffectRange": 0, "CooldownSec": 0, "EffectDurationSec": 0 }
		])");
		T.Loadouts = TEXT("[ { \"Name\": \"Big\", \"Entries\": [")
			+ EntryRow(TEXT("Weapon"), TEXT("LL"), 2, 0) + TEXT(",")
			+ EntryRow(TEXT("Weapon"), TEXT("LM"), 6, 160) + TEXT(",")
			+ EntryRow(TEXT("Weapon"), TEXT("DD"), 4, 0) + TEXT(",")
			+ EntryRow(TEXT("Equipment"), TEXT("ShieldM"), 2, 0) + TEXT(",")
			+ EntryRow(TEXT("Equipment"), TEXT("CargoBay"), 1, 0, true)
			+ TEXT("] }, { \"Name\": \"Small\", \"Entries\": [")
			+ EntryRow(TEXT("Weapon"), TEXT("LM"), 12, 0, true, true) + TEXT(",")
			+ EntryRow(TEXT("Weapon"), TEXT("LM"), 4, 0, false, false, true)
			+ TEXT("] } ]");
		T.Constants = TEXT(R"({ "LargeShipThreshold": 72, "VisualScaleBaseLength": 15, "TractorTowSpeedMultiplier": 0.5, "TractorOverweightSpeedMultiplier": 0.5 })");
		return T;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecCombatStatsTest, "Homecoming.Sim.Spec.ParseCombatStats", SpecTestFlags)
bool FSpecCombatStatsTest::RunTest(const FString& Parameters)
{
	FSimSpecTable Table;
	TArray<FString> Errors;
	const bool bOk = HomecomingSpec::ParseSpecTable(MakeSmallTexts(), Table, Errors);
	for (const FString& E : Errors) { AddError(E); }
	if (!TestTrue(TEXT("解析成功"), bOk))
	{
		return false;
	}

	// 武器數值
	const FSimWeaponSpec& LL = Table.Weapons[Table.FindWeaponIndex(TEXT("LL"))];
	const FSimWeaponSpec& LM = Table.Weapons[Table.FindWeaponIndex(TEXT("LM"))];
	const FSimWeaponSpec& DD = Table.Weapons[Table.FindWeaponIndex(TEXT("DD"))];
	TestTrue(TEXT("LL 是能量武器"), LL.AmmoType == ESimAmmoType::Energy);
	TestTrue(TEXT("LM 是實體、可被攔截"), LM.AmmoType == ESimAmmoType::Kinetic && LM.bInterceptable);
	TestTrue(TEXT("LM 類別 = 追蹤導彈、耐久 1"), LM.Category == ESimWeaponCategory::HomingMissile && LM.HitPoints == FFix::One());
	TestTrue(TEXT("DD 類別 = 點防"), DD.Category == ESimWeaponCategory::PointDefense);
	TestEqual(TEXT("冷卻 0.5 秒 = 10 tick"), LL.CooldownTicks, 10);
	TestEqual(TEXT("冷卻 4 秒 = 80 tick"), LM.CooldownTicks, 80);
	TestEqual(TEXT("冷卻 0.2 秒 = 4 tick"), DD.CooldownTicks, 4);
	TestEqual(TEXT("點防命中率（魚雷）0.9"), DD.PDHitChanceVsTorpedo.Raw, FFix::FromDoubleAtLoad(0.9).Raw);
	TestEqual(TEXT("對大型艦倍率 1.5"), LL.LargeShipMultiplier.Raw, FFix::FromRatio(3, 2).Raw);

	// 大型艦、護盾
	const FSimShipSpec* Big = Table.FindShip(TEXT("Big"));
	const FSimShipSpec* Small = Table.FindShip(TEXT("Small"));
	TestTrue(TEXT("可用空間 72 ≥ 門檻 72 → 大型艦"), Big->bLargeShip);
	TestFalse(TEXT("可用空間 4 → 不是大型艦"), Small->bLargeShip);
	TestEqual(TEXT("護盾 = 2 × 500"), Big->ShieldMax.Raw, FFix::FromInt(1000).Raw);
	TestEqual(TEXT("護盾回復 = 2 × 3／秒"), Big->ShieldRegenPerSec.Raw, FFix::FromInt(6).Raw);
	TestEqual(TEXT("受擊後停止回復 3 秒 = 60 tick"), Big->ShieldRegenDelayTicks, 60);
	TestEqual(TEXT("沒有護盾裝備 → 護盾 0"), Small->ShieldMax.Raw, int64(0));
	TestEqual(TEXT("裝備數量（含選配貨艙）"), Big->Equipment.Num(), 2);

	// 彈藥規則
	if (TestEqual(TEXT("Big 有 3 組武器"), Big->Weapons.Num(), 3) && TestEqual(TEXT("Small 有 2 組武器"), Small->Weapons.Num(), 2))
	{
		TestEqual(TEXT("能量武器 → 彈藥無限"), Big->Weapons[0].AmmoCapacity, SimUnlimitedAmmo);
		TestEqual(TEXT("N(M) = 6(160) → 166 發"), Big->Weapons[1].AmmoCapacity, 166);
		TestEqual(TEXT("點防沒有庫存資料 → 暫定無限"), Big->Weapons[2].AmmoCapacity, SimUnlimitedAmmo);
		TestEqual(TEXT("+12(外掛) → 12 發"), Small->Weapons[0].AmmoCapacity, 12);
		TestTrue(TEXT("+12(外掛) 標記為選配、外掛"), Small->Weapons[0].bOptional && Small->Weapons[0].bExternal);
		TestEqual(TEXT("4(可生產) → 無限"), Small->Weapons[1].AmmoCapacity, SimUnlimitedAmmo);
		TestEqual(TEXT("發射單元數 6"), Big->Weapons[1].Count, 6);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecWeaponEffectsTest, "Homecoming.Sim.Spec.ParseWeaponEffects", SpecTestFlags)
bool FSpecWeaponEffectsTest::RunTest(const FString& Parameters)
{
	// 「癱瘓…」→ Disable，持續 10 秒 = 200 tick、免疫 15 秒 = 300 tick、大型艦倍率 0.5
	HomecomingSpec::FSpecJsonTexts T = MakeSmallTexts();
	T.Weapons = TEXT("[") + WeaponRow(TEXT("LL"), TEXT("Energy"), 2, 0.5, false) + TEXT(",")
		+ WeaponRow(TEXT("LM"), TEXT("Kinetic"), 5, 4, true) + TEXT(",")
		+ WeaponRow(TEXT("DD"), TEXT("Kinetic"), 3, 0.2, false, 0.6, 0.9) + TEXT(",")
		+ WeaponRow(TEXT("HH"), TEXT("Energy"), 0, 30, false, 0, 0, TEXT("癱瘓：護盾歸零並失效"), 10, 0.5, 15) + TEXT("]");
	FSimSpecTable Table;
	TArray<FString> Errors;
	const bool bOk = HomecomingSpec::ParseSpecTable(T, Table, Errors);
	for (const FString& E : Errors) { AddError(E); }
	if (!TestTrue(TEXT("解析成功"), bOk))
	{
		return false;
	}
	const FSimWeaponSpec& HH = Table.Weapons[Table.FindWeaponIndex(TEXT("HH"))];
	TestTrue(TEXT("「癱瘓…」→ Disable"), HH.Effect == ESimWeaponEffect::Disable);
	TestEqual(TEXT("持續 10 秒 = 200 tick"), HH.EffectDurationTicks, 200);
	TestEqual(TEXT("免疫 15 秒 = 300 tick"), HH.ImmunityAfterTicks, 300);
	TestEqual(TEXT("大型艦持續倍率 0.5"), HH.LargeShipDurationMultiplier.Raw, FFix::FromRatio(1, 2).Raw);
	TestTrue(TEXT("沒有特殊效果 → None"), Table.Weapons[Table.FindWeaponIndex(TEXT("LL"))].Effect == ESimWeaponEffect::None);

	// 未知的特殊效果 → 錯誤（避免 Excel 新增效果後模擬默默忽略）
	T.Weapons = TEXT("[") + WeaponRow(TEXT("LL"), TEXT("Energy"), 2, 0.5, false, 0, 0, TEXT("隱形")) + TEXT("]");
	TArray<FString> Errors2;
	TestFalse(TEXT("未知的特殊效果 → 解析失敗"), HomecomingSpec::ParseSpecTable(T, Table, Errors2));
	TestTrue(TEXT("錯誤訊息提到特殊效果"), Errors2.Num() > 0 && Errors2[0].Contains(TEXT("特殊效果")));

	// 類別錯誤、可攔截但耐久 0 → 錯誤
	T.Weapons = TEXT("[") + WeaponRow(TEXT("LL"), TEXT("Energy"), 2, 0.5, false).Replace(TEXT("\"DirectFire\""), TEXT("\"Laser\"")) + TEXT(",")
		+ WeaponRow(TEXT("LM"), TEXT("Kinetic"), 5, 4, true).Replace(TEXT("\"HitPoints\": 1"), TEXT("\"HitPoints\": 0")) + TEXT(",")
		+ WeaponRow(TEXT("DD"), TEXT("Kinetic"), 3, 0.2, true).Replace(TEXT("\"HomingMissile\""), TEXT("\"PointDefense\"")) + TEXT("]");
	TArray<FString> Errors3;
	TestFalse(TEXT("類別／耐久錯誤 → 解析失敗"), HomecomingSpec::ParseSpecTable(T, Table, Errors3));
	TestEqual(TEXT("未知類別、耐久 0、可攔截與類別不一致：三個錯誤"), Errors3.Num(), 3);
	for (const FString& E : Errors3) { AddInfo(E); }
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecEquipmentEffectsTest, "Homecoming.Sim.Spec.ParseEquipmentEffects", SpecTestFlags)
bool FSpecEquipmentEffectsTest::RunTest(const FString& Parameters)
{
	auto Row = [](const TCHAR* Name, const TCHAR* Type, double Value, double Range, double Cooldown, double Duration)
	{
		return FString::Printf(TEXT(R"({ "Name": "%s", "ShieldCapacity": 0, "ShieldRegenPerSec": 0, "ShieldRegenDelaySec": 0, "EffectType": "%s", "EffectValue": %g, "EffectRange": %g, "CooldownSec": %g, "EffectDurationSec": %g })"),
			Name, Type, Value, Range, Cooldown, Duration);
	};
	HomecomingSpec::FSpecJsonTexts T = MakeSmallTexts();
	T.Equipment = TEXT("[") + Row(TEXT("ShieldM"), TEXT("護盾"), 500, 0, 0, 0).Replace(TEXT("\"ShieldCapacity\": 0, \"ShieldRegenPerSec\": 0, \"ShieldRegenDelaySec\": 0"),
		TEXT("\"ShieldCapacity\": 500, \"ShieldRegenPerSec\": 3, \"ShieldRegenDelaySec\": 3")) + TEXT(",")
		+ Row(TEXT("CargoBay"), TEXT("貨物容量"), 50, 0, 0, 0) + TEXT(",")
		+ Row(TEXT("Decoy"), TEXT("導彈規避"), 0.25, 0, 20, 10) + TEXT(",")
		+ Row(TEXT("Tractor"), TEXT("牽引"), 40, 400, 10, 0) + TEXT(",")
		+ Row(TEXT("Jammer"), TEXT("電子干擾"), 0.3, 1000, 0, 0) + TEXT("]");
	T.Loadouts = T.Loadouts.Replace(TEXT("] }, { \"Name\": \"Small\""), *(TEXT(",") + EntryRow(TEXT("Equipment"), TEXT("Tractor"), 1, 0, true) + TEXT(",")
		+ EntryRow(TEXT("Equipment"), TEXT("Jammer"), 1, 0) + TEXT("] }, { \"Name\": \"Small\"")));
	FSimSpecTable Table;
	TArray<FString> Errors;
	const bool bOk = HomecomingSpec::ParseSpecTable(T, Table, Errors);
	for (const FString& E : Errors) { AddError(E); }
	if (!TestTrue(TEXT("解析成功"), bOk))
	{
		return false;
	}
	const FSimEquipmentSpec& Decoy = Table.Equipment[Table.FindEquipmentIndex(TEXT("Decoy"))];
	const FSimEquipmentSpec& Tractor = Table.Equipment[Table.FindEquipmentIndex(TEXT("Tractor"))];
	const FSimEquipmentSpec& Jammer = Table.Equipment[Table.FindEquipmentIndex(TEXT("Jammer"))];
	TestTrue(TEXT("「導彈規避」→ 誘餌：0.25、冷卻 400 tick、持續 200 tick"), Decoy.Effect == ESimEquipmentEffect::Decoy
		&& Decoy.EffectValue == FFix::FromDoubleAtLoad(0.25) && Decoy.CooldownTicks == 400 && Decoy.EffectDurationTicks == 200);
	TestTrue(TEXT("「牽引」→ 牽引光束：射程 400、可拖行體積 40、冷卻 200 tick"), Tractor.Effect == ESimEquipmentEffect::Tractor
		&& Tractor.EffectRange == FFix::FromInt(400) && Tractor.EffectValue == FFix::FromInt(40) && Tractor.CooldownTicks == 200);
	TestTrue(TEXT("「電子干擾」→ 干擾器：半徑 1000、機率 0.3"), Jammer.Effect == ESimEquipmentEffect::Jammer
		&& Jammer.EffectRange == FFix::FromInt(1000) && Jammer.EffectValue == FFix::FromDoubleAtLoad(0.3));
	TestTrue(TEXT("其他效果類型 → None"), Table.Equipment[Table.FindEquipmentIndex(TEXT("CargoBay"))].Effect == ESimEquipmentEffect::None);
	TestEqual(TEXT("牽引倍率 0.5"), Table.TractorTowSpeedMultiplier.Raw, FFix::FromRatio(1, 2).Raw);
	TestEqual(TEXT("船體體積 10"), Table.FindShip(TEXT("Big"))->HullVolume.Raw, FFix::FromInt(10).Raw);

	// 加入世界後，船帶有裝備效果
	FSimWorld World;
	World.SetSpecTable(Table);
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), *Table.FindShip(TEXT("Big")));
	const FSimShip* Ship = World.FindShip(Id);
	TestTrue(TEXT("Big 有牽引光束與干擾器、沒有誘餌"), Ship->TractorRange == FFix::FromInt(400) && Ship->TractorMaxHullVolume == FFix::FromInt(40)
		&& Ship->JammerRange == FFix::FromInt(1000) && Ship->DecoyChance.Raw == 0);

	// 數值不合理 → 錯誤：干擾器沒有半徑、誘餌機率 > 1、牽引沒有射程
	T.Equipment = TEXT("[") + Row(TEXT("ShieldM"), TEXT("護盾"), 500, 0, 0, 0) + TEXT(",") + Row(TEXT("CargoBay"), TEXT("貨物容量"), 50, 0, 0, 0) + TEXT(",")
		+ Row(TEXT("Jammer"), TEXT("電子干擾"), 0.3, 0, 0, 0) + TEXT(",") + Row(TEXT("Decoy"), TEXT("導彈規避"), 2, 0, 20, 10) + TEXT(",")
		+ Row(TEXT("Tractor"), TEXT("牽引"), 40, 0, 10, 0) + TEXT("]");
	T.Loadouts = MakeSmallTexts().Loadouts;
	TArray<FString> Errors2;
	TestFalse(TEXT("數值不合理 → 解析失敗"), HomecomingSpec::ParseSpecTable(T, Table, Errors2));
	TestEqual(TEXT("三個錯誤"), Errors2.Num(), 3);
	for (const FString& E : Errors2) { AddInfo(E); }
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecLoadoutErrorsTest, "Homecoming.Sim.Spec.ParseLoadoutErrors", SpecTestFlags)
bool FSpecLoadoutErrorsTest::RunTest(const FString& Parameters)
{
	// 四個問題：配置表的船不存在、武器不存在、數量為負、ItemType 錯誤 → 一次全部列出，且不交出資料
	HomecomingSpec::FSpecJsonTexts T = MakeSmallTexts();
	T.Loadouts = TEXT("[ { \"Name\": \"Ghost\", \"Entries\": [] }, { \"Name\": \"Big\", \"Entries\": [")
		+ EntryRow(TEXT("Weapon"), TEXT("XX"), 1, 0) + TEXT(",")
		+ EntryRow(TEXT("Weapon"), TEXT("LL"), -2, 0) + TEXT(",")
		+ EntryRow(TEXT("Engine"), TEXT("LL"), 1, 0)
		+ TEXT("] } ]");
	FSimSpecTable Table;
	TArray<FString> Errors;
	TestFalse(TEXT("有錯誤時回傳 false"), HomecomingSpec::ParseSpecTable(T, Table, Errors));
	TestEqual(TEXT("四個問題全部列出"), Errors.Num(), 4);
	TestEqual(TEXT("有錯誤時不交出資料"), Table.Ships.Num(), 0);
	for (const FString& E : Errors) { AddInfo(E); }
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecLoadShipsJsonTest, "Homecoming.Sim.Spec.LoadShipsJson", SpecTestFlags)
bool FSpecLoadShipsJsonTest::RunTest(const FString& Parameters)
{
	const FString Dir = HomecomingSpec::DefaultSpecDir();
	FSimSpecTable Table;
	TArray<FString> Errors;
	const bool bLoaded = HomecomingSpec::LoadSpecTable(Dir, Table, Errors);
	for (const FString& E : Errors) { AddError(E); }
	if (!TestTrue(FString::Printf(TEXT("讀取 %s"), *Dir), bLoaded))
	{
		return false;
	}

	// 與匯出工具產生的 Golden.json 交叉比對：船艦數量與程式ID要完全一致（不寫死 18 艘，Excel 增減船艦時不用改測試）
	const TSharedPtr<FJsonObject> Golden = LoadJsonObject(FPaths::Combine(Dir, TEXT("Golden.json")));
	const TSharedPtr<FJsonObject>* GoldenShips = nullptr;
	if (!TestTrue(TEXT("Golden.json 有 Ships"), Golden.IsValid() && Golden->TryGetObjectField(TEXT("Ships"), GoldenShips)))
	{
		return false;
	}
	TestEqual(TEXT("船艦數量與 Golden.json 一致"), Table.Ships.Num(), (*GoldenShips)->Values.Num());
	int32 LargeCount = 0, ArmedCount = 0;
	for (const FSimShipSpec& S : Table.Ships)
	{
		const TSharedPtr<FJsonObject>* G = nullptr;
		if (!TestTrue(FString::Printf(TEXT("%s 存在於 Golden.json"), *S.Id), (*GoldenShips)->TryGetObjectField(S.Id, G)))
		{
			continue;
		}
		// 護盾與匯出工具（rules.py，已和 Excel 公式逐艦比對）的結果一致，容許 1 raw
		double GoldenShield = -1, GoldenRegen = -1;
		(*G)->TryGetNumberField(TEXT("ShieldMax"), GoldenShield);
		(*G)->TryGetNumberField(TEXT("ShieldRegenPerSec"), GoldenRegen);
		TestTrue(FString::Printf(TEXT("%s 護盾 %.1f 與 Golden.json %.1f 一致"), *S.Id, S.ShieldMax.ToDoubleForDisplay(), GoldenShield),
			FMath::Abs(S.ShieldMax.Raw - FFix::FromDoubleAtLoad(GoldenShield).Raw) <= 1);
		TestTrue(FString::Printf(TEXT("%s 護盾回復 %.2f 與 Golden.json %.2f 一致"), *S.Id, S.ShieldRegenPerSec.ToDoubleForDisplay(), GoldenRegen),
			FMath::Abs(S.ShieldRegenPerSec.Raw - FFix::FromDoubleAtLoad(GoldenRegen).Raw) <= 1);
		TestEqual(FString::Printf(TEXT("%s 大型艦判定 = 可用空間 ≥ 門檻"), *S.Id), S.bLargeShip, S.Space >= Table.LargeShipThreshold);
		TestTrue(FString::Printf(TEXT("%s 有護盾就有回復延遲"), *S.Id), S.ShieldMax.Raw == 0 || S.ShieldRegenDelayTicks > 0);
		for (const FSimWeaponMount& M : S.Weapons)
		{
			TestTrue(FString::Printf(TEXT("%s 的武器索引有效"), *S.Id), Table.Weapons.IsValidIndex(M.WeaponIndex));
		}
		LargeCount += S.bLargeShip ? 1 : 0;
		ArmedCount += S.Weapons.Num() > 0 ? 1 : 0;
	}
	TestTrue(TEXT("資料中同時有大型艦與非大型艦"), LargeCount > 0 && LargeCount < Table.Ships.Num());
	int32 DisableWeapons = 0;
	for (const FSimWeaponSpec& W : Table.Weapons)
	{
		if (W.Effect == ESimWeaponEffect::Disable)
		{
			++DisableWeapons;
			TestTrue(FString::Printf(TEXT("癱瘓武器 %s 有持續時間與範圍"), *W.Id), W.EffectDurationTicks > 0 && W.DamageRadius.Raw > 0);
		}
	}
	TestTrue(TEXT("資料中有癱瘓武器（電磁脈衝炮）"), DisableWeapons > 0);
	int32 Torpedoes = 0, Interceptable = 0;
	for (const FSimWeaponSpec& W : Table.Weapons)
	{
		Torpedoes += W.Category == ESimWeaponCategory::Torpedo ? 1 : 0;
		if (W.bInterceptable)
		{
			++Interceptable;
			TestTrue(FString::Printf(TEXT("可攔截武器 %s 有耐久"), *W.Id), W.HitPoints.Raw > 0);
		}
	}
	TestTrue(TEXT("資料中有魚雷與可攔截武器"), Torpedoes > 0 && Interceptable > Torpedoes);
	// 3.4 裝備：誘餌、牽引光束、干擾器都有對應，且數值齊全
	for (const ESimEquipmentEffect Effect : { ESimEquipmentEffect::Decoy, ESimEquipmentEffect::Tractor, ESimEquipmentEffect::Jammer })
	{
		const FSimEquipmentSpec* E = Table.Equipment.FindByPredicate([Effect](const FSimEquipmentSpec& X) { return X.Effect == Effect; });
		if (TestNotNull(FString::Printf(TEXT("資料中有效果類型 %d 的裝備"), static_cast<int32>(Effect)), E))
		{
			TestTrue(FString::Printf(TEXT("%s 有效果值"), *E->Id), E->EffectValue.Raw > 0);
			TestTrue(FString::Printf(TEXT("%s 的範圍／持續時間齊全"), *E->Id),
				Effect == ESimEquipmentEffect::Decoy ? E->EffectDurationTicks > 0 : E->EffectRange.Raw > 0);
		}
	}
	TestTrue(TEXT("牽引倍率已讀取（0～1）"), Table.TractorTowSpeedMultiplier.Raw > 0 && Table.TractorTowSpeedMultiplier <= FFix::One()
		&& Table.TractorOverweightSpeedMultiplier.Raw > 0 && Table.TractorOverweightSpeedMultiplier <= FFix::One());
	AddInfo(FString::Printf(TEXT("武器 %d 種、裝備 %d 種；大型艦 %d 艘、有武器 %d 艘；大型艦門檻 %.0f"),
		Table.Weapons.Num(), Table.Equipment.Num(), LargeCount, ArmedCount, Table.LargeShipThreshold.ToDoubleForDisplay()));

	// Constants.json 指定的基準船（視覺長度的參考）必須存在
	const TSharedPtr<FJsonObject> Constants = LoadJsonObject(FPaths::Combine(Dir, TEXT("Constants.json")));
	FString RefShip;
	if (TestTrue(TEXT("Constants.json 有 VisualScaleReferenceShip"), Constants.IsValid() && Constants->TryGetStringField(TEXT("VisualScaleReferenceShip"), RefShip)))
	{
		TestNotNull(FString::Printf(TEXT("基準船 %s 存在"), *RefShip), Table.FindShip(RefShip));
	}

	int32 Mobile = 0;
	for (const FSimShipSpec& S : Table.Ships)
	{
		Mobile += S.CanMove() ? 1 : 0;
	}
	AddInfo(FString::Printf(TEXT("載入 %d 種船艦（可自行移動 %d 種）"), Table.Ships.Num(), Mobile));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecEveryShipArrivesTest, "Homecoming.Sim.Spec.EveryShipArrives", SpecTestFlags)
bool FSpecEveryShipArrivesTest::RunTest(const FString& Parameters)
{
	FSimSpecTable Table;
	TArray<FString> Errors;
	if (!HomecomingSpec::LoadSpecTable(HomecomingSpec::DefaultSpecDir(), Table, Errors))
	{
		for (const FString& E : Errors) { AddError(E); }
		return false;
	}

	// 每種船各一艘（同一隊，不會交戰），從原點出發，同時前往約 970 公尺外的同一點
	FSimWorld World;
	World.SetSpecTable(Table);
	TArray<int32> Ids;
	for (const FSimShipSpec& S : Table.Ships)
	{
		Ids.Add(World.AddShip(0, FFixVec3::Zero(), S));
	}
	const FFixVec3 Target = FFixVec3::FromInt(600, 300, -700);
	TArray<FSimCommand> Cmds;
	for (const int32 Id : Ids)
	{
		Cmds.Add(FSimCommand::MoveTo(0, Id, Target));
	}
	World.Step(Cmds);

	const int32 N = Table.Ships.Num();
	TArray<FFix> MaxSeenSpeed;
	MaxSeenSpeed.SetNum(N);
	TArray<int64> ArriveTick;
	ArriveTick.Init(-1, N);

	constexpr int32 MaxTicks = FSimWorld::TicksPerSecond * 3600; // 最多 1 小時（最慢的母艦約 8 分鐘）
	for (int32 t = 0; t < MaxTicks; ++t)
	{
		bool bAnyMoving = false;
		for (int32 i = 0; i < N; ++i)
		{
			const FSimShip* Ship = World.FindShip(Ids[i]);
			MaxSeenSpeed[i] = FFix::Max(MaxSeenSpeed[i], Ship->Velocity.Length());
			if (Ship->bHasMoveTarget) { bAnyMoving = true; }
			else if (ArriveTick[i] < 0) { ArriveTick[i] = World.GetTick(); }
		}
		if (!bAnyMoving)
		{
			break;
		}
		World.Step({});
	}

	int32 SlowestIndex = INDEX_NONE;
	for (int32 i = 0; i < N; ++i)
	{
		const FSimShipSpec& Spec = Table.Ships[i];
		const FSimShip* Ship = World.FindShip(Ids[i]);
		if (!Spec.CanMove())
		{
			// 加速度 0：MoveTo 被忽略，留在原地
			TestTrue(FString::Printf(TEXT("%s（無法自行移動）忽略 MoveTo、留在原地"), *Spec.Id), !Ship->bHasMoveTarget && Ship->Position.IsZero() && Ship->Velocity.IsZero());
			continue;
		}
		TestFalse(FString::Printf(TEXT("%s 在 1 小時內到達"), *Spec.Id), Ship->bHasMoveTarget);
		TestTrue(FString::Printf(TEXT("%s 精確停在目標點"), *Spec.Id), Ship->Position == Target);
		TestTrue(FString::Printf(TEXT("%s 停止後速度為 0"), *Spec.Id), Ship->Velocity.IsZero());
		// 沒有衝過頭再掉頭：到達時船頭仍大致朝向出發點→目標的方向（夾角 < 約 11°）
		const FFix ArriveAlign = Ship->Forward.Dot(Target.Normalized());
		TestTrue(FString::Printf(TEXT("%s 到達時船頭朝向目標（cos = %.4f，沒有衝過頭掉頭）"), *Spec.Id, ArriveAlign.ToDoubleForDisplay()),
			ArriveAlign >= FFix::FromRatio(98, 100));
		TestTrue(FString::Printf(TEXT("%s 速度不超過 Excel 上限 %.3f（容許 1/1000）"), *Spec.Id, Spec.MaxSpeed.ToDoubleForDisplay()),
			MaxSeenSpeed[i] <= Spec.MaxSpeed + FFix::FromRatio(1, 1000));
		if (SlowestIndex == INDEX_NONE || ArriveTick[i] > ArriveTick[SlowestIndex])
		{
			SlowestIndex = i;
		}
	}
	if (SlowestIndex != INDEX_NONE)
	{
		AddInfo(FString::Printf(TEXT("最慢到達：%s，tick=%lld（%.1f 秒）"), *Table.Ships[SlowestIndex].Id, ArriveTick[SlowestIndex], ArriveTick[SlowestIndex] / double(FSimWorld::TicksPerSecond)));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSpecFleetBattleTest, "Homecoming.Sim.Spec.FleetBattle", SpecTestFlags)
bool FSpecFleetBattleTest::RunTest(const FString& Parameters)
{
	// 用 Excel 真實數值打一場：驅逐艦 ×2 vs 護衛艦 ×4，相距 1000 公尺、互相朝對方前進。
	// 檢查：戰鬥會分出勝負、兩次執行結果完全相同。（3.2 只有直射武器；導彈、魚雷在 3.3 加入）
	FSimSpecTable Table;
	TArray<FString> Errors;
	if (!HomecomingSpec::LoadSpecTable(HomecomingSpec::DefaultSpecDir(), Table, Errors))
	{
		for (const FString& E : Errors) { AddError(E); }
		return false;
	}
	const FSimShipSpec* Destroyer = Table.FindShip(TEXT("Destroyer"));
	const FSimShipSpec* Escort = Table.FindShip(TEXT("Escort"));
	if (!TestNotNull(TEXT("有 Destroyer"), Destroyer) || !TestNotNull(TEXT("有 Escort"), Escort))
	{
		return false;
	}

	struct FResult { int64 EndTick = -1; int32 Team0 = 0; int32 Team1 = 0; uint64 Checksum = 0; };
	auto Fight = [&]()
	{
		FSimWorld World;
		World.SetSpecTable(Table);
		World.SetMatchSeed(7);
		TArray<int32> Ids;
		for (int32 i = 0; i < 2; ++i) { Ids.Add(World.AddShip(0, FFixVec3::FromInt(0, i * 100, 0), *Destroyer, FFixVec3::UnitX())); }
		for (int32 i = 0; i < 4; ++i) { Ids.Add(World.AddShip(1, FFixVec3::FromInt(1000, i * 60, 0), *Escort, FFixVec3::FromInt(-1, 0, 0))); }
		TArray<FSimCommand> Cmds;
		for (const int32 Id : Ids) { Cmds.Add(FSimCommand::MoveTo(Id <= 2 ? 0 : 1, Id, FFixVec3::FromInt(500, 100, 0))); }
		World.Step(Cmds, 1);

		FResult R;
		for (int32 t = 0; t < FSimWorld::TicksPerSecond * 600; ++t) // 最多 10 分鐘
		{
			R.Team0 = R.Team1 = 0;
			for (const FSimShip& S : World.GetShips()) { (S.Team == 0 ? R.Team0 : R.Team1)++; }
			if (R.Team0 == 0 || R.Team1 == 0) { R.EndTick = World.GetTick(); break; }
			World.Step({}, static_cast<uint64>(t));
		}
		R.Checksum = World.Checksum();
		return R;
	};
	const FResult A = Fight();
	const FResult B = Fight();
	TestTrue(TEXT("10 分鐘內分出勝負"), A.EndTick >= 0);
	TestTrue(TEXT("兩次執行結果完全相同"), A.EndTick == B.EndTick && A.Checksum == B.Checksum);
	AddInfo(FString::Printf(TEXT("驅逐 ×2 vs 護衛 ×4：%.1f 秒結束，剩下 驅逐 %d 艘、護衛 %d 艘"),
		A.EndTick / double(FSimWorld::TicksPerSecond), A.Team0, A.Team1));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
