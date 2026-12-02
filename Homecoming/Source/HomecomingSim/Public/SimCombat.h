// 戰鬥規則（第 3 步）：傷害解算與「哪些武器會對船開火」。
//
// 傷害規則（2026-11-29 定案）：
// - 護盾只擋能量武器。能量武器先打護盾（傷害 × 對護盾倍率）；打穿後，
//   剩餘原始傷害（= 基礎傷害 − 護盾 ÷ 對護盾倍率）× 對裝甲倍率 扣裝甲。
// - 實體武器不受護盾影響：傷害 × 對裝甲倍率 × (1 − 裝甲輔助減免) 扣裝甲。
// - 目標是大型艦時，基礎傷害先乘以該武器的「對大型艦倍率」。
// - 任何命中都會讓護盾停止回復一段時間（ShieldRegenDelayTicks）。
// - 導彈／魚雷引爆的範圍傷害：隨距離線性減弱，且**會誤傷友軍**（含發射者自己）（2026-11-29 決定）。
//
// 射角（2026-12-02 決定）：雷射（直射能量武器：輕雷射 LL、重雷射 HL）與點防 DD 是半嵌入船身的球形砲塔，
// 輪流分布在船身四面（上、下、右舷、左舷），每座只能射向自己那一面的半球（180 度）。
// 一組 N 門依序分到上、下、右、左（第 k 門在第 k % 4 面），每一面各自選目標：
// 雷射：指定目標在射程內且該面看得到就打它，否則打該面看得到、射程內最近的敵艦；
// 點防（含兼任點防的雷射）：每發只能打該面看得到的導彈／魚雷；雷射點防用剩的面可以在同一次齊射打船。
// 導彈、魚雷發射後自行轉向，不受射角限制；電磁軌炮、電磁脈衝炮（長錐砲塔）目前也不限制。
//
// 導彈被干擾後重新鎖定（2026-12-02 決定）：失去鎖定的導彈漂飛 10 秒後，自動鎖定離自己最近的敵艦繼續追蹤；
// 新的鎖定會再擲一次干擾、誘餌，所以可能再次失去鎖定，如此反覆直到命中、被攔截或飛行時間用完。
// 飛行時間（射程 × 1.5 ÷ 彈速）只在追蹤時消耗，漂飛期間不算（使用者同日決定）。
// 保險：最多重新鎖定 MaxJammedRelocks（10）次，之後再被干擾、或要重新鎖定時沒有敵艦，就自毀（不引爆）。
//
// 發射器逐枚射出（2026-12-02 決定）：導彈、魚雷的一次齊射（發射單元數 N 枚）不再同時射出，
// 而是每 0.4 秒（LauncherReleaseIntervalTicks）射出一枚，輪流使用各發射口；彈藥在每枚射出時扣除。
// 冷卻從齊射開始時起算；齊射還沒射完時不會開始下一次齊射（N × 0.4 秒超過冷卻的武器，等於連續發射）。
// 每枚射向齊射的目標；目標已被擊毀時改打目前的目標（指定目標在射程內優先，否則射程內最近的敵艦），都沒有就等待。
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
	constexpr uint32 RandomPurposeJammer = 2;  // 鍵 = (2, 導彈 Id, 0)
	constexpr uint32 RandomPurposeDecoy = 3;   // 鍵 = (3, 導彈 Id, 0)

	// ---- 裝備（3.4，2026-11-29；數值來自 Excel 裝備明細）----
	// 干擾器：持續開啟。射向「干擾半徑內友艦」的導彈（追蹤導彈、反艦導彈；魚雷不受影響），
	//   在目標進入涵蓋時擲一次失去鎖定：失去鎖定的導彈沿原方向漂飛，不引爆、點防不理會；
	//   10 秒後重新鎖定最近的敵艦（見檔頭「導彈被干擾後重新鎖定」）。
	//   「敵方感應器距離 ×0.5」「開啟時本艦被偵測距離 ×2」等感應器／偵測系統再做。
	// 誘餌投放器：有敵方導彈／魚雷以本艦為目標時自動釋放（冷卻從釋放時起算）。作用期間射向本艦的每枚導彈／魚雷擲一次：
	//   追蹤導彈以效果值為機率、反艦導彈／魚雷減半，成功則改追誘餌、無害引爆。
	// 牽引光束：指令鎖定 1 個目標（敵友皆可）。目標船體體積 ≤ 效果值：拖行（目標不自行移動，跟著拖行者位移；
	//   拖行者最高速度 × 拖行倍率）；超過：目標最高速度與轉向率 × 超重倍率。
	//   目標超出射程、目標或拖行者被擊毀、拖行者被癱瘓（能量設備）、拖行者自己被拖行時中斷，之後要等充能。
	//   打撈殘骸等有殘骸系統再做。

	/** 誘餌對反艦導彈、魚雷的效果倍率（Excel 效果說明「對反艦導彈/魚雷效果減半」）。 */
	inline FFix DecoyReducedEffectMultiplier() { return FFix::FromRatio(1, 2); }

	/** 誘餌改追機率：追蹤導彈 = 效果值；反艦導彈、魚雷 = 效果值 × 0.5；其他 0。 */
	inline FFix DecoyChanceAgainst(const FSimWeaponSpec& W, FFix DecoyChance)
	{
		switch (W.Category)
		{
		case ESimWeaponCategory::HomingMissile: return DecoyChance;
		case ESimWeaponCategory::AntiShipMissile:
		case ESimWeaponCategory::Torpedo: return DecoyChance * DecoyReducedEffectMultiplier();
		default: return FFix::Zero();
		}
	}

	/** 導彈／魚雷最長飛行時間 = 射程 × 1.5 ÷ 彈速。 */
	inline FFix ProjectileLifetimeRangeFactor() { return FFix::FromRatio(3, 2); }

	/** 導彈被干擾失去鎖定後，漂飛多久才重新鎖定最近的敵艦（10 秒；漂飛不消耗飛行時間）。 */
	constexpr int32 JammedRelockDelayTicks = 10 * FSimWorld::TicksPerSecond;

	/**
	 * 一枚導彈最多重新鎖定幾次；之後再被干擾，漂飛 10 秒後自毀（不引爆）。
	 * 漂飛不消耗飛行時間，沒有上限時「一鎖定就被干擾」的導彈會永遠不消失。干擾機率 0.3 時連續 11 次被干擾約百萬分之二。
	 */
	constexpr int32 MaxJammedRelocks = 10;

	/** 發射器一次齊射中，相鄰兩枚射出的間隔（0.4 秒）。 */
	constexpr int32 LauncherReleaseIntervalTicks = FSimWorld::TicksPerSecond * 2 / 5;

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

	/**
	 * 半球射角（180 度）的武器：半嵌入船身的球形砲塔——雷射（直射對艦的能量武器：輕雷射 LL、重雷射 HL）
	 * 與點防（Excel「類別」= 點防：點防 DD）。之後若其他武器也要限制射角，只改這裡。
	 */
	inline bool HasHemisphereArc(const FSimWeaponSpec& W)
	{
		return (W.AmmoType == ESimAmmoType::Energy && IsDirectFireAntiShip(W)) || W.Category == ESimWeaponCategory::PointDefense;
	}

	/** 一組 Units 門依序分到船身四面（第 k 門在第 k % 4 面）：OutFaceUnits[面] = 該面的門數。 */
	inline void SplitAcrossFaces(int32 Units, int32 (&OutFaceUnits)[FSimHullFrame::NumFaces])
	{
		for (int32 F = 0; F < FSimHullFrame::NumFaces; ++F)
		{
			OutFaceUnits[F] = Units / FSimHullFrame::NumFaces + (F < Units % FSimHullFrame::NumFaces ? 1 : 0);
		}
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

	/** 魚雷（Excel「類別」= 魚雷）：點防對魚雷的命中率不同；不受干擾器影響。 */
	inline bool IsTorpedo(const FSimWeaponSpec& W)
	{
		return W.Category == ESimWeaponCategory::Torpedo;
	}

	/** 導彈（追蹤導彈、反艦導彈）：受干擾器影響。 */
	inline bool IsMissile(const FSimWeaponSpec& W)
	{
		return W.Category == ESimWeaponCategory::HomingMissile || W.Category == ESimWeaponCategory::AntiShipMissile;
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
