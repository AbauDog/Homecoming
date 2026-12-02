#include "Game/HomecomingBattleActor.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/LineBatchComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/Texture.h"
#include "GameFramework/PlayerController.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"
#include "SimCombat.h"
#include "Spec/SpecLoader.h"

DEFINE_LOG_CATEGORY_STATIC(LogHomecomingBattle, Log, All);

namespace
{
	const FLinearColor TeamColors[2] = { FLinearColor(0.15f, 0.55f, 1.0f), FLinearColor(1.0f, 0.3f, 0.15f) };
	constexpr double TickSeconds = 1.0 / FSimWorld::TicksPerSecond;
	constexpr int32 MaxStepsPerFrame = 5; // 畫面太慢時最多追 5 tick，其餘丟棄（只影響畫面版的時間流速，不影響確定性）

	/** 圓錐（引擎內建，尖端朝 +Z）轉成尖端朝 +X（船頭）。 */
	const FQuat ConeToForward = FRotator(-90.f, 0.f, 0.f).Quaternion();

	FQuat ForwardToQuat(const FFixVec3& Forward)
	{
		const FVector F(Forward.X.ToDoubleForDisplay(), Forward.Y.ToDoubleForDisplay(), Forward.Z.ToDoubleForDisplay());
		return FRotationMatrix::MakeFromX(F.GetSafeNormal()).ToQuat();
	}
}

AHomecomingBattleActor::AHomecomingBattleActor()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	EffectLines = CreateDefaultSubobject<ULineBatchComponent>(TEXT("EffectLines"));
	EffectLines->SetupAttachment(RootComponent);
}

void AHomecomingBattleActor::RecordTrails()
{
	const FSimWorld& World = Runner.GetWorld();
	const bool bRecordPoint = World.GetTick() % 2 == 0; // 每 0.1 秒一點：煙跡夠平滑，線段數也不會太多
	for (TPair<int32, FTrail>& Pair : Trails)
	{
		Pair.Value.bAlive = false;
	}
	for (const FSimProjectile& P : World.GetProjectiles())
	{
		FTrail* Trail = Trails.Find(P.Id);
		if (!Trail)
		{
			const FSimWeaponSpec& W = Table.Weapons[P.WeaponIndex];
			Trail = &Trails.Add(P.Id);
			Trail->LifeTime = P.bTorpedo ? 3.f : 2.f;
			// 尾焰長度 ≈ 0.12 秒的飛行距離（至少 6 公尺 × 顯示倍率），魚雷較粗
			Trail->FlameLengthCm = FMath::Max(W.ProjectileSpeed.ToDoubleForDisplay() * 0.12, 6.0 * VisualScale) * 100.0;
			Trail->FlamePixels = P.bTorpedo ? 5.f : 3.f;
		}
		Trail->bAlive = true;
		if (P.bLockLost != Trail->bLockLost)
		{
			// 失去鎖定：引擎熄火；10 秒後重新鎖定：引擎重新點火
			Trail->bLockLost = P.bLockLost;
			(P.bLockLost ? Trail->LockLostTime : Trail->RelockTime) = TrailClock - static_cast<float>(TickSeconds);
		}
		if (bRecordPoint || Trail->Points.Num() == 0 || Launches.Contains(P.Id)) // 剛射出（在轉彎）：每 tick 記錄
		{
			// 記錄「上一 tick」的位置：畫面上的導彈在上一 tick 與目前 tick 之間內插，
			// 若記錄目前位置，最新的點會跑到導彈前面，煙跡最後一段倒著畫、尾焰方向來回翻轉（看起來在抖）
			const FVector* Prev = ProjectilePrev.Find(P.Id);
			const float Time = TrailClock - static_cast<float>(TickSeconds);
			bool bVisible = true;
			const FVector Pos = ProjectileRenderPos(P.Id, Prev ? *Prev : SimToWorld(P.Position), Time, &bVisible);
			if (bVisible) // 還沒輪到出口：不記錄
			{
				Trail->Points.Add(Pos);
				Trail->Times.Add(Time);
			}
		}
	}
	// 淡出完畢的煙跡移除；還在飛的導彈只保留存在時間內的點
	for (auto It = Trails.CreateIterator(); It; ++It)
	{
		FTrail& T = It.Value();
		int32 Old = 0;
		while (Old < T.Times.Num() && TrailClock - T.Times[Old] > T.LifeTime) { ++Old; }
		if (Old > 0)
		{
			T.Points.RemoveAt(0, Old);
			T.Times.RemoveAt(0, Old);
		}
		if (!T.bAlive && T.Points.Num() == 0)
		{
			It.RemoveCurrent();
		}
	}
}

void AHomecomingBattleActor::DrawTrails(float Alpha)
{
	const FLinearColor Smoke(0.55f, 0.55f, 0.6f);
	const FLinearColor FlameCore = FLinearColor(1.f, 0.85f, 0.4f) * 6.f;
	const FLinearColor FlameOuter = FLinearColor(1.f, 0.45f, 0.1f) * 4.f;
	for (const TPair<int32, FTrail>& Pair : Trails)
	{
		const FTrail& T = Pair.Value;
		if (T.Points.Num() == 0 && !T.bAlive)
		{
			continue;
		}
		// 還在飛：煙跡接到導彈目前（內插後）的位置；飛行方向 = 畫面路徑的方向（不受記錄點影響）
		FVector Head = T.Points.Num() > 0 ? T.Points.Last() : FVector::ZeroVector;
		float HeadTime = T.Times.Num() > 0 ? T.Times.Last() : TrailClock;
		FVector FlightDir = FVector::ZeroVector;
		if (T.bAlive)
		{
			const FVector* Curr = ProjectileCurr.Find(Pair.Key);
			const FVector* Prev = ProjectilePrev.Find(Pair.Key);
			if (!Curr && T.Points.Num() == 0)
			{
				continue;
			}
			if (Curr)
			{
				bool bVisible = true;
				Head = ProjectileRenderPos(Pair.Key, Prev ? FMath::Lerp(*Prev, *Curr, Alpha) : *Curr, TrailClock, &bVisible);
				if (!bVisible)
				{
					continue; // 還沒輪到出口
				}
				HeadTime = TrailClock;
				// 飛行方向：畫面上的路徑（含出口路徑、規避位移）半 tick 前 → 現在
				const FVector SimBack = Prev ? FMath::Lerp(*Prev, *Curr, Alpha - 0.5f) : *Curr;
				const FVector Back = ProjectileRenderPos(Pair.Key, SimBack, TrailClock - 0.5f * static_cast<float>(TickSeconds));
				FlightDir = (Head - Back).GetSafeNormal();
			}
		}
		const float CmPerPixel = ThicknessForPixels(Head, 1.f);
		auto DrawSegment = [&](const FVector& A, const FVector& B, float TimeB)
		{
			const float Fade = FMath::Clamp(1.f - (TrailClock - TimeB) / T.LifeTime, 0.f, 1.f);
			if (Fade <= 0.f)
			{
				return;
			}
			// 越舊越暗（太空背景是黑的，變暗 = 淡出）、越寬（煙在擴散）；失去鎖定（引擎熄火）後的新煙跡較淡
			const bool bEngineOff = TimeB >= T.LockLostTime && (T.bLockLost || TimeB < T.RelockTime);
			const float Dim = bEngineOff ? 0.35f : 1.f;
			EffectLines->DrawLine(A, B, Smoke * (Fade * Fade * Dim), SDPG_World, CmPerPixel * (1.f + 2.5f * (1.f - Fade)), 1000.f);
		};
		for (int32 i = 0; i + 1 < T.Points.Num(); ++i)
		{
			DrawSegment(T.Points[i], T.Points[i + 1], T.Times[i + 1]);
		}
		if (T.bAlive)
		{
			if (T.Points.Num() > 0)
			{
				DrawSegment(T.Points.Last(), Head, HeadTime);
			}
			if (T.bLockLost)
			{
				continue; // 被干擾失去鎖定：引擎熄火，不畫尾焰（直飛到壽命結束、不引爆）
			}
			// 尾焰：飛行方向的反方向，外焰橘色、內焰黃白色，長度輕微閃爍（±6%）
			FVector Dir = -FlightDir;
			if (Dir.IsNearlyZero() && T.Points.Num() > 0)
			{
				Dir = (T.Points.Last() - Head).GetSafeNormal(); // 剛發射（還沒有上一 tick）：用記錄點
			}
			if (!Dir.IsNearlyZero())
			{
				const float Flicker = 0.94f + 0.06f * FMath::Sin(TrailClock * 55.f + Pair.Key * 1.7f);
				float Len = T.FlameLengthCm * Flicker;
				if (const FLaunchFx* L = Launches.Find(Pair.Key))
				{
					Len *= 0.3f + 0.7f * FMath::Clamp((TrailClock - L->Born) / L->Duration, 0.f, 1.f); // 剛出口還慢：尾焰較短
				}
				EffectLines->DrawLine(Head, Head + Dir * Len, FlameOuter, SDPG_World, CmPerPixel * T.FlamePixels, 1000.f);
				EffectLines->DrawLine(Head, Head + Dir * Len * 0.5f, FlameCore, SDPG_World, CmPerPixel * T.FlamePixels * 0.5f, 1000.f);
			}
		}
	}
}

void AHomecomingBattleActor::StartLaunch(const FSimProjectile& P)
{
	FShipVisual* V = Ships.Find(P.OwnerShipId);
	if (!V)
	{
		return;
	}
	TArray<int32, TInlineAllocator<8>> Ports;
	for (int32 i = 0; i < V->Launchers.Num(); ++i)
	{
		if (V->Launchers[i].WeaponIndex == P.WeaponIndex)
		{
			Ports.Add(i);
		}
	}
	if (Ports.Num() == 0)
	{
		return; // 沒有暫代模型（圓錐）或外觀資料沒有這種武器：照模擬從船中心出發
	}
	int32& Next = V->NextLauncher.FindOrAdd(P.WeaponIndex);
	const FShipVisual::FLauncher& L = V->Launchers[Ports[Next++ % Ports.Num()]];
	FLaunchFx& F = Launches.Add(P.Id);
	F.ShipId = P.OwnerShipId;
	F.LocalPos = L.LocalPos;
	F.LocalDir = L.LocalDir;
	F.LastShipPos = V->CurrPos;
	F.LastShipRot = V->CurrRot;
	// 齊射在模擬中已逐枚射出（每 0.4 秒一枚）：出現就出口；魚雷推出較慢、轉向較久
	F.Born = TrailClock;
	F.Duration = P.bTorpedo ? 1.4f : 1.f;
	F.EjectCmPerSec = P.bTorpedo ? 2500.f : 4000.f;
	F.PortDiameterCm = L.DiameterCm;
	F.bRack = L.bRack;
}

void AHomecomingBattleActor::UpdateWeave(const FSimProjectile& P, const FVector& Pos, const FVector* Last)
{
	FWeaveState* S = Weaves.Find(P.Id);
	if (!S)
	{
		S = &Weaves.Add(P.Id);
		FRandomStream R(P.Id * 7919 + 17); // 依導彈 Id 固定（純表現）
		for (int32 a = 0; a < 2; ++a)
		{
			S->Freq[a * 2] = R.FRandRange(0.25f, 0.55f);     // 主要擺動：2～4 秒一個來回
			S->Freq[a * 2 + 1] = R.FRandRange(0.6f, 1.0f);   // 次要抖動（太快的話煙跡每 0.1 秒一個記錄點會看出折角）
			S->Phase[a * 2] = R.FRandRange(0.f, 2.f * PI);
			S->Phase[a * 2 + 1] = R.FRandRange(0.f, 2.f * PI);
		}
		S->AmplitudeCm = (P.bTorpedo ? 10.f : 22.f) * 100.f; // 魚雷較笨重，擺幅小
		S->TimeCurr = TrailClock;
	}
	// 兩軸：垂直於飛行方向；沿用上一 tick 的軸投影到新的垂直面（轉彎時連續變化）
	const FVector Dir = Last ? (Pos - *Last).GetSafeNormal() : FVector::ZeroVector;
	if (!Dir.IsNearlyZero())
	{
		FVector Side = S->Side - Dir * FVector::DotProduct(S->Side, Dir);
		if (Side.SizeSquared() < 0.01f)
		{
			Side = FVector::CrossProduct(FVector::UpVector, Dir);
			if (Side.SizeSquared() < 0.01f) { Side = FVector::CrossProduct(FVector::ForwardVector, Dir); }
		}
		S->Side = Side.GetSafeNormal();
		S->Lift = FVector::CrossProduct(Dir, S->Side).GetSafeNormal();
	}
	// 幅度：追蹤中 = 依距目標遠近（600 公尺外全幅、80 公尺內 0）；失去鎖定 = 0
	float Desired = 0.f;
	if (!P.bLockLost)
	{
		const FShipVisual* Target = Ships.Find(P.TargetShipId);
		const FVector TargetPos = Target ? Target->CurrPos : SimToWorld(P.LastTargetPosition);
		Desired = FMath::Clamp((FVector::Dist(Pos, TargetPos) - 8000.f) / 52000.f, 0.f, 1.f);
	}
	constexpr float MaxStep = 1.f * static_cast<float>(TickSeconds); // 每秒最多變化 1
	S->EnvPrev = S->EnvCurr;
	S->TimePrev = S->TimeCurr;
	S->EnvCurr = S->EnvCurr + FMath::Clamp(Desired - S->EnvCurr, -MaxStep, MaxStep);
	S->TimeCurr = TrailClock;
}

FVector AHomecomingBattleActor::WeaveOffset(int32 Id, float Time) const
{
	const FWeaveState* S = Weaves.Find(Id);
	if (!S)
	{
		return FVector::ZeroVector;
	}
	const float Span = S->TimeCurr - S->TimePrev;
	const float Env = Span > 0.f ? FMath::Lerp(S->EnvPrev, S->EnvCurr, FMath::Clamp((Time - S->TimePrev) / Span, 0.f, 1.f)) : S->EnvCurr;
	if (Env <= 0.f)
	{
		return FVector::ZeroVector;
	}
	auto Wave = [S, Time](int32 i)
	{
		return 0.7f * FMath::Sin(2.f * PI * S->Freq[i] * Time + S->Phase[i]) + 0.3f * FMath::Sin(2.f * PI * S->Freq[i + 1] * Time + S->Phase[i + 1]);
	};
	return (S->Side * Wave(0) + S->Lift * Wave(2)) * (S->AmplitudeCm * Env);
}

FVector AHomecomingBattleActor::ProjectileRenderPos(int32 Id, const FVector& InSimPos, float Time, bool* bOutVisible) const
{
	if (bOutVisible)
	{
		*bOutVisible = true;
	}
	const FVector SimPos = InSimPos + WeaveOffset(Id, Time); // 規避位移
	const FLaunchFx* L = Launches.Find(Id);
	if (!L)
	{
		return SimPos;
	}
	const float Age = Time - L->Born;
	if (Age >= L->Duration)
	{
		return SimPos;
	}
	FVector ShipPos = L->LastShipPos;
	FQuat ShipRot = L->LastShipRot;
	if (const FShipVisual* V = Ships.Find(L->ShipId))
	{
		ShipPos = V->RenderPos;
		ShipRot = V->RenderRot;
	}
	const FVector Port = ShipPos + ShipRot.RotateVector(L->LocalPos);
	if (Age < 0.f)
	{
		if (bOutVisible)
		{
			*bOutVisible = false;
		}
		return Port;
	}
	// 出口路徑（跟著船移動）：沿發射口方向等速推出；權重平滑地由 0 → 1 轉到模擬位置（結束時速度與模擬一致）
	const FVector Eject = Port + ShipRot.RotateVector(L->LocalDir) * (L->EjectCmPerSec * Age);
	const float U = Age / L->Duration;
	return FMath::Lerp(Eject, SimPos, U * U * (3.f - 2.f * U));
}

float AHomecomingBattleActor::ThicknessForPixels(const FVector& At, float Pixels) const
{
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager)
	{
		return 0.f;
	}
	const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
	const float Fov = FMath::DegreesToRadians(PC->PlayerCameraManager->GetFOVAngle());
	int32 ViewW = 1600, ViewH = 900;
	PC->GetViewportSize(ViewW, ViewH);
	const float CmPerPixel = 2.f * FVector::Dist(Cam, At) * FMath::Tan(Fov * 0.5f) / FMath::Max(ViewW, 1);
	return CmPerPixel * Pixels;
}

UStaticMeshComponent* AHomecomingBattleActor::MakeMeshPart(UStaticMesh* Mesh, UMaterialInterface* Material)
{
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
	C->SetStaticMesh(Mesh);
	C->SetMaterial(0, Material);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetMobility(EComponentMobility::Movable);
	C->SetupAttachment(RootComponent);
	C->RegisterComponent();
	ShipMeshes.Add(C);
	return C;
}

