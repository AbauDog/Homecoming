// 確定性模擬世界：每秒 20 tick，所有狀態只能透過「指令」改變。
//
// lockstep(確定性鎖步) 流程：各玩家把指令（tick 編號 + 玩家 + 內容）送給主機 →
// 主機排序後廣播 → 每台電腦用同一串指令推進同一個 FSimWorld → 每 tick 比對 Checksum。
// 這裡只負責「推進」與「校驗碼」；網路與指令排序由上層處理。
#pragma once

#include "SimVec.h"
#include "SimSpec.h"
#include "SimRandom.h"

/** 船上一組武器的執行狀態（對應 FSimWeaponMount）。 */
struct FSimWeaponState
{
	int32 WeaponIndex = INDEX_NONE; // FSimWorld 規格表中的武器索引
	int32 Count = 0;                // 發射單元數：每次齊射 Count 發
	int32 Ammo = 0;                 // 剩餘彈藥；SimUnlimitedAmmo = 無限
	int32 Cooldown = 0;             // 距離下次可開火的 tick 數（0 = 可開火）
	int32 SalvoLeft = 0;            // 發射器：這次齊射還沒射出的枚數（每 SimCombat::LauncherReleaseIntervalTicks 射出一枚）
	int32 SalvoTimer = 0;           // 發射器：距離下一枚射出的 tick 數
	int32 SalvoTargetId = 0;        // 發射器：這次齊射的目標（被擊毀時改打目前的目標）
};

/**
 * 模擬中的一艘船。
 *
 * 移動模型：船只沿船頭方向（Forward）推進。船頭每 tick 最多轉「轉向率 ÷ 20」度；
 * 船頭與目標方向偏差超過 60° 時不推進（並減速），所以轉得慢的大船會「先轉向、再推進」。
 *
 * 戰鬥（第 3 步）：護盾只擋能量武器；實體武器直接打裝甲；裝甲歸零即擊毀（見 SimCombat.h）。
 */
struct FSimShip
{
	int32 Id = 0;
	int32 Team = 0;
	FFixVec3 Position;
	FFixVec3 Velocity;          // = Forward × Speed（由 Forward、Speed 推出，供表現層與測試使用）
	FFixVec3 Forward;           // 船頭方向（單位向量）
	FFix Speed;                 // 沿船頭方向的速率，公尺/秒（不會是負的）
	FFix MaxSpeed;              // 公尺/秒
	FFix MaxAccel;              // 公尺/秒²
	FFix TurnRateDegPerSec;     // 度/秒
	FFix TurnSinPerTick;        // 每 tick 最大轉角的 sin（建立時以定點數算好，模擬中不再計算三角函數）
	FFix TurnCosPerTick;        // 每 tick 最大轉角的 cos
	bool bHasMoveTarget = false;
	FFixVec3 MoveTarget;

	// ---- 戰鬥 ----
	FFix Armor;                     // 目前裝甲（耐久）；≤ 0 時在該 tick 結束時擊毀
	FFix MaxArmor;
	FFix Shield;                    // 目前護盾（只擋能量武器）
	FFix ShieldMax;
	FFix ShieldRegenPerSec;
	int32 ShieldRegenDelayTicks = 0; // 受擊後停止回復的時間
	int32 ShieldRegenCooldown = 0;   // 距離恢復回復還有幾 tick（受擊時重設）
	bool bLargeShip = false;
	int32 AttackTargetId = 0;        // 玩家指定的攻擊目標（0 = 自動選最近的敵艦）
	TArray<FSimWeaponState> Weapons;
	int32 DisabledTicks = 0;         // 電磁脈衝癱瘓剩餘時間：護盾歸零並失效、能量武器停止
	int32 DisableImmuneTicks = 0;    // 癱瘓解除後的免疫剩餘時間
	int32 ImmunityOnRecover = 0;     // 這次癱瘓解除時要給的免疫時間（取自命中的癱瘓武器）

