#include "Art/ShipArt.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

const FShipArtShip* FShipArtTable::FindShip(const FString& Id) const
{
	return Ships.FindByPredicate([&Id](const FShipArtShip& S) { return S.Id == Id; });
}

const FWeaponArt* FShipArtTable::FindWeaponArt(const FString& Weapon, EArtMount Mount) const
{
	return WeaponArt.FindByPredicate([&](const FWeaponArt& W) { return W.Weapon == Weapon && W.Mount == Mount; });
}

namespace
{
	bool ParseMount(const FString& Text, EArtMount& Out)
	{
		if (Text == TEXT("砲塔")) { Out = EArtMount::Turret; return true; }
		if (Text == TEXT("發射艙")) { Out = EArtMount::Launcher; return true; }
		if (Text == TEXT("發射架")) { Out = EArtMount::Rack; return true; }
		return false;
	}

	EArtSize ParseSize(const FString& Text)
	{
		if (Text == TEXT("小")) { return EArtSize::Small; }
		if (Text == TEXT("中")) { return EArtSize::Medium; }
		if (Text == TEXT("大")) { return EArtSize::Large; }
		return EArtSize::None;
	}

	bool ParseShape(const FString& Text, EArtShape& Out)
	{
		if (Text.Contains(TEXT("球"))) { Out = EArtShape::Ball; return true; }
		if (Text.Contains(TEXT("三角錐"))) { Out = EArtShape::TriPyramid; return true; }
		if (Text.Contains(TEXT("五邊錐"))) { Out = EArtShape::PentaPyramid; return true; }
		if (Text.Contains(TEXT("發射孔"))) { Out = EArtShape::Hole; return true; }
		if (Text.Contains(TEXT("圓柱"))) { Out = EArtShape::Cylinder; return true; }
		return false;
	}

	FString Str(const FJsonObject& O, const TCHAR* Field)
	{
		FString S;
		O.TryGetStringField(Field, S);
		return S;
	}

	double Num(const FJsonObject& O, const TCHAR* Field, double Default = 0)
	{
		double V = Default;
		O.TryGetNumberField(Field, V); // null（未指定）→ 維持預設值
		return V;
	}
}

FString HomecomingArt::DefaultArtDir()
{
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("../Data/Art")));
}

