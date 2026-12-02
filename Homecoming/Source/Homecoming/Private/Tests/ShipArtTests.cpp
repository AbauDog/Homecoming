// 外觀資料（Data/Art/ShipArt.json）與暫代模型產生器的測試。純表現層，不影響模擬。
#include "Misc/AutomationTest.h"
#include "Art/ShipArt.h"
#include "Art/ShipMeshBuilder.h"
#include "Spec/SpecLoader.h"
#include "SimSpec.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FShipArtLoadTest, "Homecoming.Sim.Art.LoadShipArt",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FShipArtLoadTest::RunTest(const FString& Parameters)
{
	FShipArtTable Art;
	TArray<FString> Errors;
	const bool bOk = HomecomingArt::LoadShipArt(HomecomingArt::DefaultArtDir(), Art, Errors);
	for (const FString& E : Errors) { AddError(E); }
	if (!bOk) { return false; }

	FSimSpecTable Table;
	if (!HomecomingSpec::LoadSpecTable(HomecomingSpec::DefaultSpecDir(), Table, Errors))
	{
		for (const FString& E : Errors) { AddError(E); }
		return false;
	}
	// 規格裡的每一艘船都有外觀；外觀用到的武器ID 都在規格裡
	for (const FSimShipSpec& S : Table.Ships)
	{
		TestNotNull(FString::Printf(TEXT("%s 有外觀資料"), *S.Id), Art.FindShip(S.Id));
	}
	for (const FShipArtMount& M : Art.Mounts)
	{
		TestTrue(FString::Printf(TEXT("%s 的武器 %s 在規格中"), *M.Ship, *M.Weapon),
			Table.Weapons.ContainsByPredicate([&M](const FSimWeaponSpec& W) { return W.Id == M.Weapon; }));
	}
	// 使用者定義的外形（武器外觀）
	const FWeaponArt* LL = Art.FindWeaponArt(TEXT("LL"), EArtMount::Turret);
	const FWeaponArt* DD = Art.FindWeaponArt(TEXT("DD"), EArtMount::Turret);
	const FWeaponArt* HP = Art.FindWeaponArt(TEXT("HP"), EArtMount::Turret);
	const FWeaponArt* HH = Art.FindWeaponArt(TEXT("HH"), EArtMount::Turret);
	const FWeaponArt* HT = Art.FindWeaponArt(TEXT("HT"), EArtMount::Launcher);
	if (TestNotNull(TEXT("LL 砲塔"), LL)) { TestTrue(TEXT("LL：小球、嵌入 1/2、單射擊孔"), LL->Shape == EArtShape::Ball && LL->Size == EArtSize::Small && FMath::IsNearlyEqual(LL->Embed, 0.5) && LL->FiringHoles == 1); }
	if (TestNotNull(TEXT("DD 砲塔"), DD)) { TestTrue(TEXT("DD：大球、雙射擊孔"), DD->Size == EArtSize::Large && DD->FiringHoles == 2); }
	if (TestNotNull(TEXT("HP 砲塔"), HP)) { TestTrue(TEXT("HP：長方三角錐"), HP->Shape == EArtShape::TriPyramid); }
	if (TestNotNull(TEXT("HH 砲塔"), HH)) { TestTrue(TEXT("HH：長方五邊錐"), HH->Shape == EArtShape::PentaPyramid); }
	if (TestNotNull(TEXT("HT 發射艙"), HT)) { TestTrue(TEXT("HT：大的垂直發射孔"), HT->Shape == EArtShape::Hole && HT->Size == EArtSize::Large); }
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FShipArtModelTest, "Homecoming.Sim.Art.ModelSizeAndWeapons",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FShipArtModelTest::RunTest(const FString& Parameters)
{
	FShipArtTable Art;
	TArray<FString> Errors;
	if (!HomecomingArt::LoadShipArt(HomecomingArt::DefaultArtDir(), Art, Errors))
	{
		for (const FString& E : Errors) { AddError(E); }
		return false;
	}
	for (const FShipArtShip& S : Art.Ships)
	{
		const FShipModel Model = ShipMeshBuilder::Build(S, Art, 1.0);
		const FArtMesh& Hull = Model.Part(EShipMeshPart::Hull);
		if (!TestFalse(FString::Printf(TEXT("%s 有船殼"), *S.Id), Hull.IsEmpty()))
		{
			continue;
		}
		// 船殼的長、寬、高 = 外觀 Excel（誤差 2%；戰鬥機的翼、打撈船的鉗等剪影特徵會超出寬度，只檢查長、高）
		// 長度含引擎噴口（金屬零件）；資料船的探針刻意伸出船頭，不檢查長度
		const FVector Size = Hull.GetBounds().GetSize();
		const double Length = (Hull.GetBounds() + Model.Part(EShipMeshPart::Fitting).GetBounds()).GetSize().X;
		if (S.Skeleton != TEXT("Dish"))
		{
			TestTrue(FString::Printf(TEXT("%s 長 %.1f ≈ %.1f"), *S.Id, Length, S.Length), FMath::IsNearlyEqual(Length, S.Length, S.Length * 0.02));
		}
		TestTrue(FString::Printf(TEXT("%s 高 %.1f ≈ %.1f"), *S.Id, Size.Z, S.Height), FMath::IsNearlyEqual(Size.Z, S.Height, S.Height * 0.02));
		if (S.Skeleton != TEXT("Arrow") && S.Skeleton != TEXT("WideBomber"))
		{
			TestTrue(FString::Printf(TEXT("%s 寬 %.1f ≈ %.1f"), *S.Id, Size.Y, S.Width), FMath::IsNearlyEqual(Size.Y, S.Width, S.Width * 0.02));
		}
		// 砲塔數 = 砲塔換算的視覺數（球形、長錐）
		int32 Expected = 0;
		for (const FShipArtMount& M : Art.Mounts)
		{
			const FWeaponArt* W = Art.FindWeaponArt(M.Weapon, M.Mount);
			if (M.Ship == S.Id && W && (W->Shape == EArtShape::Ball || W->Shape == EArtShape::TriPyramid || W->Shape == EArtShape::PentaPyramid))
			{
				Expected += M.Visible;
			}
		}
		TestEqual(FString::Printf(TEXT("%s 砲塔數"), *S.Id), Model.Hardpoints.Num(), Expected);
		// 砲塔都在船身範圍內、法線朝外
		for (const FHardpoint& P : Model.Hardpoints)
		{
			if (FMath::Abs(P.Pos.X) > S.Length * 0.5 || P.Normal.Size() < 0.99)
			{
				AddError(FString::Printf(TEXT("%s 的 %s 砲塔位置 %s 法線 %s 不正確"), *S.Id, *P.Weapon, *P.Pos.ToString(), *P.Normal.ToString()));
			}
		}
	}
	// 驅逐艦：球形砲塔（輕雷射小、點防大）、發射孔、引擎噴口
	if (const FShipArtShip* D = Art.FindShip(TEXT("Destroyer")))
	{
		const FShipModel Model = ShipMeshBuilder::Build(*D, Art, 1.0);
		const FHardpoint* LL = Model.Hardpoints.FindByPredicate([](const FHardpoint& P) { return P.Weapon == TEXT("LL"); });
		const FHardpoint* DD = Model.Hardpoints.FindByPredicate([](const FHardpoint& P) { return P.Weapon == TEXT("DD"); });
		if (TestNotNull(TEXT("驅逐艦有輕雷射"), LL) && TestNotNull(TEXT("驅逐艦有點防"), DD))
		{
			TestTrue(TEXT("點防球比輕雷射球大"), DD->Size > LL->Size);
			TestEqual(TEXT("點防雙射擊孔"), DD->FiringHoles, 2);
		}
		TestFalse(TEXT("驅逐艦有發射孔"), Model.Part(EShipMeshPart::Dark).IsEmpty());
		// 發射口：每個垂直發射孔一個（導彈從這裡射出），方向 = 船殼朝外
		for (const FShipArtMount& Mt : Art.Mounts)
		{
			if (Mt.Ship == D->Id && Mt.Mount == EArtMount::Launcher)
			{
				const int32 N = Model.LaunchPorts.FilterByPredicate([&](const FLaunchPort& L) { return L.Weapon == Mt.Weapon && !L.bRack; }).Num();
				TestEqual(FString::Printf(TEXT("驅逐艦 %s 發射口數 = 視覺數"), *Mt.Weapon), N, Mt.Visible);
			}
		}
		for (const FLaunchPort& L : Model.LaunchPorts)
		{
			TestTrue(TEXT("發射口方向朝外"), FMath::IsNearlyEqual(L.Dir.Size(), 1.0, 0.01) && FVector::DotProduct(L.Dir, FVector(0, L.Pos.Y, L.Pos.Z)) > 0);
		}
		TestFalse(TEXT("驅逐艦有引擎光"), Model.Part(EShipMeshPart::EngineGlow).IsEmpty());
	}
	// 戰鬥機：外掛發射架的發射口在前端、朝船頭
	if (const FShipArtShip* F = Art.FindShip(TEXT("Fighter")))
	{
		const FShipModel Model = ShipMeshBuilder::Build(*F, Art, 1.0);
		int32 Racks = 0;
		for (const FShipArtMount& Mt : Art.Mounts)
		{
			if (Mt.Ship == F->Id && Mt.Mount == EArtMount::Rack) { Racks += Mt.Racks; }
		}
		TestEqual(TEXT("戰鬥機發射口數 = 外掛發射架數"), Model.LaunchPorts.Num(), Racks);
		for (const FLaunchPort& L : Model.LaunchPorts)
		{
			TestTrue(TEXT("外掛發射架朝船頭"), L.bRack && L.Dir.Equals(FVector::ForwardVector));
		}
	}
	// 航母：兩側光幕式進出口
	if (const FShipArtShip* C = Art.FindShip(TEXT("Carrier")))
	{
		const FArtMesh& Hatch = ShipMeshBuilder::Build(*C, Art, 1.0).Part(EShipMeshPart::Hatch);
		if (TestFalse(TEXT("航母有光幕式進出口"), Hatch.IsEmpty()))
		{
			const FBox B = Hatch.GetBounds();
			TestTrue(TEXT("進出口在左右兩舷"), B.Min.Y < -C->Width * 0.45 && B.Max.Y > C->Width * 0.45);
		}
	}
	return true;
}

#endif
