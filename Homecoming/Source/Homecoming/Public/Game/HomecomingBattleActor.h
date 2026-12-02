// 畫面版戰場（第 4 步）：持有確定性模擬（FSimLockstepRunner），每秒 20 tick 推進，並把船艦、導彈畫出來。
//
// 指令一律走 FSimCommandScheduler（輸入延遲 2 tick）→ 指令包 → FSimLockstepRunner，
// 與多人連線同一條路徑（目前只有本機一位玩家）。畫面在兩個 tick 之間做內插，模擬本身不受影響。
// 單位換算：模擬 1 公尺 = 畫面 100 公分（UE 單位）；模擬的 z 軸 = 畫面的上下（深度軸）。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SimLockstep.h"
#include "Battle/BattleSim.h"
#include "Art/ShipArt.h"
#include "Art/ShipMeshBuilder.h"
#include "HomecomingBattleActor.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UPrimitiveComponent;
class UProceduralMeshComponent;
class UMaterialInterface;

/** 移動時的陣型（GDD §5.3；G 鍵循環切換）。陣型朝向 = 移動方向（水平）。 */
enum class EHomecomingFormation : uint8
{
	Keep,    // 保持隊形：各艦維持與艦隊中心的相對位置
	Line,    // 橫隊：左右一字排開
	Column,  // 縱隊：沿移動方向前後排列
	Wedge,   // 楔形：前尖後寬
	Sphere,  // 球形：立體包圍中心
	Spread,  // 散開：立體方格、間距加倍（防範圍武器）
	Count
};
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

UCLASS()
class HOMECOMING_API AHomecomingBattleActor : public AActor
{
	GENERATED_BODY()

public:
	AHomecomingBattleActor();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** 規格資料載入成功、場景已建立。失敗時看 GetLoadError()。 */
	bool IsReady() const { return bReady; }
	const FString& GetLoadError() const { return LoadError; }
	const FSimWorld& GetSimWorld() const { return Runner.GetWorld(); }
	const HomecomingBattle::FBattleSetup& GetSetup() const { return Setup; }

	/** 模擬座標（公尺）→ 畫面座標（公分）。 */
	static FVector SimToWorld(const FFixVec3& P);
	/** 戰場中心（兩隊方陣中間），供攝影機初始位置使用。 */
	FVector GetBattleCenter() const;

	/** 單人時間控制（GDD §5.5：暫停、0.5x、1x；多人不提供）。 */
	void TogglePause() { bPaused = !bPaused; }
	bool IsPaused() const { return bPaused; }
	void SetTimeScale(float InScale) { TimeScale = InScale; }
	float GetTimeScale() const { return TimeScale; }

	/** 射程顯示：滑鼠指向的船顯示各武器射程；R 鍵切換「顯示全部船艦的射程」。 */
	void ToggleShowAllRanges() { bShowAllRanges = !bShowAllRanges; }
	bool IsShowingAllRanges() const { return bShowAllRanges; }
	/** 滑鼠指向的船與其武器射程（畫面文字用）；沒有指向任何船時為空字串。 */
	FString GetHoverText() const;

	// ---- 4.2 選取與指令（玩家操控 PlayerTeam，另一隊由暫定 AI 操控）----
	int32 GetPlayerTeam() const { return PlayerTeam; }
	int32 GetHoveredShipId() const { return HoveredShipId; }
	/** 船艦的隊伍；不存在回傳 −1。 */
	int32 GetShipTeam(int32 ShipId) const;
	/** 船艦目前的畫面位置（內插後）。 */
	bool GetShipRenderPos(int32 ShipId, FVector& Out) const;
	/** 螢幕矩形（像素）內的我方船艦。 */
	TArray<int32> GetOwnShipsInScreenRect(const FVector2D& A, const FVector2D& B) const;
	TArray<int32> GetOwnShipIds() const;
	/** 選取（只會有我方、還存在的船；船被擊毀時自動移除）。 */
	TSet<int32>& GetSelection() { return Selection; }
	const TSet<int32>& GetSelection() const { return Selection; }
	/** 選取艦隊的中心（畫面位置的平均）；沒有選取時回傳 false。 */
	bool GetSelectionCentroid(FVector& Out) const;
	/** 選取艦隊的組成文字（例：Destroyer×2 + Escort×1）。 */
	FString GetSelectionText() const;

