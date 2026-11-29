// 批次對戰模擬器的命令列入口（不需要顯示卡）：
//   UnrealEditor-Cmd.exe Homecoming.uproject -run=HomecomingBattleSim -A="Destroyer:2" -B="Escort:4" -Runs=100
//     [-Seed=1] [-Distance=2500] [-Spacing=80] [-Jitter=20] [-MaxSec=600] [-Standoff=Min|Max] [-Out=路徑.csv] -nullrhi -unattended
// 一般用 Homecoming\RunBattleSim.ps1 包裝執行。
#pragma once

#include "Commandlets/Commandlet.h"
#include "HomecomingBattleSimCommandlet.generated.h"

UCLASS()
class UHomecomingBattleSimCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UHomecomingBattleSimCommandlet();
	virtual int32 Main(const FString& Params) override;
};
