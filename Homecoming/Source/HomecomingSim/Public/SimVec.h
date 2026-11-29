// 定點數三維向量：模擬中的位置、速度一律使用此型別。
#pragma once

#include "SimFixed.h"

struct FFixVec3
{
	FFix X;
	FFix Y;
	FFix Z;

	static FFixVec3 Make(FFix InX, FFix InY, FFix InZ) { FFixVec3 V; V.X = InX; V.Y = InY; V.Z = InZ; return V; }
	static FFixVec3 FromInt(int64 InX, int64 InY, int64 InZ) { return Make(FFix::FromInt(InX), FFix::FromInt(InY), FFix::FromInt(InZ)); }
	static FFixVec3 Zero() { return FFixVec3(); }
	static FFixVec3 UnitX() { return Make(FFix::One(), FFix::Zero(), FFix::Zero()); }
	static FFixVec3 UnitY() { return Make(FFix::Zero(), FFix::One(), FFix::Zero()); }
	static FFixVec3 UnitZ() { return Make(FFix::Zero(), FFix::Zero(), FFix::One()); }

	FFixVec3 operator+(const FFixVec3& O) const { return Make(X + O.X, Y + O.Y, Z + O.Z); }
	FFixVec3 operator-(const FFixVec3& O) const { return Make(X - O.X, Y - O.Y, Z - O.Z); }
	FFixVec3 operator*(FFix S) const { return Make(X * S, Y * S, Z * S); }
	FFixVec3 operator/(FFix S) const { return Make(X / S, Y / S, Z / S); }
	FFixVec3& operator+=(const FFixVec3& O) { X += O.X; Y += O.Y; Z += O.Z; return *this; }
	bool operator==(const FFixVec3& O) const { return X == O.X && Y == O.Y && Z == O.Z; }
	bool operator!=(const FFixVec3& O) const { return !(*this == O); }

	bool IsZero() const { return X.Raw == 0 && Y.Raw == 0 && Z.Raw == 0; }

	FFix Dot(const FFixVec3& O) const { return X * O.X + Y * O.Y + Z * O.Z; }
	FFixVec3 Cross(const FFixVec3& O) const { return Make(Y * O.Z - Z * O.Y, Z * O.X - X * O.Z, X * O.Y - Y * O.X); }

	/** 單位向量（長度 1）；零向量原樣回傳。 */
	FFixVec3 Normalized() const
	{
		const FFix Len = Length();
		return Len.Raw == 0 ? *this : *this / Len;
	}

	/** 長度：三個分量的 Raw 平方和以 128 位元累加後開根號，不經過浮點、不會溢位。 */
	FFix Length() const
	{
		using namespace HomecomingFixed;
		auto Sq = [](int64 V) { const uint64 A = static_cast<uint64>(V < 0 ? -V : V); return UMul64(A, A); };
		return FFix::FromRaw(static_cast<int64>(ISqrt128(UAdd(UAdd(Sq(X.Raw), Sq(Y.Raw)), Sq(Z.Raw)))));
	}

	/** 長度超過 MaxLength 時等比例縮短；方向不變。 */
	FFixVec3 ClampLength(FFix MaxLength) const
	{
		const FFix Len = Length();
		if (Len <= MaxLength || Len.Raw == 0) { return *this; }
		return Make(X * MaxLength / Len, Y * MaxLength / Len, Z * MaxLength / Len);
	}
};
