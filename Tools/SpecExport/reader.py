"""讀取 船艦武器設備規格.xlsx → 結構化規格資料。

欄位以「標題文字」定位（不寫死欄號／列號），使用者調整版面後仍可讀取；
找不到必要欄位、名稱對不上、ID 重複或空白時直接丟 SpecError。
"""
from __future__ import annotations

import hashlib
import re
import warnings
from dataclasses import dataclass, field
from pathlib import Path

import openpyxl

from notation import LoadoutEntry, NotationError, parse

SHEET_CONFIG = "配置表"
SHEET_SHIPS = "船艦明細"
SHEET_WEAPONS = "武器明細"
SHEET_EQUIPMENT = "裝備明細"
ID_LABEL = "程式ID"
ID_PATTERN = re.compile(r"^[A-Za-z][A-Za-z0-9_]*$")


class SpecError(Exception):
    pass


# (標籤開頭, 輸出欄名, 型別)；型別：num / text
SHIP_FIELDS = [
    ("速度", "Speed", "num"),
    ("可用空間", "Space", "num"),
    ("裝甲", "Armor", "num"),
    ("船體體積", "HullVolume", "num"),
    ("轉向率", "TurnRateDegPerSec", "num"),
    ("加速度", "Acceleration", "num"),
    ("感應器距離", "SensorRange", "num"),
    ("AI(人工智慧)核心", "AICores", "num"),
    ("人員", "Crew", "num"),
    ("建造時間", "BuildTimeSec", "num"),
    ("原生設備", "NativeEquipment", "text"),
    ("同時修復他船數", "RepairSlots", "num"),
]
# Excel 計算結果（只用來驗證規則，不當遊戲輸入）
SHIP_GOLDEN = [
    ("製造資源", "BuildCost"),
    ("視覺長度", "VisualLength"),
    ("護盾值", "ShieldMax"),
    ("護盾回復", "ShieldRegenPerSec"),
    ("可躍遷", "CanJump"),
]
CONFIG_GOLDEN = [
    ("選配全裝佔用空間", "OptionalSpaceFull"),
    ("全裝後剩餘空間", "RemainingSpaceFull"),
]

WEAPON_FIELDS = {
    "所需空間": ("Space", "num"),
    "傷害": ("Damage", "num"),
    "傷害範圍": ("DamageRadius", "num"),
    "製造資源": ("Cost", "num"),
    "速度": ("ProjectileSpeed", "num"),
    "彈藥類型": ("AmmoType", "ammo"),
    "射程(m)": ("Range", "num"),
    "冷卻(秒)": ("CooldownSec", "num"),
    "每發彈藥成本": ("AmmoCost", "num"),
    "可被點防攔截": ("bInterceptable", "bool"),
    "對大型艦加成(倍)": ("LargeShipMultiplier", "num"),
    "點防攔截率(導彈)": ("PDHitChanceVsMissile", "num"),
    "點防攔截率(魚雷)": ("PDHitChanceVsTorpedo", "num"),
    "對護盾倍率": ("ShieldMultiplier", "num"),
    "對裝甲倍率": ("ArmorMultiplier", "num"),
    "特殊效果": ("SpecialEffect", "text"),
    "效果持續(秒)": ("EffectDurationSec", "num"),
    "大型艦持續倍率": ("LargeShipDurationMultiplier", "num"),
    "解除後免疫(秒)": ("ImmunityAfterSec", "num"),
    "類別": ("Category", "category"),
    "耐久": ("HitPoints", "num"),
}
# 武器明細「類別」→ 匯出值（程式依此決定武器行為；兼任點防看「點防攔截率」，與類別無關）
WEAPON_CATEGORIES = {
    "直射": "DirectFire",
    "追蹤導彈": "HomingMissile",
    "反艦導彈": "AntiShipMissile",
    "魚雷": "Torpedo",
    "點防": "PointDefense",
    "範圍控制": "AreaControl",
    "單位": "Unit",
}
EQUIPMENT_FIELDS = {
    "所需空間": ("Space", "num"),
    "製造資源": ("Cost", "num"),
    "加成速度": ("SpeedBonus", "num"),
    "效果類型": ("EffectType", "text"),
    "效果值": ("EffectValue", "num"),
    "冷卻/充能(秒)": ("CooldownSec", "num"),
    "效果說明": ("Description", "text"),
    "效果範圍(m)": ("EffectRange", "num"),
    "效果持續(秒)": ("EffectDurationSec", "num"),
}
EQUIPMENT_IGNORED = {"基準", "資源"}  # 製造資源 = 基準 × 資源，只匯出結果
SHIELD_TABLE_LABEL = "【護盾表】"
SHIELD_FIELDS = {
    "能量值": "ShieldCapacity",
    "回復值/秒": "ShieldRegenPerSec",
    "受擊後停止回復(秒)": "ShieldRegenDelaySec",
}
CONSTANT_LABELS = [
    ("大型艦門檻", "LargeShipThreshold"),
    ("視覺比例－基準長度", "VisualScaleBaseLength"),
    ("視覺比例－指數", "VisualScaleExponent"),
    ("牽引－拖行速度倍率", "TractorTowSpeedMultiplier"),
    ("牽引－超重目標速度倍率", "TractorOverweightSpeedMultiplier"),
]
VISUAL_SCALE_REFERENCE_SHIP = "Fighter"  # 視覺長度公式的分母（戰鬥機可用空間）
HYPERSPACE_DRIVE_ID = "HyperspaceDrive"


