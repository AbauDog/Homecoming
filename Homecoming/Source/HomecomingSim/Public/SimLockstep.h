// lockstep(確定性鎖步) 的指令緩衝與推進（GDD §15.1）。
//
// 流程：
//   玩家下指令 → 送給主機 → 主機的 FSimCommandScheduler 排定生效 tick（目前 tick + 輸入延遲 2～3 tick）
//   → 主機每個 tick 封存一個 FSimTickInput（即使沒有指令也要送）並廣播
//   → 每台電腦（包括主機自己）的 FSimLockstepRunner 收到目前 tick 的指令包才推進。
// 主機不是遊戲權威，只負責「排序」；全場統一的輸入延遲讓主機沒有搶先的優勢。
// 回放 = 初始設定 + 全部 FSimTickInput（指令流）。
//
// 這裡只依賴 Core，不處理網路傳輸；收送由上層負責。
#pragma once

#include "SimWorld.h"

/** 某一個 tick 生效的全部指令（主機排序後廣播；各端必須完全相同）。 */
struct FSimTickInput
{
	int64 Tick = 0;
	uint64 Seed = 0;               // tick 種子（主機產生；各端用同一個值，見 FSimWorld::Step）
	TArray<FSimCommand> Commands;
};

/** 主機端：收集各玩家的指令，排定生效 tick，並以決定性的順序打包。 */
class HOMECOMINGSIM_API FSimCommandScheduler
{
public:
	/** GDD §15.1：全場統一 2～3 tick 輸入緩衝。 */
	static constexpr int32 DefaultInputDelayTicks = 2;

	explicit FSimCommandScheduler(int32 InInputDelayTicks = DefaultInputDelayTicks);

	int32 GetInputDelayTicks() const { return InputDelayTicks; }

	/**
	 * 收到玩家在 IssuedAtTick 下達的指令；回傳排定的生效 tick。
	 * 生效 tick = IssuedAtTick + 輸入延遲；若該 tick 已封存（指令太晚送達），順延到下一個未封存的 tick。
	 */
	int64 Submit(int64 IssuedAtTick, const FSimCommand& Command);

	/**
	 * 封存並取出 Tick 的指令包，必須依序封存（Tick = 上次封存 + 1）。
	 * 排序：玩家 ID 遞增；同一玩家依送達主機的順序。不同玩家指令送達的先後不影響結果。
	 * Seed = 這個 tick 的種子：由主機自行產生（可以用非決定性來源，例如硬體亂數），
	 * 因為它會隨指令包廣播，各端拿到的是同一個值。
	 */
	FSimTickInput Seal(int64 Tick, uint64 Seed = 0);

	/** 最後封存的 tick（尚未封存過為 -1）。 */
	int64 GetSealedThrough() const { return SealedThrough; }

private:
	struct FPending
	{
		int64 Tick = 0;
		int64 Sequence = 0; // 送達主機的順序
		FSimCommand Command;
	};

	int32 InputDelayTicks;
	int64 SealedThrough = -1;
	int64 NextSequence = 0;
	TArray<FPending> Pending;
};

/** 每台電腦各一個：持有模擬世界，收到目前 tick 的指令包才推進。 */
class HOMECOMINGSIM_API FSimLockstepRunner
{
public:
	/** 保留最近多少個 tick 的校驗碼（30 秒），供各端比對 desync。 */
	static constexpr int32 ChecksumHistoryTicks = FSimWorld::TicksPerSecond * 30;

	/** 開局前建立初始場景用（加入船艦等）；各端的初始設定必須相同。開始推進後不要再直接修改。 */
	FSimWorld& GetWorldForSetup() { return World; }
	const FSimWorld& GetWorld() const { return World; }
	int64 GetTick() const { return World.GetTick(); }

	/**
	 * 收到主機廣播的指令包；可以不照順序送達。
	 * 已執行過的 tick、或同一 tick 重複送達 → 回傳 false 並忽略。
	 */
	bool ReceiveTickInput(const FSimTickInput& Input);

	/** 目前 tick 的指令包已到 → 推進一個 tick 並回傳 true；還沒到 → 不推進（等待主機），回傳 false。 */
	bool TryAdvance();

	/** 已執行 tick 結束時的校驗碼（只保留最近 ChecksumHistoryTicks 個）；沒有則回傳 false。 */
	bool GetChecksumAt(int64 Tick, uint64& OutChecksum) const;

	/** 已收到、尚未執行的指令包數量。 */
	int32 NumBufferedInputs() const { return Buffered.Num(); }

private:
	FSimWorld World;
	TMap<int64, FSimTickInput> Buffered;        // Tick → 該 tick 的指令包
	TMap<int64, uint64> ChecksumHistory;        // Tick → 該 tick 執行後的校驗碼
};
