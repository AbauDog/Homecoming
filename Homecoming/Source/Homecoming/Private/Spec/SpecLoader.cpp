#include "Spec/SpecLoader.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	// 合理範圍上限：超過代表資料錯誤；也確保轉成 Q47.16 定點數時不會溢位。
	constexpr double MaxSaneValue = 1.0e6;

	/** 讀取數值欄位並檢查範圍 [Min, Max)；有問題就記錄錯誤並回傳 false。 */
	bool ReadNumber(const FJsonObject& Obj, const TCHAR* Field, const FString& Context, double Min, double Max, double& Out, TArray<FString>& Errors)
	{
		if (!Obj.TryGetNumberField(Field, Out))
		{
			Errors.Add(FString::Printf(TEXT("%s：缺少數值欄位 %s"), *Context, Field));
			return false;
		}
		if (!(Out >= Min && Out < Max)) // 用 !(...) 寫法，NaN 也會被擋下
		{
			Errors.Add(FString::Printf(TEXT("%s：%s = %g 超出範圍（應為 %g 以上、小於 %g）"), *Context, Field, Out, Min, Max));
			return false;
		}
		return true;
	}

	bool ReadNonNegative(const FJsonObject& Obj, const TCHAR* Field, const FString& Context, double& Out, TArray<FString>& Errors)
	{
		return ReadNumber(Obj, Field, Context, 0.0, MaxSaneValue, Out, Errors);
	}

	/** 讀取非負數值並直接轉成定點數。 */
	bool ReadFix(const FJsonObject& Obj, const TCHAR* Field, const FString& Context, FFix& Out, TArray<FString>& Errors)
	{
		double V = 0;
		if (!ReadNonNegative(Obj, Field, Context, V, Errors)) { return false; }
		Out = FFix::FromDoubleAtLoad(V);
		return true;
	}

	/** 讀取 0～1 的機率並轉成定點數。 */
	bool ReadProbability(const FJsonObject& Obj, const TCHAR* Field, const FString& Context, FFix& Out, TArray<FString>& Errors)
	{
		double V = 0;
		if (!ReadNumber(Obj, Field, Context, 0.0, 1.0 + 1e-9, V, Errors)) { return false; }
		Out = FFix::FromDoubleAtLoad(V);
		return true;
	}

	/** 讀取非負整數。 */
	bool ReadCount(const FJsonObject& Obj, const TCHAR* Field, const FString& Context, int32& Out, TArray<FString>& Errors)
	{
		double V = 0;
		if (!ReadNonNegative(Obj, Field, Context, V, Errors)) { return false; }
		if (V != static_cast<double>(static_cast<int64>(V)))
		{
			Errors.Add(FString::Printf(TEXT("%s：%s = %g 應為整數"), *Context, Field, V));
			return false;
		}
		Out = static_cast<int32>(V);
		return true;
	}

	bool ReadBool(const FJsonObject& Obj, const TCHAR* Field, const FString& Context, bool& Out, TArray<FString>& Errors)
	{
		if (!Obj.TryGetBoolField(Field, Out))
		{
			Errors.Add(FString::Printf(TEXT("%s：缺少布林欄位 %s"), *Context, Field));
			return false;
		}
		return true;
	}

	/**
	 * 逐筆走訪 JSON 陣列：處理「不是 JSON 陣列」「某筆不是物件」「缺少／重複程式ID」，
	 * 其餘交給 Row(物件, 程式ID, 錯誤訊息前綴)。
	 */
	template <typename RowFunc>
	bool ForEachRow(const FString& JsonText, const TCHAR* FileName, const TCHAR* KindName, TArray<FString>& Errors, RowFunc&& Row)
	{
		TArray<TSharedPtr<FJsonValue>> Rows;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		if (!FJsonSerializer::Deserialize(Reader, Rows))
		{
			Errors.Add(FString::Printf(TEXT("%s 不是有效的 JSON 陣列：%s"), FileName, *Reader->GetErrorMessage()));
			return false;
		}
		TSet<FString> SeenIds; // FString 的雜湊不分大小寫：Fighter 與 fighter 也視為重複，避免混淆
		for (int32 i = 0; i < Rows.Num(); ++i)
		{
			const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
			if (!Rows[i].IsValid() || !Rows[i]->TryGetObject(ObjPtr) || !ObjPtr || !ObjPtr->IsValid())
			{
				Errors.Add(FString::Printf(TEXT("%s 第 %d 筆不是物件"), FileName, i + 1));
				continue;
			}
			FString Id;
			if (!(*ObjPtr)->TryGetStringField(TEXT("Name"), Id) || Id.IsEmpty())
			{
				Errors.Add(FString::Printf(TEXT("%s 第 %d 筆缺少程式ID（Name）"), FileName, i + 1));
				continue;
			}
			const FString Context = FString::Printf(TEXT("%s %s"), KindName, *Id);
			if (SeenIds.Contains(Id))
			{
				Errors.Add(FString::Printf(TEXT("%s：程式ID重複"), *Context));
				continue;
			}
			SeenIds.Add(Id);
			Row(**ObjPtr, Id, Context);
		}
		return true;
	}

	bool ParseWeapons(const FString& JsonText, TArray<FSimWeaponSpec>& Out, TArray<FString>& Errors)
	{
		return ForEachRow(JsonText, TEXT("Weapons.json"), TEXT("武器"), Errors, [&](const FJsonObject& Obj, const FString& Id, const FString& Ctx)
		{
			FSimWeaponSpec W;
			W.Id = Id;
			if (!Obj.TryGetStringField(TEXT("DisplayName"), W.DisplayName) || W.DisplayName.IsEmpty())
			{
				W.DisplayName = Id; // 顯示名稱可省略（測試資料）
			}
			bool bOk = true;
			FString Ammo;
			if (!Obj.TryGetStringField(TEXT("AmmoType"), Ammo)) { Errors.Add(Ctx + TEXT("：缺少 AmmoType")); bOk = false; }
			else if (Ammo == TEXT("Energy")) { W.AmmoType = ESimAmmoType::Energy; }
			else if (Ammo == TEXT("Kinetic")) { W.AmmoType = ESimAmmoType::Kinetic; }
			else if (Ammo == TEXT("Unit")) { W.AmmoType = ESimAmmoType::Unit; }
			else { Errors.Add(FString::Printf(TEXT("%s：AmmoType = %s 不是 Energy／Kinetic／Unit"), *Ctx, *Ammo)); bOk = false; }

			FString Category;
			if (!Obj.TryGetStringField(TEXT("Category"), Category)) { Errors.Add(Ctx + TEXT("：缺少 Category（Excel 武器明細「類別」）")); bOk = false; }
			else if (Category == TEXT("DirectFire")) { W.Category = ESimWeaponCategory::DirectFire; }
			else if (Category == TEXT("HomingMissile")) { W.Category = ESimWeaponCategory::HomingMissile; }
			else if (Category == TEXT("AntiShipMissile")) { W.Category = ESimWeaponCategory::AntiShipMissile; }
			else if (Category == TEXT("Torpedo")) { W.Category = ESimWeaponCategory::Torpedo; }
			else if (Category == TEXT("PointDefense")) { W.Category = ESimWeaponCategory::PointDefense; }
			else if (Category == TEXT("AreaControl")) { W.Category = ESimWeaponCategory::AreaControl; }
			else if (Category == TEXT("Unit")) { W.Category = ESimWeaponCategory::Unit; }
			else { Errors.Add(FString::Printf(TEXT("%s：未知的武器類別 Category = %s"), *Ctx, *Category)); bOk = false; }
			bOk &= ReadFix(Obj, TEXT("HitPoints"), Ctx, W.HitPoints, Errors);

			FString Effect;
			Obj.TryGetStringField(TEXT("SpecialEffect"), Effect);
			if (Effect.IsEmpty()) { W.Effect = ESimWeaponEffect::None; }
			else if (Effect.StartsWith(TEXT("癱瘓"))) { W.Effect = ESimWeaponEffect::Disable; }
			else { Errors.Add(FString::Printf(TEXT("%s：未知的特殊效果「%s」（模擬尚未支援；請在 SpecLoader 加入對應）"), *Ctx, *Effect)); bOk = false; }

			FFix Cooldown, EffectDuration, Immunity;
			bOk &= ReadFix(Obj, TEXT("EffectDurationSec"), Ctx, EffectDuration, Errors);
			bOk &= ReadFix(Obj, TEXT("LargeShipDurationMultiplier"), Ctx, W.LargeShipDurationMultiplier, Errors);
			bOk &= ReadFix(Obj, TEXT("ImmunityAfterSec"), Ctx, Immunity, Errors);
			W.EffectDurationTicks = SimSpecUtil::SecondsToTicks(EffectDuration);
			W.ImmunityAfterTicks = SimSpecUtil::SecondsToTicks(Immunity);
			bOk &= ReadFix(Obj, TEXT("Damage"), Ctx, W.Damage, Errors);
			bOk &= ReadFix(Obj, TEXT("DamageRadius"), Ctx, W.DamageRadius, Errors);
			bOk &= ReadFix(Obj, TEXT("Range"), Ctx, W.Range, Errors);
			bOk &= ReadFix(Obj, TEXT("ProjectileSpeed"), Ctx, W.ProjectileSpeed, Errors);
			bOk &= ReadFix(Obj, TEXT("CooldownSec"), Ctx, Cooldown, Errors);
			bOk &= ReadBool(Obj, TEXT("bInterceptable"), Ctx, W.bInterceptable, Errors);
			bOk &= ReadFix(Obj, TEXT("LargeShipMultiplier"), Ctx, W.LargeShipMultiplier, Errors);
			bOk &= ReadFix(Obj, TEXT("ShieldMultiplier"), Ctx, W.ShieldMultiplier, Errors);
			bOk &= ReadFix(Obj, TEXT("ArmorMultiplier"), Ctx, W.ArmorMultiplier, Errors);
			bOk &= ReadProbability(Obj, TEXT("PDHitChanceVsMissile"), Ctx, W.PDHitChanceVsMissile, Errors);
			bOk &= ReadProbability(Obj, TEXT("PDHitChanceVsTorpedo"), Ctx, W.PDHitChanceVsTorpedo, Errors);
			if (bOk)
			{
				// 可被點防攔截 ⇔ 導彈／魚雷，且必須有耐久（否則一發射就被當成已擊毀）
				const bool bProjectileCategory = W.Category == ESimWeaponCategory::HomingMissile
					|| W.Category == ESimWeaponCategory::AntiShipMissile || W.Category == ESimWeaponCategory::Torpedo;
				if (W.bInterceptable != bProjectileCategory)
				{
					Errors.Add(FString::Printf(TEXT("%s：「可被點防攔截」與類別 %s 不一致（只有導彈／魚雷可被攔截）"), *Ctx, *Category));
					bOk = false;
				}
				else if (W.bInterceptable && W.HitPoints.Raw <= 0)
				{
					Errors.Add(FString::Printf(TEXT("%s：可被點防攔截的武器「耐久」必須 > 0"), *Ctx));
					bOk = false;
				}
			}
			if (bOk)
			{
				W.CooldownTicks = FMath::Max(1, SimSpecUtil::SecondsToTicks(Cooldown));
				Out.Add(W);
			}
		});
	}

	bool ParseEquipment(const FString& JsonText, TArray<FSimEquipmentSpec>& Out, TArray<FString>& Errors)
	{
		return ForEachRow(JsonText, TEXT("Equipment.json"), TEXT("裝備"), Errors, [&](const FJsonObject& Obj, const FString& Id, const FString& Ctx)
		{
			FSimEquipmentSpec E;
			E.Id = Id;
			FFix Delay, Cooldown, Duration;
			bool bOk = ReadFix(Obj, TEXT("ShieldCapacity"), Ctx, E.ShieldCapacity, Errors);
			bOk &= ReadFix(Obj, TEXT("ShieldRegenPerSec"), Ctx, E.ShieldRegenPerSec, Errors);
			bOk &= ReadFix(Obj, TEXT("ShieldRegenDelaySec"), Ctx, Delay, Errors);
			bOk &= ReadFix(Obj, TEXT("EffectValue"), Ctx, E.EffectValue, Errors);
			bOk &= ReadFix(Obj, TEXT("EffectRange"), Ctx, E.EffectRange, Errors);
			bOk &= ReadFix(Obj, TEXT("CooldownSec"), Ctx, Cooldown, Errors);
			bOk &= ReadFix(Obj, TEXT("EffectDurationSec"), Ctx, Duration, Errors);

			// 效果類型（Excel「效果類型」）：戰鬥用到的三種對應到模擬；其他（護盾另外處理、感應器、推進…）目前不影響戰鬥
			FString EffectType;
			if (!Obj.TryGetStringField(TEXT("EffectType"), EffectType)) { Errors.Add(Ctx + TEXT("：缺少 EffectType")); bOk = false; }
			else if (EffectType == TEXT("導彈規避")) { E.Effect = ESimEquipmentEffect::Decoy; }
			else if (EffectType == TEXT("牽引")) { E.Effect = ESimEquipmentEffect::Tractor; }
			else if (EffectType == TEXT("電子干擾")) { E.Effect = ESimEquipmentEffect::Jammer; }
			if (bOk)
			{
				const bool bProbability = E.EffectValue <= FFix::One();
				switch (E.Effect)
				{
				case ESimEquipmentEffect::Decoy:
					if (!bProbability || Duration.Raw <= 0) { Errors.Add(Ctx + TEXT("：誘餌的效果值應為 0～1 的機率、效果持續應 > 0")); bOk = false; }
					break;
				case ESimEquipmentEffect::Tractor:
					if (E.EffectRange.Raw <= 0 || E.EffectValue.Raw <= 0) { Errors.Add(Ctx + TEXT("：牽引光束的效果範圍（射程）與效果值（可拖行船體體積）應 > 0")); bOk = false; }
					break;
				case ESimEquipmentEffect::Jammer:
					if (E.EffectRange.Raw <= 0 || !bProbability) { Errors.Add(Ctx + TEXT("：干擾器的效果範圍（半徑）應 > 0、效果值應為 0～1 的機率")); bOk = false; }
					break;
				case ESimEquipmentEffect::None:
					break;
				}
			}
			if (bOk)
			{
				E.ShieldRegenDelayTicks = SimSpecUtil::SecondsToTicks(Delay);
				E.CooldownTicks = SimSpecUtil::SecondsToTicks(Cooldown);
				E.EffectDurationTicks = SimSpecUtil::SecondsToTicks(Duration);
				Out.Add(E);
			}
		});
	}

	bool ParseConstants(const FString& JsonText, FSimSpecTable& Table, TArray<FString>& Errors)
	{
		TSharedPtr<FJsonObject> Obj;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonText), Obj) || !Obj.IsValid())
		{
			Errors.Add(TEXT("Constants.json 不是有效的 JSON 物件"));
			return false;
		}
		bool bOk = ReadFix(*Obj, TEXT("LargeShipThreshold"), TEXT("Constants.json"), Table.LargeShipThreshold, Errors);
		bOk &= ReadFix(*Obj, TEXT("TractorTowSpeedMultiplier"), TEXT("Constants.json"), Table.TractorTowSpeedMultiplier, Errors);
		bOk &= ReadFix(*Obj, TEXT("TractorOverweightSpeedMultiplier"), TEXT("Constants.json"), Table.TractorOverweightSpeedMultiplier, Errors);
		return bOk;
	}

	/** 依武器類型與配置標記決定總彈藥。 */
	int32 AmmoCapacityFor(ESimAmmoType Ammo, int32 Count, int32 Stock, bool bExternal, bool bPerParent, bool bProducible)
	{
		if (Ammo == ESimAmmoType::Energy || bProducible) { return SimUnlimitedAmmo; }
		if (Ammo == ESimAmmoType::Unit) { return Count + Stock; }   // 可部署的單位數（例：防禦衛星 +2）
		if (Stock > 0) { return Count + Stock; }                     // N(M)：發射單元已裝填 N ＋ 庫存 M
		if (bExternal || bPerParent) { return Count; }               // 一次性掛架：每個 1 發
		return SimUnlimitedAmmo; // 沒有庫存資料的實體武器（例：點防 DD）：暫定無限（未決事項）
	}

	/** 讀取 Loadouts.json，填入每艘船的武器、裝備並計算護盾。Table 的船艦、武器、裝備須已載入。 */
	bool ApplyLoadouts(const FString& JsonText, FSimSpecTable& Table, TArray<FString>& Errors)
	{
		return ForEachRow(JsonText, TEXT("Loadouts.json"), TEXT("配置"), Errors, [&](const FJsonObject& Obj, const FString& ShipId, const FString& Ctx)
		{
			FSimShipSpec* Ship = Table.Ships.FindByPredicate([&ShipId](const FSimShipSpec& S) { return S.Id.Equals(ShipId, ESearchCase::CaseSensitive); });
			if (!Ship)
			{
				Errors.Add(FString::Printf(TEXT("%s：Ships.json 沒有這艘船"), *Ctx));
				return;
			}
			const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
			if (!Obj.TryGetArrayField(TEXT("Entries"), Entries))
			{
				Errors.Add(Ctx + TEXT("：缺少 Entries 陣列"));
				return;
			}
			for (int32 i = 0; i < Entries->Num(); ++i)
			{
				const TSharedPtr<FJsonObject>* EntryPtr = nullptr;
				const FString ECtx = FString::Printf(TEXT("%s 第 %d 項"), *Ctx, i + 1);
				if (!(*Entries)[i].IsValid() || !(*Entries)[i]->TryGetObject(EntryPtr) || !EntryPtr || !EntryPtr->IsValid())
				{
					Errors.Add(ECtx + TEXT("不是物件"));
					continue;
				}
				const FJsonObject& E = **EntryPtr;
				FString ItemType, ItemId;
				int32 Count = 0, Stock = 0;
				bool bOptional = false, bExternal = false, bProducible = false, bPerParent = false;
				bool bOk = true;
				if (!E.TryGetStringField(TEXT("ItemType"), ItemType)) { Errors.Add(ECtx + TEXT("：缺少 ItemType")); bOk = false; }
				if (!E.TryGetStringField(TEXT("ItemId"), ItemId)) { Errors.Add(ECtx + TEXT("：缺少 ItemId")); bOk = false; }
				bOk &= ReadCount(E, TEXT("Count"), ECtx, Count, Errors);
				bOk &= ReadCount(E, TEXT("Stock"), ECtx, Stock, Errors);
				bOk &= ReadBool(E, TEXT("bOptional"), ECtx, bOptional, Errors);
				bOk &= ReadBool(E, TEXT("bExternal"), ECtx, bExternal, Errors);
				bOk &= ReadBool(E, TEXT("bProducible"), ECtx, bProducible, Errors);
				bOk &= ReadBool(E, TEXT("bPerParent"), ECtx, bPerParent, Errors);
				if (!bOk) { continue; }

				if (ItemType == TEXT("Weapon"))
				{
					const int32 Index = Table.FindWeaponIndex(ItemId);
					if (Index == INDEX_NONE) { Errors.Add(FString::Printf(TEXT("%s：Weapons.json 沒有武器 %s"), *ECtx, *ItemId)); continue; }
					FSimWeaponMount& M = Ship->Weapons.AddDefaulted_GetRef();
					M.WeaponIndex = Index;
					M.Count = Count;
					M.AmmoCapacity = AmmoCapacityFor(Table.Weapons[Index].AmmoType, Count, Stock, bExternal, bPerParent, bProducible);
					M.bOptional = bOptional;
					M.bExternal = bExternal;
				}
				else if (ItemType == TEXT("Equipment"))
				{
					const int32 Index = Table.FindEquipmentIndex(ItemId);
					if (Index == INDEX_NONE) { Errors.Add(FString::Printf(TEXT("%s：Equipment.json 沒有裝備 %s"), *ECtx, *ItemId)); continue; }
					const FSimEquipmentSpec& Eq = Table.Equipment[Index];
					const int32 Quantity = Count + Stock; // 與 rules.py 的 cost_quantity 相同
					FSimEquipmentMount& M = Ship->Equipment.AddDefaulted_GetRef();
					M.EquipmentIndex = Index;
					M.Count = Quantity;
					M.bOptional = bOptional;
					// 護盾 = Σ 數量 × 每件數值（與 rules.py shield() 相同；選配以上限計）
					Ship->ShieldMax += FFix::FromInt(Quantity) * Eq.ShieldCapacity;
					Ship->ShieldRegenPerSec += FFix::FromInt(Quantity) * Eq.ShieldRegenPerSec;
					if (Eq.ShieldCapacity.Raw > 0 && Quantity > 0)
					{
						Ship->ShieldRegenDelayTicks = FMath::Max(Ship->ShieldRegenDelayTicks, Eq.ShieldRegenDelayTicks);
					}
				}
				else
				{
					Errors.Add(FString::Printf(TEXT("%s：ItemType = %s 不是 Weapon／Equipment"), *ECtx, *ItemType));
				}
			}
		});
	}

	bool LoadText(const FString& Dir, const TCHAR* FileName, FString& Out, TArray<FString>& Errors)
	{
		const FString Path = FPaths::Combine(Dir, FileName);
		if (!FFileHelper::LoadFileToString(Out, *Path))
		{
			Errors.Add(FString::Printf(TEXT("讀不到 %s（請先執行 python Tools/SpecExport/spec_export.py 匯出）"), *Path));
			return false;
		}
		return true;
	}
}

