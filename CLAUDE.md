# CLAUDE.md — 《歸鄉星圖》(Homecoming) 專案工作規則

> Claude Code 開啟此資料夾時會自動讀取本檔。內容整理自第一台電腦的工作記憶（2026-11-27）。
> 目前進度與未決事項見 [開發進度.md](開發進度.md)；環境安裝見 [安裝軟體目的與說明.md](安裝軟體目的與說明.md)。

## 溝通偏好

- **一律用繁體中文回覆。**
- **英文縮寫後面加中文說明**，格式 `縮寫(中文)`，例：MAT(物資)、AI(人工智慧)、M0(概念驗證里程碑)、UE(虛幻引擎)。適用於回覆、Excel 儲存格與註解、設計文件。武器代號已接在中文名後（如「輕雷射LL」）視為已說明。
- 用語：英文 pipeline 翻成「**流程**」或「**架構**」（依語意），**不用「管線」**。
- 專案是**原創**的 6DOF(六自由度) 太空 RTS(即時戰略)；參考的是類型手感，不複製任何既有作品的艦船造型、名稱或美術。

## 規格 Excel（`船艦武器設備規格.xlsx`）是主資料

- 船艦數值以 Excel 為準；設計文件（GDD／DESIGN／SPEC）之後再同步，**不要主動拿文件去覆蓋 Excel**。
- 使用者會**同時手動修改 Excel**（改版面、加列、改數值、合併儲存格）。修改前：
  1. 確認檔案沒被 Excel 鎖定（`[IO.File]::Open(path,'Open','Read','None')`）。
  2. 記下 hash、**重新讀取版面**（列號常變動，不要沿用舊的列號）。
  3. 在副本上用 Excel COM 修改並驗證（重算、無錯誤值、關鍵結果不變）。
  4. 覆蓋前再確認原檔 hash 沒變；修改前備份。
- Excel COM 技巧：陣列公式用 `.Formula2`；PowerShell 5.1 的 .ps1 要存成 **UTF-8 含 BOM**；選配值寫入時要加單引號 `'+1`，否則 Excel 轉成數字 1（變成預設安裝、不佔空間）。
- 分頁：**配置表**（第一頁：船艦×武器／裝備數量矩陣、空間檢查、標記說明）、**船艦明細**、**武器明細**、**裝備明細**（含護盾表）。**工作表2 是使用者自己的頁，不要動。**
- 每個項目有「程式ID」（船艦明細第 23 列、武器明細 U 欄、裝備明細 K 欄）：新增項目必須填；不要隨意改 ID。

## 規格匯出工具（`Tools/SpecExport/`）

- `python Tools/SpecExport/spec_export.py` → `Data/Spec/*.json`；`--check` 只驗證。
- 匯出前會用 `rules.py` 重算製造資源、護盾、空間、視覺長度、可躍遷並與 Excel 比對。**改了 Excel 公式就要同步改 `rules.py`**，否則匯出失敗（這是刻意的）。
- 測試：`python -m unittest discover -s Tools/SpecExport/tests`。
- 外觀資料：`python Tools/ArtExport/art_export.py`（`模組化艦船架構.xlsx` → `Data/Art/ShipArt.json`），UE 依此組出暫代模型；改了外觀 Excel 要重新匯出。

## UE 5.8 專案（`Homecoming/`）

- 模組 `HomecomingSim`：**確定性模擬核心**（GDD §15.1 lockstep(確定性鎖步)）。
  - 只依賴 `Core`；不得加入 `CoreUObject`／`Engine`／物理。
  - 模擬中**禁止浮點**、引擎時間、`FMath::Rand`；一律用 `FFix`（Q47.16 定點數）與 `FFixVec3`。
  - 狀態只能透過 `FSimCommand` 改變；每 tick 有 `Checksum()`。
- 模組 `Homecoming`：遊戲與表現層（含 `Public/Spec/SpecRowTypes.h`，對應匯出的 JSON）。
- 編譯＋測試（不需要顯示卡）：`Homecoming\RunSimTests.ps1`；只跑測試加 `-NoBuild`。
- 批次對戰模擬器（校準 Excel 數值用，不需要顯示卡）：`Homecoming\RunBattleSim.ps1 -A "Destroyer:2" -B "Escort:4" -Runs 100`；CSV 在 `Homecoming\Saved\BattleSim\`。
- `Homecoming.Sim.Determinism.GoldenChecksum` 的標準答案 `0x637d537f0a313b4f`（2026-12-02 雷射、點防改半球射角、導彈被干擾後重新鎖定（漂飛不耗飛行時間）、發射器齊射改為每 0.4 秒一枚時更新；前一個值 `0x39fd666f5990c34a`，2026-11-29 加入轉向率限制、種子亂數、戰鬥時產生；最早 `0xcebd0cfcecbb4e37`）：**新電腦必須通過**（跨電腦確定性）。只有刻意修改模擬規則或測試腳本時才能更新，並在提交說明註明原因；在一台電腦更新後，另一台 pull 下來也要跑出相同的值。
- 模擬中的角度一律用 `SimAngle.h`（定點數泰勒級數），**禁止 `std::sin`／`FMath::Sin` 等浮點三角函數**。
- 模擬中的亂數一律用 `World.GetRandom()`（`SimRandom.h`），以 `SimRandom::MakeKey(用途, 船艦Id, 第幾次)` 取值；種子只來自指令流（比賽種子＋每 tick 種子）。
- 戰鬥規則集中在 `SimCombat.h`：雷射（LL、HL）與點防 DD 是半球射角，依船身四面（上、下、右、左）各自選目標（`HasHemisphereArc`、`FSimHullFrame`）；導彈被干擾 10 秒後重新鎖定最近的敵艦；導彈／魚雷一次齊射每 0.4 秒射出一枚（`LauncherReleaseIntervalTicks`）；護盾只擋能量武器；實體武器直接打裝甲；**裝甲輔助減免 `ArmorAssistReduction` 目前固定 0（保留位置）**，選定機制時只改這裡。所有船同時開火、之後才套用傷害與移除擊毀的船（Id 小的沒有先手優勢）。
- 武器行為看 Excel「類別」（`ESimWeaponCategory`：導彈／魚雷之分、干擾與誘餌效果），導彈／魚雷耐久看「耐久」；不要再用半徑等數值推斷類別。
- 裝備（干擾器、誘餌、牽引光束）以 Excel「效果類型」文字對應（`SpecLoader`：導彈規避／牽引／電子干擾），每 tick 更新在 `SimEquipment.cpp`；每 tick 順序：指令 → 裝備（牽引、誘餌）→ 移動 → 拖行位移 → 戰鬥。
- 指令緩衝與推進用 `SimLockstep.h`：`FSimCommandScheduler`（主機排序、輸入延遲 2 tick）、`FSimLockstepRunner`（各端收到指令包才推進）。

## Git

- 本檔所在的資料夾就是儲存庫根目錄（第一台電腦是 `E:\abau\AI\Homeworld`；新電腦 clone 下來預設叫 `Homecoming`），推到**公開**的 GitHub `AbauDog/Homecoming`（main）。UE 專案在其中的 `Homecoming/` 子資料夾。
- 每台電腦 clone 後要設定**本儲存庫**的身分（使用者不公開 Gmail）：
  `git config user.name "Abau.lu"`、`git config user.email "211809138+AbauDog@users.noreply.github.com"`
- 只有使用者要求時才提交／推送。提交訊息用繁體中文。