	// ---- 裝備（3.4；同種裝備多件時不疊加，取最大值）----
	FFix HullVolume;                 // 船體體積（牽引光束判斷能否拖行）
	FFix JammerRange;                // 干擾器作用半徑（0 = 沒有干擾器）；癱瘓中失效
	FFix JammerChance;               // 射向半徑內友艦的導彈失去鎖定的機率
	FFix DecoyChance;                // 誘餌：追蹤導彈改追誘餌的機率（0 = 沒有誘餌投放器）
	int32 DecoyDurationTicks = 0;
	int32 DecoyCooldownTicks = 0;
	int32 DecoyActiveTicks = 0;      // 誘餌剩餘作用時間
	int32 DecoyCooldown = 0;         // 距離可再次釋放的 tick 數（從釋放時開始計）
	FFix TractorRange;               // 牽引光束射程（0 = 沒有牽引光束）
	FFix TractorMaxHullVolume;       // 可拖行的船體體積上限
	int32 TractorCooldownTicks = 0;
	int32 TractorTargetId = 0;       // 牽引中的目標（0 = 未牽引）
	int32 TractorCooldown = 0;       // 光束中斷或放開後的充能剩餘時間
	// 每 tick 移動前由牽引光束重新計算
	int32 TowedById = 0;             // 被哪艘船拖行（0 = 沒有）：不自行移動，跟著拖行者位移
	FFix SpeedMultiplier = FFix::One(); // 最高速度倍率（拖行者 × 拖行倍率；拖不動的目標 × 超重倍率）
	FFix TurnMultiplier = FFix::One();  // 轉向率倍率（拖不動的目標 × 超重倍率）
	FFix TurnStepRad;                // 每 tick 最大轉角（弧度），轉向率被降低時重新計算 sin／cos 用

	bool IsDisabled() const { return DisabledTicks > 0; }
};

/**
 * 船身四面（上、下、右舷、左舷）的朝外方向，用來判斷半球射角（見 SimCombat::HasHemisphereArc）。
 * 船沒有滾轉：右舷 = 世界上方 × 船頭、上 = 船頭 × 右舷（與表現層 FRotationMatrix::MakeFromX 相同；
 * 船頭幾乎垂直時改以 +X 當參考）。只用內積的正負號判斷，所以不需要正規化。
 */
struct FSimHullFrame
{
	enum EFace : int32 { Up = 0, Down = 1, Right = 2, Left = 3, NumFaces = 4 }; // 順序與暫代模型擺放武器的順序相同

	FFixVec3 RightAxis;
	FFixVec3 UpAxis;

	static FSimHullFrame Make(const FFixVec3& Forward)
	{
		const bool bVertical = Forward.Z.Abs() > FFix::FromRatio(9999, 10000);
		FSimHullFrame F;
		F.RightAxis = (bVertical ? FFixVec3::UnitX() : FFixVec3::UnitZ()).Cross(Forward);
		F.UpAxis = Forward.Cross(F.RightAxis);
		return F;
	}

	/**
	 * 哪幾面的半球（180 度，含邊界）看得到 ToTarget 方向：位元 1 << EFace。
	 * 邊界算看得到：正前方、正後方四面都看得到；同一平面上的目標，上下兩面都看得到。
	 */
	uint32 FacesCovering(const FFixVec3& ToTarget) const
	{
		const FFix U = ToTarget.Dot(UpAxis);
		const FFix R = ToTarget.Dot(RightAxis);
		return (U.Raw >= 0 ? 1u << Up : 0u) | (U.Raw <= 0 ? 1u << Down : 0u)
			| (R.Raw >= 0 ? 1u << Right : 0u) | (R.Raw <= 0 ? 1u << Left : 0u);
	}
};

