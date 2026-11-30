// 外觀資料（Data/Art/ShipArt.json，由 Tools/ArtExport/art_export.py 從「模組化艦船架構.xlsx」匯出）。
// 純表現層：只決定船、武器長什麼樣子，絕不回饋模擬（DESIGN_模組化艦船架構.md §2 原則 3）。
#pragma once

#include "CoreMinimal.h"

/** 武器的安裝方式（武器外觀「安裝方式」）。 */
enum class EArtMount : uint8
{
	Turret,   // 砲塔：外露
	Launcher, // 發射艙：內建在船身，只看得到垂直發射孔
	Rack,     // 外掛發射架
};

/** 尺寸級（小／中／大）。 */
enum class EArtSize : uint8
{
	None,
	Small,
	Medium,
	Large,
};

/** 武器外形（武器外觀「外形」文字對應）。 */
enum class EArtShape : uint8
{
	Ball,          // 球形（無砲管，砲管藏在球內）
	TriPyramid,    // 長方三角錐
	PentaPyramid,  // 長方五邊錐
	Hole,          // 垂直發射孔
	Cylinder,      // 圓柱形（外掛發射架）
};

/** 一艘船的組裝資料（艦船組裝表＋船艦外觀）。長度單位：公尺。 */
struct FShipArtShip
{
	FString Id;
	FString Faction;
	FString Skeleton;           // 骨架模板（Needle、Wedge、Hangar…）
	double Length = 0;          // 目標長度（= 視覺長度 × 修正係數）
	double AssembledLength = 0; // 部件組起來的長度；畫面上等比縮放到 Length
	double Width = 0;           // 採用寬
	double Height = 0;          // 採用高
	FString Bow;                // 船首部件
	double BowLength = 0;
	FString Engine;             // 引擎部件
	double EngineLength = 0;
	FString Segment;            // 船身段部件
	double SegmentLength = 0;
	int32 SegmentCount = 0;
	FString Build;              // 建造方式（船腹內建造／分段建造＋外部組裝）
};

/** 一種「武器 × 安裝方式」的外觀（武器外觀）。 */
struct FWeaponArt
{
	FString Weapon;             // 武器程式ID（LL、HP…）
	EArtMount Mount = EArtMount::Turret;
	EArtShape Shape = EArtShape::Ball;
	EArtSize Size = EArtSize::None;
	double Embed = 0;           // 嵌入船身比例（1/2 → 0.5）
	int32 FiringHoles = 1;      // 球上的射擊孔數（描述含「雙射擊孔」→ 2）
	FString Part;
};

/** 某艘船某種武器要畫幾座（砲塔換算）。 */
struct FShipArtMount
{
	FString Ship;
	FString Weapon;
	EArtMount Mount = EArtMount::Turret;
	int32 Visible = 0;          // 視覺數（座）：砲塔、發射孔
	int32 Racks = 0;            // 外掛發射架數
};

/** 船上的局部特徵（船艦特徵）：進出口、建造船台…。 */
struct FShipArtFeature
{
	FString Ship;
	FString Type;               // 進出口、建造船台…
	FString Style;              // 光幕式、外部連接…
	FString Side;               // 左舷、右舷、單側
	double Width = 0;
	double Height = 0;
	int32 Count = 1;
	double Position = -1;       // 中心距船首（公尺）；< 0 = 未指定
};

struct HOMECOMING_API FShipArtTable
{
	TArray<FShipArtShip> Ships;
	TArray<FWeaponArt> WeaponArt;
	TArray<FShipArtMount> Mounts;
	TArray<FShipArtFeature> Features;

	const FShipArtShip* FindShip(const FString& Id) const;
	const FWeaponArt* FindWeaponArt(const FString& Weapon, EArtMount Mount) const;
};

namespace HomecomingArt
{
	/** 預設資料夾：<專案>/../Data/Art */
	HOMECOMING_API FString DefaultArtDir();
	/** 解析 ShipArt.json 的內容；失敗時 OutErrors 列出原因。 */
	HOMECOMING_API bool ParseShipArt(const FString& JsonText, FShipArtTable& OutTable, TArray<FString>& OutErrors);
	/** 讀取 <Dir>/ShipArt.json。 */
	HOMECOMING_API bool LoadShipArt(const FString& Dir, FShipArtTable& OutTable, TArray<FString>& OutErrors);
}