@dataclass
class Spec:
    source_sha256: str
    ships: list[dict] = field(default_factory=list)
    weapons: list[dict] = field(default_factory=list)
    equipment: list[dict] = field(default_factory=list)
    loadouts: dict[str, list[tuple[str, str, LoadoutEntry]]] = field(default_factory=dict)  # ship -> [(ItemType, ItemId, entry)]
    constants: dict = field(default_factory=dict)
    golden: dict[str, dict] = field(default_factory=dict)

    def ship(self, ship_id: str) -> dict:
        return next(s for s in self.ships if s["Name"] == ship_id)

    def item(self, item_type: str, item_id: str) -> dict:
        table = self.weapons if item_type == "Weapon" else self.equipment
        return next(i for i in table if i["Name"] == item_id)


# ---------- 小工具 ----------

def _num(value, where: str) -> float | int:
    if value is None or value == "":
        return 0
    if isinstance(value, bool):
        raise SpecError(f"{where}：應為數字，實際為 {value!r}")
    if isinstance(value, (int, float)):
        return int(value) if float(value).is_integer() else float(value)
    raise SpecError(f"{where}：應為數字，實際為 {value!r}")


def _text(value) -> str:
    return "" if value is None else str(value).strip()


def _bool(value, where: str) -> bool:
    t = _text(value)
    if t in ("", "否"):
        return False
    if t == "是":
        return True
    raise SpecError(f"{where}：應為「是／否」，實際為 {value!r}")


def _ammo(value, where: str) -> str:
    t = _text(value)
    if t.startswith("能量"):
        return "Energy"
    if t.startswith("實體"):
        return "Kinetic"
    if t == "單位":
        return "Unit"
    raise SpecError(f"{where}：未知彈藥類型 {value!r}（需以 能量／實體 開頭，或為「單位」）")


def _category(value, where: str) -> str:
    t = _text(value)
    if t in WEAPON_CATEGORIES:
        return WEAPON_CATEGORIES[t]
    raise SpecError(f"{where}：未知武器類別 {value!r}（需為 {'／'.join(WEAPON_CATEGORIES)}）")


def _convert(kind: str, value, where: str):
    if kind == "text":
        return _text(value)
    return {"num": _num, "bool": _bool, "ammo": _ammo, "category": _category}[kind](value, where)


def _addr(ws, row: int, col: int) -> str:
    return f"{ws.title}!{openpyxl.utils.get_column_letter(col)}{row}"


