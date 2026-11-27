"""船艦武器設備規格.xlsx → UE5 DataTable JSON。

用法：
    python spec_export.py                       # 讀預設 xlsx，驗證後輸出到 Data/Spec
    python spec_export.py --check               # 只驗證，不寫檔
    python spec_export.py --xlsx X.xlsx --out D # 自訂路徑

流程：讀取 → 格式檢查（ID、標記、欄位）→ 規則與 Excel 計算結果逐艦比對 → 寫出 JSON。
任何一步失敗都不會寫檔，結束代碼非 0。
"""
from __future__ import annotations

import argparse
import json
import sys
import warnings
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from reader import SpecError, read_spec  # noqa: E402
from rules import derived, verify_against_excel  # noqa: E402

PROJECT_ROOT = HERE.parent.parent
DEFAULT_XLSX = PROJECT_ROOT / "船艦武器設備規格.xlsx"
DEFAULT_OUT = PROJECT_ROOT / "Data" / "Spec"
EXPORTER_VERSION = 1


def _loadout_rows(spec) -> list[dict]:
    rows = []
    for ship in spec.ships:
        entries = [{
            "ItemType": t,
            "ItemId": i,
            "Count": e.count,
            "Stock": e.stock,
            "bOptional": e.optional,
            "bExternal": e.external,
            "bProducible": e.producible,
            "bPerParent": e.per_parent,
            "Raw": e.raw,
        } for t, i, e in spec.loadouts[ship["Name"]]]
        rows.append({"Name": ship["Name"], "Entries": entries})
    return rows


def build_outputs(spec) -> dict[str, object]:
    meta = {"SourceSha256": spec.source_sha256, "ExporterVersion": EXPORTER_VERSION}
    return {
        "Ships.json": spec.ships,
        "Weapons.json": spec.weapons,
        "Equipment.json": spec.equipment,
        "Loadouts.json": _loadout_rows(spec),
        "Constants.json": {**spec.constants, **meta},
        # 給 C++ 單元測試用的標準答案（與 Excel 計算結果一致）
        "Golden.json": {**meta, "Ships": {s["Name"]: derived(spec, s["Name"]) for s in spec.ships}},
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--xlsx", type=Path, default=DEFAULT_XLSX)
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT)
    ap.add_argument("--check", action="store_true", help="只驗證，不寫檔")
    args = ap.parse_args(argv)
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")

    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        try:
            spec = read_spec(args.xlsx)
        except SpecError as e:
            print(f"✘ 規格錯誤：{e}", file=sys.stderr)
            return 2
    for w in caught:
        if "merged" not in str(w.message):
            print(f"⚠ {w.message}", file=sys.stderr)

    problems = verify_against_excel(spec)
    if problems:
        print("✘ 規則與 Excel 計算結果不一致（rules.py 與 Excel 公式需同步）：", file=sys.stderr)
        for p in problems:
            print(f"  - {p}", file=sys.stderr)
        return 3

    n_entries = sum(len(v) for v in spec.loadouts.values())
    print(f"✔ 驗證通過：船艦 {len(spec.ships)}、武器 {len(spec.weapons)}、裝備 {len(spec.equipment)}、配置 {n_entries} 筆；"
          f"{len(spec.ships)} 艘船的衍生數值與 Excel 一致")
    if args.check:
        return 0

    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in build_outputs(spec).items():
        path = args.out / name
        path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"  → {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
