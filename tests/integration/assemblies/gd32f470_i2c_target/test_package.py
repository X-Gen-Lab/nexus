"""Exact finite receive/transmit route uses the existing typed target contract."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

FIXTURE = Path(__file__).resolve().parent


class F470I2cTarget(unittest.TestCase):
    def test_exact_modes_use_the_same_typed_owner_and_both_vectors(self):
        for fixture, mode in (("assembly.toml", "target-rx-irq"),
                              ("transmit.toml", "target-tx-irq")):
            with self.subTest(mode=mode):
                result = configure.resolve_ir(FIXTURE / fixture)
                item, = result.controllers
                self.assertEqual(result.part, "GD32F470ZGT6")
                self.assertFalse(result.physical_qualified)
                self.assertEqual((item.kind, item.controller, item.mode),
                                 ("i2c_target", "I2C0", mode))
                self.assertEqual(item.integration.clock_hz, 16000000)
                source = bindings.emit(result)[1]
                self.assertIn("I2C0_EV_IRQHandler", source)
                self.assertIn("I2C0_ER_IRQHandler", source)
                self.assertEqual(source.count(
                    "nx_gd32_i2c_target_irq(&s_nx_port_bus)"), 2)
                self.assertIn("16000000u, 100000u, 82u", source)
                self.assertNotIn("I2C_CTL", source)

    def test_rejects_other_modes_and_out_of_contract_options(self):
        original = (FIXTURE / "assembly.toml").read_text()
        board = (FIXTURE / "board/board.json").read_text()
        variants = (
            original.replace("target-rx-irq", "target-write-read-irq"),
            original.replace("address_bits = 7", "address_bits = 10"),
            original.replace("second_address = 0", "second_address = 83"),
            original.replace("max_hz = 100000", "max_hz = 400000"),
            original.replace("priority = 0", "priority = 1"),
            original.replace("pec = false", "pec = true"),
        )
        for variant in variants:
            with self.subTest(variant=variant):
                self.reject(variant, board)

    def test_rejects_other_parts_and_simultaneous_master(self):
        original = (FIXTURE / "assembly.toml").read_text()
        board = (FIXTURE / "board/board.json").read_text()
        self.reject(original, board.replace("GD32F470ZGT6", "GD32F470ZET6"))
        master = ('\n[i2c.master]\nbinding = "master"\n'
                  'mode = "poll-messages"\nmax_hz = 100000\n')
        combined = json.loads(board)
        combined["bindings"].append({"id": "master", "controller": "I2C0",
                                     "route": "i2c0-pb6-pb7"})
        self.reject(original + master, json.dumps(combined))

    def reject(self, text, board):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(board)
            assembly = root / "assembly.toml"
            assembly.write_text(text)
            with self.assertRaises(configure.ConfigurationError):
                configure.resolve_ir(assembly)
