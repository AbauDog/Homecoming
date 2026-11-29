// 定點數角度工具：模擬中不呼叫任何浮點三角函數。
//
// 為什麼：std::sin／std::cos 在不同 CPU、編譯器、C 執行階段函式庫可能有最後一位的差異，
// lockstep(確定性鎖步) 下會造成不同步。這裡只用 FFix 的整數運算，任何平台結果都相同。
#pragma once

#include "SimFixed.h"

namespace SimAngle
{
	/** π（Q47.16）= round(3.14159265358979 × 65536)。 */
	constexpr FFix Pi() { return FFix::FromRaw(205887); }

	/** π/4 = round(0.785398163 × 65536)：SinCosSmall 的有效範圍上限。 */
	constexpr FFix QuarterPi() { return FFix::FromRaw(51472); }

	inline FFix DegToRad(FFix Deg) { return Deg * Pi() / FFix::FromInt(180); }

	/**
	 * |X| ≤ π/4 的 sin 與 cos（X 為弧度）。
	 * 泰勒級數：sin 到 x⁷、cos 到 x⁸，以 Horner 形式計算；在此範圍內級數誤差 < 1e-6，
	 * 加上定點數捨入，總誤差約數個 raw（約 1e-4 以內）。
	 */
	inline void SinCosSmall(FFix X, FFix& OutSin, FFix& OutCos)
	{
		const FFix One = FFix::One();
		const FFix X2 = X * X;
		// sin x = x(1 - x²/6 (1 - x²/20 (1 - x²/42)))
		OutSin = X * (One - X2 / FFix::FromInt(6) * (One - X2 / FFix::FromInt(20) * (One - X2 / FFix::FromInt(42))));
		// cos x = 1 - x²/2 (1 - x²/12 (1 - x²/30 (1 - x²/56)))
		OutCos = One - X2 / FFix::FromInt(2) * (One - X2 / FFix::FromInt(12) * (One - X2 / FFix::FromInt(30) * (One - X2 / FFix::FromInt(56))));
	}
}
