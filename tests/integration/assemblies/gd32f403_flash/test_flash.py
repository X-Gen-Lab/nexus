"""Exact F403 ordering codes and the independently selected FMC write scope."""
import json
import tempfile
import unittest
from pathlib import Path
from tools.configure import configure

ROOT = configure.ROOT
BOARD = ROOT / "boards/gd32f403z_eval"


class F403FmcSelection(unittest.TestCase):
    def resolve(self, part, mode, mv=3300, maintenance=False):
        source = "flash-data" if mode == "poll-word" else "flash-read"
        facts = json.loads((BOARD / "board.json").read_bytes())
        facts["soc"] = part
        facts["id"] = "gd403-fmc-test"
        binding = next(row for row in facts["bindings"] if row["id"] == "fmc-data")
        binding["supply_mv"] = mv
        if mode == "read-only":
            facts["bindings"] = [row for row in facts["bindings"] if row["id"] == "fmc-read"]
        else:
            facts["bindings"] = [binding]
        assembly = (BOARD / "assemblies" / (source + ".toml")).read_text()
        assembly = assembly.replace('board = "gd32f403z_eval"', 'board_package = "."')
        if maintenance:
            assembly += "\nmaintenance = true\n"
        with tempfile.TemporaryDirectory() as directory:
            package = Path(directory)
            (package / "board.json").write_text(json.dumps(facts))
            selected = package / "fmc.toml"
            selected.write_text(assembly)
            return configure.resolve_ir(selected)

    def test_every_density_and_write_exclusion(self):
        soc = json.loads((ROOT / "soc/gd32/gd32f403/facts/soc.json").read_bytes())
        self.assertEqual(len(soc["variants"]), 25)
        for part, variant in soc["variants"].items():
            with self.subTest(part=part):
                selected = self.resolve(part, "read-only")
                self.assertEqual(selected.flash["size"], variant["flash"]["size"])
                if variant["flash"]["size"] == 262144:
                    with self.assertRaises(ValueError):
                        self.resolve(part, "poll-word")
                else:
                    writable = self.resolve(part, "poll-word")
                    self.assertEqual(writable.controllers[0].mode, "poll-word")
                    if variant["flash"]["size"] > 524288:
                        self.assertEqual(writable.flash["erase_spans"][1]["erase_bytes"], 4096)

    def test_normal_programming_never_admits_option_bytes_or_bad_voltage(self):
        for mode in ("read-only", "poll-word"):
            with self.subTest(mode=mode), self.assertRaisesRegex(ValueError, "maintenance"):
                self.resolve("GD32F403ZET6", mode, maintenance=True)
        with self.assertRaises(ValueError):
            self.resolve("GD32F403ZET6", "poll-word", mv=2400)


if __name__ == "__main__":
    unittest.main()
