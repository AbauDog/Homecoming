// 讀取 Tools/SpecExport 匯出的規格 JSON（Data/Spec/*.json），轉成模擬用的定點數規格（FSimSpecTable）。
//
// 分工：JSON 解析與浮點數只出現在遊戲層（本檔）；模擬核心 HomecomingSim 只收到定點數，
// 維持「只依賴 Core、模擬中不碰浮點」的規則（CLAUDE.md、GDD §15.1）。
//
// 所有解析函式在失敗時都回傳 false，並把「所有」問題加到 OutErrors（不會只回報第一個），
// 方便一次修完 Excel；有任何錯誤就不交出部分資料。
#pragma once

#include "CoreMinimal.h"
#include "SimSpec.h"

namespace HomecomingSpec
{
	/** 規格 JSON 的預設資料夾：儲存庫根目錄的 Data/Spec（UE 專案資料夾的上一層）。 */
	HOMECOMING_API FString DefaultSpecDir();

	/** 五個規格檔的內容（方便測試直接給 JSON 字串）。 */
	struct FSpecJsonTexts
	{
		FString Ships;      // Ships.json
		FString Weapons;    // Weapons.json
		FString Equipment;  // Equipment.json
		FString Loadouts;   // Loadouts.json
		FString Constants;  // Constants.json
	};

	/** 只解析 Ships.json（移動與耐久數值；不含配置）。 */
	HOMECOMING_API bool ParseShipSpecs(const FString& JsonText, TArray<FSimShipSpec>& OutShips, TArray<FString>& OutErrors);

	/**
	 * 解析全部規格並組合：船艦 + 武器 + 裝備 + 常數，再依配置表算出每艘船的武器、彈藥、護盾與是否為大型艦。
	 * 彈藥規則：能量武器、(可生產) → 無限；N(M) → N + M；(外掛)／(視主物件) → N 發；
	 * 沒有庫存資料的實體武器（例：點防 DD）→ 暫定無限（開發進度.md 未決事項）。選配 +N 以上限計。
	 */
	HOMECOMING_API bool ParseSpecTable(const FSpecJsonTexts& Texts, FSimSpecTable& OutTable, TArray<FString>& OutErrors);

	/** 從資料夾讀取五個規格檔並呼叫 ParseSpecTable。 */
	HOMECOMING_API bool LoadSpecTable(const FString& SpecDir, FSimSpecTable& OutTable, TArray<FString>& OutErrors);
}
