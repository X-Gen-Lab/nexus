"""An exact single GD32 asynchronous SRAM window, with no PCB qualification."""
from pathlib import Path
import json
import tempfile
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent


class ExternalSramPackage(unittest.TestCase):
    def test_one_direct_window_on_region_two(self):
        resolved = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertFalse(resolved.physical_qualified)
        self.assertEqual(resolved.controllers[0].controller, "EXMC")
        # GD32F470xx Rev2.3 Table 2-4, ordered by external signal.
        expected = (["PF0", "PF1", "PF2", "PF3", "PF4", "PF5", "PF12", "PF13",
                     "PF14", "PF15", "PG0", "PG1", "PG2", "PG3", "PG4", "PG5",
                     "PD11", "PD12", "PD13"] +
                    ["PD14", "PD15", "PD0", "PD1", "PE7", "PE8", "PE9", "PE10",
                     "PE11", "PE12", "PE13", "PE14", "PE15", "PD8", "PD9", "PD10"] +
                    ["PD4", "PD5", "PE0", "PE1", "PG10"])
        signals = ([f"A{i}" for i in range(19)] + [f"D{i}" for i in range(16)] +
                   ["NOE", "NWE", "NBL0", "NBL1", "NE2"])
        self.assertEqual({(p["function"], p["pin"], p["af"]) for p in resolved.controllers[0].pins},
                         {("EXMC_" + s, p, 12) for s, p in zip(signals, expected, strict=True)})
        child = resolved.devices[0]
        self.assertEqual((child.options.address, child.options.bytes), (0x68000000, 1048576))

    def test_rejects_foreign_pin_part_clock_mode_or_unreviewed_timing(self):
        text = (FIXTURE / "assembly.toml").read_text()
        board = json.loads((FIXTURE / "board/board.json").read_text())
        for old, new, edit in (("", "", {"reserved_resources": ["PG10"]}),
                               ("", "", {"reserved_resources": ["PE1"]}),
                               ("", "", {"soc": "GD32F470VGT6"}),
                               ("irc16", "hxtal25-pll240", {}),
                               ("cpu-window", "startup-memory", {}),
                               ("data_setup = 3", "data_setup = 2", {})):
            with self.subTest(change=(old, new, edit)), tempfile.TemporaryDirectory() as area:
                root = Path(area)
                (root / "board").mkdir()
                (root / "board/board.json").write_text(json.dumps({**board, **edit}))
                assembly = root / "assembly.toml"
                assembly.write_text(text.replace(old, new) if old else text)
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)

    def test_only_the_packages_with_all_forty_documented_pins(self):
        """Same memory controller and reviewed 40-signal map on eight packages."""
        repo = FIXTURE.parents[3]
        orderings = json.loads((repo / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]
        reference = json.loads((FIXTURE / "board/board.json").read_text())
        admitted = []
        for part, facts in orderings.items():
            supported = (facts["device"] in {"gd32f407", "gd32f427", "gd32f450", "gd32f470"} and
                         facts["package"] in {"BGA176", "LQFP144"})
            with self.subTest(part=part), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                (root / "board").mkdir()
                (root / "board/board.json").write_text(json.dumps({**reference, "soc": part}))
                assembly = root / "assembly.toml"
                assembly.write_text((FIXTURE / "assembly.toml").read_text())
                if not supported:
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)
                    continue
                result = configure.resolve_ir(assembly)
                self.assertEqual(len(result.controllers[0].pins), 40)
                self.assertFalse(result.physical_qualified)
                admitted.append(part)
        self.assertEqual(len(admitted), 27)

        other = repo / "soc/gd32/gd32f403/facts/soc.json"
        if other.is_file():
            for part in json.loads(other.read_text())["variants"]:
                with self.subTest(part=part), tempfile.TemporaryDirectory() as temp:
                    root = Path(temp)
                    (root / "board").mkdir()
                    (root / "board/board.json").write_text(json.dumps(
                        {**reference, "soc": part, "soc_family": "gd32f403"}))
                    assembly = root / "assembly.toml"
                    assembly.write_text((FIXTURE / "assembly.toml").read_text().replace("irc16", "irc8"))
                    with self.assertRaisesRegex(ValueError, "no reviewed exact-part route"):
                        configure.resolve_ir(assembly)
