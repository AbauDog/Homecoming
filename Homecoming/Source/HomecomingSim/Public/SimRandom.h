// 確定性亂數（命中率、點防攔截率等）：只用 64 位元整數運算，任何平台結果相同。
//
// 規則（GDD §15.1、CLAUDE.md）：
// - 模擬中禁止 FMath::Rand、rand()、時間等非決定性來源；一律用這裡的 FSimRandom。
// - 種子只能來自指令流：比賽種子（開局設定）＋主機每個 tick 指令包附帶的 tick 種子。
// - 以「鍵」取亂數（例：用途、船艦 Id、第幾發），不依呼叫順序：
//   新增其他用到亂數的系統時，不會改變既有系統的骰子結果。
#pragma once

#include "SimFixed.h"

namespace SimRandom
{
	/**
	 * SplitMix64 的混合函數（state = X 時的輸出）：64 位元整數雜湊。
	 * 參考值：Mix64(0) = 0xe220a8397b1dcdaf、Mix64(1) = 0x910a2dec89025cc1。
	 */
	constexpr uint64 Mix64(uint64 X)
	{
		uint64 Z = X + 0x9E3779B97F4A7C15ull;
		Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
		Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
		return Z ^ (Z >> 31);
	}

	/** 組合亂數鍵：Purpose（用途代號，例：命中判定 = 1）、EntityId（船艦 Id）、Index（第幾發／第幾次）。 */
	constexpr uint64 MakeKey(uint32 Purpose, int32 EntityId, int32 Index)
	{
		return Mix64(Mix64(Mix64(Purpose) + static_cast<uint32>(EntityId)) + static_cast<uint32>(Index));
	}
}

/** 某一個 tick 的亂數來源（由 FSimWorld 每 tick 依種子產生）。 */
struct FSimRandom
{
	uint64 State = 0;

	/** 64 位元亂數；同一個 tick、同一個鍵永遠得到同一個值。 */
	constexpr uint64 U64(uint64 Key) const { return SimRandom::Mix64(State ^ SimRandom::Mix64(Key)); }

	/** [0, N) 的整數（N ≤ 0 時回傳 0）；用乘法取高位元，避免取餘數的偏差。 */
	constexpr int32 Range(uint64 Key, int32 N) const
	{
		return N <= 0 ? 0 : static_cast<int32>(((U64(Key) >> 32) * static_cast<uint64>(N)) >> 32);
	}

	/** [0, 1) 的定點數，解析度 1/65536（與 FFix 相同）。 */
	FFix Unit(uint64 Key) const { return FFix::FromRaw(static_cast<int64>(U64(Key) >> (64 - FFix::FracBits))); }

	/** 以機率 P（0～1 的定點數）回傳 true；P ≤ 0 永遠 false，P ≥ 1 永遠 true。 */
	bool Chance(uint64 Key, FFix P) const
	{
		if (P.Raw <= 0) { return false; }
		if (P >= FFix::One()) { return true; }
		return Unit(Key) < P;
	}
};