def _check_id(value, where: str, seen: set) -> str:
    t = _text(value)
    if not ID_PATTERN.match(t):
        raise SpecError(f"{where}：程式ID 必須是英文開頭的英數字，實際為 {value!r}")
    if t in seen:
        raise SpecError(f"{where}：程式ID「{t}」重複")
    seen.add(t)
    return t


def _find_row(ws, label: str, col: int = 1, exact: bool = False) -> int:
    """在資料區找標籤列。資料區 = 第一個「【…】」區塊標題之前（之後是說明文字）；
    要找的標籤本身是【…】時則搜尋整頁。"""
    last = ws.max_row
    if not label.startswith("【"):
        for r in range(1, ws.max_row + 1):
            if _text(ws.cell(r, col).value).startswith("【"):
                last = r - 1
                break
    hits = [r for r in range(1, last + 1)
            if (_text(ws.cell(r, col).value) == label if exact else _text(ws.cell(r, col).value).startswith(label))]
    if len(hits) != 1:
        raise SpecError(f"{ws.title}：A 欄以「{label}」開頭的列應剛好 1 列（第 1–{last} 列），找到 {len(hits)} 列")
    return hits[0]


def _header_map(ws, row: int) -> dict[str, int]:
    return {_text(ws.cell(row, c).value): c for c in range(1, ws.max_column + 1) if _text(ws.cell(row, c).value)}


# ---------- 各頁讀取 ----------

def _read_ships(ws, spec: Spec) -> dict[str, str]:
    """回傳 中文名稱 → 程式ID。"""
    id_row = _find_row(ws, ID_LABEL, exact=True)
    rows = {label: _find_row(ws, label) for label, _, _ in SHIP_FIELDS}
    golden_rows = {label: _find_row(ws, label) for label, _ in SHIP_GOLDEN}
    name_to_id, seen = {}, set()
    col = 2
    while _text(ws.cell(1, col).value):
        name = _text(ws.cell(1, col).value)
        sid = _check_id(ws.cell(id_row, col).value, _addr(ws, id_row, col), seen)
        ship = {"Name": sid, "DisplayName": name}
        for label, key, kind in SHIP_FIELDS:
            ship[key] = _convert(kind, ws.cell(rows[label], col).value, _addr(ws, rows[label], col))
        spec.ships.append(ship)
        gold = {}
        for label, key in SHIP_GOLDEN:
            v = ws.cell(golden_rows[label], col).value
            if v is None:
                raise SpecError(f"{_addr(ws, golden_rows[label], col)} 沒有計算結果：請用 Excel 開啟並存檔後再匯出")
            gold[key] = (v == "是") if key == "CanJump" else _num(v, _addr(ws, golden_rows[label], col))
        spec.golden[sid] = gold
        name_to_id[name] = sid
        col += 1
    if not spec.ships:
        raise SpecError(f"{ws.title}：第 1 列找不到船艦名稱")
    return name_to_id


def _read_items(ws, fields: dict, ignored: set, item_type: str) -> tuple[list[dict], dict[str, str]]:
    headers = _header_map(ws, 1)
    if ID_LABEL not in headers:
        raise SpecError(f"{ws.title}：第 1 列找不到「{ID_LABEL}」欄")
    missing = [h for h in fields if h not in headers]
    if missing:
        raise SpecError(f"{ws.title}：缺少欄位 {missing}")
    name_col = 1
    known = set(fields) | ignored | {ID_LABEL, _text(ws.cell(1, name_col).value)}
    for h in headers:
        if h not in known:
            warnings.warn(f"{ws.title}：未匯出的欄位「{h}」（若遊戲需要，請在 reader.py 加入對應）")

    items, name_to_id, seen = [], {}, set()
    r = 2
    while _text(ws.cell(r, name_col).value):
        name = _text(ws.cell(r, name_col).value)
        iid = _check_id(ws.cell(r, headers[ID_LABEL]).value, _addr(ws, r, headers[ID_LABEL]), seen)
        item = {"Name": iid, "DisplayName": name}
        for header, (key, kind) in fields.items():
            item[key] = _convert(kind, ws.cell(r, headers[header]).value, _addr(ws, r, headers[header]))
        if item_type == "Weapon":
            item["CostFromShip"] = ""
        items.append(item)
        name_to_id[name] = iid
        r += 1
    return items, name_to_id


