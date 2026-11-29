#include "SimCombat.h"

void SimCombat::ApplyHit(FSimShip& Target, const FSimWeaponSpec& Weapon, int32 Shots, FFix Scale)
{
	FFix Base = Weapon.Damage * FFix::FromInt(Shots) * Scale;
	if (Target.bLargeShip)
	{
		Base = Base * Weapon.LargeShipMultiplier;
	}
	if (Base.Raw <= 0)
	{
		return;
	}
	Target.ShieldRegenCooldown = Target.ShieldRegenDelayTicks; // 受擊：護盾停止回復

	FFix ToArmor = Base; // 進入裝甲階段的「原始傷害」
	if (Weapon.AmmoType == ESimAmmoType::Energy && Target.Shield.Raw > 0)
	{
		if (Weapon.ShieldMultiplier.Raw <= 0)
		{
			return; // 對護盾倍率 0 的能量武器：被護盾完全擋下
		}
		const FFix ShieldDamage = Base * Weapon.ShieldMultiplier;
		if (ShieldDamage <= Target.Shield)
		{
			Target.Shield -= ShieldDamage;
			return;
		}
		// 打穿：剩餘原始傷害 = 基礎傷害 − 擊穿護盾所需的原始傷害（護盾 ÷ 對護盾倍率）
		ToArmor = Base - Target.Shield / Weapon.ShieldMultiplier;
		Target.Shield = FFix::Zero();
	}

	FFix ArmorDamage = ToArmor * Weapon.ArmorMultiplier;
	if (Weapon.AmmoType == ESimAmmoType::Kinetic)
	{
		ArmorDamage = ArmorDamage * (FFix::One() - ArmorAssistReduction(Target, Weapon));
	}
	Target.Armor -= FFix::Max(FFix::Zero(), ArmorDamage);
}

void SimCombat::ApplyDisable(FSimShip& Target, const FSimWeaponSpec& Weapon)
{
	if (Target.DisableImmuneTicks > 0)
	{
		return; // 解除後免疫中
	}
	int32 Duration = Weapon.EffectDurationTicks;
	if (Target.bLargeShip)
	{
		Duration = static_cast<int32>((FFix::FromInt(Duration) * Weapon.LargeShipDurationMultiplier).Raw >> FFix::FracBits);
	}
	if (Duration <= 0)
	{
		return;
	}
	Target.DisabledTicks = FMath::Max(Target.DisabledTicks, Duration);
	Target.ImmunityOnRecover = FMath::Max(Target.ImmunityOnRecover, Weapon.ImmunityAfterTicks);
	Target.Shield = FFix::Zero(); // 護盾歸零並失效（癱瘓期間不回復）
}

int32 FSimWorld::FirePointDefense(const FSimShip& Ship, int32 Slot, const FSimWeaponSpec& Spec, int32 MaxShots)
{
	int32 Fired = 0;
	for (; Fired < MaxShots; ++Fired)
	{
		// 每發選射程內最近、尚未被擊毀的敵方導彈／魚雷（距離相同取 Id 小者）：火力自然分散，不會全部打同一枚
		FSimProjectile* Best = nullptr;
		FFix BestDist;
		for (FSimProjectile& P : Projectiles)
		{
			if (P.Team == Ship.Team || P.HitPoints.Raw <= 0 || P.bLockLost)
			{
				continue; // 友方、已擊毀、已失去鎖定（無害）的不打
			}
			const FFix Dist = (P.Position - Ship.Position).Length();
			if (Dist <= Spec.Range && (!Best || Dist < BestDist))
			{
				Best = &P;
				BestDist = Dist;
			}
		}
		if (!Best)
		{
			break;
		}
		const FFix Chance = Best->bTorpedo ? Spec.PDHitChanceVsTorpedo : Spec.PDHitChanceVsMissile;
		const uint64 Key = SimRandom::MakeKey(SimCombat::RandomPurposePointDefense, Ship.Id, Slot * 65536 + Fired);
		const bool bHit = Random.Chance(Key, Chance);
		FireEvents.Add({ ESimFireEventKind::PointDefense, Ship.Team, Ship.Id, Ship.Weapons[Slot].WeaponIndex, Ship.Position, Best->Position, 1, bHit });
		if (bHit)
		{
			Best->HitPoints -= Spec.Damage; // 命中後累積傷害 ≥ 耐久才擊毀
			if (Best->HitPoints.Raw <= 0)
			{
				++CombatStats.ProjectilesIntercepted;
			}
		}
	}
	CombatStats.PointDefenseShots += Fired;
	return Fired;
}

