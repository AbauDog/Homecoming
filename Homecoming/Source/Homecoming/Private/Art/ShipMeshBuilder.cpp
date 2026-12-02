#include "Art/ShipMeshBuilder.h"

// ---------------------------------------------------------------- FArtMesh

void FArtMesh::AddTri(const FVector& A, const FVector& B, const FVector& C, const FVector& Outward)
{
	const FVector N = FVector::CrossProduct(B - A, C - A);
	if (N.SizeSquared() < 1e-14)
	{
		return; // 退化（例如收成一點的錐尖）
	}
	// UE 的正面：Cross(B − A, C − A) 與朝外方向相反（同 UKismetProceduralMeshLibrary::GenerateBoxMesh）
	const bool bSwap = FVector::DotProduct(N, Outward) > 0;
	const FVector Normal = (bSwap ? N : -N).GetSafeNormal();
	const int32 Base = Vertices.Num();
	Vertices.Add(A);
	Vertices.Add(bSwap ? C : B);
	Vertices.Add(bSwap ? B : C);
	Normals.Add(Normal);
	Normals.Add(Normal);
	Normals.Add(Normal);
	Triangles.Add(Base);
	Triangles.Add(Base + 1);
	Triangles.Add(Base + 2);
}

void FArtMesh::AddQuad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Outward)
{
	AddTri(A, B, C, Outward);
	AddTri(A, C, D, Outward);
}

FBox FArtMesh::GetBounds() const
{
	return Vertices.Num() > 0 ? FBox(Vertices) : FBox(ForceInit);
}

void FArtMesh::Scale(double S)
{
	for (FVector& V : Vertices)
	{
		V *= S;
	}
}

// ---------------------------------------------------------------- 幾何小工具（單位：公尺）

namespace
{
	using FProfile = TArray<FVector2D>; // 船身斷面：(Y, Z)，以原點為中心

	/** 我方形狀語言「流線曲面、圓弧」：倒角的八邊形斷面。 */
	FProfile Octagon(double W, double H, double Chamfer = 0.22)
	{
		const double C = Chamfer * FMath::Min(W, H), Y = W * 0.5, Z = H * 0.5;
		return { {Y - C, Z}, {Y, Z - C}, {Y, -Z + C}, {Y - C, -Z}, {-Y + C, -Z}, {-Y, -Z + C}, {-Y, Z - C}, {-Y + C, Z} };
	}

	FProfile RectProfile(double W, double H)
	{
		return { {W * 0.5, H * 0.5}, {W * 0.5, -H * 0.5}, {-W * 0.5, -H * 0.5}, {-W * 0.5, H * 0.5} };
	}

	FProfile Ellipse(double W, double H, int32 N)
	{
		FProfile P;
		for (int32 i = 0; i < N; ++i)
		{
			const double A = UE_DOUBLE_PI * 0.5 + 2.0 * UE_DOUBLE_PI * i / N;
			P.Add({ W * 0.5 * FMath::Cos(A), H * 0.5 * FMath::Sin(A) });
		}
		return P;
	}

	FProfile Xform(const FProfile& P, double Sy, double Sz, const FVector2D& Offset = FVector2D::ZeroVector)
	{
		FProfile Out;
		for (const FVector2D& V : P)
		{
			Out.Add({ V.X * Sy + Offset.X, V.Y * Sz + Offset.Y });
		}
		return Out;
	}

	FVector2D Centroid(const FProfile& P)
	{
		FVector2D C = FVector2D::ZeroVector;
		for (const FVector2D& V : P) { C += V; }
		return P.Num() > 0 ? C / P.Num() : C;
	}

	FVector At(double X, const FVector2D& P) { return FVector(X, P.X, P.Y); }

	void Fan(FArtMesh& M, double X, const FProfile& P, const FVector& Outward)
	{
		const FVector C = At(X, Centroid(P));
		for (int32 i = 0; i < P.Num(); ++i)
		{
			M.AddTri(C, At(X, P[i]), At(X, P[(i + 1) % P.Num()]), Outward);
		}
	}

	/** 沿 X 軸從斷面 P0（X0）接到 P1（X1）；兩個斷面點數相同。 */
	void Loft(FArtMesh& M, double X0, const FProfile& P0, double X1, const FProfile& P1, bool bCap0, bool bCap1)
	{
		check(P0.Num() == P1.Num());
		const FVector2D C = (Centroid(P0) + Centroid(P1)) * 0.5;
		for (int32 i = 0; i < P0.Num(); ++i)
		{
			const int32 j = (i + 1) % P0.Num();
			const FVector A = At(X0, P0[i]), B = At(X0, P0[j]), Cc = At(X1, P1[j]), D = At(X1, P1[i]);
			const FVector Mid = (A + B + Cc + D) * 0.25;
			M.AddQuad(A, B, Cc, D, Mid - FVector(Mid.X, C.X, C.Y)); // 朝外 = 徑向
		}
		const double Dir = X1 >= X0 ? 1.0 : -1.0;
		if (bCap0) { Fan(M, X0, P0, FVector(-Dir, 0, 0)); }
		if (bCap1) { Fan(M, X1, P1, FVector(Dir, 0, 0)); }
	}

