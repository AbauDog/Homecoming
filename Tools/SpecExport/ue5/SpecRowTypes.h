// 規格資料表的列結構：對應 Tools/SpecExport 匯出的 JSON（Data/Spec/*.json）。
// 放到 UE5 模組的 Public/Spec/ 下；在編輯器以 DataTable 匯入 JSON 時選擇對應的 Row Struct：
//   Ships.json → FShipSpecRow、Weapons.json → FWeaponSpecRow、
//   Equipment.json → FEquipmentSpecRow、Loadouts.json → FShipLoadoutRow
// Constants.json、Golden.json 不是 DataTable（單一物件），由程式直接讀取。
//
// 注意：這裡的 double 只是「編輯期資料」。模擬核心（第 2 步）載入時要轉成定點數，
// 戰鬥模擬中不得直接使用浮點（GDD §15.1 確定性要求）。
// 欄位名稱必須與 JSON 鍵完全一致；改名時要同步修改 reader.py / spec_export.py。
#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "SpecRowTypes.generated.h"

UENUM(BlueprintType)
enum class EAmmoType : uint8
{
	Energy,   // 能量：受護盾倍率影響、受電磁脈衝停火
	Kinetic,  // 實體
	Unit      // 單位（例：防禦衛星，本身是一艘船）
};

UENUM(BlueprintType)
enum class ELoadoutItemType : uint8
{
	Weapon,
	Equipment
};

USTRUCT(BlueprintType)
struct FShipSpecRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Speed = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Space = 0;              // 可用空間
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Armor = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double HullVolume = 0;         // 被搭載時佔用
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double TurnRateDegPerSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Acceleration = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double SensorRange = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 AICores = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Crew = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double BuildTimeSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString NativeEquipment;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RepairSlots = 0;
};

USTRUCT(BlueprintType)
struct FWeaponSpecRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Space = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Damage = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double DamageRadius = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Cost = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ProjectileSpeed = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) EAmmoType AmmoType = EAmmoType::Energy;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Range = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double CooldownSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double AmmoCost = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bInterceptable = false;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double LargeShipMultiplier = 1;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double PDHitChanceVsMissile = 0;   // 點防命中率（導彈）
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double PDHitChanceVsTorpedo = 0;   // 點防命中率（魚雷）
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ShieldMultiplier = 1;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ArmorMultiplier = 1;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString SpecialEffect;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double EffectDurationSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double LargeShipDurationMultiplier = 1;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ImmunityAfterSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString Category;              // 類別：DirectFire／HomingMissile／AntiShipMissile／Torpedo／PointDefense／AreaControl／Unit
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double HitPoints = 0;          // 耐久（導彈／魚雷被點防命中時扣除）
	// 非空時，單價 = 該船艦的製造資源（例：DP → DefenseSatellite）；船艦不計入自身
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FName CostFromShip;
};

USTRUCT(BlueprintType)
struct FEquipmentSpecRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString DisplayName;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Space = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double Cost = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double SpeedBonus = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString EffectType;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double EffectValue = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double CooldownSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString Description;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double EffectRange = 0;        // 效果範圍(m)：牽引光束射程、干擾器半徑
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double EffectDurationSec = 0;  // 效果持續(秒)：誘餌
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ShieldCapacity = 0;      // 護盾表（非護盾裝備為 0）
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ShieldRegenPerSec = 0;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) double ShieldRegenDelaySec = 0;
};

USTRUCT(BlueprintType)
struct FLoadoutEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) ELoadoutItemType ItemType = ELoadoutItemType::Weapon;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ItemId;
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Count = 0;        // 發射單元／數量（選配為上限）
	UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Stock = 0;        // 船內庫存 N(M) 的 M
	UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bOptional = false;   // +N
	UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bExternal = false;   // (外掛)：不佔可用空間
	UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bProducible = false; // (可生產)：庫存無限
	UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bPerParent = false;  // (視主物件)
	UPROPERTY(EditAnywhere, BlueprintReadOnly) FString Raw;            // 原始標記，除錯用

	int32 CostQuantity() const { return Count + Stock; }
	int32 SpaceQuantity() const { return (bOptional && !bExternal) ? Count : 0; }
};

USTRUCT(BlueprintType)
struct FShipLoadoutRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FLoadoutEntry> Entries;
};