/** 飛行中的導彈／魚雷（可被點防攔截）。 */
struct FSimProjectile
{
	int32 Id = 0;
	int32 Team = 0;
	int32 OwnerShipId = 0;
	int32 WeaponIndex = INDEX_NONE;
	int32 TargetShipId = 0;
	FFixVec3 Position;
	FFixVec3 LastTargetPosition; // 目標被擊毀後，飛到這裡引爆
	FFix HitPoints;              // 被點防命中時扣除；≤ 0 即被攔截
	int32 TicksLeft = 0;         // 剩餘飛行時間（失去鎖定漂飛時不消耗）；歸零就消失（不引爆）
	bool bTorpedo = false;       // 點防對魚雷、導彈的命中率不同
	bool bLockLost = false;      // 被干擾器干擾而失去鎖定：沿原方向漂飛，不引爆、點防不理會；LockLostTicks 後重新鎖定最近的敵艦
	bool bJamChecked = false;    // 這次鎖定已擲過干擾（每次鎖定只擲一次）
	bool bDecoyChecked = false;  // 這次鎖定已擲過誘餌（每次鎖定只擲一次）
	FFixVec3 Direction;          // 失去鎖定時的飛行方向（單位向量）
	int32 LockLostTicks = 0;     // 失去鎖定後，距離重新搜尋目標的剩餘 tick（SimCombat::JammedRelockDelayTicks）
	int32 LockCount = 0;         // 重新鎖定過幾次（干擾、誘餌亂數鍵的第三個參數：每次鎖定各擲一次）
};

/** 戰鬥統計（累計值；供批次對戰模擬器與測試使用，不影響模擬）。 */
struct FSimCombatStats
{
	int64 ProjectilesLaunched = 0;
	int64 ProjectilesIntercepted = 0;
	int64 ProjectilesDetonated = 0;
	int64 ProjectilesExpired = 0;
	int64 PointDefenseShots = 0;
	int64 ProjectilesJammed = 0;     // 被干擾器干擾而失去鎖定（同一枚每次鎖定各算一次）
	int64 ProjectilesRelocked = 0;   // 失去鎖定後重新鎖定最近的敵艦
	int64 ProjectilesDecoyed = 0;    // 改追誘餌（無害引爆）
	int64 DecoysDeployed = 0;        // 誘餌釋放次數
	int64 TractorLocks = 0;          // 牽引光束鎖定次數
};

/** 開火事件的種類（表現層用）。 */
enum class ESimFireEventKind : uint8
{
	DirectFire,    // 直射武器打船（雷射、電磁軌炮）：立即命中
	PointDefense,  // 點防射擊導彈／魚雷（bHit = 這一發是否命中）
	Disable,       // 電磁脈衝炮：To = 範圍中心
	Detonation,    // 導彈／魚雷引爆：To = 引爆點
	Intercepted,   // 導彈／魚雷被點防擊毀：To = 擊毀位置（WeaponIndex = 導彈／魚雷的武器）
	HarmlessBurst, // 導彈改追誘餌、或重新鎖定次數用完而自毀：無害爆炸，To = 位置
};

/**
 * 上一個 tick 的開火事件：只給表現層畫射線、光束用，不影響模擬、不納入校驗碼
 * （直射武器是立即命中，沒有飛行物件，畫面要靠這份清單才知道誰打了誰）。
 */
struct FSimFireEvent
{
	ESimFireEventKind Kind = ESimFireEventKind::DirectFire;
	int32 Team = 0;
	int32 ShooterId = 0;
	int32 WeaponIndex = INDEX_NONE;
	FFixVec3 From;
	FFixVec3 To;
	int32 Shots = 1;
	bool bHit = true;
	int32 TargetId = 0; // 直射：被打的船（表現層畫護盾／裝甲命中效果用）；點防、攔截、無害爆炸：導彈／魚雷 Id（表現層對準畫面上的位置）；其他 0
};

enum class ESimCommandType : uint8
{
	MoveTo,
	Stop,      // 停止移動（不清除攻擊目標）
	Attack,    // 指定攻擊目標（TargetShipId = 0 取消，回到自動選目標）
	Tractor,   // 牽引光束鎖定目標（敵友皆可；TargetShipId = 0 放開）
};

