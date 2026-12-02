#include "SimWorld.h"
#include "SimAngle.h"

namespace
{
	/** 與 F 垂直的一個方向（決定性）：優先用 F × Z；F 幾乎平行 Z 軸時改用 F × X。 */
	FFixVec3 PerpendicularTo(const FFixVec3& F)
	{
		FFixVec3 P = F.Cross(FFixVec3::UnitZ());
		if (P.Length() < FFix::FromRatio(1, 16))
		{
			P = F.Cross(FFixVec3::UnitX());
		}
		return P.Normalized();
	}

	/**
	 * 把單位向量 F 朝單位向量 D 轉動，最多轉一個 tick 的角度（以 sin／cos 給定）。
	 * 只用內積、外積與正規化，不呼叫三角函數。
	 */
	FFixVec3 RotateTowards(const FFixVec3& F, const FFixVec3& D, FFix SinStep, FFix CosStep)
	{
		const FFix C = F.Dot(D);               // cos(夾角)
		FFixVec3 P = D - F * C;                // D 垂直於 F 的分量，長度 = sin(夾角)
		const FFix SinAngle = P.Length();
		if (C.Raw > 0 && SinAngle <= SinStep)
		{
			return D; // 剩下的夾角不到一個 tick 的轉角：直接對準，避免在目標方向兩側來回抖動
		}
		if (C.Raw <= 0 && SinAngle < FFix::FromRatio(1, 256))
		{
			P = PerpendicularTo(F); // 幾乎正背對目標：P 退化為 0，改用決定性的垂直方向開始轉
		}
		else
		{
			P = P / SinAngle;
		}
		return (F * CosStep + P * SinStep).Normalized();
	}
}

int32 FSimWorld::AddShip(int32 Team, const FFixVec3& Position, FFix MaxSpeed, FFix MaxAccel, FFix TurnRateDegPerSec, const FFixVec3& Facing)
{
	FSimShip& Ship = Ships.AddDefaulted_GetRef();
	Ship.Id = NextShipId++;
	Ship.Team = Team;
	Ship.Position = Position;
	Ship.Forward = Facing.IsZero() ? FFixVec3::UnitX() : Facing.Normalized();
	Ship.MaxSpeed = MaxSpeed;
	Ship.MaxAccel = MaxAccel;
	Ship.TurnRateDegPerSec = FFix::Max(FFix::Zero(), TurnRateDegPerSec);
	// 每 tick 最大轉角（弧度），上限 π/4 以確保 SinCosSmall 的精度
	const FFix StepRad = FFix::Min(SimAngle::DegToRad(Ship.TurnRateDegPerSec) / FFix::FromInt(TicksPerSecond), SimAngle::QuarterPi());
	SimAngle::SinCosSmall(StepRad, Ship.TurnSinPerTick, Ship.TurnCosPerTick);
	Ship.TurnStepRad = StepRad;
	Ship.Armor = Ship.MaxArmor = FFix::One(); // 只有移動數值的船（測試用）：裝甲 1、沒有武器與護盾
	return Ship.Id;
}

