// 模擬核心自動化測試。執行方式（不需要顯示卡）：
//   UnrealEditor-Cmd.exe Homecoming.uproject -ExecCmds="Automation RunTests Homecoming.Sim;Quit" -nullrhi -unattended
#include "Misc/AutomationTest.h"
#include "SimWorld.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags SimTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;

	/** 建立固定的測試場景：兩隊各 25 艘，排成方陣。 */
	void BuildScenario(FSimWorld& World)
	{
		for (int32 Team = 0; Team < 2; ++Team)
		{
			for (int32 i = 0; i < 25; ++i)
			{
				const FFixVec3 Pos = FFixVec3::FromInt((i % 5) * 50, (i / 5) * 50, Team * 3000);
				World.AddShip(Team, Pos, FFix::FromInt(30 + i), FFix::FromRatio(15 + i, 2));
			}
		}
	}

	/** 固定的指令腳本：第 t tick 要送出的指令（模擬兩位玩家的操作）。 */
	TArray<FSimCommand> ScriptedCommands(int64 Tick, int32 TargetNudgeRaw)
	{
		TArray<FSimCommand> Out;
		if (Tick == 0)
		{
			for (int32 Id = 1; Id <= 25; ++Id)
			{
				FFixVec3 T = FFixVec3::FromInt(1000 + Id * 10, -500, 1500);
				T.X.Raw += TargetNudgeRaw; // 敏感度測試用：只改 1 個 raw 單位
				Out.Add(FSimCommand::MoveTo(0, Id, T));
			}
		}
		if (Tick == 40)
		{
			for (int32 Id = 26; Id <= 50; ++Id)
			{
				Out.Add(FSimCommand::MoveTo(1, Id, FFixVec3::FromInt(1200, -400, 1600 + Id)));
			}
		}
		if (Tick == 300)
		{
			Out.Add(FSimCommand::Stop(0, 3));
			Out.Add(FSimCommand::MoveTo(1, 30, FFixVec3::FromInt(-800, 200, 0)));
		}
		return Out;
	}

	/** 跑完整腳本，回傳每個 tick 結束時的校驗碼。 */
	TArray<uint64> RunScript(int32 Ticks, int32 TargetNudgeRaw = 0)
	{
		FSimWorld World;
		BuildScenario(World);
		TArray<uint64> Sums;
		Sums.Reserve(Ticks);
		for (int32 t = 0; t < Ticks; ++t)
		{
			const TArray<FSimCommand> Cmds = ScriptedCommands(World.GetTick(), TargetNudgeRaw);
			World.Step(Cmds);
			Sums.Add(World.Checksum());
		}
		return Sums;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFixedArithmeticTest, "Homecoming.Sim.Fixed.Arithmetic", SimTestFlags)
bool FSimFixedArithmeticTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("3 × 4"), (FFix::FromInt(3) * FFix::FromInt(4)).Raw, FFix::FromInt(12).Raw);
	TestEqual(TEXT("-1.5 × 2"), (FFix::FromRatio(-3, 2) * FFix::FromInt(2)).Raw, FFix::FromInt(-3).Raw);
	TestEqual(TEXT("7 ÷ 2"), (FFix::FromInt(7) / FFix::FromInt(2)).Raw, FFix::FromRatio(7, 2).Raw);
	TestEqual(TEXT("1/20 秒（向零取整）"), FFix::FromRatio(1, 20).Raw, int64(3276));
	TestEqual(TEXT("-7 ÷ 2 向零取整"), FFix::FromRatio(-7, 2).Raw, int64(-229376));
	TestEqual(TEXT("√16"), FFix::FromInt(16).Sqrt().Raw, FFix::FromInt(4).Raw);
	TestEqual(TEXT("√2（floor）"), FFix::FromInt(2).Sqrt().Raw, int64(92681));
	TestEqual(TEXT("√負數 = 0"), FFix::FromInt(-4).Sqrt().Raw, int64(0));
	TestEqual(TEXT("|(3,4,0)| = 5"), FFixVec3::FromInt(3, 4, 0).Length().Raw, FFix::FromInt(5).Raw);
	TestEqual(TEXT("|(-3,0,-4)| = 5"), FFixVec3::FromInt(-3, 0, -4).Length().Raw, FFix::FromInt(5).Raw);
	// 大座標不溢位：|(1e6, 1e6, 1e6)| = 1,732,050.807...
	TestEqual(TEXT("大座標長度"), FFixVec3::FromInt(1000000, 1000000, 1000000).Length().Raw / FFix::OneRaw, int64(1732050));
	TestEqual(TEXT("大數乘法 100000 × 50000"), (FFix::FromInt(100000) * FFix::FromInt(50000)).Raw, FFix::FromInt(5000000000).Raw);
	TestEqual(TEXT("載入轉換 0.7"), FFix::FromDoubleAtLoad(0.7).Raw, int64(45875));
	TestEqual(TEXT("ClampLength"), FFixVec3::FromInt(30, 40, 0).ClampLength(FFix::FromInt(5)).Length().Raw, FFix::FromInt(5).Raw);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeterminismSameInputTest, "Homecoming.Sim.Determinism.SameInputSameChecksum", SimTestFlags)