UProceduralMeshComponent* AHomecomingBattleActor::CreateShipModel(const FString& ShipId, const FSimShipSpec& Spec, int32 Team, const FShipModel*& OutModel)
{
	OutModel = nullptr;
	const FShipArtShip* ArtShip = bHasArt ? Art.FindShip(ShipId) : nullptr;
	if (!ArtShip)
	{
		return nullptr;
	}
	FShipModel* Model = ModelCache.Find(ShipId);
	if (!Model)
	{
		// 只畫這艘船實際配置的武器
		TSet<FString> Weapons;
		for (const FSimWeaponMount& M : Spec.Weapons)
		{
			if (M.Count > 0 && Table.Weapons.IsValidIndex(M.WeaponIndex))
			{
				Weapons.Add(Table.Weapons[M.WeaponIndex].Id);
			}
		}
		Model = &ModelCache.Add(ShipId, ShipMeshBuilder::Build(*ArtShip, Art, 100.0 * VisualScale, &Weapons));
	}
	UProceduralMeshComponent* Pmc = NewObject<UProceduralMeshComponent>(this);
	UMaterialInterface* Materials[] = { TeamMaterials[Team], TurretMaterial, DarkMaterial, HatchMaterial, GlowMaterial };
	static_assert(UE_ARRAY_COUNT(Materials) == static_cast<int32>(EShipMeshPart::Count), "每個模型部分要有材質");
	for (int32 i = 0; i < static_cast<int32>(EShipMeshPart::Count); ++i)
	{
		const FArtMesh& Part = Model->Parts[i];
		if (Part.IsEmpty())
		{
			continue;
		}
		Pmc->CreateMeshSection(i, Part.Vertices, Part.Triangles, Part.Normals, TArray<FVector2D>(), TArray<FColor>(), TArray<FProcMeshTangent>(), false);
		Pmc->SetMaterial(i, Materials[i]);
	}
	Pmc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Pmc->SetMobility(EComponentMobility::Movable);
	Pmc->SetupAttachment(RootComponent);
	Pmc->RegisterComponent();
	ShipMeshes.Add(Pmc);
	OutModel = Model;
	return Pmc;
}

void AHomecomingBattleActor::CreateTurrets(FShipVisual& V, const FShipModel& Model)
{
	for (const FLaunchPort& L : Model.LaunchPorts)
	{
		const int32 WeaponIndex = Table.Weapons.IndexOfByPredicate([&L](const FSimWeaponSpec& W) { return W.Id == L.Weapon; });
		if (WeaponIndex != INDEX_NONE)
		{
			V.Launchers.Add({ WeaponIndex, L.Pos, L.Dir, static_cast<float>(L.Diameter), L.bRack });
		}
	}
	for (const FHardpoint& P : Model.Hardpoints)
	{
		const int32 WeaponIndex = Table.Weapons.IndexOfByPredicate([&P](const FSimWeaponSpec& W) { return W.Id == P.Weapon; });
		if (WeaponIndex == INDEX_NONE)
		{
			continue;
		}
		FTurret& T = V.Turrets.AddDefaulted_GetRef();
		T.Kind = P.Kind;
		T.WeaponIndex = WeaponIndex;
		T.LocalPos = P.Pos;
		T.LocalNormal = P.Normal;
		T.Size = P.Size;
		T.Radius = P.Radius;
		T.Embed = P.Embed;
		if (P.Kind == EHardpointKind::Ball)
		{
			T.Body = MakeMeshPart(SphereMesh, TurretMaterial);
			for (int32 h = 0; h < P.FiringHoles; ++h)
			{
				T.Holes.Add(MakeMeshPart(CylinderMesh, DarkMaterial));
			}
		}
		else
		{
			// 長錐：底面在後、尖端朝前（轉軸在 35% 處）
			FArtMesh Mesh;
			ShipMeshBuilder::AddPyramid(Mesh, P.Sides, P.Size, P.Radius, 0.35);
			UProceduralMeshComponent* Pmc = NewObject<UProceduralMeshComponent>(this);
			Pmc->CreateMeshSection(0, Mesh.Vertices, Mesh.Triangles, Mesh.Normals, TArray<FVector2D>(), TArray<FColor>(), TArray<FProcMeshTangent>(), false);
			Pmc->SetMaterial(0, TurretMaterial);
			Pmc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Pmc->SetMobility(EComponentMobility::Movable);
			Pmc->SetupAttachment(RootComponent);
			Pmc->RegisterComponent();
			ShipMeshes.Add(Pmc);
			T.Body = Pmc;
		}
	}
}

void AHomecomingBattleActor::UpdateTurrets(FShipVisual& V, const FVector& ShipPos, const FQuat& ShipRot, float DeltaSeconds)
{
	const float MaxStepRad = FMath::DegreesToRadians(240.f) * DeltaSeconds; // 閒置時轉回船頭方向的速度
	for (FTurret& T : V.Turrets)
	{
		const FVector Pos = ShipPos + ShipRot.RotateVector(T.LocalPos);
		const FVector N = ShipRot.RotateVector(T.LocalNormal);
		FVector Desired = TrailClock < T.AimUntil ? (T.AimPoint - Pos).GetSafeNormal() : ShipRot.GetForwardVector();
		const float Up = FVector::DotProduct(Desired, N);
		if (Up < 0.05f) // 不能瞄進船殼裡：壓到略高於船殼切面
		{
			Desired = (Desired + N * (0.05f - Up)).GetSafeNormal();
		}
		if (T.bSnapAim || T.CurrentDir.IsNearlyZero())
		{
			T.CurrentDir = Desired;
			T.bSnapAim = false;
		}
		else
		{
			const FQuat Turn = FQuat::FindBetweenNormals(T.CurrentDir, Desired);
			const float Angle = Turn.GetAngle();
			T.CurrentDir = Angle <= MaxStepRad ? Desired : FQuat::Slerp(FQuat::Identity, Turn, MaxStepRad / Angle).RotateVector(T.CurrentDir).GetSafeNormal();
		}
		const FQuat Facing = FRotationMatrix::MakeFromXZ(T.CurrentDir, N).ToQuat();
		if (T.Kind == EHardpointKind::Ball)
		{
			// 球心：嵌入 1/2 → 球心在船殼表面，只露出上半球；射擊孔在球面上、朝射擊方向
			const float R = T.Size * 0.5f;
			const FVector Center = Pos + N * (R * (1.f - 2.f * T.Embed));
			T.Body->SetWorldLocationAndRotation(Center, Facing);
			T.Body->SetWorldScale3D(FVector(T.Size / 100.f)); // 引擎內建球體直徑 100 公分
			const FVector Side = Facing.GetRightVector();
			for (int32 h = 0; h < T.Holes.Num(); ++h)
			{
				// 雙射擊孔（點防）：左右並排
				const float Offset = T.Holes.Num() > 1 ? (h == 0 ? -0.28f : 0.28f) : 0.f;
				const FVector D = (T.CurrentDir + Side * Offset).GetSafeNormal();
				const float HoleDiameter = R * (T.Holes.Num() > 1 ? 0.3f : 0.4f);
				T.Holes[h]->SetWorldLocationAndRotation(Center + D * (R * 0.97f), FRotationMatrix::MakeFromZ(D).ToQuat());
				T.Holes[h]->SetWorldScale3D(FVector(HoleDiameter, HoleDiameter, R * 0.12f) / 100.f); // 圓柱直徑、高 100 公分
			}
			T.Muzzle = Center + T.CurrentDir * R;
		}
		else
		{
			// 長錐：架在砲座上；電磁軌炮開火時向後座（0.06 秒退到底，0.44 秒復原）
			float Recoil = 0.f;
			const float Age = TrailClock - T.RecoilStart;
			if (Age >= 0.f && Age < 0.5f)
			{
				Recoil = (Age < 0.06f ? Age / 0.06f : 1.f - (Age - 0.06f) / 0.44f) * 0.15f * T.Size;
			}
			const FVector Pivot = Pos + N * (1.15f * T.Radius) - T.CurrentDir * Recoil;
			T.Body->SetWorldLocationAndRotation(Pivot, Facing);
			T.Muzzle = Pivot + T.CurrentDir * (0.65f * T.Size);
		}
	}
}

void AHomecomingBattleActor::DestroyShipVisual(FShipVisual& V)
{
	for (FTurret& T : V.Turrets)
	{
		for (UStaticMeshComponent* H : T.Holes)
		{
			ShipMeshes.Remove(H);
			H->DestroyComponent();
		}
		ShipMeshes.Remove(T.Body);
		T.Body->DestroyComponent();
	}
	V.Turrets.Reset();
	ShipMeshes.Remove(V.Mesh);
	V.Mesh->DestroyComponent();
}

void AHomecomingBattleActor::QueueBurst(const FVector& Center, float RadiusCm, const FLinearColor& Color, float LifeTime)
{
	FBurstFx& B = BurstFx.AddDefaulted_GetRef();
	B.Center = Center;
	B.RadiusCm = RadiusCm;
	B.Color = Color;
	B.Born = TrailClock;
	B.Life = LifeTime;
}

void AHomecomingBattleActor::DrawRing(const FVector& Center, float RadiusCm, const FLinearColor& Color, float Thickness)
{
	// 三個互相垂直的圓環（看起來像一個球殼）
	constexpr int32 Sides = 24;
	const FVector Axes[3][2] = { { FVector::XAxisVector, FVector::YAxisVector }, { FVector::XAxisVector, FVector::ZAxisVector }, { FVector::YAxisVector, FVector::ZAxisVector } };
	for (const auto& A : Axes)
	{
		for (int32 i = 0; i < Sides; ++i)
		{
			const float T0 = 2.f * PI * i / Sides, T1 = 2.f * PI * (i + 1) / Sides;
			const FVector P0 = Center + (A[0] * FMath::Cos(T0) + A[1] * FMath::Sin(T0)) * RadiusCm;
			const FVector P1 = Center + (A[0] * FMath::Cos(T1) + A[1] * FMath::Sin(T1)) * RadiusCm;
			EffectLines->DrawLine(P0, P1, Color, SDPG_World, Thickness, 1000.f);
		}
	}
}

void AHomecomingBattleActor::QueueFireEffects()
{
	static const FLinearColor LaserColors[2] = { FLinearColor(0.3f, 0.9f, 1.f) * 3.f, FLinearColor(1.f, 0.45f, 0.2f) * 3.f };
	const FLinearColor RailColor = FLinearColor(1.f, 0.95f, 0.6f) * 2.f;
	const FLinearColor PDMissColor(0.3f, 0.3f, 0.3f);
	auto AddBeam = [this](const FVector& From, const FVector& To, const FLinearColor& Color, float Pixels, float Life, bool bOnTop,
		int32 ShooterId = 0, int32 TurretIndex = INDEX_NONE)
	{
		FBeamFx& B = BeamFx.AddDefaulted_GetRef();
		B.From = From;
		B.To = To;
		B.Color = Color;
		B.Pixels = Pixels;
		B.Born = TrailClock;
		B.Life = Life;
		B.bOnTop = bOnTop;
		B.ShooterId = ShooterId;
		B.TurretIndex = TurretIndex;
	};
	// 這艘船上屬於某種武器的砲塔（射擊者本 tick 被擊毀、或沒有外觀資料 → 沒有砲塔，光束從船中心射出）
	auto TurretsOf = [this](int32 ShipId, int32 WeaponIndex, TArray<int32>& Out) -> FShipVisual*
	{
		Out.Reset();
		FShipVisual* V = Ships.Find(ShipId);
		if (V)
		{
			for (int32 t = 0; t < V->Turrets.Num(); ++t)
			{
				if (V->Turrets[t].WeaponIndex == WeaponIndex) { Out.Add(t); }
			}
		}
		return V;
	};
	// 半球射角的武器（雷射）：只留下朝外方向看得到目標的砲塔（模擬依船身四面判斷，畫面依各砲塔的實際法線；都看不到時保留全部）
	auto KeepFacing = [this](const FShipVisual* V, const FSimWeaponSpec& W, const FVector& To, TArray<int32>& InOut)
	{
		if (!V || !SimCombat::HasHemisphereArc(W))
		{
			return;
		}
		TArray<int32> Facing;
		for (const int32 t : InOut)
		{
			const FTurret& T = V->Turrets[t];
			const FVector Pos = V->CurrPos + V->CurrRot.RotateVector(T.LocalPos);
			if (FVector::DotProduct(V->CurrRot.RotateVector(T.LocalNormal), To - Pos) >= 0.f)
			{
				Facing.Add(t);
			}
		}
		if (Facing.Num() > 0)
		{
			InOut = MoveTemp(Facing);
		}
	};
	TArray<int32> Group;
	// 錯開發射：模擬中一組武器每次冷卻是一次齊射（同一 tick 算完傷害），畫面上把同一艘船同一組雷射這一 tick 的光束
	// 平均分散在冷卻時間的前 90% 內陸續射出，避免整齊地一閃一閃。先記下每道光束屬於哪一組，迴圈後再分配延遲。
	TArray<TPair<uint64, int32>> Staggered; // (船 Id × 65536 + 武器索引, 光束索引)
	auto StaggerKey = [](int32 ShipId, int32 WeaponIndex) { return (static_cast<uint64>(ShipId) << 16) | static_cast<uint64>(WeaponIndex & 0xFFFF); };
	for (const FSimFireEvent& E : Runner.GetWorld().GetFireEventsLastTick())
	{
		const FSimWeaponSpec& W = Table.Weapons[E.WeaponIndex];
		const FVector From = SimToWorld(E.From);
		FVector To = SimToWorld(E.To);
		if (E.Kind == ESimFireEventKind::PointDefense || E.Kind == ESimFireEventKind::Intercepted || E.Kind == ESimFireEventKind::HarmlessBurst)
		{
			// 導彈畫面上有出口路徑、規避位移：點防光束與爆炸對準畫面上的導彈（上一個畫面的位置）
			if (const FVector* Shown = ProjectileShown.Find(E.TargetId))
			{
				To = *Shown;
			}
		}
		const FLinearColor& TeamLaser = LaserColors[FMath::Clamp(E.Team, 0, 1)];
		switch (E.Kind)
		{
		case ESimFireEventKind::DirectFire:
		{
			// 雷射：隊伍色光束。輕雷射LL 用最細的線（1 像素）；重雷射HL 是輕雷射的 2 倍粗、停留較久（使用者 2026-11-30 指定）。
			// 電磁軌炮（實體）：淡黃色曳光
			constexpr float LightLaserPixels = 1.f; // ≤ 1 → 畫成硬體最細的線（見 Tick 的光束繪製）
			const bool bEnergy = W.AmmoType == ESimAmmoType::Energy;
			const bool bHeavy = W.Id == TEXT("HL");
			const FLinearColor& Color = bEnergy ? TeamLaser : RailColor;
			const float Pixels = bEnergy ? (bHeavy ? LightLaserPixels * 2.f : LightLaserPixels) : 2.5f;
			const float Life = bEnergy ? (bHeavy ? 0.35f : 0.15f) : 0.25f;
			FShipVisual* V = TurretsOf(E.ShooterId, E.WeaponIndex, Group);
			KeepFacing(V, W, To, Group);
			const int32 FirstBeam = BeamFx.Num();
			if (Group.Num() > 0)
			{
				// 一次齊射：這組（看得到目標）的每座代表砲台各射一道（最多到實際發數），發射時間錯開
				for (int32 j = 0; j < FMath::Min(E.Shots, Group.Num()); ++j)
				{
					AddBeam(From, To, Color, Pixels, Life, false, E.ShooterId, Group[j]);
					Staggered.Add({ StaggerKey(E.ShooterId, E.WeaponIndex), BeamFx.Num() - 1 });
				}
			}
			else
			{
				AddBeam(From, To, Color, Pixels, Life, false, E.ShooterId);
			}
			// 命中效果（光束射出時才畫）：能量武器打在還有護盾的目標 = 護盾；否則（實體武器、護盾已破）= 裝甲。
			// 以本 tick 結束後的護盾判斷：這一 tick 打穿護盾的算裝甲
			const FSimShip* TargetSim = Runner.GetWorld().FindShip(E.TargetId);
			const bool bShieldHit = bEnergy && TargetSim && TargetSim->Shield.Raw > 0;
			for (int32 b = FirstBeam; b < BeamFx.Num(); ++b)
			{
				BeamFx[b].TargetShipId = E.TargetId;
				BeamFx[b].Impact = E.TargetId != 0 ? (bShieldHit ? 1 : 2) : 0;
				BeamFx[b].bHeavyImpact = bHeavy || !bEnergy;
			}
			break;
		}
		case ESimFireEventKind::PointDefense:
		{
			// 點防：細線（畫在最上層，否則常整段在船體內被遮住）；命中為隊伍色，沒打中為暗灰色。
			// 雷射兼任點防時由這組砲台輪流射擊
			FShipVisual* V = TurretsOf(E.ShooterId, E.WeaponIndex, Group);
			KeepFacing(V, W, To, Group);
			const FLinearColor Color = E.bHit ? TeamLaser * 0.7f : PDMissColor;
			if (Group.Num() > 0)
			{
				const int32 T = Group[V->NextPointDefenseTurret++ % Group.Num()];
				AddBeam(From, To, Color, 1.f, 0.1f, true, E.ShooterId, T);
				Staggered.Add({ StaggerKey(E.ShooterId, E.WeaponIndex), BeamFx.Num() - 1 });
			}
			else
			{
				AddBeam(From, To, Color, 1.f, 0.1f, true);
			}
			break;
		}
		case ESimFireEventKind::Disable:
		{
			// 電磁脈衝：從五邊錐砲塔的尖端射出
			TurretsOf(E.ShooterId, E.WeaponIndex, Group);
			AddBeam(From, To, FLinearColor(0.5f, 0.6f, 1.f) * 3.f, 3.f, 0.5f, false, E.ShooterId, Group.Num() > 0 ? Group[0] : INDEX_NONE);
			QueueBurst(To, W.DamageRadius.ToDoubleForDisplay() * 100.0, FLinearColor(0.5f, 0.6f, 1.f) * 1.5f, 1.0f);
			break;
		}
		case ESimFireEventKind::Detonation:
		{
			// 引爆：火球（範圍半徑 × 0.7，至少 3 公尺 × 顯示倍率）＋火花；大的（反艦導彈、魚雷）有閃光。圓環 = 傷害範圍
			const float BlastM = W.DamageRadius.ToDoubleForDisplay();
			const float FireM = FMath::Max(BlastM * 0.7f, 3.f * VisualScale);
			SpawnExplosion(To, FireM * 100.f, FMath::Clamp(FMath::RoundToInt(FireM / 3.f), 6, 24), FireM >= 10.f);
			QueueBurst(To, FMath::Max(BlastM, 5.f * VisualScale) * 100.f, FLinearColor(1.f, 0.55f, 0.15f) * 2.f, 0.5f);
			break;
		}
		case ESimFireEventKind::Intercepted:
		case ESimFireEventKind::HarmlessBurst:
			// 被點防擊毀、改追誘餌、自毀：小爆炸（魚雷較大）
			SpawnExplosion(To, (W.Category == ESimWeaponCategory::Torpedo ? 5.f : 2.5f) * VisualScale * 100.f, 4, false);
			break;
		}
	}

	// 分配延遲：同一組第 k 道（共 n 道）在 k/n × 冷卻 × 0.9 秒後射出；砲台到發射時間才轉向（StartPendingBeams）
	TMap<uint64, int32> GroupSize, GroupNext;
	for (const TPair<uint64, int32>& S : Staggered)
	{
		++GroupSize.FindOrAdd(S.Key);
	}
	for (const TPair<uint64, int32>& S : Staggered)
	{
		FBeamFx& B = BeamFx[S.Value];
		const int32 WeaponIndex = static_cast<int32>(S.Key & 0xFFFF);
		const float Window = Table.Weapons[WeaponIndex].CooldownTicks * static_cast<float>(TickSeconds) * 0.9f;
		const int32 K = GroupNext.FindOrAdd(S.Key)++;
		B.Born += Window * K / GroupSize[S.Key];
	}
}

