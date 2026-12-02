"""Exact pure-I/O function modes use one static host and the same pads."""
from pathlib import Path
import json
import tempfile
import unittest
from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent
ROOT = FIXTURE.parents[3]

class SdioFunctionPackageTests(unittest.TestCase):
    def resolve(self, assembly="assembly.toml", changes=(), reserved=(), part=None):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        board["reserved_resources"] += list(reserved)
        if part:
            board["soc"] = part
        text = (FIXTURE / assembly).read_text()
        for old, new in changes:
            text = text.replace(old, new)
        with tempfile.TemporaryDirectory(prefix="gd32-io-function-") as area:
            root = Path(area)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            path = root / "assembly.toml"
            path.write_text(text)
            return configure.resolve_ir(path, ROOT)

    def test_three_explicit_modes_select_one_function_owner_without_qualification(self):
        for assembly, mode in [("assembly.toml", "sdio-cmd52-poll"),
                               ("read.toml", "sdio-cmd53-read-poll"),
                               ("write.toml", "sdio-cmd53-write-poll")]:
            with self.subTest(mode=mode):
                ir = self.resolve(assembly)
                self.assertEqual([(c.kind, c.mode, c.controller) for c in ir.controllers],
                                 [("block", mode, "SDIO")])
                self.assertEqual({c.key for c in ir.claims if c.owner == "media"},
                                 {"pin:PC8", "pin:PC12", "pin:PD2", "controller:SDIO", "clock:ck48m"})
                self.assertFalse(ir.physical_qualified)

    def test_memory_mmc_irq_dma_other_widths_and_speed_never_fall_back(self):
        for old, new in [('protocol="sdio"', 'protocol="sd-memory"'),
                         ('protocol="sdio"', 'protocol="mmc"'),
                         ('mode="sdio-cmd52-poll"', 'mode="sdio-irq"'),
                         ('mode="sdio-cmd52-poll"', 'mode="sdio-dma"'),
                         ("bus_width=1", "bus_width=4"),
                         ('speed="default"', 'speed="high-speed"')]:
            with self.subTest(new=new), self.assertRaises(ValueError):
                self.resolve(changes=[(old, new)])

    def test_function_host_has_finite_exact_limits(self):
        for old, new in [("max_blocks=1", "max_blocks=2"),
                         ("poll_budget=65535", "poll_budget=0"),
                         ("stop_timeout_us=1000000", "stop_timeout_us=0")]:
            with self.subTest(new=new), self.assertRaises(ValueError):
                self.resolve(changes=[(old, new)])

    def test_host_pad_and_ck48m_ownership_remain_exclusive(self):
        for key in ["PC8", "PC12", "PD2", "controller:SDIO", "clock:ck48m"]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.resolve(reserved=[key])

    def test_unreviewed_parts_do_not_inherit_the_function_route(self):
        for part in ["GD32F470ZET6", "GD32F407VET6", "GD32F403ZET6"]:
            with self.subTest(part=part), self.assertRaises(ValueError):
                self.resolve(part=part)

if __name__ == "__main__":
    unittest.main()
