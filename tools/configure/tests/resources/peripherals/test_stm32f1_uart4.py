"""Check fixed UART4/5 routes and SDIO ownership conflicts."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure.configure import resolve_ir


ROOT = Path(__file__).resolve().parents[5]
FIXTURE = ROOT / "tests/integration/assemblies/stm32f1_uart_ports"


class Stm32f1Uart4Tests(unittest.TestCase):
    def test_ze_selects_irq52_and_excludes_sdio_even_at_one_bit(self):
        assembly = FIXTURE / "f103ze-uart4.toml"
        resolved = resolve_ir(assembly, ROOT)
        uart = next(item for item in resolved.controllers if item.id == "external")
        self.assertEqual(uart.controller, "UART4")
        self.assertEqual(uart.mode, "irq-byte-event")
        self.assertEqual([pin["pin"] for pin in uart.pins], ["PC10", "PC11"])
        self.assertEqual(uart.dma, ())
        vector, = uart.integration.vector_bindings
        self.assertEqual((vector.irq, vector.number, vector.handler),
                         ("UART4_IRQn", 52, "UART4_IRQHandler"))
        self.check_sdio_conflict(assembly, "PC10")

    def check_sdio_conflict(self, assembly, pin):
        board = json.loads((FIXTURE / "uart4-board/board.json").read_bytes())
        board["bindings"].append({"id": "sdio", "controller": "SDIO",
                                  "route": "sdio-pc8-pc12-pd2-pc13"})
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            package = root / "uart4-board"
            package.mkdir()
            (package / "board.json").write_text(json.dumps(board), encoding="utf-8")
            copy = root / assembly.name
            copy.write_text(assembly.read_text() + '''
[block.card]
binding = "sdio"
mode = "sdio-poll"
protocol = "sd-memory"
speed = "default"
bus_width = 1
max_blocks = 1
poll_budget = 65535
stop_timeout_us = 1000000
''', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, f"Resource conflict .*{pin}"):
                resolve_ir(copy, ROOT)

    def test_ze_selects_uart5_irq53_and_disjoint_banks(self):
        assembly = FIXTURE / "f103ze-uart5.toml"
        result = resolve_ir(assembly, ROOT)
        uart = next(item for item in result.controllers if item.id == "external")
        self.assertEqual(uart.controller, "UART5")
        self.assertEqual([pin["pin"] for pin in uart.pins], ["PC12", "PD2"])
        self.assertEqual(uart.dma, ())
        vector, = uart.integration.vector_bindings
        self.assertEqual((vector.irq, vector.number, vector.handler),
                         ("UART5_IRQn", 53, "UART5_IRQHandler"))
        self.check_sdio_conflict(assembly, "(PC12|PD2)")