FLinearColor AHomecomingBattleActor::RangeColor(const FSimWeaponSpec& W, int32 Team)
{
	if (SimCombat::IsDisableWeapon(W)) { return FLinearColor(0.55f, 0.5f, 1.f); }
	if (SimCombat::IsLauncher(W)) { return FLinearColor(1.f, 0.6f, 0.2f); }
	if (W.Category == ESimWeaponCategory::PointDefense) { return FLinearColor(0.6f, 0.6f, 0.6f); }
	if (W.AmmoType == ESimAmmoType::Kinetic) { return FLinearColor(1.f, 0.95f, 0.5f); }
	return Team == 0 ? FLinearColor(0.3f, 0.9f, 1.f) : FLinearColor(1.f, 0.45f, 0.2f);
}

void AHomecomingBattleActor::UpdateHover()
{
	HoveredShipId = 0;
	if (ForcedHoverShipId > 0 && Ships.Contains(ForcedHoverShipId))
	{
		HoveredShipId = ForcedHoverShipId; // 命令列 -HoverShip=船艦Id（截圖驗證用）
		return;
	}
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	FVector2D Mouse;
	if (!PC || !PC->GetMousePosition(Mouse.X, Mouse.Y))
	{
		return;
	}
	float BestDist = TNumericLimits<float>::Max();
	for (const TPair<int32, FShipVisual>& Pair : Ships)
	{
		const FVector Pos = Pair.Value.Mesh->GetComponentLocation();
		FVector2D Screen;
		if (!PC->ProjectWorldLocationToScreen(Pos, Screen))
		{
			continue;
		}
		// 判定範圍：船身一半長度在螢幕上的大小（至少 20 像素，小船也點得到）
		const float CmPerPixel = FMath::Max(ThicknessForPixels(Pos, 1.f), 1.f);
		const float Radius = FMath::Max(20.f, Pair.Value.LengthCm * 0.5f / CmPerPixel);
		const float Dist = FVector2D::Distance(Screen, Mouse);
		if (Dist <= Radius && Dist < BestDist)
		{
			BestDist = Dist;
			HoveredShipId = Pair.Key;
		}
	}
}

void AHomecomingBattleActor::DrawCircle(const FVector& Center, const FVector& AxisX, const FVector& AxisY, float RadiusCm, const FLinearColor& Color, float Thickness, int32 Sides)
{
	for (int32 i = 0; i < Sides; ++i)
	{
		const float T0 = 2.f * PI * i / Sides, T1 = 2.f * PI * (i + 1) / Sides;
		EffectLines->DrawLine(Center + (AxisX * FMath::Cos(T0) + AxisY * FMath::Sin(T0)) * RadiusCm,
			Center + (AxisX * FMath::Cos(T1) + AxisY * FMath::Sin(T1)) * RadiusCm, Color, SDPG_World, Thickness, 1000.f);
	}
}

void AHomecomingBattleActor::DrawRanges()
{
	const FSimWorld& World = Runner.GetWorld();
	for (const TPair<int32, FShipVisual>& Pair : Ships)
	{
		const bool bHovered = Pair.Key == HoveredShipId;
		if (!bHovered && !bShowAllRanges)
		{
			continue;
		}
		const FSimShip* Ship = World.FindShip(Pair.Key);
		if (!Ship)
		{
			continue;
		}
		const FVector Center = Pair.Value.Mesh->GetComponentLocation();
		const float Thickness = ThicknessForPixels(Center, bHovered ? 1.5f : 1.f);
		TSet<int32> Drawn; // 同種武器只畫一次
		for (const FSimWeaponState& WS : Ship->Weapons)
		{
			const FSimWeaponSpec& W = Table.Weapons[WS.WeaponIndex];
			if (Drawn.Contains(WS.WeaponIndex) || W.Range.Raw <= 0 || W.AmmoType == ESimAmmoType::Unit)
			{
				continue;
			}
			Drawn.Add(WS.WeaponIndex);
			const float R = W.Range.ToDoubleForDisplay() * 100.0;
			const FLinearColor C = RangeColor(W, Pair.Value.Team);
			// 水平圓（船所在的高度）；指向的船另畫兩個淡的垂直圓，表示射程是一個球
			DrawCircle(Center, FVector::XAxisVector, FVector::YAxisVector, R, C * (bHovered ? 1.2f : 0.35f), Thickness, 96);
			if (bHovered)
			{
				DrawCircle(Center, FVector::XAxisVector, FVector::ZAxisVector, R, C * 0.4f, Thickness, 96);
				DrawCircle(Center, FVector::YAxisVector, FVector::ZAxisVector, R, C * 0.4f, Thickness, 96);
			}
		}
	}
}

int32 AHomecomingBattleActor::GetShipTeam(int32 ShipId) const
{
	const FShipVisual* V = Ships.Find(ShipId);
	return V ? V->Team : -1;
}

bool AHomecomingBattleActor::GetShipRenderPos(int32 ShipId, FVector& Out) const
{
	const FShipVisual* V = Ships.Find(ShipId);
	if (!V)
	{
		return false;
	}
	Out = V->Mesh->GetComponentLocation();
	return true;
}

TArray<int32> AHomecomingBattleActor::GetOwnShipIds() const
{
	TArray<int32> Out;
	for (const TPair<int32, FShipVisual>& Pair : Ships)
	{
		if (Pair.Value.Team == PlayerTeam) { Out.Add(Pair.Key); }
	}
	Out.Sort();
	return Out;
}

TArray<int32> AHomecomingBattleActor::GetOwnShipsInScreenRect(const FVector2D& A, const FVector2D& B) const
{
	TArray<int32> Out;
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		return Out;
	}
	const FBox2D Rect(FVector2D(FMath::Min(A.X, B.X), FMath::Min(A.Y, B.Y)), FVector2D(FMath::Max(A.X, B.X), FMath::Max(A.Y, B.Y)));
	for (const TPair<int32, FShipVisual>& Pair : Ships)
	{
		FVector2D Screen;
		if (Pair.Value.Team == PlayerTeam && PC->ProjectWorldLocationToScreen(Pair.Value.Mesh->GetComponentLocation(), Screen) && Rect.IsInside(Screen))
		{
			Out.Add(Pair.Key);
		}
	}
	Out.Sort();
	return Out;
}

bool AHomecomingBattleActor::GetSelectionCentroid(FVector& Out) const
{
	FVector Sum = FVector::ZeroVector;
	int32 N = 0;
	for (const int32 Id : Selection)
	{
		FVector P;
		if (GetShipRenderPos(Id, P)) { Sum += P; ++N; }
	}
	if (N == 0)
	{
		return false;
	}
	Out = Sum / N;
	return true;
}

FString AHomecomingBattleActor::GetSelectionText() const
{
	TMap<FString, int32> Counts;
	for (const int32 Id : Selection)
	{
		if (const FShipVisual* V = Ships.Find(Id)) { ++Counts.FindOrAdd(V->ShipId); }
	}
	TArray<FString> Parts;
	for (const TPair<FString, int32>& C : Counts) { Parts.Add(FString::Printf(TEXT("%s×%d"), *C.Key, C.Value)); }
	Parts.Sort();
	return FString::Join(Parts, TEXT(" + "));
}

FString AHomecomingBattleActor::GetSelectionAmmoText() const
{
	// 依武器合計（剩餘／總量）；船上的武器狀態與規格的武器組順序相同（AddShip 依序建立）
	struct FAmmoSum { int32 WeaponIndex; int32 Units = 0; int64 Ammo = 0; int64 Capacity = 0; bool bUnlimited = false; };
	TArray<FAmmoSum> Sums;
	TArray<int32> Ids = Selection.Array();
	Ids.Sort();
	int32 ShipCount = 0;
	FString SingleName;
	for (const int32 Id : Ids)
	{
		const FSimShip* Ship = Runner.GetWorld().FindShip(Id);
		const FShipVisual* V = Ships.Find(Id);
		const FSimShipSpec* Spec = V ? Table.FindShip(V->ShipId) : nullptr;
		if (!Ship || !Spec)
		{
			continue;
		}
		++ShipCount;
		SingleName = FString::Printf(TEXT("%s #%d"), *V->ShipId, Id);
		for (int32 i = 0; i < Ship->Weapons.Num(); ++i)
		{
			const FSimWeaponState& WS = Ship->Weapons[i];
			const FSimWeaponSpec& W = Table.Weapons[WS.WeaponIndex];
			if (W.AmmoType == ESimAmmoType::Unit) { continue; } // 防禦衛星等「單位」不是彈藥
			FAmmoSum* S = Sums.FindByPredicate([&WS](const FAmmoSum& X) { return X.WeaponIndex == WS.WeaponIndex; });
			if (!S) { S = &Sums.AddDefaulted_GetRef(); S->WeaponIndex = WS.WeaponIndex; }
			S->Units += WS.Count;
			const int32 Capacity = Spec->Weapons.IsValidIndex(i) ? Spec->Weapons[i].AmmoCapacity : WS.Ammo;
			if (WS.Ammo == SimUnlimitedAmmo || Capacity == SimUnlimitedAmmo) { S->bUnlimited = true; continue; }
			S->Ammo += WS.Ammo;
			S->Capacity += Capacity;
		}
	}
	if (ShipCount == 0)
	{
		return FString();
	}
	// 有限彈藥的武器排前面
	Sums.StableSort([](const FAmmoSum& A, const FAmmoSum& B) { return !A.bUnlimited && B.bUnlimited; });
	TArray<FString> Parts;
	for (const FAmmoSum& S : Sums)
	{
		const FString& Name = Table.Weapons[S.WeaponIndex].DisplayName;
		if (S.bUnlimited && S.Capacity == 0)
		{
			Parts.Add(FString::Printf(TEXT("%s×%d 無限"), *Name, S.Units));
		}
		else
		{
			Parts.Add(FString::Printf(TEXT("%s×%d %lld／%lld%s"), *Name, S.Units, S.Ammo, S.Capacity, S.Ammo == 0 ? TEXT("（耗盡）") : TEXT("")));
		}
	}
	const FString Who = ShipCount == 1 ? SingleName : FString::Printf(TEXT("%d 艘合計"), ShipCount);
	return FString::Printf(TEXT("彈藥（%s）：%s"), *Who, Parts.Num() > 0 ? *FString::Join(Parts, TEXT("　")) : TEXT("沒有武器"));
}

void AHomecomingBattleActor::IssueCommand(const FSimCommand& Command)
{
	if (bReady)
	{
		Scheduler.Submit(Runner.GetTick(), Command); // 生效 tick = 目前 tick + 輸入延遲
	}
}

namespace
{
	/** 畫面座標（公分）→ 指令用的模擬座標：取整數公尺（指令以定點數傳給各端，各端拿到的是同一個值）。 */
	FFixVec3 WorldToSimMeters(const FVector& P)
	{
		return FFixVec3::FromInt(FMath::RoundToInt(P.X / 100.0), FMath::RoundToInt(P.Y / 100.0), FMath::RoundToInt(P.Z / 100.0));
	}
}

const TCHAR* AHomecomingBattleActor::FormationName(EHomecomingFormation F)
{
	switch (F)
	{
	case EHomecomingFormation::Keep: return TEXT("保持隊形");
	case EHomecomingFormation::Line: return TEXT("橫隊");
	case EHomecomingFormation::Column: return TEXT("縱隊");
	case EHomecomingFormation::Wedge: return TEXT("楔形");
	case EHomecomingFormation::Sphere: return TEXT("球形");
	case EHomecomingFormation::Spread: return TEXT("散開");
	default: return TEXT("");
	}
}

void AHomecomingBattleActor::ComputeDestinations(const FVector& Target, TArray<TPair<int32, FVector>>& Out) const
{
	Out.Reset();
	FVector Center;
	if (!GetSelectionCentroid(Center))
	{
		return;
	}
	TArray<int32> Ids = Selection.Array();
	Ids.Sort(); // 指令順序固定（依 Id）
	if (Formation == EHomecomingFormation::Keep)
	{
		for (const int32 Id : Ids)
		{
			FVector P;
			if (GetShipRenderPos(Id, P)) { Out.Add({ Id, Target + (P - Center) }); }
		}
		return;
	}

	// 陣型座標系：F = 移動方向（水平）、R = 右、U = 上；移動距離太短時沿用攝影機的水平朝向
	FVector F = Target - Center;
	F.Z = 0.f;
	if (!F.Normalize())
	{
		const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
		F = PC && PC->PlayerCameraManager ? FRotator(0.f, PC->PlayerCameraManager->GetCameraRotation().Yaw, 0.f).Vector() : FVector::ForwardVector;
	}
	const FVector U = FVector::UpVector;
	const FVector R = FVector::CrossProduct(U, F);
	// 間距 = 最大實際艦長 × 1.3（至少 60 公尺）
	float Spacing = 6000.f;
	for (const int32 Id : Ids)
	{
		if (const FShipVisual* V = Ships.Find(Id)) { Spacing = FMath::Max(Spacing, RealLengthCm(*V) * 1.3f); }
	}
	const int32 N = Ids.Num();
	TArray<FVector> Slots;
	for (int32 i = 0; i < N; ++i)
	{
		switch (Formation)
		{
		case EHomecomingFormation::Line:
			Slots.Add(R * (i - (N - 1) * 0.5f) * Spacing);
			break;
		case EHomecomingFormation::Column:
			Slots.Add(-F * i * Spacing); // 第 1 艘在目的地，其餘依序在後
			break;
		case EHomecomingFormation::Wedge:
		{
			const int32 K = (i + 1) / 2;
			const float Side = (i % 2 == 1) ? 1.f : -1.f;
			Slots.Add(-F * K * Spacing * 0.8f + R * Side * K * Spacing);
			break;
		}
		case EHomecomingFormation::Sphere:
		{
			// 斐波那契球面：點在球面上平均分佈；第 1 艘在中心
			if (i == 0) { Slots.Add(FVector::ZeroVector); break; }
			const int32 M = FMath::Max(N - 1, 1);
			const float Radius = Spacing * FMath::Max(1.f, FMath::Pow(float(M), 1.f / 2.f) * 0.6f);
			const float Y = 1.f - 2.f * (i - 0.5f) / M;
			const float Ring = FMath::Sqrt(FMath::Max(0.f, 1.f - Y * Y));
			const float Phi = (i - 1) * PI * (3.f - FMath::Sqrt(5.f));
			Slots.Add((R * FMath::Cos(Phi) * Ring + F * FMath::Sin(Phi) * Ring + U * Y) * Radius);
			break;
		}
		case EHomecomingFormation::Spread:
		{
			// 立體方格（每邊 ⌈∛N⌉ 艘），間距加倍
			const int32 Side = FMath::Max(1, FMath::CeilToInt(FMath::Pow(float(N), 1.f / 3.f) - 1e-4f));
			const int32 X = i % Side, Y = (i / Side) % Side, Z = i / (Side * Side);
			const float Half = (Side - 1) * 0.5f;
			Slots.Add((R * (X - Half) + F * (Y - Half) + U * (Z - Half)) * Spacing * 2.f);
			break;
		}
		default:
			Slots.Add(FVector::ZeroVector);
			break;
		}
	}
	// 大船放在靠中心（或最前）的位置：位置依離中心距離、船依實際長度由大到小，一一對應
	TArray<int32> SlotOrder, ShipOrder;
	for (int32 i = 0; i < N; ++i) { SlotOrder.Add(i); ShipOrder.Add(i); }
	SlotOrder.StableSort([&Slots](int32 A, int32 B) { return Slots[A].SizeSquared() < Slots[B].SizeSquared(); });
	ShipOrder.StableSort([&](int32 A, int32 B)
	{
		const FShipVisual* VA = Ships.Find(Ids[A]);
		const FShipVisual* VB = Ships.Find(Ids[B]);
		return (VA ? VA->LengthCm : 0.f) > (VB ? VB->LengthCm : 0.f);
	});
	TArray<FVector> Assigned;
	Assigned.SetNum(N);
	for (int32 k = 0; k < N; ++k) { Assigned[ShipOrder[k]] = Slots[SlotOrder[k]]; }
	for (int32 i = 0; i < N; ++i) { Out.Add({ Ids[i], Target + Assigned[i] }); }
}