	/** 下達指令：交給主機排程（輸入延遲 2 tick），與多人連線同一條路徑。 */
	void IssueCommand(const FSimCommand& Command);
	/** 選取的船移動到 Target（畫面座標），依目前陣型排列（保持隊形 = 維持與艦隊中心的相對位置）。 */
	void IssueMove(const FVector& Target);
	/** 依目前陣型算出各艦的目的地（移動預覽與下令共用）；依船艦 Id 排序。 */
	void ComputeDestinations(const FVector& Target, TArray<TPair<int32, FVector>>& Out) const;
	EHomecomingFormation GetFormation() const { return Formation; }
	void CycleFormation() { Formation = static_cast<EHomecomingFormation>((static_cast<uint8>(Formation) + 1) % static_cast<uint8>(EHomecomingFormation::Count)); }
	static const TCHAR* FormationName(EHomecomingFormation F);
	/** 一鍵深度散開（GDD §5.2）：拉開選取艦船的間距並分成上中下三層，間距至少為敵方範圍武器半徑的 2 倍。 */
	void IssueDepthSpread();
	/** 有敵方魚雷（範圍武器）正鎖定選取中的船 → 顯示「建議散開」。 */
	bool IsTorpedoIncomingToSelection() const;
	/** 選取的船指定攻擊目標，並移動到該目標的攻擊距離內。 */
	void IssueAttack(int32 TargetShipId);
	void IssueStop();
	/** 只改高度：選取的船（移動中的以目的地為準）上升／下降 DeltaZ 公分，水平位置不變。 */
	void IssueVerticalMove(float DeltaZCm);
	/** 選取艦船的彈藥（選一艘 = 該艦各武器的剩餘／總量；多艘 = 合計）；沒有選取時為空字串。 */
	FString GetSelectionAmmoText() const;

	/**
	 * 移動預覽（按住右鍵時）：戰術平面 = 通過選取艦隊中心高度的水平面（格線），PlanePoint = 游標在平面上的點；
	 * DepthOffset = 深度偏移（公分，Shift + 滑鼠上下拖曳、Q／E、Shift + 滾輪調整）。最終目的地 = PlanePoint + 深度偏移。
	 */
	struct FMovePreview
	{
		bool bActive = false;
		FVector PlanePoint = FVector::ZeroVector;
		float DepthOffset = 0.f;
	};
	FMovePreview MovePreview;
	FVector GetPreviewTarget() const { return MovePreview.PlanePoint + FVector(0.f, 0.f, MovePreview.DepthOffset); }
	/** 格線間距（公分）：依攝影機距離取整齊的數字（50／100／250／500／1000… 公尺）。 */
	float GetGridStep() const { return GetGridStepAt(MovePreview.PlanePoint); }
	/** 同上，但以攝影機到 P 的距離決定。 */
	float GetGridStepAt(const FVector& P) const;