FString HomecomingSpec::DefaultSpecDir()
{
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("../Data/Spec")));
}

bool HomecomingSpec::ParseShipSpecs(const FString& JsonText, TArray<FSimShipSpec>& OutShips, TArray<FString>& OutErrors)
{
	OutShips.Reset();
	const int32 ErrorsBefore = OutErrors.Num();
	ForEachRow(JsonText, TEXT("Ships.json"), TEXT("船艦"), OutErrors, [&](const FJsonObject& Obj, const FString& Id, const FString& Ctx)
	{
		FSimShipSpec Spec;
		Spec.Id = Id;
		// 用 &= 而不是 &&：每個欄位都檢查，一次列出所有錯誤
		bool bOk = ReadFix(Obj, TEXT("Speed"), Ctx, Spec.MaxSpeed, OutErrors);
		bOk &= ReadFix(Obj, TEXT("Acceleration"), Ctx, Spec.MaxAccel, OutErrors);
		bOk &= ReadFix(Obj, TEXT("TurnRateDegPerSec"), Ctx, Spec.TurnRateDegPerSec, OutErrors);
		bOk &= ReadFix(Obj, TEXT("Space"), Ctx, Spec.Space, OutErrors);
		bOk &= ReadFix(Obj, TEXT("HullVolume"), Ctx, Spec.HullVolume, OutErrors);
		bOk &= ReadFix(Obj, TEXT("Armor"), Ctx, Spec.Armor, OutErrors);
		if (bOk)
		{
			OutShips.Add(Spec);
		}
	});
	if (OutErrors.Num() != ErrorsBefore)
	{
		OutShips.Reset(); // 有任何錯誤就不交出部分資料，避免模擬用到不完整的規格
		return false;
	}
	return true;
}

