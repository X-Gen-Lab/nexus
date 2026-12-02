"""Resolve GD CAN0 and the exact single-owner F470 CAN1 route."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / "boards/gd32f470_liangshan"
PACKAGE = ROOT / "soc/gd32/gd32f4xx"
CAN1 = BOARD / "assemblies/can1-loopback.toml"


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

    def test_can1_exact_route_owns_the_can0_filter_resource(self):
        result = configure.resolve_ir(CAN1)
        port, = result.controllers
        self.assertEqual((port.controller, port.mode), ("CAN1", "classic-irq"))
        self.assertEqual([vector.number for vector in port.integration.vector_bindings],
                         [63, 64, 65, 66])
        self.assertEqual(result.can_domain.split, 0)
        self.assertEqual([(item.controller_index, item.bank, item.match_index)
                          for item in result.can_domain.filters], [(1, 0, 0), (1, 27, 0)])
        self.assertTrue({"controller:CAN0", "controller:CAN1", "can:filter-domain",
                         "can:filter-bank:0", "can:filter-bank:27"} <=
                        {item.key for item in result.claims})
        self.assertFalse(result.physical_qualified)

    def test_can1_no_dual_owner_or_foreign_filter_bank(self):
        source = CAN1.read_text()
        peer = source[source.index("[can.diagnostic]"):].replace(
            "can.diagnostic", "can.peer").replace('"can1_self_test"', '"can_self_test"')
        for case in (source + "\n" + peer, source.replace("split = 0", "split = 14")):
            with self.subTest(source=case), tempfile.TemporaryDirectory() as area:
                path = Path(area) / "app.toml"
                path.write_text(case)
                with self.assertRaisesRegex(ValueError, "Conflict|conflict|filter bank|exclusive"):
                    configure.resolve_ir(path)

    def test_can1_route_is_rejected_on_an_unreviewed_ordering_code(self):
        with tempfile.TemporaryDirectory() as area:
            path = Path(area)
            board = json.loads((BOARD / "board.json").read_text())
            board.update(id="can1-other-part", soc="GD32F470ZET6",
                         bindings=[{"id": "can1_self_test", "controller": "CAN1",
                                    "route": "can1-internal-silent"}])
            (path / "board.json").write_text(json.dumps(board))
            app = path / "app.toml"
            app.write_text(CAN1.read_text().replace('board = "gd32f470_liangshan"',
                                                    'board_package = "."'))
            with self.assertRaisesRegex(ValueError, "CAN1|can1"):
                configure.resolve_ir(app)

    def test_exclusive_split_requires_the_whole_bank_domain_even_when_empty(self):
        for assembly in (BOARD / "assemblies/can-loopback.toml", CAN1):
            source = assembly.read_text()
            start = source.index("filters = [")
            end = source.index("]", start)
            source = source[:start] + "filters = []" + source[end + 1:]
            for valid in (True, False):
                with self.subTest(assembly=assembly.name, valid=valid), tempfile.TemporaryDirectory() as area:
                    active = Path(area) / "can.toml"
                    active.write_text(source if valid else source.replace(
                        "split = 28" if assembly != CAN1 else "split = 0", "split = 14"))
                    if valid:
                        self.assertEqual(configure.resolve_ir(active).can_domain.filters, ())
                    else:
                        with self.assertRaisesRegex(ValueError, "single-owner|exclusive"):
                            configure.resolve_ir(active)