void AHomecomingBattleActor::IssueMove(const FVector& Target)
{
	TArray<TPair<int32, FVector>> Dests;
	ComputeDestinations(Target, Dests);
	for (const TPair<int32, FVector>& D : Dests)
	{
		IssueCommand(FSimCommand::MoveTo(PlayerTeam, D.Key, WorldToSimMeters(D.Value)));
	}
	UE_LOG(LogHomecomingBattle, Log, TEXT("指令：%d 艘以「%s」移動到 (%.0f, %.0f, %.0f) 公尺（tick %lld）"),
		Dests.Num(), FormationName(Formation), Target.X / 100.0, Target.Y / 100.0, Target.Z / 100.0, Runner.GetTick());
}

void AHomecomingBattleActor::IssueDepthSpread()
{
	FVector Center;
	if (!GetSelectionCentroid(Center))
	{
		return;
	}
	TArray<int32> Ids = Selection.Array();
	Ids.Sort();
	// 目標間距：敵方範圍武器（導彈／魚雷）最大半徑的 2 倍，與最大實際艦長 × 1.5，取大者
	float BlastCm = 0.f;
	for (const FSimWeaponSpec& W : Table.Weapons)
	{
		if (SimCombat::IsLauncher(W)) { BlastCm = FMath::Max(BlastCm, W.DamageRadius.ToDoubleForDisplay() * 100.0); }
	}
	float Sep = BlastCm * 2.f;
	TArray<FVector> Pos;
	for (const int32 Id : Ids)
	{
		FVector P = Center;
		GetShipRenderPos(Id, P);
		Pos.Add(P);
		if (const FShipVisual* V = Ships.Find(Id)) { Sep = FMath::Max(Sep, RealLengthCm(*V) * 1.5f); }
	}
	// 目前最近的兩艘距離 → 向外放大的倍率（最多 4 倍），再依序分成上中下三層
	float MinDist = TNumericLimits<float>::Max();
	for (int32 i = 0; i < Pos.Num(); ++i)
	{
		for (int32 j = i + 1; j < Pos.Num(); ++j) { MinDist = FMath::Min(MinDist, FVector::Dist(Pos[i], Pos[j])); }
	}
	const float Scale = Pos.Num() >= 2 ? FMath::Clamp(Sep / FMath::Max(MinDist, 1.f), 1.f, 4.f) : 1.f;
	for (int32 i = 0; i < Ids.Num(); ++i)
	{
		const float Layer = static_cast<float>(i % 3 - 1); // −1、0、+1
		const FVector Dest = Center + (Pos[i] - Center) * Scale + FVector(0.f, 0.f, Layer * Sep);
		IssueCommand(FSimCommand::MoveTo(PlayerTeam, Ids[i], WorldToSimMeters(Dest)));
	}
	UE_LOG(LogHomecomingBattle, Log, TEXT("指令：%d 艘深度散開（間距 %.0f 公尺、放大 %.2f 倍）"), Ids.Num(), Sep / 100.0, Scale);
}

bool AHomecomingBattleActor::IsTorpedoIncomingToSelection() const
{
	for (const FSimProjectile& P : Runner.GetWorld().GetProjectiles())
	{
		if (P.Team != PlayerTeam && P.bTorpedo && !P.bLockLost && Selection.Contains(P.TargetShipId))
		{
			return true;
		}
	}
	return false;
}

void AHomecomingBattleActor::IssueAttack(int32 TargetShipId)
{
	FVector TargetPos;
	if (!GetShipRenderPos(TargetShipId, TargetPos))
	{
		return;
	}
	TArray<int32> Ids = Selection.Array();
	Ids.Sort();
	for (const int32 Id : Ids)
	{
		FVector P;
		if (!GetShipRenderPos(Id, P))
		{
			continue;
		}
		IssueCommand(FSimCommand::Attack(PlayerTeam, Id, TargetShipId));
		// 移動到攻擊距離（最短攻擊射程的 80%，與暫定 AI 相同）：停在目標與本艦連線上
		const float StopCm = Standoff.FindRef(Id).ToDoubleForDisplay() * 100.0;
		if (StopCm > 0.f && FVector::Dist(P, TargetPos) > StopCm)
		{
			IssueCommand(FSimCommand::MoveTo(PlayerTeam, Id, WorldToSimMeters(TargetPos + (P - TargetPos).GetSafeNormal() * StopCm)));
		}
	}
}

void AHomecomingBattleActor::IssueStop()
{
	TArray<int32> Ids = Selection.Array();
	Ids.Sort();
	for (const int32 Id : Ids)
	{
		IssueCommand(FSimCommand::Stop(PlayerTeam, Id));
	}
}

void AHomecomingBattleActor::IssueVerticalMove(float DeltaZCm)
{
	TArray<int32> Ids = Selection.Array();
	Ids.Sort();
	int32 Count = 0;
	for (const int32 Id : Ids)
	{
		const FSimShip* Ship = Runner.GetWorld().FindShip(Id);
		FVector Base;
		if (Ship && Ship->bHasMoveTarget)
		{
			Base = SimToWorld(Ship->MoveTarget); // 移動中：目的地改高度，水平目的地不變
		}
		else if (!GetShipRenderPos(Id, Base))
		{
			continue;
		}
		IssueCommand(FSimCommand::MoveTo(PlayerTeam, Id, WorldToSimMeters(Base + FVector(0.f, 0.f, DeltaZCm))));
		++Count;
	}
	UE_LOG(LogHomecomingBattle, Log, TEXT("指令：%d 艘%s %.0f 公尺（tick %lld）"), Count, DeltaZCm >= 0.f ? TEXT("上升") : TEXT("下降"), FMath::Abs(DeltaZCm) / 100.0, Runner.GetTick());
}

float AHomecomingBattleActor::GetGridStepAt(const FVector& At) const
{
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const float CamDist = PC && PC->PlayerCameraManager ? FVector::Dist(PC->PlayerCameraManager->GetCameraLocation(), At) : 300000.f;
	static const float Steps[] = { 2500.f, 5000.f, 10000.f, 25000.f, 50000.f, 100000.f, 250000.f };
	for (const float S : Steps)
	{
		if (S * 12.f >= CamDist) { return S; } // 視距約 12 格以內
	}
	return Steps[UE_ARRAY_COUNT(Steps) - 1];
}

void AHomecomingBattleActor::DrawSelectionAndPreview()
{
	const FLinearColor SelectColor = FLinearColor(0.3f, 1.f, 0.4f) * 1.5f;
	for (const int32 Id : Selection)
	{
		const FShipVisual* V = Ships.Find(Id);
		if (!V)
		{
			continue;
		}
		const FVector Pos = V->Mesh->GetComponentLocation();
		DrawCircle(Pos, FVector::XAxisVector, FVector::YAxisVector, V->LengthCm * 0.6f, SelectColor, ThicknessForPixels(Pos, 2.f), 32);
	}
	if (!MovePreview.bActive || Selection.Num() == 0)
	{
		return;
	}
	FVector Center;
	if (!GetSelectionCentroid(Center))
	{
		return;
	}
	const FVector Plane = MovePreview.PlanePoint;
	const FVector Target = GetPreviewTarget();
	const float Step = GetGridStep();
	const float Thin = ThicknessForPixels(Plane, 1.f);
	// 戰術平面：以游標點為中心的格線（±6 格），越外圈越淡
	const FLinearColor GridColor(0.25f, 0.6f, 0.35f);
	const FVector Snap(FMath::GridSnap(Plane.X, Step), FMath::GridSnap(Plane.Y, Step), Plane.Z);
	constexpr int32 Half = 6;
	for (int32 i = -Half; i <= Half; ++i)
	{
		const float Fade = 1.f - FMath::Abs(i) / float(Half + 1);
		EffectLines->DrawLine(Snap + FVector(i * Step, -Half * Step, 0.f), Snap + FVector(i * Step, Half * Step, 0.f), GridColor * Fade, SDPG_World, Thin, 1000.f);
		EffectLines->DrawLine(Snap + FVector(-Half * Step, i * Step, 0.f), Snap + FVector(Half * Step, i * Step, 0.f), GridColor * Fade, SDPG_World, Thin, 1000.f);
	}
	// 艦隊中心在平面上的投影 → 游標點：移動方向
	EffectLines->DrawLine(FVector(Center.X, Center.Y, Plane.Z), Plane, GridColor * 1.5f, SDPG_World, Thin, 1000.f);
	EffectLines->DrawLine(Center, FVector(Center.X, Center.Y, Plane.Z), GridColor, SDPG_World, Thin, 1000.f);
	// 深度標尺：平面點 → 目的地的垂直線，每格一個刻度
	const FLinearColor DepthColor = FLinearColor(1.f, 0.85f, 0.3f) * 1.5f;
	if (!FMath::IsNearlyZero(MovePreview.DepthOffset))
	{
		EffectLines->DrawLine(Plane, Target, DepthColor, SDPG_Foreground, ThicknessForPixels(Plane, 2.f), 1000.f);
		const int32 Ticks = FMath::Min(FMath::FloorToInt(FMath::Abs(MovePreview.DepthOffset) / Step), 40);
		const float Sign = MovePreview.DepthOffset > 0.f ? 1.f : -1.f;
		for (int32 k = 1; k <= Ticks; ++k)
		{
			const FVector P = Plane + FVector(0.f, 0.f, Sign * k * Step);
			EffectLines->DrawLine(P - FVector(Step * 0.15f, 0.f, 0.f), P + FVector(Step * 0.15f, 0.f, 0.f), DepthColor, SDPG_Foreground, Thin, 1000.f);
		}
	}
	// 目的地：亮色圓環；各艦目的地（依目前陣型）：小圓環＋從船拉過去的細線
	const FLinearColor TargetColor = FLinearColor(0.4f, 1.f, 0.5f) * 2.f;
	DrawCircle(Target, FVector::XAxisVector, FVector::YAxisVector, Step * 0.5f, TargetColor, ThicknessForPixels(Target, 2.f), 32);
	TArray<TPair<int32, FVector>> Dests;
	ComputeDestinations(Target, Dests);
	for (const TPair<int32, FVector>& D : Dests)
	{
		const FShipVisual* V = Ships.Find(D.Key);
		if (!V)
		{
			continue;
		}
		EffectLines->DrawLine(V->Mesh->GetComponentLocation(), D.Value, SelectColor * 0.35f, SDPG_World, Thin, 1000.f);
		DrawCircle(D.Value, FVector::XAxisVector, FVector::YAxisVector, V->LengthCm * 0.4f, SelectColor * 0.8f, Thin, 20);
	}
}

void AHomecomingBattleActor::DrawHealthBars()
{
	const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}
	const FRotator CamRot = PC->PlayerCameraManager->GetCameraRotation();
	const FVector CamLoc = PC->PlayerCameraManager->GetCameraLocation();
	const FVector Right = FRotationMatrix(CamRot).GetUnitAxis(EAxis::Y);
	const FVector Up = FRotationMatrix(CamRot).GetUnitAxis(EAxis::Z);
	const FSimWorld& World = Runner.GetWorld();
	const FLinearColor Missing(0.12f, 0.12f, 0.12f);
	const FLinearColor ShieldColor = FLinearColor(0.3f, 0.8f, 1.f) * 1.5f;
	const FLinearColor DisabledColor = FLinearColor(0.7f, 0.3f, 1.f) * 1.5f;

	for (const TPair<int32, FShipVisual>& Pair : Ships)
	{
		const FSimShip* Ship = World.FindShip(Pair.Key);
		if (!Ship || Ship->MaxArmor.Raw <= 0)
		{
			continue;
		}
		const FVector Pos = Pair.Value.Mesh->GetComponentLocation();
		const float CmPerPixel = FMath::Max(ThicknessForPixels(Pos, 1.f), 0.01f);
		const float ShipPixels = Pair.Value.LengthCm / CmPerPixel;
		const float BarPixels = FMath::Clamp(ShipPixels * 0.6f, 30.f, 90.f);
		// 位置：船的上方（船身大小的 1/4 再加 14 像素），稍微往鏡頭方向移，避免被船體擋住
		const FVector Center = Pos + Up * (Pair.Value.LengthCm * 0.25f + 14.f * CmPerPixel) + (CamLoc - Pos).GetSafeNormal() * Pair.Value.LengthCm * 0.3f;
		const FVector Left = Center - Right * (BarPixels * 0.5f * CmPerPixel);
		const FVector Full = Right * (BarPixels * CmPerPixel);

		auto DrawBar = [&](const FVector& Start, float Fraction, const FLinearColor& Color, float Pixels)
		{
			const float F = FMath::Clamp(Fraction, 0.f, 1.f);
			const float Thickness = Pixels * CmPerPixel;
			if (F > 0.f)
			{
				EffectLines->DrawLine(Start, Start + Full * F, Color, SDPG_Foreground, Thickness, 1000.f);
			}
			if (F < 1.f)
			{
				EffectLines->DrawLine(Start + Full * F, Start + Full, Missing, SDPG_Foreground, Thickness, 1000.f);
			}
		};
		// 裝甲：綠（滿）→ 黃（一半）→ 紅（快沉）
		const float ArmorFrac = static_cast<float>(FMath::Max(0.0, Ship->Armor.ToDoubleForDisplay()) / Ship->MaxArmor.ToDoubleForDisplay());
		const FLinearColor ArmorColor = (ArmorFrac > 0.5f
			? FMath::Lerp(FLinearColor(1.f, 0.85f, 0.1f), FLinearColor(0.2f, 0.9f, 0.25f), (ArmorFrac - 0.5f) * 2.f)
			: FMath::Lerp(FLinearColor(0.95f, 0.15f, 0.1f), FLinearColor(1.f, 0.85f, 0.1f), ArmorFrac * 2.f)) * 1.5f;
		DrawBar(Left, ArmorFrac, ArmorColor, 4.f);
		// 護盾（有裝護盾的船）：在裝甲條上方
		if (Ship->ShieldMax.Raw > 0)
		{
			const FVector ShieldStart = Left + Up * (5.f * CmPerPixel);
			if (Ship->IsDisabled())
			{
				DrawBar(ShieldStart, 1.f, DisabledColor, 2.f); // 癱瘓：護盾失效
			}
			else
			{
				DrawBar(ShieldStart, static_cast<float>(Ship->Shield.ToDoubleForDisplay() / Ship->ShieldMax.ToDoubleForDisplay()), ShieldColor, 2.f);
			}
		}
	}
}

FString AHomecomingBattleActor::GetHoverText() const
{
	const FShipVisual* V = Ships.Find(HoveredShipId);
	const FSimShip* Ship = Runner.GetWorld().FindShip(HoveredShipId);
	if (!V || !Ship)
	{
		return FString();
	}
	TArray<TPair<double, FString>> Items;
	TSet<int32> Seen;
	for (const FSimWeaponState& WS : Ship->Weapons)
	{
		const FSimWeaponSpec& W = Table.Weapons[WS.WeaponIndex];
		if (Seen.Contains(WS.WeaponIndex) || W.Range.Raw <= 0 || W.AmmoType == ESimAmmoType::Unit)
		{
			continue;
		}
		Seen.Add(WS.WeaponIndex);
		Items.Add({ W.Range.ToDoubleForDisplay(), FString::Printf(TEXT("%s %.0f m"), *W.DisplayName, W.Range.ToDoubleForDisplay()) });
	}
	Items.Sort([](const TPair<double, FString>& A, const TPair<double, FString>& B) { return A.Key > B.Key; });
	TArray<FString> Parts;
	for (const TPair<double, FString>& I : Items) { Parts.Add(I.Value); }
	return FString::Printf(TEXT("游標：%s %s（裝甲 %.0f／%.0f）　射程：%s"), V->Team == 0 ? TEXT("藍隊") : TEXT("紅隊"), *V->ShipId,
		Ship->Armor.ToDoubleForDisplay(), Ship->MaxArmor.ToDoubleForDisplay(), Parts.Num() > 0 ? *FString::Join(Parts, TEXT("、")) : TEXT("沒有武器"));
}

