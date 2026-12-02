"""Resolve the GD CAN0 silent transport for every exact production part."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / "boards/gd32f470_liangshan"
PACKAGE = ROOT / "soc/gd32/gd32f4xx"


def write_assembly(path, part):
    """Select the exact MCU with no external pins or transceiver."""
    path.mkdir(parents=True, exist_ok=True)
    board = json.loads((BOARD / "board.json").read_text())
    board.update(id="gd-can-silent-test", soc=part, physical_pcb_revision=None,
                 bindings=[{"id": "can_self_test", "controller": "CAN0",
                            "route": "can0-internal-silent"}], provenance=[],
                 unknowns=["Software-only internal loopback"])
    child = path / "board"
    child.mkdir(exist_ok=True)
    (child / "board.json").write_text(json.dumps(board))
    assembly = path / "can.toml"
    template = (BOARD / "assemblies/can-loopback.toml").read_text()
    assembly.write_text(template.replace('board = "gd32f470_liangshan"',
                                         'board_package = "board"'))
    return assembly


class Gd32SilentCan(unittest.TestCase):
    def test_all_79_parts_use_can0_and_four_actual_vectors(self):
        variants = json.loads((PACKAGE / "facts/soc.json").read_text())["variants"]
        self.assertEqual(len(variants), 79)
        with tempfile.TemporaryDirectory() as temporary:
            for part in variants:
                with self.subTest(part=part):
                    assembly = write_assembly(Path(temporary), part)
                    selected = configure.resolve_ir(assembly)
                    bus, = selected.controllers
                    self.assertEqual((bus.controller, bus.mode), ("CAN0", "classic-irq"))
                    self.assertEqual([v.number for v in bus.integration.vector_bindings],
                                     [19, 20, 21, 22])
                    self.assertEqual(selected.can_domain.split, 28)
                    self.assertEqual([(item.bank, item.fifo, item.match_index)
                                      for item in selected.can_domain.filters],
                                     [(0, 0, 0), (27, 1, 0)])
                    claims = {item.key for item in selected.claims}
                    self.assertIn("controller:CAN1", claims)
                    self.assertFalse(selected.physical_qualified)

    def test_no_filter_banks_is_a_valid_transmit_only_selection(self):
        with tempfile.TemporaryDirectory() as temporary:
            assembly = write_assembly(Path(temporary), "GD32F405RGT6")
            src = assembly.read_text()
            begin = src.index("filters = [")
            end = src.index("]", begin)
            assembly.write_text(src[:begin] + "filters = []" + src[end + 1:])
            selected = configure.resolve_ir(assembly)
            self.assertEqual(selected.can_domain.filters, ())

    def test_rejects_unreviewed_order_transport_clock_and_filter_partition(self):
        with tempfile.TemporaryDirectory() as temporary:
            assembly = write_assembly(Path(temporary), "GD32F470ZGT6")
            original = assembly.read_text()
            for old, new in [('fifo_order = false', 'fifo_order = true'),
                             ('"silent-loopback"', '"normal"'),
                             ('"silent-loopback"', '"loopback"'),
                             ('prescaler=2', 'prescaler=1'), ('split = 28', 'split = 14')]:
                with self.subTest(change=new):
                    assembly.write_text(original.replace(old, new))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)
