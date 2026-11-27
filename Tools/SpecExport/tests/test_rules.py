import copy
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from reader import SpecError, _check_id, read_spec  # noqa: E402
from rules import build_cost, derived, excel_round, verify_against_excel  # noqa: E402

XLSX = Path(__file__).resolve().parents[3] / "船艦武器設備規格.xlsx"


class ExcelRoundTests(unittest.TestCase):
    def test_half_away_from_zero(self):
        self.assertEqual(excel_round(2.5), 3)   # Python round(2.5) == 2
        self.assertEqual(excel_round(0.5), 1)
        self.assertEqual(excel_round(349.49), 349)


class IdTests(unittest.TestCase):
    def test_valid_and_duplicate(self):
        seen = set()
        self.assertEqual(_check_id(" Scout ", "x", seen), "Scout")
        with self.assertRaises(SpecError):
            _check_id("Scout", "x", seen)

    def test_invalid(self):
        for bad in (None, "", "偵察機", "1Scout", "Scout Ship"):
            with self.subTest(bad=bad), self.assertRaises(SpecError):
                _check_id(bad, "x", set())


@unittest.skipUnless(XLSX.exists(), "找不到規格 xlsx")
class WorkbookTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.spec = read_spec(XLSX)

    def test_rules_match_excel(self):
        self.assertEqual(verify_against_excel(self.spec), [])

    def test_verification_detects_changes(self):
        """驗證要真的會抓錯：改一個武器單價、一筆配置，比對都必須失敗。"""
        spec = copy.deepcopy(self.spec)
        spec.weapons[0]["Cost"] += 1
        self.assertTrue(verify_against_excel(spec))

        spec = copy.deepcopy(self.spec)
        t, i, e = spec.loadouts["Cruiser"][0]
        spec.loadouts["Cruiser"][0] = (t, i, e.__class__(e.count + 1, e.stock, e.optional, e.external, e.producible, e.per_parent, e.raw))
        self.assertTrue(any("Cruiser" in p for p in verify_against_excel(spec)))

    def test_ids_unique_and_present(self):
        for table in (self.spec.ships, self.spec.weapons, self.spec.equipment):
            names = [r["Name"] for r in table]
            self.assertEqual(len(names), len(set(names)))

    def test_satellite_cost_links_to_ship(self):
        dp = self.spec.item("Weapon", "DP")
        self.assertEqual(dp["CostFromShip"], "DefenseSatellite")
        # 衛星不把自己算進成本；航母的 +12 衛星以衛星造價計
        sat = build_cost(self.spec, "DefenseSatellite")
        carrier_dp = [e for t, i, e in self.spec.loadouts["Carrier"] if i == "DP"]
        self.assertEqual(len(carrier_dp), 1)
        self.assertGreaterEqual(build_cost(self.spec, "Carrier"), sat * carrier_dp[0].cost_quantity)

    def test_only_jump_capable_ships_have_drive(self):
        jumpers = {s["Name"] for s in self.spec.ships if derived(self.spec, s["Name"])["CanJump"]}
        self.assertTrue(jumpers)
        self.assertNotIn("Fighter", jumpers)

    def test_every_loadout_item_exists(self):
        for sid, entries in self.spec.loadouts.items():
            for t, i, _ in entries:
                self.spec.item(t, i)  # 找不到會丟 StopIteration


if __name__ == "__main__":
    unittest.main()