	/** 船艦顯示大小倍率（預設 1 = 實際比例；-VisualScale=3 可放大方便遠看）。 */
	UPROPERTY(EditAnywhere, Category = "Homecoming") float VisualScale = 1.f;

private:
	/**
	 * 砲塔（純表現；外形依「模組化艦船架構.xlsx」武器外觀）。位置在船殼上（船的座標系：X = 船頭、Z = 上）。
	 * 球形砲塔：一半嵌入船身，開火時球轉向目標、光束從射擊孔射出；長錐砲塔（電磁軌炮、電磁脈衝）：整支轉向目標，
	 * 電磁軌炮開火時向後座再復原。閒置一段時間後轉回船頭方向。
	 */
	struct FTurret
	{
		EHardpointKind Kind = EHardpointKind::Ball;
		TObjectPtr<UPrimitiveComponent> Body;      // 球（引擎內建球體）或長錐（程序網格）
		TArray<TObjectPtr<UStaticMeshComponent>> Holes; // 球上的射擊孔
		int32 WeaponIndex = INDEX_NONE;
		FVector LocalPos = FVector::ZeroVector;    // 船殼表面上的位置（公分，船的座標系，已含顯示倍率）
		FVector LocalNormal = FVector::UpVector;   // 船殼表面的朝外方向
		float Size = 100.f;                        // 球：直徑；錐：長度（公分）
		float Radius = 20.f;                       // 錐：底面半徑
		float Embed = 0.5f;                        // 球：嵌入船身的比例
		float RecoilStart = -100.f;                // 後座力開始的特效時鐘（電磁軌炮）
		FVector AimPoint = FVector::ZeroVector;    // 最近一次開火的目標位置
		float AimUntil = -1.f;                     // 特效時鐘：這之前持續瞄準 AimPoint
		bool bSnapAim = false;                     // 剛開火：立刻對準
		FVector CurrentDir = FVector::ForwardVector; // 目前射擊方向（世界座標）
		FVector Muzzle = FVector::ZeroVector;      // 目前射擊孔／砲口位置（世界座標）
	};

	struct FShipVisual
	{
		TObjectPtr<USceneComponent> Mesh;          // 暫代模型（程序網格）；沒有外觀資料時為圓錐
		FQuat MeshRotOffset = FQuat::Identity;     // 圓錐要轉成尖端朝船頭
		FVector PrevPos = FVector::ZeroVector;
		FVector CurrPos = FVector::ZeroVector;
		FQuat PrevRot = FQuat::Identity;
		FQuat CurrRot = FQuat::Identity;
		int32 Team = 0;
		FString ShipId;                   // 程式ID（例：Destroyer）
		float LengthCm = 0.f;             // 顯示長度
		TArray<FTurret> Turrets;
		int32 NextPointDefenseTurret = 0; // 點防射擊輪流使用的砲台
	};

	/** 找出滑鼠指向的船（螢幕上離游標最近、且在船身大小範圍內）。 */
	void UpdateHover();
	/**
	 * 血條：船的上方、面向鏡頭，長度與粗細以螢幕像素計算（任何縮放都看得清楚）。
	 * 裝甲條（綠 → 黃 → 紅，缺少的部分為暗灰）；有護盾的船上方再一條護盾條（青藍；癱瘓中整條為紫色＝護盾失效）。
	 */
	void DrawHealthBars();
	/** 射程圈：指向的船畫水平圓＋兩個垂直圓（射程是球）；顯示全部時每艘船只畫淡的水平圓。 */
	void DrawRanges();
	void DrawCircle(const FVector& Center, const FVector& AxisX, const FVector& AxisY, float RadiusCm, const FLinearColor& Color, float Thickness, int32 Sides);
	/** 射程圈的顏色：雷射 = 隊伍色、電磁軌炮 = 黃、導彈／魚雷 = 橘、點防 = 灰、電磁脈衝 = 藍紫。 */
	static FLinearColor RangeColor(const FSimWeaponSpec& W, int32 Team);

	/** 選取圓環（我方選取的船腳下綠色圓環）與移動預覽（戰術平面格線、深度標尺、各艦目的地）。 */
	void DrawSelectionAndPreview();

	/** 船的實際長度（公分，不含顯示倍率）：陣型間距用。 */
	float RealLengthCm(const FShipVisual& V) const { return V.LengthCm / FMath::Max(VisualScale, 0.01f); }

