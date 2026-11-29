// 玩家輸入（第 4 步）：攝影機、時間控制、選取與指令（GDD §5.2～5.3）。
// 目前直接輪詢按鍵（不需要建立輸入資產檔），之後要開放按鍵重設時再改用 Enhanced Input。
//
// 操作：
//   左鍵點選（Shift 加選、Ctrl 減選）、左鍵拖曳框選、Esc 取消選取
//   按住右鍵 = 移動預覽：目的地落在通過選取艦隊中心高度的水平「戰術平面」上；
//     按住期間再按住 Shift 上下拖曳滑鼠 = 調整高度（水平位置固定）；Q／E、Shift + 滾輪也可調整；放開右鍵下令
//   PageUp／PageDown = 選取的船只上升／下降一格（水平位置不變）
//   右鍵點敵艦 = 攻擊（並移動到攻擊距離）；A 再左鍵點敵艦 = 攻擊、點空處 = 移動；S = 停止
//   G = 切換陣型（保持隊形／橫隊／縱隊／楔形／球形／散開）；D = 一鍵深度散開
//   Ctrl + 數字 = 設定編隊群、數字 = 選取該群（連按兩次：攝影機跳到該群）、Shift + 數字 = 加入選取
//   中鍵拖曳旋轉視角、滾輪縮放、方向鍵平移、Home 回到戰場中心；空格暫停、[ 0.5 倍速、] 1 倍速；R 顯示全部射程
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "HomecomingPlayerController.generated.h"

class AHomecomingBattleActor;
class AHomecomingCameraPawn;

UCLASS()
class HOMECOMING_API AHomecomingPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AHomecomingPlayerController();
	virtual void BeginPlay() override;
	virtual void PlayerTick(float DeltaTime) override;

	AHomecomingBattleActor* GetBattle() const;

	/** 框選中：螢幕上的矩形（像素），給畫面疊加層畫框。 */
	bool IsBoxSelecting() const { return bBoxSelecting; }
	FVector2D GetBoxStart() const { return LeftPressPos; }
	FVector2D GetBoxEnd() const { return LastMouse; }
	/** 目前的操作提示（畫面文字用）。 */
	FString GetCommandHint() const;

private:
	void FocusBattleCenter();
	void HandleCamera(AHomecomingCameraPawn* Cam, float DeltaTime, bool bShift);
	void HandleSelection(AHomecomingBattleActor* Battle, bool bShift, bool bCtrl);
	void HandleMoveCommand(AHomecomingBattleActor* Battle, AHomecomingCameraPawn* Cam, float DeltaTime, bool bShift);
	/** 編隊群（最多 10 群，GDD §5.3）與一鍵歸位（連按兩次數字，GDD §5.4）。 */
	void HandleGroups(AHomecomingBattleActor* Battle, AHomecomingCameraPawn* Cam, bool bShift, bool bCtrl);
	/** 游標射線與水平面 z = PlaneZ 的交點（平行或在背後時取視線前方約攝影機距離處）。 */
	FVector CursorOnPlane(float PlaneZ, const AHomecomingCameraPawn* Cam) const;
	/** 高度拖曳：滑鼠往上 DeltaPixelsY（負值）= 目的地升高；換算成目的地附近畫面上的公分數，讓垂直標尺大致跟著游標走。 */
	void ApplyDepthDrag(AHomecomingBattleActor* Battle, float DeltaPixelsY);
	/** 示範輸入（-DemoInput，截圖驗證用）：自動選取、顯示移動預覽、下令。 */
	void RunDemoInput(AHomecomingBattleActor* Battle, AHomecomingCameraPawn* Cam, float DeltaTime);

	FVector2D LastMouse = FVector2D::ZeroVector;
	FVector2D MouseDelta = FVector2D::ZeroVector; // 這一幀的游標位移（像素）
	bool bHadMouse = false;
	bool bFocusedOnce = false;

	FVector2D LeftPressPos = FVector2D::ZeroVector;
	bool bLeftDown = false;
	bool bBoxSelecting = false;
	bool bAttackMode = false;      // 按了 A，等左鍵點目標
	bool bRightDown = false;
	float PreviewPlaneZ = 0.f;     // 這次移動預覽的戰術平面高度（按下右鍵時的艦隊中心高度）
	FVector PlaneOffset = FVector::ZeroVector; // 平面點 = 游標在平面上的點 + 這個偏移（高度拖曳後放開 Shift 時不跳動）

	TMap<int32, TArray<int32>> Groups; // 編隊群編號（1～9、0）→ 船艦 Id
	int32 LastGroupKey = -1;           // 上次按的群（判斷連按兩次）
	float LastGroupTime = -10.f;
	float Clock = 0.f;
	FString LastNotice;                // 最近一次操作的回饋（例：已設定第 1 群）
	float NoticeUntil = 0.f;

	bool bDemoInput = false;
	float DemoTime = 0.f;
	int32 DemoStage = 0;
};
