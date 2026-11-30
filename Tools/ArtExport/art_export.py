"""把 模組化艦船架構.xlsx（外觀與組裝資料）匯出成 Data/Art/ShipArt.json，給 UE 畫面層組裝暫代模型用。

用法：
    python Tools/ArtExport/art_export.py            # 驗證後輸出 Data/Art/ShipArt.json
    python Tools/ArtExport/art_export.py --check    # 只驗證，不寫檔

讀的是 Excel 存檔時的計算結果（公式欄）；Excel 改完要先存檔再匯出。
欄位以表頭文字對應（換行後面的說明不算），使用者調整欄位順序也能讀。
"""
from __future__ import annotations

import argparse
import hashlib
import json
import sys
import warnings
from pathlib import Path

import openpyxl

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "模組化艦船架構.xlsx"
OUT_DIR = ROOT / "Data" / "Art"
EXPORTER_VERSION = 1

SIZES = ("小", "中", "大")
MOUNTS = ("砲塔", "發射艙", "發射架")


class ExportError(Exception):
    pass


def _key(text) -> str:
    """表頭文字：只取第一行、去空白。"""
    return str(text).split("\n")[0].strip() if text is not None else ""


class Sheet:
    """以表頭文字讀取一張工作表。header_hint：表頭列一定有的文字（用來找表頭列）。"""

    def __init__(self, wb, name: str, header_hint: str):
        if name not in wb.sheetnames:
            raise ExportError(f"找不到工作表「{name}」")
        self.ws = wb[name]
        self.name = name
        for r in range(1, 6):
            keys = [_key(c.value) for c in self.ws[r]]
            if header_hint in keys:
                self.header_row = r
                self.cols = {k: i for i, k in enumerate(keys) if k}
                return
        raise ExportError(f"「{name}」前 5 列找不到表頭「{header_hint}」")

    def rows(self):
        for r in range(self.header_row + 1, self.ws.max_row + 1):
            values = [c.value for c in self.ws[r]]
            if all(v in (None, "") for v in values):
                continue
            yield r, values

    def get(self, values, header: str, required=True):
        if header not in self.cols:
            if required:
                raise ExportError(f"「{self.name}」沒有欄位「{header}」")
            return None
        i = self.cols[header]
        return values[i] if i < len(values) else None


def _num(sheet: Sheet, r: int, header: str, value, allow_empty=False):
    if value in (None, ""):
        if allow_empty:
            return None
        raise ExportError(f"{sheet.name} 第 {r} 列「{header}」是空的（Excel 存檔了嗎？）")
    if isinstance(value, str):
        text = value.strip()
        if text in ("找不到", "未定義") or text.startswith("#"):
            raise ExportError(f"{sheet.name} 第 {r} 列「{header}」= {text}")
        try:
            return float(text)
        except ValueError:
            raise ExportError(f"{sheet.name} 第 {r} 列「{header}」不是數字：{text}") from None
    return float(value)


def _text(value) -> str:
    return "" if value is None else str(value).strip()


def _embed(text: str) -> float:
    """嵌入船身：'1/2' → 0.5；全部內建 → 1；外掛或未定 → 0。"""
    text = text.strip()
    if "/" in text:
        a, b = text.split("/", 1)
        try:
            return float(a) / float(b)
        except (ValueError, ZeroDivisionError):
            raise ExportError(f"嵌入船身「{text}」無法解讀") from None
    if text.startswith("全部"):
        return 1.0
    return 0.0


