#include "SimLockstep.h"

FSimCommandScheduler::FSimCommandScheduler(int32 InInputDelayTicks)
	: InputDelayTicks(FMath::Max(1, InInputDelayTicks))
{
}

int64 FSimCommandScheduler::Submit(int64 IssuedAtTick, const FSimCommand& Command)
{
	const int64 Tick = FMath::Max(IssuedAtTick + InputDelayTicks, SealedThrough + 1);
	FPending& P = Pending.AddDefaulted_GetRef();
	P.Tick = Tick;
	P.Sequence = NextSequence++;
	P.Command = Command;
	return Tick;
}

FSimTickInput FSimCommandScheduler::Seal(int64 Tick, uint64 Seed)
{
	check(Tick == SealedThrough + 1); // 必須依序封存，否則會有 tick 沒有被廣播
	SealedThrough = Tick;

	TArray<FPending> Due;
	for (int32 i = Pending.Num() - 1; i >= 0; --i)
	{
		if (Pending[i].Tick == Tick)
		{
			Due.Add(Pending[i]);
			Pending.RemoveAtSwap(i);
		}
	}
	// 決定性的順序：玩家 ID 遞增，同一玩家依送達順序（Sequence 唯一，排序結果不受排序演算法影響）
	Due.Sort([](const FPending& A, const FPending& B)
	{
		return A.Command.PlayerId != B.Command.PlayerId ? A.Command.PlayerId < B.Command.PlayerId : A.Sequence < B.Sequence;
	});

	FSimTickInput Input;
	Input.Tick = Tick;
	Input.Seed = Seed;
	Input.Commands.Reserve(Due.Num());
	for (const FPending& P : Due)
	{
		Input.Commands.Add(P.Command);
	}
	return Input;
}

bool FSimLockstepRunner::ReceiveTickInput(const FSimTickInput& Input)
{
	if (Input.Tick < World.GetTick() || Buffered.Contains(Input.Tick))
	{
		return false; // 已執行過或重複送達：忽略（主機重送時不會重複套用）
	}
	Buffered.Add(Input.Tick, Input);
	return true;
}

bool FSimLockstepRunner::TryAdvance()
{
	const int64 Tick = World.GetTick();
	FSimTickInput Input;
	if (!Buffered.RemoveAndCopyValue(Tick, Input))
	{
		return false; // 主機的指令包還沒到：等待，不能自己猜
	}
	World.Step(Input.Commands, Input.Seed);

	ChecksumHistory.Add(Tick, World.Checksum());
	ChecksumHistory.Remove(Tick - ChecksumHistoryTicks);
	return true;
}

bool FSimLockstepRunner::GetChecksumAt(int64 Tick, uint64& OutChecksum) const
{
	if (const uint64* Found = ChecksumHistory.Find(Tick))
	{
		OutChecksum = *Found;
		return true;
	}
	return false;
}
