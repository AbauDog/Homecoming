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

const FSimShip* FSimWorld::NearestEnemyTo(const FFixVec3& Position, int32 Team) const
{
	const FSimShip* Best = nullptr;
	FFix BestDist;
	for (const FSimShip& S : Ships)
	{
		if (S.Team == Team)
		{
			continue;
		}
		const FFix Dist = (S.Position - Position).Length();
		if (!Best || Dist < BestDist)
		{
			Best = &S;
			BestDist = Dist;
		}
	}
	return Best;
}

int32 FSimWorld::FirePointDefense(const FSimShip& Ship, int32 Slot, const FSimWeaponSpec& Spec, const FSimHullFrame& Frame, int32 (&FaceShots)[FSimHullFrame::NumFaces])
{
	const bool bArc = SimCombat::HasHemisphereArc(Spec);
	int32 Fired = 0;
	for (;; ++Fired)
	{
		uint32 Ready = 0; // 還有發數的面
		for (int32 F = 0; F < FSimHullFrame::NumFaces; ++F)
		{
			Ready |= FaceShots[F] > 0 ? 1u << F : 0u;
		}
		if (Ready == 0)
		{
			break;
		}
		// 每發選射程內最近、尚未被擊毀、有面看得到的敵方導彈／魚雷（距離相同取 Id 小者）：火力自然分散，不會全部打同一枚
		FSimProjectile* Best = nullptr;
		FFix BestDist;
		uint32 BestFaces = 0;
		for (FSimProjectile& P : Projectiles)
		{
			if (P.Team == Ship.Team || P.HitPoints.Raw <= 0 || P.bLockLost)
			{
				continue; // 友方、已擊毀、已失去鎖定（無害）的不打
			}
			const FFixVec3 To = P.Position - Ship.Position;
			const FFix Dist = To.Length();
			if (Dist > Spec.Range || (Best && Dist >= BestDist))
			{
				continue;
			}
			const uint32 Faces = bArc ? Frame.FacesCovering(To) & Ready : Ready;
			if (Faces != 0)
			{
				Best = &P;
				BestDist = Dist;
				BestFaces = Faces;
			}
		}
		if (!Best)
		{
			break;
		}
		// 由看得到它的面中、剩餘發數最多的一面射擊（相同取順序在前者），把其他面留給別的方向
		int32 UseFace = INDEX_NONE;
		for (int32 F = 0; F < FSimHullFrame::NumFaces; ++F)
		{
			if ((BestFaces & (1u << F)) && (UseFace == INDEX_NONE || FaceShots[F] > FaceShots[UseFace]))
			{
				UseFace = F;
			}
		}
		--FaceShots[UseFace];
		const FFix Chance = Best->bTorpedo ? Spec.PDHitChanceVsTorpedo : Spec.PDHitChanceVsMissile;
		const uint64 Key = SimRandom::MakeKey(SimCombat::RandomPurposePointDefense, Ship.Id, Slot * 65536 + Fired);
		const bool bHit = Random.Chance(Key, Chance);
		FireEvents.Add({ ESimFireEventKind::PointDefense, Ship.Team, Ship.Id, Ship.Weapons[Slot].WeaponIndex, Ship.Position, Best->Position, 1, bHit, Best->Id });
		if (bHit)
		{
			Best->HitPoints -= Spec.Damage; // 命中後累積傷害 ≥ 耐久才擊毀
			if (Best->HitPoints.Raw <= 0)
			{
				++CombatStats.ProjectilesIntercepted;
				FireEvents.Add({ ESimFireEventKind::Intercepted, Best->Team, Best->OwnerShipId, Best->WeaponIndex, Best->Position, Best->Position, 1, true, Best->Id });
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
		// 最近的敵艦（距離相同取 Id 小者）；之後會換成空間格網加速（目前 O(n²)）。
		// 半球射角的武器另外需要「每一面看得到的最近敵艦」
		constexpr int32 NumFaces = FSimHullFrame::NumFaces;
		const FSimHullFrame Frame = FSimHullFrame::Make(Ship.Forward);
		const FSimShip* Nearest = nullptr;
		FFix NearestDist;
		const FSimShip* NearestOnFace[NumFaces] = {};
		FFix NearestOnFaceDist[NumFaces];
		for (const FSimShip& Other : Ships)
		{
			if (Other.Team == Ship.Team)
			{
				continue;
			}
			const FFixVec3 To = Other.Position - Ship.Position;
			const FFix Dist = To.Length();
			if (!Nearest || Dist < NearestDist)
			{
				Nearest = &Other;
				NearestDist = Dist;
			}
			const uint32 Faces = Frame.FacesCovering(To);
			for (int32 F = 0; F < NumFaces; ++F)
			{
				if ((Faces & (1u << F)) && (!NearestOnFace[F] || Dist < NearestOnFaceDist[F]))
				{
					NearestOnFace[F] = &Other;
					NearestOnFaceDist[F] = Dist;
				}
			}
		}
		const FSimShip* Assigned = Ship.AttackTargetId != 0 ? FindShip(Ship.AttackTargetId) : nullptr;
		const FFix AssignedDist = Assigned ? (Assigned->Position - Ship.Position).Length() : FFix::Zero();
		const uint32 AssignedFaces = Assigned ? Frame.FacesCovering(Assigned->Position - Ship.Position) : 0u;

		// 射出一枚導彈／魚雷（從船的中心出發；畫面上從發射口射出）
		auto LaunchOne = [this, &Ship, &Launched](FSimWeaponState& W, const FSimWeaponSpec& Spec, const FSimShip& Target)
		{
			const int32 Lifetime = static_cast<int32>((Spec.Range * SimCombat::ProjectileLifetimeRangeFactor() / Spec.ProjectileSpeed).Raw * TicksPerSecond >> FFix::FracBits) + 1;
			FSimProjectile& P = Launched.AddDefaulted_GetRef();
			P.Id = NextProjectileId++;
			P.Team = Ship.Team;
			P.OwnerShipId = Ship.Id;
			P.WeaponIndex = W.WeaponIndex;
			P.TargetShipId = Target.Id;
			P.Position = Ship.Position;
			P.LastTargetPosition = Target.Position;
			P.HitPoints = Spec.HitPoints; // Excel 武器明細「耐久」
			P.TicksLeft = Lifetime;
			P.bTorpedo = SimCombat::IsTorpedo(Spec);
			++CombatStats.ProjectilesLaunched;
			if (W.Ammo != SimUnlimitedAmmo)
			{
				--W.Ammo;
			}
		};

		for (int32 Slot = 0; Slot < Ship.Weapons.Num(); ++Slot)
		{
			FSimWeaponState& W = Ship.Weapons[Slot];
			if (W.Cooldown > 0)
			{
				--W.Cooldown;
			}
			if (W.SalvoLeft > 0)
			{
				// 齊射進行中（發射器逐枚射出）：到時間就射下一枚；射完之前不開始新的齊射
				if (W.SalvoTimer > 0)
				{
					--W.SalvoTimer;
				}
				if (W.SalvoTimer == 0)
				{
					const FSimWeaponSpec& Spec = SpecTable.Weapons[W.WeaponIndex];
					const FSimShip* Target = FindShip(W.SalvoTargetId);
					if (!Target)
					{
						Target = (Assigned && AssignedDist <= Spec.Range) ? Assigned : (Nearest && NearestDist <= Spec.Range) ? Nearest : nullptr;
					}
					if (Target) // 沒有目標：等到有目標再射
					{
						LaunchOne(W, Spec, *Target);
						--W.SalvoLeft;
						W.SalvoTimer = W.SalvoLeft > 0 ? SimCombat::LauncherReleaseIntervalTicks : 0;
						W.SalvoTargetId = W.SalvoLeft > 0 ? Target->Id : 0;
					}
				}
				continue;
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
			const bool bArc = SimCombat::HasHemisphereArc(Spec);
			int32 FaceShots[NumFaces]; // 各面可射的發數（沒有射角限制的武器四面都看得到，分法不影響結果；點防專用的 DD 只用來打導彈）
			SimCombat::SplitAcrossFaces(MaxShots, FaceShots);
			int32 Fired = 0;

			// 點防優先：射程內有敵方導彈／魚雷就攔截（當場擲命中；被擊毀的不會再被後面的船選中）
			if (SimCombat::IsPointDefenseCapable(Spec))
			{
				Fired = FirePointDefense(Ship, Slot, Spec, Frame, FaceShots);
			}
			if (bArc && SimCombat::IsDirectFireAntiShip(Spec))
			{
				// 半球射角的對艦武器（雷射）：點防用剩的發數，每一面各自選看得到的目標；同一目標的各面合併成一次命中
				const FSimShip* VolleyTarget[NumFaces] = {};
				int32 VolleyShots[NumFaces] = {};
				int32 NumVolleys = 0;
				for (int32 F = 0; F < NumFaces; ++F)
				{
					if (FaceShots[F] <= 0)
					{
						continue;
					}
					const FSimShip* Target = (Assigned && AssignedDist <= Spec.Range && (AssignedFaces & (1u << F))) ? Assigned
						: (NearestOnFace[F] && NearestOnFaceDist[F] <= Spec.Range) ? NearestOnFace[F] : nullptr;
					if (!Target)
					{
						continue;
					}
					int32 V = 0;
					while (V < NumVolleys && VolleyTarget[V] != Target) { ++V; }
					if (V == NumVolleys)
					{
						VolleyTarget[NumVolleys++] = Target;
					}
					VolleyShots[V] += FaceShots[F];
				}
				for (int32 V = 0; V < NumVolleys; ++V)
				{
					Hits.Add({ VolleyTarget[V]->Id, W.WeaponIndex, VolleyShots[V] });
					FireEvents.Add({ ESimFireEventKind::DirectFire, Ship.Team, Ship.Id, W.WeaponIndex, Ship.Position, VolleyTarget[V]->Position, VolleyShots[V], true, VolleyTarget[V]->Id });
					Fired += VolleyShots[V];
				}
			}
			else if (Fired == 0)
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
					FireEvents.Add({ ESimFireEventKind::DirectFire, Ship.Team, Ship.Id, W.WeaponIndex, Ship.Position, Target->Position, MaxShots, true, Target->Id });
					Fired = MaxShots;
				}
				else if (SimCombat::IsLauncher(Spec))
				{
					// 齊射開始：第一枚立刻射出，其餘每 0.4 秒一枚（彈藥在每枚射出時扣除）；冷卻從現在起算
					LaunchOne(W, Spec, *Target);
					W.SalvoLeft = MaxShots - 1;
					W.SalvoTimer = W.SalvoLeft > 0 ? SimCombat::LauncherReleaseIntervalTicks : 0;
					W.SalvoTargetId = W.SalvoLeft > 0 ? Target->Id : 0;
					W.Cooldown = Spec.CooldownTicks;
					continue;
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
	//    追蹤前先處理誘餌（目標的誘餌作用中）與干擾器（目標在友方干擾半徑內），每次鎖定各只擲一次
	const FFix Dt = DeltaTime();
	for (FSimProjectile& P : Projectiles)
	{
		const FSimWeaponSpec& Spec = SpecTable.Weapons[P.WeaponIndex];
		const FFix Step = Spec.ProjectileSpeed * Dt;
		const FSimShip* Target = P.bLockLost ? nullptr : FindShip(P.TargetShipId);
		if (Target && !P.bDecoyChecked && Target->DecoyActiveTicks > 0)
		{
			P.bDecoyChecked = true;
			if (Random.Chance(SimRandom::MakeKey(SimCombat::RandomPurposeDecoy, P.Id, P.LockCount), SimCombat::DecoyChanceAgainst(Spec, Target->DecoyChance)))
			{
				P.TicksLeft = 0; // 改追誘餌：在遠離船艦處無害引爆
				++CombatStats.ProjectilesDecoyed;
				FireEvents.Add({ ESimFireEventKind::HarmlessBurst, P.Team, P.OwnerShipId, P.WeaponIndex, P.Position, P.Position, 1, true, P.Id });
				continue;
			}
		}
		if (Target && !P.bJamChecked && SimCombat::IsMissile(Spec))
		{
			const FFix JamChance = JammerChanceCovering(*Target);
			if (JamChance.Raw > 0)
			{
				P.bJamChecked = true;
				if (Random.Chance(SimRandom::MakeKey(SimCombat::RandomPurposeJammer, P.Id, P.LockCount), JamChance))
				{
					const FFixVec3 ToLast = P.LastTargetPosition - P.Position;
					P.bLockLost = true;
					P.Direction = ToLast.IsZero() ? FFixVec3::UnitX() : ToLast.Normalized();
					P.LockLostTicks = SimCombat::JammedRelockDelayTicks;
					++CombatStats.ProjectilesJammed;
				}
			}
		}
		if (P.bLockLost)
		{
			// 失去鎖定：引擎熄火沿原方向漂飛，不引爆、不消耗飛行時間；漂飛 10 秒後重新鎖定離自己最近的敵艦
			// （下一 tick 開始追蹤，並重新擲干擾、誘餌）。已重新鎖定 MaxJammedRelocks 次、或沒有敵艦時自毀（不引爆）
			P.Position += P.Direction * Step;
			if (P.LockLostTicks > 0)
			{
				--P.LockLostTicks;
			}
			if (P.LockLostTicks == 0)
			{
				const FSimShip* NewTarget = P.LockCount < SimCombat::MaxJammedRelocks ? NearestEnemyTo(P.Position, P.Team) : nullptr;
				if (NewTarget)
				{
					P.bLockLost = false;
					P.TargetShipId = NewTarget->Id;
					P.LastTargetPosition = NewTarget->Position;
					P.bJamChecked = false;
					P.bDecoyChecked = false;
					++P.LockCount;
					++CombatStats.ProjectilesRelocked;
				}
				else
				{
					P.TicksLeft = 0;
					++CombatStats.ProjectilesExpired;
					FireEvents.Add({ ESimFireEventKind::HarmlessBurst, P.Team, P.OwnerShipId, P.WeaponIndex, P.Position, P.Position, 1, true, P.Id });
				}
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