	EHomecomingFormation Formation = EHomecomingFormation::Keep;
	int32 PlayerTeam = 0;         // 玩家操控的隊伍（藍隊 A）
	int32 AiTeam = 1;             // 暫定 AI 操控的隊伍；命令列 -AutoBothTeams = 兩隊都由 AI 操控（−1）
	TSet<int32> Selection;
	int32 HoveredShipId = 0;
	int32 ForcedHoverShipId = 0;  // 命令列 -HoverShip=（截圖驗證用）
	bool bShowAllRanges = false;  // 命令列 -ShowRanges 開局即顯示

	/** 依暫代模型的武器位置建立砲塔（座數依外觀 Excel「砲塔換算」）。 */
	void CreateTurrets(FShipVisual& V, const FShipModel& Model);
	/** 每畫面更新砲塔位置與射擊方向。 */
	void UpdateTurrets(FShipVisual& V, const FVector& ShipPos, const FQuat& ShipRot, float DeltaSeconds);
	/** 依外觀資料建立船的暫代模型（同艦種共用快取）；回傳 nullptr = 沒有外觀資料（改用圓錐）。 */
	UProceduralMeshComponent* CreateShipModel(const FString& ShipId, const FSimShipSpec& Spec, int32 Team, const FShipModel*& OutModel);
	UStaticMeshComponent* MakeMeshPart(UStaticMesh* Mesh, UMaterialInterface* Material);
	void DestroyShipVisual(FShipVisual& V);

	bool SetupBattle();
	void StepOneTick();
	void SnapshotAfterStep();
	void UpdateVisuals(float Alpha);
	/** 射線顯影（GDD §5.2）：把上一 tick 的開火事件加入特效清單（光束；引爆、電磁脈衝畫成擴散的圓環）。 */
	void QueueFireEffects();
	void QueueBurst(const FVector& Center, float RadiusCm, const FLinearColor& Color, float LifeTime);
	/** 每畫面清除重畫：煙跡、尾焰、光束（淡出）、圓環（擴散並淡出）。 */
	void DrawEffects(float Alpha);
	void DrawRing(const FVector& Center, float RadiusCm, const FLinearColor& Color, float Thickness);
	/** 線寬（公分）：依與攝影機的距離換算，讓光束在任何縮放下都約 Pixels 個像素寬。 */
	float ThicknessForPixels(const FVector& At, float Pixels) const;
	/** 尾焰與煙跡：每 2 tick 記錄一次導彈位置；導彈消失後煙跡繼續淡出。 */
	void RecordTrails();
	/** 煙跡（越舊越暗、越寬）與尾焰（導彈後方的明亮短焰）。 */
	void DrawTrails(float Alpha);
	void HandleAutoScreenshot(float DeltaSeconds);

	bool bReady = false;
	FString LoadError;
	HomecomingBattle::FBattleSetup Setup;
	FSimSpecTable Table;
	FSimLockstepRunner Runner;
	FSimCommandScheduler Scheduler;
	TMap<int32, FFix> Standoff;     // 暫定 AI 的停止距離

	/**
	 * 紅隊編隊戰術（遊戲層，只在本機戰場用；批次模擬仍用暫定 AI）：
	 * 戰鬥機分 3 隊、每隊排成三角形（1／2／3 排），三隊再排成大三角形（領隊在前、兩翼在後方左右、上下錯開）進攻，
	 * 接近敵艦後各隊各自找最近的敵艦繞著飛；轟炸機排成散開的立體牆接近，進入攻擊距離後各自分配不同目標、繞著目標飛。
	 * 繞行半徑 = 停止距離，三隊／各機的繞行面傾斜不同（立體包圍），不會停在原地。
	 * 其餘船艦照暫定 AI。
	 */
	void SetupTactics();
	void TacticalAICommands(TArray<FSimCommand>& Out) const;
	int32 TacticsTeam = -1;
	TArray<TArray<int32>> FighterSquads;
	TArray<int32> BomberWing;
	// 戰術狀態（每 0.5 秒的 AI 計算會更新；只影響要送出的指令，不在模擬內）
	mutable bool bFightersEngaged = false;
	mutable bool bBombersEngaged = false;
	mutable TMap<int32, int32> BomberTargets; // 轟炸機 Id → 分配的目標敵艦 Id
	double Accumulator = 0;         // 尚未推進的時間（秒）
	bool bPaused = false;
	float TimeScale = 1.f;