int32 FSimWorld::AddShip(int32 Team, const FFixVec3& Position, const FSimShipSpec& Spec, const FFixVec3& Facing)
{
	const int32 Id = AddShip(Team, Position, Spec.MaxSpeed, Spec.MaxAccel, Spec.TurnRateDegPerSec, Facing);
	FSimShip& Ship = Ships.Last();
	Ship.Armor = Ship.MaxArmor = Spec.Armor;
	Ship.Shield = Ship.ShieldMax = Spec.ShieldMax; // 開局護盾全滿
	Ship.ShieldRegenPerSec = Spec.ShieldRegenPerSec;
	Ship.ShieldRegenDelayTicks = Spec.ShieldRegenDelayTicks;
	Ship.bLargeShip = Spec.bLargeShip;
	for (const FSimWeaponMount& M : Spec.Weapons)
	{
		check(SpecTable.Weapons.IsValidIndex(M.WeaponIndex)); // 有武器的船必須先 SetSpecTable
		FSimWeaponState& W = Ship.Weapons.AddDefaulted_GetRef();
		W.WeaponIndex = M.WeaponIndex;
		W.Count = M.Count;
		W.Ammo = M.AmmoCapacity;
	}
	Ship.HullVolume = Spec.HullVolume;
	for (const FSimEquipmentMount& M : Spec.Equipment)
	{
		check(SpecTable.Equipment.IsValidIndex(M.EquipmentIndex)); // 有裝備的船必須先 SetSpecTable
		const FSimEquipmentSpec& E = SpecTable.Equipment[M.EquipmentIndex];
		if (M.Count <= 0)
		{
			continue;
		}
		switch (E.Effect) // 同種裝備多件時不疊加（取最大值）
		{
		case ESimEquipmentEffect::Decoy:
			Ship.DecoyChance = FFix::Max(Ship.DecoyChance, E.EffectValue);
			Ship.DecoyDurationTicks = FMath::Max(Ship.DecoyDurationTicks, E.EffectDurationTicks);
			Ship.DecoyCooldownTicks = FMath::Max(Ship.DecoyCooldownTicks, E.CooldownTicks);
			break;
		case ESimEquipmentEffect::Tractor:
			Ship.TractorRange = FFix::Max(Ship.TractorRange, E.EffectRange);
			Ship.TractorMaxHullVolume = FFix::Max(Ship.TractorMaxHullVolume, E.EffectValue);
			Ship.TractorCooldownTicks = FMath::Max(Ship.TractorCooldownTicks, E.CooldownTicks);
			break;
		case ESimEquipmentEffect::Jammer:
			Ship.JammerRange = FFix::Max(Ship.JammerRange, E.EffectRange);
			Ship.JammerChance = FFix::Max(Ship.JammerChance, E.EffectValue);
			break;
		case ESimEquipmentEffect::None:
			break;
		}
	}
	return Id;
}

const FSimShip* FSimWorld::FindShip(int32 Id) const
{
	return Ships.FindByPredicate([Id](const FSimShip& S) { return S.Id == Id; });
}

FSimShip* FSimWorld::FindShipMutable(int32 Id)
{
	return Ships.FindByPredicate([Id](const FSimShip& S) { return S.Id == Id; });
}

void FSimWorld::ApplyCommand(const FSimCommand& Command)
{
	FSimShip* Ship = FindShipMutable(Command.ShipId);
	if (!Ship)
	{
		return; // 船已不存在：各端一致地忽略
	}
	switch (Command.Type)
	{
	case ESimCommandType::MoveTo:
		if (Ship->MaxAccel.Raw <= 0)
		{
			break; // 無法自行移動（加速度 0，例：防禦衛星、貨櫃）：各端一致地忽略，避免永遠停在「有目標」狀態
		}
		Ship->bHasMoveTarget = true;
		Ship->MoveTarget = Command.Target;
		break;
	case ESimCommandType::Stop:
		Ship->bHasMoveTarget = false;
		break;
	case ESimCommandType::Attack:
		if (Command.TargetShipId == 0)
		{
			Ship->AttackTargetId = 0; // 取消指定，回到自動選目標
		}
		else if (const FSimShip* Target = FindShip(Command.TargetShipId); Target && Target->Team != Ship->Team)
		{
			Ship->AttackTargetId = Command.TargetShipId; // 只能指定敵艦；不存在或友艦的目標各端一致地忽略
		}
		break;
	case ESimCommandType::Tractor:
		if (Command.TargetShipId == 0)
		{
			if (Ship->TractorTargetId != 0)
			{
				Ship->TractorTargetId = 0; // 放開：開始充能
				Ship->TractorCooldown = Ship->TractorCooldownTicks;
			}
		}
		else if (Ship->TractorRange.Raw > 0 && Ship->TractorTargetId == 0 && Ship->TractorCooldown == 0 && !Ship->IsDisabled()
			&& Command.TargetShipId != Ship->Id)
		{
			const FSimShip* Target = FindShip(Command.TargetShipId);
			if (Target && (Target->Position - Ship->Position).Length() <= Ship->TractorRange)
			{
				Ship->TractorTargetId = Target->Id; // 敵友皆可；條件不符各端一致地忽略
				++CombatStats.TractorLocks;
			}
		}
		break;
	}
}

