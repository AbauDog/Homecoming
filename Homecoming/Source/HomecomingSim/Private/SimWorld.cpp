#include "SimWorld.h"

int32 FSimWorld::AddShip(int32 Team, const FFixVec3& Position, FFix MaxSpeed, FFix MaxAccel)
{
	FSimShip& Ship = Ships.AddDefaulted_GetRef();
	Ship.Id = NextShipId++;
	Ship.Team = Team;
	Ship.Position = Position;
	Ship.MaxSpeed = MaxSpeed;
	Ship.MaxAccel = MaxAccel;
	return Ship.Id;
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
		Ship->bHasMoveTarget = true;
		Ship->MoveTarget = Command.Target;
		break;
	case ESimCommandType::Stop:
		Ship->bHasMoveTarget = false;
		break;
	}
}

void FSimWorld::Integrate(FSimShip& Ship)
{
	const FFix Dt = DeltaTime();
	FFixVec3 DesiredVelocity = FFixVec3::Zero();

	if (Ship.bHasMoveTarget)
	{
		const FFixVec3 ToTarget = Ship.MoveTarget - Ship.Position;
		const FFix Distance = ToTarget.Length();
		if (Distance <= ArriveDistance() && Ship.Velocity.Length() <= ArriveSpeed())
		{
			// 到達：精確停在目標點（避免在目標附近來回抖動）
			Ship.Position = Ship.MoveTarget;
			Ship.Velocity = FFixVec3::Zero();
			Ship.bHasMoveTarget = false;
			return;
		}
		if (Distance.Raw > 0)
		{
			// 煞車曲線：在距離 d 內以加速度 a 停下的最大速度 = sqrt(2·a·d)
			const FFix BrakeSpeed = (FFix::FromInt(2) * Ship.MaxAccel * Distance).Sqrt();
			const FFix DesiredSpeed = FFix::Min(Ship.MaxSpeed, BrakeSpeed);
			DesiredVelocity = ToTarget * DesiredSpeed / Distance;
		}
	}

	// 速度朝期望速度靠近，每 tick 的變化量受最大加速度限制
	const FFixVec3 DeltaV = (DesiredVelocity - Ship.Velocity).ClampLength(Ship.MaxAccel * Dt);
	Ship.Velocity += DeltaV;
	Ship.Position += Ship.Velocity * Dt;
}

void FSimWorld::Step(TConstArrayView<FSimCommand> Commands)
{
	for (const FSimCommand& Command : Commands)
	{
		ApplyCommand(Command);
	}
	for (FSimShip& Ship : Ships) // Ships 依 Id 遞增排列，迭代順序各端一致
	{
		Integrate(Ship);
	}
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
	}
	return H.Hash;
}