/** 玩家（或電腦玩家）下達的指令；這是唯一會改變模擬狀態的輸入。 */
struct FSimCommand
{
	int32 PlayerId = 0;
	ESimCommandType Type = ESimCommandType::MoveTo;
	int32 ShipId = 0;
	FFixVec3 Target;
	int32 TargetShipId = 0;

	static FSimCommand MoveTo(int32 InPlayer, int32 InShip, const FFixVec3& InTarget)
	{
		FSimCommand C; C.PlayerId = InPlayer; C.Type = ESimCommandType::MoveTo; C.ShipId = InShip; C.Target = InTarget; return C;
	}
	static FSimCommand Stop(int32 InPlayer, int32 InShip)
	{
		FSimCommand C; C.PlayerId = InPlayer; C.Type = ESimCommandType::Stop; C.ShipId = InShip; return C;
	}
	static FSimCommand Attack(int32 InPlayer, int32 InShip, int32 InTargetShip)
	{
		FSimCommand C; C.PlayerId = InPlayer; C.Type = ESimCommandType::Attack; C.ShipId = InShip; C.TargetShipId = InTargetShip; return C;
	}
	/**
	 * 牽引光束鎖定目標（敵友皆可，不能是自己）。只有在「有牽引光束、未癱瘓、充能完畢、目前沒有目標、目標在射程內」時生效，
	 * 否則各端一致地忽略；換目標要先放開（TargetShipId = 0），放開後要等充能。
	 */
	static FSimCommand Tractor(int32 InPlayer, int32 InShip, int32 InTargetShip)
	{
		FSimCommand C; C.PlayerId = InPlayer; C.Type = ESimCommandType::Tractor; C.ShipId = InShip; C.TargetShipId = InTargetShip; return C;
	}
};

class HOMECOMINGSIM_API FSimWorld
{
public:
	static constexpr int32 TicksPerSecond = 20;
	/** 每 tick 的時間（1/20 秒）。 */
	static FFix DeltaTime() { return FFix::FromRatio(1, TicksPerSecond); }

	/**
	 * 加入船艦，回傳船艦 Id（依加入順序遞增，確保各端一致）。
	 * Facing = 初始船頭方向（會正規化；零向量視為 +X）。每 tick 轉角上限為 π/4（轉向率 900 度/秒）。
	 */
	int32 AddShip(int32 Team, const FFixVec3& Position, FFix MaxSpeed, FFix MaxAccel, FFix TurnRateDegPerSec,
		const FFixVec3& Facing = FFixVec3::UnitX());
	/**
	 * 依規格資料加入船艦（移動、裝甲、護盾、武器都取自規格）。
	 * 規格中的武器索引指向 SetSpecTable 設定的規格表，所以有武器的船必須先呼叫 SetSpecTable。
	 */
	int32 AddShip(int32 Team, const FFixVec3& Position, const FSimShipSpec& Spec, const FFixVec3& Facing = FFixVec3::UnitX());

	/** 開局設定：規格表（武器數值等；各端相同）。必須在加入有武器的船之前設定。 */
	void SetSpecTable(const FSimSpecTable& Table) { SpecTable = Table; }
	const FSimSpecTable& GetSpecTable() const { return SpecTable; }

	/** 開局設定：比賽種子（由主機決定、各端相同，回放時一起保存）。必須在第一個 tick 之前設定。 */
	void SetMatchSeed(uint64 Seed) { RngState = SimRandom::Mix64(Seed); }

	/**
	 * 推進一個 tick。Commands = 本 tick 生效的指令，依傳入順序套用
	 * （順序由主機決定並廣播，各端必須相同）。
	 * TickSeed = 主機在這個 tick 指令包附帶的種子；混入亂數狀態後才執行本 tick，
	 * 所以未來的亂數無法只靠比賽種子預先算出。
	 */
	void Step(TConstArrayView<FSimCommand> Commands, uint64 TickSeed = 0);

	/** 本 tick 的亂數來源（Step 開始時更新）；模擬系統要取亂數一律用它。 */
	const FSimRandom& GetRandom() const { return Random; }