def _check_weapon_hit_points(weapons: list[dict]) -> None:
    """可被點防攔截的武器必須有耐久（被點防命中幾發才擊毀）；不可攔截的不該填。"""
    for w in weapons:
        if w["bInterceptable"] and w["HitPoints"] <= 0:
            raise SpecError(f"{SHEET_WEAPONS}：{w['DisplayName']} 可被點防攔截，「耐久」必須 > 0")
        if not w["bInterceptable"] and w["HitPoints"] != 0:
            raise SpecError(f"{SHEET_WEAPONS}：{w['DisplayName']} 不可被點防攔截，「耐久」應留空")


def _link_cost_from_ship(ws_formula, items: list[dict], ship_name_to_id: dict, ships_ws) -> None:
    """武器製造資源若為「=船艦明細!X<製造資源列>」，記錄成 CostFromShip（例：防禦衛星DP）。"""
    headers = _header_map(ws_formula, 1)
    cost_col = headers["製造資源"]
    cost_row = _find_row(ships_ws, "製造資源")
    pat = re.compile(rf"^={SHEET_SHIPS}!\$?([A-Z]+)\$?(\d+)$")
    for i, item in enumerate(items, start=2):
        f = ws_formula.cell(i, cost_col).value
        if isinstance(f, str):
            m = pat.match(f)
            if m and int(m.group(2)) == cost_row:
                col = openpyxl.utils.column_index_from_string(m.group(1))
                item["CostFromShip"] = ship_name_to_id[_text(ships_ws.cell(1, col).value)]


def _read_shield_table(ws, equipment: list[dict], eq_name_to_id: dict) -> None:
    for item in equipment:
        for key in SHIELD_FIELDS.values():
            item[key] = 0
    hr = _find_row(ws, SHIELD_TABLE_LABEL, exact=True)
    headers = _header_map(ws, hr)
    missing = [h for h in SHIELD_FIELDS if h not in headers]
    if missing:
        raise SpecError(f"{ws.title}：護盾表缺少欄位 {missing}")
    r = hr + 1
    while _text(ws.cell(r, 1).value):
        name = _text(ws.cell(r, 1).value)
        if name not in eq_name_to_id:
            raise SpecError(f"{_addr(ws, r, 1)}：護盾表的「{name}」不在裝備清單中")
        item = next(i for i in equipment if i["Name"] == eq_name_to_id[name])
        for header, key in SHIELD_FIELDS.items():
            item[key] = _num(ws.cell(r, headers[header]).value, _addr(ws, r, headers[header]))
        r += 1


def _read_config(ws, spec: Spec, ship_name_to_id, weapon_name_to_id, eq_name_to_id) -> None:
    col_ship = {}
    c = 2
    while _text(ws.cell(1, c).value):
        name = _text(ws.cell(1, c).value)
        if name not in ship_name_to_id:
            raise SpecError(f"{_addr(ws, 1, c)}：配置表船艦「{name}」不在船艦明細中（請用 Excel 存檔以更新公式結果）")
        col_ship[c] = ship_name_to_id[name]
        c += 1
    if set(col_ship.values()) != set(ship_name_to_id.values()):
        raise SpecError("配置表與船艦明細的船艦不一致")
    for sid in col_ship.values():
        spec.loadouts[sid] = []

    for section, item_type, lookup in (("武器", "Weapon", weapon_name_to_id), ("裝備", "Equipment", eq_name_to_id)):
        r = _find_row(ws, section, exact=True) + 1
        found = set()
        while _text(ws.cell(r, 1).value):
            name = _text(ws.cell(r, 1).value)
            if name not in lookup:
                raise SpecError(f"{_addr(ws, r, 1)}：「{name}」不在{section}明細中")
            iid = lookup[name]
            found.add(iid)
            for col, sid in col_ship.items():
                try:
                    entry = parse(ws.cell(r, col).value)
                except NotationError as e:
                    raise SpecError(f"{_addr(ws, r, col)}：{e}") from None
                if entry is not None:
                    spec.loadouts[sid].append((item_type, iid, entry))
            r += 1
        if found != set(lookup.values()):
            raise SpecError(f"配置表的{section}列與{section}明細不一致：缺 {sorted(set(lookup.values()) - found)}")

    golden_rows = {key: _find_row(ws, label) for label, key in CONFIG_GOLDEN}
    for col, sid in col_ship.items():
        for key, row in golden_rows.items():
            v = ws.cell(row, col).value
            if v is None:
                raise SpecError(f"{_addr(ws, row, col)} 沒有計算結果：請用 Excel 開啟並存檔後再匯出")
            spec.golden[sid][key] = _num(v, _addr(ws, row, col))


