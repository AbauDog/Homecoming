// 畫面文字資訊（第 4 步，暫定）：戰場時間、雙方艘數、導彈統計、校驗碼、操作說明。
// 用 Slate 文字元件顯示（Slate 預設字型含中日韓備援字型；Canvas 預設字型沒有中文字）。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "HomecomingHUD.generated.h"

class AHomecomingBattleActor;
class SWidget;

UCLASS()
class HOMECOMING_API AHomecomingHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	const AHomecomingBattleActor* FindBattle() const;
	FText StatusLine(int32 Line) const;

	TSharedPtr<SWidget> Overlay;
};