	FVector Perpendicular(const FVector& Axis, const FVector& Hint)
	{
		FVector U = Hint - Axis * FVector::DotProduct(Hint, Axis);
		if (U.SizeSquared() < 1e-8)
		{
			U = FMath::Abs(Axis.Z) < 0.9 ? FVector::UpVector - Axis * Axis.Z : FVector::ForwardVector - Axis * Axis.X;
		}
		return U.GetSafeNormal();
	}

	/** 圓台／稜台（N 邊）：從 Base 沿 Axis 長 Length，半徑 R0 → R1；第一個頂點朝 Up 方向。Squash：朝上方向的半徑比例。 */
	void Frustum(FArtMesh& M, const FVector& Base, const FVector& AxisIn, double Length, double R0, double R1, int32 N,
		bool bCap0, bool bCap1, const FVector& Up = FVector::UpVector, double Squash = 1.0)
	{
		const FVector Axis = AxisIn.GetSafeNormal();
		const FVector U = Perpendicular(Axis, Up);
		const FVector V = FVector::CrossProduct(Axis, U);
		const FVector C0 = Base, C1 = Base + Axis * Length;
		auto Ring = [&](const FVector& C, double R, int32 i)
		{
			const double A = 2.0 * UE_DOUBLE_PI * (i % N) / N;
			return C + (U * (FMath::Cos(A) * Squash) + V * FMath::Sin(A)) * R;
		};
		for (int32 i = 0; i < N; ++i)
		{
			const FVector A = Ring(C0, R0, i), B = Ring(C0, R0, i + 1), C = Ring(C1, R1, i + 1), D = Ring(C1, R1, i);
			const FVector Mid = (A + B + C + D) * 0.25;
			M.AddQuad(A, B, C, D, Mid - (C0 + Axis * FVector::DotProduct(Mid - C0, Axis)));
		}
		for (int32 i = 0; i < N; ++i)
		{
			if (bCap0 && R0 > 0) { M.AddTri(C0, Ring(C0, R0, i), Ring(C0, R0, i + 1), -Axis); }
			if (bCap1 && R1 > 0) { M.AddTri(C1, Ring(C1, R1, i), Ring(C1, R1, i + 1), Axis); }
		}
	}

	/** 有方向的長方體：Ax、Ay、Az 互相垂直的單位向量，Half = 各方向半長。 */
	void Box(FArtMesh& M, const FVector& Center, const FVector& Ax, const FVector& Ay, const FVector& Az, const FVector& Half)
	{
		const FVector Axes[3] = { Ax * Half.X, Ay * Half.Y, Az * Half.Z };
		for (int32 k = 0; k < 3; ++k)
		{
			const FVector& N = Axes[k];
			const FVector& P = Axes[(k + 1) % 3];
			const FVector& Q = Axes[(k + 2) % 3];
			for (double S : { 1.0, -1.0 })
			{
				const FVector F = Center + N * S;
				M.AddQuad(F + P + Q, F + P - Q, F - P - Q, F - P + Q, N * S);
			}
		}
	}

	void AxisBox(FArtMesh& M, const FVector& Center, const FVector& Half)
	{
		Box(M, Center, FVector::ForwardVector, FVector::RightVector, FVector::UpVector, Half);
	}

	/** 兩點之間的方柱（機械臂、天線、支架）。 */
	void Strut(FArtMesh& M, const FVector& P0, const FVector& P1, double Thick)
	{
		const FVector X = (P1 - P0).GetSafeNormal();
		const FVector Z = Perpendicular(X, FVector::UpVector);
		const FVector Y = FVector::CrossProduct(Z, X);
		Box(M, (P0 + P1) * 0.5, X, Y, Z, FVector(FVector::Dist(P0, P1) * 0.5, Thick * 0.5, Thick * 0.5));
	}

	/** 繞 X 軸的圓環（研究環）。 */
	void Torus(FArtMesh& M, double CenterX, double R, double r, int32 NMajor, int32 NMinor)
	{
		auto P = [&](int32 a, int32 b)
		{
			const double T = 2.0 * UE_DOUBLE_PI * a / NMajor, Pa = 2.0 * UE_DOUBLE_PI * b / NMinor;
			const FVector D(0, FMath::Cos(T), FMath::Sin(T));
			return FVector(CenterX + r * FMath::Sin(Pa), 0, 0) + D * (R + r * FMath::Cos(Pa));
		};
		for (int32 a = 0; a < NMajor; ++a)
		{
			const double Tm = 2.0 * UE_DOUBLE_PI * (a + 0.5) / NMajor;
			const FVector TubeCenter(CenterX, R * FMath::Cos(Tm), R * FMath::Sin(Tm));
			for (int32 b = 0; b < NMinor; ++b)
			{
				const FVector A = P(a, b), B = P(a + 1, b), C = P(a + 1, b + 1), D = P(a, b + 1);
				M.AddQuad(A, B, C, D, (A + B + C + D) * 0.25 - TubeCenter);
			}
		}
	}

