"""Unit contracts for ESP memory accounting and non-overlapping comparisons."""

import json
from pathlib import Path
import unittest
from unittest.mock import patch

from scripts.ci import esp_budget

ROOT = Path(__file__).resolve().parents[2]


class EspBudgetTests(unittest.TestCase):
    def test_overlapping_regions_are_not_added_twice(self):
        sizes = esp_budget.summarize({
            ".dram0.bss": 5, ".dram0.data": 6, ".dram0.dummy": 40,
            ".iram0.text": 19, ".iram0.text_end": 3, ".flash.text": 90,
            ".flash.rodata": 48, ".flash_rodata_dummy": 32, ".ext_ram.bss": 8,
            ".ext_ram.data": 3, ".ext_ram.noinit": 7, ".ext_ram.dummy": 393184,
        }, 177)
        self.assertEqual(sizes["internal_static"], 11)
        self.assertEqual(sizes["external_static"], 18)
        self.assertEqual(sizes["iram"], 22)
        self.assertEqual(sizes["flash_image"], 177)
        self.assertEqual(sizes["rodata"], 48)

    def test_idf_s3_external_noinit_is_real_storage(self):
        # The IDF v6.0 S3 linker uses an underscore for this output section.
        sizes = esp_budget.summarize({".ext_ram_noinit": 17, ".ext_ram.dummy": 393184}, 10)
        self.assertEqual(sizes["external_static"], 17)
        with self.assertRaisesRegex(ValueError, "external_static"):
            esp_budget.check_limits(sizes, {"external_static": 0})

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
        for values in ({"iram": 101, "internal_static": 32}, {"iram": 1},
                       {"iram": 1, "internal_static": -1}):
            with self.subTest(values=values), self.assertRaises(ValueError):
                esp_budget.check_limits(values, limits)

    def test_every_hosted_assembly_has_a_complete_budget(self):
        expected = {}
        for assembly in sorted((ROOT / "boards/espressif").glob("*/*.toml")):
            target = assembly.parent.name
            suffix = "" if assembly.stem == "example" else "-" + assembly.stem
            expected[target + suffix] = assembly
        policies = ROOT / "tests/integration/esp_budget"
        self.assertEqual({path.stem for path in policies.glob("*.json")}, set(expected))
        for label, assembly in expected.items():
            with self.subTest(label=label):
                row = json.loads((policies / (label + ".json")).read_text())[label]
                self.assertEqual(row["target"], assembly.parent.name)
                self.assertEqual(row["profile"], "full")
                self.assertEqual(set(row["ceilings"]),
                                 {"flash_image", "iram", "internal_static", "external_static"})
                self.assertEqual(row["ceilings"]["external_static"], 0)
                self.assertEqual(esp_budget.hosted_policy(ROOT, assembly), (label, row))

    def test_variants_use_the_next_engineering_boundary_at_the_frozen_workload(self):
        # Observed full IDF v6.0 images at 3ed85a177. Even equal sdkconfigs can
        # select different providers (C3 example and SPI).
        for name, flash, iram, dram in (("esp32c3/spi", 304016, 55296, 17204),
                                        ("esp32s3/psram", 349168, 69376, 23116)):
            with self.subTest(assembly=name):
                assembly = ROOT / "boards/espressif" / (name + ".toml")
                label, row = esp_budget.hosted_policy(ROOT, assembly)
                ceilings = dict(flash_image=(flash // 4096 + 1) * 4096,
                                iram=(iram // 1024 + 1) * 1024,
                                internal_static=(dram // 256 + 1) * 256, external_static=0)
                self.assertEqual(row["ceilings"], ceilings)
                sample = {**row, "sizes": ceilings}
                with patch.object(esp_budget, "measure", return_value=sample):
                    result = esp_budget.hosted_budget(ROOT, assembly, Path("consumer.elf"))
                    self.assertEqual(result["budgets_checked"], [label])
                    self.assertEqual(result["units"], "bytes")
                    self.assertEqual(result["ceilings"], ceilings)
                    self.assertEqual(result["assembly_sha256"], esp_budget.digest(assembly))
                    for domain in ceilings:
                        sample["sizes"] = {**ceilings, domain: ceilings[domain] + 1}
                        with self.subTest(domain=domain), self.assertRaisesRegex(ValueError, domain):
                            esp_budget.hosted_budget(ROOT, assembly, Path("consumer.elf"))

    def test_hosted_budget_rejects_incomplete_or_unmatched_inputs(self):
        assembly = ROOT / "boards/espressif/esp32c3/example.toml"
        label, row = esp_budget.hosted_policy(ROOT, assembly)
        for field in ("profile", "target", "cores", "idf", "tool", "config"):
            sample = {**row, "sizes": row["ceilings"], field: "unmatched"}
            with self.subTest(field=field), patch.object(esp_budget, "measure", return_value=sample):
                with self.assertRaisesRegex(ValueError, field):
                    esp_budget.hosted_budget(ROOT, assembly, Path("consumer.elf"))
        for bad in ({**row, "ceilings": {"flash_image": 123}}, {**row, "target": "esp32s3"},
                    {**row, "profile": "baseline"}):
            with patch.object(esp_budget, "load_json", return_value={label: bad}):
                with self.assertRaises(ValueError):
                    esp_budget.hosted_policy(ROOT, assembly)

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
