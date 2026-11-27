"""規格衍生數值的參考實作（對應 Excel 公式）。

這是之後 UE5 C++ 移植的「規則規格」：匯出時會與 Excel 計算結果逐艦比對，
任何一邊改了公式而另一邊沒改，匯出就會失敗。
"""
from __future__ import annotations

from decimal import ROUND_HALF_UP, Decimal

from reader import HYPERSPACE_DRIVE_ID, Spec


def excel_round(x: float) -> int:
    """Excel ROUND(x,0)：四捨五入、遠離零（Python round 是銀行家捨入）。"""
    return int(Decimal(repr(x)).quantize(Decimal("1"), rounding=ROUND_HALF_UP))


def build_cost(spec: Spec, ship_id: str, _stack: tuple = ()) -> float:
    """製造資源 = 速度×可用空間×裝甲 + Σ(武器/裝備 製造資源 × 數量)。

    數量 = 括號前數字 + 括號內庫存數字（選配以上限計）。
    CostFromShip 類武器（防禦衛星DP）的單價 = 該船的製造資源；船艦不計入自身。
    """
    if ship_id in _stack:
        raise ValueError(f"製造資源循環參照：{' → '.join(_stack + (ship_id,))}")
    ship = spec.ship(ship_id)
    total = ship["Speed"] * ship["Space"] * ship["Armor"]
    for item_type, item_id, entry in spec.loadouts[ship_id]:
        item = spec.item(item_type, item_id)
        src = item.get("CostFromShip", "")
        if src == ship_id:
            continue
        unit = build_cost(spec, src, _stack + (ship_id,)) if src else item["Cost"]
        total += unit * entry.cost_quantity
    return total


def shield(spec: Spec, ship_id: str) -> tuple[float, float]:
    """(護盾值, 護盾回復/秒)：護盾增幅器數量 × 護盾表數值（含選配上限）。"""
    cap = regen = 0
    for item_type, item_id, entry in spec.loadouts[ship_id]:
        if item_type != "Equipment":
            continue
        item = spec.item(item_type, item_id)
        cap += entry.cost_quantity * item["ShieldCapacity"]
        regen += entry.cost_quantity * item["ShieldRegenPerSec"]
    return cap, regen


def optional_space_full(spec: Spec, ship_id: str) -> float:
    """選配(+、非外掛)全裝時佔用的空間 = Σ 數量 × 所需空間。"""
    return sum(entry.space_quantity * spec.item(t, i)["Space"] for t, i, entry in spec.loadouts[ship_id])


def remaining_space_full(spec: Spec, ship_id: str) -> float:
    return spec.ship(ship_id)["Space"] - optional_space_full(spec, ship_id)


def visual_length(spec: Spec, ship_id: str) -> int:
    """視覺長度 = 基準長度 × (可用空間 ÷ 基準船可用空間)^指數，四捨五入到整數 m。"""
    c = spec.constants
    ref_space = spec.ship(c["VisualScaleReferenceShip"])["Space"]
    return excel_round(c["VisualScaleBaseLength"] * (spec.ship(ship_id)["Space"] / ref_space) ** c["VisualScaleExponent"])


def can_jump(spec: Spec, ship_id: str) -> bool:
    return any(i == HYPERSPACE_DRIVE_ID for _, i, _ in spec.loadouts[ship_id])


def derived(spec: Spec, ship_id: str) -> dict:
    cap, regen = shield(spec, ship_id)
    return {
        "BuildCost": build_cost(spec, ship_id),
        "VisualLength": visual_length(spec, ship_id),
        "ShieldMax": cap,
        "ShieldRegenPerSec": regen,
        "CanJump": can_jump(spec, ship_id),
        "OptionalSpaceFull": optional_space_full(spec, ship_id),
        "RemainingSpaceFull": remaining_space_full(spec, ship_id),
    }


def verify_against_excel(spec: Spec, tol: float = 1e-6) -> list[str]:
    """回傳不一致清單（空清單 = 規則與 Excel 完全一致）。"""
    problems = []
    for ship in spec.ships:
        sid = ship["Name"]
        mine, excel = derived(spec, sid), spec.golden[sid]
        for key, ev in excel.items():
            mv = mine[key]
            same = (mv == ev) if isinstance(ev, bool) else abs(mv - ev) <= tol * max(1.0, abs(ev))
            if not same:
                problems.append(f"{ship['DisplayName']}({sid}).{key}: 規則={mv} Excel={ev}")
    return problems