def export(source: Path = SOURCE) -> dict:
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")  # 資料驗證延伸格式不支援的警告（只讀不存，不影響）
        wb = openpyxl.load_workbook(source, data_only=True)

    # ---------- 部件庫
    parts = {}
    ps = Sheet(wb, "部件庫", "部件ID")
    for r, v in ps.rows():
        pid = _text(ps.get(v, "部件ID"))
        if not pid:
            continue
        parts[pid] = {
            "Id": pid,
            "Category": _text(ps.get(v, "類別")),
            "Length": _num(ps, r, "長度", ps.get(v, "長度(m)"), allow_empty=True),
        }

    # ---------- 船艦外觀（寬、高、建造方式）
    looks = {}
    ls = Sheet(wb, "船艦外觀", "程式ID")
    for r, v in ls.rows():
        sid = _text(ls.get(v, "程式ID"))
        if not sid:
            continue
        looks[sid] = {
            "Width": _num(ls, r, "採用寬", ls.get(v, "採用寬(m)")),
            "Height": _num(ls, r, "採用高", ls.get(v, "採用高(m)")),
            "Build": _text(ls.get(v, "建造方式")),
            "Description": _text(ls.get(v, "船隻形狀描述", required=False)),
        }

    # ---------- 艦船組裝表
    ships = []
    asm = Sheet(wb, "艦船組裝表", "程式ID")
    for r, v in asm.rows():
        sid = _text(asm.get(v, "程式ID"))
        if not sid:
            continue
        if sid not in looks:
            raise ExportError(f"艦船組裝表的 {sid} 在「船艦外觀」沒有對應列")
        target = _num(asm, r, "目標長度", asm.get(v, "目標長度(m)"))
        assembled = _num(asm, r, "組裝後長度", asm.get(v, "組裝後長度(m)"), allow_empty=True)
        segment = _text(asm.get(v, "船身段部件"))
        bow, engine = _text(asm.get(v, "船首部件")), _text(asm.get(v, "引擎部件"))
        for pid in (bow, engine, segment):
            if pid and pid not in parts:
                raise ExportError(f"艦船組裝表 第 {r} 列：部件庫沒有「{pid}」")
        ship = {
            "Id": sid,
            "Faction": _text(asm.get(v, "陣營")),
            "Skeleton": _text(asm.get(v, "骨架模板")),
            "Length": target,
            "AssembledLength": assembled if assembled is not None else target,
            "Width": looks[sid]["Width"],
            "Height": looks[sid]["Height"],
            "Bow": bow,
            "BowLength": _num(asm, r, "船首長", asm.get(v, "船首長(m)"), allow_empty=True) or 0.0,
            "Engine": engine,
            "EngineLength": _num(asm, r, "引擎長", asm.get(v, "引擎長(m)"), allow_empty=True) or 0.0,
            "Segment": segment,
            "SegmentLength": _num(asm, r, "段長", asm.get(v, "段長(m)"), allow_empty=True) or 0.0,
            "SegmentCount": int(_num(asm, r, "船身段數", asm.get(v, "船身段數"), allow_empty=True) or 0),
            "Build": looks[sid]["Build"],
            "Description": looks[sid]["Description"],
        }
        if ship["Width"] <= 0 or ship["Height"] <= 0 or ship["Length"] <= 0:
            raise ExportError(f"{sid} 的長、寬、高要大於 0")
        ships.append(ship)
    ship_ids = {s["Id"] for s in ships}

    # ---------- 武器外觀
    weapon_art = []
    keys = set()
    wa = Sheet(wb, "武器外觀", "武器ID")
    for r, v in wa.rows():
        wid = _text(wa.get(v, "武器ID"))
        mount = _text(wa.get(v, "安裝方式"))
        if not wid or mount not in MOUNTS:
            continue  # 參數列（例：每個外掛發射架承載數）
        shape = _text(wa.get(v, "外形"))
        size = _text(wa.get(v, "尺寸級"))
        if not size:  # 外掛發射架：尺寸寫在外形裡（例：小圓柱形）
            size = next((s for s in SIZES if shape.startswith(s)), "")
        if size and size not in SIZES:
            raise ExportError(f"武器外觀 第 {r} 列：尺寸級「{size}」要是 小／中／大")
        key = f"{wid}|{mount}"
        if key in keys:
            raise ExportError(f"武器外觀 第 {r} 列：{key} 重複")
        keys.add(key)
        weapon_art.append({
            "Weapon": wid,
            "Mount": mount,
            "Part": _text(wa.get(v, "對應部件")),
            "Shape": shape,
            "Size": size,
            "Embed": _embed(_text(wa.get(v, "嵌入船身"))),
            "Visible": _text(wa.get(v, "可見部分")),
            "Description": _text(wa.get(v, "武器形狀描述")),
        })

    # ---------- 砲塔換算（每艘船每種武器要畫幾座）
    mounts = []
    tc = Sheet(wb, "砲塔換算", "程式ID")
    for r, v in tc.rows():
        sid = _text(tc.get(v, "程式ID"))
        if not sid:
            continue
        if sid not in ship_ids:
            raise ExportError(f"砲塔換算 第 {r} 列：艦船組裝表沒有 {sid}")
        wid, mount = _text(tc.get(v, "武器ID")), _text(tc.get(v, "安裝方式"))
        if f"{wid}|{mount}" not in keys:
            raise ExportError(f"砲塔換算 第 {r} 列：武器外觀沒有 {wid}|{mount}（顯示「未定義」）")
        visible = int(_num(tc, r, "視覺數", tc.get(v, "視覺數（座）")))
        racks = int(_num(tc, r, "外掛發射架數", tc.get(v, "外掛發射架數"), allow_empty=True) or 0)
        if visible <= 0 and racks <= 0:
            continue
        mounts.append({"Ship": sid, "Weapon": wid, "Mount": mount, "Visible": visible, "Racks": racks})

    # ---------- 船艦特徵
    features = []
    fs = Sheet(wb, "船艦特徵", "程式ID")
    for r, v in fs.rows():
        sid = _text(fs.get(v, "程式ID"))
        if not sid:
            continue
        if sid not in ship_ids:
            raise ExportError(f"船艦特徵 第 {r} 列：艦船組裝表沒有 {sid}")
        features.append({
            "Ship": sid,
            "Type": _text(fs.get(v, "特徵類型")),
            "Style": _text(fs.get(v, "型式")),
            "Side": _text(fs.get(v, "位置")),
            "Width": _num(fs, r, "寬", fs.get(v, "寬(m)"), allow_empty=True) or 0.0,
            "Height": _num(fs, r, "高", fs.get(v, "高(m)"), allow_empty=True) or 0.0,
            "Count": int(_num(fs, r, "數量", fs.get(v, "數量"), allow_empty=True) or 1),
            "Position": _num(fs, r, "前後位置", fs.get(v, "前後位置(m)"), allow_empty=True),
        })

    return {
        "SourceSha256": hashlib.sha256(source.read_bytes()).hexdigest(),
        "ExporterVersion": EXPORTER_VERSION,
        "Ships": ships,
        "WeaponArt": weapon_art,
        "Mounts": mounts,
        "Features": features,
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="只驗證，不寫檔")
    ap.add_argument("--source", type=Path, default=SOURCE)
    args = ap.parse_args(argv)
    try:
        data = export(args.source)
    except ExportError as e:
        print(f"✘ 匯出失敗：{e}")
        return 1
    print(f"✔ 驗證通過：船艦 {len(data['Ships'])}、武器外觀 {len(data['WeaponArt'])}、"
          f"安裝 {len(data['Mounts'])}、特徵 {len(data['Features'])} 筆")
    if not args.check:
        OUT_DIR.mkdir(parents=True, exist_ok=True)
        out = OUT_DIR / "ShipArt.json"
        out.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
        print(f"  → {out}")
    return 0


if __name__ == "__main__":
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
