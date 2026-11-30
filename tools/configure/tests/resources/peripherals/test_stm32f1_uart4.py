"""Check fixed UART4/5 routes and SDIO ownership conflicts."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure.configure import configure, resolve_ir


ROOT = Path(__file__).resolve().parents[5]
FIXTURE = ROOT / "tests/integration/assemblies/stm32f1_uart_ports"
DMA_WIRING = {
    "dma-tx": ((5, "DMA2_Channel4_5"),),
    "rx-dma-idle": ((3, "DMA2_Channel3"),),
    "rx-dma-circular": ((3, "DMA2_Channel3"),),
    "dma-duplex": ((5, "DMA2_Channel4_5"), (3, "DMA2_Channel3")),
}
SDIO = {"id": "sdio", "controller": "SDIO",
        "route": "sdio-pc8-pc12-pd2-pc13"}
SDIO_ONE_BIT = '''
[block.card]
binding = "sdio"
mode = "sdio-poll"
protocol = "sd-memory"
speed = "default"
bus_width = 1
max_blocks = 1
poll_budget = 65535
stop_timeout_us = 1000000
'''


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
        self.check_sdio_conflict(assembly.read_text(), "PC10")

    def authored(self, text, *, bindings=(), reserved=()):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        board = json.loads((FIXTURE / "uart4-board/board.json").read_bytes())
        board["bindings"].extend(bindings)
        board["reserved_resources"].extend(reserved)
        package = root / "uart4-board"
        package.mkdir()
        (package / "board.json").write_text(json.dumps(board), encoding="utf-8")
        assembly = root / "assembly.toml"
        assembly.write_text(text, encoding="utf-8")
        return assembly

    def check_sdio_conflict(self, text, pin):
        assembly = self.authored(text + SDIO_ONE_BIT, bindings=(SDIO,))
        with self.assertRaisesRegex(ValueError, f"Resource conflict .*{pin}"):
            resolve_ir(assembly, ROOT)

    def dma_selection(self, mode, uart="uart4"):
        source = (FIXTURE / f"f103ze-{uart}.toml").read_text()
        selected = source.replace('mode = "irq"', f'mode = "{mode}"', 1)
        if mode != "dma-tx":
            selected = selected.replace(
                'rx = { format = "bytes", capacity = 16 }',
                'rx = { format = "blocks" }', 1)
        return selected

    def test_ze_uart4_dma_uses_exact_directional_lanes_and_vectors(self):
        for mode, wiring in DMA_WIRING.items():
            with self.subTest(mode=mode):
                assembly = self.authored(self.dma_selection(mode))
                resolved = resolve_ir(assembly, ROOT)
                uart = next(item for item in resolved.controllers
                            if item.id == "external")
                console = next(item for item in resolved.controllers
                               if item.id == "console")
                self.assertEqual((uart.controller, uart.mode), ("UART4", mode))
                self.assertEqual(uart.dma, tuple(f"DMA2:channel{lane}"
                                                for lane, _ in wiring))
                self.assertEqual(
                    tuple((lane.registers, lane.channel, lane.irq, lane.handler)
                          for lane in uart.integration.dma_bindings),
                    tuple(("DMA2", f"DMA2_Channel{lane}", irq + "_IRQn",
                           irq + "_IRQHandler") for lane, irq in wiring))
                vector, = uart.integration.vector_bindings
                self.assertEqual((vector.irq, vector.number, vector.handler),
                                 ("UART4_IRQn", 52, "UART4_IRQHandler"))
                self.assertEqual(console.dma, ())
                self.assertEqual(console.integration.vector_bindings[0].number,
                                 38)
                output = assembly.parent / "generated"
                configure(assembly, output, ROOT)
                source = (output / "bindings.c").read_text()
                for _, irq in wiring:
                    self.assertIn(f"void {irq}_IRQHandler(void)", source)
                self.assertIn(".wire = NX_STM32F1_UART_WIRE_NONE", source)
                self.assertIn("void UART4_IRQHandler(void)", source)
                self.assertIn("void USART2_IRQHandler(void)", source)
                if mode == "rx-dma-circular":
                    rx = uart.integration.named_pads["rx"]
                    self.assertEqual((rx.identity, rx.registers, rx.number),
                                     ("PC11", "GPIOC", 11))
                    self.assertIn("nx_stm32f1_uart_rx_dma_ops", source)
                    self.assertIn(".profile = NX_UART_RX_BLOCKS", source)
                    self.assertNotIn("DMA2_Channel4_5_IRQHandler", source)

    def test_ze_uart4_duplex_rejects_both_reserved_channels_and_sdio(self):
        selection = self.dma_selection("dma-duplex")
        for resource in ("dma:DMA2:channel3", "dma:DMA2:channel5",
                         "irq:DMA2_Channel4_5"):
            with self.subTest(resource=resource):
                assembly = self.authored(selection, reserved=(resource,))
                with self.assertRaisesRegex(ValueError,
                                            f"Resource conflict {resource}"):
                    resolve_ir(assembly, ROOT)
        self.check_sdio_conflict(selection, "PC10")

    def test_ze_uart4_circular_keeps_dma_and_sdio_exclusion(self):
        selection = self.dma_selection("rx-dma-circular")
        for resource in ("dma:DMA2:channel3", "irq:DMA2_Channel3"):
            with self.subTest(resource=resource):
                assembly = self.authored(selection, reserved=(resource,))
                with self.assertRaisesRegex(ValueError,
                                            f"Resource conflict {resource}"):
                    resolve_ir(assembly, ROOT)
        self.check_sdio_conflict(selection, "PC10")

    def test_ze_uart5_cannot_select_any_dma_mode(self):
        for mode in DMA_WIRING:
            with self.subTest(mode=mode):
                assembly = self.authored(self.dma_selection(mode, "uart5"))
                with self.assertRaisesRegex(ValueError, f"{mode}.*uart5"):
                    resolve_ir(assembly, ROOT)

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
        self.check_sdio_conflict(assembly.read_text(), "(PC12|PD2)")
