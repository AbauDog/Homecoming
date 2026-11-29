// 遊戲模式（第 4 步）：開場時建立戰場與燈光。地圖用引擎內建的空地圖（不需要地圖資產檔），
// 由 DefaultEngine.ini 的 GameDefaultMap／GlobalDefaultGameMode 指定。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "HomecomingGameMode.generated.h"

UCLASS()
class HOMECOMING_API AHomecomingGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AHomecomingGameMode();
	virtual void StartPlay() override;
};
