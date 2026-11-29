// 裝備（第 3 步 3.4）：牽引光束、誘餌投放器的每 tick 更新；干擾器的涵蓋判定。規則說明見 SimCombat.h。
#include "SimCombat.h"

void FSimWorld::UpdateEquipment()
{
	const FSimSpecTable& T = SpecTable;

	// 1) 重設每 tick 重新計算的移動狀態；牽引光束中斷（目標消失、超出射程、拖行者被癱瘓）
	for (FSimShip& Ship : Ships)
	{
		Ship.TowedById = 0;
		Ship.SpeedMultiplier = FFix::One();
		Ship.TurnMultiplier = FFix::One();
	}
	auto BreakBeam = [](FSimShip& Ship)
	{
		Ship.TractorTargetId = 0;
		Ship.TractorCooldown = Ship.TractorCooldownTicks;
	};
	for (FSimShip& Ship : Ships)
	{
		if (Ship.TractorTargetId == 0)
		{
			continue;
		}
		const FSimShip* Target = FindShip(Ship.TractorTargetId);
		if (!Target || Ship.IsDisabled() || (Target->Position - Ship.Position).Length() > Ship.TractorRange)
		{
			BreakBeam(Ship);
		}
	}

	// 2) 決定拖行：目標船體體積 ≤ 上限、且還沒被別艘船拖行（Id 小的拖行者優先）
	for (const FSimShip& Ship : Ships)
	{
		if (Ship.TractorTargetId == 0)
		{
			continue;
		}
		FSimShip* Target = FindShipMutable(Ship.TractorTargetId);
		if (Target->HullVolume <= Ship.TractorMaxHullVolume && Target->TowedById == 0)
		{
			Target->TowedById = Ship.Id;
		}
	}
	//    自己被拖行的船，光束中斷（不做連環拖行），它拖著的目標也跟著放開
	for (FSimShip& Ship : Ships)
	{
		if (Ship.TractorTargetId != 0 && Ship.TowedById != 0)
		{
			FSimShip* Target = FindShipMutable(Ship.TractorTargetId);
			if (Target->TowedById == Ship.Id)
			{
				Target->TowedById = 0;
			}
			BreakBeam(Ship);
		}
	}

	// 3) 速度／轉向倍率：拖行者 × 拖行倍率；拖不動（太重或已被別艘船拖行）的目標 × 超重倍率（多道光束不疊加）
	for (FSimShip& Ship : Ships)
	{
		if (Ship.TractorTargetId == 0)
		{
			continue;
		}
		FSimShip* Target = FindShipMutable(Ship.TractorTargetId);
		if (Target->TowedById == Ship.Id)
		{
			Ship.SpeedMultiplier = FFix::Min(Ship.SpeedMultiplier, T.TractorTowSpeedMultiplier);
		}
		else
		{
			Target->SpeedMultiplier = FFix::Min(Target->SpeedMultiplier, T.TractorOverweightSpeedMultiplier);
			Target->TurnMultiplier = FFix::Min(Target->TurnMultiplier, T.TractorOverweightSpeedMultiplier);
		}
	}
	//    充能計時（放開或中斷的當 tick 也算 1 tick，與電磁脈衝的計時方式相同）
	for (FSimShip& Ship : Ships)
	{
		if (Ship.TractorCooldown > 0)
		{
			--Ship.TractorCooldown;
		}
	}

	// 4) 誘餌：計時；冷卻完畢且有敵方導彈／魚雷（未失去鎖定）以本艦為目標 → 釋放
	for (FSimShip& Ship : Ships)
	{
		if (Ship.DecoyChance.Raw <= 0)
		{
			continue;
		}
		if (Ship.DecoyActiveTicks > 0)
		{
			--Ship.DecoyActiveTicks;
		}
		if (Ship.DecoyCooldown > 0)
		{
			--Ship.DecoyCooldown;
		}
		if (Ship.DecoyCooldown > 0 || Ship.DecoyActiveTicks > 0)
		{
			continue;
		}
		const bool bIncoming = Projectiles.ContainsByPredicate([&Ship](const FSimProjectile& P)
		{
			return P.Team != Ship.Team && P.TargetShipId == Ship.Id && !P.bLockLost;
		});
		if (bIncoming)
		{
			Ship.DecoyActiveTicks = Ship.DecoyDurationTicks;
			Ship.DecoyCooldown = Ship.DecoyCooldownTicks;
			++CombatStats.DecoysDeployed;
		}
	}
}

void FSimWorld::ApplyTowing(const TArray<FFixVec3>& Before)
{
	for (int32 i = 0; i < Ships.Num(); ++i)
	{
		FSimShip& Towed = Ships[i];
		if (Towed.TowedById == 0)
		{
			continue;
		}
		const int32 TowerIndex = Ships.IndexOfByPredicate([&Towed](const FSimShip& S) { return S.Id == Towed.TowedById; });
		const FSimShip& Tower = Ships[TowerIndex];
		// 被拖行：保持與拖行者的相對位置（位移 = 拖行者這一 tick 的位移），自己的推進歸零
		Towed.Position += Tower.Position - Before[TowerIndex];
		Towed.Speed = FFix::Zero();
		Towed.Velocity = Tower.Velocity;
	}
}

FFix FSimWorld::JammerChanceCovering(const FSimShip& Target) const
{
	FFix Best = FFix::Zero();
	for (const FSimShip& J : Ships)
	{
		if (J.Team != Target.Team || J.JammerRange.Raw <= 0 || J.IsDisabled())
		{
			continue;
		}
		if ((Target.Position - J.Position).Length() <= J.JammerRange)
		{
			Best = FFix::Max(Best, J.JammerChance);
		}
	}
	return Best;
}
