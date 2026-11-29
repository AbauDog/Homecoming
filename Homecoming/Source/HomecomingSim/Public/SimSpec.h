// 模擬用的規格資料：遊戲層讀取 Data/Spec/*.json 後，轉成定點數交給模擬。
//
// 模擬核心只依賴 Core：不讀檔、不解析 JSON、不接觸浮點。
// 浮點 → 定點的轉換只在載入時（FFix::FromDoubleAtLoad）發生一次，
// 之後模擬全程只用這裡的定點數值。
#pragma once

#include "SimFixed.h"

/** 彈藥類型（Weapons.json 的 AmmoType）。 */
enum class ESimAmmoType : uint8
{
	Energy,   // 能量：先打護盾（護盾只擋能量武器）
	Kinetic,  // 實體：不受護盾影響，直接打裝甲
	Unit,     // 單位：本身是一艘船（例：防禦衛星 DP），不直接造成傷害
};

/** 武器的特殊效果（Weapons.json 的 SpecialEffect）。 */
enum class ESimWeaponEffect : uint8
{
	None,
	Disable,  // 癱瘓（電磁脈衝炮）：範圍內敵我不分，護盾歸零並失效、能量武器與能量設備停止
};

/**
 * 武器類別（Weapons.json 的 Category，對應 Excel 武器明細「類別」）。
 * 用來區分導彈與魚雷（點防命中率、干擾器、誘餌的效果不同）。兼任點防由點防命中率決定，與類別無關。
 */
enum class ESimWeaponCategory : uint8
{
	DirectFire,       // 直射（雷射、電磁軌炮）
	HomingMissile,    // 追蹤導彈：受干擾器影響；誘餌全效
	AntiShipMissile,  // 反艦導彈：受干擾器影響；誘餌效果減半
	Torpedo,          // 魚雷：不受干擾器影響；誘餌效果減半
	PointDefense,     // 點防（只打導彈／魚雷）
	AreaControl,      // 範圍控制（電磁脈衝炮）
	Unit,             // 單位（防禦衛星）
};

/** 一種武器的規格。 */
struct FSimWeaponSpec
{
	FString Id;                     // 程式ID（例：LL）
	FString DisplayName;            // 顯示名稱（例：輕雷射LL；表現層用，不影響模擬）
	ESimWeaponCategory Category = ESimWeaponCategory::DirectFire;
	FFix HitPoints;                 // 耐久：導彈／魚雷被點防命中時扣除（點防傷害），≤ 0 即被擊毀；不可攔截的武器為 0
	ESimAmmoType AmmoType = ESimAmmoType::Energy;
	FFix Damage;
	FFix DamageRadius;              // 公尺（範圍傷害半徑）
	FFix Range;                     // 公尺
	FFix ProjectileSpeed;           // 公尺/秒
	int32 CooldownTicks = 1;        // 冷卻（秒 × 20，四捨五入，至少 1）
	bool bInterceptable = false;    // 可被點防攔截（導彈、魚雷）
	FFix LargeShipMultiplier = FFix::One();  // 對大型艦倍率
	FFix ShieldMultiplier = FFix::One();     // 對護盾倍率（只對能量武器有意義）
	FFix ArmorMultiplier = FFix::One();      // 對裝甲倍率
	FFix PDHitChanceVsMissile;      // 作為點防時，每發命中導彈的機率（0～1）
	FFix PDHitChanceVsTorpedo;      // 作為點防時，每發命中魚雷的機率（0～1）
	ESimWeaponEffect Effect = ESimWeaponEffect::None;
	int32 EffectDurationTicks = 0;  // 效果持續（秒 × 20）
	FFix LargeShipDurationMultiplier = FFix::One(); // 大型艦的持續時間倍率
	int32 ImmunityAfterTicks = 0;   // 效果解除後免疫（秒 × 20）
};

/** 裝備在戰鬥中的效果（Equipment.json 的 EffectType；護盾另由 ShieldCapacity 處理）。 */
enum class ESimEquipmentEffect : uint8
{
	None,     // 戰鬥中沒有作用（或尚未實作：感應器、推進、維修、貨艙、躍遷…）
	Decoy,    // 誘餌投放器（「導彈規避」）：有敵方導彈／魚雷來襲時自動釋放
	Tractor,  // 牽引光束（「牽引」）：能量設備，受電磁脈衝影響
	Jammer,   // 干擾器（「電子干擾」）：持續開啟的能量設備，受電磁脈衝影響
};

