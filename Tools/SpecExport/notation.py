"""配置表儲存格標記解析。

標記規則（見 配置表【標記說明】）：
    N            預設已安裝，不佔可用空間
    N(M)         發射單元 N，船內庫存 M；製造資源以 N+M 計
    N(可生產)     發射單元 N，庫存由本艦生產（無限）；製造資源以 N 計
    +N           選配 0~N 個；每個佔「所需空間」
    +N(外掛)      選配，掛在船外，不佔可用空間
    +N(視主物件)  選配，數量上限依所依附的主物件
"""
from __future__ import annotations

import re
from dataclasses import dataclass

PAREN_EXTERNAL = "外掛"
PAREN_PRODUCIBLE = "可生產"
PAREN_PER_PARENT = "視主物件"

_PATTERN = re.compile(r"^(?P<plus>\+)?(?P<count>\d+)(?:\((?P<paren>[^()]*)\))?$")
_FULLWIDTH = str.maketrans({"＋": "+", "（": "(", "）": ")", " ": "", "　": ""})


class NotationError(ValueError):
    pass


@dataclass(frozen=True)
class LoadoutEntry:
    count: int
    stock: int = 0
    optional: bool = False
    external: bool = False
    producible: bool = False
    per_parent: bool = False
    raw: str = ""

    @property
    def cost_quantity(self) -> int:
        """製造資源計算用數量（對應 Excel：括號前數字 + 括號內數字）。"""
        return self.count + self.stock

    @property
    def space_quantity(self) -> int:
        """佔用可用空間的數量：只有選配(+)且非外掛。"""
        return self.count if self.optional and not self.external else 0


def parse(value) -> LoadoutEntry | None:
    """解析一個配置表儲存格；空白回傳 None，格式錯誤丟 NotationError。"""
    if value is None:
        return None
    if isinstance(value, bool):
        raise NotationError(f"不支援的值：{value!r}")
    if isinstance(value, (int, float)):
        if value != int(value) or value < 0:
            raise NotationError(f"數量必須是非負整數：{value!r}")
        return LoadoutEntry(count=int(value), raw=str(int(value)))

    text = str(value).translate(_FULLWIDTH)
    if text == "":
        return None
    m = _PATTERN.match(text)
    if not m:
        raise NotationError(f"無法解析的配置標記：{value!r}")

    count = int(m.group("count"))
    optional = m.group("plus") is not None
    paren = m.group("paren")
    stock = 0
    external = producible = per_parent = False
    if paren is not None:
        if paren.isdigit():
            stock = int(paren)
        elif paren == PAREN_EXTERNAL:
            external = True
        elif paren == PAREN_PRODUCIBLE:
            producible = True
        elif paren == PAREN_PER_PARENT:
            per_parent = True
        else:
            raise NotationError(f"未知的括號內容「{paren}」：{value!r}")
    return LoadoutEntry(count, stock, optional, external, producible, per_parent, text)
