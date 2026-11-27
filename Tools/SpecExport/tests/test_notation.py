import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from notation import NotationError, parse  # noqa: E402


class ParseTests(unittest.TestCase):
    # 使用者最初定義的三個例子
    def test_external_optional(self):
        e = parse("+12(外掛)")
        self.assertEqual((e.count, e.optional, e.external), (12, True, True))
        self.assertEqual(e.cost_quantity, 12)
        self.assertEqual(e.space_quantity, 0)  # 外掛不佔空間

    def test_stock(self):
        e = parse("6(160)")
        self.assertEqual((e.count, e.stock, e.optional), (6, 160, False))
        self.assertEqual(e.cost_quantity, 166)
        self.assertEqual(e.space_quantity, 0)  # 預設安裝不佔空間

    def test_producible(self):
        e = parse("4(可生產)")
        self.assertTrue(e.producible)
        self.assertEqual(e.cost_quantity, 4)

    def test_plain_numbers(self):
        self.assertEqual(parse(2).cost_quantity, 2)
        self.assertEqual(parse(2.0).count, 2)
        self.assertEqual(parse("3").count, 3)

    def test_optional_takes_space(self):
        e = parse("+8")
        self.assertEqual((e.optional, e.space_quantity, e.cost_quantity), (True, 8, 8))

    def test_optional_producible_and_per_parent(self):
        e = parse("+12(可生產)")
        self.assertEqual((e.optional, e.producible, e.space_quantity), (True, True, 12))
        e = parse("+4(視主物件)")
        self.assertTrue(e.per_parent)

    def test_fullwidth_and_spaces(self):
        e = parse("＋2（外掛） ")
        self.assertEqual((e.count, e.external), (2, True))

    def test_empty(self):
        self.assertIsNone(parse(None))
        self.assertIsNone(parse(""))
        self.assertIsNone(parse("  "))

    def test_errors(self):
        for bad in ("abc", "+", "2(未知)", "2(1)(2)", "-3", 1.5, -1, True, "2.5"):
            with self.subTest(bad=bad), self.assertRaises(NotationError):
                parse(bad)


if __name__ == "__main__":
    unittest.main()