/** 一種裝備的規格。 */
struct FSimEquipmentSpec
{
	FString Id;                     // 程式ID（例：ShieldM）
	FFix ShieldCapacity;            // 每件提供的護盾值（非護盾裝備為 0）
	FFix ShieldRegenPerSec;         // 每件的護盾回復／秒
	int32 ShieldRegenDelayTicks = 0; // 受擊後停止回復的時間（秒 × 20）
	ESimEquipmentEffect Effect = ESimEquipmentEffect::None;
	FFix EffectValue;               // 誘餌：追蹤導彈改追誘餌的機率；牽引：可拖行的船體體積上限；干擾：導彈失去鎖定的機率
	FFix EffectRange;               // 公尺：牽引光束射程、干擾器作用半徑
	int32 CooldownTicks = 0;        // 冷卻／充能（秒 × 20）
	int32 EffectDurationTicks = 0;  // 每次效果持續（秒 × 20；誘餌）
};

/** 彈藥無限（能量武器、可生產、目前沒有庫存資料的點防）。 */
constexpr int32 SimUnlimitedAmmo = -1;

/** 船上的一組武器（Loadouts.json 的一筆）。 */
struct FSimWeaponMount
{
	int32 WeaponIndex = INDEX_NONE; // FSimSpecTable::Weapons 的索引
	int32 Count = 0;                // 發射單元數（選配以上限計）
	int32 AmmoCapacity = 0;         // 總彈藥；SimUnlimitedAmmo = 無限
	bool bOptional = false;         // +N 選配
	bool bExternal = false;         // (外掛)：一次性掛架
};

/** 船上的一組裝備。 */
struct FSimEquipmentMount
{
	int32 EquipmentIndex = INDEX_NONE; // FSimSpecTable::Equipment 的索引
	int32 Count = 0;                   // 數量（選配以上限計）
	bool bOptional = false;
};

/**
 * 一種船艦的規格。
 * 戰鬥數值目前以「滿配」計算（選配以上限計，與 Excel 製造資源、護盾的算法相同）；
 * 玩家自選配置在之後加入。
 */
struct FSimShipSpec
{
	FString Id;              // 程式ID（JSON 的 Name，例：Fighter）
	FFix MaxSpeed;           // 公尺/秒（Excel「速度」）
	FFix MaxAccel;           // 公尺/秒²（Excel「加速度」）；0 = 無法自行移動（例：防禦衛星、貨櫃）
	FFix TurnRateDegPerSec;  // 度/秒（Excel「轉向率」）：船頭每秒最多轉動的角度
	FFix Space;              // 可用空間
	FFix HullVolume;         // 船體體積（牽引光束判斷能否拖行）
	FFix Armor;              // 裝甲（耐久；歸零即擊毀）
	bool bLargeShip = false; // 大型艦：可用空間 ≥ Constants.json 的 LargeShipThreshold
	FFix ShieldMax;          // 護盾上限 = Σ 護盾裝備數量 × 每件護盾值
	FFix ShieldRegenPerSec;  // 護盾回復／秒 = Σ 數量 × 每件回復
	int32 ShieldRegenDelayTicks = 0; // 受擊後停止回復的時間（多種護盾時取最長）
	TArray<FSimWeaponMount> Weapons;
	TArray<FSimEquipmentMount> Equipment;

	bool CanMove() const { return MaxAccel.Raw > 0; }
};

/** 模擬需要的全部規格資料。 */
struct FSimSpecTable
{
	TArray<FSimShipSpec> Ships;          // 順序與 Ships.json 相同
	TArray<FSimWeaponSpec> Weapons;      // 順序與 Weapons.json 相同
	TArray<FSimEquipmentSpec> Equipment; // 順序與 Equipment.json 相同
	FFix LargeShipThreshold;             // 大型艦門檻（可用空間）
	FFix TractorTowSpeedMultiplier = FFix::One();        // 牽引拖行時，拖行者的速度倍率（Excel 0.5）
	FFix TractorOverweightSpeedMultiplier = FFix::One(); // 目標太重拖不動時，目標的速度與轉向倍率（Excel 0.5）

	/** 依程式ID尋找（區分大小寫）；找不到回傳 nullptr。 */
	const FSimShipSpec* FindShip(const FString& Id) const
	{
		return Ships.FindByPredicate([&Id](const FSimShipSpec& S) { return S.Id.Equals(Id, ESearchCase::CaseSensitive); });
	}
	int32 FindWeaponIndex(const FString& Id) const
	{
		return Weapons.IndexOfByPredicate([&Id](const FSimWeaponSpec& W) { return W.Id.Equals(Id, ESearchCase::CaseSensitive); });
	}
	int32 FindEquipmentIndex(const FString& Id) const
	{
		return Equipment.IndexOfByPredicate([&Id](const FSimEquipmentSpec& E) { return E.Id.Equals(Id, ESearchCase::CaseSensitive); });
	}
};

namespace SimSpecUtil
{
	/** 秒 → tick（× 20，四捨五入）；純整數運算。 */
	inline int32 SecondsToTicks(FFix Seconds)
	{
		const int64 Raw = Seconds.Raw * 20; // FSimWorld::TicksPerSecond（此檔不依賴 SimWorld.h）
		return static_cast<int32>((Raw + FFix::OneRaw / 2) >> FFix::FracBits);
	}
}
