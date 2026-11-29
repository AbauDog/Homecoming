// lockstep(確定性鎖步) 指令緩衝測試：輸入延遲、等待主機、亂序送達、指令順序、主機與客戶端同步、回放。
#include "Misc/AutomationTest.h"
#include "SimLockstep.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags LockstepTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	/** 各端相同的初始場景：比賽種子＋兩隊各 10 艘。 */
	void BuildLockstepScenario(FSimWorld& World)
	{
		World.SetMatchSeed(0xC0FFEEull);
		for (int32 Team = 0; Team < 2; ++Team)
		{
			for (int32 i = 0; i < 10; ++i)
			{
				World.AddShip(Team, FFixVec3::FromInt(i * 40, Team * 2000, 0), FFix::FromInt(20 + i), FFix::FromInt(5 + i), FFix::FromInt(30 + i * 10));
			}
		}
	}

	/** 主機在 Tick 收到的玩家指令（模擬兩位玩家的操作；玩家 1 的指令晚 1 tick 才送到主機）。 */
	void SubmitScripted(FSimCommandScheduler& Scheduler, int64 Tick)
	{
		if (Tick == 3)
		{
			for (int32 Id = 1; Id <= 10; ++Id) { Scheduler.Submit(Tick, FSimCommand::MoveTo(0, Id, FFixVec3::FromInt(800, 1000 + Id * 20, 300))); }
		}
		if (Tick == 11) // 玩家 1 在自己的第 10 tick 下達，第 11 tick 才送到主機
		{
			for (int32 Id = 11; Id <= 20; ++Id) { Scheduler.Submit(10, FSimCommand::MoveTo(1, Id, FFixVec3::FromInt(700, 900, -200 - Id))); }
		}
		if (Tick == 200)
		{
			Scheduler.Submit(Tick, FSimCommand::Stop(0, 4));
			Scheduler.Submit(Tick - 1, FSimCommand::MoveTo(1, 15, FFixVec3::FromInt(-500, 0, 0)));
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLockstepInputDelayTest, "Homecoming.Sim.Lockstep.InputDelay", LockstepTestFlags)
bool FLockstepInputDelayTest::RunTest(const FString& Parameters)
{
	FSimCommandScheduler Scheduler(2);
	FSimLockstepRunner Runner;
	const int32 Id = Runner.GetWorldForSetup().AddShip(0, FFixVec3::Zero(), FFix::FromInt(10), FFix::FromInt(5), FFix::FromInt(90));

	for (int64 T = 0; T <= 7; ++T)
	{
		if (T == 5)
		{
			TestEqual(TEXT("第 5 tick 下達 → 第 7 tick 生效"), Scheduler.Submit(T, FSimCommand::MoveTo(0, Id, FFixVec3::FromInt(100, 0, 0))), int64(7));
		}
		Runner.ReceiveTickInput(Scheduler.Seal(T));
		if (T == 7)
		{
			TestFalse(TEXT("執行第 7 tick 之前還沒有移動目標"), Runner.GetWorld().FindShip(Id)->bHasMoveTarget);
		}
		TestTrue(TEXT("指令包已到即可推進"), Runner.TryAdvance());
	}
	TestTrue(TEXT("執行第 7 tick 後才有移動目標"), Runner.GetWorld().FindShip(Id)->bHasMoveTarget);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLockstepWaitTest, "Homecoming.Sim.Lockstep.WaitsAndReorders", LockstepTestFlags)
bool FLockstepWaitTest::RunTest(const FString& Parameters)
{
	FSimLockstepRunner Runner;
	Runner.GetWorldForSetup().AddShip(0, FFixVec3::Zero(), FFix::FromInt(10), FFix::FromInt(5), FFix::FromInt(90));
	auto Input = [](int64 Tick) { FSimTickInput I; I.Tick = Tick; return I; };

	TestFalse(TEXT("沒有指令包時不推進"), Runner.TryAdvance());
	TestEqual(TEXT("tick 仍是 0"), Runner.GetTick(), int64(0));

	TestTrue(TEXT("先收到第 1 tick（亂序）"), Runner.ReceiveTickInput(Input(1)));
	TestFalse(TEXT("第 0 tick 還沒到：仍然等待"), Runner.TryAdvance());
	TestTrue(TEXT("收到第 0 tick"), Runner.ReceiveTickInput(Input(0)));
	TestTrue(TEXT("推進第 0 tick"), Runner.TryAdvance());
	TestTrue(TEXT("接著推進第 1 tick"), Runner.TryAdvance());
	TestFalse(TEXT("第 2 tick 還沒到"), Runner.TryAdvance());

	TestTrue(TEXT("收到第 2 tick"), Runner.ReceiveTickInput(Input(2)));
	TestFalse(TEXT("同一 tick 重複送達：忽略"), Runner.ReceiveTickInput(Input(2)));
	TestFalse(TEXT("已執行過的 tick：忽略"), Runner.ReceiveTickInput(Input(0)));
	TestEqual(TEXT("緩衝中 1 個指令包"), Runner.NumBufferedInputs(), 1);

	uint64 Sum = 0;
	TestTrue(TEXT("可以查到第 1 tick 的校驗碼"), Runner.GetChecksumAt(1, Sum));
	TestFalse(TEXT("還沒執行的第 2 tick 沒有校驗碼"), Runner.GetChecksumAt(2, Sum));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLockstepLateCommandTest, "Homecoming.Sim.Lockstep.LateCommandDeferred", LockstepTestFlags)
bool FLockstepLateCommandTest::RunTest(const FString& Parameters)
{
	FSimCommandScheduler Scheduler(2);
	for (int64 T = 0; T <= 7; ++T) { Scheduler.Seal(T); }
	// 玩家在第 5 tick 下達（應在第 7 tick 生效），但送到主機時第 7 tick 已封存 → 順延到第 8 tick
	TestEqual(TEXT("太晚送達的指令順延到下一個未封存的 tick"), Scheduler.Submit(5, FSimCommand::Stop(0, 1)), int64(8));
	TestEqual(TEXT("第 8 tick 的指令包包含它"), Scheduler.Seal(8).Commands.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLockstepOrderTest, "Homecoming.Sim.Lockstep.ArrivalOrderIndependent", LockstepTestFlags)
bool FLockstepOrderTest::RunTest(const FString& Parameters)
{
	const FSimCommand P0a = FSimCommand::MoveTo(0, 1, FFixVec3::FromInt(1, 0, 0));
	const FSimCommand P0b = FSimCommand::MoveTo(0, 1, FFixVec3::FromInt(2, 0, 0));
	const FSimCommand P1 = FSimCommand::MoveTo(1, 2, FFixVec3::FromInt(3, 0, 0));

	// 兩種送達順序：玩家 1 先到 vs 玩家 0 先到；同一玩家的 a 一定在 b 之前
	FSimCommandScheduler A(2), B(2);
	A.Submit(0, P1); A.Submit(0, P0a); A.Submit(0, P0b);
	B.Submit(0, P0a); B.Submit(0, P1); B.Submit(0, P0b);
	A.Seal(0); A.Seal(1); B.Seal(0); B.Seal(1);
	const FSimTickInput IA = A.Seal(2);
	const FSimTickInput IB = B.Seal(2);

	if (!TestEqual(TEXT("指令數量"), IA.Commands.Num(), 3) || !TestEqual(TEXT("指令數量（另一種順序）"), IB.Commands.Num(), 3))
	{
		return false;
	}
	for (int32 i = 0; i < 3; ++i)
	{
		TestTrue(FString::Printf(TEXT("第 %d 條指令相同（不受送達先後影響）"), i), IA.Commands[i].PlayerId == IB.Commands[i].PlayerId && IA.Commands[i].Target == IB.Commands[i].Target);
	}
	TestTrue(TEXT("順序：玩家 0 的 a、b，再來玩家 1"), IA.Commands[0].Target == P0a.Target && IA.Commands[1].Target == P0b.Target && IA.Commands[2].PlayerId == 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLockstepSyncTest, "Homecoming.Sim.Lockstep.HostAndPeersStayInSync", LockstepTestFlags)
bool FLockstepSyncTest::RunTest(const FString& Parameters)
{
	// 主機 + 兩台客戶端：客戶端 A 晚 2 tick 收到指令包；客戶端 B 晚 1～4 tick 且亂序收到。
	// 三端每個 tick 的校驗碼必須完全相同；再用錄下的指令流回放，結果也必須相同。
	constexpr int64 HostTicks = 600; // 30 秒
	FSimCommandScheduler Scheduler(3);
	FSimLockstepRunner Host, PeerA, PeerB;
	BuildLockstepScenario(Host.GetWorldForSetup());
	BuildLockstepScenario(PeerA.GetWorldForSetup());
	BuildLockstepScenario(PeerB.GetWorldForSetup());

	struct FInFlight { int64 DeliverAt; FSimTickInput Input; };
	TArray<FInFlight> ToA, ToB;
	TArray<FSimTickInput> Recorded;
	int32 PeerBStalls = 0;

	auto Deliver = [](TArray<FInFlight>& Queue, FSimLockstepRunner& Peer, int64 Now)
	{
		for (int32 i = Queue.Num() - 1; i >= 0; --i)
		{
			if (Queue[i].DeliverAt <= Now) { Peer.ReceiveTickInput(Queue[i].Input); Queue.RemoveAt(i); }
		}
		while (Peer.TryAdvance()) {}
	};

	for (int64 T = 0; T < HostTicks; ++T)
	{
		SubmitScripted(Scheduler, T);
		const FSimTickInput Input = Scheduler.Seal(T, SimRandom::Mix64(static_cast<uint64>(T) * 31337)); // 主機每 tick 產生的種子
		Recorded.Add(Input);
		Host.ReceiveTickInput(Input);
		TestTrue(TEXT("主機自己的指令包立刻可用"), Host.TryAdvance());
		ToA.Add({ T + 2, Input });
		ToB.Add({ T + 1 + (T * 7 % 4), Input }); // 1～4 tick 的延遲，造成亂序
		Deliver(ToA, PeerA, T);
		const int64 BBefore = PeerB.GetTick();
		Deliver(ToB, PeerB, T);
		if (PeerB.GetTick() == BBefore) { ++PeerBStalls; }
	}
	Deliver(ToA, PeerA, HostTicks + 10);
	Deliver(ToB, PeerB, HostTicks + 10);

	TestEqual(TEXT("客戶端 A 追上主機"), PeerA.GetTick(), Host.GetTick());
	TestEqual(TEXT("客戶端 B 追上主機"), PeerB.GetTick(), Host.GetTick());
	int32 Mismatch = 0;
	for (int64 T = 0; T < HostTicks; ++T)
	{
		uint64 H = 0, A = 0, B = 0;
		if (!Host.GetChecksumAt(T, H) || !PeerA.GetChecksumAt(T, A) || !PeerB.GetChecksumAt(T, B) || H != A || H != B)
		{
			if (Mismatch++ < 3) { AddError(FString::Printf(TEXT("第 %lld tick 校驗碼不一致：主機 %016llx、A %016llx、B %016llx"), T, H, A, B)); }
		}
	}
	TestEqual(TEXT("三端每個 tick 的校驗碼都相同"), Mismatch, 0);

	// 回放：只用初始設定 + 錄下的指令流
	FSimLockstepRunner Replay;
	BuildLockstepScenario(Replay.GetWorldForSetup());
	for (const FSimTickInput& Input : Recorded) { Replay.ReceiveTickInput(Input); }
	while (Replay.TryAdvance()) {}
	TestEqual(TEXT("回放後的校驗碼與主機相同（指令包含 tick 種子）"), Replay.GetWorld().Checksum(), Host.GetWorld().Checksum());
	TestEqual(TEXT("回放後的亂數狀態與主機相同"), Replay.GetWorld().GetRandom().State, Host.GetWorld().GetRandom().State);

	AddInfo(FString::Printf(TEXT("%lld tick 三端一致；客戶端 B 因亂序等待 %d 次；最終校驗碼 %016llx"), HostTicks, PeerBStalls, Host.GetWorld().Checksum()));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
