#include "Game/HomecomingPlayerController.h"

#include "EngineUtils.h"
#include "Game/HomecomingBattleActor.h"
#include "Game/HomecomingCameraPawn.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	constexpr float DragThresholdPixels = 6.f; // 左鍵移動超過這個距離才算框選
}

AHomecomingPlayerController::AHomecomingPlayerController()
{
	bShowMouseCursor = true;
	bEnableClickEvents = false;
}

void AHomecomingPlayerController::BeginPlay()
{
	Super::BeginPlay();
	FInputModeGameAndUI Mode;
	Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	Mode.SetHideCursorDuringCapture(false);
	SetInputMode(Mode);
	bDemoInput = FParse::Param(FCommandLine::Get(), TEXT("DemoInput"));
}

AHomecomingBattleActor* AHomecomingPlayerController::GetBattle() const
{
	for (TActorIterator<AHomecomingBattleActor> It(GetWorld()); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void AHomecomingPlayerController::FocusBattleCenter()
{
	AHomecomingCameraPawn* Cam = Cast<AHomecomingCameraPawn>(GetPawn());
	const AHomecomingBattleActor* Battle = GetBattle();
	if (Cam && Battle)
	{
		float DistanceM = Battle->GetSetup().DistanceM * 1.4f; // 視距 ≈ 兩隊距離 × 1.4；命令列 -CamDistance=公尺 可指定（截圖驗證用）
		FParse::Value(FCommandLine::Get(), TEXT("CamDistance="), DistanceM);
		// -CamFocusShip=船艦Id：開局對準某艘船（檢查外觀用）
		int32 FocusShip = 0;
		FVector Focus = Battle->GetBattleCenter();
		if (!bFocusedOnce && FParse::Value(FCommandLine::Get(), TEXT("CamFocusShip="), FocusShip))
		{
			Battle->GetShipRenderPos(FocusShip, Focus);
		}
		Cam->SetFocus(Focus, DistanceM * 100.f);
		float PitchDeg = 0.f; // -CamPitch=度（例：-89 = 正上方往下看；截圖驗證用）
		if (!bFocusedOnce && FParse::Value(FCommandLine::Get(), TEXT("CamPitch="), PitchDeg))
		{
			Cam->Orbit(0.f, PitchDeg - Cam->GetPitch());
		}
		float YawDeg = 0.f; // -CamYaw=度（截圖驗證用）
		if (!bFocusedOnce && FParse::Value(FCommandLine::Get(), TEXT("CamYaw="), YawDeg))
		{
			Cam->Orbit(YawDeg, 0.f);
		}
	}
}

FVector AHomecomingPlayerController::CursorOnPlane(float PlaneZ, const AHomecomingCameraPawn* Cam) const
{
	FVector Origin, Dir;
	if (!DeprojectMousePositionToWorld(Origin, Dir))
	{
		return Cam ? Cam->GetFocus() : FVector::ZeroVector;
	}
	const float Fallback = Cam ? Cam->GetDistance() : 300000.f;
	if (FMath::Abs(Dir.Z) > 1e-4f)
	{
		const float T = (PlaneZ - Origin.Z) / Dir.Z;
		if (T > 0.f && T < Fallback * 8.f)
		{
			return Origin + Dir * T;
		}
	}
	// 視線幾乎平行平面、或平面在背後：取視線前方攝影機距離處，再壓到平面高度
	FVector P = Origin + Dir * Fallback;
	P.Z = PlaneZ;
	return P;
}

void AHomecomingPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	AHomecomingCameraPawn* Cam = Cast<AHomecomingCameraPawn>(GetPawn());
	AHomecomingBattleActor* Battle = GetBattle();
	if (!Cam)
	{
		return;
	}
	if (!bFocusedOnce && Battle && Battle->IsReady())
	{
		FocusBattleCenter();
		bFocusedOnce = true;
	}
	const bool bShift = IsInputKeyDown(EKeys::LeftShift) || IsInputKeyDown(EKeys::RightShift);
	const bool bCtrl = IsInputKeyDown(EKeys::LeftControl) || IsInputKeyDown(EKeys::RightControl);

	FVector2D Mouse;
	const bool bHasMouse = GetMousePosition(Mouse.X, Mouse.Y);
	// 中鍵拖曳 = 旋轉視角
	if (bHasMouse && bHadMouse && IsInputKeyDown(EKeys::MiddleMouseButton))
	{
		const FVector2D Delta = Mouse - LastMouse;
		Cam->Orbit(Delta.X * 0.25f, -Delta.Y * 0.25f);
	}
	MouseDelta = (bHasMouse && bHadMouse) ? Mouse - LastMouse : FVector2D::ZeroVector;
	if (bHasMouse)
	{
		LastMouse = Mouse;
	}
	bHadMouse = bHasMouse;

	HandleCamera(Cam, DeltaTime, bShift);
	if (Battle && Battle->IsReady())
	{
		if (bDemoInput)
		{
			RunDemoInput(Battle, Cam, DeltaTime);
		}
		Clock += DeltaTime;
		HandleGroups(Battle, Cam, bShift, bCtrl);
		HandleSelection(Battle, bShift, bCtrl);
		if (WasInputKeyJustPressed(EKeys::G))
		{
			Battle->CycleFormation();
			LastNotice = FString::Printf(TEXT("陣型：%s"), AHomecomingBattleActor::FormationName(Battle->GetFormation()));
			NoticeUntil = Clock + 2.f;
		}
		if (WasInputKeyJustPressed(EKeys::D) && Battle->GetSelection().Num() > 0)
		{
			Battle->IssueDepthSpread();
			LastNotice = TEXT("深度散開");
			NoticeUntil = Clock + 2.f;
		}
		if (!(bDemoInput && DemoStage == 2)) // 示範輸入顯示預覽期間，不讓游標覆蓋預覽位置
		{
			HandleMoveCommand(Battle, Cam, DeltaTime, bShift);
		}
		// PageUp／PageDown：只改高度（一格 = 目前視距下的格線間距）
		const bool bUp = WasInputKeyJustPressed(EKeys::PageUp), bDown = WasInputKeyJustPressed(EKeys::PageDown);
		FVector Center;
		if ((bUp || bDown) && !Battle->MovePreview.bActive && Battle->GetSelectionCentroid(Center))
		{
			const float Step = Battle->GetGridStepAt(Center) * (bUp ? 1.f : -1.f);
			Battle->IssueVerticalMove(Step);
			LastNotice = FString::Printf(TEXT("%s %.0f m"), bUp ? TEXT("上升") : TEXT("下降"), FMath::Abs(Step) / 100.f);
			NoticeUntil = Clock + 2.f;
		}

		// 單人時間控制（GDD §5.3）：空格暫停、[ 0.5 倍速、] 1 倍速
		if (WasInputKeyJustPressed(EKeys::SpaceBar)) { Battle->TogglePause(); }
		if (WasInputKeyJustPressed(EKeys::LeftBracket)) { Battle->SetTimeScale(0.5f); }
		if (WasInputKeyJustPressed(EKeys::RightBracket)) { Battle->SetTimeScale(1.f); }
		if (WasInputKeyJustPressed(EKeys::R)) { Battle->ToggleShowAllRanges(); }
	}
}

void AHomecomingPlayerController::HandleCamera(AHomecomingCameraPawn* Cam, float DeltaTime, bool bShift)
{
	// 滾輪 = 縮放（Shift + 滾輪 = 深度軸，見 HandleMoveCommand）
	if (!bShift)
	{
		if (WasInputKeyJustPressed(EKeys::MouseScrollUp)) { Cam->Zoom(-1.f); }
		if (WasInputKeyJustPressed(EKeys::MouseScrollDown)) { Cam->Zoom(1.f); }
	}
	// 方向鍵 = 平移（A、S 保留給攻擊與停止，所以不用 WASD）
	FVector2D Pan = FVector2D::ZeroVector;
	if (IsInputKeyDown(EKeys::Up)) { Pan.X += 1.f; }
	if (IsInputKeyDown(EKeys::Down)) { Pan.X -= 1.f; }
	if (IsInputKeyDown(EKeys::Right)) { Pan.Y += 1.f; }
	if (IsInputKeyDown(EKeys::Left)) { Pan.Y -= 1.f; }
	Cam->Pan(Pan, DeltaTime);
	if (WasInputKeyJustPressed(EKeys::Home)) { FocusBattleCenter(); }
}

void AHomecomingPlayerController::HandleSelection(AHomecomingBattleActor* Battle, bool bShift, bool bCtrl)
{
	TSet<int32>& Selection = Battle->GetSelection();
	if (WasInputKeyJustPressed(EKeys::Escape))
	{
		if (bAttackMode) { bAttackMode = false; }
		else if (Battle->MovePreview.bActive) { Battle->MovePreview.bActive = false; bRightDown = false; }
		else { Selection.Reset(); }
	}
	if (WasInputKeyJustPressed(EKeys::A) && Selection.Num() > 0) { bAttackMode = true; }
	if (WasInputKeyJustPressed(EKeys::S) && Selection.Num() > 0) { Battle->IssueStop(); }

	if (WasInputKeyJustPressed(EKeys::LeftMouseButton))
	{
		bLeftDown = true;
		bBoxSelecting = false;
		LeftPressPos = LastMouse;
	}
	if (bLeftDown && IsInputKeyDown(EKeys::LeftMouseButton) && !bAttackMode && FVector2D::Distance(LastMouse, LeftPressPos) > DragThresholdPixels)
	{
		bBoxSelecting = true;
	}
	if (bLeftDown && WasInputKeyJustReleased(EKeys::LeftMouseButton))
	{
		bLeftDown = false;
		const int32 Hovered = Battle->GetHoveredShipId();
		const int32 HoveredTeam = Battle->GetShipTeam(Hovered);
		if (bAttackMode)
		{
			// A + 左鍵：點敵艦 = 攻擊；點空處 = 移動到游標在戰術平面上的點（船會自動攻擊射程內的敵艦）
			if (Hovered != 0 && HoveredTeam != Battle->GetPlayerTeam())
			{
				Battle->IssueAttack(Hovered);
			}
			else
			{
				FVector Center;
				if (Battle->GetSelectionCentroid(Center))
				{
					Battle->IssueMove(CursorOnPlane(Center.Z, Cast<AHomecomingCameraPawn>(GetPawn())));
				}
			}
			bAttackMode = false;
		}
		else if (bBoxSelecting)
		{
			const TArray<int32> InBox = Battle->GetOwnShipsInScreenRect(LeftPressPos, LastMouse);
			if (!bShift && !bCtrl) { Selection.Reset(); }
			for (const int32 Id : InBox)
			{
				if (bCtrl) { Selection.Remove(Id); } else { Selection.Add(Id); }
			}
		}
		else if (Hovered != 0 && HoveredTeam == Battle->GetPlayerTeam())
		{
			if (bCtrl) { Selection.Remove(Hovered); }
			else if (bShift) { Selection.Add(Hovered); }
			else { Selection.Reset(); Selection.Add(Hovered); }
		}
		else if (!bShift && !bCtrl)
		{
			Selection.Reset(); // 點空處（或敵艦）：取消選取
		}
		bBoxSelecting = false;
	}
}

void AHomecomingPlayerController::HandleGroups(AHomecomingBattleActor* Battle, AHomecomingCameraPawn* Cam, bool bShift, bool bCtrl)
{
	static const FKey Keys[10] = { EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine };
	TSet<int32>& Selection = Battle->GetSelection();
	for (int32 G = 0; G < 10; ++G)
	{
		if (!WasInputKeyJustPressed(Keys[G]))
		{
			continue;
		}
		if (bCtrl)
		{
			TArray<int32> Ids = Selection.Array();
			Ids.Sort();
			Groups.Add(G, Ids);
			LastNotice = Ids.Num() > 0 ? FString::Printf(TEXT("已設定第 %d 群（%d 艘）"), G, Ids.Num()) : FString::Printf(TEXT("已清除第 %d 群"), G);
			NoticeUntil = Clock + 2.f;
			continue;
		}
		const TArray<int32>* Members = Groups.Find(G);
		if (!Members || Members->Num() == 0)
		{
			continue;
		}
		if (!bShift)
		{
			Selection.Reset();
		}
		for (const int32 Id : *Members)
		{
			if (Battle->GetShipTeam(Id) == Battle->GetPlayerTeam()) { Selection.Add(Id); } // 已被擊毀的船略過
		}
		// 連按兩次：攝影機跳到該群
		FVector Center;
		if (LastGroupKey == G && Clock - LastGroupTime < 0.4f && Battle->GetSelectionCentroid(Center))
		{
			Cam->SetFocus(Center);
		}
		LastGroupKey = G;
		LastGroupTime = Clock;
	}
}

void AHomecomingPlayerController::HandleMoveCommand(AHomecomingBattleActor* Battle, AHomecomingCameraPawn* Cam, float DeltaTime, bool bShift)
{
	AHomecomingBattleActor::FMovePreview& Preview = Battle->MovePreview;
	if (WasInputKeyJustPressed(EKeys::RightMouseButton) && Battle->GetSelection().Num() > 0)
	{
		const int32 Hovered = Battle->GetHoveredShipId();
		if (Hovered != 0 && Battle->GetShipTeam(Hovered) != Battle->GetPlayerTeam())
		{
			Battle->IssueAttack(Hovered); // 右鍵點敵艦 = 攻擊
		}
		else
		{
			FVector Center;
			Battle->GetSelectionCentroid(Center);
			PreviewPlaneZ = Center.Z; // 戰術平面 = 通過艦隊中心高度的水平面
			Preview.bActive = true;
			Preview.DepthOffset = 0.f;
			Preview.PlanePoint = CursorOnPlane(PreviewPlaneZ, Cam);
			PlaneOffset = FVector::ZeroVector;
			bRightDown = true;
		}
	}
	if (!Preview.bActive)
	{
		return;
	}
	if (Battle->GetSelection().Num() == 0)
	{
		Preview.bActive = false;
		bRightDown = false;
		return;
	}
	const FVector Cursor = CursorOnPlane(PreviewPlaneZ, Cam);
	if (bShift && bRightDown)
	{
		// 高度拖曳（Homeworld 式）：水平位置固定，滑鼠上下 = 高度；記下偏移，放開 Shift 後平面點從原處接續
		ApplyDepthDrag(Battle, MouseDelta.Y);
		PlaneOffset = Preview.PlanePoint - Cursor;
	}
	else
	{
		Preview.PlanePoint = Cursor + PlaneOffset;
	}
	// 深度軸：Q 下、E 上（按住連續調整，每秒約 0.4 倍視距）；Shift + 滾輪每格一個格線間距
	const float DepthRate = Cam->GetDistance() * 0.4f;
	if (IsInputKeyDown(EKeys::E)) { Preview.DepthOffset += DepthRate * DeltaTime; }
	if (IsInputKeyDown(EKeys::Q)) { Preview.DepthOffset -= DepthRate * DeltaTime; }
	if (bShift)
	{
		if (WasInputKeyJustPressed(EKeys::MouseScrollUp)) { Preview.DepthOffset += Battle->GetGridStep(); }
		if (WasInputKeyJustPressed(EKeys::MouseScrollDown)) { Preview.DepthOffset -= Battle->GetGridStep(); }
	}
	if (bRightDown && WasInputKeyJustReleased(EKeys::RightMouseButton))
	{
		Battle->IssueMove(Battle->GetPreviewTarget());
		Preview.bActive = false;
		bRightDown = false;
	}
}

void AHomecomingPlayerController::ApplyDepthDrag(AHomecomingBattleActor* Battle, float DeltaPixelsY)
{
	if (FMath::IsNearlyZero(DeltaPixelsY) || !PlayerCameraManager)
	{
		return;
	}
	AHomecomingBattleActor::FMovePreview& Preview = Battle->MovePreview;
	int32 VX = 0, VY = 0;
	GetViewportSize(VX, VY);
	const FVector CamLoc = PlayerCameraManager->GetCameraLocation();
	const float Dist = FVector::Dist(CamLoc, Battle->GetPreviewTarget());
	// 每像素對應的公分數（水平視角 / 視窗寬）；垂直線在畫面上被俯角壓縮 cos(俯角)，除回來讓標尺跟著游標
	const float CmPerPixel = 2.f * Dist * FMath::Tan(FMath::DegreesToRadians(PlayerCameraManager->GetFOVAngle()) * 0.5f) / FMath::Max(VX, 1);
	const float CosPitch = FMath::Max(FMath::Cos(FMath::DegreesToRadians(PlayerCameraManager->GetCameraRotation().Pitch)), 0.3f);
	Preview.DepthOffset -= DeltaPixelsY * CmPerPixel / CosPitch;
}

FString AHomecomingPlayerController::GetCommandHint() const
{
	const AHomecomingBattleActor* Battle = GetBattle();
	if (!Battle || !Battle->IsReady())
	{
		return FString();
	}
	FString Prefix = Clock < NoticeUntil ? FString::Printf(TEXT("〔%s〕"), *LastNotice) : FString();
	const int32 N = Battle->GetSelection().Num();
	if (N == 0)
	{
		return Prefix + TEXT("左鍵點選或拖曳框選藍隊艦船（數字鍵：選取編隊群）");
	}
	FString Hint = Prefix + FString::Printf(TEXT("已選取 %d 艘：%s　陣型：%s　"), N, *Battle->GetSelectionText(),
		AHomecomingBattleActor::FormationName(Battle->GetFormation()));
	if (Battle->IsTorpedoIncomingToSelection())
	{
		Hint += TEXT("【警告】魚雷來襲，建議按 D 深度散開　");
	}
	if (bAttackMode)
	{
		Hint += TEXT("【攻擊】左鍵點敵艦攻擊、點空處移動；Esc 取消");
	}
	else if (Battle->MovePreview.bActive)
	{
		Hint += FString::Printf(TEXT("【移動】高度 %+.0f m（按住 Shift 上下拖曳，或 Q／E）；放開右鍵下令、Esc 取消"), Battle->MovePreview.DepthOffset / 100.f);
	}
	else
	{
		Hint += TEXT("按住右鍵：移動（+Shift 拖曳調高度）　PageUp／PageDown：升降　右鍵點敵艦／A：攻擊　S：停止　G：陣型　D：深度散開");
	}
	return Hint;
}

void AHomecomingPlayerController::RunDemoInput(AHomecomingBattleActor* Battle, AHomecomingCameraPawn* Cam, float DeltaTime)
{
	// 截圖驗證用的固定流程：1 秒選取全部藍隊 → 2 秒開始移動預覽（畫面中央、深度 +300 公尺）→ 6 秒下令
	DemoTime += DeltaTime;
	AHomecomingBattleActor::FMovePreview& Preview = Battle->MovePreview;
	if (DemoStage == 0 && DemoTime >= 1.f)
	{
		int32 SelectCount = MAX_int32; // -DemoSelect=N：只選前 N 艘（驗證單艦資訊）
		FParse::Value(FCommandLine::Get(), TEXT("DemoSelect="), SelectCount);
		for (const int32 Id : Battle->GetOwnShipIds())
		{
			if (Battle->GetSelection().Num() >= SelectCount) { break; }
			Battle->GetSelection().Add(Id);
		}
		int32 Formation = 0; // -DemoFormation=N：先切換 N 次陣型（驗證陣型預覽）
		FParse::Value(FCommandLine::Get(), TEXT("DemoFormation="), Formation);
		for (int32 i = 0; i < Formation; ++i) { Battle->CycleFormation(); }
		DemoStage = 1;
	}
	else if (DemoStage == 1 && DemoTime >= 2.f)
	{
		FVector Center;
		Battle->GetSelectionCentroid(Center);
		Preview.bActive = true;
		Preview.PlanePoint = Center + FVector(60000.f, 40000.f, 0.f);
		Preview.DepthOffset = 30000.f;
		float DragPixels = 0.f; // -DemoDepthDrag=像素：改用高度拖曳（滑鼠往上拖這麼多像素）設定高度
		if (FParse::Value(FCommandLine::Get(), TEXT("DemoDepthDrag="), DragPixels))
		{
			Preview.DepthOffset = 0.f;
			ApplyDepthDrag(Battle, -DragPixels);
			UE_LOG(LogTemp, Display, TEXT("示範：高度拖曳 %.0f 像素 → 高度 %+.0f 公尺"), DragPixels, Preview.DepthOffset / 100.f);
		}
		DemoStage = 2;
	}
	else if (DemoStage == 2 && DemoTime >= 6.f)
	{
		if (FParse::Param(FCommandLine::Get(), TEXT("DemoSpread")))
		{
			Battle->IssueDepthSpread(); // -DemoSpread：改為驗證一鍵深度散開
		}
		else if (FParse::Param(FCommandLine::Get(), TEXT("DemoVertical")))
		{
			Battle->IssueVerticalMove(30000.f); // -DemoVertical：改為驗證只升降（+300 公尺）
		}
		else
		{
			Battle->IssueMove(Battle->GetPreviewTarget());
		}
		Preview.bActive = false;
		DemoStage = 3;
	}
}
