// 確定性亂數測試：參考值（跨平台一致）、分布、以鍵取值、種子只來自指令流。
#include "Misc/AutomationTest.h"
#include "SimWorld.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr EAutomationTestFlags RandomTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRandomKnownValuesTest, "Homecoming.Sim.Random.KnownValues", RandomTestFlags)
bool FSimRandomKnownValuesTest::RunTest(const FString& Parameters)
{
	// SplitMix64 的公開參考值（用 Python 獨立算出）：任何平台、編譯器都必須相同
	TestEqual(TEXT("Mix64(0)"), SimRandom::Mix64(0), 0xe220a8397b1dcdafull);
	TestEqual(TEXT("Mix64(1)"), SimRandom::Mix64(1), 0x910a2dec89025cc1ull);
	TestEqual(TEXT("Mix64(0x123456789abcdef0)"), SimRandom::Mix64(0x123456789abcdef0ull), 0x161922c645ce50e8ull);
	TestEqual(TEXT("SplitMix64 序列第 2 個值"), SimRandom::Mix64(0x9E3779B97F4A7C15ull), 0x6e789e6aa1b965f4ull);

	// 以鍵取值：同一個鍵永遠相同、與取值順序無關
	FSimRandom R;
	R.State = 42;
	const uint64 KeyA = SimRandom::MakeKey(1, 7, 0);
	const uint64 KeyB = SimRandom::MakeKey(1, 7, 1);
	const uint64 A1 = R.U64(KeyA);
	const uint64 B1 = R.U64(KeyB);
	TestEqual(TEXT("同一個鍵再取一次相同（與順序無關）"), R.U64(KeyA), A1);
	TestNotEqual(TEXT("不同的鍵得到不同的值"), A1, B1);
	TestNotEqual(TEXT("MakeKey 的用途代號不同 → 鍵不同"), SimRandom::MakeKey(1, 7, 0), SimRandom::MakeKey(2, 7, 0));

	TestFalse(TEXT("機率 0 永遠 false"), R.Chance(KeyA, FFix::Zero()));
	TestTrue(TEXT("機率 1 永遠 true"), R.Chance(KeyA, FFix::One()));
	TestEqual(TEXT("Range(N ≤ 0) = 0"), R.Range(KeyA, 0), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRandomDistributionTest, "Homecoming.Sim.Random.Distribution", RandomTestFlags)
bool FSimRandomDistributionTest::RunTest(const FString& Parameters)
{
	// 10 萬次取樣：平均、機率命中率、各區間數量都要接近理論值（容許誤差約為標準差的 5 倍以上）
	constexpr int32 N = 100000;
	FSimRandom R;
	R.State = SimRandom::Mix64(20261129);

	int64 UnitSumRaw = 0;
	int32 Hits30 = 0;
	int32 Buckets[10] = {};
	bool bUnitInRange = true;
	for (int32 i = 0; i < N; ++i)
	{
		const FFix U = R.Unit(SimRandom::MakeKey(1, 0, i));
		bUnitInRange &= U.Raw >= 0 && U < FFix::One();
		UnitSumRaw += U.Raw;
		Hits30 += R.Chance(SimRandom::MakeKey(2, 0, i), FFix::FromRatio(3, 10)) ? 1 : 0;
		++Buckets[R.Range(SimRandom::MakeKey(3, 0, i), 10)];
	}
	const double Mean = static_cast<double>(UnitSumRaw) / N / FFix::OneRaw;
	const double HitRate = static_cast<double>(Hits30) / N;
	TestTrue(TEXT("Unit 都在 [0, 1)"), bUnitInRange);
	TestTrue(FString::Printf(TEXT("Unit 平均 %.4f ≈ 0.5"), Mean), FMath::Abs(Mean - 0.5) < 0.005);
	TestTrue(FString::Printf(TEXT("Chance(0.3) 命中率 %.4f ≈ 0.3"), HitRate), FMath::Abs(HitRate - 0.3) < 0.008);
	for (int32 b = 0; b < 10; ++b)
	{
		TestTrue(FString::Printf(TEXT("Range(10) 第 %d 格 %d 次 ≈ 10000"), b, Buckets[b]), FMath::Abs(Buckets[b] - 10000) < 500);
	}
	AddInfo(FString::Printf(TEXT("平均 %.4f、Chance(0.3) 命中率 %.4f"), Mean, HitRate));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRandomSeedStreamTest, "Homecoming.Sim.Random.SeedFromCommandStream", RandomTestFlags)
bool FSimRandomSeedStreamTest::RunTest(const FString& Parameters)
{
	// 亂數狀態只由「比賽種子 + 每 tick 種子」決定：相同 → 每 tick 相同；任一 tick 種子不同 → 從那個 tick 起不同
	auto Run = [](uint64 MatchSeed, int64 AlteredTick, TArray<uint64>& OutRandom, TArray<uint64>& OutChecksum)
	{
		FSimWorld World;
		World.SetMatchSeed(MatchSeed);
		World.AddShip(0, FFixVec3::Zero(), FFix::FromInt(10), FFix::FromInt(5), FFix::FromInt(90));
		for (int64 t = 0; t < 40; ++t)
		{
			const uint64 TickSeed = SimRandom::Mix64(static_cast<uint64>(t)) + (t == AlteredTick ? 1 : 0);
			World.Step({}, TickSeed);
			OutRandom.Add(World.GetRandom().U64(SimRandom::MakeKey(1, 1, 0)));
			OutChecksum.Add(World.Checksum());
		}
	};
	TArray<uint64> RandA, SumA, RandB, SumB, RandC, SumC, RandD, SumD;
	Run(1, -1, RandA, SumA);
	Run(1, -1, RandB, SumB);
	Run(1, 20, RandC, SumC);  // 第 20 tick 的種子只差 1
	Run(2, -1, RandD, SumD);  // 比賽種子不同

	TestTrue(TEXT("相同種子：每 tick 亂數與校驗碼都相同"), RandA == RandB && SumA == SumB);
	TestTrue(TEXT("第 20 tick 之前不受影響"), RandA[19] == RandC[19] && SumA[19] == SumC[19]);
	bool bAllDifferAfter = true;
	for (int32 t = 20; t < 40; ++t) { bAllDifferAfter &= RandA[t] != RandC[t] && SumA[t] != SumC[t]; }
	TestTrue(TEXT("第 20 tick 起亂數與校驗碼都不同（種子差異立刻反映在校驗碼）"), bAllDifferAfter);
	TestTrue(TEXT("比賽種子不同：第 0 tick 起就不同"), RandA[0] != RandD[0] && SumA[0] != SumD[0]);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