def _read_constants(wb, spec: Spec) -> None:
    for label, key in CONSTANT_LABELS:
        hits = []
        for ws in wb.worksheets:
            for r in range(1, ws.max_row + 1):
                if _text(ws.cell(r, 1).value).startswith(label):
                    nums = [ws.cell(r, c).value for c in range(2, ws.max_column + 1)
                            if isinstance(ws.cell(r, c).value, (int, float))]
                    if len(nums) != 1:
                        raise SpecError(f"{_addr(ws, r, 1)}「{label}」同列應剛好有 1 個數值")
                    hits.append(nums[0])
        if len(hits) != 1:
            raise SpecError(f"找不到唯一的常數「{label}」（找到 {len(hits)} 個）")
        spec.constants[key] = _num(hits[0], label)
    spec.constants["VisualScaleReferenceShip"] = VISUAL_SCALE_REFERENCE_SHIP


def read_spec(path: str | Path) -> Spec:
    path = Path(path)
    data = path.read_bytes()
    spec = Spec(source_sha256=hashlib.sha256(data).hexdigest())
    with warnings.catch_warnings():
        warnings.filterwarnings("ignore", message=".*merged.*comment.*")
        wb_v = openpyxl.load_workbook(path, data_only=True)
        wb_f = openpyxl.load_workbook(path, data_only=False)
    for name in (SHEET_CONFIG, SHEET_SHIPS, SHEET_WEAPONS, SHEET_EQUIPMENT):
        if name not in wb_v.sheetnames:
            raise SpecError(f"找不到工作表「{name}」")

    ships_ws = wb_v[SHEET_SHIPS]
    ship_name_to_id = _read_ships(ships_ws, spec)
    spec.weapons, weapon_name_to_id = _read_items(wb_v[SHEET_WEAPONS], WEAPON_FIELDS, set(), "Weapon")
    _link_cost_from_ship(wb_f[SHEET_WEAPONS], spec.weapons, ship_name_to_id, ships_ws)
    _check_weapon_hit_points(spec.weapons)
    spec.equipment, eq_name_to_id = _read_items(wb_v[SHEET_EQUIPMENT], EQUIPMENT_FIELDS, EQUIPMENT_IGNORED, "Equipment")
    _read_shield_table(wb_v[SHEET_EQUIPMENT], spec.equipment, eq_name_to_id)
    _read_config(wb_v[SHEET_CONFIG], spec, ship_name_to_id, weapon_name_to_id, eq_name_to_id)
    _read_constants(wb_v, spec)
    if VISUAL_SCALE_REFERENCE_SHIP not in ship_name_to_id.values():
        raise SpecError(f"找不到視覺比例基準船「{VISUAL_SCALE_REFERENCE_SHIP}」")
    if HYPERSPACE_DRIVE_ID not in eq_name_to_id.values():
        raise SpecError(f"找不到裝備「{HYPERSPACE_DRIVE_ID}」")
    return spec