bool HomecomingArt::ParseShipArt(const FString& JsonText, FShipArtTable& OutTable, TArray<FString>& OutErrors)
{
	OutTable = FShipArtTable();
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonText), Root) || !Root.IsValid())
	{
		OutErrors.Add(TEXT("ShipArt.json：不是合法的 JSON"));
		return false;
	}
	const int32 ErrorsBefore = OutErrors.Num();
	auto Array = [&](const TCHAR* Field) -> const TArray<TSharedPtr<FJsonValue>>*
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!Root->TryGetArrayField(Field, A))
		{
			OutErrors.Add(FString::Printf(TEXT("ShipArt.json：缺少 %s"), Field));
			return nullptr;
		}
		return A;
	};

	if (const auto* A = Array(TEXT("Ships")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const FJsonObject& O = *V->AsObject();
			FShipArtShip& S = OutTable.Ships.AddDefaulted_GetRef();
			S.Id = Str(O, TEXT("Id"));
			S.Faction = Str(O, TEXT("Faction"));
			S.Skeleton = Str(O, TEXT("Skeleton"));
			S.Length = Num(O, TEXT("Length"));
			S.AssembledLength = Num(O, TEXT("AssembledLength"), S.Length);
			S.Width = Num(O, TEXT("Width"));
			S.Height = Num(O, TEXT("Height"));
			S.Bow = Str(O, TEXT("Bow"));
			S.BowLength = Num(O, TEXT("BowLength"));
			S.Engine = Str(O, TEXT("Engine"));
			S.EngineLength = Num(O, TEXT("EngineLength"));
			S.Segment = Str(O, TEXT("Segment"));
			S.SegmentLength = Num(O, TEXT("SegmentLength"));
			S.SegmentCount = static_cast<int32>(Num(O, TEXT("SegmentCount")));
			S.Build = Str(O, TEXT("Build"));
			if (S.Id.IsEmpty() || S.Length <= 0 || S.Width <= 0 || S.Height <= 0)
			{
				OutErrors.Add(FString::Printf(TEXT("ShipArt.json：船艦「%s」缺少程式ID 或長、寬、高 ≤ 0"), *S.Id));
			}
		}
	}
	if (const auto* A = Array(TEXT("WeaponArt")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const FJsonObject& O = *V->AsObject();
			FWeaponArt& W = OutTable.WeaponArt.AddDefaulted_GetRef();
			W.Weapon = Str(O, TEXT("Weapon"));
			W.Part = Str(O, TEXT("Part"));
			const FString Mount = Str(O, TEXT("Mount")), Shape = Str(O, TEXT("Shape"));
			if (!ParseMount(Mount, W.Mount))
			{
				OutErrors.Add(FString::Printf(TEXT("ShipArt.json：武器外觀 %s 的安裝方式「%s」不認得"), *W.Weapon, *Mount));
			}
			if (!ParseShape(Shape, W.Shape))
			{
				OutErrors.Add(FString::Printf(TEXT("ShipArt.json：武器外觀 %s|%s 的外形「%s」不認得（球形、長方三角錐、長方五邊錐、垂直發射孔、圓柱形）"), *W.Weapon, *Mount, *Shape));
			}
			W.Size = ParseSize(Str(O, TEXT("Size")));
			W.Embed = Num(O, TEXT("Embed"));
			W.FiringHoles = Str(O, TEXT("Description")).Contains(TEXT("雙射擊孔")) ? 2 : 1;
		}
	}
	if (const auto* A = Array(TEXT("Mounts")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const FJsonObject& O = *V->AsObject();
			FShipArtMount& M = OutTable.Mounts.AddDefaulted_GetRef();
			M.Ship = Str(O, TEXT("Ship"));
			M.Weapon = Str(O, TEXT("Weapon"));
			const FString Mount = Str(O, TEXT("Mount"));
			if (!ParseMount(Mount, M.Mount))
			{
				OutErrors.Add(FString::Printf(TEXT("ShipArt.json：%s 的 %s 安裝方式「%s」不認得"), *M.Ship, *M.Weapon, *Mount));
			}
			M.Visible = static_cast<int32>(Num(O, TEXT("Visible")));
			M.Racks = static_cast<int32>(Num(O, TEXT("Racks")));
		}
	}
	if (const auto* A = Array(TEXT("Features")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const FJsonObject& O = *V->AsObject();
			FShipArtFeature& F = OutTable.Features.AddDefaulted_GetRef();
			F.Ship = Str(O, TEXT("Ship"));
			F.Type = Str(O, TEXT("Type"));
			F.Style = Str(O, TEXT("Style"));
			F.Side = Str(O, TEXT("Side"));
			F.Width = Num(O, TEXT("Width"));
			F.Height = Num(O, TEXT("Height"));
			F.Count = FMath::Max(1, static_cast<int32>(Num(O, TEXT("Count"), 1)));
			F.Position = Num(O, TEXT("Position"), -1);
		}
	}
	// 交叉檢查：安裝與特徵指到的船、武器外觀都要存在
	for (const FShipArtMount& M : OutTable.Mounts)
	{
		if (!OutTable.FindShip(M.Ship))
		{
			OutErrors.Add(FString::Printf(TEXT("ShipArt.json：安裝資料的船「%s」不存在"), *M.Ship));
		}
		if (!OutTable.FindWeaponArt(M.Weapon, M.Mount))
		{
			OutErrors.Add(FString::Printf(TEXT("ShipArt.json：%s 的 %s 沒有對應的武器外觀"), *M.Ship, *M.Weapon));
		}
	}
	return OutErrors.Num() == ErrorsBefore;
}

bool HomecomingArt::LoadShipArt(const FString& Dir, FShipArtTable& OutTable, TArray<FString>& OutErrors)
{
	const FString Path = FPaths::Combine(Dir, TEXT("ShipArt.json"));
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("讀不到 %s（先執行 python Tools/ArtExport/art_export.py）"), *Path));
		return false;
	}
	return ParseShipArt(Text, OutTable, OutErrors);
}