bool FSimDeterminismSameInputTest::RunTest(const FString& Parameters)
{
	const TArray<uint64> A = RunScript(1200); // 60 秒
	const TArray<uint64> B = RunScript(1200);
	for (int32 t = 0; t < A.Num(); ++t)
	{
		if (A[t] != B[t])
		{
			AddError(FString::Printf(TEXT("第 %d tick 校驗碼不同：%016llx vs %016llx"), t, A[t], B[t]));
			return false;
		}
	}
	AddInfo(FString::Printf(TEXT("1200 tick 全部一致；最終校驗碼 %016llx"), A.Last()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeterminismGoldenTest, "Homecoming.Sim.Determinism.GoldenChecksum", SimTestFlags)
bool FSimDeterminismGoldenTest::RunTest(const FString& Parameters)
{
	// 跨電腦／跨編譯器的確定性驗證：任何機器跑同一腳本 1200 tick，都必須得到這個值。
	// 值不同 = 這台機器的模擬結果和第一台不一致（連線會 desync）。
	// 只有「刻意修改模擬規則或測試腳本」時才能更新此值，並在提交說明中註明原因。
	// 2026-11-27 第一台（i5-8500、MSVC 14.50.35740）產生。
	constexpr uint64 Golden = 0xcebd0cfcecbb4e37ull;
	const uint64 Actual = RunScript(1200).Last();
	if (Actual != Golden)
	{
		AddError(FString::Printf(TEXT("校驗碼 %016llx ≠ 標準答案 %016llx：本機模擬結果與基準機器不一致"), Actual, Golden));
		return false;
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeterminismSensitivityTest, "Homecoming.Sim.Determinism.ChecksumDetectsChange", SimTestFlags)
bool FSimDeterminismSensitivityTest::RunTest(const FString& Parameters)
{
	// 只把一個目標座標改 1 個 raw 單位（約 0.000015 公尺），校驗碼必須不同：
	// 證明校驗碼真的會抓到 desync，而不是永遠相同。
	const TArray<uint64> A = RunScript(200);
	const TArray<uint64> B = RunScript(200, 1);
	TestNotEqual(TEXT("第 1 tick 起校驗碼不同"), A[0], B[0]);
	TestNotEqual(TEXT("最終校驗碼不同"), A.Last(), B.Last());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementArriveTest, "Homecoming.Sim.Movement.ArrivesAndStops", SimTestFlags)
bool FSimMovementArriveTest::RunTest(const FString& Parameters)
{
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(30), FFix::FromInt(15));
	const FFixVec3 Target = FFixVec3::FromInt(1000, 200, -300);
	World.Step({ FSimCommand::MoveTo(0, Id, Target) });

	FFix MaxSeenSpeed;
	for (int32 t = 0; t < 20 * 120 && World.FindShip(Id)->bHasMoveTarget; ++t)
	{
		World.Step({});
		MaxSeenSpeed = FFix::Max(MaxSeenSpeed, World.FindShip(Id)->Velocity.Length());
	}
	const FSimShip* Ship = World.FindShip(Id);
	TestFalse(TEXT("120 秒內到達"), Ship->bHasMoveTarget);
	TestTrue(TEXT("精確停在目標點"), Ship->Position == Target);
	TestTrue(TEXT("停止後速度為 0"), Ship->Velocity.IsZero());
	TestTrue(TEXT("速度不超過上限（容許 1/1000）"), MaxSeenSpeed <= FFix::FromInt(30) + FFix::FromRatio(1, 1000));
	AddInfo(FString::Printf(TEXT("到達 tick=%lld（%.2f 秒），最高速度 %.3f"), World.GetTick(), World.GetTick() / 20.0, MaxSeenSpeed.ToDoubleForDisplay()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimMovementStopTest, "Homecoming.Sim.Movement.StopCommandDecelerates", SimTestFlags)
bool FSimMovementStopTest::RunTest(const FString& Parameters)
{
	FSimWorld World;
	const int32 Id = World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(30), FFix::FromInt(15));
	World.Step({ FSimCommand::MoveTo(0, Id, FFixVec3::FromInt(100000, 0, 0)) });
	for (int32 t = 0; t < 60; ++t) { World.Step({}); }
	World.Step({ FSimCommand::Stop(0, Id) });
	for (int32 t = 0; t < 60; ++t) { World.Step({}); } // 30÷15 = 2 秒可停下，給 3 秒
	TestTrue(TEXT("Stop 後 3 秒內停下"), World.FindShip(Id)->Velocity.IsZero());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
