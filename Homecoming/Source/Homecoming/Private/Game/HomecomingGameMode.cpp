#include "Game/HomecomingGameMode.h"

#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "EngineUtils.h"
#include "Game/HomecomingBattleActor.h"
#include "Game/HomecomingCameraPawn.h"
#include "Game/HomecomingHUD.h"
#include "Game/HomecomingPlayerController.h"

AHomecomingGameMode::AHomecomingGameMode()
{
	DefaultPawnClass = AHomecomingCameraPawn::StaticClass();
	PlayerControllerClass = AHomecomingPlayerController::StaticClass();
	HUDClass = AHomecomingHUD::StaticClass();
}

void AHomecomingGameMode::StartPlay()
{
	UWorld* World = GetWorld();
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// 燈光：主光（恆星方向）＋ 反方向較弱的補光，讓背光面不會全黑
	auto AddLight = [&](const FRotator& Rot, float Intensity, const FLinearColor& Color, int32 ForwardPriority)
	{
		ADirectionalLight* Light = World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, Rot, Params);
		Light->SetMobility(EComponentMobility::Movable);
		UDirectionalLightComponent* Comp = CastChecked<UDirectionalLightComponent>(Light->GetLightComponent());
		Comp->SetIntensity(Intensity);
		Comp->SetLightColor(Color);
		Comp->SetForwardShadingPriority(ForwardPriority); // 兩盞方向光：指定主光，避免引擎警告
	};
	AddLight(FRotator(-40.f, 30.f, 0.f), 6.f, FLinearColor(1.f, 0.96f, 0.9f), 1);
	AddLight(FRotator(30.f, 210.f, 0.f), 1.5f, FLinearColor(0.6f, 0.7f, 1.f), 0);

	if (!TActorIterator<AHomecomingBattleActor>(World))
	{
		World->SpawnActor<AHomecomingBattleActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
	}
	Super::StartPlay();
}