	/** 全部模擬狀態的 64 位元校驗碼（FNV-1a）；兩端同一 tick 的值必須相同。 */
	uint64 Checksum() const;

	int64 GetTick() const { return Tick; }
	const TArray<FSimShip>& GetShips() const { return Ships; }
	const FSimShip* FindShip(int32 Id) const;
	/** 上一個 tick 被擊毀（已移除）的船艦 Id，依 Id 遞增；供表現層播放爆炸等。 */
	const TArray<int32>& GetDestroyedLastTick() const { return DestroyedLastTick; }
	/** 飛行中的導彈／魚雷，依 Id 遞增。 */
	const TArray<FSimProjectile>& GetProjectiles() const { return Projectiles; }
	const FSimCombatStats& GetCombatStats() const { return CombatStats; }
	/** 上一個 tick 的開火事件（表現層用，見 FSimFireEvent）。 */
	const TArray<FSimFireEvent>& GetFireEventsLastTick() const { return FireEvents; }

	/** 到達判定距離：距離目標小於此值且速度夠小時，直接停在目標點。 */
	static FFix ArriveDistance() { return FFix::FromRatio(1, 10); }
	/** 到達判定速度下限；實際門檻 = max(此值, 該船 4 tick 的加速量)，見 Integrate。 */
	static FFix ArriveSpeed() { return FFix::FromRatio(1, 2); }
	/** 船頭與目標方向的夾角餘弦低於此值（偏差超過 60°）時不推進。 */
	static FFix ThrustAlignMin() { return FFix::FromRatio(1, 2); }

private:
	FSimShip* FindShipMutable(int32 Id);
	void ApplyCommand(const FSimCommand& Command);
	static void Integrate(FSimShip& Ship);
	/**
	 * 裝備（移動前，實作在 SimEquipment.cpp）：牽引光束中斷檢查與充能、決定誰被拖行、計算速度／轉向倍率；
	 * 誘餌計時與自動釋放。
	 */
	void UpdateEquipment();
	/** 被拖行的船跟著拖行者位移（移動後）。Before = 移動前各船位置（與 Ships 同順序）。 */
	void ApplyTowing(const TArray<FFixVec3>& Before);
	/** 目標所在位置被友方干擾器涵蓋時的失去鎖定機率（多具取最大；癱瘓中的干擾器無效）；0 = 沒有涵蓋。 */
	FFix JammerChanceCovering(const FSimShip& Target) const;
	/** 戰鬥：選目標、開火、點防、導彈飛行與引爆、套用傷害、護盾回復、移除擊毀的船（實作在 SimCombat.cpp）。 */
	void ResolveCombat();
	/**
	 * 點防：對射程內的敵方導彈／魚雷射擊（每發擲命中），回傳實際射出的發數（0 = 射程內沒有可攔截的目標）。
	 * FaceShots = 各面可射的發數（射出時扣除）；半球射角的武器只能打該面看得到的導彈。
	 */
	int32 FirePointDefense(const FSimShip& Ship, int32 Slot, const FSimWeaponSpec& Spec, const FSimHullFrame& Frame, int32 (&FaceShots)[FSimHullFrame::NumFaces]);
	/** 離 Position 最近的敵艦（非 Team；距離相同取 Id 小者）；沒有則回傳 nullptr。 */
	const FSimShip* NearestEnemyTo(const FFixVec3& Position, int32 Team) const;

	int64 Tick = 0;
	int32 NextShipId = 1;
	int32 NextProjectileId = 1;
	TArray<FSimShip> Ships;
	TArray<FSimProjectile> Projectiles;
	FSimSpecTable SpecTable;
	TArray<int32> DestroyedLastTick;
	FSimCombatStats CombatStats;
	TArray<FSimFireEvent> FireEvents; // 表現層用，不納入校驗碼
	uint64 RngState = 0;   // 亂數狀態：比賽種子 → 每 tick 混入 tick 種子與 tick 編號
	FSimRandom Random;     // 本 tick 的亂數來源（= RngState）
};
