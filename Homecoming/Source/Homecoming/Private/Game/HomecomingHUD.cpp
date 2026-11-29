#include "Game/HomecomingHUD.h"

#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "EngineUtils.h"
#include "Game/HomecomingBattleActor.h"
#include "Game/HomecomingPlayerController.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	enum ELine : int32 { Title, TeamA, TeamB, Missiles, Command, Ammo, Hover, Checksum, NumLines };
	const FLinearColor LineColors[NumLines] = {
		FLinearColor::White, FLinearColor(0.4f, 0.75f, 1.f), FLinearColor(1.f, 0.55f, 0.4f), FLinearColor::White,
		FLinearColor(0.5f, 1.f, 0.6f), FLinearColor(0.75f, 0.9f, 1.f), FLinearColor(1.f, 0.9f, 0.5f), FLinearColor(0.6f, 0.6f, 0.6f) };
	const int32 LineSizes[NumLines] = { 15, 13, 13, 13, 13, 13, 13, 10 };

	/** 框選的矩形（綠色半透明）：座標是視窗像素，畫的時候除以 Slate 的縮放。 */
	class SSelectionBoxOverlay : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SSelectionBoxOverlay) {}
			SLATE_ATTRIBUTE(bool, Active)
			SLATE_ATTRIBUTE(FVector2D, CornerA)
			SLATE_ATTRIBUTE(FVector2D, CornerB)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			Active = InArgs._Active;
			CornerA = InArgs._CornerA;
			CornerB = InArgs._CornerB;
		}

		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& OutDrawElements,
			int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
		{
			if (!Active.Get())
			{
				return LayerId;
			}
			const float Scale = FMath::Max(Geometry.Scale, 0.01f);
			const FVector2D A = CornerA.Get() / Scale, B = CornerB.Get() / Scale;
			const FVector2f Min(FMath::Min(A.X, B.X), FMath::Min(A.Y, B.Y));
			const FVector2f Max(FMath::Max(A.X, B.X), FMath::Max(A.Y, B.Y));
			FSlateDrawElement::MakeBox(OutDrawElements, LayerId, Geometry.ToPaintGeometry(Max - Min, FSlateLayoutTransform(Min)),
				FCoreStyle::Get().GetBrush("WhiteBrush"), ESlateDrawEffect::None, FLinearColor(0.2f, 1.f, 0.4f, 0.12f));
			TArray<FVector2f> Points = { Min, FVector2f(Max.X, Min.Y), Max, FVector2f(Min.X, Max.Y), Min };
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, FLinearColor(0.3f, 1.f, 0.5f, 0.9f), true, 1.f);
			return LayerId + 1;
		}

	private:
		TAttribute<bool> Active;
		TAttribute<FVector2D> CornerA;
		TAttribute<FVector2D> CornerB;
	};
}

