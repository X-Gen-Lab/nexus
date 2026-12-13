"""Unit contracts for ESP memory accounting and non-overlapping comparisons."""

import unittest

from scripts.ci import esp_budget


class EspBudgetTests(unittest.TestCase):
    def test_overlapping_regions_are_not_added_twice(self):
        sizes = esp_budget.summarize({
            ".dram0.bss": 5, ".dram0.data": 6, ".dram0.dummy": 40,
            ".iram0.text": 19, ".iram0.text_end": 3, ".flash.text": 90,
            ".flash.rodata": 48, ".flash_rodata_dummy": 32, ".ext_ram.bss": 8,
        }, 177)
        self.assertEqual(sizes["internal_static"], 11)
        self.assertEqual(sizes["external_static"], 8)
        self.assertEqual(sizes["iram"], 22)
        self.assertEqual(sizes["flash_image"], 177)
        self.assertEqual(sizes["rodata"], 48)

    def test_same_target_and_config_are_required_for_api_deltas(self):
        sample = dict(target="esp32c3", tool="a", idf="b", config="c",
                      sizes=dict(iram=3, internal_static=5))
        self.assertEqual(esp_budget.compare(sample, dict(sample, sizes=dict(
            iram=5, internal_static=4))), dict(iram=2, internal_static=-1))
        for field in ("target", "tool", "idf", "config"):
            with self.subTest(field=field), self.assertRaises(ValueError):
                esp_budget.compare(sample, dict(sample, **{field: "different"}))

    def test_budget_enforcement(self):
        limits = {"iram": 100, "internal_static": 32}
        esp_budget.check_limits(limits, limits)
        for values in ({"iram": 101, "internal_static": 32}, {"iram": 1}):
            with self.subTest(values=values), self.assertRaises(ValueError):
                esp_budget.check_limits(values, limits)

    def test_component_selection_reports_its_config_changes(self):
        base = dict(target="esp32c3", tool="a", idf="b", config="c",
                    sizes=dict(iram=3, internal_static=5))
        end = dict(base, config="d", sizes=dict(iram=4, internal_static=11))
        result = esp_budget.selection_delta(base, end, dict(gdma=False, retired=True),
                                            dict(gdma=True, added=True))
        self.assertEqual(result["changed"], ["gdma"])
        self.assertEqual(result["new"], ["added"])
        self.assertEqual(result["removed"], ["retired"])
        self.assertEqual(result["delta"]["internal_static"], 6)
        with self.assertRaises(ValueError):
            esp_budget.selection_delta(base, dict(end, target="esp32s3"), {}, {})
