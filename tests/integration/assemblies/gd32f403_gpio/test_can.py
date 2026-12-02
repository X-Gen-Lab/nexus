"""Select the F403ZET6 CAN0 silent transport on the dedicated IRC8 assembly."""

import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


BOARD = Path(__file__).resolve().parents[4] / "boards/gd32f403z_eval"
ASSEMBLY = BOARD / "assemblies/can-loopback.toml"


class F403CanTest(unittest.TestCase):
    def test_exact_rate_shared_filters_and_only_can0_vectors(self):
        ir = configure.resolve_ir(ASSEMBLY)
        owner, = ir.controllers
        self.assertEqual((ir.part, ir.backend, ir.clock["apb1_hz"]),
                         ("GD32F403ZET6", "baremetal", 8000000))
        self.assertEqual((owner.controller, owner.mode), ("CAN0", "classic-irq"))
        self.assertFalse(owner.pins)
        self.assertEqual(tuple(vector.number for vector in owner.integration.vector_bindings),
                         (19, 20, 21, 22))
        self.assertEqual(ir.cpu_profile.irq.external_count, 68)
        self.assertEqual(ir.can_domain.split, 28)
        self.assertTrue({"controller:CAN1", "can:filter-domain", "can:filter-bank:0",
                         "can:filter-bank:27"} <= {claim.key for claim in ir.claims})
        self.assertFalse(ir.physical_qualified)

    def test_rejects_wrong_bitrate_nominal_clock_or_filter_partition(self):
        reference = ASSEMBLY.read_text()
        for old, new in (("prescaler=1", "prescaler=2"),
                         ('clock = "irc8"', 'clock = "hxtal25-pll168"'),
                         ('"silent-loopback"', '"normal"'),
                         ("split = 28", "split = 14")):
            with self.subTest(change=new), tempfile.TemporaryDirectory() as area:
                path = Path(area) / "app.toml"
                path.write_text(reference.replace(old, new))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(path)

    def test_rejects_another_ordering_code_or_reserved_vector(self):
        for changes in ({"soc": "GD32F403VET6"},
                        {"reserved_resources": ["irq:CAN0_RX0_IRQn"]}):
            with self.subTest(changes=changes), tempfile.TemporaryDirectory() as area:
                target = Path(area)
                board = json.loads((BOARD / "board.json").read_text())
                board.update(changes)
                board["bindings"] = [item for item in board["bindings"]
                                     if item["id"] == "can_self_test"]
                (target / "board.json").write_text(json.dumps(board))
                assembly = target / "app.toml"
                assembly.write_text(ASSEMBLY.read_text().replace('board = "gd32f403z_eval"',
                                                                 'board_package = "."'))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)