const AHomecomingBattleActor* AHomecomingHUD::FindBattle() const
{
	for (TActorIterator<AHomecomingBattleActor> It(GetWorld()); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

FText AHomecomingHUD::StatusLine(int32 Line) const
{
	const AHomecomingBattleActor* Battle = FindBattle();
	if (!Battle)
	{
		return Line == Title ? FText::FromString(TEXT("找不到戰場")) : FText::GetEmpty();
	}
	if (!Battle->IsReady())
	{
		return Line == Title ? FText::FromString(TEXT("戰場建立失敗：\n") + Battle->GetLoadError()) : FText::GetEmpty();
	}
	const FSimWorld& World = Battle->GetSimWorld();
	switch (Line)
	{
	case Title:
	{
		const FString Speed = Battle->IsPaused() ? TEXT("（暫停）") : FString::Printf(TEXT("（%.1f 倍速）"), Battle->GetTimeScale());
		return FText::FromString(FString::Printf(TEXT("戰場時間 %.1f 秒 %s"), double(World.GetTick()) / FSimWorld::TicksPerSecond, *Speed));
	}
	case TeamA:
	case TeamB:
	{
		const int32 Team = Line == TeamA ? 0 : 1;
		int32 Alive = 0;
		for (const FSimShip& S : World.GetShips()) { Alive += S.Team == Team ? 1 : 0; }
		const auto& Fleet = Team == 0 ? Battle->GetSetup().FleetA : Battle->GetSetup().FleetB;
		return FText::FromString(FString::Printf(TEXT("%s：%s，剩 %d 艘"), Team == 0 ? TEXT("藍隊 A") : TEXT("紅隊 B"), *HomecomingBattle::FleetToString(Fleet), Alive));
	}
	case Missiles:
	{
		const FSimCombatStats& St = World.GetCombatStats();
		return FText::FromString(FString::Printf(TEXT("導彈／魚雷：發射 %lld、攔截 %lld、干擾 %lld、誘餌 %lld、引爆 %lld；飛行中 %d"),
			St.ProjectilesLaunched, St.ProjectilesIntercepted, St.ProjectilesJammed, St.ProjectilesDecoyed, St.ProjectilesDetonated, World.GetProjectiles().Num()));
	}
	case Command:
	{
		const AHomecomingPlayerController* PC = Cast<AHomecomingPlayerController>(GetOwningPlayerController());
		return PC ? FText::FromString(PC->GetCommandHint()) : FText::GetEmpty();
	}
	case Ammo:
		return FText::FromString(Battle->GetSelectionAmmoText());
	case Hover:
		return FText::FromString(Battle->GetHoverText());
	case Checksum:
		return FText::FromString(FString::Printf(TEXT("tick %lld　校驗碼 %016llx"), World.GetTick(), World.Checksum()));
	default:
		return FText::GetEmpty();
	}
}

void AHomecomingHUD::BeginPlay()
{
	Super::BeginPlay();
	if (!GEngine || !GEngine->GameViewport)
	{
		return;
	}
	TWeakObjectPtr<AHomecomingHUD> Weak(this);
	TSharedRef<SVerticalBox> Status = SNew(SVerticalBox);
	for (int32 Line = 0; Line < NumLines; ++Line)
	{
		Status->AddSlot().AutoHeight().Padding(0.f, 1.f)
		[
			SNew(STextBlock)
			.Text_Lambda([Weak, Line]() { return Weak.IsValid() ? Weak->StatusLine(Line) : FText::GetEmpty(); })
			.Font(FCoreStyle::GetDefaultFontStyle("Regular", LineSizes[Line]))
			.ColorAndOpacity(LineColors[Line])
			.ShadowOffset(FVector2D(1.f, 1.f))
		];
	}
	const FString Help = TEXT("你操控藍隊（紅隊由暫定 AI 操控）　左鍵：點選／拖曳框選（Shift 加選、Ctrl 減選）　Esc：取消\n")
		TEXT("按住右鍵：移動到戰術平面，按住時再按住 Shift 上下拖曳調整高度（或 Q／E），放開下令　PageUp／PageDown：只升降　右鍵點敵艦或 A + 左鍵：攻擊　S：停止\n")
		TEXT("G：切換陣型　D：深度散開　Ctrl + 數字：設定編隊群　數字：選取編隊群（連按兩次：鏡頭跳過去）　Shift + 數字：加入選取\n")
		TEXT("中鍵拖曳：旋轉視角　滾輪：縮放　方向鍵：平移　Home：回到戰場中心　空格：暫停　[ ]：0.5／1 倍速　R：全部射程");
	TWeakObjectPtr<APlayerController> WeakPC(GetOwningPlayerController());
	auto PCOf = [WeakPC]() { return Cast<AHomecomingPlayerController>(WeakPC.Get()); };
	Overlay = SNew(SOverlay)
		.Visibility(EVisibility::HitTestInvisible) // 只顯示、不攔截滑鼠（否則會擋住遊戲的點選）
		+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Fill)
		[
			SNew(SSelectionBoxOverlay)
			.Active_Lambda([PCOf]() { const AHomecomingPlayerController* PC = PCOf(); return PC && PC->IsBoxSelecting(); })
			.CornerA_Lambda([PCOf]() { const AHomecomingPlayerController* PC = PCOf(); return PC ? PC->GetBoxStart() : FVector2D::ZeroVector; })
			.CornerB_Lambda([PCOf]() { const AHomecomingPlayerController* PC = PCOf(); return PC ? PC->GetBoxEnd() : FVector2D::ZeroVector; })
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(16.f)
		[
			Status
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(16.f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Help))
			.Font(FCoreStyle::GetDefaultFontStyle("Regular", 10))
			.ColorAndOpacity(FLinearColor(0.65f, 0.65f, 0.65f))
			.ShadowOffset(FVector2D(1.f, 1.f))
		];
	GEngine->GameViewport->AddViewportWidgetContent(Overlay.ToSharedRef(), 10);
}

void AHomecomingHUD::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Overlay.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(Overlay.ToSharedRef());
	}
	Overlay.Reset();
	Super::EndPlay(Reason);
}