void FSimWorld::Integrate(FSimShip& Ship)
{
	const FFix Dt = DeltaTime();
	FFix TargetSpeed = FFix::Zero(); // 沒有目標（或已 Stop）時減速到 0
	// 牽引光束的影響（倍率 1 時與原本完全相同）
	const FFix MaxSpeed = Ship.SpeedMultiplier == FFix::One() ? Ship.MaxSpeed : Ship.MaxSpeed * Ship.SpeedMultiplier;

	if (Ship.bHasMoveTarget)
	{
		const FFixVec3 ToTarget = Ship.MoveTarget - Ship.Position;
		const FFix Distance = ToTarget.Length();
		const bool bOutsideArrive = Distance > ArriveDistance();

		// 1) 船頭朝目標方向轉動（受轉向率限制；轉向率被降低時以定點數重算這一 tick 的轉角）
		FFix Align = FFix::One(); // cos(船頭與目標方向的夾角)
		if (bOutsideArrive)
		{
			const FFixVec3 Dir = ToTarget / Distance;
			FFix SinStep = Ship.TurnSinPerTick, CosStep = Ship.TurnCosPerTick;
			if (Ship.TurnMultiplier != FFix::One())
			{
				SimAngle::SinCosSmall(Ship.TurnStepRad * Ship.TurnMultiplier, SinStep, CosStep);
			}
			Ship.Forward = RotateTowards(Ship.Forward, Dir, SinStep, CosStep);
			Align = Ship.Forward.Dot(Dir);
		}

		// 2) 到達：速度夠低，且「已在 0.1 公尺內」或「這一 tick 就會走到目標」→ 精確停在目標點。
		//    速度門檻至少涵蓋煞車曲線末段的速度（約 4 tick 的加速量）；太快就讓它衝過頭再轉回來，不瞬間煞停。
		const FFix StopSpeed = FFix::Max(ArriveSpeed(), Ship.MaxAccel * Dt * FFix::FromInt(4));
		if (Ship.Speed <= StopSpeed && (!bOutsideArrive || (Align >= ThrustAlignMin() && Ship.Speed * Dt >= Distance)))
		{
			Ship.Position = Ship.MoveTarget;
			Ship.Speed = FFix::Zero();
			Ship.Velocity = FFixVec3::Zero();
			Ship.bHasMoveTarget = false;
			return;
		}

		// 3) 期望速率：煞車曲線 × 對準程度（偏差 60° 以上不推進，0° 全速）
		if (bOutsideArrive)
		{
			// 離散時間的煞車曲線：每 tick 先更新速率、再以新速率移動時，
			// 以速率 k·a·Δt 起煞、之後每 tick 減 a·Δt，總移動距離 = a·Δt²·k(k+1)/2。
			// 解出「剛好在距離 d 停下」的速率：v = sqrt(2·a·d + (a·Δt/2)²) − a·Δt/2。
			// （連續時間公式 sqrt(2·a·d) 會讓速率越來越落後曲線，接近目標時衝過頭，只能掉頭回來。）
			const FFix HalfAccelStep = Ship.MaxAccel * Dt / FFix::FromInt(2);
			const FFix BrakeSpeed = (FFix::FromInt(2) * Ship.MaxAccel * Distance + HalfAccelStep * HalfAccelStep).Sqrt() - HalfAccelStep;
			const FFix Thrust = FFix::Max(FFix::Zero(), FFix::Min(FFix::One(), (Align - ThrustAlignMin()) * FFix::FromInt(2)));
			TargetSpeed = FFix::Min(MaxSpeed, BrakeSpeed) * Thrust;
		}
	}

	// 4) 速率朝期望速率靠近，每 tick 的變化量受最大加速度限制；只沿船頭方向前進
	const FFix MaxDeltaV = Ship.MaxAccel * Dt;
	Ship.Speed += FFix::Max(-MaxDeltaV, FFix::Min(MaxDeltaV, TargetSpeed - Ship.Speed));
	Ship.Velocity = Ship.Forward * Ship.Speed;
	Ship.Position += Ship.Velocity * Dt;
}

