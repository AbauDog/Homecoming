// 確定性定點數（Q47.16）：模擬核心唯一允許的「小數」型別。
//
// 為什麼不用 float/double：lockstep(確定性鎖步) 要求每台電腦逐 tick 算出完全相同的結果；
// 浮點數在不同 CPU、編譯器最佳化下可能產生最後一位的差異，累積後兩端就不同步（desync）。
// 定點數只用整數運算，任何平台結果都一樣。
//
// 表示法：Raw / 65536。精度約 0.000015；可表示範圍約 ±1.4e14。
// 乘除法用 128 位元中間值，常用座標範圍（±1,000 km）內不會溢位。
#pragma once

#include "CoreMinimal.h"

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace HomecomingFixed
{
	struct FU128
	{
		uint64 Hi = 0;
		uint64 Lo = 0;
	};

	FORCEINLINE FU128 UMul64(uint64 A, uint64 B)
	{
#if defined(__SIZEOF_INT128__)
		const unsigned __int128 P = static_cast<unsigned __int128>(A) * B;
		return { static_cast<uint64>(P >> 64), static_cast<uint64>(P) };
#else
		FU128 R;
		R.Lo = _umul128(A, B, &R.Hi);
		return R;
#endif
	}

	FORCEINLINE FU128 UAdd(FU128 A, FU128 B)
	{
		FU128 R;
		R.Lo = A.Lo + B.Lo;
		R.Hi = A.Hi + B.Hi + (R.Lo < A.Lo ? 1 : 0);
		return R;
	}

	FORCEINLINE bool ULessEq(FU128 A, FU128 B)
	{
		return A.Hi < B.Hi || (A.Hi == B.Hi && A.Lo <= B.Lo);
	}

	/** floor(sqrt(N))，N 為 128 位元無號整數；純整數二分搜尋。 */
	FORCEINLINE uint64 ISqrt128(FU128 N)
	{
		uint64 Lo = 0;
		uint64 Hi = (N.Hi == 0 && N.Lo < (1ull << 62)) ? (1ull << 31) : (1ull << 63) - 1;
		while (Lo < Hi)
		{
			const uint64 Mid = Lo + (Hi - Lo + 1) / 2;
			if (ULessEq(UMul64(Mid, Mid), N)) { Lo = Mid; }
			else { Hi = Mid - 1; }
		}
		return Lo;
	}

	/** (A × B) >> Shift，有號；向負無窮取整（算術右移）。 */
	FORCEINLINE int64 MulShift(int64 A, int64 B, int32 Shift)
	{
#if defined(__SIZEOF_INT128__)
		return static_cast<int64>((static_cast<__int128>(A) * B) >> Shift);
#else
		int64 Hi;
		const uint64 Lo = static_cast<uint64>(_mul128(A, B, &Hi));
		return static_cast<int64>(__shiftright128(Lo, static_cast<uint64>(Hi), static_cast<unsigned char>(Shift)));
#endif
	}

	/** (A << Shift) / B，有號；向零取整。 */
	FORCEINLINE int64 DivShift(int64 A, int64 B, int32 Shift)
	{
		check(B != 0);
#if defined(__SIZEOF_INT128__)
		return static_cast<int64>((static_cast<__int128>(A) * (static_cast<__int128>(1) << Shift)) / B);
#else
		const int64 Hi = A >> (64 - Shift);
		const int64 Lo = static_cast<int64>(static_cast<uint64>(A) << Shift);
		int64 Rem;
		return _div128(Hi, Lo, B, &Rem);
#endif
	}
}

struct FFix
{
	static constexpr int32 FracBits = 16;
	static constexpr int64 OneRaw = int64(1) << FracBits;

	int64 Raw = 0;

	static constexpr FFix FromRaw(int64 InRaw) { FFix F; F.Raw = InRaw; return F; }
	static constexpr FFix FromInt(int64 V) { return FromRaw(V * OneRaw); }
	/** 有理數常數（例：1/20 秒 = FromRatio(1, 20)）；向零取整。 */
	static FFix FromRatio(int64 Num, int64 Den) { return FromRaw(HomecomingFixed::DivShift(Num, Den, FracBits)); }

	/**
	 * 只在「載入規格資料」時使用：把資料表的 double 轉成定點。
	 * 同一個 double 在任何平台轉出的結果都相同；模擬過程中禁止呼叫。
	 */
	static FFix FromDoubleAtLoad(double V) { return FromRaw(static_cast<int64>(V >= 0 ? V * OneRaw + 0.5 : V * OneRaw - 0.5)); }
	/** 只給表現層（畫面、除錯顯示）用；模擬中禁止把結果再餵回模擬。 */
	double ToDoubleForDisplay() const { return static_cast<double>(Raw) / OneRaw; }

	static constexpr FFix Zero() { return FromRaw(0); }
	static constexpr FFix One() { return FromRaw(OneRaw); }

	constexpr FFix operator+(FFix O) const { return FromRaw(Raw + O.Raw); }
	constexpr FFix operator-(FFix O) const { return FromRaw(Raw - O.Raw); }
	constexpr FFix operator-() const { return FromRaw(-Raw); }
	FFix operator*(FFix O) const { return FromRaw(HomecomingFixed::MulShift(Raw, O.Raw, FracBits)); }
	FFix operator/(FFix O) const { return FromRaw(HomecomingFixed::DivShift(Raw, O.Raw, FracBits)); }
	FFix& operator+=(FFix O) { Raw += O.Raw; return *this; }
	FFix& operator-=(FFix O) { Raw -= O.Raw; return *this; }

	constexpr bool operator==(FFix O) const { return Raw == O.Raw; }
	constexpr bool operator!=(FFix O) const { return Raw != O.Raw; }
	constexpr bool operator<(FFix O) const { return Raw < O.Raw; }
	constexpr bool operator<=(FFix O) const { return Raw <= O.Raw; }
	constexpr bool operator>(FFix O) const { return Raw > O.Raw; }
	constexpr bool operator>=(FFix O) const { return Raw >= O.Raw; }

	static constexpr FFix Min(FFix A, FFix B) { return A < B ? A : B; }
	static constexpr FFix Max(FFix A, FFix B) { return A > B ? A : B; }
	constexpr FFix Abs() const { return Raw < 0 ? FromRaw(-Raw) : *this; }

	/** 平方根（負數回傳 0）；純整數運算。 */
	FFix Sqrt() const
	{
		if (Raw <= 0) { return Zero(); }
		const uint64 U = static_cast<uint64>(Raw);
		return FromRaw(static_cast<int64>(HomecomingFixed::ISqrt128({ U >> (64 - FracBits), U << FracBits })));
	}
};
