// 戰鬥規則（第 3 步）：傷害解算與「哪些武器會對船開火」。
//
// 傷害規則（2026-11-29 定案）：
// - 護盾只擋能量武器。能量武器先打護盾（傷害 × 對護盾倍率）；打穿後，
//   剩餘原始傷害（= 基礎傷害 − 護盾 ÷ 對護盾倍率）× 對裝甲倍率 扣裝甲。
// - 實體武器不受護盾影響：傷害 × 對裝甲倍率 × (1 − 裝甲輔助減免) 扣裝甲。
// - 目標是大型艦時，基礎傷害先乘以該武器的「對大型艦倍率」。
// - 任何命中都會讓護盾停止回復一段時間（ShieldRegenDelayTicks）。
// - 導彈／魚雷引爆的範圍傷害：隨距離線性減弱，且**會誤傷友軍**（含發射者自己）（2026-11-29 決定）。
#pragma once

#include "SimWorld.h"

namespace SimCombat
{
	/**
	 * 裝甲輔助減免（0～1，實體武器打裝甲時套用）。
	 * 2026-11-29 決定：先保留位置，暫定為 0。之後選定機制（重力偏折場、消融裝甲、分面裝甲…）時只改這裡，
	 * 並用批次對戰模擬器比較效果。
	 */
	inline FFix ArmorAssistReduction(const FSimShip& Target, const FSimWeaponSpec& Weapon)
	{
		return FFix::Zero();
	}

	/** 亂數鍵的用途代號（SimRandom::MakeKey 的第一個參數）。 */
	constexpr uint32 RandomPurposePointDefense = 1;

	/** 導彈的耐久：點防命中 1 發即毀（DESIGN）。 */
	inline FFix MissileHitPoints() { return FFix::One(); }
	/** 魚雷的耐久：6（DESIGN：彈鏈點防傷害 3 需 2 發、輕雷射傷害 2 需 3 發）。 */
	inline FFix TorpedoHitPoints() { return FFix::FromInt(6); }
	/** 導彈／魚雷最長飛行時間 = 射程 × 1.5 ÷ 彈速。 */
	inline FFix ProjectileLifetimeRangeFactor() { return FFix::FromRatio(3, 2); }

	/** 點防武器：有點防命中率（彈鏈點防 DD、兼任能量點防的輕雷射 LL）。射程內有敵方導彈／魚雷時優先攔截。 */
	inline bool IsPointDefenseCapable(const FSimWeaponSpec& W)
	{
		return W.Damage.Raw > 0 && (W.PDHitChanceVsMissile.Raw > 0 || W.PDHitChanceVsTorpedo.Raw > 0);
	}

	/**
	 * 直射對艦武器：有傷害、不可被攔截（導彈／魚雷另外處理）、不是單位（防禦衛星）、
	 * 不是點防專用（實體且有點防命中率，例：點防 DD 只打導彈／魚雷）。
	 * 現有資料中為輕雷射 LL、重雷射 HL、電磁軌炮 HP。
	 */
	inline bool IsDirectFireAntiShip(const FSimWeaponSpec& W)
	{
		const bool bPointDefenseOnly = W.AmmoType == ESimAmmoType::Kinetic && IsPointDefenseCapable(W);
		return W.Damage.Raw > 0 && !W.bInterceptable && W.AmmoType != ESimAmmoType::Unit && !bPointDefenseOnly;
	}

	/** 癱瘓武器（電磁脈衝炮 HH）：直射、立即命中，對目標周圍 DamageRadius 內的所有船（敵我不分）施加癱瘓。 */
	inline bool IsDisableWeapon(const FSimWeaponSpec& W)
	{
		return W.Effect == ESimWeaponEffect::Disable && W.EffectDurationTicks > 0;
	}

	/**
	 * 對一艘船施加癱瘓：免疫中無效；否則護盾歸零，癱瘓時間 = 效果持續（大型艦 × 大型艦持續倍率），
	 * 已在癱瘓中則取較長者。解除後進入免疫（見 FSimWorld::ResolveCombat 的回復階段）。
	 */
	HOMECOMINGSIM_API void ApplyDisable(FSimShip& Target, const FSimWeaponSpec& Weapon);

	/** 發射導彈／魚雷的武器：可被攔截、有傷害與彈速（追蹤導彈 LM、魚雷 HT、反艦導彈 RF）。 */
	inline bool IsLauncher(const FSimWeaponSpec& W)
	{
		return W.bInterceptable && W.Damage.Raw > 0 && W.ProjectileSpeed.Raw > 0;
	}

	/**
	 * 魚雷或導彈：Excel 沒有「類別」欄位，暫定「可被攔截且範圍半徑 ≥ 50 公尺」為魚雷（範圍武器；現有資料只有 HT）。
	 * 之後若在 Excel 加上類別欄位，改用欄位判斷。
	 */
	inline bool IsTorpedo(const FSimWeaponSpec& W)
	{
		return W.bInterceptable && W.DamageRadius >= FFix::FromInt(50);
	}

	/**
	 * 範圍傷害的距離衰減（2026-11-29 決定）：倍率 = 1 − 距離 ÷ 半徑（線性；中心 1、半徑邊緣 0）。
	 * 半徑 0 時只有正中心（距離 0）受到全額傷害。
	 */
	inline FFix BlastFalloff(FFix Distance, FFix Radius)
	{
		if (Radius.Raw <= 0)
		{
			return Distance.Raw == 0 ? FFix::One() : FFix::Zero();
		}
		return FFix::Max(FFix::Zero(), FFix::One() - Distance / Radius);
	}

	/**
	 * 一次命中（Shots 發同時命中）對目標造成的傷害；直接修改目標的護盾、裝甲與回復延遲。
	 * Scale = 傷害倍率（範圍傷害的距離衰減，見 BlastFalloff）。
	 */
	HOMECOMINGSIM_API void ApplyHit(FSimShip& Target, const FSimWeaponSpec& Weapon, int32 Shots, FFix Scale = FFix::One());
}
