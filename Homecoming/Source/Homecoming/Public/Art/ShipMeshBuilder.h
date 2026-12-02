// 暫代模型產生器：依外觀資料（ShipArt）把船首、船身段、引擎、功能部件組成幾何形狀，並算出武器位置。
//
// 這是部件庫（Blender 製作的模型）完成前的暫代外觀（DESIGN_模組化艦船架構.md §5.2：找不到模型時的退路），
// 讓長、寬、高、骨架剪影、武器外形與數量先在遊戲中看得到。純表現層，不影響模擬。
// 座標：船的座標系，X = 船頭、Y = 右舷、Z = 上；原點 = 船的中心。
#pragma once

#include "CoreMinimal.h"
#include "Art/ShipArt.h"

/** 三角網格（平面著色：每個三角形有自己的頂點與法線）。 */
struct HOMECOMING_API FArtMesh
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;

	/** 加一個三角形。Outward = 這個面朝外的大致方向（決定正反面，背面不會被畫出來）。面積近 0 的三角形略過。 */
	void AddTri(const FVector& A, const FVector& B, const FVector& C, const FVector& Outward);
	void AddQuad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Outward);
	FBox GetBounds() const;
	bool IsEmpty() const { return Triangles.Num() == 0; }
	void Scale(double S);
};

/** 模型的各部分（各用一種材質）。 */
enum class EShipMeshPart : uint8
{
	Hull,        // 船殼（隊伍色）
	Fitting,     // 金屬零件：引擎噴口、外掛發射架、天線、環、機械臂（灰）
	Dark,        // 發射孔（深色）
	Hatch,       // 光幕式進出口（淡青色）
	EngineGlow,  // 引擎噴口內的光（橘）
	Count
};

enum class EHardpointKind : uint8
{
	Ball,     // 球形砲塔：一半嵌入船身，射擊孔轉向目標
	Pyramid,  // 長錐砲塔（電磁軌炮三角錐、電磁脈衝五邊錐）：整支轉向目標
};

/** 會轉動的砲塔（畫面層每畫面更新方向）。 */
struct FHardpoint
{
	FString Weapon;                       // 武器程式ID
	EHardpointKind Kind = EHardpointKind::Ball;
	int32 Sides = 3;                      // 錐的底面邊數
	FVector Pos = FVector::ZeroVector;    // 船殼表面上的位置
	FVector Normal = FVector::UpVector;   // 船殼表面朝外方向
	double Size = 1;                      // 球：直徑；錐：長度
	double Radius = 0.5;                  // 錐：底面外接圓半徑
	double Embed = 0.5;                   // 球：嵌入船身的比例（1/2 → 只露出上半球）
	int32 FiringHoles = 1;                // 球上的射擊孔數
};

/** 導彈／魚雷的發射口（畫面層：導彈從這裡射出）。 */
struct FLaunchPort
{
	FString Weapon;                       // 武器程式ID
	FVector Pos = FVector::ZeroVector;    // 出口位置：垂直發射孔 = 孔口；外掛發射架 = 前端
	FVector Dir = FVector::UpVector;      // 射出方向：垂直發射孔 = 船殼朝外；外掛發射架 = 船頭
	double Diameter = 1;
	bool bRack = false;                   // 外掛發射架
};

struct HOMECOMING_API FShipModel
{
	FArtMesh Parts[static_cast<int32>(EShipMeshPart::Count)];
	TArray<FHardpoint> Hardpoints;
	TArray<FLaunchPort> LaunchPorts;

	FArtMesh& Part(EShipMeshPart P) { return Parts[static_cast<int32>(P)]; }
	const FArtMesh& Part(EShipMeshPart P) const { return Parts[static_cast<int32>(P)]; }
};

namespace ShipMeshBuilder
{
	/**
	 * 依外觀資料組出暫代模型。外觀資料的單位是公尺，輸出乘上 Scale（100 = 公分）。
	 * Weapons：這艘船實際配置的武器ID（只畫這些）；nullptr = 依外觀資料全部畫。
	 */
	HOMECOMING_API FShipModel Build(const FShipArtShip& Ship, const FShipArtTable& Art, double Scale, const TSet<FString>* Weapons = nullptr);

	/** 長錐（砲塔用）：沿 +X，底面在 X = −BackFraction × Length、尖端在 X = (1 − BackFraction) × Length；一個頂點朝上（底邊平放）。 */
	HOMECOMING_API void AddPyramid(FArtMesh& Mesh, int32 Sides, double Length, double Radius, double BackFraction);

	// 尺寸級 → 相對船身斷面（寬、高取小者）的比例。暫定值，之後可移到外觀 Excel。
	HOMECOMING_API double BallDiameterFraction(EArtSize Size);
	HOMECOMING_API double HoleDiameterFraction(EArtSize Size);
	HOMECOMING_API double RackDiameterFraction(EArtSize Size);
}