	/** 橢球（長 L、寬 W、高 H），中心在 X = CenterX。 */
	void Ellipsoid(FArtMesh& M, double CenterX, double L, double W, double H, int32 Rings = 10, int32 N = 16)
	{
		const FProfile Base = Ellipse(W, H, N);
		for (int32 k = 0; k < Rings; ++k)
		{
			const double T0 = -UE_DOUBLE_PI * 0.5 + UE_DOUBLE_PI * k / Rings, T1 = -UE_DOUBLE_PI * 0.5 + UE_DOUBLE_PI * (k + 1) / Rings;
			Loft(M, CenterX + L * 0.5 * FMath::Sin(T0), Xform(Base, FMath::Cos(T0), FMath::Cos(T0)),
				CenterX + L * 0.5 * FMath::Sin(T1), Xform(Base, FMath::Cos(T1), FMath::Cos(T1)), false, false);
		}
	}

	/** 從斷面中心往角度 Deg（0 = 右舷 +Y、90 = 正上方 +Z）射出，打到斷面邊界的點與朝外法線。 */
	bool RayHit(const FProfile& P, double Deg, FVector2D& OutPoint, FVector2D& OutNormal)
	{
		const FVector2D D(FMath::Cos(FMath::DegreesToRadians(Deg)), FMath::Sin(FMath::DegreesToRadians(Deg)));
		double Best = TNumericLimits<double>::Max();
		auto Cross = [](const FVector2D& A, const FVector2D& B) { return A.X * B.Y - A.Y * B.X; };
		for (int32 i = 0; i < P.Num(); ++i)
		{
			const FVector2D A = P[i], E = P[(i + 1) % P.Num()] - P[i];
			const double Den = Cross(D, E);
			if (FMath::Abs(Den) < 1e-12) { continue; }
			const double T = Cross(A, E) / Den, U = Cross(A, D) / Den;
			if (T > 0 && U >= -1e-9 && U <= 1 + 1e-9 && T < Best)
			{
				Best = T;
				FVector2D N(E.Y, -E.X);
				N.Normalize();
				if (FVector2D::DotProduct(N, A + E * 0.5) < 0) { N = -N; }
				OutNormal = N;
			}
		}
		if (Best == TNumericLimits<double>::Max()) { return false; }
		OutPoint = D * Best;
		return true;
	}
}

// ---------------------------------------------------------------- 尺寸級

double ShipMeshBuilder::BallDiameterFraction(EArtSize Size)
{
	switch (Size)
	{
	case EArtSize::Small: return 0.16;
	case EArtSize::Large: return 0.28;
	default: return 0.22;
	}
}

double ShipMeshBuilder::HoleDiameterFraction(EArtSize Size)
{
	switch (Size)
	{
	case EArtSize::Small: return 0.06;
	case EArtSize::Large: return 0.13;
	default: return 0.09;
	}
}

double ShipMeshBuilder::RackDiameterFraction(EArtSize Size)
{
	switch (Size)
	{
	case EArtSize::Small: return 0.10;
	case EArtSize::Large: return 0.17;
	default: return 0.13;
	}
}

void ShipMeshBuilder::AddPyramid(FArtMesh& Mesh, int32 Sides, double Length, double Radius, double BackFraction)
{
	// 「長方」：上下略扁（朝上的半徑 × 0.8）
	Frustum(Mesh, FVector(-BackFraction * Length, 0, 0), FVector::ForwardVector, Length, Radius, 0.0, FMath::Max(3, Sides),
		/*bCap0=*/true, /*bCap1=*/false, FVector::UpVector, 0.8);
}

// ---------------------------------------------------------------- 組裝

