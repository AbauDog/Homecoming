# 規格匯出工具（SpecExport）

把 `船艦武器設備規格.xlsx` 匯出成 UE5(虛幻引擎 5) DataTable(資料表) 可直接匯入的 JSON(資料交換格式)。
Excel 仍是唯一的主資料；遊戲只讀匯出的 JSON。

## 使用方式

```
python Tools/SpecExport/spec_export.py            # 驗證後輸出到 Data/Spec/
python Tools/SpecExport/spec_export.py --check    # 只驗證，不寫檔
python -m unittest discover -s Tools/SpecExport/tests   # 執行單元測試
```

需求：Python 3.10 以上、openpyxl。
**Excel 改完要先存檔再匯出**：工具讀的是 Excel 存檔時的計算結果，沒存檔就讀不到新的值。

## 匯出前會檢查什麼

1. **格式**：程式ID 要以英文字母開頭、只含英數字，不可重複或空白；配置標記要合法；必要欄位都要在。
2. **規則一致**：用 `rules.py` 重新計算每艘船的製造資源、護盾、空間、視覺長度、可躍遷，和 Excel 的公式結果逐一比對。

任何一項失敗都不寫檔，並列出是哪一格出錯。所以 **Excel 的公式改了，`rules.py` 也要跟著改**，否則匯出會被擋下來；這樣才能保證遊戲和試算表算出來的值永遠一樣。

## 輸出檔（Data/Spec/）

| 檔案 | 內容 | UE5 Row Struct(列結構) |
|---|---|---|
| Ships.json | 船艦基本屬性（不含衍生值） | `FShipSpecRow` |
| Weapons.json | 武器屬性；`CostFromShip` 不為空時，單價等於該船的製造資源 | `FWeaponSpecRow` |
| Equipment.json | 裝備屬性，含護盾表 | `FEquipmentSpecRow` |
| Loadouts.json | 每艘船的配置（已拆解標記） | `FShipLoadoutRow` |
| Constants.json | 大型艦門檻、視覺比例參數、來源檔雜湊 | 程式直接讀取 |
| Golden.json | 每艘船的衍生值標準答案，給之後的 C++ 單元測試用 | 程式直接讀取 |

`ue5/SpecRowTypes.h` 是對應的 C++ 結構定義。**還沒有在 UE5 專案裡編譯過**，建好專案後要先編譯，並試匯入一次確認欄位對得上。

## 在 Excel 新增項目

1. 在明細頁加一列（武器／裝備）或一欄（船艦），**一定要填「程式ID」**。
2. 在配置表加上對應的列／欄，名稱用公式參照明細頁。
3. 選配要輸入成文字：打 `'+1`（前面加單引號），否則 Excel 會把它轉成數字 1，被當成預設安裝。
4. 存檔，然後執行匯出。

改中文名稱不影響程式；**改程式ID 會讓遊戲資料和存檔對不上**，請不要隨意更動。

## 檔案

| 檔案 | 用途 |
|---|---|
| `notation.py` | 配置標記解析：`N`、`N(M)`、`N(可生產)`、`+N`、`+N(外掛)`、`+N(視主物件)` |
| `reader.py` | 讀取 xlsx，以標題文字定位欄位（版面調整後仍可讀取） |
| `rules.py` | 衍生數值的參考實作，對應 Excel 公式；C++ 移植時以此為準 |
| `spec_export.py` | 命令列入口：驗證後寫出 JSON |
| `tests/` | 單元測試 |