void AHomecomingBattleActor::StartPendingBeams()
{
	for (FBeamFx& B : BeamFx)
	{
		if (B.bStarted || TrailClock < B.Born)
		{
			continue;
		}
		B.bStarted = true;
		if (B.Impact != 0)
		{
			const FShipVisual* Shooter = Ships.Find(B.ShooterId);
			SpawnImpact(B.TargetShipId, Shooter ? Shooter->RenderPos : B.From, B.To, B.Impact == 1, B.bHeavyImpact);
		}
		if (B.TurretIndex == INDEX_NONE)
		{
			continue;
		}
		if (FShipVisual* V = Ships.Find(B.ShooterId); V && V->Turrets.IsValidIndex(B.TurretIndex))
		{
			FTurret& T = V->Turrets[B.TurretIndex];
			T.AimPoint = B.To;
			T.AimUntil = TrailClock + 1.5f;
			T.bSnapAim = true; // 開火瞬間對準目標
			if (T.Kind == EHardpointKind::Pyramid && Table.Weapons[T.WeaponIndex].AmmoType == ESimAmmoType::Kinetic)
			{
				T.RecoilStart = TrailClock; // 電磁軌炮（武器外觀：發射時會有後座力向後移動後復原）
			}
		}
	}
}

void AHomecomingBattleActor::DrawEffects(float Alpha)
{
	EffectLines->Flush();
	DrawRanges();
	DrawSelectionAndPreview();
	DrawHealthBars();
	DrawTrails(Alpha);

	// 光束：隨時間淡出；至少畫一個畫面才移除
	for (int32 i = BeamFx.Num() - 1; i >= 0; --i)
	{
		FBeamFx& B = BeamFx[i];
		if (!B.bStarted)
		{
			continue; // 錯開發射：還沒輪到
		}
		const float T = (TrailClock - B.Born) / B.Life;
		if (T >= 1.f && B.bDrawn)
		{
			BeamFx.RemoveAtSwap(i);
			continue;
		}
		const float Fade = 1.f - FMath::Clamp(T, 0.f, 0.9f);
		if (B.TurretIndex != INDEX_NONE) // 從砲台射出：起點跟著砲口（船在移動、砲管在轉）
		{
			if (const FShipVisual* V = Ships.Find(B.ShooterId); V && V->Turrets.IsValidIndex(B.TurretIndex))
			{
				B.From = V->Turrets[B.TurretIndex].Muzzle;
			}
		}
		// 長光束切成每段 20 公尺：粗線的寬度依整段中點換算，分段後近端、遠端的粗細比較一致
		const float Thickness = B.Pixels <= 1.f ? 0.f : ThicknessForPixels((B.From + B.To) * 0.5f, B.Pixels);
		const int32 Pieces = FMath::Clamp(FMath::CeilToInt(FVector::Dist(B.From, B.To) / 2000.f), 1, 200);
		FLinearColor C = B.Color * Fade;
		C.A = 1.f;
		for (int32 k = 0; k < Pieces; ++k)
		{
			EffectLines->DrawLine(FMath::Lerp(B.From, B.To, float(k) / Pieces), FMath::Lerp(B.From, B.To, float(k + 1) / Pieces),
				C, B.bOnTop ? SDPG_Foreground : SDPG_World, Thickness, 1000.f);
		}
		B.bDrawn = true;
	}
	// 圓環：由 30% 擴散到 100% 半徑，同時淡出
	for (int32 i = BurstFx.Num() - 1; i >= 0; --i)
	{
		FBurstFx& B = BurstFx[i];
		const float T = (TrailClock - B.Born) / B.Life;
		if (T >= 1.f && B.bDrawn)
		{
			BurstFx.RemoveAtSwap(i);
			continue;
		}
		if (T < 0.f)
		{
			continue; // 延遲（船艦連環爆炸的衝擊波）
		}
		const float Tc = FMath::Clamp(T, 0.f, 1.f);
		DrawRing(B.Center, B.RadiusCm * (0.3f + 0.7f * Tc), B.Color * (1.f - Tc * 0.9f), ThicknessForPixels(B.Center, 1.5f));
		B.bDrawn = true;
	}
	UpdateDamageEffects();
	UpdateExplosions();
}

void AHomecomingBattleActor::SpawnExplosion(const FVector& Center, float RadiusCm, int32 NumSparks, bool bFlash, const FVector& DriftCmPerSec, float Delay)
{
	const float Born = TrailClock + Delay;
	const float RadiusM = RadiusCm / 100.f;
	const float Life = FMath::Clamp(0.45f + RadiusM / 60.f, 0.45f, 2.2f); // 越大燒越久：4 m → 0.5 秒、56 m → 1.4 秒
	auto AddBlob = [&](const FVector& At, float R, float Start, float L, const FLinearColor& Hot, const FLinearColor& Cool, float Brightness, const FVector& Drift)
	{
		FFireBlobFx& B = FireBlobs.AddDefaulted_GetRef();
		B.Center = At;
		B.DriftCmPerSec = Drift;
		B.RadiusCm = R;
		B.Born = Start;
		B.Life = L;
		B.Hot = Hot;
		B.Cool = Cool;
		B.Brightness = Brightness;
	};
	// 加法混合會疊加：亮度要壓低，顏色才不會全部飽和成白色。
	// 核心（白熱 → 黃，很快消失）、主火球（黃 → 橘 → 暗紅）、三團偏移的火團（翻滾的外形）、外圍淡光暈（柔化邊緣）
	AddBlob(Center, RadiusCm * 0.4f, Born, Life * 0.4f, FLinearColor(1.f, 0.8f, 0.45f), FLinearColor(1.f, 0.45f, 0.12f), 1.6f, DriftCmPerSec);
	AddBlob(Center, RadiusCm * 0.85f, Born, Life, FLinearColor(1.f, 0.45f, 0.1f), FLinearColor(0.4f, 0.06f, 0.015f), 0.7f, DriftCmPerSec);
	if (RadiusM < 6.f)
	{
		// 小爆炸（攔截、誘餌、追蹤導彈）數量很多（開局幾秒內上百個）、畫面上又小：不畫偏移火團，省下元件
		NumSparks = FMath::Min(NumSparks, 4);
	}
	for (int32 k = 0; k < (RadiusM < 6.f ? 0 : 3); ++k)
	{
		const FVector Offset = FxRandom.VRand() * RadiusCm * FxRandom.FRandRange(0.3f, 0.6f);
		AddBlob(Center + Offset, RadiusCm * FxRandom.FRandRange(0.4f, 0.6f), Born + FxRandom.FRand() * 0.15f * Life, Life * FxRandom.FRandRange(0.8f, 1.15f),
			FLinearColor(1.f, 0.4f, 0.08f), FLinearColor(0.3f, 0.04f, 0.01f), 0.55f, DriftCmPerSec + Offset / Life * 0.5f);
	}
	AddBlob(Center, RadiusCm * 1.5f, Born, Life * 0.7f, FLinearColor(1.f, 0.4f, 0.1f), FLinearColor(0.3f, 0.05f, 0.01f), 0.18f, DriftCmPerSec);
	for (int32 s = 0; s < NumSparks; ++s)
	{
		FSparkFx& S = Sparks.AddDefaulted_GetRef();
		S.Origin = Center;
		S.VelocityCmPerSec = DriftCmPerSec + FxRandom.VRand() * RadiusCm * FxRandom.FRandRange(2.5f, 5.f);
		S.Born = Born;
		S.Life = Life * FxRandom.FRandRange(0.5f, 0.9f);
		S.LengthCm = RadiusCm * FxRandom.FRandRange(0.25f, 0.45f);
		S.Color = FLinearColor(1.f, FxRandom.FRandRange(0.55f, 0.85f), 0.3f) * 6.f;
	}
	if (bFlash)
	{
		if (Flashes.Num() >= MaxFlashLights)
		{
			Flashes.RemoveAt(0); // 同時太多：丟掉最舊的
		}
		FFlashFx& F = Flashes.AddDefaulted_GetRef();
		F.Center = Center;
		F.Born = Born;
		F.Life = Life * 1.2f;
		F.PeakCandela = 15.f * RadiusM * RadiusM; // 火球半徑處約 15 勒克斯（主光 6 勒克斯）
		F.RadiusCm = RadiusCm * 8.f;
	}
}

void AHomecomingBattleActor::SpawnShipExplosion(const FShipVisual& V)
{
	const float L = FMath::Max(V.LengthCm, 300.f * VisualScale); // 公分（含顯示倍率）
	const float LM = L / 100.f;
	const FVector Axis = V.CurrRot.GetForwardVector();
	const FVector Drift = (V.CurrPos - V.PrevPos) / static_cast<float>(TickSeconds) * 0.5f; // 殘骸帶著船的部分速度
	const float Chain = FMath::Clamp(LM / 300.f, 0.15f, 1.5f); // 連環爆炸持續秒數：戰鬥機 0.15 秒、主力艦約 1.2 秒

	// 1) 中心先爆一團，蓋住消失的船身
	SpawnExplosion(V.CurrPos, L * 0.35f, 6, false, Drift);
	// 2) 沿船身的連環小爆炸
	const int32 N = FMath::Clamp(FMath::RoundToInt(LM / 25.f), 2, 12);
	for (int32 i = 0; i < N; ++i)
	{
		const FVector At = V.CurrPos + Axis * (FxRandom.FRandRange(-0.45f, 0.45f) * L) + FxRandom.VRand() * (FxRandom.FRand() * 0.12f * L);
		SpawnExplosion(At, L * FxRandom.FRandRange(0.18f, 0.3f), 4, false, Drift, FxRandom.FRand() * Chain);
	}
	// 3) 主爆炸（閃光照亮附近的船）＋衝擊波圓環
	const float MainDelay = Chain * 0.8f;
	SpawnExplosion(V.CurrPos + Drift * MainDelay, L * 0.55f, FMath::Clamp(FMath::RoundToInt(LM / 4.f), 12, 40), true, Drift, MainDelay);
	QueueBurst(V.CurrPos + Drift * MainDelay, L * 0.8f, FLinearColor(1.f, 0.6f, 0.25f) * 2.f, 1.2f);
	BurstFx.Last().Born += MainDelay;
}

UStaticMeshComponent* AHomecomingBattleActor::AddFirePoolComponent()
{
	UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(FireMaterial, this);
	if (WhiteTexture)
	{
		M->SetTextureParameterValue(TEXT("Texture"), WhiteTexture); // 材質原本的貼圖是格線
	}
	UStaticMeshComponent* C = MakeMeshPart(SphereMesh, M);
	C->SetCastShadow(false);
	ParkFirePoolComponent(C);
	FirePool.Add(C);
	return C;
}

void AHomecomingBattleActor::ParkFirePoolComponent(UStaticMeshComponent* C)
{
	// 不用的火球：黑色（加法混合下看不見）、縮到極小；不隱藏，免得重新顯示時又要等著色器狀態
	if (C->GetRelativeScale3D().X > 0.001f)
	{
		C->SetWorldScale3D(FVector(0.0001f));
		if (UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(C->GetMaterial(0)))
		{
			M->SetVectorParameterValue(TEXT("Color"), FLinearColor::Black);
		}
	}
}

AHomecomingBattleActor::FFireBlobFx& AHomecomingBattleActor::AddFireBlob(const FVector& Center, float RadiusCm, float Born, float Life,
	const FLinearColor& Hot, const FLinearColor& Cool, float Brightness)
{
	FFireBlobFx& B = FireBlobs.AddDefaulted_GetRef();
	B.Center = Center;
	B.RadiusCm = RadiusCm;
	B.Born = Born;
	B.Life = Life;
	B.Hot = Hot;
	B.Cool = Cool;
	B.Brightness = Brightness;
	return B;
}

void AHomecomingBattleActor::AddSpark(const FVector& Origin, const FVector& VelocityCmPerSec, float Life, float LengthCm, const FLinearColor& Color)
{
	FSparkFx& S = Sparks.AddDefaulted_GetRef();
	S.Origin = Origin;
	S.VelocityCmPerSec = VelocityCmPerSec;
	S.Born = TrailClock;
	S.Life = Life;
	S.LengthCm = LengthCm;
	S.Color = Color;
}

void AHomecomingBattleActor::SetupDamagePoints(int32 ShipId, FShipVisual& V)
{
	FRandomStream R(ShipId * 7919 + 17);
	const float LM = V.LengthCm / 100.f / FMath::Max(VisualScale, 0.01f);
	const int32 N = FMath::Clamp(FMath::RoundToInt(LM / 20.f) + 2, 2, 6); // 戰鬥機 3、驅逐艦 6
	V.DamagePoints.Reset();
	for (int32 k = 0; k < N; ++k)
	{
		// 橢球表面：沿船身 ±70% 的位置、繞船身任意角度
		const float X = R.FRandRange(-0.7f, 0.7f);
		const float Theta = R.FRandRange(0.f, 2.f * PI);
		const float Ring = FMath::Sqrt(1.f - X * X);
		const FVector U(X, Ring * FMath::Cos(Theta), Ring * FMath::Sin(Theta));
		FShipVisual::FDamagePoint& D = V.DamagePoints.AddDefaulted_GetRef();
		D.Local = V.HullCenter + U * V.HullExtent;
		D.Normal = FVector(U.X / V.HullExtent.X, U.Y / V.HullExtent.Y, U.Z / V.HullExtent.Z).GetSafeNormal();
	}
}

FVector AHomecomingBattleActor::HullSurfacePoint(const FShipVisual& V, const FVector& LocalDir, float Inflate, float PadCm)
{
	const FVector Semi = V.HullExtent * Inflate + FVector(PadCm);
	const FVector D = LocalDir.GetSafeNormal();
	const float Inv = FVector(D.X / Semi.X, D.Y / Semi.Y, D.Z / Semi.Z).Size();
	return V.HullCenter + D * (Inv > KINDA_SMALL_NUMBER ? 1.f / Inv : 0.f);
}

void AHomecomingBattleActor::SpawnImpact(int32 TargetId, const FVector& From, const FVector& To, bool bShield, bool bHeavy)
{
	const float Now = TrailClock;
	const FVector In = (To - From).GetSafeNormal(); // 射來的方向
	FShipVisual* V = Ships.Find(TargetId);
	if (!V)
	{
		// 目標已被擊毀：只在終點噴幾道火花
		for (int32 s = 0; s < 3; ++s)
		{
			AddSpark(To, FxRandom.VRandCone(-In, PI / 3.f) * 3000.f, 0.3f, 200.f, FLinearColor(1.f, 0.7f, 0.35f) * 6.f);
		}
		return;
	}
	const float L = FMath::Max(V->LengthCm, 300.f);
	const FVector LocalBack = V->RenderRot.UnrotateVector(-In); // 船的座標系：從中心朝向射擊者
	const float Scale = bHeavy ? 1.6f : 1.f;
	if (bShield)
	{
		// 護盾：船殼外的護盾殼上一個藍色亮斑；整個光殼淡淡閃一下（每艘船最多每 0.25 秒一次）
		const float Pad = L * 0.06f;
		FFireBlobFx& Spot = AddFireBlob(FVector::ZeroVector, FMath::Max(L * 0.07f, 120.f) * Scale, Now, 0.22f,
			FLinearColor(0.55f, 0.8f, 1.f), FLinearColor(0.15f, 0.35f, 1.f), 0.9f);
		Spot.FollowShipId = TargetId;
		Spot.LocalOffset = HullSurfacePoint(*V, LocalBack, 1.25f, Pad);
		Spot.StartScale = 0.3f;
		Spot.FlashColor = FLinearColor(0.7f, 0.9f, 1.f);
		if (Now - V->LastShieldFlash >= 0.25f)
		{
			V->LastShieldFlash = Now;
			FFireBlobFx& Shell = AddFireBlob(FVector::ZeroVector, 100.f, Now, 0.25f, FLinearColor(0.3f, 0.55f, 1.f), FLinearColor(0.1f, 0.25f, 0.7f), 0.08f);
			Shell.FollowShipId = TargetId;
			Shell.LocalOffset = V->HullCenter;
			Shell.EllipsoidCm = V->HullExtent * 1.25f + FVector(Pad);
			Shell.StartScale = 0.97f;
			Shell.FlashColor = FLinearColor(0.3f, 0.55f, 1.f); // 不要暖白閃光：多次重疊會變成偏白的光盤
		}
		return;
	}
	// 裝甲：命中點噴出橘色火花＋一小團火（跟著船）
	const FVector LocalHit = HullSurfacePoint(*V, LocalBack);
	const FVector WorldHit = V->RenderPos + V->RenderRot.RotateVector(LocalHit);
	const FVector ShipVel = (V->CurrPos - V->PrevPos) / static_cast<float>(TickSeconds);
	const FVector Out = V->RenderRot.RotateVector(LocalBack);
	const int32 NumSparks = bHeavy ? 8 : 4;
	for (int32 s = 0; s < NumSparks; ++s)
	{
		AddSpark(WorldHit, ShipVel + FxRandom.VRandCone(Out, PI * 0.4f) * L * FxRandom.FRandRange(0.6f, 1.4f) * Scale,
			FxRandom.FRandRange(0.25f, 0.45f), L * 0.04f * Scale, FLinearColor(1.f, FxRandom.FRandRange(0.6f, 0.85f), 0.35f) * 6.f);
	}
	FFireBlobFx& Hit = AddFireBlob(FVector::ZeroVector, FMath::Max(L * 0.025f, 60.f) * Scale * (bHeavy ? 1.3f : 1.f), Now, 0.25f,
		FLinearColor(1.f, 0.7f, 0.3f), FLinearColor(0.6f, 0.15f, 0.03f), 0.8f);
	Hit.FollowShipId = TargetId;
	Hit.LocalOffset = LocalHit;
	Hit.StartScale = 0.4f;
}