bool HomecomingSpec::ParseSpecTable(const FSpecJsonTexts& Texts, FSimSpecTable& OutTable, TArray<FString>& OutErrors)
{
	OutTable = FSimSpecTable();
	const int32 ErrorsBefore = OutErrors.Num();

	ParseShipSpecs(Texts.Ships, OutTable.Ships, OutErrors);
	ParseWeapons(Texts.Weapons, OutTable.Weapons, OutErrors);
	ParseEquipment(Texts.Equipment, OutTable.Equipment, OutErrors);
	ParseConstants(Texts.Constants, OutTable, OutErrors);
	if (OutErrors.Num() == ErrorsBefore) // 基本資料都正確才組合配置，避免一個錯誤連帶產生一堆「找不到」
	{
		ApplyLoadouts(Texts.Loadouts, OutTable, OutErrors);
		for (FSimShipSpec& Ship : OutTable.Ships)
		{
			Ship.bLargeShip = Ship.Space >= OutTable.LargeShipThreshold;
		}
	}

	if (OutErrors.Num() != ErrorsBefore)
	{
		OutTable = FSimSpecTable();
		return false;
	}
	return true;
}

bool HomecomingSpec::LoadSpecTable(const FString& SpecDir, FSimSpecTable& OutTable, TArray<FString>& OutErrors)
{
	OutTable = FSimSpecTable();
	FSpecJsonTexts Texts;
	bool bOk = LoadText(SpecDir, TEXT("Ships.json"), Texts.Ships, OutErrors);
	bOk &= LoadText(SpecDir, TEXT("Weapons.json"), Texts.Weapons, OutErrors);
	bOk &= LoadText(SpecDir, TEXT("Equipment.json"), Texts.Equipment, OutErrors);
	bOk &= LoadText(SpecDir, TEXT("Loadouts.json"), Texts.Loadouts, OutErrors);
	bOk &= LoadText(SpecDir, TEXT("Constants.json"), Texts.Constants, OutErrors);
	return bOk && ParseSpecTable(Texts, OutTable, OutErrors);
}