void FSimWorld::Step(TConstArrayView<FSimCommand> Commands, uint64 TickSeed)
{
	// 先更新本 tick 的亂數狀態：上一 tick 狀態 × tick 種子 × tick 編號（種子只來自指令流）
	RngState = SimRandom::Mix64(RngState ^ SimRandom::Mix64(TickSeed + static_cast<uint64>(Tick)));
	Random.State = RngState;

	for (const FSimCommand& Command : Commands)
	{
		ApplyCommand(Command);
	}
	UpdateEquipment(); // 牽引（決定拖行與速度倍率）、誘餌計時與釋放
	TArray<FFixVec3> Before;
	Before.Reserve(Ships.Num());
	for (FSimShip& Ship : Ships) // Ships 依 Id 遞增排列，迭代順序各端一致
	{
		Before.Add(Ship.Position);
		if (Ship.TowedById == 0) // 被拖行的船不自行移動
		{
			Integrate(Ship);
		}
	}
	ApplyTowing(Before);
	ResolveCombat(); // 移動之後：以本 tick 的新位置判定射程
	++Tick;
}

namespace
{
	struct FFnv1a
	{
		uint64 Hash = 14695981039346656037ull;

		void Add(uint64 V)
		{
			for (int32 i = 0; i < 8; ++i) // 固定以小端序逐位元組加入，與平台位元組序無關
			{
				Hash ^= (V >> (i * 8)) & 0xFF;
				Hash *= 1099511628211ull;
			}
		}
		void Add(int64 V) { Add(static_cast<uint64>(V)); }
		void Add(int32 V) { Add(static_cast<uint64>(static_cast<int64>(V))); }
		void Add(FFix V) { Add(V.Raw); }
		void Add(const FFixVec3& V) { Add(V.X); Add(V.Y); Add(V.Z); }
	};
}

uint64 FSimWorld::Checksum() const
{
	FFnv1a H;
	H.Add(Tick);
	H.Add(RngState); // 種子不一致時立刻反映在校驗碼，不必等到用到亂數才發現
	H.Add(static_cast<int32>(Ships.Num()));
	for (const FSimShip& S : Ships)
	{
		H.Add(S.Id);
		H.Add(S.Team);
		H.Add(S.Position);
		H.Add(S.Velocity);
		H.Add(S.MaxSpeed);
		H.Add(S.MaxAccel);
		H.Add(static_cast<int32>(S.bHasMoveTarget ? 1 : 0));
		H.Add(S.MoveTarget);
		H.Add(S.Forward);
		H.Add(S.Speed);
		H.Add(S.TurnRateDegPerSec);
		H.Add(S.Armor);
		H.Add(S.Shield);
		H.Add(S.ShieldRegenCooldown);
		H.Add(S.AttackTargetId);
		H.Add(S.DisabledTicks);
		H.Add(S.DisableImmuneTicks);
		H.Add(S.ImmunityOnRecover);
		H.Add(S.DecoyActiveTicks);
		H.Add(S.DecoyCooldown);
		H.Add(S.TractorTargetId);
		H.Add(S.TractorCooldown);
		H.Add(S.TowedById);
		H.Add(S.SpeedMultiplier);
		H.Add(S.TurnMultiplier);
		H.Add(static_cast<int32>(S.Weapons.Num()));
		for (const FSimWeaponState& W : S.Weapons)
		{
			H.Add(W.WeaponIndex);
			H.Add(W.Ammo);
			H.Add(W.Cooldown);
			H.Add(W.SalvoLeft);
			H.Add(W.SalvoTimer);
			H.Add(W.SalvoTargetId);
		}
	}
	H.Add(NextProjectileId);
	H.Add(static_cast<int32>(Projectiles.Num()));
	for (const FSimProjectile& P : Projectiles)
	{
		H.Add(P.Id);
		H.Add(P.Team);
		H.Add(P.OwnerShipId);
		H.Add(P.WeaponIndex);
		H.Add(P.TargetShipId);
		H.Add(P.Position);
		H.Add(P.LastTargetPosition);
		H.Add(P.HitPoints);
		H.Add(P.TicksLeft);
		H.Add(static_cast<int32>((P.bTorpedo ? 1 : 0) | (P.bLockLost ? 2 : 0) | (P.bJamChecked ? 4 : 0) | (P.bDecoyChecked ? 8 : 0)));
		H.Add(P.Direction);
		H.Add(P.LockLostTicks);
		H.Add(P.LockCount);
	}
	return H.Hash;
}
