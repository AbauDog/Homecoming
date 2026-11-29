#include "Game/HomecomingCameraPawn.h"

#include "Camera/CameraComponent.h"

AHomecomingCameraPawn::AHomecomingCameraPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(Root);
	Camera->SetFieldOfView(60.f);

	// 太空場景幾乎全黑：自動曝光會把畫面拉得過亮或忽明忽暗，改用固定曝光
	FPostProcessSettings& PP = Camera->PostProcessSettings;
	PP.bOverride_AutoExposureMethod = true;
	PP.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
	PP.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	PP.AutoExposureApplyPhysicalCameraExposure = false;
	PP.bOverride_AutoExposureBias = true;
	PP.AutoExposureBias = 0.f;
	PP.bOverride_MotionBlurAmount = true;
	PP.MotionBlurAmount = 0.f;
}

void AHomecomingCameraPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	ApplyTransform();
}

void AHomecomingCameraPawn::Orbit(float DeltaYaw, float DeltaPitch)
{
	Yaw = FMath::Fmod(Yaw + DeltaYaw, 360.f);
	Pitch = FMath::Clamp(Pitch + DeltaPitch, -89.f, 89.f);
	ApplyTransform();
}

void AHomecomingCameraPawn::Zoom(float Steps)
{
	Distance = FMath::Clamp(Distance * FMath::Pow(1.15f, Steps), MinDistance, MaxDistance);
	ApplyTransform();
}

void AHomecomingCameraPawn::Pan(const FVector2D& Input, float DeltaSeconds)
{
	if (Input.IsNearlyZero())
	{
		return;
	}
	const FRotator YawOnly(0.f, Yaw, 0.f);
	const FVector Forward = YawOnly.Vector();
	const FVector Right = FRotationMatrix(YawOnly).GetUnitAxis(EAxis::Y);
	const float Speed = Distance * 0.8f; // 每秒移動約 0.8 倍視距
	Focus += (Forward * Input.X + Right * Input.Y) * Speed * DeltaSeconds;
	ApplyTransform();
}

void AHomecomingCameraPawn::SetFocus(const FVector& InFocus, float InDistance)
{
	Focus = InFocus;
	if (InDistance > 0.f)
	{
		Distance = FMath::Clamp(InDistance, MinDistance, MaxDistance);
	}
	ApplyTransform();
}

void AHomecomingCameraPawn::ApplyTransform()
{
	const FRotator Rot(Pitch, Yaw, 0.f);
	SetActorLocationAndRotation(Focus - Rot.Vector() * Distance, Rot);
}
