"""Finite SDHC PIO mode, pad, clock and protocol authorization."""
from pathlib import Path
import json
import tempfile
import unittest
from tools.configure import configure
from tools.configure.generation import factory

FIXTURE = Path(__file__).resolve().parent
ROOT = FIXTURE.parents[3]
ASSEMBLIES = {"assembly.toml": ("sdio-poll", 1),
              "write.toml": ("sdio-poll-write", 1),
              "wide.toml": ("sdio-poll-4bit", 4),
              "wide-write.toml": ("sdio-poll-4bit-write", 4)}

DMA_ASSEMBLIES = {"dma-rx.toml": ("sdio-rx-dma-poll", 1),
                  "dma-tx.toml": ("sdio-tx-dma-poll", 1)}


class SdMemoryPackageTests(unittest.TestCase):
    def resolve(self, assembly="assembly.toml", changes=(), reserved=(), part=None):
        mode, width = (ASSEMBLIES | DMA_ASSEMBLIES)[assembly]
        board_name = "board-wide" if width == 4 else "board"
        board = json.loads((FIXTURE / board_name / "board.json").read_text())
        board["reserved_resources"] += list(reserved)
        if part:
            board["soc"] = part
        text = (FIXTURE / assembly).read_text().replace(
            'board_package="' + board_name + '"', 'board_package="board"')
        for old, new in changes:
            text = text.replace(old, new)
        with tempfile.TemporaryDirectory(prefix="gd32-sdhc-memory-") as area:
            root = Path(area)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            path = root / "assembly.toml"
            path.write_text(text)
            return configure.resolve_ir(path, ROOT)

    def test_four_exact_modes_own_only_the_selected_three_or_six_pads(self):
        for assembly, (mode, width) in ASSEMBLIES.items():
            with self.subTest(mode=mode):
                ir = self.resolve(assembly)
                self.assertEqual(ir.part, "GD32F470ZGT6")
                self.assertEqual([(c.kind, c.mode, c.controller) for c in ir.controllers],
                                 [("block", mode, "SDIO")])
                self.assertEqual(ir.controllers[0].options.bus_width, width)
                self.assertEqual(ir.controllers[0].options.max_blocks, 2)
                pins = {"pin:PC8", "pin:PC12", "pin:PD2"}
                if width == 4:
                    pins |= {"pin:PC9", "pin:PC10", "pin:PC11"}
                self.assertEqual({c.key for c in ir.claims if c.owner == "media"},
                                 pins | {"controller:SDIO", "clock:ck48m"})
                self.assertFalse(ir.physical_qualified)

    def test_dma_modes_publish_one_borrowing_face_and_exclusive_lane(self):
        for assembly, (mode, _) in DMA_ASSEMBLIES.items():
            with self.subTest(mode=mode):
                ir = self.resolve(assembly)
                port, = ir.controllers
                self.assertEqual(port.mode, mode)
                self.assertEqual(port.options.max_blocks, 1)
                lanes = {(lane.engine, lane.lane, lane.request)
                         for lane in ir.dma_topology.lanes if lane.owner == "media"}
                self.assertEqual(lanes, {("DMA1", 3, 4)})
                claims = {claim.key for claim in ir.claims if claim.owner == "media"}
                self.assertFalse(any(key.startswith("irq:") for key in claims))
                self.assertIn("return &s_nx_block_async_media", factory.emit(ir)[1])

    def test_dma_rejects_other_modes_and_bus_geometries(self):
        for assembly, (mode, _) in DMA_ASSEMBLIES.items():
            for old, new in [
                ("max_blocks=1", "max_blocks=2"), ("bus_width=1", "bus_width=4"),
                ('protocol="sd-memory"', 'protocol="sdio"'),
                ('speed="default"', 'speed="high-speed"'),
                (mode, mode.replace("-poll", "-irq")),
                ("stop_timeout_us=1000000", "stop_timeout_us=0"),
                ("stop_timeout_us=1000000", "stop_timeout_us=1000000\n[block.media.irq]\npriority=5"),
            ]:
                with self.subTest(mode=mode, value=new), self.assertRaises(ValueError):
                    self.resolve(assembly, changes=[(old, new)])
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                self.resolve(assembly, reserved=["dma:DMA1:stream3"])

    def test_mismatched_widths_and_other_protocols_never_substitute_a_mode(self):
        for assembly, (mode, width) in ASSEMBLIES.items():
            for old, new in [('protocol="sd-memory"', 'protocol="sdio"'),
                             ('protocol="sd-memory"', 'protocol="mmc"'),
                             ('bus_width=' + str(width), 'bus_width=' + str(4 if width == 1 else 1))]:
                with self.subTest(mode=mode, value=new), self.assertRaises(ValueError):
                    self.resolve(assembly, changes=[(old, new)])

    def test_zero_or_excessive_count_and_unreviewed_engines_or_speed_reject(self):
        for old, new in [("max_blocks=2", "max_blocks=0"),
                         ("max_blocks=2", "max_blocks=33"),
                         ('mode="sdio-poll"', 'mode="sdio-dma"'),
                         ('mode="sdio-poll"', 'mode="sdio-irq"'),
                         ('speed="default"', 'speed="high-speed"')]:
            with self.subTest(value=new), self.assertRaises(ValueError):
                self.resolve(changes=[(old, new)])

    def test_wide_data_pads_are_exclusive_but_not_reserved_by_one_bit(self):
        for pin in ["PC9", "PC10", "PC11"]:
            with self.subTest(pin=pin):
                self.resolve(reserved=[pin])
                with self.assertRaises(ValueError):
                    self.resolve("wide.toml", reserved=[pin])

    def test_other_ordering_codes_cannot_inherit_this_socket(self):
        for part in ["GD32F470ZET6", "GD32F407VET6", "GD32F403ZET6"]:
            with self.subTest(part=part), self.assertRaises(ValueError):
                self.resolve("wide.toml", part=part)

    def test_shared_ck48m_remains_exclusive(self):
        for assembly in ASSEMBLIES:
            with self.subTest(assembly=assembly), self.assertRaises(ValueError):
                self.resolve(assembly, reserved=["clock:ck48m"])

    def test_unreviewed_pll_profile_is_rejected_on_the_same_part_and_board(self):
        for assembly in ASSEMBLIES:
            with self.subTest(assembly=assembly), self.assertRaisesRegex(ValueError, "(?i)clock"):
                self.resolve(assembly, changes=[('clock="irc16"', 'clock="hxtal25-pll240"')])

if __name__ == "__main__":
    unittest.main()