void FSimWorld::ResolveCombat()
{
	struct FHit
	{
		int32 TargetId;
		int32 WeaponIndex;
		int32 Shots;
	};
	struct FBlast
	{
		FFixVec3 Point;
		int32 WeaponIndex;
	};
	TArray<FHit> Hits;
	TArray<FBlast> Blasts;
	TArray<FBlast> Disables; // 癱瘓（電磁脈衝）的中心點：目標位置
	TArray<FSimProjectile> Launched;
	FireEvents.Reset();

	// 1) 所有船同時選目標、開火（依 Id 順序產生清單，但先不套用對船的傷害：Id 小的船沒有先手優勢）
	for (FSimShip& Ship : Ships)
	{
		if (Ship.Weapons.Num() == 0)
		{
			continue;
		}
		// 最近的敵艦（距離相同取 Id 小者）；之後會換成空間格網加速（目前 O(n²)）
		const FSimShip* Nearest = nullptr;
		FFix NearestDist;
		for (const FSimShip& Other : Ships)
		{
			if (Other.Team == Ship.Team)
			{
				continue;
			}
			const FFix Dist = (Other.Position - Ship.Position).Length();
			if (!Nearest || Dist < NearestDist)
			{
				Nearest = &Other;
				NearestDist = Dist;
			}
		}
		const FSimShip* Assigned = Ship.AttackTargetId != 0 ? FindShip(Ship.AttackTargetId) : nullptr;
		const FFix AssignedDist = Assigned ? (Assigned->Position - Ship.Position).Length() : FFix::Zero();

		for (int32 Slot = 0; Slot < Ship.Weapons.Num(); ++Slot)
		{
			FSimWeaponState& W = Ship.Weapons[Slot];
			if (W.Cooldown > 0)
			{
				--W.Cooldown;
			}
			if (W.Cooldown > 0 || W.Ammo == 0)
			{
				continue;
			}
			const FSimWeaponSpec& Spec = SpecTable.Weapons[W.WeaponIndex];
			if (Ship.IsDisabled() && Spec.AmmoType == ESimAmmoType::Energy)
			{
				continue; // 癱瘓中：能量武器停止（含兼任點防的雷射、電磁脈衝炮本身）
			}
			const int32 MaxShots = W.Ammo == SimUnlimitedAmmo ? W.Count : FMath::Min(W.Count, W.Ammo);
			int32 Fired = 0;

			// 點防優先：射程內有敵方導彈／魚雷就攔截（當場擲命中；被擊毀的不會再被後面的船選中）
			if (SimCombat::IsPointDefenseCapable(Spec))
			{
				Fired = FirePointDefense(Ship, Slot, Spec, MaxShots);
			}
			if (Fired == 0)
			{
				// 對船：指定目標在射程內就打它；否則打射程內最近的敵艦
				const FSimShip* Target = (Assigned && AssignedDist <= Spec.Range) ? Assigned
					: (Nearest && NearestDist <= Spec.Range) ? Nearest : nullptr;
				if (!Target)
				{
					continue;
				}
				if (SimCombat::IsDisableWeapon(Spec))
				{
					Disables.Add({ Target->Position, W.WeaponIndex }); // 一次齊射只產生一次範圍效果
					FireEvents.Add({ ESimFireEventKind::Disable, Ship.Team, Ship.Id, W.WeaponIndex, Ship.Position, Target->Position, 1, true });
					Fired = MaxShots;
				}
				else if (SimCombat::IsDirectFireAntiShip(Spec))
				{
					Hits.Add({ Target->Id, W.WeaponIndex, MaxShots });
					FireEvents.Add({ ESimFireEventKind::DirectFire, Ship.Team, Ship.Id, W.WeaponIndex, Ship.Position, Target->Position, MaxShots, true });
					Fired = MaxShots;
				}
				else if (SimCombat::IsLauncher(Spec))
				{
					const bool bTorpedo = SimCombat::IsTorpedo(Spec);
					const int32 Lifetime = static_cast<int32>((Spec.Range * SimCombat::ProjectileLifetimeRangeFactor() / Spec.ProjectileSpeed).Raw * TicksPerSecond >> FFix::FracBits) + 1;
					for (int32 s = 0; s < MaxShots; ++s)
					{
						FSimProjectile& P = Launched.AddDefaulted_GetRef();
						P.Id = NextProjectileId++;
						P.Team = Ship.Team;
						P.OwnerShipId = Ship.Id;
						P.WeaponIndex = W.WeaponIndex;
						P.TargetShipId = Target->Id;
						P.Position = Ship.Position;
						P.LastTargetPosition = Target->Position;
						P.HitPoints = Spec.HitPoints; // Excel 武器明細「耐久」
						P.TicksLeft = Lifetime;
						P.bTorpedo = bTorpedo;
					}
					CombatStats.ProjectilesLaunched += MaxShots;
					Fired = MaxShots;
				}
				// 其他（點防專用但沒有目標、單位、電磁脈衝炮…）：不開火
			}
			if (Fired > 0)
			{
				if (W.Ammo != SimUnlimitedAmmo)
				{
					W.Ammo -= Fired;
				}
				W.Cooldown = Spec.CooldownTicks;
			}
		}
	}

	// 2) 移除被攔截的導彈／魚雷
	Projectiles.RemoveAll([](const FSimProjectile& P) { return P.HitPoints.Raw <= 0; });

	// 3) 導彈／魚雷飛行：每 tick 朝目標目前位置追蹤；目標被擊毀就飛向最後位置。這一 tick 會抵達就引爆。
	//    追蹤前先處理誘餌（目標的誘餌作用中）與干擾器（目標在友方干擾半徑內），每枚各只擲一次
	const FFix Dt = DeltaTime();
	for (FSimProjectile& P : Projectiles)
	{
		const FSimWeaponSpec& Spec = SpecTable.Weapons[P.WeaponIndex];
		const FFix Step = Spec.ProjectileSpeed * Dt;
		const FSimShip* Target = P.bLockLost ? nullptr : FindShip(P.TargetShipId);
		if (Target && !P.bDecoyChecked && Target->DecoyActiveTicks > 0)
		{
			P.bDecoyChecked = true;
			if (Random.Chance(SimRandom::MakeKey(SimCombat::RandomPurposeDecoy, P.Id, 0), SimCombat::DecoyChanceAgainst(Spec, Target->DecoyChance)))
			{
				P.TicksLeft = 0; // 改追誘餌：在遠離船艦處無害引爆
				++CombatStats.ProjectilesDecoyed;
				continue;
			}
		}
		if (Target && !P.bJamChecked && SimCombat::IsMissile(Spec))
		{
			const FFix JamChance = JammerChanceCovering(*Target);
			if (JamChance.Raw > 0)
			{
				P.bJamChecked = true;
				if (Random.Chance(SimRandom::MakeKey(SimCombat::RandomPurposeJammer, P.Id, 0), JamChance))
				{
					const FFixVec3 ToLast = P.LastTargetPosition - P.Position;
					P.bLockLost = true;
					P.Direction = ToLast.IsZero() ? FFixVec3::UnitX() : ToLast.Normalized();
					++CombatStats.ProjectilesJammed;
				}
			}
		}
		if (P.bLockLost)
		{
			P.Position += P.Direction * Step; // 失去鎖定：直飛到消失，不引爆
			if (--P.TicksLeft <= 0)
			{
				++CombatStats.ProjectilesExpired;
			}
			continue;
		}
		if (Target)
		{
			P.LastTargetPosition = Target->Position;
		}
		const FFixVec3 ToTarget = P.LastTargetPosition - P.Position;
		const FFix Dist = ToTarget.Length();
		if (Dist <= Step)
		{
			Blasts.Add({ P.LastTargetPosition, P.WeaponIndex });
			FireEvents.Add({ ESimFireEventKind::Detonation, P.Team, P.OwnerShipId, P.WeaponIndex, P.LastTargetPosition, P.LastTargetPosition, 1, true });
			P.TicksLeft = 0;
			++CombatStats.ProjectilesDetonated;
			continue;
		}
		P.Position += ToTarget * Step / Dist;
		if (--P.TicksLeft <= 0)
		{
			++CombatStats.ProjectilesExpired; // 飛太久：消失，不引爆
		}
	}
	Projectiles.RemoveAll([](const FSimProjectile& P) { return P.TicksLeft <= 0; });
	Projectiles.Append(MoveTemp(Launched)); // 本 tick 發射的從下一 tick 開始飛（Id 遞增，順序不變）

	// 4) 依固定順序套用傷害：先直射，再引爆（範圍內所有船，含友軍與發射者，傷害隨距離線性減弱；被擊毀的船本 tick 仍算有開火）
	for (const FHit& Hit : Hits)
	{
		if (FSimShip* Target = FindShipMutable(Hit.TargetId))
		{
			SimCombat::ApplyHit(*Target, SpecTable.Weapons[Hit.WeaponIndex], Hit.Shots);
		}
	}
	for (const FBlast& Blast : Blasts)
	{
		const FSimWeaponSpec& Spec = SpecTable.Weapons[Blast.WeaponIndex];
		for (FSimShip& Ship : Ships)
		{
			const FFix Falloff = SimCombat::BlastFalloff((Ship.Position - Blast.Point).Length(), Spec.DamageRadius);
			if (Falloff.Raw > 0)
			{
				SimCombat::ApplyHit(Ship, Spec, 1, Falloff);
			}
		}
	}

	// 癱瘓（電磁脈衝）：目標周圍半徑內所有船，敵我不分
	for (const FBlast& Disable : Disables)
	{
		const FSimWeaponSpec& Spec = SpecTable.Weapons[Disable.WeaponIndex];
		for (FSimShip& Ship : Ships)
		{
			if ((Ship.Position - Disable.Point).Length() <= Spec.DamageRadius)
			{
				SimCombat::ApplyDisable(Ship, Spec);
			}
		}
	}

	// 5) 癱瘓計時與護盾回復：癱瘓中護盾維持 0；解除時進入免疫。
	//    護盾受擊後先等 ShieldRegenDelayTicks，再以每秒回復量回復到上限
	for (FSimShip& Ship : Ships)
	{
		if (Ship.DisabledTicks > 0)
		{
			Ship.Shield = FFix::Zero();
			if (--Ship.DisabledTicks == 0)
			{
				Ship.DisableImmuneTicks = Ship.ImmunityOnRecover; // 解除後免疫
				Ship.ImmunityOnRecover = 0;
			}
			continue;
		}
		if (Ship.DisableImmuneTicks > 0)
		{
			--Ship.DisableImmuneTicks;
		}
		if (Ship.ShieldRegenCooldown > 0)
		{
			--Ship.ShieldRegenCooldown;
		}
		else if (Ship.Shield < Ship.ShieldMax)
		{
			Ship.Shield = FFix::Min(Ship.ShieldMax, Ship.Shield + Ship.ShieldRegenPerSec * Dt);
		}
	}

	// 6) 移除裝甲歸零的船（保持 Id 遞增順序）
	DestroyedLastTick.Reset();
	Ships.RemoveAll([this](const FSimShip& S)
	{
		if (S.Armor.Raw <= 0)
		{
			DestroyedLastTick.Add(S.Id);
			return true;
		}
		return false;
	});
}