	TMap<int32, FShipVisual> Ships; // 船艦 Id → 顯示
	TMap<int32, FVector> ProjectilePrev; // 導彈 Id → 上一 tick 位置（內插用）
	TMap<int32, FVector> ProjectileCurr;

	struct FTrail
	{
		TArray<FVector> Points;  // 由舊到新
		TArray<float> Times;     // 記錄時的畫面時間（TrailClock）
		float LifeTime = 2.f;    // 煙跡存在秒數
		float FlameLengthCm = 0; // 尾焰長度
		float FlamePixels = 3.f; // 尾焰粗細
		bool bAlive = true;      // 導彈還在飛
		bool bLockLost = false;  // 被干擾失去鎖定：不畫尾焰、這段期間的煙跡較淡
		float LockLostTime = 0.f; // 最近一次失去鎖定的畫面時間
		float RelockTime = 0.f;   // 最近一次重新鎖定（10 秒後）的畫面時間
	};
	TMap<int32, FTrail> Trails;  // 導彈 Id → 煙跡
	float TrailClock = 0.f;      // 特效用的時間（煙跡、光束、圓環）：暫停時停止、隨倍速變化

	/**
	 * 自己管理存在時間的特效（不用線段元件的存在時間：光束常比一個畫面還短，會在畫出來之前就被刪掉）。
	 * 每個特效至少畫一個畫面才移除。
	 */
	struct FBeamFx
	{
		FVector From, To;
		int32 ShooterId = 0;        // 從砲台射出時：每畫面以砲口位置為起點
		int32 TurretIndex = INDEX_NONE;
		FLinearColor Color;
		float Pixels = 1.f;
		float Born = 0.f, Life = 0.1f;
		bool bOnTop = false;  // 畫在最上層（點防光束常整段在船體內）
		bool bDrawn = false;
		bool bStarted = false; // 已到發射時間（錯開發射：Born 可能在未來）
	};
	/** 錯開發射：到了發射時間的光束，讓對應砲台轉向目標（在更新砲台之前呼叫）。 */
	void StartPendingBeams();
	struct FBurstFx
	{
		FVector Center;
		float RadiusCm = 0.f;
		FLinearColor Color;
		float Born = 0.f, Life = 0.5f;
		bool bDrawn = false;
	};
	TArray<FBeamFx> BeamFx;
	TArray<FBurstFx> BurstFx;

	UPROPERTY() TArray<TObjectPtr<USceneComponent>> ShipMeshes; // 讓 GC 知道這些元件被使用（船、砲塔、射擊孔）
	FShipArtTable Art;                     // 外觀資料（Data/Art/ShipArt.json）
	bool bHasArt = false;
	TMap<FString, FShipModel> ModelCache;  // 艦種 → 暫代模型
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> DarkMaterial;    // 發射孔、射擊孔
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> HatchMaterial;   // 光幕式進出口
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> GlowMaterial;    // 引擎噴口
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;
	UPROPERTY() TObjectPtr<class ULineBatchComponent> EffectLines;    // 煙跡、尾焰、光束、圓環（每畫面清除重畫）
	UPROPERTY() TArray<TObjectPtr<UInstancedStaticMeshComponent>> ProjectileMeshes; // 依隊伍
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> LockLostMesh;             // 被干擾失去鎖定的導彈（灰色）
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> TeamMaterials;         // 依隊伍
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> TurretMaterial;                 // 砲台：灰色金屬
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	float LastDeltaSeconds = 0.f;

	// 自動截圖（驗證用）：-AutoScreenshot=秒數 → 到時截圖，再過 1 秒結束程式
	float AutoScreenshotAt = -1.f;
	float Elapsed = 0.f;
	bool bScreenshotTaken = false;
};