void AHomecomingBattleActor::UpdateDamageEffects()
{
	const float Now = TrailClock;

	for (TPair<int32, FShipVisual>& Pair : Ships)
	{
		FShipVisual& V = Pair.Value;
		if (V.ArmorFrac >= 0.7f)
		{
			continue;
		}
		const float L = FMath::Max(V.LengthCm, 300.f);
		for (int32 k = 0; k < V.DamagePoints.Num(); ++k)
		{
			FShipVisual::FDamagePoint& D = V.DamagePoints[k];
			const FVector WorldP = V.RenderPos + V.RenderRot.RotateVector(D.Local);
			const FVector WorldN = V.RenderRot.RotateVector(D.Normal);
			// 冒煙：第 k 個損傷點在 70% − 12%×k 以下開始冒（每 0.2 秒一團，往外飄、膨脹；船移動時留下一串煙）
			if (V.ArmorFrac < 0.7f - 0.12f * k && Now >= D.NextSmoke && SmokePuffs.Num() < MaxSmokePuffs)
			{
				const float Interval = FxRandom.FRandRange(0.16f, 0.24f);
				D.NextSmoke = Now + Interval;
				const FVector ShipVel = (V.CurrPos - V.PrevPos) / static_cast<float>(TickSeconds);
				FSmokePuff& S = SmokePuffs.AddDefaulted_GetRef();
				S.StretchDir = ShipVel.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
				S.StretchCm = ShipVel.Size() * Interval * 0.5f; // 前後各拉長半個間距：剛好接到前後兩團
				S.Origin = WorldP;
				S.VelocityCmPerSec = WorldN * (L * 0.1f) + FxRandom.VRand() * (L * 0.025f);
				S.Born = Now;
				S.Life = FxRandom.FRandRange(1.8f, 2.4f);
				S.StartRadiusCm = FMath::Max(L * 0.025f, 40.f);
				S.EndRadiusCm = FMath::Max(L * 0.09f, 150.f);
				S.Gray = V.ArmorFrac < 0.4f ? 0.18f : 0.35f; // 起火後煙變黑
			}
			// 起火：前 3 個損傷點在 40%／30%／20% 以下（小火團不斷冒出、往外竄，跟著船走）
			if (k < 3 && V.ArmorFrac < 0.4f - 0.1f * k && Now >= D.NextFire)
			{
				D.NextFire = Now + FxRandom.FRandRange(0.08f, 0.16f);
				const float R = FMath::Max(L * 0.06f, 100.f) * FxRandom.FRandRange(0.7f, 1.3f);
				FFireBlobFx& F = AddFireBlob(FVector::ZeroVector, R, Now, FxRandom.FRandRange(0.4f, 0.6f),
					FLinearColor(1.f, 0.5f, 0.12f), FLinearColor(0.4f, 0.06f, 0.01f), 0.55f);
				F.FollowShipId = Pair.Key;
				F.LocalOffset = D.Local + D.Normal * (R * 0.2f);
				F.DriftCmPerSec = WorldN * (L * 0.08f);
				F.StartScale = 0.5f;
			}
		}
		// 重傷：20% 以下間歇小爆炸（10% 以下更頻繁），位置在船殼上隨機
		if (V.ArmorFrac < 0.2f && Now >= V.NextCritical)
		{
			V.NextCritical = Now + (V.ArmorFrac < 0.1f ? FxRandom.FRandRange(0.3f, 0.9f) : FxRandom.FRandRange(0.6f, 1.6f));
			const FVector Local = HullSurfacePoint(V, FxRandom.VRand());
			const FVector ShipVel = (V.CurrPos - V.PrevPos) / static_cast<float>(TickSeconds);
			SpawnExplosion(V.RenderPos + V.RenderRot.RotateVector(Local), FMath::Max(L * 0.06f, 200.f), 5, false, ShipVel);
		}
	}

	// 煙團：往外飄（逐漸減速）、膨脹、淡出；船被擊毀後已冒出的煙繼續淡出
	if (SmokeWarmup)
	{
		// 預熱：鏡頭前方 20 公尺、完全透明，保證每個畫面都會被畫到（理由同火球）
		const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
		if (PC && PC->PlayerCameraManager)
		{
			SmokeWarmup->SetWorldLocation(PC->PlayerCameraManager->GetCameraLocation() + PC->PlayerCameraManager->GetCameraRotation().Vector() * 2000.f);
			SmokeWarmup->SetWorldScale3D(FVector(1.f));
		}
	}
	int32 Used = 0;
	for (int32 i = SmokePuffs.Num() - 1; i >= 0; --i)
	{
		const FSmokePuff& S = SmokePuffs[i];
		const float Age = Now - S.Born;
		if (Age >= S.Life)
		{
			SmokePuffs.RemoveAtSwap(i);
			continue;
		}
		if (!SmokeMaterial || !SphereMesh)
		{
			continue;
		}
		if (Used == SmokePool.Num())
		{
			AddSmokePoolComponent();
		}
		UStaticMeshComponent* C = SmokePool[Used++];
		const float T = Age / S.Life;
		const float R = FMath::Lerp(S.StartRadiusCm, S.EndRadiusCm, 1.f - FMath::Square(1.f - T));
		C->SetWorldLocationAndRotation(S.Origin + S.VelocityCmPerSec * (Age * (1.f - 0.5f * T)), FRotationMatrix::MakeFromX(S.StretchDir).ToQuat());
		C->SetWorldScale3D(FVector(R + S.StretchCm, R, R) * (2.f / 100.f));
		if (UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(C->GetMaterial(0)))
		{
			// 剛冒出時較濃，之後變淡（前 10% 淡入，避免突然出現）
			const float Alpha = 0.55f * FMath::Min(T / 0.1f, 1.f) * FMath::Pow(1.f - T, 1.5f);
			M->SetVectorParameterValue(TEXT("Color"), FLinearColor(S.Gray, S.Gray, S.Gray * 1.05f, Alpha));
		}
	}
	for (int32 k = Used; k < SmokePool.Num(); ++k)
	{
		ParkSmokePoolComponent(SmokePool[k]);
	}
}

UStaticMeshComponent* AHomecomingBattleActor::AddSmokePoolComponent()
{
	UStaticMeshComponent* C = MakeMeshPart(SphereMesh, UMaterialInstanceDynamic::Create(SmokeMaterial, this));
	C->SetCastShadow(false);
	ParkSmokePoolComponent(C);
	SmokePool.Add(C);
	return C;
}

void AHomecomingBattleActor::ParkSmokePoolComponent(UStaticMeshComponent* C)
{
	if (C->GetRelativeScale3D().X > 0.001f)
	{
		C->SetWorldScale3D(FVector(0.0001f));
		if (UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(C->GetMaterial(0)))
		{
			M->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.f, 0.f, 0.f, 0.f));
		}
	}
}

void AHomecomingBattleActor::UpdateExplosions()
{
	const float Now = TrailClock;

	// 預熱火球：鏡頭前方 20 公尺、直徑 1 公尺、黑色（加法混合下看不見），保證每個畫面都會被畫到
	if (FireWarmup)
	{
		const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
		if (PC && PC->PlayerCameraManager)
		{
			const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
			FireWarmup->SetWorldLocation(Cam + PC->PlayerCameraManager->GetCameraRotation().Vector() * 2000.f);
			FireWarmup->SetWorldScale3D(FVector(1.f));
		}
	}

	// 火球：依序借用元件池，用不到的隱藏
	int32 Used = 0;
	for (int32 i = FireBlobs.Num() - 1; i >= 0; --i)
	{
		FFireBlobFx& B = FireBlobs[i];
		const float Age = Now - B.Born;
		if (Age >= B.Life)
		{
			FireBlobs.RemoveAtSwap(i);
			continue;
		}
		FQuat Rot = FQuat::Identity;
		if (B.FollowShipId != 0)
		{
			if (const FShipVisual* Ship = Ships.Find(B.FollowShipId))
			{
				B.Center = Ship->RenderPos + Ship->RenderRot.RotateVector(B.LocalOffset); // 船消失後停在最後位置
				Rot = Ship->RenderRot;
			}
		}
		if (Age < 0.f || !FireMaterial || !SphereMesh)
		{
			continue; // 還沒開始（延遲爆炸）
		}
		if (Used == FirePool.Num())
		{
			AddFirePoolComponent(); // 池不夠（同時爆炸很多）：再加，新的約半秒後才畫得出來
		}
		UStaticMeshComponent* C = FirePool[Used++];
		const float T = Age / B.Life;
		const float Grow = 1.f - FMath::Pow(1.f - T, 3.f); // 一開始膨脹最快
		const float Size = B.StartScale + (1.f - B.StartScale) * Grow;
		const float R = B.RadiusCm * Size;
		// 開頭 12% 由白熱轉為燃燒色，之後轉為冷卻色；亮度 (1 − t)^1.5 淡出（加法混合：變暗 = 變透明）
		const FLinearColor Flash = B.FlashColor * 1.5f;
		FLinearColor Color = T < 0.12f ? FMath::Lerp(Flash, B.Hot, T / 0.12f) : FMath::Lerp(B.Hot, B.Cool, (T - 0.12f) / 0.88f);
		Color *= B.Brightness * FMath::Pow(1.f - T, 1.5f);
		Color.A = 1.f;
		C->SetWorldLocationAndRotation(B.Center + B.DriftCmPerSec * Age, Rot);
		// 引擎內建球體直徑 100 公分；橢球（護盾光殼）依船的方向、三軸各自縮放
		C->SetWorldScale3D(B.EllipsoidCm.IsZero() ? FVector(R * 2.f / 100.f) : B.EllipsoidCm * (Size * 2.f / 100.f));
		if (UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(C->GetMaterial(0)))
		{
			M->SetVectorParameterValue(TEXT("Color"), Color);
		}
	}
	for (int32 k = Used; k < FirePool.Num(); ++k)
	{
		ParkFirePoolComponent(FirePool[k]);
	}

	// 火花：逐漸減速、變暗的亮線。線段不透明，暗掉的火花畫在火球上會像黑色碎屑，所以在變暗前（壽命 70%）就移除
	for (int32 i = Sparks.Num() - 1; i >= 0; --i)
	{
		const FSparkFx& S = Sparks[i];
		const float Age = Now - S.Born;
		if (Age >= S.Life * 0.7f)
		{
			Sparks.RemoveAtSwap(i);
			continue;
		}
		if (Age < 0.f)
		{
			continue;
		}
		const float T = Age / S.Life;
		const FVector Head = S.Origin + S.VelocityCmPerSec * (Age * (1.f - 0.4f * T));
		const FVector Tail = Head - S.VelocityCmPerSec.GetSafeNormal() * S.LengthCm * (1.f - 0.5f * T);
		FLinearColor C = S.Color * FMath::Square(1.f - T);
		C.A = 1.f;
		EffectLines->DrawLine(Tail, Head, C, SDPG_World, ThicknessForPixels(Head, 2.f), 1000.f);
	}

	// 閃光：0.06 秒內亮起，之後平方衰減
	for (int32 i = Flashes.Num() - 1; i >= 0; --i)
	{
		if (Now - Flashes[i].Born >= Flashes[i].Life)
		{
			Flashes.RemoveAt(i);
		}
	}
	int32 Lights = 0;
	for (const FFlashFx& F : Flashes)
	{
		const float Age = Now - F.Born;
		if (Age < 0.f || Lights >= MaxFlashLights)
		{
			continue;
		}
		if (Lights == FlashPool.Num())
		{
			UPointLightComponent* L = NewObject<UPointLightComponent>(this);
			L->SetMobility(EComponentMobility::Movable);
			L->SetCastShadows(false);
			L->SetIntensityUnits(ELightUnits::Candelas);
			L->SetLightColor(FLinearColor(1.f, 0.6f, 0.3f));
			L->SetupAttachment(RootComponent);
			L->RegisterComponent();
			FlashPool.Add(L);
		}
		UPointLightComponent* L = FlashPool[Lights++];
		constexpr float Rise = 0.06f;
		const float Curve = Age < Rise ? Age / Rise : FMath::Square(1.f - (Age - Rise) / FMath::Max(F.Life - Rise, 0.01f));
		L->SetWorldLocation(F.Center);
		L->SetAttenuationRadius(F.RadiusCm);
		L->SetIntensity(F.PeakCandela * Curve);
		L->SetVisibility(true);
	}
	for (int32 k = Lights; k < FlashPool.Num(); ++k)
	{
		if (FlashPool[k]->IsVisible())
		{
			FlashPool[k]->SetVisibility(false);
		}
	}
}

FVector AHomecomingBattleActor::SimToWorld(const FFixVec3& P)
{
	return FVector(P.X.ToDoubleForDisplay(), P.Y.ToDoubleForDisplay(), P.Z.ToDoubleForDisplay()) * 100.0;
}

FVector AHomecomingBattleActor::GetBattleCenter() const
{
	return FVector(Setup.DistanceM * 50.0, 0.0, 0.0);
}

void AHomecomingBattleActor::BeginPlay()
{
	Super::BeginPlay();
	bReady = SetupBattle();
	if (!bReady)
	{
		UE_LOG(LogHomecomingBattle, Error, TEXT("戰場建立失敗：%s"), *LoadError);
	}
	FParse::Value(FCommandLine::Get(), TEXT("AutoScreenshot="), AutoScreenshotAt);
	FParse::Value(FCommandLine::Get(), TEXT("HoverShip="), ForcedHoverShipId);
	if (FParse::Param(FCommandLine::Get(), TEXT("AutoBothTeams")))
	{
		AiTeam = -1; // 兩隊都由暫定 AI 操控（觀戰／截圖用）
	}
	bShowAllRanges = FParse::Param(FCommandLine::Get(), TEXT("ShowRanges"));
	bDemoExplosion = FParse::Param(FCommandLine::Get(), TEXT("DemoExplosion"));
	FParse::Value(FCommandLine::Get(), TEXT("DemoExplosionAt="), DemoExplosionAt);
	bDemoDamage = FParse::Param(FCommandLine::Get(), TEXT("DemoDamage"));
}

void AHomecomingBattleActor::RunDemoExplosion()
{
	// 戰場中心（兩隊之間的空處）：中間驅逐艦擊毀，左右各一個反艦導彈、追蹤導彈引爆，前方一枚導彈被攔截
	const FVector C = GetBattleCenter();
	FShipVisual Fake;
	Fake.PrevPos = Fake.CurrPos = C;
	Fake.CurrRot = FQuat::Identity;
	Fake.LengthCm = 113.f * 100.f * VisualScale; // 驅逐艦視覺長度 113 m
	SpawnShipExplosion(Fake);
	SpawnExplosion(C + FVector(0.f, 25000.f, 0.f), 20.f * 0.7f * 100.f, 6, true);  // 反艦導彈（範圍 20 m）
	SpawnExplosion(C + FVector(0.f, -25000.f, 0.f), 3.f * VisualScale * 100.f, 6, false); // 追蹤導彈（範圍 4 m → 最小 3 m）
	SpawnExplosion(C + FVector(-15000.f, 0.f, 8000.f), 2.5f * VisualScale * 100.f, 4, false); // 被攔截
	UE_LOG(LogHomecomingBattle, Display, TEXT("示範爆炸：中心 %s"), *C.ToString());
}

