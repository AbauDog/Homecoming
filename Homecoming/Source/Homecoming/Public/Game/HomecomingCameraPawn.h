// 自由軌道攝影機（GDD §5.4 F2）：繞焦點旋轉、縮放、在水平面上平移。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "HomecomingCameraPawn.generated.h"

class UCameraComponent;

UCLASS()
class HOMECOMING_API AHomecomingCameraPawn : public APawn
{
	GENERATED_BODY()

public:
	AHomecomingCameraPawn();
	virtual void Tick(float DeltaSeconds) override;

	/** 旋轉（度）：Yaw 繞垂直軸、Pitch 上下（限制在 −89～+89）。 */
	void Orbit(float DeltaYaw, float DeltaPitch);
	float GetPitch() const { return Pitch; }
	/** 縮放：正值拉遠、負值拉近（每格 ×1.15）。 */
	void Zoom(float Steps);
	/** 在水平面上平移焦點：X = 前後、Y = 左右（依目前視角方向）；速度隨距離縮放。 */
	void Pan(const FVector2D& Input, float DeltaSeconds);
	void SetFocus(const FVector& InFocus, float InDistance = -1.f);

	FVector GetFocus() const { return Focus; }
	float GetDistance() const { return Distance; }

private:
	void ApplyTransform();

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> Camera;

	FVector Focus = FVector::ZeroVector;
	float Yaw = -90.f;          // 預設從 −Y 方向看（兩隊沿 X 軸對峙，左右排開）
	float Pitch = -35.f;
	float Distance = 400000.f;  // 公分（4 公里）
	static constexpr float MinDistance = 5000.f;     // 50 公尺
	static constexpr float MaxDistance = 3000000.f;  // 30 公里
};
