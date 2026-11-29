"""Check the fixed UART4 route and the ES0340 SDIO conflict."""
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
        board_path = FIXTURE / "uart4-board/board.json"
        resolved = resolve_ir(assembly, ROOT)
        uart = next(item for item in resolved.controllers if item.id == "external")
        self.assertEqual(uart.controller, "UART4")
        self.assertEqual(uart.mode, "irq-byte-event")
        self.assertEqual([pin["pin"] for pin in uart.pins], ["PC10", "PC11"])
        self.assertEqual(uart.dma, ())
        vector, = uart.integration.vector_bindings
        self.assertEqual((vector.irq, vector.number, vector.handler),
                         ("UART4_IRQn", 52, "UART4_IRQHandler"))
        board = json.loads(board_path.read_bytes())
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
            with self.assertRaisesRegex(ValueError, "Resource conflict .*PC10"):
                resolve_ir(copy, ROOT)