bool AHomecomingBattleActor::SetupBattle()
{
	TArray<FString> Errors;
	const FString SpecDir = HomecomingSpec::DefaultSpecDir();
	if (!HomecomingSpec::LoadSpecTable(SpecDir, Table, Errors))
	{
		LoadError = FString::Join(Errors, TEXT("\n"));
		return false;
	}
	TMap<FString, double> VisualLengths;
	if (!HomecomingBattle::LoadGoldenValues(SpecDir, Table, TEXT("VisualLength"), VisualLengths, Errors))
	{
		LoadError = FString::Join(Errors, TEXT("\n"));
		return false;
	}

	// 艦隊與開局設定可用命令列指定：-FleetA="Destroyer:2,Escort:4" -FleetB=... -Distance=2500 -Seed=1 -VisualScale=3
	FString FleetA = TEXT("Cruiser:1,Destroyer:2,Escort:4");
	FString FleetB = TEXT("Destroyer:2,Escort:4,Bomber:20,Fighter:18");
	FParse::Value(FCommandLine::Get(), TEXT("FleetA="), FleetA);
	FParse::Value(FCommandLine::Get(), TEXT("FleetB="), FleetB);
	FParse::Value(FCommandLine::Get(), TEXT("Distance="), Setup.DistanceM);
	FParse::Value(FCommandLine::Get(), TEXT("Seed="), Setup.Seed);
	FParse::Value(FCommandLine::Get(), TEXT("VisualScale="), VisualScale);
	FString Error;
	if (!HomecomingBattle::ParseFleet(FleetA, Table, Setup.FleetA, Error) || !HomecomingBattle::ParseFleet(FleetB, Table, Setup.FleetB, Error))
	{
		LoadError = Error;
		return false;
	}

	FSimWorld& World = Runner.GetWorldForSetup();
	World.SetSpecTable(Table);
	World.SetMatchSeed(Setup.Seed);
	const TArray<HomecomingBattle::FPlacedShip> Placed = HomecomingBattle::PlaceFleets(World, Table, Setup);

	// 顯示：船 = 依外觀資料組成的暫代模型（沒有資料時為圓錐），導彈 = 小球；隊伍以顏色區分
	UStaticMesh* Cone = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));
	UStaticMesh* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UMaterialInterface* BaseMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!Cone || !Sphere || !BaseMaterial || !CylinderMesh || !CubeMesh)
	{
		LoadError = TEXT("讀不到引擎內建形狀（/Engine/BasicShapes）");
		return false;
	}
	SphereMesh = Sphere;
	BaseShapeMaterial = BaseMaterial;
	auto MakeMaterial = [&](const FLinearColor& Color)
	{
		UMaterialInstanceDynamic* Mat = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		Mat->SetVectorParameterValue(TEXT("Color"), Color);
		return Mat;
	};
	TurretMaterial = MakeMaterial(FLinearColor(0.32f, 0.33f, 0.36f));  // 砲塔、金屬零件
	DarkMaterial = MakeMaterial(FLinearColor(0.02f, 0.02f, 0.025f));  // 發射孔、射擊孔
	HatchMaterial = MakeMaterial(FLinearColor(0.55f, 0.95f, 1.0f));   // 光幕式進出口
	GlowMaterial = MakeMaterial(FLinearColor(1.0f, 0.55f, 0.2f));     // 引擎噴口
	// 爆炸火球：引擎內建的加法混合發光材質（發光 = 貼圖 × Color），貼圖換成純白
	FireMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial"));
	WhiteTexture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
	if (!FireMaterial)
	{
		UE_LOG(LogHomecomingBattle, Warning, TEXT("讀不到發光材質 EmissiveMeshMaterial：爆炸只畫火花與圓環"));
	}
	else
	{
		// 開局就建好火球元件池，之後重複使用、不隱藏（不用時設為黑色＝加法混合下看不見）。
		// 另外放一個 1 公尺的黑色火球一直跟在鏡頭前方（預熱）：材質第一次「實際被畫」時才編譯繪製狀態，
		// 編譯完成前會跳過不畫（畫面顯示「Preparing Shaders」），否則第一場爆炸的火球要等約半秒才出現
		for (int32 k = 0; k < InitialFirePool; ++k)
		{
			AddFirePoolComponent();
		}
		FireWarmup = AddFirePoolComponent();
		FirePool.Pop(); // 預熱用的不放進池裡
	}
	// 損傷冒煙：引擎內建的半透明材質（受光照；Color 的 A = 不透明度）
	SmokeMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineDebugMaterials/M_SimpleTranslucent.M_SimpleTranslucent"));
	if (!SmokeMaterial)
	{
		UE_LOG(LogHomecomingBattle, Warning, TEXT("讀不到半透明材質 M_SimpleTranslucent：損傷不畫煙"));
	}
	else
	{
		for (int32 k = 0; k < 64; ++k)
		{
			AddSmokePoolComponent();
		}
		SmokeWarmup = AddSmokePoolComponent();
		SmokePool.Pop();
	}

	// 外觀資料（模組化艦船架構.xlsx 匯出）：讀不到時船改用圓錐顯示，仍可遊玩
	{
		TArray<FString> ArtErrors;
		bHasArt = HomecomingArt::LoadShipArt(HomecomingArt::DefaultArtDir(), Art, ArtErrors);
		if (!bHasArt)
		{
			UE_LOG(LogHomecomingBattle, Warning, TEXT("外觀資料讀取失敗，船艦改用圓錐顯示：%s"), *FString::Join(ArtErrors, TEXT("；")));
		}
	}
	for (int32 Team = 0; Team < 2; ++Team)
	{
		UMaterialInstanceDynamic* Mat = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		Mat->SetVectorParameterValue(TEXT("Color"), TeamColors[Team]);
		TeamMaterials.Add(Mat);
		UInstancedStaticMeshComponent* Ism = NewObject<UInstancedStaticMeshComponent>(this);
		Ism->SetStaticMesh(Sphere);
		Ism->SetMaterial(0, Mat);
		Ism->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Ism->SetCastShadow(false);
		Ism->SetupAttachment(RootComponent);
		Ism->RegisterComponent();
		ProjectileMeshes.Add(Ism);
	}
	{
		// 被干擾失去鎖定的導彈：灰色（引擎熄火、不會引爆），與隊伍色區分
		UMaterialInstanceDynamic* Gray = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		Gray->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.35f, 0.35f, 0.38f));
		LockLostMesh = NewObject<UInstancedStaticMeshComponent>(this);
		LockLostMesh->SetStaticMesh(Sphere);
		LockLostMesh->SetMaterial(0, Gray);
		LockLostMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		LockLostMesh->SetCastShadow(false);
		LockLostMesh->SetupAttachment(RootComponent);
		LockLostMesh->RegisterComponent();
	}

	for (const HomecomingBattle::FPlacedShip& P : Placed)
	{
		const FSimShip* Sim = World.FindShip(P.Id);
		const FSimShipSpec& Spec = *Table.FindShip(P.ShipId);
		FShipVisual& V = Ships.Add(P.Id);
		V.Team = P.Team;
		V.ShipId = P.ShipId;
		V.PrevPos = V.CurrPos = SimToWorld(Sim->Position);
		V.PrevRot = V.CurrRot = ForwardToQuat(Sim->Forward);
		const FShipModel* Model = nullptr;
		if (UProceduralMeshComponent* Pmc = CreateShipModel(P.ShipId, Spec, P.Team, Model))
		{
			// 暫代模型：依外觀資料組成的船首、船身段、引擎與武器（長、寬、高 = 外觀 Excel）
			V.Mesh = Pmc;
			V.LengthCm = Art.FindShip(P.ShipId)->Length * 100.0 * VisualScale;
			CreateTurrets(V, *Model);
		}
		else
		{
			// 退路：依視覺長度縮放的圓錐（尖端 = 船頭）
			UStaticMeshComponent* Mesh = MakeMeshPart(Cone, TeamMaterials[P.Team]);
			const double LengthM = VisualLengths.FindRef(P.ShipId) * VisualScale; // 圓錐高 100 公分 → 縮放 = 公尺數
			Mesh->SetWorldScale3D(FVector(LengthM * 0.45, LengthM * 0.45, LengthM));
			V.Mesh = Mesh;
			V.MeshRotOffset = ConeToForward;
			V.LengthCm = LengthM * 100.0;
		}
		// 損傷表現：每艘船自己的船殼材質（燒焦變暗）、船殼外框、冒煙起火的位置
		if (UMeshComponent* MeshComp = Cast<UMeshComponent>(V.Mesh))
		{
			V.HullMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
			V.HullMaterial->SetVectorParameterValue(TEXT("Color"), TeamColors[P.Team]);
			MeshComp->SetMaterial(0, V.HullMaterial);
			const FBoxSphereBounds B = MeshComp->CalcBounds(FTransform(V.MeshRotOffset, FVector::ZeroVector, MeshComp->GetRelativeScale3D()));
			V.HullCenter = B.Origin;
			V.HullExtent = B.BoxExtent.ComponentMax(FVector(50.f));
		}
		SetupDamagePoints(P.Id, V);
		Standoff.Add(P.Id, HomecomingBattle::PlaceholderStandoff(Spec, Table, Setup.bCloseToMinRange));
	}
	UpdateVisuals(1.f);
	SetupTactics();
	UE_LOG(LogHomecomingBattle, Display, TEXT("戰場：A = %s，B = %s，距離 %d 公尺"),
		*HomecomingBattle::FleetToString(Setup.FleetA), *HomecomingBattle::FleetToString(Setup.FleetB), Setup.DistanceM);
	return true;
}

void AHomecomingBattleActor::StepOneTick()
{
	const int64 T = Runner.GetTick();
	if (T % 10 == 0) // 暫定戰術 AI（每 0.5 秒）：只操控 AiTeam（玩家操控另一隊）
	{
		TArray<FSimCommand> Ai;
		HomecomingBattle::PlaceholderAICommands(Runner.GetWorld(), Standoff, AiTeam, Ai);
		// 由編隊戰術接手的船（戰鬥機、轟炸機）不用暫定 AI 的指令
		TSet<int32> Tactical(BomberWing);
		for (const TArray<int32>& Squad : FighterSquads) { Tactical.Append(Squad); }
		Ai.RemoveAll([&Tactical](const FSimCommand& C) { return Tactical.Contains(C.ShipId); });
		TacticalAICommands(Ai);
		for (const FSimCommand& C : Ai)
		{
			Scheduler.Submit(T, C);
		}
	}
	// 本機主機：封存本 tick 的指令包（種子由主機決定、隨指令包廣播）→ 交給自己的 Runner
	Runner.ReceiveTickInput(Scheduler.Seal(T, SimRandom::Mix64(Setup.Seed ^ static_cast<uint64>(T))));
	Runner.TryAdvance();
}

void AHomecomingBattleActor::SetupTactics()
{
	FighterSquads.Reset();
	BomberWing.Reset();
	BomberTargets.Reset();
	bFightersEngaged = bBombersEngaged = false;
	TacticsTeam = AiTeam == 0 ? -1 : 1; // 紅隊由 AI 操控時才用（-AutoBothTeams 時也用在紅隊）
	if (TacticsTeam < 0)
	{
		return;
	}
	TArray<int32> Fighters;
	for (const TPair<int32, FShipVisual>& P : Ships)
	{
		if (P.Value.Team != TacticsTeam) { continue; }
		if (P.Value.ShipId == TEXT("Fighter")) { Fighters.Add(P.Key); }
		else if (P.Value.ShipId == TEXT("Bomber")) { BomberWing.Add(P.Key); }
	}
	Fighters.Sort();
	BomberWing.Sort();
	const int32 NumSquads = FMath::Min(3, Fighters.Num());
	FighterSquads.SetNum(NumSquads);
	for (int32 i = 0; i < Fighters.Num(); ++i)
	{
		FighterSquads[i * NumSquads / Fighters.Num()].Add(Fighters[i]); // 依 Id 平均分成 3 隊（18 台 = 每隊 6 台）
	}
}

namespace
{
	/** 以前進方向 Fwd 建立右、上方向（Fwd 接近垂直時右方向取世界 Y）。 */
	void MakeFrame(const FVector& Fwd, FVector& R, FVector& U)
	{
		R = FVector::CrossProduct(FVector::UpVector, Fwd);
		if (!R.Normalize()) { R = FVector::RightVector; }
		U = FVector::CrossProduct(Fwd, R);
	}

	/** 三角形（第 1 排 1 架、第 2 排 2 架、第 3 排 3 架…）的第 i 個位置：(往前, 往右)，單位 = 間距。 */
	FVector2D TriangleSlot(int32 i)
	{
		int32 Row = 0;
		while ((Row + 1) * (Row + 2) / 2 <= i) { ++Row; }
		const int32 Col = i - Row * (Row + 1) / 2;
		return FVector2D(-Row, Col - Row * 0.5f);
	}

	/** 第 i 個繞行面的法線：傾斜 0°、±50°、±25°、±65° 輪替，方位每次轉 137.5°（各隊／各機的繞行面錯開）。 */
	FVector OrbitAxis(int32 i)
	{
		static const float TiltDeg[] = { 0.f, 50.f, -50.f, 25.f, -25.f, 65.f, -65.f };
		const float Tilt = FMath::DegreesToRadians(TiltDeg[i % UE_ARRAY_COUNT(TiltDeg)]);
		const float Heading = FMath::DegreesToRadians(i * 137.5f);
		return FVector(FMath::Sin(Tilt) * FMath::Cos(Heading), FMath::Sin(Tilt) * FMath::Sin(Heading), FMath::Cos(Tilt));
	}

	/**
	 * 繞行：把 Pos 投影到「過 Center、法線 Axis」的平面上，沿圓周往前轉 ArcCm 的弧長，取半徑 Radius 的點。
	 * 每 0.5 秒重算一次、往前看約 3 秒，船永遠追不到 → 一直保持速度繞圈；離圓較遠時會自然地螺旋切入。
	 */
	FVector OrbitPoint(const FVector& Pos, const FVector& Center, const FVector& Axis, float Radius, float ArcCm)
	{
		FVector Rel = Pos - Center;
		Rel -= Axis * FVector::DotProduct(Rel, Axis);
		if (!Rel.Normalize())
		{
			Rel = FVector::CrossProduct(Axis, FVector::ForwardVector);
			if (!Rel.Normalize()) { Rel = FVector::RightVector; }
		}
		const float Angle = ArcCm / FMath::Max(Radius, 1000.f);
		return Center + Rel.RotateAngleAxisRad(Angle, Axis) * Radius;
	}
}

