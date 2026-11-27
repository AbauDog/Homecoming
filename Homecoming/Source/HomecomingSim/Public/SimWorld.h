// 確定性模擬世界：每秒 20 tick，所有狀態只能透過「指令」改變。
//
// lockstep(確定性鎖步) 流程：各玩家把指令（tick 編號 + 玩家 + 內容）送給主機 →
// 主機排序後廣播 → 每台電腦用同一串指令推進同一個 FSimWorld → 每 tick 比對 Checksum。
// 這裡只負責「推進」與「校驗碼」；網路與指令排序由上層處理。
#pragma once

#include "SimVec.h"

/** 模擬中的一艘船（目前只有移動；戰鬥屬性在第 3 步加入）。 */
struct FSimShip
{
	int32 Id = 0;
	int32 Team = 0;
	FFixVec3 Position;
	FFixVec3 Velocity;
	FFix MaxSpeed;   // 公尺/秒
	FFix MaxAccel;   // 公尺/秒²
	bool bHasMoveTarget = false;
	FFixVec3 MoveTarget;
};

enum class ESimCommandType : uint8
{
	MoveTo,
	Stop,
};

/** 玩家（或電腦玩家）下達的指令；這是唯一會改變模擬狀態的輸入。 */
struct FSimCommand
{
	int32 PlayerId = 0;
	ESimCommandType Type = ESimCommandType::MoveTo;
	int32 ShipId = 0;
	FFixVec3 Target;

	static FSimCommand MoveTo(int32 InPlayer, int32 InShip, const FFixVec3& InTarget)
	{
		FSimCommand C; C.PlayerId = InPlayer; C.Type = ESimCommandType::MoveTo; C.ShipId = InShip; C.Target = InTarget; return C;
	}
	static FSimCommand Stop(int32 InPlayer, int32 InShip)
	{
		FSimCommand C; C.PlayerId = InPlayer; C.Type = ESimCommandType::Stop; C.ShipId = InShip; return C;
	}
};

class HOMECOMINGSIM_API FSimWorld
{
public:
	static constexpr int32 TicksPerSecond = 20;
	/** 每 tick 的時間（1/20 秒）。 */
	static FFix DeltaTime() { return FFix::FromRatio(1, TicksPerSecond); }

	/** 加入船艦，回傳船艦 Id（依加入順序遞增，確保各端一致）。 */
	int32 AddShip(int32 Team, const FFixVec3& Position, FFix MaxSpeed, FFix MaxAccel);

	/**
	 * 推進一個 tick。Commands = 本 tick 生效的指令，依傳入順序套用
	 * （順序由主機決定並廣播，各端必須相同）。
	 */
	void Step(TConstArrayView<FSimCommand> Commands);

	/** 全部模擬狀態的 64 位元校驗碼（FNV-1a）；兩端同一 tick 的值必須相同。 */
	uint64 Checksum() const;

	int64 GetTick() const { return Tick; }
	const TArray<FSimShip>& GetShips() const { return Ships; }
	const FSimShip* FindShip(int32 Id) const;

	/** 到達判定距離：距離目標小於此值且速度夠小時，直接停在目標點。 */
	static FFix ArriveDistance() { return FFix::FromRatio(1, 10); }
	static FFix ArriveSpeed() { return FFix::FromRatio(1, 2); }

private:
	FSimShip* FindShipMutable(int32 Id);
	void ApplyCommand(const FSimCommand& Command);
	static void Integrate(FSimShip& Ship);

	int64 Tick = 0;
	int32 NextShipId = 1;
	TArray<FSimShip> Ships;
};
