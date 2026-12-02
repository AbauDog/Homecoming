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
class UMaterialInstanceDynamic;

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
		struct FLauncher
		{
			int32 WeaponIndex = INDEX_NONE;
			FVector LocalPos = FVector::ZeroVector; // 發射口（船的座標系，公分，已含顯示倍率）
			FVector LocalDir = FVector::UpVector;   // 射出方向
			float DiameterCm = 100.f;
			bool bRack = false;                     // 外掛發射架（否則 = 垂直發射孔）
		};
		TArray<FLauncher> Launchers;              // 垂直發射孔、外掛發射架（依暫代模型）
		TMap<int32, int32> NextLauncher;          // 武器 → 下一枚用第幾個發射口（輪流）

		// ---- 損傷表現（純表現；見 UpdateDamageEffects）----
		FVector RenderPos = FVector::ZeroVector;  // 本畫面內插後的位置與方向（UpdateVisuals 更新）
		FQuat RenderRot = FQuat::Identity;
		FVector HullCenter = FVector::ZeroVector; // 船殼外框（船的座標系，X = 船頭；公分）：中心與半長（當成橢球）
		FVector HullExtent = FVector(100.f);
		float ArmorFrac = 1.f;                    // 裝甲比例（每 tick 更新）
		TObjectPtr<UMaterialInstanceDynamic> HullMaterial; // 這艘船自己的船殼材質（燒焦變暗；由網格元件持有）
		float CharApplied = 0.f;                  // 目前套用的燒焦程度
		struct FDamagePoint
		{
			FVector Local;   // 船殼上的位置（船的座標系）
			FVector Normal;  // 朝外方向（船的座標系）
			float NextSmoke = 0.f, NextFire = 0.f;
		};
		TArray<FDamagePoint> DamagePoints;        // 冒煙／起火的位置（依船 Id 固定）
		float NextCritical = 0.f;                 // 重傷：下一次小爆炸的時間
		float LastShieldFlash = -100.f;           // 護盾光殼上次閃的時間（避免連續閃）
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

	/** 依暫代模型的武器位置建立砲塔（座數依外觀 Excel「砲塔換算」）與發射口。 */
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

	/**
	 * 導彈從發射口射出（純表現；模擬中導彈從船的中心出發）：
	 * 剛發射時先沿發射口方向（垂直發射孔 = 船殼朝外、外掛發射架 = 船頭）推出，Duration 秒內平順接到模擬位置。
	 * 模擬中一次齊射每 0.4 秒射出一枚，同一組武器輪流使用各發射口。
	 * 飛行中加上不規則的規避位移（見 WeaveOffset）。
	 */
	struct FLaunchFx
	{
		int32 ShipId = 0;
		FVector LocalPos = FVector::ZeroVector;
		FVector LocalDir = FVector::UpVector;
		FVector LastShipPos = FVector::ZeroVector; // 發射時的船位置與方向（船被擊毀後用）
		FQuat LastShipRot = FQuat::Identity;
		float Born = 0.f;
		float Duration = 1.f;
		float EjectCmPerSec = 4000.f;
		float PortDiameterCm = 100.f;
		bool bRack = false;
		bool bExitFxDone = false; // 出口的火光與白煙（垂直發射孔）已產生
	};
	TMap<int32, FLaunchFx> Launches; // 導彈 Id → 發射過程

	/**
	 * 規避飛行（純表現；模擬中導彈直線追蹤，命中時間不變）：在垂直於飛行方向的兩軸上，各用兩個不同頻率的正弦疊加
	 * （頻率、相位依導彈 Id 固定）成不規則的蛇行。幅度 Env（0～1）每秒最多變化 1：發射後逐漸加大，
	 * 距目標 600 公尺內逐漸收斂（80 公尺內 = 0，引爆位置與模擬一致），失去鎖定（引擎熄火）時為 0。
	 * 兩軸沿飛行方向平行移動（投影上一 tick 的軸），轉彎時不會突然翻轉。
	 */
	struct FWeaveState
	{
		float EnvPrev = 0.f, EnvCurr = 0.f;   // 上一 tick、目前 tick 的幅度
		float TimePrev = 0.f, TimeCurr = 0.f; // 對應的特效時間
		FVector Side = FVector::RightVector, Lift = FVector::UpVector;
		float Freq[4] = {}, Phase[4] = {};    // 側向 2 個、上下 2 個
		float AmplitudeCm = 2000.f;
	};
	TMap<int32, FWeaveState> Weaves;
	/** 每 tick 更新規避幅度與兩軸（SnapshotAfterStep）。 */
	void UpdateWeave(const FSimProjectile& P, const FVector& Pos, const FVector* Last);
	/** 特效時間 Time 的規避位移（公分）。 */
	FVector WeaveOffset(int32 Id, float Time) const;
	TMap<int32, FVector> ProjectileShown; // 導彈 Id → 上一個畫面實際畫出的位置（點防光束、攔截爆炸對準用）
	/** 新出現的導彈：分配發射口（同一艘船同一組武器輪流使用各發射口）。 */
	void StartLaunch(const FSimProjectile& P);
	/** 導彈在特效時間 Time 的畫面位置（SimPos = 模擬內插位置）；bOutVisible = false：還沒輪到出口。 */
	FVector ProjectileRenderPos(int32 Id, const FVector& SimPos, float Time, bool* bOutVisible = nullptr) const;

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
		int32 TargetShipId = 0;  // 直射打船：射出時在目標上畫命中效果
		uint8 Impact = 0;        // 0 = 無、1 = 打在護盾、2 = 打到裝甲
		bool bHeavyImpact = false;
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

	/**
	 * 爆炸火光（純表現）：
	 * - 火球：引擎內建球體＋加法混合的發光材質（EmissiveMeshMaterial，貼圖換成純白），由白熱 → 黃 → 橘 → 暗紅並淡出，
	 *   同時快速膨脹；一次爆炸由核心、主火球與幾團偏移的火團疊成。
	 * - 火花：從中心飛散、逐漸減速變暗的亮線。
	 * - 閃光：短暫的點光源，照亮附近船殼（同時最多 MaxFlashLights 盞）。
	 * 船艦擊毀：中心先爆一團（蓋住消失的船身）→ 沿船身連環爆炸 → 主爆炸＋衝擊波圓環，大船連環較久。
	 */
	struct FFireBlobFx
	{
		FVector Center;
		FVector DriftCmPerSec = FVector::ZeroVector; // 隨船的殘餘速度飄移
		float RadiusCm = 100.f;  // 最大半徑
		float Born = 0.f, Life = 0.5f; // Born 可能在未來（延遲爆炸）
		FLinearColor Hot, Cool;  // 燃燒中 → 冷卻時的顏色（開頭另有白熱閃光）
		float Brightness = 1.f;
		float StartScale = 0.2f; // 一開始的大小比例（之後膨脹到 1）
		FLinearColor FlashColor = FLinearColor(1.f, 0.92f, 0.75f); // 開頭 12% 的閃光顏色（護盾用淡藍）
		int32 FollowShipId = 0;  // ≠ 0：跟著這艘船移動（位置 = 船 + LocalOffset；船消失後停在最後位置）
		FVector LocalOffset = FVector::ZeroVector;
		FVector EllipsoidCm = FVector::ZeroVector; // ≠ 0：依船的方向畫成橢球（三軸半徑；護盾光殼）
	};
	struct FSparkFx
	{
		FVector Origin;
		FVector VelocityCmPerSec;
		float Born = 0.f, Life = 0.5f;
		float LengthCm = 100.f;
		FLinearColor Color;
	};
	struct FFlashFx
	{
		FVector Center;
		float Born = 0.f, Life = 0.5f;
		float PeakCandela = 0.f;
		float RadiusCm = 1000.f;  // 光照範圍
	};
	static constexpr int32 MaxFlashLights = 8;
	/** 一次爆炸：火球（核心＋主火球＋偏移火團）、火花、（可選）閃光。Delay = 幾秒後才開始。 */
	void SpawnExplosion(const FVector& Center, float RadiusCm, int32 NumSparks, bool bFlash, const FVector& DriftCmPerSec = FVector::ZeroVector, float Delay = 0.f);
	/** 船艦擊毀的連環爆炸（大小、時間依船長）。 */
	void SpawnShipExplosion(const FShipVisual& V);
	/** 每畫面更新火球（元件池）、閃光（點光源池），並畫火花（在 DrawEffects 清除線段之後呼叫）。 */
	void UpdateExplosions();
	FFireBlobFx& AddFireBlob(const FVector& Center, float RadiusCm, float Born, float Life, const FLinearColor& Hot, const FLinearColor& Cool, float Brightness);
	void AddSpark(const FVector& Origin, const FVector& VelocityCmPerSec, float Life, float LengthCm, const FLinearColor& Color);

	/**
	 * 損傷表現（2026-12-02，純表現）：依裝甲比例分段——
	 * 70% 以下冒煙（損傷點 k 在 70% − 12%×k 以下開始冒），40% 以下起火（最多 3 處，40%／30%／20%），
	 * 45% 以下船殼逐漸燒焦變暗，20% 以下間歇小爆炸（10% 以下更頻繁）。在 DrawEffects 清除線段之後呼叫。
	 */
	void UpdateDamageEffects();
	/** 損傷點：依船 Id 固定的亂數，在船殼橢球上取 2～6 點（船越大越多）。 */
	void SetupDamagePoints(int32 ShipId, FShipVisual& V);
	/** 船殼橢球上、從中心往 LocalDir 方向的表面點（船的座標系）；Inflate = 半徑放大倍率（護盾殼用）。 */
	static FVector HullSurfacePoint(const FShipVisual& V, const FVector& LocalDir, float Inflate = 1.f, float PadCm = 0.f);
	/**
	 * 命中效果：護盾 = 護盾殼上的藍色亮斑＋整個光殼閃一下（每艘船最多每 0.25 秒一次）；
	 * 裝甲 = 船殼命中點的橘色火花＋小火團。bHeavy = 重雷射、電磁軌炮（效果較大）。
	 */
	void SpawnImpact(int32 TargetId, const FVector& From, const FVector& To, bool bShield, bool bHeavy);
	/** 煙團：半透明灰色球體（M_SimpleTranslucent，Color 的 A = 不透明度），往外飄、膨脹、淡出；船移動時留下一串煙。 */
	struct FSmokePuff
	{
		FVector Origin;
		FVector VelocityCmPerSec;
		float Born = 0.f, Life = 2.f;
		float StartRadiusCm = 50.f, EndRadiusCm = 150.f;
		float Gray = 0.35f;
		FVector StretchDir = FVector::ForwardVector; // 船移動時沿速度方向拉長，接到下一團（不會變成一顆一顆的虛線）
		float StretchCm = 0.f;
	};
	static constexpr int32 MaxSmokePuffs = 400; // 同時最多幾團（超過就暫停冒煙）
	TArray<FSmokePuff> SmokePuffs;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> SmokePool;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> SmokeWarmup;
	UPROPERTY() TObjectPtr<UMaterialInterface> SmokeMaterial;
	UStaticMeshComponent* AddSmokePoolComponent();
	/** 不用的煙團元件：完全透明、縮到極小（不隱藏，理由同火球）。 */
	static void ParkSmokePoolComponent(UStaticMeshComponent* C);
	UPROPERTY() TObjectPtr<UMaterialInterface> BaseShapeMaterial;   // 引擎內建形狀材質（每艘船的船殼材質由它建立）
	TArray<FFireBlobFx> FireBlobs;
	TArray<FSparkFx> Sparks;
	TArray<FFlashFx> Flashes;
	FRandomStream FxRandom{ 20261202 }; // 只給特效用（位置、方向的變化），不影響模擬
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> FirePool;           // 火球元件（重複使用）
	UPROPERTY() TArray<TObjectPtr<class UPointLightComponent>> FlashPool;    // 閃光點光源（重複使用）
	UPROPERTY() TObjectPtr<UMaterialInterface> FireMaterial;                 // 加法混合的發光材質；讀不到時不畫火球
	UPROPERTY() TObjectPtr<class UTexture> WhiteTexture;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> FireWarmup; // 一直在鏡頭前方的黑色火球（看不見）：讓材質的繪製狀態開局就編譯好
	static constexpr int32 InitialFirePool = 96; // 開局先建的火球元件數（每次爆炸 6 團）
	UStaticMeshComponent* AddFirePoolComponent();
	void ParkFirePoolComponent(UStaticMeshComponent* C);
	/**
	 * 命令列 -DemoExplosion（截圖驗證用）：開局 DemoExplosionAt 秒（預設 0.5，-DemoExplosionAt=秒）在戰場中心
	 * 製造驅逐艦擊毀、反艦導彈與追蹤導彈引爆、攔截。
	 */
	bool bDemoExplosion = false;
	float DemoExplosionAt = 0.5f;
	/** 命令列 -DemoDamage（截圖驗證用）：藍隊各艦依 Id 輪流「顯示成」裝甲 60%／35%／15%／5%（只改顯示，模擬不變）。 */
	bool bDemoDamage = false;
	bool bDemoExplosionDone = false;
	void RunDemoExplosion();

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