FShipModel ShipMeshBuilder::Build(const FShipArtShip& Ship, const FShipArtTable& Art, double Scale, const TSet<FString>* Weapons)
{
	FShipModel Model;
	FArtMesh& Hull = Model.Part(EShipMeshPart::Hull);
	FArtMesh& Fit = Model.Part(EShipMeshPart::Fitting);
	FArtMesh& Dark = Model.Part(EShipMeshPart::Dark);
	FArtMesh& HatchMesh = Model.Part(EShipMeshPart::Hatch);
	FArtMesh& Glow = Model.Part(EShipMeshPart::EngineGlow);

	const double L = Ship.Length, W = Ship.Width, H = Ship.Height, M = FMath::Min(W, H);
	const double Sx = Ship.AssembledLength > 0 ? L / Ship.AssembledLength : 1.0; // 部件長度等比縮放到目標長度
	const FString& Sk = Ship.Skeleton;
	const FProfile Body = Octagon(W, H);
	const double XF = L * 0.5, XB = -L * 0.5;

	// 放武器的範圍（船身段），以及該處的斷面
	double RegionBack = XB, RegionFront = XF;
	TFunction<FProfile(double)> ProfileAt = [&Body](double) { return Body; };

	if (Sk == TEXT("Symmetric"))
	{
		// 防禦衛星：對稱的橢球核心，武器排在中段
		Ellipsoid(Hull, 0, L, W, H);
		RegionBack = -0.28 * L;
		RegionFront = 0.28 * L;
		const FProfile Round = Ellipse(W, H, 16);
		ProfileAt = [Round, L](double X)
		{
			const double S = FMath::Sqrt(FMath::Max(0.0, 1.0 - FMath::Square(2.0 * X / L)));
			return Xform(Round, S, S);
		};
	}
	else if (Sk == TEXT("Single"))
	{
		// 貨艙、魚雷：單件，兩端收窄
		const FProfile End = Xform(Body, 0.6, 0.6);
		Loft(Hull, XB, End, XB + 0.12 * L, Body, true, false);
		Loft(Hull, XB + 0.12 * L, Body, XF - 0.12 * L, Body, false, false);
		Loft(Hull, XF - 0.12 * L, Body, XF, End, false, true);
		RegionBack = -0.35 * L;
		RegionFront = 0.35 * L;
	}
	else
	{
		// 船首 → 船身段 ×N → 引擎（艦船組裝表）；沒有部件資料（母艦）時用通用比例
		const bool bGeneric = Ship.Bow.IsEmpty() && Ship.Engine.IsEmpty() && Ship.Segment.IsEmpty();
		const double Bow = bGeneric ? 0.12 * L : Ship.BowLength * Sx;
		const double Eng = bGeneric ? 0.08 * L : Ship.EngineLength * Sx;
		const double Seg = Ship.SegmentLength * Sx;
		const int32 NSeg = bGeneric ? 0 : Ship.SegmentCount;
		const double XBowBack = XF - Bow, XEngFront = XB + Eng;
		RegionBack = XEngFront;
		RegionFront = XBowBack;

		// ---- 船身段
		if (Ship.Segment == TEXT("P_Nat_CargoString"))
		{
			// 補給船：中央脊柱串起一節節貨櫃
			const FProfile Spine = Octagon(0.3 * W, 0.3 * H);
			Loft(Hull, XEngFront, Spine, XBowBack, Spine, false, false);
			const FProfile Container = RectProfile(0.92 * W, 0.92 * H);
			for (int32 k = 0; k < NSeg; ++k)
			{
				const double X1 = XBowBack - k * Seg, X0 = X1 - Seg, G = 0.06 * Seg;
				Loft(Hull, X0 + G, Container, X1 - G, Container, true, true);
			}
			ProfileAt = [Container](double) { return Container; };
		}
		else if (NSeg <= 0 || Seg <= 0)
		{
			Loft(Hull, XEngFront, Body, XBowBack, Body, true, true);
		}
		else
		{
			// 段與段之間做一圈內縮的接縫，看得出是一段段接起來的
			const FProfile Joint = Xform(Body, 0.9, 0.9);
			for (int32 k = 0; k < NSeg; ++k)
			{
				const double X1 = XBowBack - k * Seg, X0 = FMath::Max(X1 - Seg, XEngFront), G = 0.05 * Seg;
				const bool bFirst = k == 0, bLast = k == NSeg - 1;
				if (!bLast) { Loft(Hull, X0, Joint, X0 + G, Body, false, false); }
				Loft(Hull, bLast ? X0 : X0 + G, Body, bFirst ? X1 : X1 - G, Body, bLast, bFirst);
				if (!bFirst) { Loft(Hull, X1 - G, Body, X1, Joint, false, false); }
			}
		}

		// ---- 船首
		if (Bow > 0)
		{
			const FString& Part = Ship.Bow;
			if (Part == TEXT("P_Bow_Wedge"))
			{
				Loft(Hull, XBowBack, Body, XF, Xform(Body, 0.12, 0.45, FVector2D(0, -0.12 * H)), true, true);
			}
			else if (Part == TEXT("P_Bow_Gun"))
			{
				// 主砲船首：船首收窄，主砲軸線沿船身中心伸出
				const double Xm = XBowBack + 0.5 * Bow;
				Loft(Hull, XBowBack, Body, Xm, Xform(Body, 0.62, 0.62), true, true);
				Frustum(Fit, FVector(Xm - 0.05 * Bow, 0, 0), FVector::ForwardVector, XF - (Xm - 0.05 * Bow), 0.08 * M, 0.08 * M, 12, false, true);
				Frustum(Fit, FVector(XF - 0.1 * Bow, 0, 0), FVector::ForwardVector, 0.1 * Bow, 0.11 * M, 0.11 * M, 12, true, true);
			}
			else if (Part == TEXT("P_SC_Bow_Needle"))
			{
				Loft(Hull, XBowBack, Body, XF, Xform(Body, 0.04, 0.04), true, true);
			}
			else if (Part == TEXT("P_SC_Bow_Arrow"))
			{
				Loft(Hull, XBowBack, Body, XF, Xform(Body, 0.06, 0.2), true, true);
			}
			else if (Part == TEXT("P_SC_Bow_Wide"))
			{
				Loft(Hull, XBowBack, Body, XF, Xform(Body, 0.75, 0.35, FVector2D(0, -0.1 * H)), true, true);
			}
			else if (Part == TEXT("P_Nat_SalvageClaw"))
			{
				// 打撈鉗臂：左右兩支往前伸的鉗
				Fan(Hull, XBowBack, Body, FVector::ForwardVector);
				for (double S : { 1.0, -1.0 })
				{
					Loft(Hull, XBowBack, Xform(RectProfile(0.24 * W, 0.4 * H), 1, 1, FVector2D(S * 0.3 * W, 0)),
						XF, Xform(RectProfile(0.1 * W, 0.2 * H), 1, 1, FVector2D(S * 0.18 * W, 0)), true, true);
				}
			}
			else
			{
				// 圓弧船首（P_Bow_Round、母艦等）
				static const double T[] = { 0.0, 0.45, 0.75, 0.92, 1.0 };
				for (int32 k = 0; k < 4; ++k)
				{
					const double S0 = FMath::Sqrt(1.0 - T[k] * T[k]), S1 = FMath::Sqrt(FMath::Max(0.0, 1.0 - T[k + 1] * T[k + 1]));
					Loft(Hull, XBowBack + T[k] * Bow, Xform(Body, S0, S0), XBowBack + T[k + 1] * Bow, Xform(Body, S1, S1), k == 0, false);
				}
			}
		}

		// ---- 引擎：引擎段＋噴口（小 1、中 2、大 3；母艦 4）
		if (Eng > 0)
		{
			const double XN = XB + 0.35 * Eng; // 噴口前緣
			Loft(Hull, XN, Xform(Body, 0.88, 0.88), XEngFront, Body, true, true);
			const FString& Part = Ship.Engine;
			const int32 Count = bGeneric ? 4 : Part.EndsWith(TEXT("_L")) ? 3 : (Part.EndsWith(TEXT("_M")) || Part.Contains(TEXT("Twin"))) ? 2 : 1;
			const int32 Cols = Count == 4 ? 2 : Count, Rows = Count == 4 ? 2 : 1;
			const double R = FMath::Min(0.88 * W / (2.2 * Cols), 0.88 * H / (2.4 * Rows));
			for (int32 i = 0; i < Count; ++i)
			{
				const double Y = ((i % Cols) - (Cols - 1) * 0.5) * (0.88 * W / Cols);
				const double Z = Rows == 1 ? 0.0 : ((i / Cols) - 0.5) * (0.88 * H / Rows);
				Frustum(Fit, FVector(XN, Y, Z), FVector::BackwardVector, XN - XB, 0.8 * R, R, 12, false, false);
				Frustum(Glow, FVector(XB + 0.15 * (XN - XB), Y, Z), FVector::BackwardVector, 0.02 * Eng, 0.78 * R, 0.78 * R, 12, true, true);
			}
		}
	}

	const double Span = FMath::Max(RegionFront - RegionBack, 1e-3);
	const double Mid = (RegionBack + RegionFront) * 0.5;

	// ---- 骨架的剪影特徵（骨架模板「剪影關鍵字」）
	if (Sk == TEXT("Ring"))
	{
		// 科研：研究環
		const double R = 0.75 * FMath::Max(W, H);
		Torus(Fit, Mid, R, 0.05 * M, 32, 8);
		for (int32 k = 0; k < 4; ++k)
		{
			const double A = UE_DOUBLE_PI * (0.25 + 0.5 * k);
			const FVector D(0, FMath::Cos(A), FMath::Sin(A));
			Strut(Fit, FVector(Mid, D.Y * 0.4 * W, D.Z * 0.4 * H), FVector(Mid, D.Y * R, D.Z * R), 0.06 * M);
		}
	}
	else if (Sk == TEXT("Dish") || Sk == TEXT("CommandArray"))
	{
		// 資料船：掃描盤＋探針；指揮：雷達盤＋天線陣
		const bool bDish = Sk == TEXT("Dish");
		const double X = bDish ? Mid : RegionFront - 0.3 * Span;
		const double Mast = 0.3 * H, Rd = (bDish ? 0.42 : 0.28) * W;
		Frustum(Fit, FVector(X, 0, 0.45 * H), FVector::UpVector, 0.05 * H + Mast, 0.04 * M, 0.04 * M, 8, false, true);
		Frustum(Fit, FVector(X, 0, 0.5 * H + Mast), FVector(0.35, 0, 1), 0.12 * Rd, 0.2 * Rd, Rd, 20, true, true, FVector::ForwardVector);
		if (bDish)
		{
			Strut(Fit, FVector(XF - 0.02 * L, 0, 0), FVector(XF + 0.25 * L, 0, 0), 0.04 * M); // 探針
		}
		else
		{
			for (double S : { 1.0, -1.0 })
			{
				Strut(Fit, FVector(Mid, S * 0.3 * W, 0.45 * H), FVector(Mid - 0.1 * L, S * 0.3 * W, 0.5 * H + 0.9 * H), 0.03 * M);
			}
		}
	}
	else if (Sk == TEXT("Arms"))
	{
		// 維修艦：多支機械臂
		for (double S : { 1.0, -1.0 })
		{
			for (double Xa : { RegionFront - 0.25 * Span, RegionBack + 0.35 * Span })
			{
				const FVector P0(Xa, S * 0.45 * W, 0.15 * H), P1(Xa + 0.12 * L, S * 0.9 * W, 0.35 * H), P2(Xa + 0.24 * L, S * 0.75 * W, 0.15 * H);
				Strut(Fit, P0, P1, 0.07 * M);
				Strut(Fit, P1, P2, 0.05 * M);
			}
		}
	}
	else if (Sk == TEXT("Needle"))
	{
		// 偵察機：大天線
		Strut(Fit, FVector(Mid, 0, 0.45 * H), FVector(Mid - 0.2 * L, 0, 0.5 * H + 1.2 * H), 0.1 * M);
	}
	else if (Sk == TEXT("Arrow"))
	{
		// 戰鬥機：短翼（後寬前窄）
		Loft(Hull, RegionBack, Xform(RectProfile(2.8 * W, 0.12 * H), 1, 1, FVector2D(0, -0.1 * H)),
			RegionFront, Xform(RectProfile(1.05 * W, 0.12 * H), 1, 1, FVector2D(0, -0.1 * H)), true, true);
	}
	else if (Sk == TEXT("WideBomber"))
	{
		Loft(Hull, RegionBack, Xform(RectProfile(1.7 * W, 0.12 * H), 1, 1, FVector2D(0, -0.15 * H)),
			Mid, Xform(RectProfile(1.1 * W, 0.12 * H), 1, 1, FVector2D(0, -0.15 * H)), true, true);
	}

	// 船的四個面（斷面中心往外的角度）：上、下、右舷、左舷。武器依序輪流分到四個面，對面兩面先分，左右上下對稱。
	static const double FaceAngles[4] = { 90.0, 270.0, 0.0, 180.0 };
	const double Margin = 0.04 * Span;
	TArray<FVector2D> Blocked[4]; // 各面被特徵佔用的前後範圍（X 下限, X 上限）：武器不放在進出口、船台上
	auto SideFace = [](double Side) { return Side > 0 ? 2 : 3; };

	// ---- 船艦特徵：光幕式進出口、外部組裝船台
	for (const FShipArtFeature& F : Art.Features)
	{
		if (F.Ship != Ship.Id)
		{
			continue;
		}
		const double Side = F.Side.Contains(TEXT("右")) ? 1.0 : -1.0; // 左舷 = −Y；「單側」也放左舷
		if (F.Type == TEXT("進出口"))
		{
			const double Wd = FMath::Min(F.Width, 0.9 * Span), Ht = FMath::Min(F.Height, 0.5 * H);
			for (int32 c = 0; c < F.Count; ++c)
			{
				const double X = F.Position >= 0 ? XF - F.Position : Mid + (c - (F.Count - 1) * 0.5) * Wd * 1.3;
				AxisBox(Fit, FVector(X, Side * (0.5 * W + 0.004 * M), 0), FVector(0.5 * Wd + 0.04 * Ht, 0.006 * M, 0.5 * Ht + 0.04 * Ht));
				AxisBox(HatchMesh, FVector(X, Side * (0.5 * W + 0.008 * M), 0), FVector(0.5 * Wd, 0.006 * M, 0.5 * Ht));
				Blocked[SideFace(Side)].Add(FVector2D(X - 0.5 * Wd - 0.05 * Ht, X + 0.5 * Wd + 0.05 * Ht));
			}
		}
		else if (F.Type == TEXT("建造船台") && F.Width > 0)
		{
			const double X = F.Position >= 0 ? XF - F.Position : Mid;
			AxisBox(Fit, FVector(X, Side * 0.55 * W, -0.1 * H), FVector(0.5 * F.Width, 0.05 * W, 0.08 * H));
			Blocked[SideFace(Side)].Add(FVector2D(X - 0.5 * F.Width, X + 0.5 * F.Width));
		}
	}

	// ---- 武器（砲塔換算 × 武器外觀）
	enum class EItem : uint8 { Pyramid, Ball, Hole, Rack };
	struct FItem
	{
		EItem Kind;
		double D = 0;         // 球、孔、發射架的直徑
		double Len = 0;       // 沿船身方向佔用的長度
		FHardpoint Point;     // 球、長錐
		FString Weapon;       // 孔、發射架的武器ID（發射口）
	};
	TArray<FItem> Items;
	for (const FShipArtMount& Mt : Art.Mounts)
	{
		if (Mt.Ship != Ship.Id || (Weapons && !Weapons->Contains(Mt.Weapon)))
		{
			continue;
		}
		const FWeaponArt* WA = Art.FindWeaponArt(Mt.Weapon, Mt.Mount);
		if (!WA)
		{
			continue;
		}
		switch (WA->Shape)
		{
		case EArtShape::Ball:
			for (int32 i = 0; i < Mt.Visible; ++i)
			{
				FItem& It = Items.Add_GetRef({ EItem::Ball });
				It.D = FMath::Min(BallDiameterFraction(WA->Size) * M, 0.45 * W);
				It.Len = 1.25 * It.D;
				It.Point.Weapon = Mt.Weapon;
				It.Point.Kind = EHardpointKind::Ball;
				It.Point.Size = It.D;
				It.Point.Embed = WA->Embed;
				It.Point.FiringHoles = WA->FiringHoles;
			}
			break;
		case EArtShape::TriPyramid:
		case EArtShape::PentaPyramid:
			for (int32 i = 0; i < Mt.Visible; ++i)
			{
				const bool bTri = WA->Shape == EArtShape::TriPyramid;
				FItem& It = Items.Add_GetRef({ EItem::Pyramid });
				It.Point.Weapon = Mt.Weapon;
				It.Point.Kind = EHardpointKind::Pyramid;
				It.Point.Sides = bTri ? 3 : 5;
				It.Point.Size = FMath::Min((bTri ? 0.6 : 0.5) * M, 0.3 * Span); // 尺寸待定（武器外觀備註）：暫定
				It.Point.Radius = It.Point.Size * (bTri ? 0.2 : 0.26);
				It.Len = 1.1 * It.Point.Size;
			}
			break;
		case EArtShape::Hole:
			for (int32 i = 0; i < Mt.Visible; ++i)
			{
				FItem& It = Items.Add_GetRef({ EItem::Hole });
				It.Weapon = Mt.Weapon;
				It.D = HoleDiameterFraction(WA->Size) * M;
				It.Len = 1.4 * It.D;
			}
			break;
		case EArtShape::Cylinder:
			for (int32 i = 0; i < Mt.Racks; ++i)
			{
				FItem& It = Items.Add_GetRef({ EItem::Rack });
				It.Weapon = Mt.Weapon;
				It.D = RackDiameterFraction(WA->Size) * M;
				It.Len = FMath::Min(4.3 * It.D, 0.3 * Span);
			}
			break;
		}
	}

	// 輪流分到四個面（同一種武器也會分散到各面）
	TArray<int32> FaceItems[4];
	for (int32 k = 0; k < Items.Num(); ++k)
	{
		FaceItems[k % 4].Add(k);
	}

	auto Surface = [&](double X, double Deg, FVector& OutPos, FVector& OutNormal)
	{
		FVector2D P, N;
		if (!RayHit(ProfileAt(X), Deg, P, N))
		{
			P = FVector2D(0, 0.5 * H);
			N = FVector2D(0, 1);
		}
		OutPos = FVector(X, P.X, P.Y);
		OutNormal = FVector(0, N.X, N.Y);
	};

	auto PlaceItem = [&](FItem& It, double Center, double Deg)
	{
		FVector Pos, N;
		switch (It.Kind)
		{
		case EItem::Ball:
			Surface(Center, Deg, It.Point.Pos, It.Point.Normal);
			Model.Hardpoints.Add(It.Point);
			break;
		case EItem::Pyramid:
		{
			// 轉軸在錐長 35% 處：閒置朝船頭時，錐的中心落在這一格的中心
			FHardpoint& P = It.Point;
			Surface(Center - 0.15 * P.Size, Deg, P.Pos, P.Normal);
			Model.Hardpoints.Add(P);
			Frustum(Fit, P.Pos - P.Normal * 0.02 * M, P.Normal, 0.02 * M + 0.35 * P.Radius, 0.7 * P.Radius, 0.6 * P.Radius, 10, false, true, FVector::ForwardVector); // 砲座
			break;
		}
		case EItem::Hole:
			Surface(Center, Deg, Pos, N);
			Frustum(Fit, Pos - N * 0.01 * M, N, 0.016 * M, 0.62 * It.D, 0.62 * It.D, 12, false, true, FVector::ForwardVector);  // 孔緣
			Frustum(Dark, Pos - N * 0.01 * M, N, 0.02 * M, 0.5 * It.D, 0.5 * It.D, 12, false, true, FVector::ForwardVector);   // 孔
			Model.LaunchPorts.Add({ It.Weapon, Pos + N * 0.01 * M, N, It.D, false });
			break;
		case EItem::Rack:
		{
			// 外掛發射架：貼著船殼外側，沿船身方向的圓柱＋前端圓錐
			Surface(Center, Deg, Pos, N);
			const double TubeLen = It.Len - 0.8 * It.D;
			const FVector C = Pos + N * (0.5 * It.D) - FVector::ForwardVector * (0.5 * It.Len);
			Frustum(Fit, C, FVector::ForwardVector, TubeLen, 0.5 * It.D, 0.5 * It.D, 10, true, false);
			Frustum(Fit, C + FVector::ForwardVector * TubeLen, FVector::ForwardVector, 0.6 * It.D, 0.5 * It.D, 0.0, 10, false, false);
			Model.LaunchPorts.Add({ It.Weapon, C + FVector::ForwardVector * (TubeLen + 0.6 * It.D), FVector::ForwardVector, It.D, true }); // 前端尖點
			break;
		}
		}
	};

	for (int32 Face = 0; Face < 4; ++Face)
	{
		const TArray<int32>& List = FaceItems[Face];
		if (List.Num() == 0)
		{
			continue;
		}
		// 這一面可用的前後範圍（由前往後），扣掉特徵佔用的部分
		TArray<FVector2D> Free = { FVector2D(RegionBack + Margin, RegionFront - Margin) };
		for (const FVector2D& B : Blocked[Face])
		{
			TArray<FVector2D> Next;
			for (const FVector2D& S : Free)
			{
				if (B.Y <= S.X || B.X >= S.Y) { Next.Add(S); continue; }
				if (B.X > S.X) { Next.Add(FVector2D(S.X, B.X)); }
				if (B.Y < S.Y) { Next.Add(FVector2D(B.Y, S.Y)); }
			}
			Free = MoveTemp(Next);
		}
		Free.Sort([](const FVector2D& A, const FVector2D& B) { return A.Y > B.Y; });
		double FreeLen = 0;
		for (const FVector2D& S : Free) { FreeLen += S.Y - S.X; }
		if (FreeLen <= 0)
		{
			Free = { FVector2D(RegionBack + Margin, RegionFront - Margin) };
			FreeLen = Free[0].Y - Free[0].X;
		}
		// 一排放不下時，同一面分成 2～3 排（角度錯開）
		double Need = 0;
		for (int32 k : List) { Need += Items[k].Len; }
		const int32 Rows = FMath::Clamp(FMath::CeilToInt(Need / FreeLen), 1, 3);
		static const double RowOffsets[3][3] = { { 0, 0, 0 }, { -16, 16, 0 }, { -22, 0, 22 } };
		for (int32 Row = 0; Row < Rows; ++Row)
		{
			TArray<int32> RowItems;
			double RowNeed = 0;
			for (int32 i = Row; i < List.Num(); i += Rows)
			{
				RowItems.Add(List[i]);
				RowNeed += Items[List[i]].Len;
			}
			// 平均分布：每件之間的空隙相同
			const double Gap = FMath::Max(0.0, (FreeLen - RowNeed) / RowItems.Num());
			const double Deg = FaceAngles[Face] + RowOffsets[Rows - 1][Row];
			int32 Seg = 0;
			double Cursor = Free[0].Y;
			for (int32 k : RowItems)
			{
				FItem& It = Items[k];
				double Center = Cursor - 0.5 * Gap - 0.5 * It.Len;
				while (Center - 0.5 * It.Len < Free[Seg].X - 1e-6 && Seg + 1 < Free.Num())
				{
					++Seg; // 這一段放不下：跳到下一段（越過進出口）
					Cursor = Free[Seg].Y;
					Center = Cursor - 0.5 * Gap - 0.5 * It.Len;
				}
				PlaceItem(It, Center, Deg);
				Cursor = Center - 0.5 * It.Len - 0.5 * Gap;
			}
		}
	}

	// ---- 公尺 → 輸出單位
	for (FArtMesh& Part : Model.Parts)
	{
		Part.Scale(Scale);
	}
	for (FHardpoint& P : Model.Hardpoints)
	{
		P.Pos *= Scale;
		P.Size *= Scale;
		P.Radius *= Scale;
	}
	for (FLaunchPort& Port : Model.LaunchPorts)
	{
		Port.Pos *= Scale;
		Port.Diameter *= Scale;
	}
	return Model;
}