void AHomecomingBattleActor::TacticalAICommands(TArray<FSimCommand>& Out) const
{
	if (TacticsTeam < 0)
	{
		return;
	}
	const FSimWorld& World = Runner.GetWorld();
	struct FUnit { int32 Id; FVector Pos; float StopCm; float SpeedCm; const FSimShip* Ship; };
	auto Alive = [&](const TArray<int32>& Ids)
	{
		TArray<FUnit> Units;
		for (const int32 Id : Ids)
		{
			const FSimShip* S = World.FindShip(Id);
			if (S && S->Team == TacticsTeam)
			{
				Units.Add({ Id, SimToWorld(S->Position), float(Standoff.FindRef(Id).ToDoubleForDisplay() * 100.0), float(S->MaxSpeed.ToDoubleForDisplay() * 100.0), S });
			}
		}
		return Units;
	};
	auto Centroid = [](const TArray<FUnit>& Units)
	{
		FVector C = FVector::ZeroVector;
		for (const FUnit& U : Units) { C += U.Pos; }
		return C / FMath::Max(Units.Num(), 1);
	};
	TArray<TPair<int32, FVector>> Enemies; // 敵艦 Id → 位置（依 Id 排序）
	for (const FSimShip& O : World.GetShips())
	{
		if (O.Team != TacticsTeam) { Enemies.Add({ O.Id, SimToWorld(O.Position) }); }
	}
	if (Enemies.Num() == 0)
	{
		return;
	}
	auto NearestEnemy = [&Enemies](const FVector& P)
	{
		int32 Best = 0;
		for (int32 i = 1; i < Enemies.Num(); ++i)
		{
			if (FVector::DistSquared(Enemies[i].Value, P) < FVector::DistSquared(Enemies[Best].Value, P)) { Best = i; }
		}
		return Enemies[Best];
	};
	auto Move = [&](int32 Id, const FVector& Dest) { Out.Add(FSimCommand::MoveTo(TacticsTeam, Id, WorldToSimMeters(Dest))); };
	constexpr float EngageMarginCm = 70000.f; // 群體中心離目標 ≤ 停止距離 + 700 公尺 → 進入攻擊階段

	// ── 戰鬥機：3 隊三角形，三隊再排成大三角形 ──
	TArray<TArray<FUnit>> Squads;
	TArray<FUnit> AllFighters;
	for (const TArray<int32>& Ids : FighterSquads)
	{
		Squads.Add(Alive(Ids));
		AllFighters.Append(Squads.Last());
	}
	if (AllFighters.Num() > 0)
	{
		constexpr float SquadSpacing = 10000.f; // 隊內間距 100 公尺
		const float Stop = AllFighters[0].StopCm;
		const float Look = FMath::Max(20000.f, AllFighters[0].SpeedCm * 4.f); // 群體中心往前看約 4 秒的距離
		const FVector GC = Centroid(AllFighters);
		const FVector GT = NearestEnemy(GC).Value;
		const float GDist = FVector::Dist(GC, GT);
		bFightersEngaged |= GDist <= Stop + EngageMarginCm; // 進入攻擊階段後就不再回到接近隊形（繞行時群體中心會飄動）
		const bool bEngage = bFightersEngaged;
		FVector GF = (GT - GC).GetSafeNormal(), GR, GU;
		MakeFrame(GF, GR, GU);
		// 大三角形：第 1 隊在前、第 2／3 隊在後方左右 600 公尺、上下錯開 150 公尺（以存活數加權置中）
		const FVector Offsets[3] = { FVector::ZeroVector, -GF * 35000.f - GR * 60000.f + GU * 15000.f, -GF * 35000.f + GR * 60000.f - GU * 15000.f };
		FVector Mean = FVector::ZeroVector;
		for (int32 k = 0; k < Squads.Num(); ++k) { Mean += Offsets[k] * Squads[k].Num(); }
		Mean /= AllFighters.Num();
		const FVector GroupAnchor = GC + GF * FMath::Min(Look, FMath::Max(0.f, GDist - Stop));
		if (World.GetTick() % 40 == 0)
		{
			double SpeedSum = 0;
			for (const FUnit& U : AllFighters) { SpeedSum += U.Ship->Speed.ToDoubleForDisplay(); }
			UE_LOG(LogHomecomingBattle, Log, TEXT("戰術：戰鬥機 %d 架，中心 (%.0f, %.0f, %.0f) 公尺，距目標 %.0f 公尺（停止 %.0f），平均速率 %.0f m/s，%s"), AllFighters.Num(),
				GC.X / 100.0, GC.Y / 100.0, GC.Z / 100.0, GDist / 100.0, Stop / 100.0, SpeedSum / AllFighters.Num(), bEngage ? TEXT("攻擊階段") : TEXT("接近中"));
		}
		for (int32 k = 0; k < Squads.Num(); ++k)
		{
			const TArray<FUnit>& Sq = Squads[k];
			if (Sq.Num() == 0) { continue; }
			FVector Anchor, F = GF, R = GR;
			if (!bEngage)
			{
				Anchor = GroupAnchor + Offsets[k] - Mean;
			}
			else
			{
				// 攻擊階段：各隊找離自己最近的敵艦，以停止距離為半徑繞著它飛（保持三角形、隊形尖端朝飛行方向）；
				// 三隊的繞行面傾斜不同（水平、±50°），從不同方向立體包圍
				const FVector SC = Centroid(Sq);
				const FVector T = NearestEnemy(SC).Value;
				Anchor = OrbitPoint(SC, T, OrbitAxis(k), Stop, AllFighters[0].SpeedCm * 3.f);
				F = (Anchor - SC).GetSafeNormal();
				FVector U;
				MakeFrame(F, R, U);
			}
			TArray<FVector> Slots;
			FVector SlotMean = FVector::ZeroVector;
			for (int32 j = 0; j < Sq.Num(); ++j)
			{
				const FVector2D S = TriangleSlot(j);
				Slots.Add((F * S.X + R * S.Y) * SquadSpacing);
				SlotMean += Slots.Last();
			}
			SlotMean /= Sq.Num();
			for (int32 j = 0; j < Sq.Num(); ++j) { Move(Sq[j].Id, Anchor + Slots[j] - SlotMean); }
		}
	}

	// ── 轟炸機：散開的立體牆接近，進入攻擊距離後分配不同目標、各自從自己的方向包夾 ──
	const TArray<FUnit> Bombers = Alive(BomberWing);
	if (Bombers.Num() > 0)
	{
		constexpr float WallSpacing = 20000.f; // 牆面間距 200 公尺
		const float Stop = Bombers[0].StopCm;
		const float Look = FMath::Max(20000.f, Bombers[0].SpeedCm * 4.f);
		const FVector BC = Centroid(Bombers);
		const FVector BT = NearestEnemy(BC).Value;
		const float BDist = FVector::Dist(BC, BT);
		bBombersEngaged |= BDist <= Stop + EngageMarginCm;
		if (World.GetTick() % 40 == 0)
		{
			double SpeedSum = 0;
			for (const FUnit& U : Bombers) { SpeedSum += U.Ship->Speed.ToDoubleForDisplay(); }
			UE_LOG(LogHomecomingBattle, Log, TEXT("戰術：轟炸機 %d 架，距目標 %.0f 公尺，平均速率 %.0f m/s，%s"), Bombers.Num(), BDist / 100.0,
				SpeedSum / Bombers.Num(), bBombersEngaged ? TEXT("攻擊階段（繞行）") : TEXT("接近中"));
		}
		if (!bBombersEngaged)
		{
			FVector F = (BT - BC).GetSafeNormal(), R, U;
			MakeFrame(F, R, U);
			const FVector Anchor = BC + F * FMath::Min(Look, BDist - Stop);
			const int32 Cols = FMath::Min(5, Bombers.Num());
			const int32 Rows = (Bombers.Num() + Cols - 1) / Cols;
			for (int32 j = 0; j < Bombers.Num(); ++j)
			{
				const float C = (j % Cols) - (Cols - 1) * 0.5f;
				const float Rw = (j / Cols) - (Rows - 1) * 0.5f;
				Move(Bombers[j].Id, Anchor + (R * C + U * Rw) * WallSpacing);
			}
		}
		else
		{
			// 目標分配（分散火力）：原目標還在就不換；否則挑「已分配轟炸機最少」的敵艦，同數量時挑離自己最近的
			TMap<int32, int32> Load; // 敵艦 Id → 分配到的轟炸機數
			TMap<int32, FVector> EnemyPos;
			for (const TPair<int32, FVector>& E : Enemies) { Load.Add(E.Key, 0); EnemyPos.Add(E.Key, E.Value); }
			for (auto It = BomberTargets.CreateIterator(); It; ++It)
			{
				const bool bBomberAlive = Bombers.ContainsByPredicate([&It](const FUnit& U) { return U.Id == It.Key(); });
				if (!bBomberAlive || !Load.Contains(It.Value())) { It.RemoveCurrent(); }
				else { ++Load[It.Value()]; }
			}
			for (int32 j = 0; j < Bombers.Num(); ++j)
			{
				const FUnit& B = Bombers[j];
				if (!BomberTargets.Contains(B.Id))
				{
					int32 Best = Enemies[0].Key;
					for (const TPair<int32, FVector>& E : Enemies)
					{
						const int32 LE = Load[E.Key], LB = Load[Best];
						if (LE < LB || (LE == LB && FVector::DistSquared(E.Value, B.Pos) < FVector::DistSquared(EnemyPos[Best], B.Pos))) { Best = E.Key; }
					}
					BomberTargets.Add(B.Id, Best);
					++Load[Best];
				}
				const int32 TargetId = BomberTargets[B.Id];
				if (B.Ship->AttackTargetId != TargetId)
				{
					Out.Add(FSimCommand::Attack(TacticsTeam, B.Id, TargetId));
				}
				// 繞著目標飛（每架的繞行面不同），不停在原地
				Move(B.Id, OrbitPoint(B.Pos, EnemyPos[TargetId], OrbitAxis(j + 3), Stop, B.SpeedCm * 3.f));
			}
		}
	}
}

void AHomecomingBattleActor::SnapshotAfterStep()
{
	const FSimWorld& World = Runner.GetWorld();
	for (auto It = Ships.CreateIterator(); It; ++It)
	{
		FShipVisual& V = It.Value();
		const FSimShip* Sim = World.FindShip(It.Key());
		if (!Sim)
		{
			// 擊毀：連環爆炸（含衝擊波圓環）後移除；爆炸帶著船最後一 tick 的速度（PrevPos → CurrPos）
			SpawnShipExplosion(V);
			DestroyShipVisual(V);
			Selection.Remove(It.Key());
			It.RemoveCurrent();
			continue;
		}
		V.PrevPos = V.CurrPos;
		V.PrevRot = V.CurrRot;
		V.CurrPos = SimToWorld(Sim->Position);
		V.CurrRot = ForwardToQuat(Sim->Forward);
		// 損傷：裝甲比例；45% 以下船殼逐漸燒焦變暗（最多 85% 接近焦黑）
		V.ArmorFrac = Sim->MaxArmor.Raw > 0 ? FMath::Clamp(static_cast<float>(Sim->Armor.ToDoubleForDisplay() / Sim->MaxArmor.ToDoubleForDisplay()), 0.f, 1.f) : 1.f;
		if (bDemoDamage && V.Team == PlayerTeam)
		{
			static const float DemoFrac[] = { 0.6f, 0.35f, 0.15f, 0.05f }; // 驗證用：只改顯示，模擬不變
			V.ArmorFrac = FMath::Min(V.ArmorFrac, DemoFrac[(It.Key() - 1) % UE_ARRAY_COUNT(DemoFrac)]);
		}
		// 場景光照偏亮，色調映射會壓縮亮部差異：燒焦要拉得夠深才看得出來（最多 95%，接近焦黑）
		const float Char = FMath::Clamp((0.45f - V.ArmorFrac) / 0.4f, 0.f, 1.f) * 0.95f;
		if (V.HullMaterial && FMath::Abs(Char - V.CharApplied) > 0.02f)
		{
			V.CharApplied = Char;
			V.HullMaterial->SetVectorParameterValue(TEXT("Color"), FMath::Lerp(TeamColors[FMath::Clamp(V.Team, 0, 1)], FLinearColor(0.015f, 0.012f, 0.01f), Char));
		}
	}
	TMap<int32, FVector> Next, NextPrev; // 每 tick 重建（已消失的導彈不再保留）
	for (const FSimProjectile& P : World.GetProjectiles())
	{
		const FVector Pos = SimToWorld(P.Position);
		const FVector* Last = ProjectileCurr.Find(P.Id);
		if (!Last)
		{
			StartLaunch(P);
		}
		UpdateWeave(P, Pos, Last);
		NextPrev.Add(P.Id, Last ? *Last : Pos);
		Next.Add(P.Id, Pos);
	}
	// 導彈消失、或出口過程結束（留一點時間給煙跡記錄點）：移除
	for (auto It = Launches.CreateIterator(); It; ++It)
	{
		if (!Next.Contains(It.Key()) || TrailClock - It.Value().Born > It.Value().Duration + 0.2f)
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = Weaves.CreateIterator(); It; ++It)
	{
		if (!Next.Contains(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
	ProjectilePrev = MoveTemp(NextPrev);
	ProjectileCurr = MoveTemp(Next);
}

void AHomecomingBattleActor::UpdateVisuals(float Alpha)
{
	for (TPair<int32, FShipVisual>& Pair : Ships)
	{
		FShipVisual& V = Pair.Value;
		const FQuat ShipRot = FQuat::Slerp(V.PrevRot, V.CurrRot, Alpha);
		const FVector ShipPos = FMath::Lerp(V.PrevPos, V.CurrPos, Alpha);
		V.RenderPos = ShipPos;
		V.RenderRot = ShipRot;
		V.Mesh->SetWorldLocationAndRotation(ShipPos, ShipRot * V.MeshRotOffset);
		UpdateTurrets(V, ShipPos, ShipRot, LastDeltaSeconds);
	}
	for (UInstancedStaticMeshComponent* Ism : ProjectileMeshes)
	{
		Ism->ClearInstances();
	}
	if (LockLostMesh)
	{
		LockLostMesh->ClearInstances();
	}
	const FSimWorld& World = Runner.GetWorld();
	ProjectileShown.Reset();
	for (const FSimProjectile& P : World.GetProjectiles())
	{
		const FVector* Curr = ProjectileCurr.Find(P.Id);
		const FVector* Prev = ProjectilePrev.Find(P.Id);
		if (!Curr || !ProjectileMeshes.IsValidIndex(P.Team))
		{
			continue;
		}
		bool bVisible = true;
		const FVector Pos = ProjectileRenderPos(P.Id, Prev ? FMath::Lerp(*Prev, *Curr, Alpha) : *Curr, TrailClock, &bVisible);
		if (!bVisible)
		{
			continue; // 還沒出口
		}
		ProjectileShown.Add(P.Id, Pos);
		FLaunchFx* Launch = Launches.Find(P.Id);
		if (Launch && !Launch->bExitFxDone)
		{
			// 垂直發射孔出口：孔口噴出一小團火光＋白煙（外掛發射架只有點火的尾焰）；開局大量齊射時有上限
			Launch->bExitFxDone = true;
			const FShipVisual* Launcher = Ships.Find(Launch->ShipId);
			if (!Launch->bRack && Launcher)
			{
				const float D = Launch->PortDiameterCm;
				const FVector Dir = Launcher->RenderRot.RotateVector(Launch->LocalDir);
				if (FireBlobs.Num() < 300)
				{
					FFireBlobFx& F = AddFireBlob(FVector::ZeroVector, D * 0.9f, TrailClock, 0.3f, FLinearColor(1.f, 0.75f, 0.35f), FLinearColor(0.5f, 0.12f, 0.02f), 0.7f);
					F.FollowShipId = Launch->ShipId;
					F.LocalOffset = Launch->LocalPos + Launch->LocalDir * (D * 0.4f);
					F.StartScale = 0.4f;
				}
				if (SmokePuffs.Num() < MaxSmokePuffs)
				{
					FSmokePuff& S = SmokePuffs.AddDefaulted_GetRef();
					S.Origin = Launcher->RenderPos + Launcher->RenderRot.RotateVector(Launch->LocalPos);
					S.VelocityCmPerSec = (Launcher->CurrPos - Launcher->PrevPos) / static_cast<float>(TickSeconds) + Dir * (D * 1.5f) + FxRandom.VRand() * (D * 0.3f);
					S.Born = TrailClock;
					S.Life = FxRandom.FRandRange(1.f, 1.4f);
					S.StartRadiusCm = D * 0.5f;
					S.EndRadiusCm = D * 1.8f;
					S.Gray = 0.45f;
				}
			}
		}
		const double Size = (P.bTorpedo ? 4.0 : 2.0) * VisualScale; // 球直徑 100 公分 → 縮放 = 公尺數
		UInstancedStaticMeshComponent* Ism = (P.bLockLost && LockLostMesh) ? LockLostMesh.Get() : ProjectileMeshes[P.Team].Get();
		Ism->AddInstance(FTransform(FQuat::Identity, Pos, FVector(Size)), /*bWorldSpace=*/true);
	}
}

void AHomecomingBattleActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	HandleAutoScreenshot(DeltaSeconds);
	if (!bReady)
	{
		return;
	}
	LastDeltaSeconds = bPaused ? 0.f : DeltaSeconds * TimeScale;
	if (!bPaused)
	{
		Accumulator += DeltaSeconds * TimeScale;
		TrailClock += DeltaSeconds * TimeScale;
	}
	int32 Steps = 0;
	while (Accumulator >= TickSeconds && Steps < MaxStepsPerFrame)
	{
		StepOneTick();
		SnapshotAfterStep();
		RecordTrails();
		QueueFireEffects();
		Accumulator -= TickSeconds;
		++Steps;
	}
	if (Steps == MaxStepsPerFrame)
	{
		Accumulator = FMath::Min(Accumulator, TickSeconds);
	}
	const float Alpha = static_cast<float>(Accumulator / TickSeconds);
	if (bDemoExplosion && !bDemoExplosionDone && TrailClock >= DemoExplosionAt)
	{
		bDemoExplosionDone = true;
		RunDemoExplosion();
	}
	StartPendingBeams();
	UpdateVisuals(Alpha);
	UpdateHover();
	DrawEffects(Alpha);
}

void AHomecomingBattleActor::HandleAutoScreenshot(float DeltaSeconds)
{
	if (AutoScreenshotAt < 0.f)
	{
		return;
	}
	Elapsed += DeltaSeconds;
	if (!bScreenshotTaken && Elapsed >= AutoScreenshotAt)
	{
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("Homecoming_Auto.png")));
		FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
		UE_LOG(LogHomecomingBattle, Display, TEXT("自動截圖：%s"), *Path);
		for (const FSimShip& S : Runner.GetWorld().GetShips()) // 驗證用：玩家艦隊的位置與移動目標
		{
			if (S.Team == PlayerTeam)
			{
				UE_LOG(LogHomecomingBattle, Display, TEXT("  船 %d 位置 %s 速度 %.1f 目標 %s"), S.Id, *SimToWorld(S.Position).ToString(),
					S.Speed.ToDoubleForDisplay(), S.bHasMoveTarget ? *SimToWorld(S.MoveTarget).ToString() : TEXT("無"));
			}
		}
		for (const TPair<int32, FShipVisual>& Pair : Ships) // 驗證用：損傷表現的狀態
		{
			if (Pair.Value.Team == PlayerTeam)
			{
				UE_LOG(LogHomecomingBattle, Display, TEXT("  損傷 船 %d %s 裝甲 %.2f 燒焦 %.2f 損傷點 %d"), Pair.Key, *Pair.Value.ShipId,
					Pair.Value.ArmorFrac, Pair.Value.CharApplied, Pair.Value.DamagePoints.Num());
			}
		}
		UE_LOG(LogHomecomingBattle, Display, TEXT("  火球 %d、火花 %d、煙團 %d、火球元件 %d、煙團元件 %d"), FireBlobs.Num(), Sparks.Num(), SmokePuffs.Num(), FirePool.Num(), SmokePool.Num());
		bScreenshotTaken = true;
	}
	else if (bScreenshotTaken && Elapsed >= AutoScreenshotAt + 1.5f)
	{
		FPlatformMisc::RequestExit(false);
	}
}
